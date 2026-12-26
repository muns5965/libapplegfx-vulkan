/*
 * libapplegfx-vulkan — ARM64 exec: guest-memory-backed object mirror + Blit (segment type 2) executor.
 * src/protocol/arm64_resources.h
 *
 * Active ONLY for protocol_mode LAGFX_PROTO_ARM64_VMAPPLE and ONLY when the environment has LAGFX_ARM64_EXEC=1 (default off: the
 * 0x43/0x45 handler then stays decode-only, exactly as before). x86 mode never reaches this code.
 *
 * Reference: Apple's devices/pvg_metal.m exec (resource flags, refresh/page:toGuest:) and blit().
 *
 * ---- Object mirror ------------------------------------------------------------------------------------------------------
 * A guest ref names an object-table entry {type | size << 8, addr lo, addr hi} (task->objects_addr + ref * 12). Supported:
 *   type 1 and 19  buffer   {u64 length, u32 vpage, u32 flags}; the guest bytes live at task VA vpage << 14, length rounded up to 16 KiB
 *   type 2         texture  {u64 length, u32 vpage, layout{u16 mips, u16 slices, u64 base, u64 stride, mip table of 36 bytes}, description}
 *                  uncompressed, non-MSAA 2D / 2D array / 3D, formats in the table of arm64_resources.c
 *                type 8/9 linear 2D texture {tag, size, ref, description} without guest pages: a device image only (render target / blit), no write-back
 *   type 11        mapped texture {u64 mapping id, u32 tag, u32 size, u32 ref, description}: the pixels live in a guest display SURFACE whose descriptor the shell
 *                  supplies (lagfx_shell_callbacks_t.get_surface_desc; B8G8R8A8 -> B8G8R8A8, 'RGhA' -> R16G16B16A16_SFLOAT, 8 bytes per pixel, raw copies). ONE device image of the SURFACE's size per mapping id, shared by every ref /
 *                  task naming that id, GENERAL layout, usable as colour attachment and sampled. Guest -> image: the surface pages are read (shell read_memory, honouring the
 *                  row pitch and first-byte offset) into a staging buffer on the flag rules below; image -> guest: flag 0x04 / sync ops write the pixels back (shell
 *                  write_memory), missing pages are skipped and counted. Counters: diag2.exec.run.mapped_*.
 * Not supported (resolve returns NULL, blit using them is counted as 'bad_object'): heaps (13/14),
 * cube/1D/MSAA textures, type 6/7 objects; block-compressed textures are created, uploaded and sampled but never written back, blitted or read back (counted, lagfx_a64_res_texfmt_count); depth / stencil textures (type 2, formats 250 252 253 255 260) are device-only render attachments (lagfx_a64_res_ds_begin), mapped surfaces that are not BGRA.
 * Each supported object owns a host-visible "guest copy" VkBuffer holding the bytes in the GUEST layout (for a buffer it IS the object),
 * and a texture additionally a device VkImage kept in VK_IMAGE_LAYOUT_GENERAL between uses.
 *
 * ---- Flag rules (per resource of an exec, Apple order) -------------------------------------------------------------------
 *   0x01 guest wrote it : guest_stale = false, host_valid = false     -> the guest pages are uploaded before this exec runs
 *   host_valid == false : upload the guest pages unless guest_stale   -> a stale guest copy NEVER overwrites GPU output
 *   0x02 GPU changes it : guest_stale = true (after the uploads)      -> later execs without 0x01 do not upload
 *   0x04 sync back      : after the GPU work completed, the object is written to the guest pages, guest_stale = false
 * Textures follow this exactly (guest_backed). Buffers emulate Apple's zero-copy shared mapping: they are re-read from the guest at the start
 * of every exec unless guest_stale (the guest sees GPU writes only after 0x04 or lagfx_a64_res_sync_to_guest; stale protects them till then).
 * Missing/unmapped guest pages read as zero and are skipped on write-back (counted in stats.unmapped_pages).
 *
 * ---- Interface for the Render / Sync agents -------------------------------------------------------------------------------
 *   x = lagfx_a64_res_begin(p, task, res, nres)   res = the wire array {u32 ref, u32 flags}[nres]; applies the flag rules, records texture
 *                                                  uploads into x's command buffer. NULL if disabled / not arm64 / no Vulkan / no task.
 *   lagfx_a64_res_cmdbuf(x)                       the recording VkCommandBuffer (render work may be recorded into it AFTER begin;
 *                                                  objects are in GENERAL layout, memory barriers are the recorder's job)
 *   lagfx_a64_res_object(x, ref)                  resolve a ref (also for refs outside the resource list; created + uploaded on first use)
 *   lagfx_a64_res_blit_segment(x, body, len)      body = bytes after the segment header(s); each command goes through the EXISTING lagfx_blit_inner_dispatch
                                                  (blit_inner_ops.c) whose handlers 0x12c-0x12f/0x132 call lagfx_a64_blit_op in arm64 mode
 *   lagfx_a64_res_end(x)                          records flag-0x04 write-backs, submits, waits (bounded) for the fence; DONE -> writes the guest pages, frees x.
 *                                                  Complete the stamp only on DONE; PENDING -> keep x, poll (see lagfx_a64_status_t).
 *   lagfx_a64_res_sync_to_guest(p, task, refs, n)  download objects to the guest now (Apple's synchronize(): host_valid objects only)
 * One exec at a time (the compute channel is serial); not thread safe.
 */
#ifndef LAGFX_PROTOCOL_ARM64_RESOURCES_H
#define LAGFX_PROTOCOL_ARM64_RESOURCES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "state.h"
#include "opcodes.h"
#include "../vulkan/instance.h"
#include "../vulkan/pixfmt.h"

#define LAGFX_A64_MAX_MIPS    16u
#define LAGFX_A64_MAX_LAYERS  2048u
#define LAGFX_A64_MAX_OBJ_BYTES (256ull << 20)

#define LAGFX_A64_STATS_PAGE_DIFF 1   /* upload_pages_skipped / upload_pages_copied / life_hash_calls exist */
typedef struct {
    uint64_t upload_pages_skipped, upload_pages_copied, life_hash_calls, unlisted_rereads, unlisted_reread_bytes, upload_ns, upload_max_ns, upload_bytes, execs, res, uploads, downloads, stale_skips, cw_added, cw_dropped, unmapped_pages, bad_object;
    uint64_t sync_cmds, sync_objs, sync_skipped, inv_cmds, inv_objs, inv_missing, hint_cmds, res_cmd_bad;   /* ops 0x35/0x3e, 0x34, 0x3f */
    uint64_t gpu_timeout, gpu_fail, busy_skipped, aborted;   /* gpu_timeout: bounded wait ran out (pending, not failed); gpu_fail: a Vulkan call failed or the device was lost; busy_skipped: begin refused while the previous exec was still pending */
    uint64_t blit_seen, blit_done, blit_rejected, blit_noop, blit_unsupported;   /* per command */
    uint64_t linear_made, linear_unsupported, linear_resync;   /* type 8/9 linear textures mirrored (device image only) / that could not be */
    uint64_t obj_slots, obj_table_full;   /* object table size in slots (holes of released objects are reused) / creations refused because all 4096 slots were live */
    uint64_t limbo_parked, limbo_reclaimed, limbo_leaked; uint32_t limbo_live;   /* objects kept whole because their framebuffers could not be proven idle: parked / later freed / leaked (shutdown or OOM) */
    uint64_t root_changed, root_wb_refused, lookup_root_refused;   /* objects rebuilt because their task's root_page_pfn changed (CmdDefineHostTask redefine) / guest write-backs of an object built under another root, refused / lagfx_a64_res_lookup calls refused for the same reason */
    uint64_t payload_repoints;          /* buffers whose payload vpage changed under an unchanged table entry (re-pointed in place) */
    uint64_t created, destroyed, deferred_frees;   /* mirror objects built / destroyed; frees parked until the in-flight fence signalled */
    uint64_t blit_rej_why[16];   /* rejected blit commands by reason (BW_*: other short obj_a obj_b kind box pitch fit lin overlap format ms scratch range) */
    uint64_t blit_unsup_tag[32], blit_rej_tag[32];   /* tags 300..331: commands not executed because no payload layout / lowering exists (unsupported) or because validation refused them (rejected) */
    uint64_t blit_tag[16];   /* done, indexed tag - 300 (300..315) */
} lagfx_a64_stats_t;

typedef struct lagfx_a64_rexec lagfx_a64_rexec_t;

/* DONE: the GPU finished (guest write-backs done). PENDING: submitted, fence not signalled within LAGFX_GPU_WAIT_MS (default 2000) - NOT a failure:
 * the exec object and every resource it uses are kept alive and untouched, nothing is written to the guest; the caller must not complete the stamp
 * and calls lagfx_a64_res_poll() until DONE. FAILED: a Vulkan failure (before submit nothing is in flight; after a DEVICE_LOST the resources are leaked). */
typedef enum { LAGFX_A64_DONE = 0, LAGFX_A64_PENDING = 1, LAGFX_A64_FAILED = 2 } lagfx_a64_status_t;
typedef struct lagfx_a64_obj lagfx_a64_obj_t;
struct lagfx_a64_msurf;   /* shared device image of one guest surface (mapping id), private to arm64_resources.c */

#ifdef LAGFX_HAVE_VULKAN
enum { LAGFX_A64_BUFFER = 1, LAGFX_A64_TEXTURE = 2 };

struct lagfx_a64_obj {
    uint32_t task, ref, entry[3];
    uint64_t root_pfn;                  /* the task's root_page_pfn when the object was built: another one later = the task was re-defined into another address space (a redefine to the SAME pfn is not noticed) */
    int      kind;
    uint64_t gen;                       /* unique per creation (a replaced object is a new one): cache keys of the Render executor include it */
    bool     leak;                      /* creation hit a GPU timeout: never freed */
    bool     host_valid, guest_stale;
    bool     has_pages;                 /* vpage != 0 */
    struct lagfx_a64_msurf *ms; uint32_t mapping;       /* type 11: the shared surface image (host_valid / guest_stale of the object live in ms); has_pages stays false */
    bool     linear; uint32_t lin_buf; uint64_t lin_off, lin_row;   /* type 8/9 over buffer ref lin_buf: bytes at lin_off, row pitch lin_row (see lin_xfer) */
    uint64_t wgen;                      /* buffer: bumped at every write the mirror knows of (guest upload, blit / fill / texture->buffer copy, linear push, shader-writable bind, tile kernel) */
    uint64_t gw_epoch;                  /* buffer: exec epoch in which a GPU write to it was last RECORDED; while the exec is still recording, that write has not run yet, so the host mapping does not hold it (see lagfx_a64_res_gpu_pending) */
    uint64_t hdr_epoch;                 /* buffer: exec epoch of the last re-check of the payload header {len, vpage} under an unchanged table entry */
    uint64_t rd_epoch; bool gpu_dirty;  /* buffer: exec epoch of the last read from the guest's pages; written by the GPU (blit / push / shader / tile) since that read */
    VkImageView view3;                  /* sampled VK_IMAGE_VIEW_TYPE_3D view of a 3D texture (all mip levels); lazily made */
    VkImageView mview, aview;           /* sampled views of the whole mip chain: mview = 2D (layer 0), aview = 2D_ARRAY (all layers); lazily made, only for textures with mips > 1 / array shaders */
    struct { VkImageView v; uint16_t level, slice; } rview[4];   /* render-target views of a (level, slice) other than (0, 0): made on first use, never replaced (an earlier exec may still be recording / running with one), freed with the object */
    VkImageView stview;                 /* storage view of a BGRA8 image seen as RGBA8 (st_surr); lazily made */
    bool st_surr;                       /* B8G8R8A8 image created MUTABLE_FORMAT | EXTENDED_USAGE so that an R8G8B8A8 view can be a STORAGE image (the device has no STORAGE_IMAGE feature for BGRA8); every other view carries a usage without STORAGE; shaders writing it need lagfx_spv_swizzle_storage_rb */
    bool want_m16, m16;                 /* LAGFX_FMT53_RAWHALF=1 (default OFF): a mapped BGRA8 surface asks for / got an image created MUTABLE_FORMAT so that a Metal-53 (R32Uint) description can be sampled through an R16G16_SFLOAT view (the low 16 bits of the texel as a half; docs/s26-green-l-tile-geometry.md) */
    VkImageView sview;                  /* sampled view when it differs from view (A8Unorm: components 0,0,0,R); lazily made */
    uint64_t lin_seen; bool lin_pulled; /* linear texture: wgen of the backing buffer when the image last took (pulled) or gave (pushed) the buffer's bytes; image is current iff lin_pulled && lin_seen == buffer wgen */
    uint64_t length;                    /* bytes, rounded up to 16 KiB */
    uint64_t vpage;                     /* guest VA = vpage << 14 */
    VkBuffer buf; VkDeviceMemory buf_mem; uint8_t *map;     /* guest-layout copy (the object itself for a buffer) */
    VkImage  img; VkDeviceMemory img_mem;                   /* textures */
    uint8_t  ds_aspects;                                    /* depth / stencil attachment texture (bit 0 depth, bit 1 stencil): a device image only, see lagfx_a64_res_ds_begin */
    uint8_t  samples, samples_req;                          /* multisample (arm64_msaa.c): samples = VkSampleCountFlagBits value of the image (0 = 1), samples_req = the guest descriptor's count (> 1 marks a device-only multisample texture, also when it fell back to 1x) */
    VkFormat format; VkImageType img_type; VkImageUsageFlags usage; VkImageView view;   /* view: lazily made, 2D layer 0 level 0 (render target) */
    uint32_t bpp, width, height, depth, mips, layers;
    uint32_t mtl_format;                                    /* Metal pixel format number of the guest descriptor (0 unknown); diagnostics / capture only */
    uint32_t mdesc_w, mdesc_h;                              /* type 11 only: the DESCRIPTION's own width / height (0 = not read); the image is the SURFACE's size, so a smaller description is a view this library does not make (compute storage binding refuses it) */
    uint64_t tex_base, tex_stride; uint32_t tex_block_h, tex_mip_count;
    struct { uint64_t off, row; uint32_t w, h, d; } mip[LAGFX_A64_MAX_MIPS];
    struct lagfx_a64_porg *porg; uint64_t org_ns, org_gw, gw_n; uint32_t org_n;   /* write origin diagnostics (lagfx_worig_on, default off): per 16 KiB page the physical page and hash of the last upload; its time; gw_n = GPU writes recorded for the object, org_gw = gw_n at that upload */
    struct { uint64_t wr_n, rd_n, wr_exec, rd_exec, up_n, up_hash, dn_n, dn_hash; uint32_t recreated; bool sampled_before_written; } life;   /* LAGFX_RES_LIFE diagnostics (g7-res-life): writer / reader / upload / download history of this object */
};

VkCommandBuffer lagfx_a64_res_cmdbuf(lagfx_a64_rexec_t *x);
struct lagfx_vk_state *lagfx_a64_res_vk(lagfx_a64_rexec_t *x);   /* the device the pass records for */
/* Render targets: the Render executor draws into the SAME mirror texture the blits use. target_begin records the image-layout transition GENERAL ->
 * COLOR_ATTACHMENT_OPTIMAL (+ memory barrier: earlier transfer/shader writes -> attachment access) and returns the view and the level-0 extent; false if the
 * texture cannot be a colour target (3D, no attachment usage). target_end records COLOR_ATTACHMENT_OPTIMAL -> GENERAL (attachment write -> transfer / shader
 * read+write), so a following Blit (or a later Render pass) in the same command buffer sees it. */
bool lagfx_a64_res_target_begin(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, VkImageView *view, uint32_t *w, uint32_t *h);
/* After a successful target_begin: re-point (view, w, h) at mip `level` / array `slice` of the texture (the guest's pass names them; the viewport / scissor are in that level's pixels). false = not
 * representable (2D textures only, level / slice inside the texture, not multisampled, view cache full): the caller refuses the attachment. (0, 0) is a no-op. */
bool lagfx_a64_res_target_level(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint32_t level, uint32_t slice, VkImageView *view, uint32_t *w, uint32_t *h);
/* Depth / stencil render targets (Metal 250 / 252 / 253 / 255 / 260 textures): a device image only (no guest pages, no blit, no sampling, no readback). ds_begin
 * returns the view over all aspects of the format and the level-0 extent and orders earlier writes before attachment access; the image stays in GENERAL. */
bool lagfx_a64_res_ds_begin(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, VkImageView *view, uint32_t *w, uint32_t *h);
/* The VkFormats the mirror can create on an unprobed device (every creatable row of src/vulkan/pixfmt.c, ascending Metal number), with their Metal pixel-format numbers.
 * Returns the total count, copies at most `cap`. */
size_t lagfx_a64_res_format_list(VkFormat *vk, uint32_t *mtl, size_t cap);
/* The Metal pixel format -> Vulkan decision the texture creation path (obj_make, type 2 and linear type 8 / 9) takes, from src/vulkan/pixfmt.c and the device's probe `caps`
 * (NULL / unprobed: native formats accepted). Pure, so tests drive the very function the executed path calls. */
enum {   /* lagfx_a64_texfmt_t::refusal and lagfx_a64_res_texfmt_count() index */
    LAGFX_A64_TXF_OK_LEGACY = 0,     /* created: a format the mirror had before pixfmt (the 45 colour + 5 depth / stencil values) */
    LAGFX_A64_TXF_OK_NEW,            /* created: a format only pixfmt knows (packed 16, BC, ETC2 / EAC, ASTC, RGB10A2Uint, BGR10A2, ...) */
    LAGFX_A64_TXF_REF_UNKNOWN,       /* refused: not a MTLPixelFormat value of the table */
    LAGFX_A64_TXF_REF_NO_VULKAN,     /* refused: a real Metal format with no Vulkan equivalent (PVRTC, XR) */
    LAGFX_A64_TXF_REF_YUV,           /* refused: 422 packed formats need a sampler Y'CbCr conversion (not implemented) */
    LAGFX_A64_TXF_REF_STENCIL_VIEW,  /* refused: X32_Stencil8 / X24_Stencil8 are views of a combined texture, not textures of their own */
    LAGFX_A64_TXF_REF_DEVICE_LACKS,  /* refused: the device offers neither the native nor the fallback format with the features the usage needs (never replaced by BGRA8) */
    LAGFX_A64_TXF_REF_BLOCK_LAYOUT,  /* refused: the guest layout's block height does not fit the format (uncompressed format with block height > 1, or taller than the format's block) */
    LAGFX_A64_TXF_REF_LINEAR_CLASS,  /* refused: a linear (buffer backed) texture can only be uncompressed colour */
    LAGFX_A64_TXF_WB_COMPRESSED,     /* refused: write-back of a block-compressed image to the guest (flag 4 / synchronize / exec end): the guest bytes are left as they are */
    LAGFX_A64_TXF_READBACK_COMPRESSED, /* refused: a tight host readback / snapshot of a block-compressed image */
    LAGFX_A64_TXF_COUNT          /* (a blit naming a block-compressed texture is refused by box_ok and counted in the blit reject reasons, BW_BOX) */
};
typedef struct {
    int refusal;                 /* -1 = usable; else LAGFX_A64_TXF_REF_* */
    int status;                  /* LAGFX_PIXRES_* of lagfx_pixfmt_resolve (-1 when not asked) */
    VkFormat vk;                 /* the format to create the image with (a fallback possibly) */
    uint32_t bpp;                /* bytes of one texel (uncompressed), bytes of one block (compressed), 4 for depth / stencil (division safety only) */
    uint8_t ds_aspects;          /* the Metal aspects: bit 0 depth, bit 1 stencil; 0 for colour */
    bool compressed;             /* BC / ETC2 / ASTC */
    bool legacy;                 /* one of the 50 formats of the old tables */
    uint32_t block_w, block_h;   /* texel block of the Metal format (1x1 uncompressed) */
} lagfx_a64_texfmt_t;
bool lagfx_a64_res_texfmt(const lagfx_pixcap_t *caps, uint32_t mtl, bool linear, lagfx_a64_texfmt_t *out);
uint64_t lagfx_a64_res_texfmt_count(lagfx_protocol_t *p, int which);   /* per protocol instance, LAGFX_A64_TXF_*; 0 without a manager */
const char *lagfx_a64_res_texfmt_name(int which);
bool lagfx_a64_test_tex_region(const lagfx_a64_obj_t *o, uint32_t slice, uint32_t level, VkBufferImageCopy *r);   /* tests only */
void lagfx_a64_res_ds_end(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
/* The 2D layer-0 level-0 view of a sampled texture (GENERAL layout, usable as SAMPLED_IMAGE in the shaders); VK_NULL_HANDLE if the format cannot be sampled / 3D. */
/* Linear (buffer backed) textures, sampled: Metal reflects later buffer changes in the texture, the mirror image is a copy. lagfx_a64_res_sync_linear re-pulls every linear
 * texture of the exec's resource list whose backing buffer changed since its last pull (call OUTSIDE a render pass: it records copies); lagfx_a64_res_linear_fresh says
 * whether the image is current right now (a change inside the open pass makes it stale until the next sync: the draw is skipped, never drawn with old bytes);
 * lagfx_a64_res_buf_written records a write the mirror cannot see happening (shader-writable binding, tile kernel). */
/* lagfx_a64_res_prepare_sampled: a texture a render encoder binds for sampling that the exec's resource list did not name. Call OUTSIDE a render pass (it records
 * copies): resolves (creates) the object, takes the guest's bytes on first use, and for a linear texture makes the image current: the backing buffer is re-read from
 * the guest's pages once per exec unless the GPU wrote it since (assumption, unverified on a device: the guest may change a shared buffer at any time) and the image is
 * pulled when the buffer changed. false = no usable texture (the creation failure is memoed for lagfx_a64_res_diagnose). */
bool lagfx_a64_res_prepare_sampled(lagfx_a64_rexec_t *x, uint32_t ref);
void lagfx_a64_res_sync_linear(lagfx_a64_rexec_t *x);
bool lagfx_a64_res_linear_fresh(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
void lagfx_a64_res_buf_written(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *b);
/* A compute dispatch wrote texture o as a storage image: marks it GPU-written (flag 2) even when the guest's resource list did not name it, so the mapped-surface write-back rules
 * (owed / written back) apply. Counted in stats cw_added / cw_dropped. */
void lagfx_a64_res_tex_written(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
VkImageView lagfx_a64_res_sample_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);   /* 2D textures only (a 3D one yields VK_NULL_HANDLE): 2D view of layer 0, ALL mip levels */
/* The sampled view a shader's image dimensionality asks for (dim3: Dim3D; arr: Dim2D arrayed), and what of the texture it leaves out. *flags (may be NULL) gets:
 *   LAGFX_A64_SV_MIPS_DROPPED   the texture has mip levels the view does not cover (only when the whole-chain view could not be made: a counted fallback to level 0)
 *   LAGFX_A64_SV_LAYERS_DROPPED the texture has array layers a non-array (2D) shader cannot address: layer 0 only
 *   LAGFX_A64_SV_MIP_VIEW       the view covers more than level 0
 *   LAGFX_A64_SV_ARRAY_VIEW     a 2D_ARRAY view was bound (arr)
 * base_only: a plain 2D shader of a draw that has an unnormalized-coordinates sampler in the same stage gets the level 0 / layer 0 view (Vulkan: a view sampled with such a sampler has levelCount
 * and layerCount 1), whatever the texture has (counted via the DROPPED flags). VK_NULL_HANDLE when no legal view exists (3D vs 2D mismatch, no sampled usage, view creation failed). */
enum { LAGFX_A64_SV_MIPS_DROPPED = 1, LAGFX_A64_SV_LAYERS_DROPPED = 2, LAGFX_A64_SV_MIP_VIEW = 4, LAGFX_A64_SV_ARRAY_VIEW = 8 };
VkImageView lagfx_a64_res_sample_view_for(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, bool dim3, bool arr, bool base_only, uint32_t *flags);
/* LAGFX_FMT53_UINTVIEW=auto: the view by the numeric class of the shader's image (0 float, 1 uint, 2 sint, LAGFX_A64_CLS_UNKNOWN); NULL = refuse this dispatch / draw. Other modes: = sample_view_for. */
#define LAGFX_A64_CLS_UNKNOWN 255u
typedef enum { LAGFX_F53_OK = 0, LAGFX_F53_SINT, LAGFX_F53_CLASS_UNKNOWN, LAGFX_F53_UNNORM_UINT, LAGFX_F53_M16_OFF, LAGFX_F53_VIEW_FAILED, LAGFX_F53_WHY_COUNT } lagfx_f53_why_t;
typedef enum { LAGFX_F53_SITE_COMPUTE = 0, LAGFX_F53_SITE_DRAW, LAGFX_F53_SITE_TILE } lagfx_f53_site_t;
VkImageView lagfx_a64_res_sample_view_for_class(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, bool dim3, bool arr, bool base_only, uint8_t img_class, uint32_t *flags, lagfx_f53_site_t site);
VkImageView lagfx_a64_res_sample_view_cls(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint8_t img_class, lagfx_f53_site_t site);   /* tile path (2D, no unnormalized sampler) */
/* The sampled view of a 3D mirror texture (VK_IMAGE_VIEW_TYPE_3D, all mip levels): feeds a texture3d (Dim3D) descriptor. VK_NULL_HANDLE for a non-3D object or one without sampled usage. */
VkImageView lagfx_a64_res_sample_view3d(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
bool lagfx_a64_res_is_3d(const lagfx_a64_obj_t *o);
/* A Metal-53 texture over a mapped BGRA surface (the one fmt53_view serves); fills the mapping id and size for diagnostics. */
/* Numeric class of the VkImageView `v` that sample_view_for returned for a Metal-53 mapped BGRA surface: 1 = R32_UINT, 0 = float (BGRA8 UNORM or raw half), -1 = not one of ours. */
int lagfx_a64_res_view_numclass(const lagfx_a64_obj_t *o, VkImageView v);
bool lagfx_a64_res_is_f53_mapped(const lagfx_a64_obj_t *o, uint32_t *mapping, uint32_t *w, uint32_t *h);
typedef struct { uint32_t base_mip, levels, base_layer, layers; } lagfx_a64_view_range_t;
/* Caller-owned sampled view of a sub-range [base_mip, base_mip + levels) x [base_layer, base_layer + layers) of a mirrored texture (2D or 2D_ARRAY, same format); VK_NULL_HANDLE + *why when refused.
 * Aliases the parent image; free with lagfx_a64_res_free_sub_view (the parent is unaffected). Not wired to a guest path yet. */
VkImageView lagfx_a64_res_make_sub_view(struct lagfx_vk_state *vk, const lagfx_a64_obj_t *o, VkImageViewType type, const lagfx_a64_view_range_t *r, const char **why);
void lagfx_a64_res_free_sub_view(struct lagfx_vk_state *vk, VkImageView v);
VkImageView lagfx_a64_res_storage_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
/* RGBA32Uint (mtl_format 123) ShaderWrite view of a BGRA8 mapped surface (see arm64_resources.c). kind: 0 = the object is not such a view (the description is the surface or unread: the ordinary storage path), 1 = supported,
 * 2 = refused: the kernel's storage image is not uint, 3 = refused: surface not a plain BGRA8_UNORM (plane / sRGB / half float), 4 = refused: any other description that differs from the surface. view: NULL = the device cannot
 * (R32G32B32A32_UINT storage / transfer, size) or the allocation failed (sticky per surface). pre / post record the copies around ONE dispatch (call pre before lagfx_cx_record, post after it succeeded). */
int lagfx_a64_res_mapped_view_kind(const lagfx_a64_obj_t *o, uint8_t img_class);
VkImageView lagfx_a64_res_mapped_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
void lagfx_a64_res_mapped_view_pre(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
void lagfx_a64_res_mapped_view_post(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
void lagfx_a64_res_target_end(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
/* Dirty-row write-back tracking (LAGFX_WB_DIRTY, docs/writeback-dirty-region.md). A mapped surface keeps the hull of the rows recorded GPU work may have written; anything that cannot be bounded marks every row.
 *   target_mode(x, 1)  the next target_begin is a colour attachment with load action Load: its writes are bounded by the draws (rows_note), nothing is marked yet
 *   target_mode(x, 2)  ... Clear / DontCare: the whole render area is written (marked at target_begin)
 *   target_mode(x, 0)  default: any other target_begin (resolve target, tile resume ...) marks every row
 *   rows_note(x, o, y0, y1)   a draw recorded with scissor rows [y0, y1) into o
 *   mark_written(x, o, why)   a writer the tracking cannot bound (LAGFX_A64_WBW_*) */
enum { LAGFX_A64_WBW_BLIT = 1, LAGFX_A64_WBW_RESOLVE = 2, LAGFX_A64_WBW_VIEWPORT = 3, LAGFX_A64_WBW_OTHER = 4 };
void lagfx_a64_res_target_mode(lagfx_a64_rexec_t *x, int mode);
void lagfx_a64_res_rows_note(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint32_t y0, uint32_t y1);
void lagfx_a64_res_mark_written(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, int why);
const char *lagfx_a64_wbd_why_name(unsigned why);
const char *lagfx_a64_g1_why_name(unsigned why);   /* G1 (LAGFX_WB_G1) fallback reason names */
extern int lagfx_a64_test_g1_mutation;   /* tests only */
int lagfx_a64_wbd_mode(void);   /* LAGFX_WB_DIRTY as the write-back code reads it: 0, 1 or 2 */   /* run.wbd_full_why[] index -> name */

void lagfx_a64_res_note_pass_refused(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);   /* diagnostics: a pass targeting o was refused after target_begin */
extern VkImageUsageFlags lagfx_a64_test_drop_usage;   /* test hook, see arm64_resources.c */
VkImageLayout lagfx_a64_res_target_layout(const lagfx_a64_rexec_t *x, const lagfx_a64_obj_t *o);   /* attachment layout of one colour target (legacy: GENERAL only with INPUT_ATTACHMENT usage) */
bool lagfx_a64_res_target_fetch(const lagfx_a64_rexec_t *x, const lagfx_a64_obj_t *o);   /* legacy fetch: this target is a fetch slot (capable, usage, 1x) */
/* A host-visible storage buffer (zeroed, persistently mapped) owned by the exec and freed with it, e.g. an aligned copy of a misaligned buffer range. */
bool lagfx_a64_res_scratch(lagfx_a64_rexec_t *x, VkDeviceSize size, VkBuffer *buf, uint8_t **map);
/* A write to buffer b was recorded into THIS exec's command buffer (blit fill / copy, linear push, texture->buffer copy, shader-writable bind, tile kernel): at record time
 * the host mapping b->map still holds the bytes from before it, so a host copy of b would be stale. lagfx_a64_res_scratch_xfer is lagfx_a64_res_scratch for a buffer that is
 * filled by lagfx_a64_res_gather_record: the GPU copies b[off, off + len) into dst[0, len) after every earlier recorded GPU write and before any later read. The recorder must be
 * OUTSIDE a render pass. dst must come from lagfx_a64_res_scratch_xfer (or have been refreshed through this call before). */
bool lagfx_a64_res_gpu_pending(lagfx_a64_rexec_t *x, const lagfx_a64_obj_t *b);
bool lagfx_a64_res_scratch_xfer(lagfx_a64_rexec_t *x, VkDeviceSize size, VkBuffer *buf, uint8_t **map);
bool lagfx_a64_res_gather_record(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *b, uint64_t off, uint64_t len, VkBuffer dst);
/* ---- render replay capture support (arm64_capture.c, LAGFX_ARM64_DUMP_DATA=1 only: nothing here is called otherwise) ----
 * Snapshots are GPU copies recorded into the exec's command buffer (so they see what earlier execs and earlier passes of this exec rendered, never the stale CPU
 * mirror); the host reads them only after the fence signalled, from the finish hook. The recorder must be OUTSIDE a render pass (images are in GENERAL layout there). */
typedef struct { const uint8_t *data; uint64_t bytes, full, off; } lagfx_a64_snap_t;   /* data valid until the finish hook returns */
/* buffer bytes [off, off+min(max_bytes, length-off)) */
bool lagfx_a64_res_snap_buffer(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint64_t off, uint64_t max_bytes, lagfx_a64_snap_t *s);
/* texture: tight = level 0 / layer 0, rows packed (w*bpp); else the whole object in its guest (mirror) layout, prefix of max_bytes (needs guest pages: false otherwise) */
bool lagfx_a64_res_snap_texture(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, bool tight, uint64_t max_bytes, lagfx_a64_snap_t *s);
/* fn(ctx, true) runs once when the exec's fence signalled (before its resources are released, snapshots readable); fn(ctx, false) when the exec is dropped without that. */
void lagfx_a64_res_set_finish_hook(lagfx_a64_rexec_t *x, void (*fn)(void *ctx, bool done), void *ctx);
void lagfx_a64_res_set_finish_hook2(lagfx_a64_rexec_t *x, void (*fn)(void *ctx, bool done), void *ctx);   /* a second hook with the same contract (the first stays the capture's) */
void lagfx_a64_res_set_finish_hook3(lagfx_a64_rexec_t *x, void (*fn)(void *ctx, bool done), void *ctx);   /* a third one (compute dispatch capture, arm64_ccap.c); clears the exec's ccap slot before calling fn */
void *lagfx_a64_res_ccap_get(lagfx_a64_rexec_t *x);   /* per-exec compute capture context (NULL = none yet) */
void lagfx_a64_res_ccap_set(lagfx_a64_rexec_t *x, void *c);
/* rows [y0, y0 + rows) of level 0 of a 2D colour texture, tight rows (w * bpp); s->off = byte offset of y0 in the tight image, s->full = the whole tight image */
bool lagfx_a64_res_snap_texture_rows(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint32_t y0, uint32_t rows, lagfx_a64_snap_t *s);
/* the rectangle [x0, x0 + w) x [y0, y0 + h) of level 0 / layer 0, tight (w * bpp per row); compute capture margin bands only */
bool lagfx_a64_res_snap_texture_rect(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint32_t x0, uint32_t y0, uint32_t w, uint32_t h, lagfx_a64_snap_t *s);
/* Guest side description of a type-11 (mapped) texture for the compute capture (observation only, nothing is created or counted). x / ref name the texture entry of the exec's task; o may be NULL
 * (texture could not be made: the entry and the shell's surface descriptor are still read). ok = the entry was read; desc_n = bytes of the shell's descriptor (0 = none); desc[] = its first 128 bytes. */
typedef struct {
    bool ok; uint32_t mapping, tag, mtl_fmt, desc_w, desc_h, fourcc, desc_n; bool dec; uint32_t surf_w, surf_h, bpp, first_offset, plane; uint64_t row_bytes, alloc; uint8_t desc[128]; uint32_t desc_len;
    uint32_t c_first_offset, c_width, c_height; uint64_t c_row_bytes; bool c_dec;   /* '422f' only: the CbCr plane (plane 2); surf_* / first_offset / row_bytes then describe the Y plane (plane 1) */
    bool have_p541; uint64_t p541_y_bytes, p541_c_bytes; const uint8_t *p541_y, *p541_c;
} lagfx_a64_mapped_info_t;
bool lagfx_a64_res_mapped_info(lagfx_a64_rexec_t *x, uint32_t ref, lagfx_a64_obj_t *o, lagfx_a64_mapped_info_t *out);
/* The task entry's mirror object (NULL if never created); no side effects. For tests / diagnostics. */
lagfx_a64_obj_t *lagfx_a64_res_lookup(lagfx_protocol_t *p, uint32_t task, uint32_t ref);
lagfx_a64_obj_t *lagfx_a64_res_lookup_probe(lagfx_protocol_t *p, uint32_t task, uint32_t ref);   /* same answer, a root refusal is neither counted nor logged (prescan only) */
bool lagfx_fmt53_rawhalf(void);   /* LAGFX_FMT53_RAWHALF=1, default OFF */
bool lagfx_fmt53_auto(void);      /* LAGFX_FMT53_UINTVIEW=auto, default OFF: the numeric class of each binding picks the view (see lagfx_a64_res_sample_view_for_class) */
bool lagfx_fmt53_uintview(void);  /* LAGFX_FMT53_UINTVIEW=1, default OFF: R32_UINT view of the Metal-53 description (wins over rawhalf) */
const uint8_t *lagfx_a64_res_mapped_scratch_for_test(const lagfx_a64_obj_t *o, size_t *n);   /* test only: raw bits of a mapped 123 view after a dispatch */
/* Test / debug: level 0, layer 0 of a mirrored texture as linear rows (width*bpp) via a one-shot copy; false while an exec records / is pending. */
bool lagfx_a64_res_readback(lagfx_protocol_t *p, uint32_t task, uint32_t ref, void *dst, size_t dst_size, uint32_t *w, uint32_t *h);
/* Test / debug aid: reads one aspect of a single-sample depth / stencil mirror texture back (aspect 1 = depth: 4 bytes per texel, D32_SFLOAT or D32_SFLOAT_S8_UINT only; aspect 2 = stencil: 1 byte per texel). */
bool lagfx_a64_res_readback_ds(lagfx_protocol_t *p, uint32_t task, uint32_t ref, uint32_t aspect, void *dst, size_t dst_size, uint32_t *w, uint32_t *h);
#endif

/* Why a texture handle (task, ref) given to setFragmentTexture / setVertexTexture has no usable mirror texture. Classified from the guest's object table entry
 * (re-read, no side effects) and the memo of failed creations; LAGFX_A64_TEXWHY_COUNT in state.h must equal TEXWHY_COUNT. */
typedef enum {
    TEXWHY_SLOT_UNBOUND = 0,   /* no texture record (tag 114 / 129) named this slot since the encoder began (0 so a cleared table means this) */
    TEXWHY_SLOT_RANGE,         /* slot index >= 32 (A64_MAX_FB) or the shader's index is negative: the table cannot hold it */
    TEXWHY_RECORD_BAD,         /* the texture record's count was above the table size: the whole record was refused (counted bad_rec) */
    TEXWHY_REF_ZERO,           /* the record named ref 0 (a nil texture) */
    TEXWHY_NO_TABLE,           /* task unknown / object lists not set / ref beyond the object table length: the index is not in this exec's object table */
    TEXWHY_ENTRY_READ,         /* the table entry could not be read from guest memory */
    TEXWHY_ENTRY_EMPTY,        /* the entry is all zero / type 0: the guest has not filled it in (yet): texture created later than the draw, or already deleted */
    TEXWHY_NOT_TEXTURE,        /* the entry (or its mirror object) is a buffer */
    TEXWHY_UNKNOWN_TYPE,       /* entry type is not buffer / texture / linear texture / mapped texture (function, pipeline, sampler, heap, ...) */
    TEXWHY_NOT_MIRRORED,       /* a texture entry the mirror has no object for and no failed creation on record: not in any exec's resource list, or released by 0x25 / task drop */
    TEXWHY_TABLE_FULL,         /* creation refused: the mirror's object table is full */
    TEXWHY_C_PAYLOAD,          /* creation failed: payload unreadable or inconsistent (size, length, mip count) */
    TEXWHY_C_FORMAT,           /* creation failed: Metal pixel format has no Vulkan mapping in the table (compressed, packed 16 bit, ...) */
    TEXWHY_C_TYPE,             /* creation failed: texture type is not 2D / 2D array / 3D (cube, 1D, ...), or the linear-texture description tag is unknown */
    TEXWHY_C_MSAA,             /* creation failed: multisampled texture */
    TEXWHY_C_DIMS,             /* creation failed: zero or over-large extent, mip / layer count, depth-stencil shape */
    TEXWHY_C_VULKAN,           /* creation failed: the device refused the image / staging buffer (format features missing, allocation) */
    TEXWHY_C_LINEAR,           /* creation failed: linear texture whose buffer ref / row / offset is not usable */
    TEXWHY_C_MAPPED_NODESC,    /* creation failed: mapped texture whose display surface has no descriptor in the shell (surface not created yet / unknown mapping id) */
    TEXWHY_C_MAPPED_BAD,       /* creation failed: mapped texture whose surface does not decode / is not BGRA|RGhA / too large / image unusable / registry full */
    TEXWHY_COUNT
} lagfx_a64_texwhy_t;
typedef struct { lagfx_a64_texwhy_t why; uint32_t type, mtl_format, width, height, mapping; } lagfx_a64_texdiag_t;   /* type: object table entry type (0 unknown); the rest best effort from the payload (0 unknown) */
bool lagfx_a64_res_diagnose(lagfx_protocol_t *p, uint32_t task, uint32_t ref, lagfx_a64_texdiag_t *out);   /* classifies one unresolved texture ref; always fills out->why; false if nothing could be said (no mirror manager) */
const char *lagfx_a64_texwhy_name(unsigned why);
_Static_assert((int)TEXWHY_COUNT == LAGFX_A64_TEXWHY_COUNT, "state.h LAGFX_A64_TEXWHY_COUNT out of step with lagfx_a64_texwhy_t");

/* LAGFX_ARM64_EXEC=1 (read at every call). */
bool lagfx_a64_res_enabled(void);

lagfx_a64_rexec_t *lagfx_a64_res_begin(lagfx_protocol_t *p, uint32_t task, const uint8_t *res, uint32_t nres);
/* Same, and remembers the mirror flags that recording may change so lagfx_a64_res_abort can put them back. */
lagfx_a64_rexec_t *lagfx_a64_res_begin_undoable(lagfx_protocol_t *p, uint32_t task, const uint8_t *res, uint32_t nres);
/* Discards an exec that was begun undoable and has not been ended: no submit, command buffer freed, mirror flags restored, x freed. */
void              lagfx_a64_res_abort(lagfx_a64_rexec_t *x);
lagfx_a64_obj_t  *lagfx_a64_res_object(lagfx_a64_rexec_t *x, uint32_t ref);
/* The TEXWHY_* of the newest recorded failed creation of `ref` in this exec's task (TEXWHY_NOT_MIRRORED when none is recorded). Used to tell a refused multisample texture from other missing refs. */
unsigned          lagfx_a64_res_fail_why(lagfx_a64_rexec_t *x, uint32_t ref);
void              lagfx_a64_res_blit_segment(lagfx_a64_rexec_t *x, const uint8_t *body, uint32_t len);
lagfx_a64_status_t lagfx_a64_res_end(lagfx_a64_rexec_t *x);   /* x is freed unless PENDING */
/* Polls the pending exec of this protocol (waits at most wait_ms; 0 = just check). DONE also when nothing is pending. While pending, begin() returns NULL. */
lagfx_a64_status_t lagfx_a64_res_poll(lagfx_protocol_t *p, uint32_t wait_ms);
extern int lagfx_a64_test_hook;   /* tests only (see arm64_resources.c) */
extern int lagfx_a64_test_wbd_mutation;   /* tests only: dirty-row band mutation (see arm64_resources.c) */
int  lagfx_a64_test_ms_down_pending(lagfx_protocol_t *p, uint32_t mapping);   /* tests only */
void lagfx_a64_test_hung_release(lagfx_protocol_t *p);   /* tests only: signal the tracked fences */
bool lagfx_a64_test_hung_untracked(lagfx_protocol_t *p);   /* tests only */
uint32_t lagfx_a64_test_hung_count(lagfx_protocol_t *p);   /* tests only: timed-out one-shot submits whose fence has not been seen signalled (their objects are not freed meanwhile) */
int  lagfx_a64_test_ms_rb_allocated(lagfx_protocol_t *p, uint32_t mapping);   /* tests only: 1 if the surface owns a LAGFX_GPU_READBACK buffer */
void lagfx_a64_test_ms_force_pending(lagfx_protocol_t *p, uint32_t mapping);  /* tests only */
void              lagfx_a64_res_life_log(lagfx_protocol_t *p);   /* LAGFX_RES_LIFE=1: g7-res-life lines (writer / reader / upload / download history per texture object) */
uint32_t          lagfx_a64_res_display_swap(lagfx_protocol_t *p);   /* LAGFX_ARM64_MAPPED_WRITEBACK=swap: pay the owed mapped surfaces (before a display command is forwarded) */
bool              lagfx_a64_res_is_pending(lagfx_protocol_t *p);
bool              lagfx_a64_res_swap_parked(lagfx_protocol_t *p);   /* a display-swap write-back copy was submitted and its fence has not been seen signalled: the guest pages do not hold that frame yet */
uint32_t          lagfx_a64_res_present_idle(lagfx_protocol_t *p);   /* from the shell's completion timer: pays surfaces still owed to the guest (the last frame before the guest goes quiet); never waits; LAGFX_PRESENT_IDLE=0 off */
bool              lagfx_a64_res_owed_or_parked(lagfx_protocol_t *p);   /* a mapped surface is owed to the guest or a swap copy is parked */
/* Classifies the surface a display swap names (call after lagfx_a64_res_display_swap, before the command is forwarded). Returns a mask of LAGFX_A64_DSP_*; no side effects. */
#define LAGFX_A64_DSP_RESOLVED 1u   /* the mapping id has a mirror surface */
#define LAGFX_A64_DSP_GPU      2u   /* ... that holds meaningful pixels (host_valid) */
#define LAGFX_A64_DSP_WRITTEN  4u   /* ... and the guest's pages are current (no flag-2 render since the last write-back / upload) */
uint32_t          lagfx_a64_res_display_note(lagfx_protocol_t *p, uint64_t mapping);
/* Counts one ARM64 display command (ops 1 / 2 / 8) into p->diag2.disp: op seen, and for a swap whether its surface resolved / holds GPU pixels / is current in the guest. */
/* Diagnostics only: size, fourcc, Metal format number and VkFormat number of the mirror surface for `mapping` (false: none). */
bool              lagfx_a64_res_display_owner(lagfx_protocol_t *p, uint64_t mapping, uint32_t *task);
bool              lagfx_a64_res_display_info(lagfx_protocol_t *p, uint64_t mapping, uint32_t *w, uint32_t *h, uint32_t *fourcc, uint32_t *mtl_format, int32_t *vk_format);
void              lagfx_a64_display_count(lagfx_protocol_t *p, const lagfx_cmd_header_t *hdr);

/* Task teardown (CmdDeleteTask): the task's mirror objects go; their Vulkan objects are freed only after any exec that may use them has finished. */
void lagfx_a64_res_drop_task(lagfx_protocol_t *p, uint32_t task);
/* An exec is recording or its fence has not signalled. */
bool lagfx_a64_res_busy(lagfx_protocol_t *p);
/* live (in the table), created and destroyed mirror objects (destroyed counts real frees, not parked ones). */
void lagfx_a64_res_counts(lagfx_protocol_t *p, uint32_t *live, uint64_t *created, uint64_t *destroyed);
/* Mirror objects of one task currently in the table (read-only; the caller holds the exec lock). Diagnostics only (redef_obs). */
uint32_t lagfx_a64_res_task_live(lagfx_protocol_t *p, uint32_t task);

/* ARM64 + LAGFX_ARM64_EXEC=1 only (else returns false and the dispatcher behaves as before): 0x35 / 0x3e SYNCHRONIZE {task,count,refs}: host-valid objects
 * are written to the guest pages and no longer stale; 0x34 INVALIDATE {task,count,{ref, host invalid, host valid, guest invalid, guest valid}}: flips
 * host_valid / guest_stale; 0x3f purgeable hint: counted, bytes stay. Returns true if the command was consumed (the caller still completes the stamp).
 * Guest memory is touched only through shell.read_memory / write_memory (the shell has no separate 'DMA written' notification). */
bool lagfx_a64_resource_cmd(lagfx_protocol_t *p, const lagfx_cmd_header_t *hdr);
/* 0x25 in arm64 mode removed a ref from the task's object set: drop its mirror too. */
void lagfx_a64_res_forget(lagfx_protocol_t *p, uint32_t task, uint32_t ref);
/* LAGFX_ARM64_MAPPED_RELEASE=1 (default off): mapper op 2 (IOSurface unmap) of `mapping`. Thread-safe, takes no lock: 1 queued, 0 ignored (switch off), -1 queue full. See arm64_resources.c ms_rel_apply. */
int lagfx_a64_res_mapping_released(lagfx_protocol_t *p, uint32_t mapping);
/* Diagnostics: the mapped write-back in progress on this thread (thread-local, lock-free), and the last write-back generation handed out (racy read). */
typedef struct { uint32_t mapping, mgen, task, ref, ev; uint64_t wgen, gen, execs; } lagfx_a64_write_ctx_t;
bool lagfx_a64_res_write_context(lagfx_a64_write_ctx_t *out);
uint64_t lagfx_a64_res_down_gen(lagfx_protocol_t *p);

/* Download the listed (already host_valid) objects to the guest pages and clear their stale mark. Returns how many were written. */
/* Called by the existing blit dispatch (src/handlers/compute/blit_inner_ops.c) in arm64 mode for opcodes 0x12c-0x12f, 0x132 (== tags 300-303, 306). */
int lagfx_a64_blit_op(lagfx_protocol_t *p, uint32_t tag, const uint8_t *payload, size_t len);

uint32_t lagfx_a64_res_sync_to_guest(lagfx_protocol_t *p, uint32_t task, const uint32_t *refs, uint32_t n);

void lagfx_a64_res_test_flush(lagfx_protocol_t *p);   /* test hook: the flush a finished exec performs (frees parked dead objects, retries limbo) */
const lagfx_a64_stats_t *lagfx_a64_res_stats(lagfx_protocol_t *p);   /* never NULL */
void lagfx_a64_res_destroy(lagfx_protocol_t *p);                     /* safe on NULL / nothing allocated */
size_t lagfx_a64_res_worig_line(char *buf, size_t cap);   /* write-origin totals "g7-wb-origin: ..." (0: switch off); periodic and at shutdown */
size_t lagfx_a64_res_mirror_line(lagfx_protocol_t *p, char *buf, size_t cap);   /* the shutdown stats line "g7-res-mirror: ..." incl. the process-wide remap_guard_* counters; 0 = no mirror */
void lagfx_a64_remap_guard_stats(uint64_t out[4]);   /* process-wide remap catch-up guard counters: hashes, bytes hashed, blocked (guest wrote the new pages: old image not written), hash failures */

#endif
