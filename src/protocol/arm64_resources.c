/*
 * libapplegfx-vulkan — ARM64 exec: guest-memory-backed object mirror + Blit executor. See arm64_resources.h for the rules.
 * SPDX-License-Identifier: MIT
 */
#include "arm64_hold.h"
#include "arm64_completion.h"
#include <pthread.h>
#include "vulkan/render_pass.h"
#include "half_census.h"
#include "arm64_resources.h"
#include "arm64_exec_decode.h"
#include "display_diag.h"
#include "../device.h"
#include "../common/le.h"
#include "../common/log.h"
#include "../common/write_tag.h"
#include "../vulkan/command.h"
#include "../vulkan/devinfo.h"
#include "../vulkan/format_caps.h"
#include "arm64_msaa.h"
#include "arm64_blit_glue.h"
#include "../vulkan/render_target.h"
#include "../vulkan/surface_writeback.h"
#include "../vulkan/planar422.h"
#include "../vulkan/gpu_readback.h"
#include "../translate/blit_encoder.h"
#include "../translate/mip_gen.h"
#include "../handlers/compute/blit_inner_ops.h"
#include "opcodes.h"

#include <stdlib.h>
#include <string.h>
#include "arm64_capture_rec.h"
#include "redef_obs.h"
/* resource-history hook (LAGFX_RES_HISTORY): free when off (one flag test), see arm64_capture.c lagfx_a64_reshist */
#define RH_EV(ev, o, ...) do { if (lagfx_a64_reshist_on()) lagfx_a64_reshist((ev), (o)->task, (o)->ref, (o)->gen, (int)(o)->format, (o)->width, (o)->height, __VA_ARGS__); } while (0)


bool lagfx_a64_res_enabled(void) {
    const char *e = getenv("LAGFX_ARM64_EXEC");
    return e && e[0] == '1' && e[1] == 0;
}

/* EXPERIMENT (default off): write a mapped display surface back to the guest after every exec that rendered into it (flag 2), not only on flag 4 / a
 * synchronize. Apple's GPU shares memory with the guest, so a rendered surface is visible without a copy; here nothing reaches the guest unless told. Whether the
 * real guest relies on this is unverified — hence the switch. */
static bool mapped_wb_on_render(void) {
    const char *e = getenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    return e && e[0] == '1' && e[1] == 0;
}
/* EXPERIMENT (default off), =swap: a surface a flag-2 exec rendered into is only marked OWED; the write-back to the guest happens when a display command
 * arrives (lagfx_a64_res_display_swap), so many execs per frame cost one copy. Exclusive with the immediate mode above (=1), which stays for comparison. */
static bool mapped_wb_on_swap(void) {
    const char *e = getenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    return e && !strcmp(e, "swap");
}

const char *lagfx_a64_texwhy_name(unsigned why) {
    static const char *const nm[TEXWHY_COUNT] = { "slot_unbound", "slot_range", "record_bad", "ref_zero", "no_table", "entry_read", "entry_empty", "not_texture", "unknown_type", "not_mirrored",
        "table_full", "c_payload", "c_format", "c_type", "c_msaa", "c_dims", "c_vulkan", "c_linear", "c_mapped_nodesc", "c_mapped_bad" };
    return why < TEXWHY_COUNT ? nm[why] : "?";
}

#ifndef LAGFX_HAVE_VULKAN
/* No Vulkan: nothing can be executed. */
lagfx_a64_rexec_t *lagfx_a64_res_begin(lagfx_protocol_t *p, uint32_t task, const uint8_t *res, uint32_t nres) { (void)p; (void)task; (void)res; (void)nres; return NULL; }
lagfx_a64_rexec_t *lagfx_a64_res_begin_undoable(lagfx_protocol_t *p, uint32_t task, const uint8_t *res, uint32_t nres) { (void)p; (void)task; (void)res; (void)nres; return NULL; }
void lagfx_a64_res_abort(lagfx_a64_rexec_t *x) { (void)x; }
lagfx_a64_obj_t *lagfx_a64_res_object(lagfx_a64_rexec_t *x, uint32_t ref) { (void)x; (void)ref; return NULL; }
void lagfx_a64_res_blit_segment(lagfx_a64_rexec_t *x, const uint8_t *body, uint32_t len) { (void)x; (void)body; (void)len; }
lagfx_a64_status_t lagfx_a64_res_end(lagfx_a64_rexec_t *x) { (void)x; return LAGFX_A64_FAILED; }
lagfx_a64_status_t lagfx_a64_res_poll(lagfx_protocol_t *p, uint32_t w) { (void)p; (void)w; return LAGFX_A64_DONE; }
bool lagfx_a64_res_is_pending(lagfx_protocol_t *p) { (void)p; return false; }
bool lagfx_a64_res_swap_parked(lagfx_protocol_t *p) { (void)p; return false; }
bool lagfx_a64_test_hung_untracked(lagfx_protocol_t *p) { (void)p; return false; }
uint32_t lagfx_a64_test_hung_count(lagfx_protocol_t *p) { (void)p; return 0; }
void lagfx_a64_test_hung_release(lagfx_protocol_t *p) { (void)p; }
uint32_t lagfx_a64_res_display_swap(lagfx_protocol_t *p) { (void)p; return 0; }
void lagfx_a64_res_life_log(lagfx_protocol_t *p) { (void)p; }
size_t lagfx_a64_res_worig_line(char *buf, size_t cap) { (void)buf; (void)cap; return 0; }
uint32_t lagfx_a64_res_present_idle(lagfx_protocol_t *p) { (void)p; return 0; }
bool lagfx_a64_res_owed_or_parked(lagfx_protocol_t *p) { (void)p; return false; }
uint32_t lagfx_a64_res_display_note(lagfx_protocol_t *p, uint64_t mapping) { (void)p; (void)mapping; return 0; }
bool lagfx_a64_res_display_owner(lagfx_protocol_t *p, uint64_t mapping, uint32_t *task) { (void)p; (void)mapping; (void)task; return false; }
bool lagfx_a64_res_display_info(lagfx_protocol_t *p, uint64_t mapping, uint32_t *w, uint32_t *h, uint32_t *fourcc, uint32_t *mtl_format, int32_t *vk_format) { (void)p; (void)mapping; (void)w; (void)h; (void)fourcc; (void)mtl_format; (void)vk_format; return false; }
int lagfx_a64_blit_op(lagfx_protocol_t *p, uint32_t tag, const uint8_t *payload, size_t len) { (void)p; (void)tag; (void)payload; (void)len; return 0; }
uint32_t lagfx_a64_res_sync_to_guest(lagfx_protocol_t *p, uint32_t task, const uint32_t *refs, uint32_t n) { (void)p; (void)task; (void)refs; (void)n; return 0; }
bool lagfx_a64_resource_cmd(lagfx_protocol_t *p, const lagfx_cmd_header_t *hdr) { (void)p; (void)hdr; return false; }
/* stub build: no manager */
void lagfx_a64_res_note_pass_refused(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) { (void)x; (void)o; }
void lagfx_a64_res_test_flush(lagfx_protocol_t *p) { (void)p; }
void lagfx_a64_res_forget(lagfx_protocol_t *p, uint32_t task, uint32_t ref) { (void)p; (void)task; (void)ref; }
int lagfx_a64_res_mapping_released(lagfx_protocol_t *p, uint32_t mapping) { (void)p; (void)mapping; return 0; }
bool lagfx_a64_res_write_context(lagfx_a64_write_ctx_t *out) { (void)out; return false; }
uint64_t lagfx_a64_res_down_gen(lagfx_protocol_t *p) { (void)p; return 0; }
void lagfx_a64_res_drop_task(lagfx_protocol_t *p, uint32_t task) { (void)p; (void)task; }
bool lagfx_a64_res_busy(lagfx_protocol_t *p) { (void)p; return false; }
void lagfx_a64_res_counts(lagfx_protocol_t *p, uint32_t *l, uint64_t *c, uint64_t *d) { (void)p; if (l) *l = 0; if (c) *c = 0; if (d) *d = 0; }
uint32_t lagfx_a64_res_task_live(lagfx_protocol_t *p, uint32_t task) { (void)p; (void)task; return 0; }
lagfx_a64_obj_t *lagfx_a64_res_lookup(lagfx_protocol_t *p, uint32_t task, uint32_t ref) { (void)p; (void)task; (void)ref; return NULL; }
lagfx_a64_obj_t *lagfx_a64_res_lookup_probe(lagfx_protocol_t *p, uint32_t task, uint32_t ref) { (void)p; (void)task; (void)ref; return NULL; }
const uint8_t *lagfx_a64_res_mapped_scratch_for_test(const lagfx_a64_obj_t *o, size_t *n) { (void)o; if (n) *n = 0; return NULL; }
bool lagfx_a64_res_diagnose(lagfx_protocol_t *p, uint32_t task, uint32_t ref, lagfx_a64_texdiag_t *o) { (void)p; (void)task; (void)ref; if (o) memset(o, 0, sizeof *o); return false; }
bool lagfx_a64_res_prepare_sampled(lagfx_a64_rexec_t *x, uint32_t ref) { (void)x; (void)ref; return false; }
void lagfx_a64_res_sync_linear(lagfx_a64_rexec_t *x) { (void)x; }
bool lagfx_a64_res_linear_fresh(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) { (void)x; (void)o; return false; }
void lagfx_a64_res_buf_written(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *b) { (void)x; (void)b; }
void lagfx_a64_res_tex_written(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) { (void)x; (void)o; }
void lagfx_a64_res_target_mode(lagfx_a64_rexec_t *x, int mode) { (void)x; (void)mode; }
void lagfx_a64_res_rows_note(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint32_t y0, uint32_t y1) { (void)x; (void)o; (void)y0; (void)y1; }
void lagfx_a64_res_mark_written(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, int why) { (void)x; (void)o; (void)why; }
const char *lagfx_a64_wbd_why_name(unsigned why) { (void)why; return "?"; }
const char *lagfx_a64_g1_why_name(unsigned why) { (void)why; return "?"; }
int lagfx_a64_test_g1_mutation;
static lagfx_a64_stats_t g_zero;
const lagfx_a64_stats_t *lagfx_a64_res_stats(lagfx_protocol_t *p) { (void)p; return &g_zero; }
void lagfx_a64_res_destroy(lagfx_protocol_t *p) { (void)p; }
#else

#define MAX_OBJS 4096u
#define MAX_TMP  64u

typedef struct { lagfx_protocol_t *p; lagfx_a64_stats_t st; lagfx_a64_obj_t **objs; uint32_t n, cap; lagfx_a64_rexec_t *cur;      /* recording */
    lagfx_a64_rexec_t *pending;  /* submitted, fence not signalled yet: its resources stay alive and untouched */
    lagfx_a64_obj_t **limbo; uint32_t nlimbo, caplimbo;   /* whole objects whose framebuffers could not be proven idle (vkDeviceWaitIdle failed): kept intact, retried later, never half-destroyed */
    uint64_t limbo_parked, limbo_reclaimed, limbo_leaked;
    lagfx_a64_obj_t **dead; uint32_t ndead, capdead;   /* replaced / forgotten / dropped while an exec was recording or in flight: freed after its fence signalled */
    bool quiet_kinds;            /* begin(): refs of the resource list that are not buffers/textures (pipelines...) are not 'bad objects' */
    struct lagfx_a64_msurf **ms; uint32_t nms;   /* shared surface images of type 11 mapped textures, newest last (not owning: an entry leaves when its last object is freed) */
    VkFence *hung; uint32_t nhung, caphung; bool hung_untracked;   /* fences of one-shot submits (object creation, sync_to_guest, readback) whose bounded wait TIMED OUT: the work may still run on the objects it touched, so nothing is freed until they signalled (hung_busy probes) */
    VkFence failf[8]; uint32_t nfailf;   /* fences of execs whose wait FAILED (res_end / res_poll): never destroyed while the work may still run; destroyed by lagfx_a64_res_destroy only once the queue was proven idle (or the driver reported the device lost). More than 8 stay leaked */
    uint64_t sw_gen;   /* write-back generation of the parked swap copy */
    uint64_t sw_t0;    /* CLOCK_MONOTONIC ns when the parked swap copy was submitted (hard-timeout start) */
    bool sw_dead;      /* the parked swap copy exceeded the GPU hard timeout: FAULT entered, nothing it touches is freed/reused, never reported as written back */
    uint64_t ms_gen_seq;   /* creation generations of mapped surfaces (write-back audit) */
    struct { bool used, idset; uint32_t mapping, plane, w, h, fourcc, mgen, np, first; uint64_t pl, alloc, row, hash; } tomb[64]; uint32_t tomb_next;   /* LAGFX_ARM64_MAPPED_RELEASE=1: released mappings (ring of 64), so a surface re-created over the SAME descriptor after the last object was freed (0x25) is born released */
    uint64_t idle_last_ns;   /* CLOCK_MONOTONIC ns of the last idle flush attempt (lagfx_a64_res_present_idle rate limit) */
    VkCommandBuffer sw_cb; VkFence sw_fence; struct lagfx_a64_msurf *sw_sel[256]; uint32_t sw_n;   /* a display-swap write-back whose GPU copy has not been seen finished: its images / staging buffers are in use */
    uint64_t down_gen_seq;       /* last write-back generation handed out: one per exec / sync / swap copy (a mapped surface's down_gen names the recording its staging bytes belong to) */
    uint64_t epoch;              /* bumped by every exec begin / sync: a mapped surface is uploaded / read back at most once per epoch */
    lagfx_a64_texwhy_t mk_why;   /* why the last obj_make returned NULL (TEXWHY_*; 0 = not a texture failure) */
    uint64_t txf[LAGFX_A64_TXF_COUNT];   /* texture format decisions by reason (LAGFX_A64_TXF_*), lagfx_a64_res_texfmt_count */
    struct { uint32_t task, ref, entry[3]; uint32_t why; } fail[128]; uint32_t nfail;   /* memo of the newest failed creations (ring), keyed by (task, ref, entry): lagfx_a64_res_diagnose */
} mgr2_t;
int lagfx_a64_test_wbd_mutation;   /* tests only (never from env / protocol input): 0 off, 1 the dirty-row band loses its last row, 2 its first row (mutation check of tests/wb-dirty-unit.c) */
int lagfx_a64_test_hook;   /* tests only: 1 = the next swap submit fails, 2 = the next swap fence check reports a timeout without looking, 3 = the next exec submit fails, 4 = the next mapped write-back finish finds the descriptor unreadable, 20 = the next exec completion first receives the unmap of every mapped surface it lists, 5 = the next exec fence wait (res_end) fails (device lost), 6 = the next res_poll fence check fails, 7 = the next exec fence wait (res_end) times out and stays timed out (hook becomes 10) until the test sets it back to 0 or to 6, 8 = the next sync_to_guest submit fails, 9 = the next sync_to_guest wait is not DONE, 13 = the swap copy fence never signals (stays until the test resets it). Plain global, default 0, set by tests only (never from env or protocol input) */
#define MRUN(p) ((p)->diag2.exec.run)
/* mapped_unsupported with its site (g7-gpu-run mapped_unsup_site[k]: 0 descriptor does not decode, 1 re-made size/format (find), 2 same (bind), 3 payload unreadable, 4 id > 32 bit, 5 too large, 6 table full, 7 alloc, 8 create_image, 9 usage, 10 alloc ms, 11 ms init) */
#define MAPUNS(p, k) do { MRUN(p).mapped_unsupported++; MRUN(p).mapped_unsup_site[(k)]++; } while (0)
/* LAGFX_FMT53_RAWHALF=1 (default OFF): a Metal-53 (R32Uint) description of a BGRA8 mapped surface is sampled as the LOW 16 BITS OF THE TEXEL READ AS A HALF (Apple A17 Pro P1 measurement, 5 texels, not a Metal guarantee):
 * the image is made MUTABLE_FORMAT and the binding gets an R16G16_SFLOAT view (little endian: component 0 = the low 16 bits) with the swizzle (R, 0, 0, 0). Alpha is 0 where Apple measured half 0x0001 = 5.96e-8.
 * Only descriptions with mtl_format 53 on such a surface; every other binding and every other module is untouched. Read at every call. */
bool lagfx_fmt53_uintview(void) { const char *v = getenv("LAGFX_FMT53_UINTVIEW"); return v && v[0] == '1' && !v[1]; }
/* LAGFX_FMT53_UINTVIEW=1 (default OFF): the same mutable-format mechanism, but the Metal-53 (R32Uint) description gets an R32_UINT view of the BGRA8 mirror image: the texel's 32 bits
 * (little endian word of the 4 surface bytes B,G,R,A = A<<24|R<<16|G<<8|B) read as an UNSIGNED INTEGER, for a guest kernel that reads the texture as texture2d<uint> (the S26 VTMTS integer kernel,
 * lib c77834ba..., whose translated SPIR-V now has an unsigned-integer sampled image). Wins over LAGFX_FMT53_RAWHALF when both are set. Only mtl_format 53 on a plane-0 BGRA8 mapped surface. */
/* LAGFX_FMT53_UINTVIEW=auto (default OFF; 1 = forced R32_UINT, 0 / unset = off, both unchanged): the numeric class of each BINDING decides (lagfx_a64_res_sample_view_for_class): an unsigned-integer image gets the R32_UINT view, a float image the
 * ordinary BGRA8 UNORM view; signed-integer, unknown class and integer-with-unnormalized-sampler are REFUSED (that dispatch / draw only; no fallback, no conversion). The surface is MUTABLE_FORMAT as with =1. RAWHALF is ignored in auto. */
bool lagfx_fmt53_auto(void) { const char *v = getenv("LAGFX_FMT53_UINTVIEW"); return v && !strcmp(v, "auto"); }
bool lagfx_fmt53_rawhalf(void) { const char *v = getenv("LAGFX_FMT53_RAWHALF"); return !lagfx_fmt53_uintview() && !lagfx_fmt53_auto() && v && v[0] == '1' && !v[1]; }
/* the format of the Metal-53 view the current switches ask for (VK_FORMAT_UNDEFINED: none) */
static VkFormat fmt53_view_format(void) { return lagfx_fmt53_uintview() || lagfx_fmt53_auto() ? VK_FORMAT_R32_UINT : lagfx_fmt53_rawhalf() ? VK_FORMAT_R16G16_SFLOAT : VK_FORMAT_UNDEFINED; }
static bool hung_busy(mgr2_t *m);
#define BUSY(m) ((m)->cur || (m)->pending || (m)->sw_fence || hung_busy(m))
#define MAX_MS 256u
#define OT(m) ((m)->p->diag2.exec.pipe)   /* object table counters */
#define MKFAIL(w) do { m->mk_why = (w); } while (0)

/* One guest display surface (mapping id) mirrored as ONE device image + a host-visible staging buffer in the guest's pixel layout (tight rows, w * h * 4 bytes).
 * Every mapped-texture object (any ref / task) naming the same mapping id and size holds a reference; host_valid / guest_stale are the surface's, not the object's. */
typedef struct lagfx_a64_msurf {
    mgr2_t *m;
    uint32_t mapping, w, h, refs, fourcc, bpp, mtl_fmt, plane;   /* plane: 0 = a whole BGRA / RGhA surface, 1 / 2 = the Y / CbCr plane of a '422f' surface (its own image + staging, in the plane's tight row layout) */   /* mtl_fmt: the Metal pixel format number of the guest description (diagnostics only) */
    VkFormat format; VkImageUsageFlags usage;
    VkImage img; VkDeviceMemory img_mem;
    VkBuffer stage; VkDeviceMemory stage_mem; uint8_t *stage_map;
    /* RGBA32Uint (mtl_format 123) ShaderWrite view of a BGRA8 surface (lagfx_a64_res_mapped_view): a w/4 x h R32G32B32A32_UINT image and a tight w*h*4 byte scratch buffer, created on first use, freed with the surface */
    bool m16; VkImageView v53;   /* image made MUTABLE_FORMAT for the Metal-53 raw-half view (LAGFX_FMT53_RAWHALF=1); the view, lazily */
    VkImage vimg; VkDeviceMemory vimg_mem; VkImageView vview; VkBuffer vbuf; VkDeviceMemory vbuf_mem; uint8_t *vbuf_map; bool vbad;
    bool host_valid, guest_stale, down_pending, owed, id_set;
    uint64_t id_pend;   /* identity of a re-mapped descriptor whose write-back was dropped once (0 none): seen again by the next finish = adopted (ms_finish_down) */
    uint64_t pend_hash; /* content hash (ms_pages_hash) of the pending new pages at the FIRST sighting: the confirming sighting writes the GPU image there only if they still hold exactly that (nothing the guest wrote since) */
    uint8_t wb_retries;   /* consecutive failed write-backs of this surface (re-owed each time, up to WB_RETRY_MAX); reset by a successful one */
    uint64_t refused_gen;   /* exec generation in which a pass targeting this surface was refused (render_begin failed) */
    uint64_t up_epoch, down_epoch, down_gen;   /* down_gen: the exec / sync / swap copy that recorded the pending image -> staging copy (0 = none) */
    struct lagfx_rb_slot *rb;   /* LAGFX_GPU_READBACK=1 only (LAGFX_WB_VERIFY alone does not allocate it): the independent GPU copy of the image (gpu_readback.h); NULL while off */
    uint8_t *p541_y, *p541_c;   /* plane == MS_PLANE_RGB541 only: tight copies of the guest's Y (w * h) and CbCr (2 * ceil(w / 2) * h) planes, the input of the conversion into stage_map */
    uint64_t p541_wgen, p541_skip_gen;   /* exec generation last counted in p541_write_use / p541_writes_not_written_back (once per surface and exec) */
    uint64_t id_pl, id_alloc, id_row, id_hash; uint32_t id_first, id_np;   /* which guest pages the mirror was last taken from (the descriptor has no generation): a different page list = the guest re-mapped it */
    /* dirty-row write-back (LAGFX_WB_DIRTY; docs/writeback-dirty-region.md). INVARIANT while dall is false: staging == image on every row outside [dy0, dy1) (and the guest pages hold those rows from the last
     * pull / write-back unless the guest CPU changed them). dall (no such knowledge: new surface, remap, failed write-back, undo, a writer that cannot be bounded) forces the next copy to cover every row. */
    bool dall; uint8_t dall_why;   /* dall_why: first WBD_* reason since the last full baseline */
    uint32_t dy0, dy1;             /* hull of the rows recorded GPU work may have written since the last successful write-back / pull ([dy0, dy1), empty when dy0 >= dy1) */
    uint32_t down_y0, down_y1; bool down_all;   /* the rows the pending image -> staging copy covers (down_all: every row) */
    uint64_t wa_list_hash;   /* page-list hash the audit last measured the layout of */
    uint64_t wgen;     /* creation generation (write-back audit key: an id re-used after the surface was freed is another generation) */
    uint32_t wcause;   /* write-back audit (wb_audit.h): LAGFX_PERF_WBC_* bits of what touched the surface since its last successful write-back; always maintained, behaviour-neutral */
    /* G1 (LAGFX_WB_G1=1, default off; docs/g1-writeback-findings.md): what the guest pages held right after the last successful write-back, to prove a later copy would write the same bytes */
    bool g1_valid, down_skip; uint64_t g1_hash, g1_wgen, g1_ident; VkImage g1_img;
    uint8_t *wsh; bool wsh_ok;   /* LAGFX_WB_DIRTY_DIFF=1 (with LAGFX_WB_DIRTY=1): the bytes the last successful write-back left in the guest pages; valid only while no pull / remap / failed copy happened since (ms_wsh_drop) */
    uint8_t *shadow; bool vchk, vfull; uint32_t vy0, vy1;   /* LAGFX_WB_DIRTY=2 only: copy of the staging bytes before this copy and the band it is checked against */
    /* LAGFX_ARM64_MAPPED_RELEASE=1 (default off): the guest unmapped the IOSurface (mapper op 2, lagfx_arm64_mapping_released). mgen = per-mapping generation (1 at creation, +1 each time a released surface is
     * seen re-registered with another descriptor / page list). rel = released: no write-back goes to the guest pages until the descriptor read at record / finish / pull differs from rel_id (the identity
     * the mirror held at the release: the pages the host would have written). Never set with the switch off: rel stays false and every guard below is one load of it. */
    uint8_t ev;   /* diagnostics only, never read by the library's decisions (lagfx_arm64_write_context): 1 an object over this surface was removed by 0x25, 2 by a task drop (0x20), 4 rebuilt after a REDEFINE (root changed) */
    bool rel, rel_id_set; uint32_t mgen, rel_gen, rel_id_first, rel_id_np; uint64_t rel_id_pl, rel_id_alloc, rel_id_row, rel_id_hash;
} msurf_t;
static bool ms_rel_blocked(lagfx_protocol_t *p, msurf_t *ms);
static void ms_rel_drain(mgr2_t *m);
/* context of the mapped write-back in progress on this thread (lagfx_arm64_write_context): set around the guest-memory stores of ms_finish_down, read by the shell's write_memory */
static __thread struct { bool on; uint32_t mapping, mgen, task, ref, ev; uint64_t wgen, gen, execs; } g_wbctx;
static __thread uint32_t g_fin_task, g_fin_ref;   /* the object of the exec_finish loop iteration that calls ms_finish_down (0 / 0 elsewhere) */
#define MS_PLANE_RGB541 3u   /* msurf_t.plane / lagfx_guest_surface_t.plane: BOTH planes of a '422f' surface as one RGB image (Metal pixel format 541, opt-in; see the block above ms_desc_541) */

/* ---- dirty-row write-back (LAGFX_WB_DIRTY=1: band copies; =2: verify only, copies stay full; default off). See docs/writeback-dirty-region.md. ---- */
enum {   /* reasons a copy covers the whole surface (msurf_t.dall_why / run.wbd_full_why[]) and the sites that mark the whole surface written */
    WBD_NONE = 0, WBD_BASELINE,      /* no full download / pull since the surface was made */
    WBD_REMAP,                       /* the guest re-mapped the surface (identity changed at a write-back) */
    WBD_FAILED,                      /* a write-back failed (descriptor unreadable, transfer failed, swap copy not submitted): owed again */
    WBD_UNDO,                        /* the exec was undone (a64_undo): its pull / copies are gone */
    WBD_STALE_NO_WRITE,              /* the exec's list said the GPU changes the surface (flag 2) but no tracked writer ran */
    WBD_W_TARGET,                    /* target_begin outside the bounded colour-attachment path (resolve target, tile resume ...) */
    WBD_W_LOADOP,                    /* colour attachment whose load action is Clear / DontCare: the whole render area is written */
    WBD_W_STORAGE,                   /* a storage-image view was asked for (compute, fragment storage write, tile kernel) */
    WBD_W_BLIT,                      /* blit / copy into the texture */
    WBD_W_RESOLVE,                   /* multisample resolve copy into the texture */
    WBD_W_LISTED,                    /* lagfx_a64_res_tex_written (compute list) */
    WBD_W_VIEWPORT,                  /* a draw whose viewport / scissor could not be bounded */
    WBD_CLEAN_SYNC,                  /* nothing tracked, nothing owed (an explicit sync / flag 4 of an unchanged surface): copied in full unless LAGFX_WB_DIRTY_SKIP_CLEAN=1 */
    WBD_COUNT
};
const char *lagfx_a64_wbd_why_name(unsigned w) {
    static const char *const nm[WBD_COUNT] = { "none", "baseline", "remap", "failed_writeback", "undo", "stale_no_tracked_write", "target_unbounded", "load_not_load", "storage_view", "blit", "resolve_copy", "tex_written", "viewport_unbounded", "clean_sync" };
    return w < WBD_COUNT ? nm[w] : "?";
}
static int wbd_mode(void) {
    const char *e = getenv("LAGFX_WB_DIRTY");
    return e && (e[0] == '1' || e[0] == '2') && !e[1] ? e[0] - '0' : 0;
}
int lagfx_a64_wbd_mode(void) { return wbd_mode(); }   /* perf snapshot (src/protocol/perf_snapshot.c) */
/* opt-in (default off, only with LAGFX_WB_DIRTY=1, never with G1): a full staging -> guest copy writes only the row runs whose bytes differ from what the last write-back left in the guest pages */
static bool wbd_diff_on(void) { const char *e = getenv("LAGFX_WB_DIRTY_DIFF"); return e && e[0] == '1' && !e[1] && wbd_mode() == 1; }
static bool g1_on(void) { const char *e = getenv("LAGFX_WB_G1"); return e && e[0] == '1' && !e[1]; }
static bool g1_recheck_on(void) { const char *e = getenv("LAGFX_WB_G1_RECHECK"); return !(e && e[0] == '0' && !e[1]); }   /* default on with G1; =0: no second hash at the finish (cheaper, the guest-write window of ms_finish_down stays) */
int lagfx_a64_test_g1_mutation;   /* tests only (never from env / protocol input): 0 off, else one safety condition of g1_check is skipped (1 baseline, 2 dirty/dall, 3 stale, 4 pending, 5 identity, 6 plane, 7 guest hash, 8 WB_DIRTY=2 bypass, 9 finish re-check off, 10 baseline taken from the guest pages again); the tests must notice */
enum { G1_SKIP = 0, G1_NO_BASELINE, G1_DIRTY, G1_STALE_UNTRACKED, G1_PENDING, G1_IDENTITY, G1_PLANE, G1_DESC, G1_HASH_UNREADABLE, G1_GUEST_CHANGED, G1_WBD_VERIFY, G1_COUNT };
const char *lagfx_a64_g1_why_name(unsigned w) {
    static const char *const nm[G1_COUNT] = { "skipped", "no_baseline", "dirty_or_unknown", "stale_no_tracked_write", "copy_pending", "identity_changed", "plane", "descriptor_unreadable", "guest_hash_unreadable", "guest_changed", "wbd_verify_mode" };
    return w < G1_COUNT ? nm[w] : "?";
}
static bool wbd_skip_clean(void) { const char *e = getenv("LAGFX_WB_DIRTY_SKIP_CLEAN"); return e && e[0] == '1' && !e[1]; }
/* the surface's image may differ from its staging copy on every row (or nothing is known): the next copy is a full one */
static unsigned wbd_why_cause(unsigned why) {   /* the write-back audit cause of a writer reason (failure / baseline reasons are not writers: -1) */
    switch (why) {
    case WBD_W_TARGET: case WBD_W_VIEWPORT: return LAGFX_PERF_WBC_OTHER_TARGET;
    case WBD_W_LOADOP: return LAGFX_PERF_WBC_FB_CLEAR;
    case WBD_W_STORAGE: case WBD_W_LISTED: return LAGFX_PERF_WBC_COMPUTE;
    case WBD_W_BLIT: return LAGFX_PERF_WBC_BLIT_DST;
    case WBD_W_RESOLVE: return LAGFX_PERF_WBC_RESOLVE;
    default: return ~0u;
    }
}
static void ms_mark_all(msurf_t *ms, unsigned why) {
    if (!ms || ms->plane == MS_PLANE_RGB541) return;
    { const unsigned wc = wbd_why_cause(why); if (wc != ~0u) ms->wcause |= 1u << wc; }
    if (why == WBD_BASELINE || why == WBD_REMAP || why == WBD_FAILED || why == WBD_UNDO) ms->wsh_ok = false;   /* nothing is known about the guest pages any more */
    if (!ms->dall) ms->dall = true, ms->dall_why = (uint8_t)why;
}
static void ms_mark_rows(msurf_t *ms, uint32_t y0, uint32_t y1) {
    if (!ms || ms->plane == MS_PLANE_RGB541) return;
    ms->wcause |= 1u << LAGFX_PERF_WBC_FB_DRAW;
    if (ms->dall) return;
    if (y1 > ms->h) y1 = ms->h;
    if (y0 >= y1) return;
    if (ms->dy0 >= ms->dy1) ms->dy0 = y0, ms->dy1 = y1;
    else { if (y0 < ms->dy0) ms->dy0 = y0; if (y1 > ms->dy1) ms->dy1 = y1; }
}
/* staging == image == guest on every row now (a pull) or staging == image and the guest got the rows (a full / covering write-back) */
static void ms_baseline(msurf_t *ms) { ms->dall = false, ms->dall_why = 0, ms->dy0 = ms->dy1 = 0; }

static mgr2_t *mgr_get(lagfx_protocol_t *p, bool create) {
    if (!p->a64_res && create) { p->a64_res = calloc(1, sizeof(mgr2_t)); if (p->a64_res) ((mgr2_t *)p->a64_res)->p = p; }
    return p->a64_res;
}

static struct lagfx_vk_state *vk_of(lagfx_protocol_t *p) {
    lagfx_device_t *dev = p ? (lagfx_device_t *)p->dev : NULL;
    return dev && dev->vk && dev->vk->initialized && dev->vk->device != VK_NULL_HANDLE && dev->vk->cmd_pool != VK_NULL_HANDLE ? dev->vk : NULL;
}

/* ---- Vulkan helpers ---- */

static uint32_t mem_type(struct lagfx_vk_state *vk, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(vk->phys_device, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

/* host-visible, coherent, persistently mapped buffer (zeroed) */
static bool make_buf(struct lagfx_vk_state *vk, VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer *b, VkDeviceMemory *m, uint8_t **map) {
    *b = VK_NULL_HANDLE, *m = VK_NULL_HANDLE, *map = NULL;
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(vk->device, &bi, NULL, b) != VK_SUCCESS) { *b = VK_NULL_HANDLE; return false; }
    VkMemoryRequirements rq;
    vkGetBufferMemoryRequirements(vk->device, *b, &rq);
    VkPhysicalDeviceMemoryProperties pmp;
    vkGetPhysicalDeviceMemoryProperties(vk->phys_device, &pmp);
    uint32_t mt = lagfx_vk_pick_staging_type(&pmp, rq.memoryTypeBits);   /* CACHED preferred: the capture / write-back path READS this memory on the CPU */
    lagfx_vk_devinfo_note_staging(vk->phys_device, mt, rq.memoryTypeBits, size, (uint32_t)usage);   /* diagnostic only: logs the chosen type once per distinct index */
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size, .memoryTypeIndex = mt };
    void *mp = NULL;
    if (mt == UINT32_MAX || vkAllocateMemory(vk->device, &ai, NULL, m) != VK_SUCCESS) { *m = VK_NULL_HANDLE; goto fail_buf; }
    if (vkBindBufferMemory(vk->device, *b, *m, 0) != VK_SUCCESS || vkMapMemory(vk->device, *m, 0, VK_WHOLE_SIZE, 0, &mp) != VK_SUCCESS || !mp) goto fail_mem;
    memset(mp, 0, (size_t)size);
    *map = mp;
    return true;
fail_mem:
    vkFreeMemory(vk->device, *m, NULL);
fail_buf:
    vkDestroyBuffer(vk->device, *b, NULL);
    *b = VK_NULL_HANDLE, *m = VK_NULL_HANDLE;
    return false;
}

static void free_buf(struct lagfx_vk_state *vk, VkBuffer b, VkDeviceMemory m) {
    if (b) vkDestroyBuffer(vk->device, b, NULL);
    if (m) vkFreeMemory(vk->device, m, NULL);   /* freeing unmaps */
}

static uint64_t wait_ns(void) {
    const char *e = getenv("LAGFX_GPU_WAIT_MS");
    long ms = e ? strtol(e, NULL, 10) : 0;
    return (uint64_t)(ms > 0 ? ms : 2000) * 1000000ull;
}

/* Submit one command buffer with a fresh fence. Failure here is a real failure (nothing is in flight): the fence is destroyed. */
static bool submit_fence(struct lagfx_vk_state *vk, mgr2_t *m, VkCommandBuffer cb, VkFence *out) {
    VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    *out = VK_NULL_HANDLE;
    if (lagfx_vk_device_lost(vk)) {   /* nothing new goes to a lost device: no fence, no submit, and one line per 1024 refusals (a lost run used to log 56k identical lines) */
        static unsigned lost_refused;
        m->st.gpu_fail++;
        const unsigned nref = __atomic_add_fetch(&lost_refused, 1, __ATOMIC_RELAXED);   /* the value this thread produced: no plain read of the shared counter */
        if (((nref - 1u) & 1023u) == 0)
            LAGFX_WARN("arm64 exec: device lost, submit refused (this line: every 1024th refusal, %u so far)", nref);
        return false;
    }
    VkResult r = vkCreateFence(vk->device, &fi, NULL, out);
    if (r != VK_SUCCESS) { m->st.gpu_fail++; *out = VK_NULL_HANDLE; return false; }
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    r = lagfx_vk_queue_submit(vk, &si, *out);
    if (r != VK_SUCCESS) { m->st.gpu_fail++; vkDestroyFence(vk->device, *out, NULL); *out = VK_NULL_HANDLE; LAGFX_WARN("arm64 exec: vkQueueSubmit failed (%d)", (int)r); return false; }
    return true;
}

/* fence wait whose duration is counted for the readback diagnostic (gpu_readback.h: only submissions that carried a readback copy; a no-op while LAGFX_GPU_READBACK is off) */
static lagfx_vk_wait_result_t rb_wait(struct lagfx_vk_state *vk, VkFence f, uint64_t ns) {
    uint64_t t0 = lagfx_rb_enabled() ? lagfx_wbv_now_ns() : 0;
    lagfx_vk_wait_result_t r = lagfx_vk_wait_bounded(vk, f, ns);
    if (t0) lagfx_rb_note_wait(lagfx_wbv_now_ns() - t0, r == LAGFX_VK_WAIT_OK);
    return r;
}

/* One-shot (object creation): submit + bounded wait. Returns LAGFX_A64_DONE only if the GPU finished; on PENDING/FAILED-after-submit *cb is set to NULL
 * and the fence is leaked, because the work may still be in flight (callers must then leak whatever the command buffer touches). Wait timeout: LAGFX_GPU_WAIT_MS. */
static lagfx_a64_status_t submit_wait(struct lagfx_vk_state *vk, mgr2_t *m, VkCommandBuffer *cb) {
    VkFence f;
    if (!submit_fence(vk, m, *cb, &f)) return LAGFX_A64_FAILED;
    uint64_t t0 = lagfx_rb_enabled() ? lagfx_wbv_now_ns() : 0;
    VkResult r = lagfx_vk_wait_fences(vk, 1, &f, VK_TRUE, wait_ns());
    if (t0) lagfx_rb_note_wait(lagfx_wbv_now_ns() - t0, r == VK_SUCCESS);
    const bool oom_hook = lagfx_a64_test_hook == 12;   /* test: like 11, and the tracking array cannot grow */
    if (oom_hook && r != VK_SUCCESS) lagfx_a64_test_hook = 0;   /* a REAL timeout (blocked queue): consume the hook here */
    if ((lagfx_a64_test_hook == 11 || oom_hook) && r == VK_SUCCESS) {   /* test: a hung one-shot = a timeout whose tracked fence is NOT signalled until lagfx_a64_test_hung_release */
        VkFenceCreateInfo f2i = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; VkFence f2;
        lagfx_a64_test_hook = 0;
        if (vkCreateFence(vk->device, &f2i, NULL, &f2) == VK_SUCCESS) { vkDestroyFence(vk->device, f, NULL); f = f2; r = VK_TIMEOUT; }
    }
    if (r == VK_SUCCESS) { vkDestroyFence(vk->device, f, NULL); return LAGFX_A64_DONE; }
    *cb = VK_NULL_HANDLE;
    if (r == VK_TIMEOUT) {   /* the work may still be running: keep the fence, and let nothing it touched be freed until it signals (hung_busy) */
        m->st.gpu_timeout++;
        if (m->nhung == m->caphung) { VkFence *n = oom_hook ? NULL : realloc(m->hung, (m->caphung ? m->caphung * 2u : 8u) * sizeof *n); if (n) m->hung = n, m->caphung = m->caphung ? m->caphung * 2u : 8u; }
        if (m->nhung < m->caphung && !oom_hook) m->hung[m->nhung++] = f;
        else m->hung_untracked = true;   /* out of memory: the fence stays leaked AND the work is still unaccounted for, so everything stays busy until the queue is seen idle (hung_busy) */
        return LAGFX_A64_PENDING;
    }
    m->st.gpu_fail++;
    LAGFX_WARN("arm64 exec: vkWaitForFences failed (%d)", (int)r);
    return LAGFX_A64_FAILED;
}

/* true while a timed-out one-shot submit is not known to have finished. A signalled (or device-lost: nothing runs) fence is retired here; the queue is serial, so an old fence that is still
 * unsignalled behind a newer one cannot happen, but each is probed on its own anyway. Object release / flush / readback all go through BUSY(), so they park instead of freeing. */
static bool hung_busy(mgr2_t *m) {
    struct lagfx_vk_state *vk = vk_of(m->p);
    if (m->hung_untracked) {   /* an untracked timed-out one-shot: only a bounded queue-idle observation proves it finished */
        if (!vk || lagfx_vk_wait_idle_bounded(vk, 1)) m->hung_untracked = false;
    }
    if (!m->nhung) return m->hung_untracked;
    uint32_t keep = 0;
    for (uint32_t i = 0; i < m->nhung; i++) {
        VkResult r = vk ? lagfx_vk_fence_status_raw(vk, m->hung[i], 0) : VK_SUCCESS;   /* (the raw status poll honours the test seam) */
        if (r == VK_ERROR_DEVICE_LOST) lagfx_vk_mark_device_lost(vk);   /* the latch: every other path that sees DEVICE_LOST sets it, so no new GPU work is recorded or submitted from here on */
        /* finished = SUCCESS (signalled) or DEVICE_LOST (nothing runs any more). NOT_READY and every other error (e.g. OUT_OF_HOST_MEMORY) prove nothing: the fence is kept and the objects stay parked */
        if (r != VK_SUCCESS && r != VK_ERROR_DEVICE_LOST) { m->hung[keep++] = m->hung[i]; continue; }
        if (vk) vkDestroyFence(vk->device, m->hung[i], NULL);
    }
    m->nhung = keep;
    return keep > 0 || m->hung_untracked;
}
bool lagfx_a64_test_hung_untracked(lagfx_protocol_t *p) { mgr2_t *m = p ? p->a64_res : NULL; return m && m->hung_untracked; }
uint32_t lagfx_a64_test_hung_count(lagfx_protocol_t *p) { mgr2_t *m = p ? p->a64_res : NULL; return m ? m->nhung : 0; }
void lagfx_a64_test_hung_release(lagfx_protocol_t *p) {   /* tests: signal every tracked fence (an empty submit on the serial queue), then wait for it */
    mgr2_t *m = p ? p->a64_res : NULL; struct lagfx_vk_state *vk = vk_of(p);
    for (uint32_t i = 0; m && vk && i < m->nhung; i++) { VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO }; if (vkQueueSubmit(vk->graphics_queue, 1, &si, m->hung[i]) == VK_SUCCESS) vkWaitForFences(vk->device, 1, &m->hung[i], VK_TRUE, 5000000000ull); }
}

static bool cb_begin(struct lagfx_vk_state *vk, VkCommandBuffer *cb) {
    if (lagfx_vk_cmdbuf_alloc(vk, cb) != LAGFX_OK) return false;
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    if (vkBeginCommandBuffer(*cb, &bi) != VK_SUCCESS) { lagfx_vk_cmdbuf_free(vk, *cb); *cb = VK_NULL_HANDLE; return false; }
    return true;
}

static void barrier(VkCommandBuffer cb) {
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
                           .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

/* After a copy whose destination the HOST reads once the fence has signalled: the transfer writes become available to / visible for host reads
 * (srcStage TRANSFER / TRANSFER_WRITE -> dstStage HOST / HOST_READ, the docs.vulkan.org "CPU read back" pattern). A fence wait alone is an execution dependency only.
 * Recorded in addition to barrier(), never instead of it. */
static void host_barrier(mgr2_t *m, VkCommandBuffer cb) {
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    if (m && m->p) MRUN(m->p).wb_host_barriers_recorded++;
}

/* ---- Metal pixel formats we mirror: ONE table (src/vulkan/pixfmt.c), the device's probe (lagfx_vk_state::pixcap) decides what is created ----
 * (src/vulkan/iosurface.c's mapper only knows 70/80 and falls back to BGRA8, so it cannot be used for guest textures.) The two private tables of earlier rounds (k_fmt: 45 colour values,
 * k_dfmt: 5 depth / stencil values) are gone; tests/arm64-texfmt-unit.c keeps a verbatim copy of them as the oracle that every one of those 50 values still resolves to the same VkFormat / bpp.
 * Depth / stencil: Metal 250 252 253 255 260 textures are device images only (render attachments): no guest copy, upload, write-back, blit or sampling (all refused, counted as bad_object by
 * the callers). 255 is macOS-only in Metal and optional in Vulkan: the row's fallback is D32_SFLOAT_S8_UINT (a superset of the 24-bit unorm range), also when the device probe says D24S8 cannot be
 * an attachment; Stencil8 (253) falls back to a combined format the same way (stencil bits identical). Not textures: 261 / 262 (stencil views of a combined texture), 240 / 241 (422, needs a
 * sampler conversion), PVRTC and XR (no Vulkan equivalent): refused, counted per reason (lagfx_a64_res_texfmt_count). Nothing is ever replaced by BGRA8. */

static const uint16_t k_legacy_mtl[] = { 1, 10, 11, 12, 13, 14, 20, 22, 23, 24, 25, 30, 31, 32, 33, 34, 53, 54, 55, 60, 62, 63, 64, 65, 70, 71, 72, 73, 74, 80, 81, 90, 92, 93,
    103, 104, 105, 110, 112, 113, 114, 115, 123, 124, 125, 250, 252, 253, 255, 260 };   /* the Metal numbers of the old k_fmt + k_dfmt (no Vulkan formats here: those come from pixfmt) */

static bool cls_compressed(int cls) { return cls == LAGFX_PIXCLS_BC || cls == LAGFX_PIXCLS_ETC2 || cls == LAGFX_PIXCLS_ASTC; }
static bool cls_ds(int cls) { return cls == LAGFX_PIXCLS_DEPTH || cls == LAGFX_PIXCLS_STENCIL || cls == LAGFX_PIXCLS_DEPTHSTENCIL; }

bool lagfx_a64_res_texfmt(const lagfx_pixcap_t *caps, uint32_t mtl, bool linear, lagfx_a64_texfmt_t *out) {
    memset(out, 0, sizeof *out);
    out->refusal = -1, out->status = -1, out->vk = VK_FORMAT_UNDEFINED;
    const lagfx_pixfmt_info_t *i = lagfx_pixfmt_find(mtl);
    if (!i) { out->refusal = LAGFX_A64_TXF_REF_UNKNOWN; return false; }
    for (size_t k = 0; k < sizeof k_legacy_mtl / sizeof *k_legacy_mtl; k++) if (k_legacy_mtl[k] == mtl) out->legacy = true;
    VkFormatFeatureFlags need = 0;
    switch (i->cls) {
    case LAGFX_PIXCLS_UNSUPPORTED: out->refusal = LAGFX_A64_TXF_REF_NO_VULKAN; return false;
    case LAGFX_PIXCLS_YUV: out->refusal = LAGFX_A64_TXF_REF_YUV; return false;
    case LAGFX_PIXCLS_STENCIL_VIEW: out->refusal = LAGFX_A64_TXF_REF_STENCIL_VIEW; return false;
    case LAGFX_PIXCLS_COLOR: need = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT; break;   /* what create_image requires of every colour image (the mirror copies guest bytes) */
    case LAGFX_PIXCLS_PACKED16: case LAGFX_PIXCLS_BC: case LAGFX_PIXCLS_ETC2: case LAGFX_PIXCLS_ASTC:   /* not in the old tables: these exist to be sampled, so a device that cannot sample them refuses them */
        need = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT; break;
    default: need = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT; break;
    }
    if (linear && i->cls != LAGFX_PIXCLS_COLOR && i->cls != LAGFX_PIXCLS_PACKED16) { out->refusal = LAGFX_A64_TXF_REF_LINEAR_CLASS; return false; }
    lagfx_pixfmt_res_t r;
    const bool ok = lagfx_pixfmt_resolve(caps, mtl, need, &r);
    out->status = r.status;
    if (!ok) { out->refusal = r.status == LAGFX_PIXRES_DEVICE_LACKS ? LAGFX_A64_TXF_REF_DEVICE_LACKS : r.status == LAGFX_PIXRES_UNSUPPORTED ? LAGFX_A64_TXF_REF_NO_VULKAN : LAGFX_A64_TXF_REF_UNKNOWN; return false; }
    out->vk = r.vk, out->compressed = cls_compressed(i->cls), out->block_w = i->block_w, out->block_h = i->block_h;
    if (cls_ds(i->cls)) out->ds_aspects = (uint8_t)(((i->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? 1u : 0u) | ((i->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ? 2u : 0u)), out->bpp = 4;   /* bpp only keeps divisions safe: no guest copy is ever made */
    else out->bpp = i->block_bytes;
    return true;
}

static const char *const k_txf_name[LAGFX_A64_TXF_COUNT] = { "created_legacy", "created_new", "refused_unknown_format", "refused_no_vulkan_equivalent", "refused_yuv422", "refused_stencil_view",
    "refused_device_lacks", "refused_block_layout", "refused_linear_class", "writeback_refused_compressed", "readback_refused_compressed" };
const char *lagfx_a64_res_texfmt_name(int which) { return which >= 0 && which < LAGFX_A64_TXF_COUNT ? k_txf_name[which] : "?"; }

/* The VkFormats the mirror can create (every row that resolves on an unprobed device), with their Metal numbers: the list the capability report (g7-fmtcap) and the format tests walk.
 * Returns the total count; copies at most `cap` entries. */
size_t lagfx_a64_res_format_list(VkFormat *vk, uint32_t *mtl, size_t cap) {
    size_t n = 0;
    for (size_t i = 0; i < lagfx_pixfmt_count(); i++) {
        const lagfx_pixfmt_info_t *r = lagfx_pixfmt_at(i);
        lagfx_a64_texfmt_t f;
        if (!lagfx_a64_res_texfmt(NULL, r->mtl, false, &f)) continue;
        if (n < cap) { if (vk) vk[n] = f.vk; if (mtl) mtl[n] = r->mtl; }
        n++;
    }
    return n;
}

/* ---- object lifetime ---- */

static void msurf_unref(struct lagfx_vk_state *vk, msurf_t *ms) {
    if (!ms || --ms->refs) return;
    mgr2_t *m = ms->m;
    for (uint32_t i = 0; m && i < m->nms; i++) if (m->ms[i] == ms) { memmove(&m->ms[i], &m->ms[i + 1], (m->nms - i - 1u) * sizeof *m->ms); m->nms--; break; }
    if (ms->img) vkDestroyImage(vk->device, ms->img, NULL);
    if (ms->img_mem) vkFreeMemory(vk->device, ms->img_mem, NULL);
    free_buf(vk, ms->stage, ms->stage_mem);
    if (ms->v53) vkDestroyImageView(vk->device, ms->v53, NULL);
    if (ms->vview) vkDestroyImageView(vk->device, ms->vview, NULL);
    if (ms->vimg) vkDestroyImage(vk->device, ms->vimg, NULL);
    if (ms->vimg_mem) vkFreeMemory(vk->device, ms->vimg_mem, NULL);
    free_buf(vk, ms->vbuf, ms->vbuf_mem);
    lagfx_rb_slot_free(vk, &ms->rb);
    free(ms->p541_y); free(ms->p541_c); free(ms->shadow); free(ms->wsh);
    free(ms);
}

/* A view the legacy backend used as a framebuffer attachment is referenced by the render-pass cache's VkFramebuffers: they must be forgotten BEFORE the view (and the image / memory behind it) is
 * destroyed, or the cache fills up (framebuffer cache full (1024) -> every later pass refused, S8: 749 draws) and a recycled view handle could match a stale framebuffer.
 * When the device cannot be proven idle for one of the views (forget DEFERRED) the WHOLE object is parked in limbo (retried on later flushes and at shutdown, leaked only if still not provable): its views, image, memory and shared surface stay alive together;
 * destroying the image under a kept view / framebuffer would be worse than the leak. Returns false in that case. */
static bool forget_views(struct lagfx_vk_state *vk, const lagfx_a64_obj_t *o) {
    const VkImageView v[9] = { o->view, o->sview, o->view3, o->mview, o->aview, o->rview[0].v, o->rview[1].v, o->rview[2].v, o->rview[3].v };
    bool ok = true;
    for (unsigned i = 0; i < 9u; i++) if (v[i] && lagfx_vk_render_forget_view(vk, v[i]) == LAGFX_FORGET_DEFERRED) ok = false;
    return ok;
}

/* Returns false (object untouched, still fully valid) when its framebuffers could not be proven idle: the caller parks it in the limbo list. */
static bool obj_free(struct lagfx_vk_state *vk, lagfx_a64_obj_t *o) {
    if (!o) return true;
    if (!forget_views(vk, o)) return false;
    if (o->ms) {   /* the image belongs to the shared surface */
        if (o->view) vkDestroyImageView(vk->device, o->view, NULL);
        msurf_unref(vk, o->ms);
        free(o->porg); free(o);
        return true;
    }
    if (o->view) vkDestroyImageView(vk->device, o->view, NULL);
    if (o->sview) vkDestroyImageView(vk->device, o->sview, NULL);
    if (o->stview) vkDestroyImageView(vk->device, o->stview, NULL);
    if (o->view3) vkDestroyImageView(vk->device, o->view3, NULL);
    if (o->mview) vkDestroyImageView(vk->device, o->mview, NULL);
    if (o->aview) vkDestroyImageView(vk->device, o->aview, NULL);
    for (unsigned i = 0; i < 4u; i++) if (o->rview[i].v) vkDestroyImageView(vk->device, o->rview[i].v, NULL);
    if (o->img) vkDestroyImage(vk->device, o->img, NULL);
    if (o->img_mem) vkFreeMemory(vk->device, o->img_mem, NULL);
    free_buf(vk, o->buf, o->buf_mem);
    free(o->porg); free(o);
    return true;
}

/* free, or park in limbo when the device could not be proven idle */
static void obj_free_m(mgr2_t *m, struct lagfx_vk_state *vk, lagfx_a64_obj_t *o) {
    if (!o || obj_free(vk, o)) return;
    if (m->nlimbo == m->caplimbo) {
        uint32_t nc = m->caplimbo ? m->caplimbo * 2u : 8u;
        lagfx_a64_obj_t **n = realloc(m->limbo, nc * sizeof *n);
        if (!n) { m->limbo_leaked++; LAGFX_ERR("arm64 res: object task=%u ref=%u leaked (limbo list cannot grow: out of memory)", o->task, o->ref); free(o->porg); free(o); return; }
        m->limbo = n, m->caplimbo = nc;
    }
    m->limbo[m->nlimbo++] = o; m->limbo_parked++; m->st.limbo_parked = m->limbo_parked; m->st.limbo_live = m->nlimbo;
    LAGFX_ERR("arm64 res: object task=%u ref=%u parked (framebuffers not proven idle); retried later", o->task, o->ref);
}
/* retry parked objects; stops at the first failure (the device is still not idle-able: do not pay a WaitIdle per object) */
static void limbo_retry(mgr2_t *m, struct lagfx_vk_state *vk) {
    if (!m->nlimbo || !vk) return;
    uint32_t keep = 0; bool failed = false;
    for (uint32_t i = 0; i < m->nlimbo; i++) {
        lagfx_a64_obj_t *o = m->limbo[i];
        if (!failed && obj_free(vk, o)) { m->limbo_reclaimed++; continue; }
        failed = true; m->limbo[keep++] = o;
    }
    m->nlimbo = keep;
    m->st.limbo_parked = m->limbo_parked; m->st.limbo_reclaimed = m->limbo_reclaimed; m->st.limbo_leaked = m->limbo_leaked; m->st.limbo_live = m->nlimbo;
}
static bool pending_wait(struct lagfx_vk_state *vk, mgr2_t *m);
/* The shutdown stats line of the resource mirror ("g7-res-mirror: ..."), also callable by tests. Fields after the mirror's own: remap_guard_* = the remap catch-up guard (ms_pages_hash / ms_pend_untouched, see "remap catch-up guard"),
 * PROCESS-WIDE totals (one counter set for every protocol / VM of the process, not reset per protocol):
 *   remap_guard_hashes       page hashes taken (first sightings + confirming sightings of a re-mapped display surface)
 *   remap_guard_hash_mib     MiB of guest pixel bytes those hashes read (the guard's only cost, a remap event only)
 *   remap_guard_blocked      confirming sightings where the new pages no longer held the first-sighting bytes: the guest had written them, the old GPU image was NOT written over them (the guard "fired")
 *   remap_guard_hash_failed  hashes that could not read the pages (the surface is then not made pending / is treated as guest-written)
 * Returns the length (0: no mirror). */
size_t lagfx_a64_res_mirror_line(lagfx_protocol_t *p, char *buf, size_t cap) {
    mgr2_t *m = p ? p->a64_res : NULL;
    if (!m || !buf || !cap) return 0;
    uint64_t rg[4];
    lagfx_a64_remap_guard_stats(rg);
    int n = snprintf(buf, cap, "g7-res-mirror: execs=%llu uploads=%llu unlisted_rereads=%llu unlisted_reread_mib=%.1f upload_mib=%.1f upload_ms_total=%.1f upload_ms_max=%.2f pages_skipped=%llu pages_copied=%llu life_hash_calls=%llu remap_guard_hashes=%llu remap_guard_hash_mib=%.1f remap_guard_blocked=%llu remap_guard_hash_failed=%llu",
                     (unsigned long long)m->st.execs, (unsigned long long)m->st.uploads, (unsigned long long)m->st.unlisted_rereads, (double)m->st.unlisted_reread_bytes / 1048576.0, (double)m->st.upload_bytes / 1048576.0, (double)m->st.upload_ns / 1e6, (double)m->st.upload_max_ns / 1e6, (unsigned long long)m->st.upload_pages_skipped, (unsigned long long)m->st.upload_pages_copied, (unsigned long long)m->st.life_hash_calls,
                     (unsigned long long)rg[0], (double)rg[1] / 1048576.0, (unsigned long long)rg[2], (unsigned long long)rg[3]);
    return n < 0 ? 0 : (size_t)n < cap ? (size_t)n : cap - 1;
}
void lagfx_a64_res_destroy(lagfx_protocol_t *p) {
    if (!p || !p->a64_res) return;
    mgr2_t *m = p->a64_res;
    { char ml[512]; if (lagfx_a64_res_mirror_line(p, ml, sizeof ml) > 0) LAGFX_LOG("%s", ml); }
    { char ol[640]; if (lagfx_a64_res_worig_line(ol, sizeof ol) > 0) LAGFX_LOG("%s", ol); }
    struct lagfx_vk_state *vk = vk_of(p);
    bool busy = m->pending != NULL || m->sw_fence != VK_NULL_HANDLE;
    const bool hung = hung_busy(m);   /* a timed-out one-shot: its objects may still be in use */
    if (busy && vk) {   /* give an unfinished exec one bounded chance; else leak its objects rather than free what the GPU may still use */
        if (!m->pending || pending_wait(vk, m)) busy = false;
        if (!busy && m->sw_fence && lagfx_vk_wait_bounded(vk, m->sw_fence, 0) != LAGFX_VK_WAIT_OK) busy = true;
    }
    if (hung && hung_busy(m)) busy = true;
    if (!busy && vk) {   /* BOUNDED (was an unbounded vkDeviceWaitIdle): a timed-out earlier submit whose fence was dropped is not tracked above, and on a driver whose fence never signals the shutdown would hang here for ever; if the queue is not idle, leak like the other busy cases */
        const char *we = getenv("LAGFX_VK_SHUTDOWN_IDLE_MS");
        if (!lagfx_vk_wait_idle_bounded(vk, we && *we ? (uint32_t)strtoul(we, NULL, 10) : 2000u)) { busy = true; LAGFX_ERR("arm64 res: queue still busy at shutdown: objects leaked, not destroyed under running work"); }
    }
    if (!busy && vk && m->sw_fence) { vkDestroyFence(vk->device, m->sw_fence, NULL); if (m->sw_cb) lagfx_vk_cmdbuf_free(vk, m->sw_cb); m->sw_fence = VK_NULL_HANDLE, m->sw_cb = VK_NULL_HANDLE; }   /* an abandoned swap copy (its fence was waited for above) */
    if (m->nfailf || busy) fprintf(stderr, "DBG res_destroy nfailf=%u busy=%d vk=%p nhung=%u\n", m->nfailf, (int)busy, (void*)vk, m->nhung);
    for (uint32_t i = 0; vk && !busy && i < m->nfailf; i++) vkDestroyFence(vk->device, m->failf[i], NULL);   /* the queue was proven idle above (or the device is lost: nothing runs): the failed execs' work is over */
    for (uint32_t i = 0; i < m->n; i++) { if (vk && !busy) obj_free_m(m, vk, m->objs[i]); else if (!vk) free(m->objs[i]); }
    for (uint32_t i = 0; i < m->ndead; i++) { if (vk && !busy) obj_free_m(m, vk, m->dead[i]); else if (!vk) free(m->dead[i]); }
    if (vk && !busy) limbo_retry(m, vk);
    for (uint32_t i = 0; i < m->nlimbo; i++) { m->limbo_leaked++; LAGFX_ERR("arm64 res: object task=%u ref=%u leaked at shutdown (device could not be proven idle)", m->limbo[i]->task, m->limbo[i]->ref); free(m->limbo[i]); }
    free(m->limbo);
    free(m->hung);   /* (fences still unsignalled at shutdown stay leaked with the device) */
    free(m->dead);
    free(m->objs);
    free(m->ms);
    free(m);
    p->a64_res = NULL;
}

const lagfx_a64_stats_t *lagfx_a64_res_stats(lagfx_protocol_t *p) {
    static lagfx_a64_stats_t zero;
    mgr2_t *m = p ? p->a64_res : NULL;
    return m ? &m->st : &zero;
}

/* An object leaves the table (replaced entry, 0x25, task teardown): its Vulkan objects may still be referenced by the command buffer being recorded or by
 * a submission whose fence has not signalled, so they are parked and destroyed only after that fence signalled (exec_finish / destroy). */
static void ms_pay_last(mgr2_t *m, struct lagfx_vk_state *vk, lagfx_a64_obj_t *o);
static void obj_release(mgr2_t *m, struct lagfx_vk_state *vk, lagfx_a64_obj_t *o) {
    if (!o) return;
    OT(m).obj_destroyed++; if (OT(m).obj_live) OT(m).obj_live--;
    ms_pay_last(m, vk, o);   /* the last object over a surface the GPU rendered into and the guest was not told (owed): the frame goes to the guest pages before the mirror goes */
    if (BUSY(m)) {
        OT(m).obj_deferred++;
        if (m->ndead == m->capdead) {
            uint32_t nc = m->capdead ? m->capdead * 2u : 16u;
            lagfx_a64_obj_t **n = realloc(m->dead, nc * sizeof *n);
            if (!n) return;   /* cannot park it: leaking beats freeing under the GPU */
            m->dead = n, m->capdead = nc;
        }
        m->dead[m->ndead++] = o;
        m->st.deferred_frees++;
        return;
    }
    obj_free_m(m, vk, o);
    m->st.destroyed++;
}
static void dead_flush(mgr2_t *m, struct lagfx_vk_state *vk) {
    if (BUSY(m)) return;
    uint32_t i = 0;
    for (; i < m->ndead; i++) {
        ms_pay_last(m, vk, m->dead[i]);   /* released while an exec was in flight: the exec's result is owed now */
        if (BUSY(m)) break;               /* the copy did not finish in the bounded wait: nothing it touches is freed */
        obj_free_m(m, vk, m->dead[i]); m->st.destroyed++;
    }
    if (i < m->ndead) memmove(m->dead, m->dead + i, (m->ndead - i) * sizeof *m->dead);
    m->ndead -= i;
    if (!BUSY(m)) limbo_retry(m, vk);
}

static bool is_tex3d(const lagfx_a64_obj_t *o) { return o->img_type == VK_IMAGE_TYPE_3D; }
static uint32_t lvl_dim(uint32_t v, uint32_t l) { v >>= l; return v ? v : 1u; }

/* The FNV hash of the first 4 KiB is a LAGFX_RES_LIFE / reshist diagnostic: only compute it when one of them is on (it is ~4096 dependent multiplies per upload AND per download otherwise). */
static uint64_t life_hash4k(const uint8_t *d) { uint64_t h = 1469598103934665603ull; for (int i = 0; d && i < 4096; i++) h = (h ^ d[i]) * 1099511628211ull; return h; }   /* LAGFX_RES_LIFE: FNV-1a of the first 4 KiB */
static bool life_hash_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("LAGFX_RES_LIFE"); v = (e && e[0] == '1') || lagfx_a64_reshist_on() ? 1 : 0; }
    return v == 1;
}
/* guest pages <-> guest copy (16 KiB at a time; an unmapped page reads as zero and is not written back) */
static uint64_t up_now_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
/* LAGFX_BUF_DIFF=1 switches the page-diff re-read of buffers ON (default OFF until a device run shows it pays: on the lavapipe host it saves mirror writes and wgen moves but not time, see the host harness numbers). */
static bool buf_diff_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("LAGFX_BUF_DIFF"); v = (e && e[0] == '1' && !e[1]) ? 1 : 0; } return v == 1; }
/* ---- write origin (diagnostics, default off; see common/write_tag.h). Read-only for every decision of this file. ---- */
typedef struct lagfx_a64_porg { uint64_t gpa, hash, ns; } porg_t;   /* ns: CLOCK_MONOTONIC right after THIS page was read (pages of one upload are read one after another); gpa 0: the page was not mapped / readable at the upload */
static struct { _Atomic uint64_t up_pages, up_ns, no_mem, wb_pages, wb_ns, cls[LAGFX_WO_COUNT], moved, revert_no_gpu, cur_unreadable, lines, lines_dropped; } g_wo;   /* process-wide totals */
static const char *const WO_NAME[LAGFX_WO_COUNT] = { "no_upload", "same", "host_new", "guest_same", "revert", "both", "unmapped_at_upload" };
static bool org_begin(lagfx_a64_obj_t *o) {
    if (!lagfx_worig_on) return false;
    if (!o->porg) o->porg = calloc((size_t)((o->length + 0x3fffu) >> 14), sizeof *o->porg);
    if (!o->porg) { g_wo.no_mem++; return false; }
    o->org_n++;
    return true;
}
static void org_page(lagfx_protocol_t *p, const lagfx_task_entry_t *t, lagfx_a64_obj_t *o, uint64_t off, const uint8_t *bytes, bool readable) {
    porg_t *r = &o->porg[off >> 14]; uint64_t g = 0;
    r->ns = up_now_ns();
    if (!readable || !lagfx_arm64_task_translate(p, t, (o->vpage << 14) + off, &g)) g = 0;
    r->gpa = g, r->hash = lagfx_worig_hash(bytes, 0x4000u);
    g_wo.up_pages++;
}
/* just before guest_download stores one page: classify it and leave the result on this thread for the host's write_memory */
static void org_store(lagfx_protocol_t *p, const lagfx_task_entry_t *t, const lagfx_a64_obj_t *o, uint64_t off, uint32_t writer) {
    const uint64_t t0 = up_now_ns(), va = (o->vpage << 14) + off;
    uint8_t cur[0x4000]; uint64_t g;
    if (!lagfx_arm64_task_translate(p, t, va, &g)) { lagfx_worig_set(NULL); return; }   /* nothing will be stored */
    if (!lagfx_arm64_task_read(p, t, va, cur, sizeof cur)) { g_wo.cur_unreadable++; lagfx_worig_set(NULL); return; }
    const uint8_t *src = o->map + off;
    lagfx_worig_t w = { .up_n = o->org_n, .recreated = o->life.recreated, .obj_gen = o->gen, .root_pfn = o->root_pfn, .va = va, .wb_gpa = g, .now_ns = t0, .gpu_wr = o->gw_n - o->org_gw };
    w.cur_hash = lagfx_worig_hash(cur, sizeof cur), w.src_hash = lagfx_worig_hash(src, sizeof cur);
    if (!o->porg || !o->org_n) w.cls = LAGFX_WO_NONE, w.gpu_wr = o->gw_n;
    else {
        const porg_t *r = &o->porg[off >> 14];
        const bool bc = memcmp(cur, src, sizeof cur) == 0, ab = r->hash == w.cur_hash, ac = r->hash == w.src_hash;
        w.up_gpa = r->gpa, w.up_hash = r->hash, w.up_ns = r->ns, w.page_moved = r->gpa && r->gpa != g;
        w.cls = !r->gpa ? LAGFX_WO_UNMAPPED : bc ? (ab ? LAGFX_WO_SAME : LAGFX_WO_GUEST_SAME) : ab ? LAGFX_WO_HOST_NEW : ac ? LAGFX_WO_REVERT : LAGFX_WO_BOTH;
    }
    g_wo.wb_pages++, g_wo.cls[w.cls]++;
    if (w.page_moved) g_wo.moved++;
    if (w.cls == LAGFX_WO_REVERT && !w.gpu_wr) g_wo.revert_no_gpu++;
    if (w.cls == LAGFX_WO_REVERT || w.cls == LAGFX_WO_UNMAPPED || w.page_moved) {   /* the pages worth reading: at most 128 lines per process, the rest is counted */
        if (g_wo.lines < 128u) {
            g_wo.lines++;
            LAGFX_LOG("g7-wb-origin-page: cls=%s writer=%u task=%u ref=%u kind=%d obj_gen=%llu recreated=%u root_pfn=0x%llx va=0x%llx off=%llu len=%llu up_n=%u up_gpa=0x%llx wb_gpa=0x%llx page_moved=%u up_age_ms=%.3f gpu_wr=%llu up_mono_ms=%.3f mono_ms=%.3f up_hash=%016llx cur_hash=%016llx src_hash=%016llx",
                      WO_NAME[w.cls], writer, o->task, o->ref, o->kind, (unsigned long long)o->gen, w.recreated, (unsigned long long)o->root_pfn, (unsigned long long)va, (unsigned long long)off, (unsigned long long)o->length, w.up_n,
                      (unsigned long long)w.up_gpa, (unsigned long long)g, w.page_moved, (double)(t0 - w.up_ns) / 1e6, (unsigned long long)w.gpu_wr, (double)w.up_ns / 1e6, (double)t0 / 1e6, (unsigned long long)w.up_hash, (unsigned long long)w.cur_hash, (unsigned long long)w.src_hash);
        } else g_wo.lines_dropped++;
    }
    lagfx_worig_set(&w);
    g_wo.wb_ns += up_now_ns() - t0;
}
/* the totals ("g7-wb-origin: ..."): periodic diagnostics and shutdown; 0 = the switch is off. cost: up_ms / wb_ms = time spent in this diagnostic (hash, extra translation and reads) */
size_t lagfx_a64_res_worig_line(char *buf, size_t cap) {
    if (!lagfx_worig_on || !buf || !cap) return 0;
    int n = snprintf(buf, cap, "g7-wb-origin: up_pages=%llu up_ms=%.1f wb_pages=%llu wb_ms=%.1f no_upload=%llu same=%llu host_new=%llu guest_same=%llu revert=%llu revert_without_gpu_write=%llu both=%llu unmapped_at_upload=%llu page_moved=%llu cur_unreadable=%llu no_mem=%llu lines=%llu lines_dropped=%llu",
                     (unsigned long long)g_wo.up_pages, (double)g_wo.up_ns / 1e6, (unsigned long long)g_wo.wb_pages, (double)g_wo.wb_ns / 1e6, (unsigned long long)g_wo.cls[0], (unsigned long long)g_wo.cls[1], (unsigned long long)g_wo.cls[2], (unsigned long long)g_wo.cls[3],
                     (unsigned long long)g_wo.cls[4], (unsigned long long)g_wo.revert_no_gpu, (unsigned long long)g_wo.cls[5], (unsigned long long)g_wo.cls[6], (unsigned long long)g_wo.moved, (unsigned long long)g_wo.cur_unreadable, (unsigned long long)g_wo.no_mem,
                     (unsigned long long)g_wo.lines, (unsigned long long)g_wo.lines_dropped);
    return n < 0 ? 0 : (size_t)n < cap ? (size_t)n : cap - 1;
}
static void guest_upload(lagfx_protocol_t *p, mgr2_t *m, const lagfx_task_entry_t *t, lagfx_a64_obj_t *o) {
    if (!o->has_pages) return;
    const uint64_t t0 = up_now_ns();
    /* A buffer whose mirror already holds a read of the guest's pages (life.up_n > 0) is re-read page by page into a 16 KiB bounce, compared with the mirror and copied only where it
     * differs: the mirror ends up byte-identical to a full copy of the same read (the bounce IS the read), but unchanged pages cost no write into the mirror and, when nothing changed at all,
     * the write generation (wgen: linear-texture freshness, the gather cache) does not move. First read, textures (the image copy is recorded anyway) and LAGFX_BUF_DIFF unset take the full copy. */
    const bool diff = o->kind == LAGFX_A64_BUFFER && o->life.up_n > 0 && buf_diff_on();
    uint64_t changed = 0;
    const bool org = org_begin(o);
    if (diff) {
        uint8_t tmp[0x4000];
        for (uint64_t off = 0; off < o->length; off += 0x4000u) {
            uint8_t *d = o->map + off;
            const bool rd = lagfx_arm64_task_read(p, t, (o->vpage << 14) + off, tmp, 0x4000u);
            if (!rd) memset(tmp, 0, 0x4000u), m->st.unmapped_pages++;
            if (org) { const uint64_t o0 = up_now_ns(); org_page(p, t, o, off, tmp, rd); g_wo.up_ns += up_now_ns() - o0; }
            if (memcmp(tmp, d, 0x4000u) != 0) { memcpy(d, tmp, 0x4000u); changed++; m->st.upload_pages_copied++; } else m->st.upload_pages_skipped++;
        }
    } else {
        for (uint64_t off = 0; off < o->length; off += 0x4000u) {
            uint8_t *d = o->map + off;
            if (org) {   /* the same read through a bounce: the hash is of exactly the bytes the mirror gets, and the mirror (possibly uncached) is not read back */
                uint8_t tmp[0x4000]; const bool rd = lagfx_arm64_task_read(p, t, (o->vpage << 14) + off, tmp, 0x4000u);
                if (!rd) memset(tmp, 0, 0x4000u), m->st.unmapped_pages++;
                memcpy(d, tmp, 0x4000u);
                const uint64_t o0 = up_now_ns(); org_page(p, t, o, off, tmp, rd); g_wo.up_ns += up_now_ns() - o0;
            } else if (!lagfx_arm64_task_read(p, t, (o->vpage << 14) + off, d, 0x4000u)) memset(d, 0, 0x4000u), m->st.unmapped_pages++;
            m->st.upload_pages_copied++;
        }
        changed = 1;
    }
    { const uint64_t dt = up_now_ns() - t0; m->st.upload_ns += dt, m->st.upload_bytes += o->length; if (dt > m->st.upload_max_ns) m->st.upload_max_ns = dt; }   /* cost of every guest->mirror copy (all callers) */
    if (changed) o->wgen++;
    o->rd_epoch = m->epoch, o->gpu_dirty = false;
    if (org) o->org_gw = o->gw_n;
    m->st.uploads++;
    o->life.up_n++;
    if (life_hash_on()) { o->life.up_hash = life_hash4k(o->map); m->st.life_hash_calls++; }
    RH_EV("upload", o, "bytes=%llu hash4k=%016llx", (unsigned long long)o->length, (unsigned long long)o->life.up_hash);
}

static _Atomic uint64_t g_dl_bytes;   /* bytes guest_download wrote into guest pages (hold ledger: f_wb / x_finish bytes) */
/* An object built under another root_page_pfn than its task has now belongs to the OLD address space: its bytes must never be written into the new one (counted, first lines logged). */
static void root_note(const char *what, const lagfx_a64_obj_t *o, uint64_t now) {
    static uint32_t lines;
    if (lines++ < 8u) LAGFX_WARN("arm64 res: task=%u ref=%u %s: object built under root_pfn=0x%llx, task root is now 0x%llx (first 8 events logged)", o->task, o->ref, what, (unsigned long long)o->root_pfn, (unsigned long long)now);
}
static void guest_download(lagfx_protocol_t *p, mgr2_t *m, const lagfx_task_entry_t *t, lagfx_a64_obj_t *o, uint32_t writer) {   /* writer: LAGFX_WR_TASK_WRITE (exec_finish) / LAGFX_WR_SYNC_TO_GUEST (synchronize command); a diagnostics label only */
    if (!o->has_pages) return;
    if (o->root_pfn != t->root_page_pfn) { m->st.root_wb_refused++; root_note("write-back refused", o, t->root_page_pfn); return; }
    LAGFX_WTAG_BEGIN(wt, writer, o->task, o->ref, o->kind == LAGFX_A64_TEXTURE ? LAGFX_WK_TEXTURE : LAGFX_WK_BUFFER, o->vpage, o->length);
    for (uint64_t off = 0; off < o->length; off += 0x4000u) {
        if (wt_on) lagfx_wtag_set_off(off);
        if (lagfx_worig_on) org_store(p, t, o, off, writer);
        if (!lagfx_arm64_task_write(p, t, (o->vpage << 14) + off, o->map + off, 0x4000u)) m->st.unmapped_pages++;
    }
    if (lagfx_worig_on) lagfx_worig_set(NULL);
    LAGFX_WTAG_END(wt);
    m->st.downloads++;
    atomic_fetch_add_explicit(&g_dl_bytes, o->length, memory_order_relaxed);
    {   /* write-back audit: a buffer / linear / task texture download (compute buffer, texture round trip); rows = 16 KiB pages of the mirror */
        lagfx_wba_t *wa = &((p)->diag2.exec.wba);
        lagfx_wba_copy_t wc = { .kind = o->kind == LAGFX_A64_TEXTURE && !o->linear ? 2u : 1u, .task = o->task, .id = o->ref, .gen = o->gen, .dirty_y0 = 0, .dirty_y1 = 1, .fallback = true, .w = (uint32_t)o->length, .h = 1, .bpp = 0, .bytes = o->length, .full_bytes = o->length,
                                .cause = LAGFX_PERF_WBC_BUFFER, .cause_mask = 1u << LAGFX_PERF_WBC_BUFFER, .swap_seq = (uint64_t)p->diag2.disp.op_swap };
        if (lagfx_wba_audit(wa) && o->length) wc.content = o->map, wc.nrows = (uint32_t)((o->length + 0x3fffu) >> 14), wc.row_bytes = 0x4000u;
        lagfx_wba_copy(wa, &wc);
    }
    o->life.dn_n++;
    if (life_hash_on()) o->life.dn_hash = life_hash4k(o->map), m->st.life_hash_calls++;
    RH_EV("download", o, "bytes=%llu hash4k=%016llx", (unsigned long long)o->length, (unsigned long long)o->life.dn_hash);
}

/* Texel block of a mirrored texture: 1 x 1 x bpp for an uncompressed one, the format's block for BC / ETC2 / ASTC (taken from the Metal format; only type 2 textures can be compressed). */
static void obj_blk(const lagfx_a64_obj_t *o, uint32_t *bw, uint32_t *bh, uint32_t *bb) {
    const lagfx_pixfmt_info_t *i = o->kind == LAGFX_A64_TEXTURE && !o->ms && !o->linear ? lagfx_pixfmt_find(o->mtl_format) : NULL;
    if (i && cls_compressed(i->cls)) { *bw = i->block_w, *bh = i->block_h, *bb = i->block_bytes; return; }
    *bw = 1, *bh = 1, *bb = o->bpp;
}
static bool o_compressed(const lagfx_a64_obj_t *o) { uint32_t bw, bh, bb; obj_blk(o, &bw, &bh, &bb); return bw > 1u || bh > 1u; }
static void txf_note(mgr2_t *m, int which) { if (m) m->txf[which]++; }
/* write-back of a block-compressed image is refused (nothing in the mirror writes compressed texels, and a guest-page copy of the upload bytes could overwrite newer guest data): counted */
static bool wb_refused(mgr2_t *m, const lagfx_a64_obj_t *o) { if (!o_compressed(o)) return false; txf_note(m, LAGFX_A64_TXF_WB_COMPRESSED); return true; }
uint64_t lagfx_a64_res_texfmt_count(lagfx_protocol_t *p, int which) { mgr2_t *m = p ? p->a64_res : NULL; return m && which >= 0 && which < LAGFX_A64_TXF_COUNT ? m->txf[which] : 0; }

/* texture sub-resource <-> guest copy: one region per (slice, mip), as Apple's page:toGuest: ; compressed formats: `row` is the bytes of one row of BLOCKS, level w / h are texels,
 * one level is row * ceil(h / block_h) * d bytes, bufferRowLength / bufferImageHeight are in texels (a multiple of the block). The blocks are copied as they are. */
static bool tex_region(const lagfx_a64_obj_t *o, uint32_t s, uint32_t l, VkBufferImageCopy *r) {
    if (l >= o->tex_mip_count || l >= o->mips) return false;
    uint32_t w = o->mip[l].w, h = o->mip[l].h, d = o->mip[l].d;
    uint64_t row = o->mip[l].row;
    uint32_t bw, bh, bb;
    obj_blk(o, &bw, &bh, &bb);
    if (!w || !h || !d || w > lvl_dim(o->width, l) || h > lvl_dim(o->height, l) || d > lvl_dim(o->depth, l)) return false;
    if ((w % bw && w != lvl_dim(o->width, l)) || (h % bh && h != lvl_dim(o->height, l))) return false;   /* a compressed copy covers whole blocks or reaches the level's edge */
    const uint64_t brow = ((uint64_t)w + bw - 1u) / bw, brows = ((uint64_t)h + bh - 1u) / bh;
    if (!row || row % bb || row / bb < brow || row > (1ull << 31)) return false;
    unsigned __int128 from128 = (unsigned __int128)o->tex_base + (unsigned __int128)o->tex_stride * s + o->mip[l].off, image = (unsigned __int128)row * brows;
    if (from128 + image * d > o->length) return false;   /* Apple skips a region that does not fit */
    uint64_t from = (uint64_t)from128;
    if (from % bb) return false;
    memset(r, 0, sizeof *r);
    r->bufferOffset = from;
    r->bufferRowLength = (uint32_t)(row / bb * bw);
    r->bufferImageHeight = d > 1 ? (uint32_t)(brows * bh) : 0;
    r->imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, l, is_tex3d(o) ? 0 : s, 1 };
    r->imageExtent = (VkExtent3D){ w, h, d };
    return true;
}

/* tests only: the guest <-> image region of one (slice, level) of an object (a synthetic one is enough: kind, mtl_format, bpp, extents, mip table, length) */
bool lagfx_a64_test_tex_region(const lagfx_a64_obj_t *o, uint32_t slice, uint32_t level, VkBufferImageCopy *r) { return tex_region(o, slice, level, r); }

static void tex_record(VkCommandBuffer cb, lagfx_a64_obj_t *o, bool down) {
    uint32_t layers = is_tex3d(o) ? 1u : o->layers;
    for (uint32_t s = 0; s < layers; s++)
        for (uint32_t l = 0; l < o->mips; l++) {
            VkBufferImageCopy r;
            if (!tex_region(o, s, l, &r)) continue;
            lagfx_translate_blit_cmd_buffer_image(cb, o->buf, o->img, &r, !down);
        }
}

/* Aspects of the IMAGE (barriers, clears, views need every aspect of the format): equal to the Metal aspects except when Stencil8 fell back to a combined depth-stencil format. */
static VkImageAspectFlags ds_aspect_mask(const lagfx_a64_obj_t *o) {
    switch (o->format) {
    case VK_FORMAT_D16_UNORM_S8_UINT: case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default: return ((o->ds_aspects & 1u) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0u) | ((o->ds_aspects & 2u) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u);
    }
}

/* ---- object creation from the guest's table entry ---- */

/* Usage trim bookkeeping: index into diag2.exec.fmt.dropped[] (0 storage, 1 input attachment, 2 colour attachment, 3 sampled, 4 transfer dst, 5 transfer src). */
static void fmt_note_dropped(lagfx_protocol_t *p, VkImageUsageFlags dropped) {
    static const VkImageUsageFlags k[6] = { VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_USAGE_TRANSFER_SRC_BIT };
    for (int i = 0; i < 6; i++) if (dropped & k[i]) p->diag2.exec.fmt.dropped[i]++;
}

/* create_image failure report (mapped_unsupported site 8 and every other create_image caller): which stage failed (0 create, 1 alloc, 2 bind, 3 init = barrier/clear submit, 4 fmtcap refusal),
 * the VkResult, the image shape, and whether the device is lost. Counted in diag2.exec.img_fail_stage[]; logged for the first 8 failures, then every 256th (a failing guest can repeat it per frame). */
extern int lagfx_a64_test_img_fail_stage;   /* tests only: 1 + stage = fail that stage of the next create_image (one shot), result VK_ERROR_OUT_OF_DEVICE_MEMORY */
static const char *vkres_name(VkResult r) {
    switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS"; case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY"; case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED"; case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST"; case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED"; case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS"; case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
    case VK_ERROR_UNKNOWN: return "VK_ERROR_UNKNOWN"; case VK_TIMEOUT: return "VK_TIMEOUT"; case VK_NOT_READY: return "VK_NOT_READY";
    default: return "VkResult(other)"; }
}
static bool img_fail(struct lagfx_vk_state *vk, mgr2_t *m, const lagfx_a64_obj_t *o, uint32_t stage, VkResult vr, bool no_memtype) {
    static const char *const nm[5] = { "create", "alloc", "bind", "init", "fmtcap" };
    static unsigned nlog;
    MRUN(m->p).img_fail_stage[stage]++;
    const bool lost = lagfx_vk_device_lost(vk);
    if (lost) MRUN(m->p).img_fail_lost++;
    const unsigned n = __atomic_add_fetch(&nlog, 1, __ATOMIC_RELAXED);
    if (n <= 8u || (n & 255u) == 0)
        LAGFX_WARN("g7-img-fail: stage=%s vkresult=%s(%d)%s format=%d extent=%ux%ux%u type=%d mips=%u layers=%u samples_req=%u usage=0x%x ds=%d linear=%d device_lost=%d (failure #%u; first 8, then every 256th)",
            nm[stage], vkres_name(vr), (int)vr, no_memtype ? " no-memory-type" : "", (int)o->format, o->width, o->height, o->depth, (int)o->img_type, o->mips, o->layers, o->samples_req, (unsigned)o->usage, o->ds_aspects != 0, (int)o->linear, lost, n);
    return false;
}
#define IMGFAIL(st, vr, nomt) return img_fail(vk, m, o, (st), (vr), (nomt))
static VkResult img_inject(uint32_t stage) {   /* one-shot test fault */
    if (lagfx_a64_test_img_fail_stage == (int)stage + 1) { lagfx_a64_test_img_fail_stage = 0; return VK_ERROR_OUT_OF_DEVICE_MEMORY; }
    return VK_SUCCESS;
}

static bool create_image(struct lagfx_vk_state *vk, mgr2_t *m, lagfx_a64_obj_t *o) {
    lagfx_fmtcap_backend_t be_store;
    const lagfx_fmtcap_backend_t *be = lagfx_fmtcap_active(vk->phys_device, &be_store);
    const bool ds = o->ds_aspects != 0;
    if (ds && o->format == VK_FORMAT_D24_UNORM_S8_UINT && !(lagfx_fmtcap_features(be, o->format) & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) o->format = VK_FORMAT_D32_SFLOAT_S8_UINT;
    /* What the image can be used for is asked of the device as ONE mask (vkGetPhysicalDeviceImageFormatProperties2): a usage that is missing or refused in the combination is
     * dropped and COUNTED (fmt.dropped / fmt.img_trimmed) instead of failing the texture or leaving the bit out unseen. Required: the transfers that mirror the guest bytes (a
     * depth / stencil attachment only needs to be an attachment). input attachment = framebuffer fetch reads of a colour attachment (VUID 00338: the view usage must include
     * it); it rides on COLOR_ATTACHMENT. */
    const VkImageUsageFlags req = ds ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    const VkImageUsageFlags opt = (ds ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT)) & ~lagfx_a64_test_drop_usage;
    lagfx_fmtcap_usage_t cu;
    VkSampleCountFlagBits ns = VK_SAMPLE_COUNT_1_BIT;   /* the image's sample count: more than one only for a guest multisample texture (arm64_msaa.c), granted by the device's answer */
    if (o->samples_req > 1u) {
        if (!lagfx_a64_msaa_plan_image(m->p, be, o, &ns, &cu)) return false;
    } else if (!lagfx_fmtcap_image_usage(be, o->format, o->img_type, o->width, o->height, o->depth, o->mips, is_tex3d(o) ? 1u : o->layers, VK_SAMPLE_COUNT_1_BIT, req, opt, &cu)) {
        m->p->diag2.exec.fmt.refused[cu.why]++;
        IMGFAIL(4, VK_ERROR_FORMAT_NOT_SUPPORTED, false);
    }
    VkImageUsageFlags u = cu.usage;
    m->p->diag2.exec.fmt.img_created++;
    if (cu.dropped) { m->p->diag2.exec.fmt.img_trimmed++; fmt_note_dropped(m->p, cu.dropped); }
    o->usage = u;
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = o->img_type, .format = o->format,
        .extent = { o->width, o->height, o->depth }, .mipLevels = o->mips, .arrayLayers = is_tex3d(o) ? 1u : o->layers, .samples = ns,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u, .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    /* STORAGE for B8G8R8A8_UNORM: the device refuses it for that format (Adreno 730: the only storage-image format the S8 logs lost), but an R8G8B8A8 view of the same bytes can be a storage image
     * (MUTABLE_FORMAT + EXTENDED_USAGE, core 1.1). Only taken when the device ANSWERS that this exact image is creatable, and the draw path then rewrites the shaders (lagfx_spv_swizzle_storage_rb). */
    o->st_surr = false;
    if (!ds && o->format == VK_FORMAT_B8G8R8A8_UNORM && ns == VK_SAMPLE_COUNT_1_BIT && !is_tex3d(o) && !o->linear && !(u & VK_IMAGE_USAGE_STORAGE_BIT) && (cu.dropped & VK_IMAGE_USAGE_STORAGE_BIT) &&
        !(lagfx_a64_test_drop_usage & VK_IMAGE_USAGE_STORAGE_BIT) && (lagfx_fmtcap_features(be, VK_FORMAT_R8G8B8A8_UNORM) & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
        VkPhysicalDeviceImageFormatInfo2 fi = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, .format = o->format, .type = o->img_type, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = u | VK_IMAGE_USAGE_STORAGE_BIT, .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT };
        VkImageFormatProperties2 fp = { .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2 };
        if (vkGetPhysicalDeviceImageFormatProperties2(vk->phys_device, &fi, &fp) == VK_SUCCESS && fp.imageFormatProperties.maxMipLevels >= o->mips && fp.imageFormatProperties.maxArrayLayers >= ci.arrayLayers &&
            fp.imageFormatProperties.maxExtent.width >= o->width && fp.imageFormatProperties.maxExtent.height >= o->height) {
            ci.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT; ci.usage |= VK_IMAGE_USAGE_STORAGE_BIT; o->st_surr = true;
        }
    }
    o->m16 = false;
    if (o->want_m16 && !ds && o->format == VK_FORMAT_B8G8R8A8_UNORM && ns == VK_SAMPLE_COUNT_1_BIT && !is_tex3d(o) && !o->linear && (lagfx_fmtcap_features(be, fmt53_view_format()) & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        VkPhysicalDeviceImageFormatInfo2 fi = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, .format = o->format, .type = o->img_type, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = ci.usage, .flags = ci.flags | VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT };
        VkImageFormatProperties2 fp = { .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2 };
        if (vkGetPhysicalDeviceImageFormatProperties2(vk->phys_device, &fi, &fp) == VK_SUCCESS) { ci.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT; o->m16 = true; }
    }
    VkResult cr = img_inject(0);
    if (cr == VK_SUCCESS) cr = vkCreateImage(vk->device, &ci, NULL, &o->img); else o->img = VK_NULL_HANDLE;
    if (cr != VK_SUCCESS && (o->st_surr || o->m16)) {   /* the surrogate / mutable format was promised but refused: the plain image, as before */
        o->m16 = false; o->st_surr = false; ci.flags &= ~(VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT); ci.usage &= ~VK_IMAGE_USAGE_STORAGE_BIT;
        o->img = VK_NULL_HANDLE; cr = vkCreateImage(vk->device, &ci, NULL, &o->img);
        if (cr != VK_SUCCESS) { o->img = VK_NULL_HANDLE; IMGFAIL(0, cr, false); }
    } else if (cr != VK_SUCCESS) { o->img = VK_NULL_HANDLE; IMGFAIL(0, cr, false); }
    if (o->st_surr) { o->usage = ci.usage; u = ci.usage; m->p->diag2.exec.fmt.st_surr++; }
    VkMemoryRequirements rq;
    vkGetImageMemoryRequirements(vk->device, o->img, &rq);
    uint32_t mt = mem_type(vk, rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mt == UINT32_MAX) mt = mem_type(vk, rq.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size, .memoryTypeIndex = mt };
    VkResult ar = img_inject(1);
    if (ar == VK_SUCCESS && mt != UINT32_MAX) ar = vkAllocateMemory(vk->device, &ai, NULL, &o->img_mem);
    if (mt == UINT32_MAX || ar != VK_SUCCESS) { o->img_mem = VK_NULL_HANDLE; IMGFAIL(1, mt == UINT32_MAX ? VK_ERROR_FORMAT_NOT_SUPPORTED : ar, mt == UINT32_MAX); }
    VkResult br = img_inject(2);
    if (br == VK_SUCCESS) br = vkBindImageMemory(vk->device, o->img, o->img_mem, 0);
    if (br != VK_SUCCESS) IMGFAIL(2, br, false);
    /* UNDEFINED -> GENERAL and a defined (zero) content */
    VkCommandBuffer cb;
    if (img_inject(3) != VK_SUCCESS || !cb_begin(vk, &cb)) { cb = VK_NULL_HANDLE; IMGFAIL(3, VK_ERROR_UNKNOWN, false); }
    VkImageSubresourceRange rg = { ds ? ds_aspect_mask(o) : VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS };
    VkImageMemoryBarrier ib = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = o->img, .subresourceRange = rg };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
    if (ds) {
        if (u & VK_IMAGE_USAGE_TRANSFER_DST_BIT) { VkClearDepthStencilValue zz = { 0.0f, 0u }; vkCmdClearDepthStencilImage(cb, o->img, VK_IMAGE_LAYOUT_GENERAL, &zz, 1, &rg); }
    } else if (ns == VK_SAMPLE_COUNT_1_BIT && (u & VK_IMAGE_USAGE_TRANSFER_DST_BIT) && !o_compressed(o)) {   /* (a block-compressed image cannot be colour-cleared: its content is the guest's blocks only) */   /* a multisampled image has no transfer usage: its content is undefined until the first pass writes it (as in Metal) */
        VkClearColorValue z; memset(&z, 0, sizeof z);
        vkCmdClearColorImage(cb, o->img, VK_IMAGE_LAYOUT_GENERAL, &z, 1, &rg);
    }
    barrier(cb);
    bool ok = vkEndCommandBuffer(cb) == VK_SUCCESS;
    if (ok) {
        lagfx_a64_status_t st = submit_wait(vk, m, &cb);
        ok = st == LAGFX_A64_DONE;
        if (!cb && st != LAGFX_A64_FAILED) o->leak = true;   /* possibly still running on o->img: never free it */
        if (!cb && st == LAGFX_A64_FAILED && m->st.gpu_fail) o->leak = true;
    }
    if (cb) lagfx_vk_cmdbuf_free(vk, cb);
    if (!ok) return img_fail(vk, m, o, 3, VK_ERROR_UNKNOWN, false);
    return ok;
}

/* ---- mapped textures (type 11): pixels live in a guest display surface, descriptor from the shell ---- */

static bool o_hv(const lagfx_a64_obj_t *o) { return o->ms ? o->ms->host_valid : o->host_valid; }
static void o_set_hv(lagfx_a64_obj_t *o, bool v) { if (o->ms) o->ms->host_valid = v; else o->host_valid = v; }
static bool o_stale(const lagfx_a64_obj_t *o) { return o->ms ? o->ms->guest_stale : o->guest_stale; }
static void o_set_stale(lagfx_a64_obj_t *o, bool v) { if (o->ms) o->ms->guest_stale = v; else o->guest_stale = v; }

/* Descriptors that do not decode (mapped_unsupported site 0), logged ONCE PER DISTINCT combination of (FourCC, Metal pixel format asked for, plane asked for, decode result), at most 16 combinations per process,
 * with the mapping, the descriptor size, the first 32 bytes and a running count for that combination in the later summary line. A flood of one kind therefore cannot hide another kind. Counts nothing itself. */
#define MDU_MAX 16
static struct { uint32_t fourcc, mtl, plane; int rc; unsigned n; bool used; } g_mdu[MDU_MAX];
static pthread_mutex_t g_mdu_mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned g_mdu_overflow;   /* descriptors of a 17th or later distinct kind: counted, never silently dropped */
static void ms_desc_undecoded_log(const uint8_t *d, size_t n, uint32_t mapping, uint32_t mtl, uint32_t plane, int rc) {
    const uint32_t fcc = lagfx_guest_surface_fourcc(d, n);
    int slot = -1; bool fresh = false;
    pthread_mutex_lock(&g_mdu_mu);
    for (int i = 0; i < MDU_MAX; i++) if (g_mdu[i].used && g_mdu[i].fourcc == fcc && g_mdu[i].mtl == mtl && g_mdu[i].plane == plane && g_mdu[i].rc == rc) { slot = i; break; }
    if (slot < 0) for (int i = 0; i < MDU_MAX; i++) if (!g_mdu[i].used) { g_mdu[i].used = true; g_mdu[i].fourcc = fcc; g_mdu[i].mtl = mtl; g_mdu[i].plane = plane; g_mdu[i].rc = rc; slot = i; fresh = true; break; }
    unsigned cnt = slot >= 0 ? ++g_mdu[slot].n : 0;
    unsigned ovf = slot < 0 ? ++g_mdu_overflow : 0;
    pthread_mutex_unlock(&g_mdu_mu);
    if (slot < 0) {   /* before the early return below: the old order made this line unreachable */
        if (ovf == 1u || ovf == 10u || ovf == 100u || ovf == 1000u)
            LAGFX_LOG("g7-mapdesc-undecoded: OVERFLOW more than %d distinct kinds; %u descriptors of further kinds so far (fourcc 0x%08x mtl_format %u plane %u decode_rc %d); also counted in mapped_unsupported", MDU_MAX, ovf, (unsigned)fcc, (unsigned)mtl, (unsigned)plane, rc);
        return;
    }
    if (!fresh && cnt != 10u && cnt != 100u && cnt != 1000u) return;   /* first of a kind, then a count line at 10 / 100 / 1000 */
    char hex[32 * 3 + 1]; size_t k = n < 32u ? n : 32u, o = 0;
    for (size_t i = 0; i < k; i++) o += (size_t)snprintf(hex + o, sizeof hex - o, "%02x ", d[i]);
    hex[o] = 0;
    LAGFX_LOG("g7-mapdesc-undecoded: %s mapping %u desc_bytes %zu fourcc 0x%08x mtl_format %u plane %u decode_rc %d count_of_this_kind %u first32 %s", fresh ? "NEW-KIND" : "count", (unsigned)mapping, n, (unsigned)fcc, (unsigned)mtl, (unsigned)plane, rc, cnt, hex);
}

/* Test hook (not part of the public API): feeds one undecodable descriptor through the per-kind logger and reports how many distinct kinds are held and how many descriptors overflowed the table. */
void lagfx_a64_mdu_test(const uint8_t *d, size_t n, uint32_t mtl, uint32_t plane, int rc, unsigned *kinds, unsigned *overflow) {
    ms_desc_undecoded_log(d, n, 0, mtl, plane, rc);
    unsigned k = 0;
    pthread_mutex_lock(&g_mdu_mu);
    for (int i = 0; i < MDU_MAX; i++) k += g_mdu[i].used ? 1u : 0u;
    if (kinds) *kinds = k;
    if (overflow) *overflow = g_mdu_overflow;
    pthread_mutex_unlock(&g_mdu_mu);
}

/* The shell's descriptor of `mapping`, decoded (BGRA or RGhA). Counts mapped_no_desc (no callback / unknown id) or mapped_unsupported (does not decode / not BGRA). */
static bool ms_desc_m(lagfx_protocol_t *p, uint32_t mapping, uint32_t plane, uint32_t mtl, lagfx_guest_surface_t *gs) {
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    const lagfx_shell_callbacks_t *sh = dev ? &dev->desc.shell : NULL;
    uint8_t d[LAGFX_SURF_DESC_FULL];
    size_t n = 0;
    memset(d, 0, sizeof d);
    if (!sh || !dev->shell_ext.get_surface_desc || !dev->shell_ext.get_surface_desc(sh->opaque, mapping, d, sizeof d, &n) || n < LAGFX_SURF_DESC_BYTES || n > sizeof d) { MRUN(p).mapped_no_desc++; return false; }
    /* plane != 0: one plane of a '422f' surface (the layout is ASSUMED, surface_writeback.h); 0: a whole BGRA / RGhA surface */
    int rc = plane ? (int)lagfx_guest_surface_decode_422f_plane(d, n, plane, gs) : (int)lagfx_guest_surface_decode_any(d, n, gs);
    if (rc != (int)LAGFX_OK) { ms_desc_undecoded_log(d, n, mapping, mtl, plane, rc); MAPUNS(p, 0); return false; }
    return true;
}
static bool ms_desc(lagfx_protocol_t *p, uint32_t mapping, uint32_t plane, lagfx_guest_surface_t *gs) { return ms_desc_m(p, mapping, plane, 0xffffffffu, gs); }
/* The plane of a '422f' surface that a mapped texture of Metal pixel format `mtl` is: R8Unorm (10, A8 1) = Y, RG8Unorm (30) = CbCr; any other format of such a surface is not a plane view (0). */
static uint32_t ms_plane_for(uint32_t mtl) { return mtl == 10u || mtl == 1u ? 1u : mtl == 30u ? 2u : 0u; }
/* The descriptor of `mapping` for a texture of Metal format `mtl`: a '422f' surface yields the plane that format names, everything else the whole surface. */
static bool ms_desc_for_fmt(lagfx_protocol_t *p, uint32_t mapping, uint32_t mtl, lagfx_guest_surface_t *gs) {
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    const lagfx_shell_callbacks_t *sh = dev ? &dev->desc.shell : NULL;
    uint8_t d[LAGFX_SURF_DESC_FULL];
    size_t n = 0;
    memset(d, 0, sizeof d);
    if (sh && dev->shell_ext.get_surface_desc && dev->shell_ext.get_surface_desc(sh->opaque, mapping, d, sizeof d, &n) && n >= LAGFX_SURF_DESC_BYTES && n <= sizeof d && lagfx_guest_surface_fourcc(d, n) == LAGFX_FOURCC_422F) {
        const uint32_t pl = ms_plane_for(mtl);
        if (!pl) { ms_desc_undecoded_log(d, n, mapping, mtl, 0, -1); MAPUNS(p, 0); return false; }
        return ms_desc_m(p, mapping, pl, mtl, gs);
    }
    return ms_desc_m(p, mapping, 0, mtl, gs);
}

/* ---- Metal pixel format 541 on a '422f' surface (opt-in: LAGFX_422F_RGB541=1) -------------------------------------------------------------------------------------------
 * HOW 541 FLOWS WITHOUT THE ENV (unchanged): obj_make type 11 -> mapped_make reads {u64 mapping, u32 tag, u32 size, u32 ref, description}, takes the pixel format from the description
 * (v2, tag 0x39: u16 at +1; v1: u16 at +2) -> ms_desc_for_fmt: the surface's FourCC is '422f' and ms_plane_for(541) == 0 (541 names neither the Y nor the CbCr plane) -> one
 * g7-mapdesc-undecoded line per kind, mapped_unsupported site 0, TEXWHY_C_MAPPED_BAD: no object, a draw sampling it is skipped. The S26 13:19 log had 160 of these, all on 512x512 '422f' surfaces (the 3840x2160 surface of the same dispatches is their BGRA destination).
 * WHAT THE DESCRIPTION SAYS AT THAT POINT (field positions as in the reference host's description decode; logged by ms_541_note once per distinct combination, env on or off):
 * texture type (+0 low nibble), usage (v2: u32 at +3, v1: u8 at +1; Metal bits 1 ShaderRead, 2 ShaderWrite, 4 RenderTarget, 16 PixelFormatView), width / height / depth, mips, samples,
 * array length, resource options (v2: u16 at +25, v1: u16 at +22: storage / cache mode), and BEHIND the description a u16 plane index (v2: +0x28, v1: +0x20). None of this was captured
 * on the device yet, so whether 541 textures are sampled only is NOT known; the reference host creates them over the whole IOSurface with the guest's format number and retries with
 * usage = ShaderRead only when that fails ("video formats cannot be drawn into"), which points at sampled-only use but proves nothing about this guest.
 * WITH THE ENV: the texture becomes ONE VK_FORMAT_B8G8R8A8_UNORM image (the format every 4-channel 8-bit mapped surface has here) of the LUMA size, an msurf with plane ==
 * MS_PLANE_RGB541, filled from both guest planes by lagfx_p422_convert_rows (planar422.h: ASSUMED RGB semantics, full range, BT.601 unless LAGFX_422F_MATRIX=709, chroma co-sited left
 * and nearest unless LAGFX_422F_CHROMA=linear, alpha 255). Plane layout: exactly the per-plane path's (lagfx_guest_surface_decode_422f_plane for plane 1 and 2: LAGFX_422F_LAYOUT /
 * LAGFX_422F_CBCR_OFFSET, layout check); a layout that does not check is refused: mapped_unsupported site 0 (the by-site cells keep summing to the total) + p541_rejected_layout.
 * REFRESH: the same rules as every mapped surface (arm64_resources.h flag rules): the guest planes are read + converted when the surface is not host_valid and not guest_stale, i.e.
 * at first use and at every exec whose resource list names the texture with flag 0x01 ("the guest wrote it"), at most once per exec; an exec without 0x01 samples the image as it is.
 * WRITES: there is NO RGB -> YCbCr write-back. A GPU write cannot be refused when it shows (the object exists, the usage bits do not tell: a guest may set RenderTarget on every
 * surface texture), so the pass renders into the RGB image and the result is NOT written to the guest: the guest's YCbCr bytes are never touched by this path (writing converted or raw
 * bytes into them on an unverified assumption would corrupt guest memory; not writing loses at most a frame the host could not have produced correctly anyway). Counted:
 * p541_write_use (execs naming the texture with flag 2 / 4, or attaching it as a colour target) and p541_writes_not_written_back (write-backs skipped: flag 2 / 4 at exec end, a
 * synchronize of it). A later flag 0x01 replaces the image with the guest's planes again, as for any surface. */
static bool ms_get_desc(lagfx_protocol_t *p, uint32_t mapping, uint8_t d[LAGFX_SURF_DESC_FULL], size_t *n) {
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    const lagfx_shell_callbacks_t *sh = dev ? &dev->desc.shell : NULL;
    memset(d, 0, LAGFX_SURF_DESC_FULL); *n = 0;
    return sh && dev->shell_ext.get_surface_desc && dev->shell_ext.get_surface_desc(sh->opaque, mapping, d, LAGFX_SURF_DESC_FULL, n) && *n >= LAGFX_SURF_DESC_BYTES && *n <= LAGFX_SURF_DESC_FULL;
}
/* 1: gs (the RGB surface: luma size, bpp 4, plane MS_PLANE_RGB541, identity fields of the Y plane), gy and gc (the two planes, movable by lagfx_guest_surface_xfer) are set.
 * 0: the surface is '422f' but its planes do not decode / check: counted (site 0 + p541_rejected_layout), logged per kind. -1: no descriptor or not a '422f' surface (nothing counted). */
static int ms_desc_541(lagfx_protocol_t *p, uint32_t mapping, lagfx_guest_surface_t *gs, lagfx_guest_surface_t *gy, lagfx_guest_surface_t *gc) {
    uint8_t d[LAGFX_SURF_DESC_FULL]; size_t n;
    if (!ms_get_desc(p, mapping, d, &n) || lagfx_guest_surface_fourcc(d, n) != LAGFX_FOURCC_422F) return -1;
    int rc = (int)lagfx_guest_surface_decode_422f_plane(d, n, 1u, gy);
    if (rc == (int)LAGFX_OK) rc = (int)lagfx_guest_surface_decode_422f_plane(d, n, 2u, gc);
    if (rc == (int)LAGFX_OK && (gc->width != lagfx_p422_chroma_width(gy->width) || gc->height != gy->height)) rc = (int)LAGFX_ERR_INVALID_ARG;
    if (rc != (int)LAGFX_OK) { ms_desc_undecoded_log(d, n, mapping, LAGFX_P422_MTL_RGB8_422_2P, MS_PLANE_RGB541, rc); MAPUNS(p, 0); MRUN(p).p541_rejected_layout++; return 0; }
    *gs = *gy;
    gs->plane = MS_PLANE_RGB541, gs->bpp = 4u;
    return 1;
}
/* What the guest's description of a 541 texture on a '422f' surface says (the facts STEP 1 of the 541 work could not get from the old log): one line per distinct (tag, type, usage,
 * options, plane index, size), at most 8 per process; env on or off. d = the description, dn its readable bytes. */
static void ms_541_note(lagfx_protocol_t *p, uint32_t mapping, uint32_t tag, const uint8_t *d, uint32_t dn, int mode) {
    const bool v2 = tag == 0x39u;
    const uint32_t type = d[0] & 0xfu, usage = v2 ? lagfx_le32(d + 3) : d[1], w = lagfx_le32(d + (v2 ? 7 : 4)), h = lagfx_le32(d + (v2 ? 11 : 8)), depth = lagfx_le32(d + (v2 ? 15 : 12));
    const uint32_t mips = lagfx_le16(d + (v2 ? 19 : 16)), samples = lagfx_le16(d + (v2 ? 21 : 18)), array = lagfx_le16(d + (v2 ? 23 : 20)), opts = lagfx_le16(d + (v2 ? 25 : 22));
    const uint32_t po = v2 ? 0x28u : 0x20u, plane = dn >= po + 2u ? lagfx_le16(d + po) : 0xffffu;
    MRUN(p).p541_seen++;
    static struct { uint32_t tag, type, usage, opts, plane, w, h; } seen[8]; static unsigned nseen; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    bool fresh = false;
    pthread_mutex_lock(&mu);
    { unsigned i = 0; for (; i < nseen; i++) if (seen[i].tag == tag && seen[i].type == type && seen[i].usage == usage && seen[i].opts == opts && seen[i].plane == plane && seen[i].w == w && seen[i].h == h) break;
      if (i == nseen && nseen < 8u) { seen[nseen].tag = tag, seen[nseen].type = type, seen[nseen].usage = usage, seen[nseen].opts = opts, seen[nseen].plane = plane, seen[nseen].w = w, seen[nseen].h = h; nseen++; fresh = true; } }
    pthread_mutex_unlock(&mu);
    if (!fresh) return;
    char hex[64 * 3 + 1]; size_t o = 0; hex[0] = 0;
    for (uint32_t i = 0; i < dn && i < 64u; i++) o += (size_t)snprintf(hex + o, sizeof hex - o, "%02x ", d[i]);
    LAGFX_LOG("g7-422f-desc541: mapping %u description tag 0x%x (%s) type %u usage 0x%x [%s%s%s%s] %ux%ux%u mips %u samples %u array %u options 0x%x plane_index %u (0xffff = not readable); LAGFX_422F_RGB541 mode=%s; description bytes: %s",
              (unsigned)mapping, tag, v2 ? "v2" : "v1", type, usage, usage & 1u ? "ShaderRead " : "", usage & 2u ? "ShaderWrite " : "", usage & 4u ? "RenderTarget " : "", usage & 16u ? "PixelFormatView" : "",
              w, h, depth, mips, samples, array, opts, plane, mode == 2 ? "RAW" : mode == 1 ? "RGB" : "OFF", hex);
}
/* g7-mapdesc: what EVERY type-11 description says (type, Metal format, usage, width x height x depth, mips, samples, array, options) next to the SURFACE it is bound to (size, fourcc, plane, row, first offset).
 * The image the host makes is the SURFACE's size whatever the description says (docs/field-audit-display-surface.md section 3); this line is the data to tell, from a device log, whether a real guest
 * ever sends a description of another size, another usage or another format than the surface. One line per distinct (mapping, tag, type, format, usage, description w x h, surface w x h x fourcc x plane),
 * at most MDN_MAX lines per process, then ONE overflow line; logging only, no effect on any decision. d = the description (v2: type +0, format u16 +1, usage u32 +3, w +7, h +11, depth +15; v1: format u16 +2, usage u8 +1, w +4, h +8, depth +12;
 * the same positions as ms_541_note and obj_make); bytes the guest did not provide read as zero (h[] is zero-filled). */
#define MDN_MAX 32u
static void ms_desc_note(uint32_t task, uint32_t ref, uint32_t mapping, uint32_t tag, uint32_t psize, const uint8_t *d, const lagfx_guest_surface_t *gs) {
    const bool v2 = tag == 0x39u;
    const uint32_t type = d[0] & 0xfu, fmt = v2 ? (uint32_t)(d[1] | d[2] << 8) : (uint32_t)(d[2] | d[3] << 8), usage = v2 ? lagfx_le32(d + 3) : d[1];
    const uint32_t dw = lagfx_le32(d + (v2 ? 7 : 4)), dh = lagfx_le32(d + (v2 ? 11 : 8)), dd = lagfx_le32(d + (v2 ? 15 : 12));
    const uint32_t mips = lagfx_le16(d + (v2 ? 19 : 16)), samples = lagfx_le16(d + (v2 ? 21 : 18)), array = lagfx_le16(d + (v2 ? 23 : 20)), opts = lagfx_le16(d + (v2 ? 25 : 22));
    static struct { uint32_t mapping, tag, type, fmt, usage, dw, dh, sw, sh, fourcc, plane, rplane; } seen[MDN_MAX]; static unsigned nseen; static uint64_t overflow; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    const uint32_t rplane = lagfx_le16(d + (v2 ? 0x28 : 0x20));   /* the plane the GUEST asks for (original Henge 332f548: v1 +0x20, v2 +0x28 from the description start); logging only - the plane lagfx uses is gs->plane */
    int fresh = 0;
    pthread_mutex_lock(&mu);
    { unsigned i = 0;
      for (; i < nseen; i++) if (seen[i].mapping == mapping && seen[i].tag == tag && seen[i].type == type && seen[i].fmt == fmt && seen[i].usage == usage && seen[i].dw == dw && seen[i].dh == dh &&
                                 seen[i].sw == gs->width && seen[i].sh == gs->height && seen[i].fourcc == gs->fourcc && seen[i].plane == gs->plane && seen[i].rplane == rplane) break;
      if (i == nseen) {
          if (nseen < MDN_MAX) { seen[nseen].mapping = mapping, seen[nseen].tag = tag, seen[nseen].type = type, seen[nseen].fmt = fmt, seen[nseen].usage = usage, seen[nseen].dw = dw, seen[nseen].dh = dh,
                                 seen[nseen].sw = gs->width, seen[nseen].sh = gs->height, seen[nseen].fourcc = gs->fourcc, seen[nseen].plane = gs->plane, seen[nseen].rplane = rplane; nseen++; fresh = 1; }
          else if (overflow++ == 0) fresh = 2;
      } }
    pthread_mutex_unlock(&mu);
    if (!fresh) return;
    char line[700];
    if (fresh == 2) snprintf(line, sizeof line, "g7-mapdesc: OVERFLOW more than %u distinct (mapping, description, surface size) combinations; further ones are not logged", MDN_MAX);
    else snprintf(line, sizeof line,
        "g7-mapdesc: task %u ref %u mapping %u payload_size %u tag 0x%x (%s) type %u mtl_format %u usage 0x%x [%s%s%s%s] description %ux%ux%u mips %u samples %u array %u options 0x%x | surface %ux%u fourcc 0x%08x plane %u (record plane index %u) row %llu first %u | description %s the surface (the image is the SURFACE's size) (first sighting of this combination)",
        task, ref, mapping, psize, tag, v2 ? "v2" : "v1", type, fmt, usage, usage & 1u ? "ShaderRead " : "", usage & 2u ? "ShaderWrite " : "", usage & 4u ? "RenderTarget " : "", usage & 16u ? "PixelFormatView" : "",
        dw, dh, dd, mips, samples, array, opts, gs->width, gs->height, gs->fourcc, gs->plane, rplane, (unsigned long long)gs->row_bytes, gs->first_offset,
        !dw && !dh ? "has no size (0x0) for" : dw == gs->width && dh == gs->height ? "equals" : dw <= gs->width && dh <= gs->height ? "is smaller than" : dw >= gs->width && dh >= gs->height ? "is larger than" : "differs from");
    fprintf(stderr, "%s\n", line);
    LAGFX_LOG("%s", line);
}
static const char *p541_csc_str(char *b, size_t cap) {
    const lagfx_p422_csc_t c = lagfx_p422_csc_from_env();
    snprintf(b, cap, "mode=%s matrix=%s range=%s chroma=cosited-left/%s", lagfx_p422_rgb541_mode() == 2 ? "RAW(matrix/range unused)" : "RGB", c.matrix == LAGFX_P422_BT709 ? "bt709" : "bt601", c.range == LAGFX_P422_RANGE_VIDEO ? "video" : "full", lagfx_p422_chroma_from_env() == LAGFX_P422_CHROMA_LINEAR ? "linear" : "nearest");
    return b;
}
/* A GPU write to an RGB541 surface shows (resource flag 2 / 4 of an exec, a colour attachment): counted once per surface and exec, the first four logged. */
static void p541_note_write(lagfx_protocol_t *p, struct lagfx_a64_msurf *ms, uint64_t gen, const char *how);
/* ... and its result is not written to the guest (once per surface and exec / sync / swap copy). */
static void p541_skip_wb(lagfx_protocol_t *p, struct lagfx_a64_msurf *ms, uint64_t gen);

static const lagfx_shell_callbacks_t *ms_shell(lagfx_protocol_t *p) { lagfx_device_t *dev = (lagfx_device_t *)p->dev; return dev ? &dev->desc.shell : NULL; }

/* guest surface pages -> staging buffer -> image (recorded into cb; the caller adds the barrier). False (counted) if the surface cannot be read: nothing recorded. */
/* FNV-1a over the surface's page list (the guest's actual pfn entries): a re-map onto other pages behind the same list address changes it. 0 = unreadable. */
static uint64_t ms_list_hash(lagfx_protocol_t *p, const lagfx_guest_surface_t *gs) {
    const lagfx_shell_callbacks_t *sh = ms_shell(p);
    if (!sh || !sh->read_memory || !gs->npages || gs->npages > 65536u) return 0;
    uint64_t h = 1469598103934665603ull;
    uint32_t buf[1024];
    for (uint32_t i = 0; i < gs->npages; ) {
        uint32_t n = gs->npages - i < 1024u ? gs->npages - i : 1024u;
        if (!LAGFX_SUB_CALL(LAGFX_SUB_GMEM, sh->read_memory(sh->opaque, gs->page_list_gpa + 4ull * i, 4u * n, buf))) return 0;
        for (uint32_t k = 0; k < n; k++) { h ^= buf[k]; h *= 1099511628211ull; }
        i += n;
    }
    return h ? h : 1;
}
/* write-back audit (LAGFX_WB_AUDIT=1 only): the layout of the guest page list: pages, runs of consecutive guest-physical 16 KiB pages, the longest run. Reads the list through the shell like ms_list_hash. */
static bool ms_list_layout(lagfx_protocol_t *p, const lagfx_guest_surface_t *gs, uint32_t *pages, uint32_t *runs, uint32_t *maxrun) {
    const lagfx_shell_callbacks_t *sh = ms_shell(p);
    if (!sh || !sh->read_memory || !gs->npages || gs->npages > 65536u) return false;
    uint32_t buf[1024], np = 0, nr = 0, run = 0, best = 0; uint64_t prev = 0;
    for (uint32_t i = 0; i < gs->npages; ) {
        uint32_t n = gs->npages - i < 1024u ? gs->npages - i : 1024u;
        if (!sh->read_memory(sh->opaque, gs->page_list_gpa + 4ull * i, 4u * n, buf)) return false;
        for (uint32_t k = 0; k < n; k++) {
            if (!(buf[k] & 1u)) { run = 0; continue; }
            const uint64_t gpa = (uint64_t)(buf[k] & ~1u) << 12;
            np++;
            if (run && gpa == prev + 0x4000u) run++; else { run = 1; nr++; }
            prev = gpa; if (run > best) best = run;
        }
        i += n;
    }
    *pages = np, *runs = nr, *maxrun = best;
    return true;
}
static void p541_note_write(lagfx_protocol_t *p, msurf_t *ms, uint64_t gen, const char *how) {
    if (!ms || ms->plane != MS_PLANE_RGB541 || ms->p541_wgen == gen) return;
    ms->p541_wgen = gen;
    if (MRUN(p).p541_write_use++ < 4u)
        LAGFX_WARN("g7-422f-rgb541: mapping %u (%ux%u) is WRITTEN by the GPU (%s): rendered into the RGB mirror only, NOT written back to the guest's YCbCr planes (no RGB -> YCbCr write-back; counted p541_write_use / p541_writes_not_written_back)", ms->mapping, ms->w, ms->h, how);
}
static void p541_skip_wb(lagfx_protocol_t *p, msurf_t *ms, uint64_t gen) {
    if (!ms || ms->plane != MS_PLANE_RGB541 || ms->p541_skip_gen == gen) return;
    ms->p541_skip_gen = gen;
    MRUN(p).p541_writes_not_written_back++;
}
/* guest Y + CbCr planes -> tight plane copies -> BGRA in the staging buffer -> image. Same contract as ms_pull (which calls it). */
static bool ms_pull_541(lagfx_protocol_t *p, mgr2_t *m, VkCommandBuffer cb, msurf_t *ms) {
    lagfx_guest_surface_t gs, gy, gc;
    const int r = ms_desc_541(p, ms->mapping, &gs, &gy, &gc);
    if (r < 0) { uint8_t d[LAGFX_SURF_DESC_FULL]; size_t n; if (ms_get_desc(p, ms->mapping, d, &n)) MAPUNS(p, 1); else MRUN(p).mapped_no_desc++; return false; }   /* no descriptor now (retried by the next exec) / the guest re-made the surface with another format */
    if (!r) return false;   /* counted by ms_desc_541 */
    if (gs.width != ms->w || gs.height != ms->h) { MAPUNS(p, 1); return false; }
    const uint32_t cw = lagfx_p422_chroma_width(ms->w);
    lagfx_guest_surface_xfer_stats_t sy, sc;
    memset(&sy, 0, sizeof sy); memset(&sc, 0, sizeof sc);
    if (lagfx_guest_surface_xfer(ms_shell(p), &gy, ms->p541_y, ms->w, ms->h, (size_t)ms->w, false, &sy) != LAGFX_OK ||
        lagfx_guest_surface_xfer(ms_shell(p), &gc, ms->p541_c, cw, ms->h, (size_t)cw * 2u, false, &sc) != LAGFX_OK) { MRUN(p).mapped_no_desc++; return false; }
    const lagfx_p422_csc_t csc = lagfx_p422_csc_from_env();
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const bool raw541 = lagfx_p422_rgb541_mode() == 2;   /* LAGFX_422F_RGB541=raw: (Cr, Y, Cb) unconverted, the guest kernel converts */
    if (!(raw541 ? lagfx_p422_raw_rows(lagfx_p422_chroma_from_env(), ms->w, ms->h, ms->p541_y, ms->w, ms->p541_c, (size_t)cw * 2u, true, ms->stage_map, (size_t)ms->w * 4u)
                 : lagfx_p422_convert_rows(&csc, lagfx_p422_chroma_from_env(), ms->w, ms->h, ms->p541_y, ms->w, ms->p541_c, (size_t)cw * 2u, true, ms->stage_map, (size_t)ms->w * 4u))) { MRUN(p).mapped_no_desc++; return false; }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const uint64_t ns = (uint64_t)((int64_t)(t1.tv_sec - t0.tv_sec) * 1000000000ll + (t1.tv_nsec - t0.tv_nsec));
    MRUN(p).mapped_uploaded++, MRUN(p).mapped_bytes_up += sy.bytes + sc.bytes, MRUN(p).mapped_pages_skipped += sy.pages_skipped + sc.pages_skipped;
    const uint64_t nup = ++MRUN(p).p541_uploads; MRUN(p).p541_convert_ns += ns; if (ns > MRUN(p).p541_convert_max_ns) MRUN(p).p541_convert_max_ns = ns;
    if (nup == 1u || nup == 10u || nup == 100u || nup == 1000u || nup == 10000u) {   /* the counters' only print site outside the g7-gpu-run summary (diag.c): bounded to five lines per run */
        char cs[96];
        LAGFX_LOG("g7-422f-rgb541-stats: uploads=%llu convert_ms_total=%.2f convert_ms_avg=%.3f convert_ms_max=%.3f last_ms=%.3f (%ux%u) created=%llu rejected_layout=%llu write_use=%llu writes_not_written_back=%llu usage_write_bits=%llu pages_skipped_this_upload=%llu; %s",
                  (unsigned long long)nup, (double)MRUN(p).p541_convert_ns / 1e6, (double)MRUN(p).p541_convert_ns / 1e6 / (double)nup, (double)MRUN(p).p541_convert_max_ns / 1e6, (double)ns / 1e6, ms->w, ms->h, (unsigned long long)MRUN(p).p541_created, (unsigned long long)MRUN(p).p541_rejected_layout,
                  (unsigned long long)MRUN(p).p541_write_use, (unsigned long long)MRUN(p).p541_writes_not_written_back, (unsigned long long)MRUN(p).p541_usage_write_bits, (unsigned long long)(sy.pages_skipped + sc.pages_skipped), p541_csc_str(cs, sizeof cs));
    }
    VkBufferImageCopy rg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { ms->w, ms->h, 1 } };
    lagfx_translate_blit_cmd_buffer_image(cb, ms->stage, ms->img, &rg, true);
    ms->up_epoch = m->epoch;
    ms->id_pl = gs.page_list_gpa, ms->id_alloc = gs.alloc, ms->id_first = gs.first_offset, ms->id_np = gs.npages, ms->id_row = gs.row_bytes, ms->id_hash = ms_list_hash(p, &gs), ms->id_set = true;
    ms->owed = false;
    return true;
}
static bool ms_pull(lagfx_protocol_t *p, mgr2_t *m, VkCommandBuffer cb, msurf_t *ms) {
    if (ms->up_epoch == m->epoch) return true;   /* already taken in this exec */
    if (ms->plane == MS_PLANE_RGB541) return ms_pull_541(p, m, cb, ms);
    ms_rel_drain(m);
    if (ms->rel) (void)ms_rel_blocked(p, ms);   /* a released surface whose descriptor changed is re-registered here (the pull below then reads the new pages); the pull itself only READS guest memory */
    lagfx_guest_surface_t gs;
    if (!ms_desc(p, ms->mapping, ms->plane, &gs)) return false;
    if (gs.width != ms->w || gs.height != ms->h || gs.fourcc != ms->fourcc || gs.plane != ms->plane) { MAPUNS(p, 1); return false; }   /* the guest re-made the surface with another size */
    lagfx_guest_surface_xfer_stats_t st;
    memset(&st, 0, sizeof st);
    if (lagfx_guest_surface_xfer(ms_shell(p), &gs, ms->stage_map, ms->w, ms->h, (size_t)ms->w * ms->bpp, false, &st) != LAGFX_OK) { MRUN(p).mapped_no_desc++; return false; }
    MRUN(p).mapped_uploaded++, MRUN(p).mapped_bytes_up += st.bytes, MRUN(p).mapped_pages_skipped += st.pages_skipped;
    VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { ms->w, ms->h, 1 } };
    lagfx_translate_blit_cmd_buffer_image(cb, ms->stage, ms->img, &r, true);
    ms->up_epoch = m->epoch;
    ms->id_pl = gs.page_list_gpa, ms->id_alloc = gs.alloc, ms->id_first = gs.first_offset, ms->id_np = gs.npages, ms->id_row = gs.row_bytes, ms->id_hash = ms_list_hash(p, &gs), ms->id_set = true, ms->id_pend = 0;
    ms->owed = false;   /* the guest's newer pixels replace whatever the GPU owed */
    ms_baseline(ms);    /* staging, image and guest agree on every row now */
    if (lagfx_a64_test_wbd_mutation != 4) ms->wsh_ok = false;   /* (mutation 4, tests only: no invalidation) the guest may have changed any row: the next full copy writes everything and takes a new baseline */
    ms->wcause = 1u << LAGFX_PERF_WBC_UPLOAD_RT;   /* write-back audit: whatever the GPU did before is superseded by the guest's bytes; a later writer of this exec adds its own bit */
    return true;
}

/* identity of the guest pages the mirror was last taken from (the descriptor has no generation): a sample whose identity changed between record and finish is not trusted */
static uint64_t ms_ident(const msurf_t *ms) {
    if (!ms->id_set) return 0;
    return ms->id_pl * 0x9e3779b97f4a7c15ull ^ ms->id_alloc * 0xc2b2ae3d27d4eb4full ^ ms->id_hash ^ ((uint64_t)ms->id_first << 32 | ms->id_np) ^ ms->id_row << 17;
}

/* the identity formula of ms_ident for a descriptor (the page-list hash is passed in) */
static uint64_t gs_ident(const lagfx_guest_surface_t *gs, uint64_t hash) {
    return gs->page_list_gpa * 0x9e3779b97f4a7c15ull ^ gs->alloc * 0xc2b2ae3d27d4eb4full ^ hash ^ ((uint64_t)gs->first_offset << 32 | gs->npages) ^ gs->row_bytes << 17;
}

#define WB_RETRY_MAX 8u
/* A write-back of this surface failed (descriptor unreadable, transfer failed, sync copy not done): the GPU image is still the newer one, so the surface is owed again
 * in EVERY mode and the next display command pays it (lagfx_a64_res_display_swap). Bounded so a surface the guest never maps again cannot cost a copy per display command forever. */
static void ms_owe(lagfx_protocol_t *p, msurf_t *ms) {
    ms->g1_valid = false;
    if (!ms->host_valid) return;
    ms_mark_all(ms, WBD_FAILED);   /* whatever failed, nothing about staging vs image is trusted any more: the next copy is a full one */
    if (ms->wb_retries >= WB_RETRY_MAX) { ms->owed = false; MRUN(p).wb_retry_exhausted++; return; }
    ms->wb_retries++, ms->owed = true; 
    MRUN(p).wb_retry_owed++;
}

/* The guest re-created the surface with another geometry / format under the same mapping id: this mirror surface is no longer a copy of anything (same as swap_done's drop). */
static void ms_drop_mapping(msurf_t *ms) { ms->g1_valid = false, ms->owed = false, ms->host_valid = false, ms->guest_stale = false, ms->id_set = false; }

/* ---- LAGFX_ARM64_MAPPED_RELEASE=1 (default off): the guest's mapper op 2 (IOSurface unmap) reaches the library (lagfx_arm64_mapping_released) ----
 * Before this, nothing told the library that a mapping was gone (docs/research/immediate-writeback-audit.md D5): an exec that still listed the object wrote the GPU image to whatever the descriptor and page
 * list still said, and the identity check passes when the guest left them untouched. The event is QUEUED by the caller's thread (no lock) and APPLIED here, under the exec lock, at the start of every record /
 * finish / pull of a mapped surface: every surface of that mapping id (planes included) is marked released, its owed write-back is discarded, and a copy that was recorded but not finished is dropped at its finish.
 * A released surface stays in the registry (objects over it keep working; reads are unchanged) but is never written to the guest until the descriptor read at record / finish / pull differs from the identity
 * the mirror held at the release (a new surface under the same id): then it is re-registered (mgen + 1, mirror invalid = pulled again from the NEW pages) and that first write is dropped. Same descriptor and
 * page list = still released: if the guest re-used the SAME pages for a new surface with the same list this cannot be told apart (ABA, documented). Without the switch nothing here is ever reached. */
static void ms_rel_apply(mgr2_t *m, uint32_t mapping) {
    lagfx_protocol_t *p = m->p;
    unsigned hit = 0;
    for (uint32_t i = 0; i < m->nms; i++) {
        msurf_t *ms = m->ms[i];
        if (ms->mapping != mapping || ms->rel) continue;
        hit++;
        { uint32_t k = m->tomb_next++ % 64u; m->tomb[k].used = true, m->tomb[k].idset = ms->id_set, m->tomb[k].mapping = mapping, m->tomb[k].plane = ms->plane, m->tomb[k].w = ms->w, m->tomb[k].h = ms->h, m->tomb[k].fourcc = ms->fourcc, m->tomb[k].mgen = ms->mgen,
            m->tomb[k].np = ms->id_np, m->tomb[k].first = ms->id_first, m->tomb[k].pl = ms->id_pl, m->tomb[k].alloc = ms->id_alloc, m->tomb[k].row = ms->id_row, m->tomb[k].hash = ms->id_hash; }
        const int was_owed = ms->owed;
        ms->rel = true, ms->rel_gen = ms->mgen;
        ms->rel_id_set = ms->id_set, ms->rel_id_pl = ms->id_pl, ms->rel_id_alloc = ms->id_alloc, ms->rel_id_row = ms->id_row, ms->rel_id_hash = ms->id_hash, ms->rel_id_first = ms->id_first, ms->rel_id_np = ms->id_np;
        if (ms->owed) MRUN(p).rel_owed_discarded++;
        if (ms->down_pending) MRUN(p).rel_inflight++;
        ms->owed = false, ms->wb_retries = 0, ms->g1_valid = false, ms->down_skip = false;
        MRUN(p).rel_applied++;
        { static unsigned nlog; if (nlog++ < 32u) LAGFX_LOG("g7-mapped-release: mapping %u %ux%u plane %u generation %u released (owed_discarded=%d in_flight=%d)", mapping, ms->w, ms->h, ms->plane, ms->mgen, was_owed, ms->down_pending ? 1 : 0); }   /* bounded: the first 32 */
    }
    if (!hit) MRUN(p).rel_no_surface++;
}
/* a NEW mirror surface for a mapping that was released while another surface of the same key was registered: born released while its descriptor is the one the released surface held (the guest did not re-map it);
 * a different descriptor / page list = a new surface under the id: the tombstone goes, generation = the old one + 1. */
static void ms_tomb_check(lagfx_protocol_t *p, mgr2_t *m, msurf_t *ms, const lagfx_guest_surface_t *gs) {
    for (uint32_t k = 0; k < 64u; k++) {
        if (!m->tomb[k].used || m->tomb[k].mapping != ms->mapping || m->tomb[k].plane != ms->plane || m->tomb[k].w != ms->w || m->tomb[k].h != ms->h || m->tomb[k].fourcc != ms->fourcc) continue;
        const bool same = m->tomb[k].idset && gs->page_list_gpa == m->tomb[k].pl && gs->alloc == m->tomb[k].alloc && gs->first_offset == m->tomb[k].first && gs->npages == m->tomb[k].np && gs->row_bytes == m->tomb[k].row &&
                          (!m->tomb[k].hash || ms_list_hash(p, gs) == m->tomb[k].hash);
        ms->mgen = m->tomb[k].mgen + 1u;
        m->tomb[k].used = false;
        if (same) {
            ms->rel = true, ms->rel_id_set = true, ms->rel_gen = m->tomb[k].mgen, ms->rel_id_pl = m->tomb[k].pl, ms->rel_id_alloc = m->tomb[k].alloc, ms->rel_id_row = m->tomb[k].row, ms->rel_id_hash = m->tomb[k].hash, ms->rel_id_first = m->tomb[k].first, ms->rel_id_np = m->tomb[k].np;
            ms->mgen = m->tomb[k].mgen; MRUN(p).rel_applied++;
        } else MRUN(p).rel_rereg++;
        return;
    }
}
static void ms_rel_drain(mgr2_t *m) {
    lagfx_protocol_t *p = m->p;
    if (!atomic_load_explicit(&p->rel_pending, memory_order_acquire)) return;
    uint32_t ids[64], n;
    while (atomic_flag_test_and_set_explicit(&p->rel_lock, memory_order_acquire)) {}
    n = p->rel_n; memcpy(ids, p->rel_q, n * sizeof ids[0]); p->rel_n = 0;
    atomic_store_explicit(&p->rel_pending, 0, memory_order_release);
    atomic_flag_clear_explicit(&p->rel_lock, memory_order_release);
    for (uint32_t i = 0; i < n; i++) ms_rel_apply(m, ids[i]);
}
/* true = still released (no write). false = not released, or just re-registered (descriptor / page list differs from what the mirror held at the release). The descriptor read does not count as a failed
 * descriptor in the g7-gpu-run counters (a released mapping's slot is normally unreadable). */
static bool ms_rel_blocked(lagfx_protocol_t *p, msurf_t *ms) {
    if (!ms->rel) return false;
    lagfx_guest_surface_t gs;
    const uint64_t nd = MRUN(p).mapped_no_desc, nu = MRUN(p).mapped_unsupported;
    const bool ok = ms_desc(p, ms->mapping, ms->plane, &gs);
    MRUN(p).mapped_no_desc = nd, MRUN(p).mapped_unsupported = nu;
    if (!ok) { MRUN(p).rel_desc_unreadable++; return true; }
    if (gs.width != ms->w || gs.height != ms->h || gs.fourcc != ms->fourcc || gs.plane != ms->plane) return true;   /* another geometry under the id is another surface (the registry key differs): this one stays released */
    const bool same = ms->rel_id_set && gs.page_list_gpa == ms->rel_id_pl && gs.alloc == ms->rel_id_alloc && gs.first_offset == ms->rel_id_first && gs.npages == ms->rel_id_np && gs.row_bytes == ms->rel_id_row &&
                      (!ms->rel_id_hash || ms_list_hash(p, &gs) == ms->rel_id_hash);
    if (same) return true;
    ms->rel = false, ms->rel_id_set = false, ms->mgen++;
    ms_mark_all(ms, WBD_REMAP); ms_drop_mapping(ms);
    MRUN(p).rel_rereg++;
    { static unsigned nlog; if (nlog++ < 32u) LAGFX_LOG("g7-mapped-release: mapping %u %ux%u plane %u re-registered with another descriptor / page list: generation %u", ms->mapping, ms->w, ms->h, ms->plane, ms->mgen); }
    return false;
}

/* image -> staging buffer (recorded); only a surface that holds meaningful pixels (host_valid). Once per epoch.
 * LAGFX_WB_DIRTY=1: only the rows recorded GPU work may have written since the last successful write-back (msurf_t.dy0..dy1) are copied, a full copy when nothing is known (dall) or the list
 * says the GPU wrote the surface but no tracked writer ran. LAGFX_WB_DIRTY=2 computes the same band, copies everything and checks that the rows outside the band did not change. */
static bool ms_pages_hash(lagfx_protocol_t *p, const msurf_t *ms, const lagfx_guest_surface_t *gs, uint64_t *out);
static bool ms_desc(lagfx_protocol_t *p, uint32_t mapping, uint32_t plane, lagfx_guest_surface_t *gs);
/* G1 (LAGFX_WB_G1=1): 0 (G1_SKIP) when the image -> staging -> guest copy of this surface provably writes the bytes the guest pages already hold, else the reason the full copy stays.
 * Proof: the tracking says the GPU image equals the staging bytes on every row (not dall, empty hull, not guest_stale, nothing in flight), the surface is the same image / generation / guest mapping the last
 * successful write-back was taken from, and the guest pages hash to exactly what they held right after that write-back (so no CPU write, alias write or pull changed them either). The remaining assumption is the one
 * LAGFX_WB_DIRTY_SKIP_CLEAN already makes: a GPU write is either tracked or flagged in the exec list (flag 2 -> guest_stale). Device-unverified. */
static unsigned g1_check(mgr2_t *m, const msurf_t *ms) {
    const int mu = lagfx_a64_test_g1_mutation;
    if (mu != 6 && ms->plane != 0) return G1_PLANE;
    if (mu != 1 && !ms->g1_valid) return G1_NO_BASELINE;
    if (mu != 2 && (ms->dall || ms->dy0 < ms->dy1)) return G1_DIRTY;
    if (mu != 3 && ms->guest_stale) return G1_STALE_UNTRACKED;
    if (mu != 4 && ms->down_pending) return G1_PENDING;
    if (mu != 5 && (!ms->id_set || ms->wgen != ms->g1_wgen || ms->img != ms->g1_img || ms_ident(ms) != ms->g1_ident)) return G1_IDENTITY;
    lagfx_guest_surface_t gs;
    if (!ms_desc(m->p, ms->mapping, ms->plane, &gs)) return G1_DESC;
    if (gs.width != ms->w || gs.height != ms->h || gs.fourcc != ms->fourcc || gs.plane != ms->plane) return G1_IDENTITY;
    if (mu != 5 && (gs.page_list_gpa != ms->id_pl || gs.alloc != ms->id_alloc || gs.first_offset != ms->id_first || gs.npages != ms->id_np || gs.row_bytes != ms->id_row)) return G1_IDENTITY;
    uint64_t h;
    if (!ms_pages_hash(m->p, ms, &gs, &h)) return G1_HASH_UNREADABLE;
    if (mu != 7 && h != ms->g1_hash) return G1_GUEST_CHANGED;
    return G1_SKIP;
}
static bool ms_record_down(mgr2_t *m, VkCommandBuffer cb, msurf_t *ms, uint64_t gen) {
    if (ms->plane == MS_PLANE_RGB541) { p541_skip_wb(m->p, ms, gen); return false; }   /* an RGB image has no way back into the guest's YCbCr planes: never copied down, never written (counted) */
    ms_rel_drain(m);
    if (ms->rel && ms_rel_blocked(m->p, ms)) { MRUN(m->p).rel_recorded_skipped++; ms->owed = false; return false; }   /* released and not re-registered: nothing is copied for a write-back that cannot happen */
    if (!ms->host_valid) return false;
    if (ms->refused_gen == gen && ms->down_gen != gen) MRUN(m->p).wb_after_refused_pass++;   /* once per surface and exec */
    if (ms->down_gen == gen && ms->down_pending) return true;
    ms->down_skip = false;
    if (g1_on()) {   /* G1: nothing to copy when the guest already holds exactly the bytes a copy would write (g1_check); otherwise the unchanged paths below run */
        /* LAGFX_WB_DIRTY=2 is the verification mode: its audit needs the real full copy of every write-back (ms_finish_down compares the staging rows outside the projected band), so G1 never skips under it */
        const unsigned why = (wbd_mode() == 2 && lagfx_a64_test_g1_mutation != 8) ? (unsigned)G1_WBD_VERIFY : g1_check(m, ms);
        if (why == G1_SKIP) {
            ms->down_skip = true, ms->down_pending = true, ms->down_epoch = m->epoch, ms->down_gen = gen;   /* counted (g1_skipped*) only when ms_finish_down completes it */
            return true;
        }
        MRUN(m->p).g1_fallback[why < G1_COUNT ? why : G1_COUNT - 1u]++;
    }
    const int wm = wbd_mode();
    const uint64_t row_b = (uint64_t)ms->w * ms->bpp, full_b = row_b * ms->h;
    uint32_t y0 = 0, y1 = ms->h; bool all = true; unsigned why = WBD_NONE;   /* the band the tracking asks for; all: it covers every row */
    if (wm) {
        if (ms->dall) why = ms->dall_why ? ms->dall_why : WBD_BASELINE;
        else if (ms->dy0 >= ms->dy1) {   /* no tracked row */
            if (ms->guest_stale) why = WBD_STALE_NO_WRITE;
            else if (wbd_skip_clean()) y0 = y1 = 0, all = false;   /* nothing written, nothing owed: no row (opt-in: the guest keeps whatever its CPU wrote meanwhile) */
            else why = WBD_CLEAN_SYNC;
        }
        else {
            y0 = ms->dy0, y1 = ms->dy1 < ms->h ? ms->dy1 : ms->h;
            all = y0 == 0 && y1 >= ms->h;
            if (all) MRUN(m->p).wbd_full_cover++;
        }
        if (why != WBD_NONE) y0 = 0, y1 = ms->h, all = true;
        MRUN(m->p).wbd_rows_equiv += ms->h, MRUN(m->p).wbd_rows_actual += y1 - y0;
        if (!all) { if (y1 > y0) MRUN(m->p).wbd_bands++; else MRUN(m->p).wbd_skip_clean++; }
        else { MRUN(m->p).wbd_full++; if (why != WBD_NONE) MRUN(m->p).wbd_full_why[why < 16u ? why : 15u]++, MRUN(m->p).wbd_full_why_bytes[why < 16u ? why : 15u] += full_b; }
    }
    if (!all && y1 > y0 && (lagfx_a64_test_wbd_mutation == 1 || lagfx_a64_test_wbd_mutation == 2)) { if (lagfx_a64_test_wbd_mutation == 1) y1--; else y0++; }   /* tests only: a deliberately wrong band (one row short at the bottom / the top); the tests must notice */
    const bool real_band = wm == 1 && !all;   /* mode 2 projects the band but copies everything */
    const uint64_t band_b = (uint64_t)(y1 - y0) * row_b;
    barrier(cb);
    if (wm == 2) {   /* verify: keep the staging bytes of before this copy; finish compares the rows outside the band with the full copy's result */
        if (!ms->shadow) ms->shadow = malloc((size_t)full_b);
        if (ms->shadow) memcpy(ms->shadow, ms->stage_map, (size_t)full_b);
        ms->vchk = ms->shadow && !all, ms->vy0 = y0, ms->vy1 = y1;
    } else ms->vchk = false;
    if (!real_band) {
        VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { ms->w, ms->h, 1 } };
        lagfx_translate_blit_cmd_buffer_image(cb, ms->stage, ms->img, &r, false);
        ms->down_y0 = 0, ms->down_y1 = ms->h, ms->down_all = true;
    } else {
        if (y1 > y0) {
            VkBufferImageCopy r = { .bufferOffset = (VkDeviceSize)y0 * row_b, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageOffset = { 0, (int32_t)y0, 0 }, .imageExtent = { ms->w, y1 - y0, 1 } };
            lagfx_translate_blit_cmd_buffer_image(cb, ms->stage, ms->img, &r, false);
        }
        ms->down_y0 = y0, ms->down_y1 = y1, ms->down_all = false;
    }
    MRUN(m->p).wbd_img_equiv += full_b, MRUN(m->p).wbd_img_actual += wm == 2 ? band_b : real_band ? band_b : full_b;
    host_barrier(m, cb);
    barrier(cb);
    ms->down_pending = true, ms->down_epoch = m->epoch, ms->down_gen = gen;
    if (lagfx_rb_enabled()) lagfx_rb_record(vk_of(m->p), &ms->rb, cb, ms->img, ms->format, ms->usage, VK_IMAGE_LAYOUT_GENERAL, ms->w, ms->h, ms->bpp, ms->mapping, ms_ident(ms), gen, (uint64_t)m->p->diag2.disp.op_swap);   /* read-only extra copy of the same image for the g7-gpu-readback line (LAGFX_GPU_READBACK=1 only) */
    return true;
}

/* LAGFX_WB_VERIFY=1 only: read-only check that the guest pages hold what was just written (see lagfx_guest_surface_verify). Never changes ms or the guest. */
static void ms_wb_verify(lagfx_protocol_t *p, msurf_t *ms, const lagfx_guest_surface_t *gs) {
    static lagfx_wbv_gate_t gates[2];   /* [0] BGRA, [1] RGhA: the big display surface has its own budget, the many small BGRA ones must not use it up */
    static uint32_t lines;
    if (gs->bpp != 4u && gs->bpp != 8u) return;
    lagfx_wbv_gate_t *gate_p = &gates[gs->bpp == 8u];
    if (!lagfx_wbv_admit(gate_p, lagfx_wbv_now_ns())) {
        if (gate_p->done >= LAGFX_WBV_MAX_COMPARES && !gate_p->capped_logged && lines < 40u) gate_p->capped_logged = true, lines++, LAGFX_WARN("wbverify cap reached (%u compares, bpp %u)", LAGFX_WBV_MAX_COMPARES, gs->bpp);
        return;
    }
    lagfx_wbv_result_t r;
    lagfx_status_t st = lagfx_guest_surface_verify(ms_shell(p), gs, ms->stage_map, ms->w, ms->h, (size_t)ms->w * ms->bpp, &r);
    if (lines >= 40u) return;
    lines++;
    unsigned long long swap = (unsigned long long)p->diag2.disp.op_swap;
    if (st != LAGFX_OK) { LAGFX_WARN("wbverify swap=%llu ms=%u %ux%u row=%llu first=%u npages=%u fourcc=%08x: read-back failed (status %d)", swap, ms->mapping, ms->w, ms->h, (unsigned long long)gs->row_bytes, gs->first_offset, gs->npages, gs->fourcc, (int)st); return; }
    LAGFX_WARN("wbverify swap=%llu ms=%u %ux%u row=%llu first=%u npages=%u fourcc=%08x bpp=%u rgb_mismatch=%llu alpha_only_mismatch=%llu of %llu first_diff=%d,%d pages_skipped=%llu hash_algo=%s hash_written=%016llx hash_guest=%016llx hash_guest2=%016llx stable=%d readback_sync=%s half_nonfinite_px=%llu half_negative_px=%llu half_above_one_px=%llu (raw guest-page round trip only: no GPU image, no colour)",
               swap, ms->mapping, r.w, r.h, (unsigned long long)gs->row_bytes, gs->first_offset, gs->npages, gs->fourcc, r.bpp, (unsigned long long)r.rgb_mismatch, (unsigned long long)r.alpha_only_mismatch, (unsigned long long)r.pixels,
               r.first_x, r.first_y, (unsigned long long)r.pages_skipped, r.bpp == 8u ? "u64_fnv1a_full" : "pvgpix_u32_fnv1a_full", (unsigned long long)r.hash_buf, (unsigned long long)r.hash_guest, (unsigned long long)r.hash_guest2, r.stable ? 1 : 0, lagfx_rb_enabled() ? "on" : "off",
               (unsigned long long)r.half_nonfinite, (unsigned long long)r.half_negative, (unsigned long long)r.half_above_one);
}

/* ---- remap catch-up guard -------------------------------------------------------------------------------------------------------------------------------------------------------------------
 * Seeing the SAME new page list twice (ms_finish_down / ms_remap_scan) proves only that the list is stable, not that the guest did not write pixels into the new pages itself (the protocol gives no
 * guarantee that it flags such a surface with resource flag 0x01: docs/writeback-dirty-region.md section 3 names flag 1 as the guest's announcement, but Apple's own host maps display surfaces
 * zero-copy (devices/pvg_metal.m makeMappedTexture), where a CPU write needs no announcement). So the first sighting records a hash of the new pages' bytes and the confirming one writes the GPU image
 * there only if the pages still hold exactly those bytes. Changed = the guest wrote them: the guest wins (the surface is re-read by the next use like a flag-1 surface, nothing is written).
 * Cost: one read + hash of the surface per sighting, only on a remap event (never on the normal path); counted. Not covered: pixels the guest wrote BEFORE the first sighting (indistinguishable from content
 * that was always there).
 *
 * ---- The two residual windows: what the shell interface offers to close them (analysis only; NOTHING below is implemented, no behaviour depends on it) -------------------------------------------------------
 * "flag 1" = bit 0 of the per-resource flags of an exec ({u32 ref, u32 flags}, see the flag rules in arm64_resources.h): "the guest wrote it". It sets host_valid = false / guest_stale = false, so the next ms_pull re-reads the WHOLE
 * surface from the guest pages. It is an announcement by the guest driver, per exec and per resource, without any page / row information, and it is not guaranteed (Apple maps display surfaces zero-copy, a CPU write needs none).
 *   Window 1 (pixels written into the new pages after the remap but BEFORE the first sighting, no flag 1): the first hash is taken from content the guest already changed, so it is the baseline of the later comparison.
 *   Window 2 (check-then-write): ms_pend_untouched() hashes the pages, then ms_finish_down() writes the whole image through lagfx_guest_surface_xfer(to_guest); a guest write between the end of the confirming hash and the last row
 *   written is overwritten (tests/remap-guest-write-unit.c: injection points b1 < i <= w, count them in its OBS lines). Its length is the write-back of one surface (rows x row_bytes through shell.write_memory), not a fixed time.
 * Facilities that EXIST toward the guest's memory (include/libapplegfx-vulkan.h, src/memory/task.c, grep for mprotect / dirty / generation / uffd): lagfx_shell_callbacks_t.read_memory / write_memory = one-shot DMA copies by guest-physical
 * address (no compare-and-swap, no version, no lock against a running vCPU); create_task / map_memory / unmap_memory = the task VA aliases of guest RAM (src/memory/task.c: memfd + mmap / mremap; its only mprotect applies the
 * requested protection to the HOST alias: a vCPU writes through the guest's own mapping and is not trapped by it); raise_interrupt. lagfx_device_ext_t: display_command (the shell sees the Display ops 1 set-page / 2 ack / 8 swap
 * with the raw command, i.e. it knows the instant of a remap) and get_surface_desc (descriptor snapshot: page list, alloc, first offset, row; the library compares them for identity at every finish: ms->id_*, ms_list_hash).
 * NOT present anywhere: a page generation counter of the guest, a dirty / write log, write protection of guest pages, a "pages written since" query. The generation counters in this file (m->epoch, ms->down_gen, up_epoch, o->wgen)
 * number the HOST's own copies; they say nothing about guest writes (docs/writeback-dirty-region.md section 3: "there is no guest write notification for the pages' contents").
 * What could close them WITHOUT stopping the vCPUs (all need work outside the library's current surface; the first needs none):
 *   (1) window 2, library only: verify-then-write per band instead of per surface. Keep one hash per band (e.g. 64 KiB) from the first sighting, and per band re-read + compare + write immediately, so the check and the write are
 *       one band's latency apart (microseconds to a millisecond) instead of a whole surface's. It does not make the check atomic, it shrinks the window by about rows / band-rows; cost: one more read of the surface at the confirming sighting
 *       (already paid once for the hash) and a bands table. Residual: a write inside one band's check -> write gap.
 *   (2) windows 1 and 2, needs a NEW optional ext callback (appended after reserved_ext semantics: struct_size-gated, default NULL = today's behaviour) backed by the hypervisor's dirty tracking, e.g. QEMU's per-RAMBlock dirty bitmap
 *       (DIRTY_MEMORY_VGA client, the one display devices use; fed by KVM / HVF dirty logging, which write-protects stage-2 pages and flushes TLBs, without a stop-the-world): `page_dirty_test_and_clear(opaque, gpa, len)`. The shell already receives
 *       op 1 (set-page) through display_command: it (or the library on the first sighting) clears the bits of the new page list at that instant; the library tests them at the first sighting (dirty = the guest wrote after the remap
 *       -> guest wins: closes window 1) and again right after the write-back (dirty = the guest wrote during the copy -> counted; the write cannot be undone but the loss becomes visible, and the surface can be re-read at once).
 *       Dirty logging has a cost on the vCPUs (write faults on first write per page per sync period) and is per RAMBlock / memslot in the shell: a decision for the shell's owner, and it must exist on the platform (KVM, HVF; not on a TCG-less path).
 *   (3) NOT possible from the library side alone: write-protecting the guest's pages (a host mprotect of the task alias does not trap the guest), or an atomic compare-and-write over guest RAM.
 * Device data that would show whether any of this matters: the new remap_guard_* fields of the shutdown line g7-res-mirror (blocked > 0 proves the guest writes into new pages without flag 1; hash_failed > 0 = unreadable pages), plus the
 * count of mapped_remapped (g7-gpu-run); window 1 and 2 hits themselves are invisible by construction without (2). */
int lagfx_a64_test_remap_guard_off;   /* tests only (never from env / protocol input): 1 = the guard is off (the behaviour of commit 40aa699), for the before / after comparison of tests/cursor-afterimage-unit.c */
static uint64_t g_rg_hashes, g_rg_hash_bytes, g_rg_blocked, g_rg_hash_failed;
void lagfx_a64_remap_guard_stats(uint64_t out[4]) { out[0] = g_rg_hashes, out[1] = g_rg_hash_bytes, out[2] = g_rg_blocked, out[3] = g_rg_hash_failed; }   /* hashes, bytes hashed, blocked, hash failures: printed in the shutdown line g7-res-mirror (lagfx_a64_res_mirror_line) */
void lagfx_a64_test_remap_guard_stats(uint64_t out[4]) { lagfx_a64_remap_guard_stats(out); }
/* FNV-style hash of the surface's pixel bytes (tight rows, absent pages read as zero) in bands of at most ~1 MiB; false if a band cannot be read. */
static uint64_t ms_hash_band(uint64_t h, const uint8_t *buf, size_t nb) {   /* one band's bytes into the running hash (the band split matters: the 8-byte loop restarts per band) */
    size_t i = 0;
    for (; i + 8 <= nb; i += 8) { uint64_t v; memcpy(&v, buf + i, 8); h = (h ^ v) * 1099511628211ull; h ^= h >> 29; }
    for (; i < nb; i++) h = (h ^ buf[i]) * 1099511628211ull;
    return h;
}
/* Test hook (tests/guest-hash-coverage-unit.c): the surface hash must see EVERY byte (original Henge d3e3659: a hash that read 8 bytes per 64 missed 582 of 4096 single-byte changes and left stale frames on screen). */
uint64_t lagfx_a64_hash_band_for_test(uint64_t h, const uint8_t *buf, size_t nb) { return ms_hash_band(h, buf, nb); }
static uint32_t ms_hash_rows(const msurf_t *ms, size_t rb) { uint32_t rows = (uint32_t)((1u << 20) / rb); if (!rows) rows = 1; return rows > ms->h ? ms->h : rows; }
/* The same hash over the staging bytes (tight rows, same band split as ms_pages_hash): what a write-back of the WHOLE surface leaves in the guest pages. The staging buffer is host memory the guest cannot write. No guest access, not counted as a remap-guard hash. */
static uint64_t ms_stage_hash(const msurf_t *ms) {
    const size_t rb = (size_t)ms->w * ms->bpp;
    const uint32_t rows = ms_hash_rows(ms, rb);
    uint64_t h = 1469598103934665603ull;
    for (uint32_t y = 0; y < ms->h; y += rows) { const uint32_t n = ms->h - y < rows ? ms->h - y : rows; h = ms_hash_band(h, (const uint8_t *)ms->stage_map + (size_t)y * rb, (size_t)n * rb); }
    return h ? h : 1;
}
static bool ms_pages_hash(lagfx_protocol_t *p, const msurf_t *ms, const lagfx_guest_surface_t *gs, uint64_t *out) {
    const lagfx_shell_callbacks_t *sh = ms_shell(p);
    const size_t rb = (size_t)ms->w * ms->bpp;
    if (!sh || !rb || !ms->h) return false;
    const uint32_t rows = ms_hash_rows(ms, rb);
    uint8_t *buf = malloc((size_t)rows * rb);
    if (!buf) return false;
    uint64_t h = 1469598103934665603ull;
    bool ok = true;
    for (uint32_t y = 0; y < ms->h && ok; y += rows) {
        const uint32_t n = ms->h - y < rows ? ms->h - y : rows;
        lagfx_guest_surface_t g2 = *gs;
        const uint64_t fo = (uint64_t)gs->first_offset + (uint64_t)y * gs->row_bytes;
        lagfx_guest_surface_xfer_stats_t st;
        memset(&st, 0, sizeof st);
        if (fo > 0xffffffffull) { ok = false; break; }
        g2.first_offset = (uint32_t)fo, g2.height = n;
        if (lagfx_guest_surface_xfer(sh, &g2, buf, ms->w, n, rb, false, &st) != LAGFX_OK) { ok = false; break; }
        const size_t nb = (size_t)n * rb;
        h = ms_hash_band(h, buf, nb);
        g_rg_hash_bytes += nb;
    }
    free(buf);
    g_rg_hashes++;
    if (!ok) { g_rg_hash_failed++; return false; }
    *out = h ? h : 1;
    return true;
}
/* first sighting of a new mapping: remember what its pages hold (false: cannot be verified later, the caller does not make it pending) */
static bool ms_pend_snapshot(lagfx_protocol_t *p, msurf_t *ms, const lagfx_guest_surface_t *gs) {
    if (lagfx_a64_test_remap_guard_off) { ms->pend_hash = 0; return true; }
    return ms_pages_hash(p, ms, gs, &ms->pend_hash);
}
/* confirming sighting: true = the new pages still hold what they held at the first sighting (the GPU image may be written there). False = the guest changed them (or they cannot be read): the guest's bytes
 * win, the surface is treated as guest-written (re-read by its next use, nothing is written, no longer pending). */
static bool ms_pend_untouched(lagfx_protocol_t *p, msurf_t *ms, const lagfx_guest_surface_t *gs) {
    if (lagfx_a64_test_remap_guard_off) return true;
    uint64_t h;
    if (ms_pages_hash(p, ms, gs, &h) && h == ms->pend_hash) return true;
    g_rg_blocked++;
    ms->id_pend = 0, ms->pend_hash = 0, ms->host_valid = false, ms->guest_stale = false, ms->owed = false;
    ms_mark_all(ms, WBD_REMAP);
    return false;
}

/* LAGFX_WB_READBENCH=1 (default off, product code, no effect on the copy): for the first few write-backs of >= 1 MiB, how fast does the CPU read the staging buffer compared with plain RAM?
 * Logs ns / MB/s of memcpy(staging -> RAM), memcpy(RAM -> RAM), hash(staging) and hash(RAM) so a device log separates "reading staging is slow" from "the algorithm / the guest write is slow". */
static void wb_readbench(const msurf_t *ms) {
    static _Atomic unsigned done;
    const char *e = getenv("LAGFX_WB_READBENCH");
    if (!e || e[0] != '1' || e[1] || !ms->stage_map) return;
    const size_t n = (size_t)ms->w * ms->bpp * ms->h;
    const char *mn = getenv("LAGFX_WB_READBENCH_MIN");   /* bytes; default 1 MiB (a test sets it lower) */
    const size_t minb = mn ? (size_t)strtoull(mn, NULL, 10) : (size_t)1 << 20;
    if (n < minb || !n || atomic_load(&done) >= 6u) return;
    atomic_fetch_add(&done, 1u);
    uint8_t *a = malloc(n), *b = malloc(n);
    if (!a || !b) { free(a); free(b); return; }
    memset(a, 1, n), memset(b, 2, n);   /* first touch outside the timed part */
    const uint64_t t0 = up_now_ns();
    memcpy(a, ms->stage_map, n);
    const uint64_t t1 = up_now_ns();
    memcpy(b, a, n);
    const uint64_t t2 = up_now_ns();
    const uint64_t h1 = lagfx_wba_hash(ms->stage_map, n);
    const uint64_t t3 = up_now_ns();
    const uint64_t h2 = lagfx_wba_hash(a, n);
    const uint64_t t4 = up_now_ns();
    #define MBS(dt) ((dt) ? (double)n / 1048576.0 / ((double)(dt) / 1e9) : 0.0)
    LAGFX_WARN("g7-wb-readbench: mapping=%u bytes=%zu staging_to_ram_copy_ns=%llu (%.0f MiB/s) ram_to_ram_copy_ns=%llu (%.0f MiB/s) hash_staging_ns=%llu (%.0f MiB/s) hash_ram_ns=%llu (%.0f MiB/s) same_hash=%d",
               ms->mapping, n, (unsigned long long)(t1 - t0), MBS(t1 - t0), (unsigned long long)(t2 - t1), MBS(t2 - t1), (unsigned long long)(t3 - t2), MBS(t3 - t2), (unsigned long long)(t4 - t3), MBS(t4 - t3), h1 == h2);
    #undef MBS
    free(a); free(b);
}
/* after the fence: staging buffer -> guest pages (rows at first_offset + y * row; absent pages skipped and counted).
 * Returns 1 written, 0 not written (descriptor unreadable: counted, owed again in every mode (ms_owe, bounded by WB_RETRY_MAX); transfer failed: owed again likewise; or this generation recorded nothing for the surface), -1 the guest re-mapped the surface since the pixels were taken (dropped). */
static int ms_finish_down(lagfx_protocol_t *p, msurf_t *ms, uint64_t gen) {
    if (ms->plane == MS_PLANE_RGB541) { p541_skip_wb(p, ms, gen); return 0; }   /* nothing was recorded for it (ms_record_down) and nothing is owed: the guest planes stay the guest's */
    ms_rel_drain(ms->m);   /* an unmap that arrived while the copy was in flight is applied BEFORE the copy is judged: it is counted in_flight and dropped below */
    if (!ms->down_pending || ms->down_gen != gen) { if (ms->down_gen != gen) MRUN(p).wb_down_skipped_not_recorded++; return 0; }   /* (same generation, already finished: a second ref of the same surface in one exec, not counted) */   /* this exec / sync / swap copy did not record the copy for this surface: its staging bytes are not ours to write (a pending recording of another generation is left alone) */
    ms->down_pending = false;
    if (ms->rel) {   /* released (mapper op 2) since the copy was recorded, or still released: NO write to the old page list. Re-registered (descriptor changed): this write is dropped too, like the first sighting of a remap; the next pull takes the new pages */
        ms->owed = false, ms->down_skip = false, ms->vchk = false, ms->g1_valid = false;
        (void)ms_rel_blocked(p, ms);
        MRUN(p).rel_wb_dropped++;
        return 0;
    }
    lagfx_guest_surface_t gs;
    if (lagfx_a64_test_hook == 4 ? (lagfx_a64_test_hook = 0, true) : !ms_desc(p, ms->mapping, ms->plane, &gs)) { ms_owe(p, ms); MRUN(p).wb_finish_desc_unreadable_owed++; return 0; }   /* descriptor unreadable: counted and owed again in every mode (ms_owe); the next display command retries, up to WB_RETRY_MAX consecutive failures */
    if (gs.width != ms->w || gs.height != ms->h || gs.fourcc != ms->fourcc || gs.plane != ms->plane) { MAPUNS(p, 2); ms_mark_all(ms, WBD_REMAP); ms_drop_mapping(ms); return -1; }
    if (ms->id_set && (gs.page_list_gpa != ms->id_pl || gs.alloc != ms->id_alloc || gs.first_offset != ms->id_first || gs.npages != ms->id_np || gs.row_bytes != ms->id_row ||
                      (ms->id_hash && ms_list_hash(p, &gs) != ms->id_hash))) {
        /* the guest re-mapped the surface since the pixels were taken. THIS write-back is dropped (the pixels may belong to a mapping that is gone). If the SAME new mapping is seen by the next finish too
         * (the guest did not go back to the old pages and did not flag the surface as guest-written), it is the surface's mapping now: adopt it and write the whole image there (WBD_REMAP below makes the
         * copy a full one). Before, the flag-4 / immediate paths (they ignore the -1) kept the OLD identity and dropped EVERY later write-back of that surface until the guest flagged it guest-written. */
        const uint64_t gi = gs_ident(&gs, ms_list_hash(p, &gs));
        if (ms->id_pend && ms->id_pend == gi && !ms_pend_untouched(p, ms, &gs)) return -1;   /* the guest wrote the new pages since the first sighting: not overwritten (ms_pend_untouched) */
        if (ms->id_pend && ms->id_pend == gi) { ms->id_pl = gs.page_list_gpa, ms->id_alloc = gs.alloc, ms->id_first = gs.first_offset, ms->id_np = gs.npages, ms->id_row = gs.row_bytes, ms->id_hash = ms_list_hash(p, &gs), ms->id_pend = 0; }
        else { MRUN(p).mapped_remapped++; ms_mark_all(ms, WBD_REMAP); if (!ms->id_pend) ms->wb_retries = 0; /* a remap is not a failed transfer: a surface whose retries were used up by an earlier failure can still be caught up (ms_remap_scan) */ ms->id_pend = ms_pend_snapshot(p, ms, &gs) ? gi : 0; return -1; }
    } else ms->id_pend = 0;   /* the descriptor names the pages the mirror was taken from again (or never changed) */
    if (ms->down_skip) {   /* G1: the copy was not recorded; the identity checks above held, so the guest pages stay as they are */
        ms->down_skip = false, ms->vchk = false;
        /* Re-check at the instant of completion (LAGFX_WB_G1_RECHECK=0 turns it off): the pages were hashed in ms_record_down; a guest write between that hash and here is not overwritten by G1 (the full copy would have
         * overwritten it). It is not lost for good either: the baseline still names the GPU bytes, so the next check sees the difference. Here the difference is turned into the owed full copy of the old path instead
         * (ms_owe: baseline dropped, whole surface dirty), so the GPU image is paid to the guest at the next display command exactly as a copy that failed would be. Costs a second read of the surface per skipped copy. */
        if (g1_recheck_on() && lagfx_a64_test_g1_mutation != 9) {
            uint64_t h;
            if (ms->plane != 0 || !ms_pages_hash(p, ms, &gs, &h) || h != ms->g1_hash) { MRUN(p).g1_recheck_changed++; ms_owe(p, ms); return 0; }
        }
        const uint64_t fb = (uint64_t)ms->w * ms->bpp * ms->h;
        MRUN(p).g1_skipped++, MRUN(p).g1_skipped_bytes += 2u * fb;   /* the image -> staging and the staging -> guest copy of the whole surface: counted here, after every check of the finish held */
        MRUN(p).mapped_written_back++;
        ms->guest_stale = false, ms->wb_retries = 0, ms->owed = false;
        return 1;
    }
    if (ms->vchk && ms->shadow) {   /* LAGFX_WB_DIRTY=2: the rows outside the projected band must still hold the bytes they held before this copy (the image did not change there) */
        const size_t rb = (size_t)ms->w * ms->bpp;
        for (uint32_t y = 0; y < ms->h; y++) {
            if (y >= ms->vy0 && y < ms->vy1) continue;
            if (memcmp(ms->shadow + y * rb, ms->stage_map + y * rb, rb)) {
                static unsigned nlog;
                MRUN(p).wbd_violations++;
                if (nlog++ < 8u) LAGFX_WARN("g7-wbdirty: VIOLATION mapping %u row %u changed outside the tracked band [%u,%u) of %u rows (a writer the tracking missed)", ms->mapping, y, ms->vy0, ms->vy1, ms->h);
                break;
            }
        }
        ms->vchk = false;
    }
    const bool wa_fb = ms->dall || ms->dy0 >= ms->dy1;   /* write-back audit: the rows the tracking knew to be written before this copy resets the hull */
    const uint32_t wa_y0 = wa_fb ? 0 : ms->dy0, wa_y1 = wa_fb ? ms->h : (ms->dy1 < ms->h ? ms->dy1 : ms->h);
    wb_readbench(ms);
    lagfx_guest_surface_xfer_stats_t st;
    memset(&st, 0, sizeof st);
    const bool diff = wbd_diff_on() && !g1_on() && ms->plane == 0;
    const size_t rbytes = (size_t)ms->w * ms->bpp;
    lagfx_status_t xs;
    LAGFX_WTAG_BEGIN(wt, LAGFX_WR_MAPPED_WB, g_fin_task, g_fin_ref, LAGFX_WK_MAPPED, ms->mapping, (uint64_t)ms->w * ms->h * ms->bpp);
    g_wbctx.on = true, g_wbctx.mapping = ms->mapping, g_wbctx.mgen = ms->mgen, g_wbctx.task = g_fin_task, g_wbctx.ref = g_fin_ref, g_wbctx.wgen = ms->wgen, g_wbctx.gen = gen, g_wbctx.execs = MRUN(p).execs, g_wbctx.ev = ms->ev;
    if (diff && ms->down_all && ms->wsh_ok && ms->wsh) {   /* only the row runs that differ from what the guest pages already hold (rows closer than 8 are merged: one call per run) */
        uint64_t changed = 0; uint32_t y = 0; xs = LAGFX_OK;
        while (y < ms->h && xs == LAGFX_OK) {
            if (!memcmp(ms->wsh + y * rbytes, ms->stage_map + y * rbytes, rbytes)) { y++; continue; }
            uint32_t ye = y + 1, gap = 0;
            for (uint32_t z = ye; z < ms->h && gap < 8u; z++) { if (memcmp(ms->wsh + z * rbytes, ms->stage_map + z * rbytes, rbytes)) ye = z + 1, gap = 0; else gap++; }
            lagfx_guest_surface_xfer_stats_t rs;
            memset(&rs, 0, sizeof rs);
            xs = lagfx_guest_surface_xfer_rows(ms_shell(p), &gs, ms->stage_map, ms->w, ms->h, rbytes, y, lagfx_a64_test_wbd_mutation == 3 && ye - y > 1 ? ye - 1 : ye, true, &rs);   /* mutation 3 (tests only): the last row of every run is left out */
            st.bytes += rs.bytes, st.pages_skipped += rs.pages_skipped, st.chunks_skipped += rs.chunks_skipped;
            changed += ye - y; y = ye;
        }
        if (xs == LAGFX_OK) { MRUN(p).wbd_diff_copies++, MRUN(p).wbd_diff_rows_total += ms->h, MRUN(p).wbd_diff_rows_written += changed, MRUN(p).wbd_diff_bytes_saved += (uint64_t)(ms->h - changed) * rbytes; }
    } else xs = ms->down_all ? lagfx_guest_surface_xfer(ms_shell(p), &gs, ms->stage_map, ms->w, ms->h, (size_t)ms->w * ms->bpp, true, &st)
                                           : lagfx_guest_surface_xfer_rows(ms_shell(p), &gs, ms->stage_map, ms->w, ms->h, (size_t)ms->w * ms->bpp, ms->down_y0, ms->down_y1, true, &st);
    g_wbctx.on = false;
    LAGFX_WTAG_END(wt);
    if (xs != LAGFX_OK) { MRUN(p).mapped_no_desc++; ms_owe(p, ms); return 0; }
    MRUN(p).mapped_written_back++, MRUN(p).mapped_bytes_down += st.bytes, MRUN(p).mapped_pages_skipped += st.pages_skipped;
    if (diff) {   /* what the guest pages hold now: the whole staging after a full copy, the band's rows after a band copy; unknown (dropped) after a copy that skipped an unmapped page */
        const size_t full_n = (size_t)ms->h * rbytes;
        if (st.pages_skipped == 0 && (ms->wsh || (ms->wsh = malloc(full_n)))) {
            if (ms->down_all) memcpy(ms->wsh, ms->stage_map, full_n), ms->wsh_ok = true;
            else if (ms->wsh_ok && ms->down_y1 > ms->down_y0) memcpy(ms->wsh + ms->down_y0 * rbytes, ms->stage_map + ms->down_y0 * rbytes, (size_t)(ms->down_y1 - ms->down_y0) * rbytes);
        } else ms->wsh_ok = false;
    }
    MRUN(p).wbd_down_equiv += (uint64_t)ms->w * ms->bpp * ms->h, MRUN(p).wbd_down_actual += wbd_mode() == 2 ? (uint64_t)(ms->vy1 - ms->vy0) * ms->w * ms->bpp : st.bytes;
    /* the guest has every row the recorded copy covered: those rows no longer differ */
    if (ms->down_all) ms_baseline(ms);
    else if (!ms->dall && ms->dy0 >= ms->down_y0 && ms->dy1 <= ms->down_y1) ms->dy0 = ms->dy1 = 0;
    {   /* write-back audit (wb_audit.h): counters only; with LAGFX_WB_AUDIT=1 the staging bytes are hashed (staging holds the whole surface in every mode) */
        lagfx_wba_t *wa = &((p)->diag2.exec.wba);
        /* the rows the tracking knew to be written: the hull, or the whole surface when it could not tell (baseline / remap / failed / undo / unbounded writer / list-only flag) */
        lagfx_wba_copy_t wc = { .kind = 0, .task = 0, .id = ms->mapping, .gen = ms->wgen, .dirty_y0 = wa_y0, .dirty_y1 = wa_y1, .fallback = wa_fb, .w = ms->w, .h = ms->h, .bpp = ms->bpp, .bytes = st.bytes, .full_bytes = (uint64_t)ms->w * ms->bpp * ms->h,
                                .cause = lagfx_wba_primary(ms->wcause), .cause_mask = ms->wcause, .swap_seq = (uint64_t)p->diag2.disp.op_swap };
        if (lagfx_wba_audit(wa)) {
            wc.content = ms->stage_map, wc.nrows = ms->h, wc.row_bytes = (size_t)ms->w * ms->bpp;
            if (ms->wa_list_hash != ms->id_hash || !ms->wa_list_hash) { ms->wa_list_hash = ms->id_hash; wc.list_valid = ms_list_layout(p, &gs, &wc.list_pages, &wc.list_runs, &wc.list_max_run); }   /* once per page list */
        }
        lagfx_wba_copy(wa, &wc);
        ms->wcause = 0;
    }
    if (lagfx_wbv_enabled()) ms_wb_verify(p, ms, &gs);
    if (ms->rb && lagfx_rb_enabled()) lagfx_rb_finish(vk_of(p), &ms->rb, ms_shell(p), &gs, ms->stage_map, ms->img, ms->mapping, ms_ident(ms), gen, (uint64_t)p->diag2.disp.op_swap);
    if (g1_on() && ms->plane == 0 && ms->id_set) {   /* G1 baseline: the bytes this write-back put into the guest pages */
        /* taken from the STAGING bytes just written (host memory the guest cannot touch), not from the guest pages read back: a guest write during or right after the write-back would otherwise become the baseline and a later
         * check would see "unchanged" for pages that do not hold the GPU bytes. Valid only for a whole-surface copy that wrote every page (a band copy leaves other rows to the guest; an unmapped page that was skipped reads as zero) */
        uint64_t h = 0;
        bool ok = false;
        if (lagfx_a64_test_g1_mutation == 10) ok = ms_pages_hash(p, ms, &gs, &h);   /* tests only: the former baseline (guest pages read back) */
        else if (ms->down_all && st.pages_skipped == 0) h = ms_stage_hash(ms), ok = true;
        if (ok) ms->g1_hash = h, ms->g1_wgen = ms->wgen, ms->g1_img = ms->img, ms->g1_ident = ms_ident(ms), ms->g1_valid = true;
        else ms->g1_valid = false;
    }
    ms->guest_stale = false;
    ms->wb_retries = 0;
    ms->owed = false;   /* whoever paid it (flag 4, synchronize, swap): the guest is current */
    return 1;
}

/* Builds o as a type 11 object over {u64 mapping, u32 tag, u32 size, u32 ref, description}. False (counted, o still freeable) if it cannot be. */
static bool mapped_make(lagfx_protocol_t *p, mgr2_t *m, struct lagfx_vk_state *vk, const lagfx_task_entry_t *t, lagfx_a64_obj_t *o, uint64_t at, uint32_t size) {
    uint8_t h[20 + 64];
    memset(h, 0, sizeof h);
    uint32_t n = size < sizeof h ? size : (uint32_t)sizeof h;
    if (size < 20u + 4u || (!lagfx_arm64_task_read(p, t, at, h, n) && (n <= 52u || !lagfx_arm64_task_read(p, t, at, h, 52u)))) { MAPUNS(p, 3); MKFAIL(TEXWHY_C_PAYLOAD); return false; }
    uint64_t mapping = lagfx_le64(h);
    uint32_t tag = lagfx_le32(h + 8);
    const uint8_t *d = h + 20;
    uint32_t fmt = tag == 0x39u ? (uint32_t)(d[1] | d[2] << 8) : (uint32_t)(d[2] | d[3] << 8);   /* v2 / v1 description (Henge makeMappedTexture) */
    if (mapping > 0xffffffffull) { MAPUNS(p, 4); return false; }
    lagfx_guest_surface_t gs;
    bool p541 = false;
    if (fmt == LAGFX_P422_MTL_RGB8_422_2P) {   /* format 541: see the block above ms_desc_541 */
        uint8_t sd[LAGFX_SURF_DESC_FULL]; size_t sn;
        const int mode541 = lagfx_p422_rgb541_mode(); const bool on = mode541 != 0;
        if (ms_get_desc(p, (uint32_t)mapping, sd, &sn) && lagfx_guest_surface_fourcc(sd, sn) == LAGFX_FOURCC_422F) {
            ms_541_note(p, (uint32_t)mapping, tag, d, n - 20u, mode541);
            if (on) {
                lagfx_guest_surface_t gy, gc;
                if (ms_desc_541(p, (uint32_t)mapping, &gs, &gy, &gc) != 1) { MKFAIL(TEXWHY_C_MAPPED_BAD); return false; }
                p541 = true;
                if ((tag == 0x39u ? lagfx_le32(d + 3) : d[1]) & 6u) MRUN(p).p541_usage_write_bits++;   /* per texture object: the description asks for ShaderWrite / RenderTarget (not proof of a write) */
            }
        }
    }
    if (!p541) { uint64_t nd = MRUN(p).mapped_no_desc;
      if (!ms_desc_for_fmt(p, (uint32_t)mapping, fmt, &gs)) { MKFAIL(MRUN(p).mapped_no_desc != nd ? TEXWHY_C_MAPPED_NODESC : TEXWHY_C_MAPPED_BAD); return false; } }
    if ((uint64_t)gs.width * gs.height * gs.bpp > LAGFX_A64_MAX_OBJ_BYTES) { MAPUNS(p, 5); return false; }
    ms_desc_note(t->id, o->ref, (uint32_t)mapping, tag, size, d, &gs);   /* logging only (bounded) */
    msurf_t *ms = NULL;
    for (uint32_t i = m->nms; i-- > 0;) if (m->ms[i]->mapping == (uint32_t)mapping && m->ms[i]->w == gs.width && m->ms[i]->h == gs.height && m->ms[i]->fourcc == gs.fourcc && m->ms[i]->plane == gs.plane) { ms = m->ms[i]; break; }
    if (!ms) {
        if (m->nms >= MAX_MS) { MAPUNS(p, 6); return false; }
        if (m->nms == 0 || (m->nms & (m->nms - 1u)) == 0) {   /* grow the registry on powers of two */
            uint32_t nc = m->nms ? m->nms * 2u : 8u;
            struct lagfx_a64_msurf **nn = realloc(m->ms, nc * sizeof *nn);
            if (!nn) { MAPUNS(p, 7); return false; }
            m->ms = nn;
        }
        /* the image format follows the SURFACE's fourcc (not the description): BGRA -> B8G8R8A8, 'RGhA' -> R16G16B16A16_SFLOAT (raw half floats, no conversion) */
        o->format = p541 ? VK_FORMAT_B8G8R8A8_UNORM : gs.plane ? (gs.plane == 1u ? VK_FORMAT_R8_UNORM : VK_FORMAT_R8G8_UNORM) : gs.fourcc == LAGFX_FOURCC_RGHA ? VK_FORMAT_R16G16B16A16_SFLOAT : fmt == 81u ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_B8G8R8A8_UNORM;
        o->img_type = VK_IMAGE_TYPE_2D, o->width = gs.width, o->height = gs.height, o->depth = 1, o->mips = 1, o->layers = 1, o->bpp = gs.bpp;
        o->want_m16 = fmt53_view_format() != VK_FORMAT_UNDEFINED && !p541 && !gs.plane && gs.fourcc == LAGFX_FOURCC_BGRA;
        if (!create_image(vk, m, o)) { MAPUNS(p, 8); return false; }
        if (!(o->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) || !(o->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) { MAPUNS(p, 9); return false; }   /* o frees its own image */
        ms = calloc(1, sizeof *ms);
        if (!ms) { MAPUNS(p, 10); return false; }
        ms->wgen = ++m->ms_gen_seq;
        ms->mgen = 1;
        if (!make_buf(vk, (VkDeviceSize)gs.width * gs.height * gs.bpp, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &ms->stage, &ms->stage_mem, &ms->stage_map)) {
            free(ms); MAPUNS(p, 11); return false;
        }
        if (p541) {
            const size_t cb541 = (size_t)lagfx_p422_chroma_width(gs.width) * 2u * gs.height;
            ms->p541_y = malloc((size_t)gs.width * gs.height), ms->p541_c = malloc(cb541);
            if (!ms->p541_y || !ms->p541_c) { free(ms->p541_y); free(ms->p541_c); free_buf(vk, ms->stage, ms->stage_mem); free(ms); MAPUNS(p, 10); return false; }
        }
        ms->m = m, ms->mapping = (uint32_t)mapping, ms->w = gs.width, ms->h = gs.height, ms->fourcc = gs.fourcc, ms->plane = gs.plane, ms->bpp = gs.bpp, ms->format = o->format, ms->usage = o->usage, ms->mtl_fmt = fmt;
        ms->img = o->img, ms->img_mem = o->img_mem;   /* ownership moves to the surface */
        ms->m16 = o->m16;
        ms->dall = true, ms->dall_why = WBD_BASELINE;   /* no full download / pull yet: the first copy covers every row */
        ms_rel_drain(m); if (m->tomb_next) ms_tomb_check(p, m, ms, &gs);
        o->img_mem = VK_NULL_HANDLE;
        m->ms[m->nms++] = ms;
        MRUN(p).mapped_created++;
        if (p541) {
            const bool v2 = tag == 0x39u; const uint32_t usage = v2 ? lagfx_le32(d + 3) : d[1];
            if (MRUN(p).p541_created++ < 4u) { char cs[96];   /* bounded: the first four surfaces */
                LAGFX_WARN("g7-422f-rgb541: mapping %u %ux%u (Y first_offset %u row %llu) mirrored as ONE B8G8R8A8_UNORM image, description usage 0x%x: ASSUMED semantics (single RGB texture over both planes; %s alpha=1); not verified against a guest capture; plane layout ASSUMED as for the per-plane path; GPU writes are not written back",
                           (unsigned)mapping, gs.width, gs.height, gs.first_offset, (unsigned long long)gs.row_bytes, usage, p541_csc_str(cs, sizeof cs)); }
        } else
        if (gs.plane) LAGFX_WARN("g7-422f: mapped texture of mapping %u is plane %u (%s) of a 422f surface: %ux%u bpp %u first_offset %u row %llu; the plane layout is ASSUMED (Y at first_offset, CbCr right after it, same pitch)", (unsigned)mapping, gs.plane, gs.plane == 1u ? "Y" : "CbCr", gs.width, gs.height, gs.bpp, gs.first_offset, (unsigned long long)gs.row_bytes);
        LAGFX_LOG("arm64 mapped texture: mapping %u surface %ux%u row %llu first %u, description tag 0x%x format %u", (unsigned)mapping, gs.width, gs.height, (unsigned long long)gs.row_bytes, gs.first_offset, tag, fmt);
    } else {
        ms_rel_drain(m);
        if (ms->rel) (void)ms_rel_blocked(p, ms);   /* a new object over a released mapping id: a changed descriptor / page list = a new surface under the same id (new generation) */
        o->format = ms->format, o->usage = ms->usage, o->img = ms->img;
        o->img_type = VK_IMAGE_TYPE_2D, o->width = ms->w, o->height = ms->h, o->depth = 1, o->mips = 1, o->layers = 1, o->bpp = ms->bpp;
        MRUN(p).mapped_shared++;
    }
    ms->refs++;
    o->mtl_format = fmt;
    o->mdesc_w = n >= 20u + (tag == 0x39u ? 11u : 8u) ? lagfx_le32(d + (tag == 0x39u ? 7 : 4)) : 0u, o->mdesc_h = n >= 20u + (tag == 0x39u ? 15u : 12u) ? lagfx_le32(d + (tag == 0x39u ? 11 : 8)) : 0u;   /* v2: width +7 / height +11, v1: +4 / +8 (as ms_541_note) */
    o->ms = ms, o->mapping = (uint32_t)mapping;
    o->kind = LAGFX_A64_TEXTURE, o->has_pages = false, o->length = 0, o->tex_mip_count = 1;
    o->mip[0].w = o->width, o->mip[0].h = o->height, o->mip[0].d = 1, o->mip[0].row = (uint64_t)o->width * o->bpp;
    return true;
}

static lagfx_a64_obj_t *obj_make(lagfx_protocol_t *p, mgr2_t *m, struct lagfx_vk_state *vk, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3]) {
    uint32_t type = e[0] & 0xffu, size = e[0] >> 8;
    uint64_t at = (uint64_t)e[2] << 32 | e[1];
    m->mk_why = 0;
    lagfx_a64_obj_t *o = calloc(1, sizeof *o);
    if (!o) return NULL;
    o->task = t->id, o->ref = ref, o->root_pfn = t->root_page_pfn, memcpy(o->entry, e, 12);
    if (type == 1 || type == 19) {
        uint8_t h[16];
        if (!lagfx_arm64_task_read(p, t, at, h, 16)) goto bad;
        uint64_t len = lagfx_le64(h);
        if (!len || len > LAGFX_A64_MAX_OBJ_BYTES) goto bad;
        o->kind = LAGFX_A64_BUFFER, o->length = (len + 0x3fffu) & ~0x3fffull, o->vpage = lagfx_le32(h + 8), o->has_pages = o->vpage != 0;
        if (!make_buf(vk, o->length, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &o->buf, &o->buf_mem, &o->map)) goto bad;
    } else if (type == 2) {
        if (size < 12 + 0x18 + 12 + 28 || size > 8192u) { MKFAIL(TEXWHY_C_PAYLOAD); goto bad; }
        uint8_t *d = malloc(size);
        if (!d) { MKFAIL(TEXWHY_C_PAYLOAD); goto bad; }
        if (!lagfx_arm64_task_read(p, t, at, d, size)) { free(d); MKFAIL(TEXWHY_C_PAYLOAD); goto bad; }
        uint64_t len = lagfx_le64(d);
        const uint8_t *lay = d + 12;
        uint32_t mips = lagfx_le16(lay) & 0x3fffu;
        o->vpage = lagfx_le32(d + 8), o->has_pages = o->vpage != 0;
        o->tex_base = lagfx_le64(lay + 4), o->tex_stride = lagfx_le64(lay + 12), o->tex_block_h = lay[0x15];
        bool ok = len && len <= LAGFX_A64_MAX_OBJ_BYTES && mips >= 1 && mips <= LAGFX_A64_MAX_MIPS && 12ull + 0x18 + 36ull * mips + 12 + 28 <= size;   /* (the guest layout's block height is judged against the format below) */
        const uint8_t *desc = NULL;
        uint32_t tag = 0;
        if (ok) {
            const uint8_t *rec = lay + 0x18 + 36u * mips;
            tag = lagfx_le32(rec), desc = rec + 12;
            o->tex_mip_count = mips;
            for (uint32_t i = 0; i < mips; i++) {
                const uint8_t *mp = lay + 0x18 + 36u * i;
                o->mip[i].off = lagfx_le64(mp), o->mip[i].row = lagfx_le64(mp + 0x10);
                o->mip[i].w = lagfx_le32(mp + 0x18), o->mip[i].h = lagfx_le32(mp + 0x1c), o->mip[i].d = lagfx_le32(mp + 0x20);
            }
        }
        uint32_t mtype = 0, fmt = 0, samples = 1, array = 1, dmips = 1;
        if (ok) {
            if (tag == 0x34 || tag == 0x39) {
                mtype = desc[0] & 0xfu, fmt = desc[1] | desc[2] << 8;
                o->width = lagfx_le32(desc + 7), o->height = lagfx_le32(desc + 11), o->depth = lagfx_le32(desc + 15);
                dmips = lagfx_le16(desc + 19), samples = lagfx_le16(desc + 21), array = lagfx_le16(desc + 23);
            } else {
                mtype = desc[0] & 0xfu, fmt = desc[2] | desc[3] << 8;
                o->width = lagfx_le32(desc + 4), o->height = lagfx_le32(desc + 8), o->depth = lagfx_le32(desc + 12);
                dmips = lagfx_le16(desc + 16), samples = lagfx_le16(desc + 18), array = lagfx_le16(desc + 20);
            }
        }
        free(d);
        o->mtl_format = fmt;
        o->format = VK_FORMAT_UNDEFINED;
        lagfx_a64_texfmt_t tf = { .refusal = -1, .status = -1 };
        if (ok && !lagfx_a64_res_texfmt(&vk->pixcap, fmt, false, &tf)) txf_note(m, tf.refusal);
        else if (ok) o->format = tf.vk, o->bpp = tf.bpp, o->ds_aspects = tf.ds_aspects;
        /* MTLTextureType 1 = 1D array, 2 = 2D, 3 = 2D array, 7 = 3D. A 1D array is mirrored as a width x 1 2D image with `array` layers (INFER: the descriptor's height is 1 or absent), which is what the
         * translator's texture1d_array lowering samples (a 2D ARRAY view). Plain 1D (type 0) stays refused (no texture1d sampler lowering). */
        o->img_type = mtype == 7 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
        if (!ok) { MKFAIL(o->tex_block_h > 1 ? TEXWHY_C_FORMAT : TEXWHY_C_PAYLOAD); goto bad; }   /* block height > 1: a block-compressed layout */
        if (o->format == VK_FORMAT_UNDEFINED) { MKFAIL(tf.refusal == LAGFX_A64_TXF_REF_DEVICE_LACKS ? TEXWHY_C_VULKAN : TEXWHY_C_FORMAT); goto bad; }   /* device lacks: the device refused the format (as create_image does), the others have no mapping */
        if (tf.compressed ? o->tex_block_h > tf.block_h : o->tex_block_h > 1u) { txf_note(m, LAGFX_A64_TXF_REF_BLOCK_LAYOUT); MKFAIL(TEXWHY_C_FORMAT); goto bad; }   /* ASSUMED: the guest layout's block height (layout byte 0x15) is the format's block height in rows; anything taller is not understood */
        uint32_t ms_req = 1;   /* multisample gate (arm64_msaa.c): type 4 with samples > 1 is a 2D multisample texture; every other sample count is a shape the mirror refuses (counted) */
        const int msg = lagfx_a64_msaa_tex_gate(p, mtype, samples, dmips, array, &ms_req);
        if (msg == LAGFX_A64_MSAA_REFUSE) { MKFAIL(TEXWHY_C_MSAA); goto bad; }
        if (msg != LAGFX_A64_MSAA_YES && mtype != 1 && mtype != 2 && mtype != 3 && mtype != 7) { MKFAIL(TEXWHY_C_TYPE); goto bad; }
        o->samples_req = (uint8_t)ms_req;
        if (mtype == 1 && !o->height) o->height = 1u;   /* 1D array: one row */
        if (mtype == 1 && o->height != 1u) { MKFAIL(TEXWHY_C_DIMS); goto bad; }   /* the sampler lowering reads v = 0.5 of ONE row: a taller '1D' image would be sampled wrongly, so it is refused (counted) */
        if (!o->width || !o->height || o->width > 16384 || o->height > 16384) { MKFAIL(TEXWHY_C_DIMS); goto bad; }
        if (mtype == 7) { if (!o->depth || o->depth > 2048) { MKFAIL(TEXWHY_C_DIMS); goto bad; } } else o->depth = 1;
        if (!dmips || dmips > LAGFX_A64_MAX_MIPS) { MKFAIL(TEXWHY_C_DIMS); goto bad; }
        o->mips = dmips;
        o->layers = (mtype == 3 || mtype == 1) ? array : 1u;
        if (!o->layers || o->layers > LAGFX_A64_MAX_LAYERS) { MKFAIL(TEXWHY_C_DIMS); goto bad; }
        o->kind = LAGFX_A64_TEXTURE, o->length = (len + 0x3fffu) & ~0x3fffull;
        if (o->ds_aspects) {   /* depth / stencil attachment: a plain 2D image of one level, content only on the device */
            if ((mtype != 2 && ms_req <= 1u) || o->mips != 1) { MKFAIL(TEXWHY_C_DIMS); goto bad; }
            o->has_pages = false, o->length = 0, o->tex_mip_count = 0;
            const uint64_t dsr0 = p->diag2.exec.msaa.ms_tex_refused;
            if (!create_image(vk, m, o)) { MKFAIL(p->diag2.exec.msaa.ms_tex_refused != dsr0 ? TEXWHY_C_MSAA : TEXWHY_C_VULKAN); goto bad; }
            txf_note(m, tf.legacy ? LAGFX_A64_TXF_OK_LEGACY : LAGFX_A64_TXF_OK_NEW);
            return o;
        }
        if (ms_req > 1u) {   /* multisampled colour texture: a device image only (no guest pages, no blit, no write-back, no sampling by the shaders yet), see arm64_msaa.h */
            o->has_pages = false, o->length = 0, o->tex_mip_count = 0;
            const uint64_t msr0 = p->diag2.exec.msaa.ms_tex_refused;
            if (!create_image(vk, m, o)) { MKFAIL(p->diag2.exec.msaa.ms_tex_refused != msr0 ? TEXWHY_C_MSAA : TEXWHY_C_VULKAN); goto bad; }   /* c_msaa: the multisample plan refused it (exact count not offered) */
            txf_note(m, tf.legacy ? LAGFX_A64_TXF_OK_LEGACY : LAGFX_A64_TXF_OK_NEW);
            return o;
        }
        if (!make_buf(vk, o->length, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &o->buf, &o->buf_mem, &o->map)) { MKFAIL(TEXWHY_C_VULKAN); goto bad; }
        if (!create_image(vk, m, o)) { MKFAIL(TEXWHY_C_VULKAN); goto bad; }
        txf_note(m, tf.legacy ? LAGFX_A64_TXF_OK_LEGACY : LAGFX_A64_TXF_OK_NEW);
    } else if (type == 8 || type == 9) {
        /* linear texture without guest pages ({tag, size, ref, description}): a device image only (no guest copy, no write-back), enough for render targets
         * and blits of the uncompressed formats of the table; 2D, one mip, one sample. A linear texture that cannot be mirrored is counted in
         * stats.linear_unsupported (diagnostics) and Render then skips the pass (no_target). */
        uint8_t d[512];
        if (size < 12 + 20 || size > sizeof d || !lagfx_arm64_task_read(p, t, at, d, size)) { MKFAIL(TEXWHY_C_PAYLOAD); goto bad_linear; }
        uint32_t tag = lagfx_le32(d), mtype, fmt, samples;
        const uint8_t *desc = d + 12;
        if (tag == 9 || tag == 0x37) {   /* over a buffer (Henge makeLinearTexture): {tag, size, ref, buffer ref, u64 offset, u64 row, description} */
            if (size < 0x20 + 0x17) { MKFAIL(TEXWHY_C_PAYLOAD); goto bad_linear; }
            o->linear = true, o->lin_buf = lagfx_le32(d + 12), o->lin_off = lagfx_le64(d + 16), o->lin_row = lagfx_le64(d + 24);
            desc = d + 0x20;
            if (tag == 0x37) { mtype = desc[0] & 0xfu, fmt = desc[1] | desc[2] << 8, o->width = lagfx_le32(desc + 7), o->height = lagfx_le32(desc + 11), samples = lagfx_le16(desc + 21); }
            else             { mtype = desc[0] & 0xfu, fmt = desc[2] | desc[3] << 8, o->width = lagfx_le32(desc + 4), o->height = lagfx_le32(desc + 8), samples = lagfx_le16(desc + 18); }
        } else if (tag == 0x34 || tag == 0x39) {
            if (size < 12 + 0x17) { MKFAIL(TEXWHY_C_PAYLOAD); goto bad_linear; }
            mtype = desc[0] & 0xfu, fmt = desc[1] | desc[2] << 8, o->width = lagfx_le32(desc + 7), o->height = lagfx_le32(desc + 11), samples = lagfx_le16(desc + 21);
        } else if (tag == 0x14 || tag == 1) {
            mtype = desc[0] & 0xfu, fmt = desc[2] | desc[3] << 8, o->width = lagfx_le32(desc + 4), o->height = lagfx_le32(desc + 8), samples = lagfx_le16(desc + 18);
        } else { MKFAIL(TEXWHY_C_TYPE); goto bad_linear; }
        o->mtl_format = fmt;
        o->format = VK_FORMAT_UNDEFINED;
        lagfx_a64_texfmt_t lf;
        if (lagfx_a64_res_texfmt(&vk->pixcap, fmt, true, &lf)) o->format = lf.vk, o->bpp = lf.bpp;
        if (mtype != 2) { MKFAIL(TEXWHY_C_TYPE); goto bad_linear; }
        if (samples > 1) { MKFAIL(TEXWHY_C_MSAA); p->diag2.exec.fmt.msaa_refused++; goto bad_linear; }
        if (o->format == VK_FORMAT_UNDEFINED) { txf_note(m, lf.refusal); MKFAIL(lf.refusal == LAGFX_A64_TXF_REF_DEVICE_LACKS ? TEXWHY_C_VULKAN : TEXWHY_C_FORMAT); goto bad_linear; }
        if (!o->width || !o->height || o->width > 16384 || o->height > 16384) { MKFAIL(TEXWHY_C_DIMS); goto bad_linear; }
        o->img_type = VK_IMAGE_TYPE_2D, o->depth = 1, o->mips = 1, o->layers = 1, o->tex_mip_count = 1;
        o->mip[0].w = o->width, o->mip[0].h = o->height, o->mip[0].d = 1, o->mip[0].row = o->linear ? o->lin_row : (uint64_t)o->width * o->bpp;
        o->kind = LAGFX_A64_TEXTURE, o->has_pages = false, o->length = 0;
        if (o->linear && (!o->lin_buf || !o->lin_row || o->lin_row % o->bpp || o->lin_row / o->bpp < o->width || o->lin_off % o->bpp || o->lin_row > (1ull << 31))) { MKFAIL(TEXWHY_C_LINEAR); goto bad_linear; }
        if (!create_image(vk, m, o)) { MKFAIL(TEXWHY_C_VULKAN); goto bad_linear; }
        txf_note(m, lf.legacy ? LAGFX_A64_TXF_OK_LEGACY : LAGFX_A64_TXF_OK_NEW);
        m->st.linear_made++;
    } else if (type == 11) {   /* mapped texture over a guest display surface */
        if (!mapped_make(p, m, vk, t, o, at, size)) { if (!m->mk_why) MKFAIL(TEXWHY_C_MAPPED_BAD); goto bad; }
    } else { if (m->quiet_kinds) { free(o); return NULL; } goto bad; }
    return o;
bad_linear:
    m->st.linear_unsupported++;
bad:
    m->st.bad_object++;
    if (!o->leak) obj_free_m(m, vk, o);
    return NULL;
}

/* ---- the exec context ---- */

typedef struct { lagfx_a64_obj_t *o; uint32_t flags; } xres_t;
#define XRES_EXTRA 16u

struct lagfx_a64_rexec {
    lagfx_protocol_t *p;
    mgr2_t *m;
    struct lagfx_vk_state *vk;
    const lagfx_task_entry_t *t;
    VkCommandBuffer cb;
    xres_t *res; uint32_t nres, nres_cap;
    VkFence fence;
    uint64_t gen;   /* write-back generation of this exec (see msurf_t.down_gen) */
    int tb_mode;    /* lagfx_a64_res_target_mode: how the next target_begin's writes are bounded (0 not at all, 1 by the draws' scissors, 2 not at all: load action Clear / DontCare) */
    VkBuffer tmp_b[MAX_TMP]; VkDeviceMemory tmp_m[MAX_TMP]; uint32_t ntmp;
    struct { VkBuffer b; VkDeviceMemory m; } *snap; uint32_t nsnap, capsnap;   /* capture snapshots (TRANSFER_DST), freed with the exec */
    void (*hook)(void *, bool); void *hook_ctx;
    void (*hook2)(void *, bool); void *hook2_ctx;   /* a second, independent finish hook (LAGFX_ARM64_NAN_ATTR); the capture keeps `hook` */
    void (*hook3)(void *, bool); void *hook3_ctx;   /* a third one: the compute dispatch capture (LAGFX_ARM64_DUMP_COMPUTE, arm64_ccap.c) */
    void *ccap;                                     /* the compute capture context of THIS exec (owned by arm64_ccap.c, freed by its finish hook) */
    struct a64_undo *undo;   /* lagfx_a64_res_begin_undoable: what lagfx_a64_res_abort puts back */
};

/* A GPU write to buffer b was recorded (or may happen) in this exec: new write generation, the guest pages are stale, and the host mapping is behind until the exec has run. */
static void gpu_wrote(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *b) {
    if (!b) return;
    b->wgen++, b->gpu_dirty = true, b->gw_n++;
    if (x && x->m) b->gw_epoch = x->m->epoch;
}


/* ---- dirty-row tracking hooks (LAGFX_WB_DIRTY; the state is always kept, only the copies depend on the switch) ---- */
void lagfx_a64_res_target_mode(lagfx_a64_rexec_t *x, int mode) { if (x) x->tb_mode = mode; }
void lagfx_a64_res_rows_note(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint32_t y0, uint32_t y1) { (void)x; if (o && o->ms) ms_mark_rows(o->ms, y0, y1); }
void lagfx_a64_res_mark_written(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, int why) {
    (void)x;
    if (o) RH_EV("write", o, "why=%d", why);
    if (o && o->ms) ms_mark_all(o->ms, why == LAGFX_A64_WBW_BLIT ? WBD_W_BLIT : why == LAGFX_A64_WBW_RESOLVE ? WBD_W_RESOLVE : why == LAGFX_A64_WBW_VIEWPORT ? WBD_W_VIEWPORT : WBD_W_TARGET);
}

static bool lin_pull_x(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
static bool lin_push_x(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o);
struct lagfx_vk_state *lagfx_a64_res_vk(lagfx_a64_rexec_t *x) { return x ? x->vk : NULL; }
VkCommandBuffer lagfx_a64_res_cmdbuf(lagfx_a64_rexec_t *x) { return x ? x->cb : VK_NULL_HANDLE; }

static void memo_fail(mgr2_t *m, uint32_t task, uint32_t ref, const uint32_t e[3], uint32_t why) {
    for (uint32_t i = 0; i < 128u && i < m->nfail; i++)   /* the same (task, ref) keeps one memo */
        if (m->fail[i].task == task && m->fail[i].ref == ref) { memcpy(m->fail[i].entry, e, 12), m->fail[i].why = why; return; }
    uint32_t k = m->nfail++ % 128u;
    m->fail[k].task = task, m->fail[k].ref = ref, memcpy(m->fail[k].entry, e, 12), m->fail[k].why = why;
}

/* find or (re)create the object for ref in this task; a changed table entry replaces it (Apple: a reused ref is noticed) */
static lagfx_a64_obj_t *obj_resolve(lagfx_protocol_t *p, mgr2_t *m, struct lagfx_vk_state *vk, const lagfx_task_entry_t *t, uint32_t ref, bool allow_replace) {
    if (!ref || !lagfx_task_lists_ready(t) || !t->objects_addr || (t->objects_len && ((uint64_t)ref + 1u) * 12u > t->objects_len)) return NULL;
    uint8_t eb[12];
    if (!lagfx_arm64_task_read(p, t, t->objects_addr + (uint64_t)ref * 12u, eb, 12)) return NULL;
    uint32_t e[3] = { lagfx_le32(eb), lagfx_le32(eb + 4), lagfx_le32(eb + 8) };
    uint32_t slot = m->n, reused = 0;
    for (uint32_t i = 0; i < m->n; i++)
        if (m->objs[i] && m->objs[i]->task == t->id && m->objs[i]->ref == ref) { slot = i; break; }
    if (slot < m->n && m->objs[slot]->root_pfn != t->root_page_pfn) {   /* the task was re-defined into another address space (0x38 on a live task): never reuse, rebuild from the new root; the old object is retired like a replaced one (deferred while the GPU may use it) and its bytes are never written to the new root (guest_download) */
        if (m->objs[slot]->ms) m->objs[slot]->ms->ev |= 4u;
        m->st.root_changed++; root_note("rebuilt", m->objs[slot], t->root_page_pfn);
        lagfx_robs_note(t->id, LAGFX_ROBS_MIRROR_REBUILT_ROOT, 1);   /* observation only (redef_obs) */
        OT(m).obj_rel_replaced++;
        obj_release(m, vk, m->objs[slot]);
        m->objs[slot] = NULL;
        slot = m->n;   /* the hole is found (and reused) below */
    }
    if (slot < m->n) {
        lagfx_a64_obj_t *o = m->objs[slot];
        if (!memcmp(o->entry, e, 12)) {
            /* PAYLOAD-ONLY change: the 12-byte table entry names the payload ADDRESS, not its content. A guest that re-points a buffer by rewriting {u64 len, u32 vpage} in place
             * (same entry bytes) was never noticed: the mirror kept reading the old pages (a stale matrix / vertex data for as long as the entry stayed the same), or never read at all
             * when the buffer was created with vpage 0. Re-read the 16-byte header once per exec (hdr_epoch): a new vpage re-points the object and forces a re-read of the new pages;
             * a new rounded length cannot be done in place (the Vulkan buffer has the old size) and replaces the object like a changed entry. len 0 / unreadable header: keep as is. */
            const unsigned ty = o->entry[0] & 0xffu;
            if (o->kind != LAGFX_A64_BUFFER || (ty != 1u && ty != 19u) || o->hdr_epoch == m->epoch) return o;
            o->hdr_epoch = m->epoch;
            uint8_t h[16];
            if (!lagfx_arm64_task_read(p, t, (uint64_t)e[2] << 32 | e[1], h, 16)) return o;
            const uint64_t len = lagfx_le64(h), rl = (len + 0x3fffu) & ~0x3fffull;
            const uint32_t vp = lagfx_le32(h + 8);
            if (!len || len > LAGFX_A64_MAX_OBJ_BYTES) return o;
            if (rl == o->length) {
                if (vp != (uint32_t)o->vpage) o->vpage = vp, o->has_pages = vp != 0, o->host_valid = false, o->gpu_dirty = false, o->guest_stale = false, m->st.payload_repoints++;
                return o;
            }
            if (!allow_replace) return o;
        }
        if (!allow_replace) { m->st.bad_object++; return NULL; }   /* commands may already refer to it in this exec */
        OT(m).obj_rel_replaced++;
        lagfx_robs_note(t->id, LAGFX_ROBS_MIRROR_REPLACED, 1);
        obj_release(m, vk, o);   /* deferred while an exec records / is in flight */
        m->objs[slot] = NULL;
    } else {
        /* A slot freed by a release (0x25 forget, task drop, a replaced entry whose new object failed) is a hole: reuse it. Without this the table only grew, and after
         * MAX_OBJS creations over a run every new object was refused (silently) although few were alive. */
        for (uint32_t i = 0; i < m->n; i++) if (!m->objs[i]) { slot = i; reused = 1; break; }
        if (slot == m->n && m->n >= MAX_OBJS) { m->st.obj_table_full++, OT(m).obj_full++; memo_fail(m, t->id, ref, e, TEXWHY_TABLE_FULL); return NULL; }
    }
    lagfx_a64_obj_t *o = obj_make(p, m, vk, t, ref, e);
    if (!o) { if (m->mk_why) memo_fail(m, t->id, ref, e, m->mk_why); return NULL; }   /* nothing remembered but the memo: a later exec retries (the entry may be filled in later) */
    if (slot == m->n) {
        if (m->n == m->cap) {
            uint32_t nc = m->cap ? m->cap * 2 : 64;
            lagfx_a64_obj_t **nn = realloc(m->objs, nc * sizeof *nn);
            if (!nn) { obj_free_m(m, vk, o); return NULL; }
            m->objs = nn, m->cap = nc;
        }
        m->n++;
    }
    m->objs[slot] = o;
    m->st.obj_slots = m->n;
    OT(m).obj_created++, OT(m).obj_live++, OT(m).obj_reused += reused;
    lagfx_robs_note(t->id, LAGFX_ROBS_MIRROR_CREATED, 1);
    if (o->kind == LAGFX_A64_TEXTURE) OT(m).obj_made_tex++; else OT(m).obj_made_other++;
    if (OT(m).obj_live > OT(m).obj_peak_live) OT(m).obj_peak_live = OT(m).obj_live;
    if (m->n > OT(m).obj_high_water) OT(m).obj_high_water = m->n;
    for (uint32_t i = 0; i < 128u && i < m->nfail; i++) if (m->fail[i].task == t->id && m->fail[i].ref == ref) m->fail[i].task = UINT32_MAX;   /* created now: the failure memo is obsolete */
    o->gen = ++m->st.created;
    { static struct { uint32_t task, ref, n; } seen[64]; static uint32_t nseen; uint32_t k = 0;   /* LAGFX_RES_LIFE: how often the same (task, ref) was created again */
      for (; k < nseen; k++) if (seen[k].task == t->id && seen[k].ref == ref) break;
      if (k == nseen && nseen < 64u) { seen[nseen].task = t->id, seen[nseen].ref = ref, seen[nseen].n = 0; nseen++; }
      if (k < nseen) o->life.recreated = seen[k].n++; }
    RH_EV("create", o, "kind=%d len=%llu recreated=%u", o->kind, (unsigned long long)o->length, (unsigned)o->life.recreated);
    return o;
}

lagfx_a64_obj_t *lagfx_a64_res_object(lagfx_a64_rexec_t *x, uint32_t ref) {
    if (!x) return NULL;
    lagfx_a64_obj_t *o = obj_resolve(x->p, x->m, x->vk, x->t, ref, false);
    if (o && !o_hv(o)) {   /* first use outside the resource list: take the guest's bytes (never over a stale mark) */
        bool ok = true;
        if (o->ms) {
            if (!o_stale(o)) { ok = ms_pull(x->p, x->m, x->cb, o->ms); if (ok) barrier(x->cb); }
        } else if (!o->guest_stale) {
            guest_upload(x->p, x->m, x->t, o);
            if (o->kind == LAGFX_A64_TEXTURE) tex_record(x->cb, o, false), barrier(x->cb);
        }
        if (ok) o_set_hv(o, true);   /* a surface that could not be read stays 'not valid': the next use tries again */
        if (o->linear) lin_pull_x(x, o);
    } else if (o && o->kind == LAGFX_A64_BUFFER && o->has_pages && !o->guest_stale && !o->gpu_dirty && o->rd_epoch != x->m->epoch) {
        /* Shared-mapping emulation for a buffer the resource list did not name: begin() re-reads only listed buffers, so an unlisted one was frozen at its first use.
         * Re-read it once per exec (rd_epoch), unless the GPU wrote it since its last read (gpu_dirty: the GPU's bytes are newer) or the guest copy is stale. */
        guest_upload(x->p, x->m, x->t, o);
        o->host_valid = true;
        x->m->st.unlisted_rereads++, x->m->st.unlisted_reread_bytes += o->length;   /* cost of the per-exec re-read: measured, not assumed */
    }
    return o;
}

unsigned lagfx_a64_res_fail_why(lagfx_a64_rexec_t *x, uint32_t ref) {
    if (!x || !x->m || !x->t) return TEXWHY_NOT_MIRRORED;
    for (uint32_t i = 0; i < 128u && i < x->m->nfail; i++) if (x->m->fail[i].task == x->t->id && x->m->fail[i].ref == ref) return x->m->fail[i].why;
    return TEXWHY_NOT_MIRRORED;
}

/* ---- undo of an exec that is recorded but never submitted (a draw needed a pipeline that is still compiling: the command is re-run later, see arm64_exec_run.c) ----
 * Recording changes mirror state that says "the GPU / host copy is valid": that state must go back, or the re-run would skip an upload whose copy command was discarded with
 * the command buffer. Only flags the recording can flip are saved; write generations (wgen) are NOT restored (a higher value only makes a cache re-check, never skips one). */
typedef struct { lagfx_a64_obj_t *o; bool hv, stale, gpu_dirty, lin_pulled; uint64_t gw_epoch, rd_epoch, lin_seen; } undo_obj_t;
typedef struct { struct lagfx_a64_msurf *ms; bool host_valid, guest_stale, down_pending, owed; uint8_t wb_retries; uint64_t refused_gen, up_epoch, down_epoch, down_gen; } undo_ms_t;
struct a64_undo { undo_obj_t *o; uint32_t no; undo_ms_t *ms; uint32_t nms; uint64_t gen_cut; };

static void undo_free(struct a64_undo *u) { if (u) { free(u->o); free(u->ms); free(u); } }
static struct a64_undo *undo_take(mgr2_t *m) {
    struct a64_undo *u = calloc(1, sizeof *u);
    if (!u) return NULL;
    u->o = m->n ? calloc(m->n, sizeof *u->o) : NULL; u->ms = m->nms ? calloc(m->nms, sizeof *u->ms) : NULL;
    if ((m->n && !u->o) || (m->nms && !u->ms)) { free(u->o); free(u->ms); free(u); return NULL; }
    u->gen_cut = m->st.created;
    for (uint32_t i = 0; i < m->n; i++) {
        lagfx_a64_obj_t *o = m->objs[i];
        if (!o) continue;
        u->o[u->no++] = (undo_obj_t){ o, o->host_valid, o->guest_stale, o->gpu_dirty, o->lin_pulled, o->gw_epoch, o->rd_epoch, o->lin_seen };
    }
    for (uint32_t i = 0; i < m->nms; i++) {
        msurf_t *q = m->ms[i];
        u->ms[u->nms++] = (undo_ms_t){ q, q->host_valid, q->guest_stale, q->down_pending, q->owed, q->wb_retries, q->refused_gen, q->up_epoch, q->down_epoch, q->down_gen };
    }
    return u;
}

static void undo_apply(mgr2_t *m, struct a64_undo *u) {
    for (uint32_t i = 0; i < u->no; i++) {
        lagfx_a64_obj_t *o = u->o[i].o;   /* still valid memory: removed objects are parked while an exec records (BUSY) */
        o->host_valid = u->o[i].hv, o->guest_stale = u->o[i].stale, o->gpu_dirty = u->o[i].gpu_dirty, o->lin_pulled = u->o[i].lin_pulled;
        o->gw_epoch = u->o[i].gw_epoch, o->rd_epoch = u->o[i].rd_epoch, o->lin_seen = u->o[i].lin_seen;
    }
    for (uint32_t i = 0; i < m->n; i++) {   /* made during the discarded recording: nothing was ever put on the GPU for it */
        lagfx_a64_obj_t *o = m->objs[i];
        if (o && o->gen > u->gen_cut) o->host_valid = false, o->guest_stale = false, o->gpu_dirty = false, o->lin_pulled = false;
    }
    for (uint32_t i = 0; i < u->nms; i++) {
        msurf_t *q = u->ms[i].ms;
        q->host_valid = u->ms[i].host_valid, q->guest_stale = u->ms[i].guest_stale, q->down_pending = u->ms[i].down_pending, q->owed = u->ms[i].owed;
        ms_mark_all(q, WBD_UNDO);   /* the undone exec's pull / copies are gone: no row of staging vs image is trusted */
        q->wb_retries = u->ms[i].wb_retries, q->refused_gen = u->ms[i].refused_gen, q->up_epoch = u->ms[i].up_epoch, q->down_epoch = u->ms[i].down_epoch, q->down_gen = u->ms[i].down_gen;
    }
    for (uint32_t i = 0; i < m->nms; i++) {   /* surfaces created meanwhile */
        bool known = false;
        for (uint32_t k = 0; k < u->nms; k++) if (u->ms[k].ms == m->ms[i]) { known = true; break; }
        if (!known) m->ms[i]->host_valid = false, m->ms[i]->guest_stale = false, m->ms[i]->down_pending = false, m->ms[i]->owed = false, ms_mark_all(m->ms[i], WBD_UNDO);
    }
}

static lagfx_a64_rexec_t *res_begin_impl(lagfx_protocol_t *p, uint32_t task, const uint8_t *res, uint32_t nres, bool undoable);
lagfx_a64_rexec_t *lagfx_a64_res_begin(lagfx_protocol_t *p, uint32_t task, const uint8_t *res, uint32_t nres) { return res_begin_impl(p, task, res, nres, false); }
lagfx_a64_rexec_t *lagfx_a64_res_begin_undoable(lagfx_protocol_t *p, uint32_t task, const uint8_t *res, uint32_t nres) { return res_begin_impl(p, task, res, nres, true); }

static lagfx_a64_rexec_t *res_begin_impl(lagfx_protocol_t *p, uint32_t task, const uint8_t *res, uint32_t nres, bool undoable) {
    if (!lagfx_a64_res_enabled() || !lagfx_proto_arm64(p)) return NULL;
    struct lagfx_vk_state *vk = vk_of(p);
    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, task);
    if (!vk || !t || !t->root_page_pfn || (nres && !res)) return NULL;
    mgr2_t *m = mgr_get(p, true);
    if (!m || m->cur) return NULL;   /* one exec at a time */
    if ((m->pending || m->sw_fence) && lagfx_a64_res_poll(p, 0) == LAGFX_A64_PENDING) { m->st.busy_skipped++; return NULL; }
    if (m->sw_fence) { m->st.busy_skipped++; return NULL; }   /* a swap copy whose fence could not be checked (FAILED): its images stay untouched, no new exec */
    dead_flush(m, vk);   /* GPU still on the last one: never touch its resources */
    lagfx_a64_rexec_t *x = calloc(1, sizeof *x);
    if (!x) return NULL;
    x->p = p, x->m = m, x->vk = vk, x->t = t;
    if (undoable) { x->undo = undo_take(m); if (!x->undo) { free(x); return NULL; } }
    if (!cb_begin(vk, &x->cb)) { undo_free(x->undo); free(x); return NULL; }
    x->res = calloc((size_t)nres + XRES_EXTRA, sizeof *x->res);   /* + room for textures a compute dispatch wrote that the wire list did not name (lagfx_a64_res_tex_written) */
    x->nres_cap = nres + XRES_EXTRA;
    if (!x->res) { lagfx_vk_cmdbuf_free(vk, x->cb); undo_free(x->undo); free(x); return NULL; }
    m->st.execs++;
    m->epoch++;
    lagfx_wba_exec_begin(&((p)->diag2.exec.wba));   /* write-back audit: exec count + the copies-per-exec histogram */
    if (lagfx_wba_audit(&((p)->diag2.exec.wba))) lagfx_wba_tick(&((p)->diag2.exec.wba), lagfx_hold_now_ns(), 10ull * 1000000000ull);   /* LAGFX_WB_AUDIT=1: the g7-wb-audit line every 10 s */
    x->gen = ++m->down_gen_seq;
    m->cur = x;
    m->quiet_kinds = true;
    /* pass 1: flag 1, upload where the host copy is not valid and the guest copy is not stale */
    for (uint32_t i = 0; i < nres; i++) {
        uint32_t ref = lagfx_le32(res + 8u * i), fl = lagfx_le32(res + 8u * i + 4);
        m->st.res++;
        lagfx_a64_obj_t *o = obj_resolve(p, m, vk, t, ref, true);
        if (!o) continue;
        x->res[x->nres].o = o, x->res[x->nres].flags = fl, x->nres++;
        if (fl & 1u) o_set_stale(o, false), o_set_hv(o, false);
        if (o->kind == LAGFX_A64_BUFFER) {   /* shared-mapping emulation: re-read every exec unless the GPU's result is newer */
            if (!o->guest_stale) o->host_valid = false; else m->st.stale_skips++;
        }
        if (!o_hv(o)) {
            bool ok = true;
            if (!o_stale(o)) {
                if (o->ms) ok = ms_pull(p, m, x->cb, o->ms);   /* unreadable surface (no descriptor yet ...): stays not valid, retried by the next exec */
                else {
                    guest_upload(p, m, t, o);
                    if (o->kind == LAGFX_A64_TEXTURE) tex_record(x->cb, o, false);
                }
            } else m->st.stale_skips++;
            if (ok) o_set_hv(o, true);
        }
    }
    m->quiet_kinds = false;
    for (uint32_t i = 0; i < x->nres; i++) if (x->res[i].o->linear) lin_pull_x(x, x->res[i].o);   /* shared memory: the image takes what the buffer holds now */
    barrier(x->cb);
    /* pass 2: flag 2 -> the guest's copy is out of date from here on */
    for (uint32_t i = 0; i < x->nres; i++) if (x->res[i].flags & 2u) o_set_stale(x->res[i].o, true);
    for (uint32_t i = 0; i < x->nres; i++) if ((x->res[i].flags & 6u) && x->res[i].o->ms && x->res[i].o->ms->plane == MS_PLANE_RGB541) p541_note_write(p, x->res[i].o->ms, x->gen, x->res[i].flags & 2u ? "resource flag 0x02" : "resource flag 0x04");
    return x;
}

static lagfx_a64_obj_t *obj_find(mgr2_t *m, uint32_t task, uint32_t ref) {
    for (uint32_t i = 0; i < m->n; i++) if (m->objs[i] && m->objs[i]->task == task && m->objs[i]->ref == ref) return m->objs[i];
    return NULL;
}

/* ---- linear textures over a buffer (type 8/9, tags 9 / 0x37): an optimal-tiling VkImage whose bytes live in the backing buffer's guest-layout copy (offset,
 * row pitch). The image is pulled from the buffer before it is read (render Load, blit source, begin of an exec) and pushed back after it was written (render pass,
 * blit destination, flag 0x04), so Render, Blit and the guest pages (written through the BUFFER's pages) see one memory, as on Apple's shared mapping. ---- */

static lagfx_a64_obj_t *lin_backing(lagfx_protocol_t *p, mgr2_t *m, struct lagfx_vk_state *vk, const lagfx_task_entry_t *t, const lagfx_a64_obj_t *o, bool create) {
    lagfx_a64_obj_t *b = create ? obj_resolve(p, m, vk, t, o->lin_buf, false) : obj_find(m, o->task, o->lin_buf);
    return b && b->kind == LAGFX_A64_BUFFER ? b : NULL;
}

static bool lin_region(const lagfx_a64_obj_t *o, const lagfx_a64_obj_t *b, VkBufferImageCopy *r) {
    unsigned __int128 end = (unsigned __int128)o->lin_off + (unsigned __int128)o->lin_row * (o->height - 1) + (unsigned __int128)o->width * o->bpp;
    if (end > b->length) return false;
    memset(r, 0, sizeof *r);
    r->bufferOffset = o->lin_off, r->bufferRowLength = (uint32_t)(o->lin_row / o->bpp);
    r->imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    r->imageExtent = (VkExtent3D){ o->width, o->height, 1 };
    return true;
}

/* to_image: buffer -> image (pull); else image -> buffer (push). false + counted if the backing buffer is missing / too small. */
static bool lin_xfer(VkCommandBuffer cb, lagfx_a64_obj_t *b, lagfx_a64_obj_t *o, mgr2_t *m, bool to_image) {
    VkBufferImageCopy r;
    if (!b || !lin_region(o, b, &r)) { m->st.linear_unsupported++; return false; }
    barrier(cb);
    lagfx_translate_blit_cmd_buffer_image(cb, b->buf, o->img, &r, to_image);
    if (!to_image) host_barrier(m, cb);   /* image -> guest-backed buffer: read by the host after the fence */
    barrier(cb);
    return true;
}
static bool lin_pull_x(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (!o->linear) return true;
    lagfx_a64_obj_t *b = lin_backing(x->p, x->m, x->vk, x->t, o, true);
    if (b && !b->host_valid) { if (!b->guest_stale) guest_upload(x->p, x->m, x->t, b); b->host_valid = true; }
    bool ok = lin_xfer(x->cb, b, o, x->m, true);
    if (ok) o->lin_pulled = true, o->lin_seen = b->wgen;
    return ok;
}
static bool lin_push_x(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (!o->linear) return true;
    lagfx_a64_obj_t *b = lin_backing(x->p, x->m, x->vk, x->t, o, true);
    bool ok = lin_xfer(x->cb, b, o, x->m, false);
    if (ok) { b->host_valid = true; gpu_wrote(x, b); o->lin_pulled = true, o->lin_seen = b->wgen; }   /* the pushing image is the buffer's new content; another image over it is now stale */
    return ok;
}

/* ---- blit commands (validation against the mirrored objects; the Vulkan recording is src/translate/blit_encoder.c) ---- */

static uint64_t u64at(const uint8_t *r, uint32_t o) { return lagfx_le64(r + o); }

typedef struct { uint64_t x, y, z, w, h, d; uint32_t slice, level; } box_t;
/* A blit / copy INTO the surface's image. The mirrored image is the mip-0, slice-0 2D plane, so a copy whose destination box is on level 0 / slice 0 / depth 1 writes only the rows [y, y + h) (the full width of those
 * rows is inside the band copied); any other destination, or a box that does not fit the image, keeps the whole-surface mark. Only LAGFX_WB_DIRTY=1 looks at the band (mode 0 copies everything, mode 2 verifies it). */
static void ms_mark_blit_dst(msurf_t *ms, const box_t *bx) {
    if (!ms) return;
    if (bx->level == 0 && bx->slice == 0 && bx->z == 0 && bx->d <= 1 && bx->w > 0 && bx->h > 0 && bx->y < ms->h && bx->h <= ms->h - bx->y) ms_mark_rows(ms, (uint32_t)bx->y, (uint32_t)(bx->y + bx->h));
    else ms_mark_all(ms, WBD_W_BLIT);
}

static void rd_box(const uint8_t *r, uint32_t org, uint32_t sz, uint32_t sl_off, uint32_t lv_off, box_t *b) {
    b->x = u64at(r, org), b->y = u64at(r, org + 8), b->z = u64at(r, org + 16);
    b->w = u64at(r, sz), b->h = u64at(r, sz + 8), b->d = u64at(r, sz + 16);
    b->slice = lagfx_le16(r + sl_off), b->level = lagfx_le16(r + lv_off);
}

/* Why a blit command was rejected (g7-gpu-blit rej_why[...], and the first rejects of each reason logged with the refs): 100 percent of the 0x12c commands in the S8 / S26 logs were
 * rejected with no cause recorded, so every refusal below now names its reason. */
enum { BW_OTHER, BW_SHORT, BW_OBJ_A, BW_OBJ_B, BW_KIND, BW_BOX, BW_PITCH, BW_FIT, BW_LIN, BW_OVERLAP, BW_FORMAT, BW_MS, BW_SCRATCH, BW_RANGE, BW_COUNT };
static _Thread_local unsigned t_bw;
static bool bw(unsigned why) { t_bw = why; return false; }
static bool bw_obj(lagfx_a64_rexec_t *x, unsigned why, uint32_t ref) {
    static unsigned nlog;
    t_bw = why;
    if (__atomic_add_fetch(&nlog, 1, __ATOMIC_RELAXED) <= 8u)
        LAGFX_WARN("g7-blit-reject: object ref %u not resolved (reason %s): table entry unreadable / not mirrored, texwhy=%s", ref, why == BW_OBJ_A ? "first ref" : "second ref", lagfx_a64_texwhy_name(lagfx_a64_res_fail_why(x, ref)));
    return false;
}

/* The recorders' refusal classes (arm64_blit_glue.h) in the dispatcher's own counters. */
static unsigned glue_bw(lagfx_a64g_why_t w) {
    switch (w) {
    case LAGFX_A64G_BOX: return BW_BOX;
    case LAGFX_A64G_PITCH: return BW_PITCH;
    case LAGFX_A64G_FIT: return BW_FIT;
    case LAGFX_A64G_MS: return BW_MS;
    case LAGFX_A64G_FORMAT: return BW_FORMAT;
    case LAGFX_A64G_OVERLAP: return BW_OVERLAP;
    case LAGFX_A64G_RANGE: return BW_RANGE;
    default: return BW_OTHER;
    }
}

static bool buf_tex_copy(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *b, lagfx_a64_obj_t *t, uint64_t off, uint64_t row, uint64_t img, const box_t *bx, bool to_tex) {
    if (b->kind != LAGFX_A64_BUFFER || t->kind != LAGFX_A64_TEXTURE) return bw(BW_KIND);
    /* validation + the VkBufferImageCopy come from the generic recorder (translate/blit_ops.c via arm64_blit_glue.c): block sizes of compressed formats, depth / stencil aspects, bounds, pitches */
    const uint64_t org[3] = { bx->x, bx->y, bx->z }, sz[3] = { bx->w, bx->h, bx->d };
    lagfx_a64g_bufimg_t gp;
    const lagfx_a64g_why_t gw = lagfx_a64g_bufimg_plan(b, t, off, row, img, org, sz, bx->slice, bx->level, to_tex, &gp);
    if (gw) { if (gw == LAGFX_A64G_MS) x->p->diag2.exec.msaa.blit_ms_refused++; return bw(glue_bw(gw)); }
    if (!to_tex && !lin_pull_x(x, t)) return bw(BW_LIN);   /* a linear texture is read: take the buffer's current bytes first */
    lagfx_a64g_bufimg_record(x->cb, b, t, &gp, to_tex);
    if (to_tex) t->gw_n++;
    if (to_tex && t->ms) ms_mark_blit_dst(t->ms, bx);
    if (!to_tex) host_barrier(x->m, x->cb), gpu_wrote(x, b);   /* image -> buffer: the host may read the buffer (flag 4 / gathers) after the fence */
    if (to_tex) lin_push_x(x, t);                       /* ... written: back into the buffer (and so the guest pages of the buffer) */
    return true;
}

static bool blit_300_302(lagfx_a64_rexec_t *x, uint32_t tag, const uint8_t *r) {
    box_t bx;
    if (tag == 300) {   /* buffer to texture: {buf, tex, srcOff, srcRow, srcImage, size[3], origin[3], slice u16, level u16, options} */
        lagfx_a64_obj_t *b = lagfx_a64_res_object(x, lagfx_le32(r)), *t = lagfx_a64_res_object(x, lagfx_le32(r + 4));
        if (!b) return bw_obj(x, BW_OBJ_A, lagfx_le32(r));
        if (!t) return bw_obj(x, BW_OBJ_B, lagfx_le32(r + 4));
        rd_box(r, 0x38, 0x20, 0x50, 0x52, &bx);
        return buf_tex_copy(x, b, t, u64at(r, 8), u64at(r, 0x10), u64at(r, 0x18), &bx, true);
    }
    /* 302 texture to buffer: {tex, buf, origin[3], size[3], slice, level, dstOff, dstRow, dstImage} */
    lagfx_a64_obj_t *t = lagfx_a64_res_object(x, lagfx_le32(r)), *b = lagfx_a64_res_object(x, lagfx_le32(r + 4));
    if (!t) return bw_obj(x, BW_OBJ_A, lagfx_le32(r));
    if (!b) return bw_obj(x, BW_OBJ_B, lagfx_le32(r + 4));
    rd_box(r, 8, 0x20, 0x50, 0x52, &bx);
    return buf_tex_copy(x, b, t, u64at(r, 0x38), u64at(r, 0x40), u64at(r, 0x48), &bx, false);
}

static bool blit_301(lagfx_a64_rexec_t *x, const uint8_t *r) {
    lagfx_a64_obj_t *a = lagfx_a64_res_object(x, lagfx_le32(r)), *b = lagfx_a64_res_object(x, lagfx_le32(r + 4));
    uint64_t so = u64at(r, 8), dof = u64at(r, 0x10), n = u64at(r, 0x18);
    if (!a) return bw_obj(x, BW_OBJ_A, lagfx_le32(r));
    if (!b) return bw_obj(x, BW_OBJ_B, lagfx_le32(r + 4));
    if (a->kind != LAGFX_A64_BUFFER || b->kind != LAGFX_A64_BUFFER) return bw(BW_KIND);
    if (so > a->length || n > a->length - so || dof > b->length || n > b->length - dof) return bw(BW_RANGE);
    if (!n) return true;
    const lagfx_a64g_why_t gw = lagfx_a64g_buffer_copy(x->cb, a, so, b, dof, n);   /* refuses an overlapping copy within one buffer, records nothing then */
    if (gw) return bw(glue_bw(gw));
    gpu_wrote(x, b);
    return true;
}

static bool blit_303(lagfx_a64_rexec_t *x, const uint8_t *r) {
    lagfx_a64_obj_t *a = lagfx_a64_res_object(x, lagfx_le32(r)), *b = lagfx_a64_res_object(x, lagfx_le32(r + 4));
    if (!a) return bw_obj(x, BW_OBJ_A, lagfx_le32(r));
    if (!b) return bw_obj(x, BW_OBJ_B, lagfx_le32(r + 4));
    if (a->kind != LAGFX_A64_TEXTURE || b->kind != LAGFX_A64_TEXTURE) return bw(BW_KIND);
    box_t s, d;
    rd_box(r, 8, 0x20, 0x50, 0x52, &s);
    d.x = u64at(r, 0x38), d.y = u64at(r, 0x40), d.z = u64at(r, 0x48), d.w = s.w, d.h = s.h, d.d = s.d;
    d.slice = lagfx_le16(r + 0x54), d.level = lagfx_le16(r + 0x56);
    const uint64_t so[3] = { s.x, s.y, s.z }, dofs[3] = { d.x, d.y, d.z }, sz[3] = { s.w, s.h, s.d };
    lagfx_a64g_imgimg_t gp;
    const lagfx_a64g_why_t gw = lagfx_a64g_imgimg_plan(a, b, so, dofs, sz, s.slice, s.level, d.slice, d.level, &gp);   /* same type, equal or copy-compatible formats, bounds, overlap */
    if (gw) { if (gw == LAGFX_A64G_MS) x->p->diag2.exec.msaa.blit_ms_refused++; return bw(glue_bw(gw)); }
    if (!lin_pull_x(x, a)) return bw(BW_LIN);
    lagfx_a64g_imgimg_record(x->cb, a, b, &gp);
    b->gw_n++;
    if (b->ms) ms_mark_blit_dst(b->ms, &d);
    lin_push_x(x, b);
    return true;
}

/* 306 fill {ref, location u64, length u64, value u8}: the 4-aligned middle by vkCmdFillBuffer, unaligned edges by a copy from a tiny staging buffer */
static bool blit_306(lagfx_a64_rexec_t *x, const uint8_t *r) {
    lagfx_a64_obj_t *b = lagfx_a64_res_object(x, lagfx_le32(r));
    uint64_t loc = u64at(r, 4), n = u64at(r, 12);
    uint8_t v = r[20];
    if (!b) return bw_obj(x, BW_OBJ_A, lagfx_le32(r));
    if (b->kind != LAGFX_A64_BUFFER) return bw(BW_KIND);
    if (loc > b->length || n > b->length - loc) return bw(BW_RANGE);
    if (!n) return true;
    lagfx_a64g_fillplan_t fp; lagfx_a64g_fill_plan_byte(loc, n, &fp);
    /* reserve everything first: a rejected fill records nothing (no partial middle part) */
    uint8_t *mp = NULL; VkBuffer sb = VK_NULL_HANDLE; VkDeviceMemory sm = VK_NULL_HANDLE;
    if (fp.head_len || fp.tail_len) {
        if (x->ntmp >= MAX_TMP) return bw(BW_SCRATCH);
        if (!make_buf(x->vk, 8, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &sm, &mp)) return bw(BW_SCRATCH);
        memset(mp, v, 8);
        x->tmp_b[x->ntmp] = sb, x->tmp_m[x->ntmp] = sm, x->ntmp++;
    }
    if (lagfx_a64g_fill_record(x->cb, b, &fp, (uint32_t)v * 0x01010101u, sb, 8)) return bw(BW_RANGE);
    gpu_wrote(x, b);   /* only after every fallible step succeeded */
    return true;
}

/* 319 (0x13f) fillBuffer:range:pattern4: {ref, location u64, length u64, pattern u32}, same layout as 306 with a 32-bit pattern (reference derivation:
 * pvg-vulkan-wire ops/blit.rs). The pattern repeats from the range start in memory (little endian) order; the location must be a multiple of 4. The 4-aligned
 * middle goes through vkCmdFillBuffer, a 1..3 byte tail from the first bytes of the pattern through a tiny staging copy. */
static bool blit_319(lagfx_a64_rexec_t *x, const uint8_t *r) {
    lagfx_a64_obj_t *b = lagfx_a64_res_object(x, lagfx_le32(r));
    uint64_t loc = u64at(r, 4), n = u64at(r, 12);
    uint32_t pat = lagfx_le32(r + 20);
    if (!b) return bw_obj(x, BW_OBJ_A, lagfx_le32(r));
    if (b->kind != LAGFX_A64_BUFFER) return bw(BW_KIND);
    if (loc % 4u || loc > b->length || n > b->length - loc) return bw(BW_RANGE);
    if (!n) return true;
    lagfx_a64g_fillplan_t fp; lagfx_a64g_fill_plan_pattern(loc, n, &fp);
    /* reserve everything first: a rejected fill records nothing */
    uint8_t *mp = NULL; VkBuffer sb = VK_NULL_HANDLE; VkDeviceMemory sm = VK_NULL_HANDLE;
    if (fp.tail_len) {
        if (x->ntmp >= MAX_TMP) return bw(BW_SCRATCH);
        if (!make_buf(x->vk, 8, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sb, &sm, &mp)) return bw(BW_SCRATCH);
        for (int i = 0; i < 4; i++) mp[i] = (uint8_t)(pat >> (8 * i));
        x->tmp_b[x->ntmp] = sb, x->tmp_m[x->ntmp] = sm, x->ntmp++;
    }
    if (lagfx_a64g_fill_record(x->cb, b, &fp, pat, sb, 8)) return bw(BW_RANGE);
    gpu_wrote(x, b);   /* only after every fallible step succeeded */
    return true;
}

/* 307 (0x133) generateMipmaps {u32 texture ref}: every level and slice of the texture from level 0. The layout is Apple's own host (devices/pvg_metal.m, blit() case 307:
 * U32(0) is the texture, nothing else, then generateMipmapsForTexture:). The recorder (translate/mip_gen.c) refuses what Vulkan cannot blit (multisample, depth / stencil,
 * block-compressed, formats without linear blit support) and records nothing then; a texture with one level has nothing to generate. Images of this mirror are in
 * GENERAL between commands, which is the layout the recorder is told to restore. */
static bool blit_307(lagfx_a64_rexec_t *x, const uint8_t *r) {
    lagfx_a64_obj_t *t = lagfx_a64_res_object(x, lagfx_le32(r));
    if (!t) return bw_obj(x, BW_OBJ_A, lagfx_le32(r));
    if (t->kind != LAGFX_A64_TEXTURE || !t->img) return bw(BW_KIND);
    if (t->mips <= 1u) return true;   /* Metal does nothing for one level */
    lagfx_mipgen_image_t info = { .format = t->format, .width = t->width, .height = t->height, .mip_levels = t->mips, .array_layers = t->layers ? t->layers : 1u,
                                  .samples = t->samples > 1u ? (VkSampleCountFlagBits)t->samples : VK_SAMPLE_COUNT_1_BIT, .type = t->img_type, .usage = t->usage,
                                  .depth = t->img_type == VK_IMAGE_TYPE_3D ? t->depth : 1u };
    const lagfx_mipgen_status_t st = lagfx_mipgen_record(x->cb, x->vk->phys_device, t->img, &info, VK_IMAGE_LAYOUT_GENERAL);
    switch (st) {
    case LAGFX_MIPGEN_OK: case LAGFX_MIPGEN_NOTHING_TO_DO: return true;
    case LAGFX_MIPGEN_REFUSED_MULTISAMPLE: return bw(BW_MS);
    case LAGFX_MIPGEN_REFUSED_DEPTH_STENCIL: case LAGFX_MIPGEN_REFUSED_COMPRESSED: case LAGFX_MIPGEN_REFUSED_FEATURES: case LAGFX_MIPGEN_REFUSED_USAGE: return bw(BW_FORMAT);
    default: return bw(BW_OTHER);
    }
}

/* Entry from src/handlers/compute/blit_inner_ops.c (arm64 mode only): opcode == the wire tag (0x12c == 300 ...), payload = after the 8-byte header.
 * Returns 1 if the command was executed (recorded), 0 if rejected. */
int lagfx_a64_blit_op(lagfx_protocol_t *p, uint32_t tag, const uint8_t *r, size_t pl) {
    mgr2_t *m = p ? p->a64_res : NULL;
    lagfx_a64_rexec_t *x = m ? m->cur : NULL;
    if (!x) return 0;
    uint32_t need = 0;
    lagfx_a64g_blit_before_op();
    switch (tag) {
    case 300: case 303: need = 0x58; break;
    case 302: need = 0x56; break;
    case 301: need = 0x20; break;
    case 306: need = 21; break;
    case 307: need = 4; break;
    case 319: need = 24; break;
    default: return 0;
    }
    bool ok = false;
    t_bw = pl < need ? BW_SHORT : BW_OTHER;
    if (pl >= need) {
        switch (tag) {
        case 300: case 302: ok = blit_300_302(x, tag, r); break;
        case 301: ok = blit_301(x, r); break;
        case 303: ok = blit_303(x, r); break;
        case 306: ok = blit_306(x, r); break;
        case 307: ok = blit_307(x, r); break;
        case 319: ok = blit_319(x, r); break;
        }
    }
    if (ok) { m->st.blit_done++; if (tag - 300u < 16u) m->st.blit_tag[tag - 300]++; lagfx_a64g_blit_after_op(x->cb); }
    else {
        m->st.blit_rejected++; if (tag - 300u < 32u) m->st.blit_rej_tag[tag - 300u]++;
        m->st.blit_rej_why[t_bw < BW_COUNT ? t_bw : 0]++;
        if (t_bw == BW_SHORT || t_bw == BW_KIND || t_bw == BW_BOX || t_bw == BW_PITCH || t_bw == BW_FIT) {   /* the first rejects of the shape reasons: what the guest asked for (words 0..), so the layout can be checked against a real record */
            static unsigned nlog; char hex[16 * 9 + 1]; size_t hl = 0;
            for (uint32_t w = 0; w < 16u && w * 4u + 4u <= pl && hl + 9u < sizeof hex; w++) hl += (size_t)snprintf(hex + hl, sizeof hex - hl, "%x ", lagfx_le32(r + 4u * w));
            if (__atomic_add_fetch(&nlog, 1, __ATOMIC_RELAXED) <= 8u) LAGFX_WARN("g7-blit-reject: tag %u why=%u payload %zu bytes words: %s", tag, t_bw, pl, hl ? hex : "-");
        }
    }
    return ok;
}

/* Walks the commands of a Blit segment body and sends each through the existing blit dispatch table (lagfx_blit_inner_dispatch; tag == opcode). */
void lagfx_a64_res_blit_segment(lagfx_a64_rexec_t *x, const uint8_t *body, uint32_t len) {
    if (!x || !body) return;
    mgr2_t *m = x->m;
    uint32_t q = 0, n = 0;
    lagfx_a64g_bsync_begin(x->cb);   /* LAGFX_SYNC_PLANNER=1 only: barriers between the commands of this segment come from the planner (arm64_blit_glue.h) */
    while (q + 8 <= len && n++ < LAGFX_EXEC_MAX_INNER) {
        uint32_t tag = lagfx_le32(body + q), sz = lagfx_le32(body + q + 4);
        if (sz < 8 || sz > len - q) break;
        m->st.blit_seen++;
        if (tag == 300 || tag == 301 || tag == 302 || tag == 303 || tag == 306) lagfx_blit_inner_dispatch(x->p, tag, body + q + 8, sz - 8);
        else if (tag == 319 || tag == 307) lagfx_a64_blit_op(x->p, tag, body + q + 8, sz - 8);               /* 319 fill buffer with a 32-bit pattern (no x86-era table entry) and 307 generateMipmaps (the x86 entry is an ack stub): executed directly */
        else if ((tag >= 308 && tag <= 311) || tag == 314 || tag == 315) m->st.blit_noop++;   /* hints: Apple does nothing either */
        else if (tag == 316 || tag == 317 || tag == 322 || tag == 323) m->st.blit_noop++;    /* blit fences (one in-order command buffer) and invalidate-compressed-texture (compressed textures are not mirrored) */
        else {   /* 304 305 312 313 318 320 321 and unknown tags: not executed. Counted per tag, and the first 4 payloads of each tag are logged raw: no layout exists in this repository for them (docs/blit-coverage.md), so real guest records are the evidence needed to implement them */
            m->st.blit_unsupported++;
            if (tag - 300u < 32u) {
                const uint64_t seen = m->st.blit_unsup_tag[tag - 300u]++;
                if (seen < 4u) {
                    char hex[8 * 9 + 1]; size_t hl = 0; const uint32_t pl = sz - 8u, nw = pl / 4u < 16u ? pl / 4u : 16u;
                    for (uint32_t w = 0; w < nw && hl + 9u < sizeof hex; w++) hl += (size_t)snprintf(hex + hl, sizeof hex - hl, "%08x ", lagfx_le32(body + q + 8u + 4u * w));
                    LAGFX_WARN("blit tag %u (0x%x) NOT EXECUTED (no payload layout / lowering): occurrence %llu, body %u bytes, first words: %s", tag, tag, (unsigned long long)seen + 1u, pl, hl ? hex : "-");
                }
            }
        }
        q += sz;
    }
    lagfx_a64g_bsync_end(x->cb);
}

/* A host-visible storage buffer that lives as long as this exec (freed with it); false when the exec's scratch slots are used up or the allocation fails. */
bool lagfx_a64_res_scratch(lagfx_a64_rexec_t *x, VkDeviceSize size, VkBuffer *buf, uint8_t **map) {
    if (!x || !size || x->ntmp >= MAX_TMP) return false;
    VkBuffer b; VkDeviceMemory m; uint8_t *mp;
    if (!make_buf(x->vk, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &b, &m, &mp)) return false;
    x->tmp_b[x->ntmp] = b, x->tmp_m[x->ntmp] = m, x->ntmp++;
    *buf = b, *map = mp;
    return true;
}

bool lagfx_a64_res_gpu_pending(lagfx_a64_rexec_t *x, const lagfx_a64_obj_t *b) { return x && x->m && b && b->gw_epoch && b->gw_epoch == x->m->epoch; }

/* Same slot pool as lagfx_a64_res_scratch; the buffer is also a transfer destination (filled by lagfx_a64_res_gather_record). *map (may be NULL) = its host mapping. */
bool lagfx_a64_res_scratch_xfer(lagfx_a64_rexec_t *x, VkDeviceSize size, VkBuffer *buf, uint8_t **map) {
    if (!x || !size || x->ntmp >= MAX_TMP) return false;
    VkBuffer b; VkDeviceMemory m; uint8_t *mp;
    if (!make_buf(x->vk, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b, &m, &mp)) return false;
    x->tmp_b[x->ntmp] = b, x->tmp_m[x->ntmp] = m, x->ntmp++;
    *buf = b;
    if (map) *map = mp;
    return true;
}

bool lagfx_a64_res_gather_record(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *b, uint64_t off, uint64_t len, VkBuffer dst) {
    if (!x || !b || b->kind != LAGFX_A64_BUFFER || !b->buf || !dst || !len || off >= b->length || len > b->length - off) return false;
    barrier(x->cb);   /* every earlier GPU write of this exec (fills, copies, shader / tile writes) -> this copy; also orders it after earlier readers of dst when it is refreshed in place */
    VkBufferCopy r = { off, 0, len };
    vkCmdCopyBuffer(x->cb, b->buf, dst, 1, &r);
    barrier(x->cb);   /* the copy -> the later shader reads of dst */
    return true;
}

/* ---- render replay capture snapshots (see arm64_resources.h) ---- */

void lagfx_a64_res_set_finish_hook(lagfx_a64_rexec_t *x, void (*fn)(void *, bool), void *ctx) { if (x) x->hook = fn, x->hook_ctx = ctx; }
void lagfx_a64_res_set_finish_hook2(lagfx_a64_rexec_t *x, void (*fn)(void *, bool), void *ctx) { if (x) x->hook2 = fn, x->hook2_ctx = ctx; }
void lagfx_a64_res_set_finish_hook3(lagfx_a64_rexec_t *x, void (*fn)(void *, bool), void *ctx) { if (x) x->hook3 = fn, x->hook3_ctx = ctx; }
void *lagfx_a64_res_ccap_get(lagfx_a64_rexec_t *x) { return x ? x->ccap : NULL; }
void lagfx_a64_res_ccap_set(lagfx_a64_rexec_t *x, void *c) { if (x) x->ccap = c; }

static bool snap_alloc(lagfx_a64_rexec_t *x, VkDeviceSize size, VkBuffer *b, uint8_t **map) {
    if (x->nsnap == x->capsnap) {
        uint32_t nc = x->capsnap ? x->capsnap * 2u : 32u;
        void *n = realloc(x->snap, nc * sizeof *x->snap);
        if (!n) return false;
        x->snap = n, x->capsnap = nc;
    }
    VkDeviceMemory m;
    if (!make_buf(x->vk, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, b, &m, map)) return false;
    x->snap[x->nsnap].b = *b, x->snap[x->nsnap].m = m, x->nsnap++;
    return true;
}

bool lagfx_a64_res_snap_buffer(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint64_t off, uint64_t max_bytes, lagfx_a64_snap_t *s) {
    if (!x || !o || !s || o->kind != LAGFX_A64_BUFFER || !o->buf || off >= o->length || !max_bytes) return false;
    uint64_t len = o->length - off < max_bytes ? o->length - off : max_bytes;
    VkBuffer b; uint8_t *mp;
    if (!snap_alloc(x, len, &b, &mp)) return false;
    barrier(x->cb);   /* earlier GPU writes (draws' storage writes, blit fills, transfers) -> this copy */
    VkBufferCopy r = { off, 0, len };
    vkCmdCopyBuffer(x->cb, o->buf, b, 1, &r);
    host_barrier(x->m, x->cb);
    barrier(x->cb);
    s->data = mp, s->bytes = len, s->full = o->length, s->off = off;
    return true;
}

bool lagfx_a64_res_snap_texture(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, bool tight, uint64_t max_bytes, lagfx_a64_snap_t *s) {
    if (o && o->samples_req > 1u && x) { x->p->diag2.exec.msaa.capture_ms_skipped++; return false; }   /* a multisampled image cannot be copied to a buffer */
    if (!x || !o || !s || o->kind != LAGFX_A64_TEXTURE || o->ds_aspects || !o->img || !max_bytes) return false;
    if (tight && o_compressed(o)) { txf_note(x->m, LAGFX_A64_TXF_READBACK_COMPRESSED); return false; }   /* a tight width x height x bpp image copy is not the layout of a block-compressed image (the mirror-layout snapshot below is) */
    if (!tight && (!o->has_pages || !o->length)) return false;
    uint64_t full = tight ? (uint64_t)o->width * o->height * (is_tex3d(o) ? o->depth : 1u) * o->bpp : o->length;
    uint64_t sz = full < max_bytes ? full : max_bytes;
    if (!sz) return false;
    VkBuffer b; uint8_t *mp;
    if (!snap_alloc(x, sz, &b, &mp)) return false;
    barrier(x->cb);
    if (tight) {
        if (sz == full) {
            VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { o->width, o->height, is_tex3d(o) ? o->depth : 1u } };
            lagfx_translate_blit_cmd_buffer_image(x->cb, b, o->img, &r, false);
        } else {   /* cut by the cap: whole rows only (rows that fit in the prefix) */
            uint64_t rows = sz / ((uint64_t)o->width * o->bpp);
            if (rows > o->height) rows = o->height;
            if (rows) {
                VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { o->width, (uint32_t)rows, 1 } };
                lagfx_translate_blit_cmd_buffer_image(x->cb, b, o->img, &r, false);
            }
        }
    } else {
        uint32_t layers = is_tex3d(o) ? 1u : o->layers;
        for (uint32_t sl = 0; sl < layers; sl++)
            for (uint32_t l = 0; l < o->mips; l++) {
                VkBufferImageCopy r;
                if (!tex_region(o, sl, l, &r)) continue;
                uint32_t cbw, cbh, cbb; obj_blk(o, &cbw, &cbh, &cbb);
                uint64_t end = r.bufferOffset + (uint64_t)o->mip[l].row * ((o->mip[l].h + cbh - 1u) / cbh) * o->mip[l].d;
                if (end > sz) continue;   /* beyond the cap: the prefix keeps only regions that fit completely */
                lagfx_translate_blit_cmd_buffer_image(x->cb, b, o->img, &r, false);
            }
    }
    host_barrier(x->m, x->cb);
    barrier(x->cb);
    s->data = mp, s->bytes = sz, s->full = full, s->off = 0;
    return true;
}

/* Rows [y0, y0 + rows) of level 0 / layer 0 of a 2D colour texture, tight (w * bpp per row). Compute capture only (a head / tail band of a surface that is too big for the budget). */
bool lagfx_a64_res_snap_texture_rows(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint32_t y0, uint32_t rows, lagfx_a64_snap_t *s) {
    if (o && o->samples_req > 1u && x) { x->p->diag2.exec.msaa.capture_ms_skipped++; return false; }
    if (!x || !o || !s || o->kind != LAGFX_A64_TEXTURE || o->ds_aspects || !o->img || is_tex3d(o) || !rows || y0 >= o->height || rows > o->height - y0 || o_compressed(o)) return false;
    const uint64_t sz = (uint64_t)o->width * rows * o->bpp;
    VkBuffer b; uint8_t *mp;
    if (!snap_alloc(x, sz, &b, &mp)) return false;
    barrier(x->cb);
    VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageOffset = { 0, (int32_t)y0, 0 }, .imageExtent = { o->width, rows, 1 } };
    lagfx_translate_blit_cmd_buffer_image(x->cb, b, o->img, &r, false);
    host_barrier(x->m, x->cb);
    barrier(x->cb);
    s->data = mp, s->bytes = sz, s->full = (uint64_t)o->width * o->height * o->bpp, s->off = (uint64_t)y0 * o->width * o->bpp;
    return true;
}

bool lagfx_a64_res_snap_texture_rect(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint32_t x0, uint32_t y0, uint32_t w, uint32_t h, lagfx_a64_snap_t *s) {
    if (o && o->samples_req > 1u && x) { x->p->diag2.exec.msaa.capture_ms_skipped++; return false; }
    if (!x || !o || !s || o->kind != LAGFX_A64_TEXTURE || o->ds_aspects || !o->img || is_tex3d(o) || !w || !h || x0 >= o->width || w > o->width - x0 || y0 >= o->height || h > o->height - y0 || o_compressed(o)) return false;
    const uint64_t sz = (uint64_t)w * h * o->bpp;
    VkBuffer b; uint8_t *mp;
    if (!snap_alloc(x, sz, &b, &mp)) return false;
    barrier(x->cb);
    VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageOffset = { (int32_t)x0, (int32_t)y0, 0 }, .imageExtent = { w, h, 1 } };
    lagfx_translate_blit_cmd_buffer_image(x->cb, b, o->img, &r, false);
    host_barrier(x->m, x->cb);
    barrier(x->cb);
    s->data = mp, s->bytes = sz, s->full = (uint64_t)o->width * o->height * o->bpp, s->off = 0;
    return true;
}

bool lagfx_a64_res_mapped_info(lagfx_a64_rexec_t *x, uint32_t ref, lagfx_a64_obj_t *o, lagfx_a64_mapped_info_t *out) {
    memset(out, 0, sizeof *out);
    if (!x || !x->p || !x->t) return false;
    lagfx_protocol_t *p = x->p; const lagfx_task_entry_t *t = x->t;
    uint8_t eb[12];
    if (!lagfx_arm64_task_read(p, t, t->objects_addr + (uint64_t)ref * 12u, eb, 12)) return false;
    const uint32_t e0 = lagfx_le32(eb), e1 = lagfx_le32(eb + 4), e2 = lagfx_le32(eb + 8);
    if ((e0 & 0xffu) != 11u) return false;
    const uint32_t size = e0 >> 8; const uint64_t at = (uint64_t)e2 << 32 | e1;
    uint8_t h[20 + 64]; memset(h, 0, sizeof h);
    const uint32_t n = size < sizeof h ? size : (uint32_t)sizeof h;
    if (size < 24u || !lagfx_arm64_task_read(p, t, at, h, n)) return false;
    out->mapping = (uint32_t)lagfx_le64(h), out->tag = lagfx_le32(h + 8);
    const uint8_t *d = h + 20;
    out->mtl_fmt = out->tag == 0x39u ? (uint32_t)(d[1] | d[2] << 8) : (uint32_t)(d[2] | d[3] << 8);
    out->ok = true;
    uint8_t sd[LAGFX_SURF_DESC_FULL]; size_t sn = 0;
    if (!ms_get_desc(p, out->mapping, sd, &sn)) return true;
    out->desc_n = (uint32_t)sn; out->desc_len = sn < sizeof out->desc ? (uint32_t)sn : (uint32_t)sizeof out->desc; memcpy(out->desc, sd, out->desc_len);
    out->fourcc = lagfx_guest_surface_fourcc(sd, sn);
    lagfx_guest_surface_t gs; memset(&gs, 0, sizeof gs);
    if (out->fourcc == LAGFX_FOURCC_422F) {
        lagfx_guest_surface_t gc; memset(&gc, 0, sizeof gc);
        out->dec = lagfx_guest_surface_decode_422f_plane(sd, sn, 1u, &gs) == LAGFX_OK;
        out->c_dec = lagfx_guest_surface_decode_422f_plane(sd, sn, 2u, &gc) == LAGFX_OK;
        if (out->c_dec) out->c_first_offset = gc.first_offset, out->c_width = gc.width, out->c_height = gc.height, out->c_row_bytes = gc.row_bytes;
    } else out->dec = lagfx_guest_surface_decode_any(sd, sn, &gs) == LAGFX_OK;
    if (out->dec) out->surf_w = gs.width, out->surf_h = gs.height, out->bpp = gs.bpp, out->first_offset = gs.first_offset, out->row_bytes = gs.row_bytes, out->alloc = gs.alloc, out->plane = gs.plane;
    if (o && o->ms && o->ms->p541_y && o->ms->p541_c) {
        out->have_p541 = true, out->p541_y = o->ms->p541_y, out->p541_c = o->ms->p541_c;
        out->p541_y_bytes = (uint64_t)o->ms->w * o->ms->h, out->p541_c_bytes = (uint64_t)lagfx_p422_chroma_width(o->ms->w) * 2u * o->ms->h;
    }
    return true;
}

/* ---- completion ---- */

static void exec_hook(lagfx_a64_rexec_t *x, bool done) {
    if (x->hook) {
        void (*fn)(void *, bool) = x->hook;
        x->hook = NULL;
        fn(x->hook_ctx, done);
    }
    if (x->hook2) {
        void (*fn2)(void *, bool) = x->hook2;
        x->hook2 = NULL;
        fn2(x->hook2_ctx, done);
    }
    if (x->hook3) {
        void (*fn3)(void *, bool) = x->hook3;
        x->hook3 = NULL, x->ccap = NULL;
        fn3(x->hook3_ctx, done);
    }
}

/* The exec's GPU work will never be read back (submit failed / fence failed): the staging copies it recorded are not pending any more, so a later exec cannot write their
 * stale bytes to the guest. Only surfaces whose pending copy belongs to THIS exec (down_gen) are cleared. */
static void exec_clear_down(lagfx_a64_rexec_t *x) {
    for (uint32_t i = 0; i < x->nres; i++) {
        msurf_t *ms = x->res[i].o ? x->res[i].o->ms : NULL;
        if (ms && ms->down_pending && ms->down_gen == x->gen) { ms->down_pending = false; MRUN(x->p).wb_down_pending_cleared_on_fail++; ms_mark_all(ms, WBD_FAILED); }
    }
}

static void exec_free(lagfx_a64_rexec_t *x) {
    exec_hook(x, false);
    for (uint32_t i = 0; i < x->nsnap; i++) free_buf(x->vk, x->snap[i].b, x->snap[i].m);
    free(x->snap);
    for (uint32_t i = 0; i < x->ntmp; i++) free_buf(x->vk, x->tmp_b[i], x->tmp_m[i]);
    if (x->fence) vkDestroyFence(x->vk->device, x->fence, NULL);
    if (x->cb) lagfx_vk_cmdbuf_free(x->vk, x->cb);
    free(x->res);
    undo_free(x->undo);
    free(x);
}

/* The GPU is done with x: bring flag-4 resources back to the guest and release x. */
/* origin: LAGFX_FIN_EXEC_END (called from lagfx_a64_res_end right after the fence wait: this time is inside the exec_end / drain phases) or LAGFX_FIN_POLL (the pending-exec poll: it is not). */
static lagfx_a64_status_t exec_finish(lagfx_a64_rexec_t *x, int origin) {
    const uint64_t hf_t0 = lagfx_hold_now_ns(), hf_b0 = MRUN(x->p).mapped_bytes_down + atomic_load_explicit(&g_dl_bytes, memory_order_relaxed);
    ((x->p)->diag2.exec.wba).in_exec_finish = 1;   /* write-back audit: copies made until the loop ends belong to this exec */
    const lagfx_task_entry_t *t = lagfx_protocol_find_task(x->p, x->t->id);   /* the task may have been torn down while the GPU worked: then there is nowhere to write */
    if (lagfx_a64_test_hook == 20) { lagfx_a64_test_hook = 0; for (uint32_t i = 0; i < x->nres; i++) if (x->res[i].o->ms) (void)lagfx_a64_res_mapping_released(x->p, x->res[i].o->ms->mapping); }   /* tests only: the guest's unmap arrives while this exec is in flight (recorded and submitted, not yet finished) */
    for (uint32_t i = 0; i < x->nres; i++) {
        lagfx_a64_obj_t *o = x->res[i].o;
        if (o->ms && o->ms->plane == MS_PLANE_RGB541) { if (x->res[i].flags & 6u) p541_skip_wb(x->p, o->ms, x->gen); continue; }   /* format 541: never owed, never written back (counted) */
        if (o->ms && (x->res[i].flags & 2u) && mapped_wb_on_swap() && !(x->res[i].flags & 4u)) { if (o->ms->host_valid && !o->ms->rel) o->ms->owed = true; continue; }   /* the GPU is done: the surface is now owed to the guest, paid at the next display command */
        if (o->ms && (x->res[i].flags & 2u) && mapped_wb_on_render()) { g_fin_task = o->task, g_fin_ref = o->ref; ms_finish_down(x->p, o->ms, x->gen); g_fin_task = g_fin_ref = 0; continue; }
        if (!(x->res[i].flags & 4u)) continue;
        if (o->ms) { g_fin_task = o->task, g_fin_ref = o->ref; ms_finish_down(x->p, o->ms, x->gen); g_fin_task = g_fin_ref = 0; continue; }   /* a surface's pixels go through the shell, not through the task */
        if (t && t->root_page_pfn && t == x->t) {
            if (o->linear) { lagfx_a64_obj_t *b = obj_find(x->m, o->task, o->lin_buf); if (b) guest_download(x->p, x->m, t, b, LAGFX_WR_TASK_WRITE), b->guest_stale = false; }   /* a linear texture's bytes are its buffer's pages */
            else if (!wb_refused(x->m, o)) guest_download(x->p, x->m, t, o, LAGFX_WR_TASK_WRITE);
        }
        o->guest_stale = false;
    }
    ((x->p)->diag2.exec.wba).in_exec_finish = 0;
    const uint64_t hf_wb = MRUN(x->p).mapped_bytes_down + atomic_load_explicit(&g_dl_bytes, memory_order_relaxed) - hf_b0;
    lagfx_hold_note(LAGFX_HOLD_F_WB, hf_t0, hf_wb);
    mgr2_t *m = x->m;
    struct lagfx_vk_state *vk = x->vk;
    lagfx_protocol_t *hp = x->p;
    const uint64_t hk0 = lagfx_hold_now_ns();
    exec_hook(x, true);   /* the GPU is done: capture snapshots are readable now */
    const uint64_t hk1 = lagfx_hold_now_ns();
    lagfx_hold_note(LAGFX_HOLD_F_HOOK, hk0, 0);
    if (m->pending == x) m->pending = NULL;
    const uint64_t hr0 = lagfx_hold_now_ns();
    exec_free(x);
    dead_flush(m, vk);   /* the fence signalled: objects replaced / dropped meanwhile can go now */
    lagfx_hold_note(LAGFX_HOLD_F_FREE, hr0, 0);
    (void)hp;
    lagfx_hold_finish_origin(origin, hk1 >= hk0 ? hk1 - hk0 : 0, lagfx_hold_now_ns() - hf_t0);
    lagfx_hold_note(LAGFX_HOLD_X_FINISH, hf_t0, hf_wb);
    return LAGFX_A64_DONE;
}

/* fence state without blocking beyond wait_ms (0 = status poll only) */
static lagfx_vk_wait_result_t fence_wait(struct lagfx_vk_state *vk, VkFence f, uint32_t wait_ms) {
    if (wait_ms) return rb_wait(vk, f, (uint64_t)wait_ms * 1000000ull);
    VkResult r = lagfx_vk_fence_status_raw(vk, f, 0);
    if (r == VK_SUCCESS) { lagfx_rb_note_wait(0, true); return LAGFX_VK_WAIT_OK; }
    return r == VK_NOT_READY || r == VK_TIMEOUT ? LAGFX_VK_WAIT_TIMEOUT : LAGFX_VK_WAIT_FAILED;
}

/* tests only: the mapped surface's pending-copy state (-1 unknown mapping, else down_pending) / mark it pending under a generation no exec ever had */
int lagfx_a64_test_ms_down_pending(lagfx_protocol_t *p, uint32_t mapping) {
    mgr2_t *m = p ? p->a64_res : NULL;
    for (uint32_t i = 0; m && i < m->nms; i++) if (m->ms[i] && m->ms[i]->mapping == mapping) return m->ms[i]->down_pending;
    return -1;
}
/* tests only: -1 unknown mapping; 0 the surface has no readback slot / buffer (LAGFX_GPU_READBACK never ran for it); 1 it has one */
int lagfx_a64_test_ms_rb_allocated(lagfx_protocol_t *p, uint32_t mapping) {
    mgr2_t *m = p ? p->a64_res : NULL;
    for (uint32_t i = 0; m && i < m->nms; i++) if (m->ms[i] && m->ms[i]->mapping == mapping) return lagfx_rb_slot_allocated(m->ms[i]->rb) ? 1 : 0;
    return -1;
}
void lagfx_a64_test_ms_force_pending(lagfx_protocol_t *p, uint32_t mapping) {
    mgr2_t *m = p ? p->a64_res : NULL;
    for (uint32_t i = 0; m && i < m->nms; i++) if (m->ms[i] && m->ms[i]->mapping == mapping) m->ms[i]->down_pending = true, m->ms[i]->down_gen = ~0ull;
}

lagfx_a64_status_t lagfx_a64_res_end(lagfx_a64_rexec_t *x) {
    if (!x) return LAGFX_A64_FAILED;
    mgr2_t *m = x->m;
    bool host_read = x->nsnap > 0;
    for (uint32_t i = 0; i < x->nres; i++) {   /* flag 4: bring the GPU's result back after this exec */
        lagfx_a64_obj_t *o = x->res[i].o;
        if ((x->res[i].flags & 4u) && o->kind == LAGFX_A64_TEXTURE && o->has_pages && !wb_refused(m, o)) tex_record(x->cb, o, true), host_read = true;
        if ((x->res[i].flags & 4u) && o->linear) lin_push_x(x, o), host_read = true;
        if ((x->res[i].flags & 4u) && o->ms) ms_record_down(m, x->cb, o->ms, x->gen);
        else if ((x->res[i].flags & 2u) && o->ms && mapped_wb_on_render()) ms_record_down(m, x->cb, o->ms, x->gen);
    }
    barrier(x->cb);
    if (host_read) host_barrier(m, x->cb);   /* every image / buffer copy of this exec the host reads after the fence (tex_record down, linear push, capture snapshots) */
    m->cur = NULL;   /* recording is over */
    const uint64_t hx0 = lagfx_hold_now_ns();
    bool sub_ok = vkEndCommandBuffer(x->cb) == VK_SUCCESS && lagfx_a64_test_hook != 3 && submit_fence(x->vk, m, x->cb, &x->fence);
    lagfx_hold_note(LAGFX_HOLD_X_SUBMIT, hx0, 0);
    if (lagfx_a64_test_hook == 3) lagfx_a64_test_hook = 0;
    if (!sub_ok) {   /* failed BEFORE submit: nothing in flight */
        exec_clear_down(x);
        m->st.gpu_fail++;
        LAGFX_WARN("arm64 exec: could not submit; guest copies of this exec's resources are not updated (the exec still completes)");
        exec_free(x);
        return LAGFX_A64_FAILED;
    }
    const uint64_t hw0 = lagfx_hold_now_ns();
    lagfx_vk_wait_result_t r = rb_wait(x->vk, x->fence, 0);   /* env LAGFX_GPU_WAIT_MS, default 2000 */
    lagfx_hold_note(LAGFX_HOLD_X_WAIT, hw0, 0);
    if (lagfx_a64_test_hook == 5) lagfx_a64_test_hook = 0, r = LAGFX_VK_WAIT_FAILED;
    else if (lagfx_a64_test_hook == 7) lagfx_a64_test_hook = 10, r = LAGFX_VK_WAIT_TIMEOUT;   /* 10 = hold: the pending exec keeps reporting a timeout until the test resets the hook */
    if (r == LAGFX_VK_WAIT_OK) return exec_finish(x, LAGFX_FIN_EXEC_END);
    if (r == LAGFX_VK_WAIT_TIMEOUT) {   /* NOT finished, NOT failed: keep everything alive, the caller polls */
        m->st.gpu_timeout++;
        m->pending = x;
        return LAGFX_A64_PENDING;
    }
    /* DEVICE_LOST etc.: counted failure; the work's state is unknown so its resources are leaked, not freed */
    m->st.gpu_fail++;
    LAGFX_WARN("arm64 exec: fence wait failed (device lost?); resources leaked");
    exec_clear_down(x);
    if (x->fence && m->nfailf < 8u) m->failf[m->nfailf++] = x->fence;   /* kept for the teardown (see mgr2_t::failf) */
    x->cb = VK_NULL_HANDLE, x->fence = VK_NULL_HANDLE, x->ntmp = 0;
    exec_hook(x, false); x->nsnap = 0;   /* snapshots leaked with the rest */
    undo_free(x->undo); free(x->res); free(x);
    return LAGFX_A64_FAILED;
}

/* Throws the recording away: nothing is submitted, mirror flags go back to what they were at begin (needs lagfx_a64_res_begin_undoable; without it the flags stay as
 * recorded, which is only right when the caller re-runs with the same resource list and accepts a re-upload being skipped: never done). */
void lagfx_a64_res_abort(lagfx_a64_rexec_t *x) {
    if (!x) return;
    mgr2_t *m = x->m;
    if (m->cur == x) m->cur = NULL;
    vkEndCommandBuffer(x->cb);
    exec_clear_down(x);
    if (x->undo) undo_apply(m, x->undo);
    m->st.aborted++;
    exec_free(x);
}

static bool pending_wait(struct lagfx_vk_state *vk, mgr2_t *m) { return lagfx_a64_test_hook != 10 && m->pending->fence && rb_wait(vk, m->pending->fence, 0) == LAGFX_VK_WAIT_OK; }

static lagfx_a64_status_t swap_poll(lagfx_protocol_t *p, mgr2_t *m, uint32_t wait_ms);
lagfx_a64_status_t lagfx_a64_res_poll(lagfx_protocol_t *p, uint32_t wait_ms) {
    mgr2_t *m = p ? p->a64_res : NULL;
    lagfx_a64_rexec_t *x = m ? m->pending : NULL;
    if (m && !x && m->sw_fence) return swap_poll(p, m, wait_ms);
    if (!x) return LAGFX_A64_DONE;
    lagfx_vk_wait_result_t r = fence_wait(x->vk, x->fence, wait_ms);
    if (lagfx_a64_test_hook == 10) r = LAGFX_VK_WAIT_TIMEOUT;
    if (lagfx_a64_test_hook == 6) lagfx_a64_test_hook = 0, r = LAGFX_VK_WAIT_FAILED;
    if (r == LAGFX_VK_WAIT_OK) return exec_finish(x, LAGFX_FIN_POLL);
    if (r == LAGFX_VK_WAIT_TIMEOUT) return LAGFX_A64_PENDING;
    m->st.gpu_fail++;
    m->pending = NULL;
    exec_clear_down(x);
    if (x->fence && m->nfailf < 8u) m->failf[m->nfailf++] = x->fence;
    x->cb = VK_NULL_HANDLE, x->fence = VK_NULL_HANDLE, x->ntmp = 0;   /* leaked (the fence: until the teardown, mgr2_t::failf) */
    exec_hook(x, false); x->nsnap = 0;
    undo_free(x->undo); free(x->res); free(x);
    return LAGFX_A64_FAILED;
}

bool lagfx_a64_res_is_pending(lagfx_protocol_t *p) { mgr2_t *m = p ? p->a64_res : NULL; return m && (m->pending || m->sw_fence); }
bool lagfx_a64_res_swap_parked(lagfx_protocol_t *p) { mgr2_t *m = p ? p->a64_res : NULL; return m && m->sw_fence != VK_NULL_HANDLE; }

/* The last object over a mapped surface is going away while the surface still owes the guest the GPU's frame (=swap mode: flag 2 renders only mark it owed; a failed write-back owes it again).
 * Apple's host has no such debt: the texture is a view of the guest's pages, so removing the object (0x25 / task teardown) leaves the rendered frame where the shell reads it. Here the image and
 * its staging buffer are freed with the last object, so the frame is written first (one image -> staging copy, bounded wait, then the same finish as every other write-back). Not written
 * (copy not finished, descriptor unreadable): the object is parked / freed as before, nothing is claimed. */
static void ms_pay_last(mgr2_t *m, struct lagfx_vk_state *vk, lagfx_a64_obj_t *o) {
    msurf_t *ms = o ? o->ms : NULL;
    if (!ms || ms->refs != 1u || !ms->owed || !ms->host_valid || ms->plane == MS_PLANE_RGB541 || BUSY(m) || !m->p) return;
    VkCommandBuffer cb;
    if (!cb_begin(vk, &cb)) return;
    m->epoch++;
    const uint64_t gen = ++m->down_gen_seq;
    const bool rec = ms_record_down(m, cb, ms, gen);
    barrier(cb);
    const bool ok = rec && vkEndCommandBuffer(cb) == VK_SUCCESS && submit_wait(vk, m, &cb) == LAGFX_A64_DONE;
    if (cb) lagfx_vk_cmdbuf_free(vk, cb);
    if (!ok) { if (ms->down_pending && ms->down_gen == gen) ms->down_pending = false; return; }   /* a timed-out copy is parked by submit_wait (BUSY): the caller keeps the object */
    ms_finish_down(m->p, ms, gen);
}

uint32_t lagfx_a64_res_sync_to_guest(lagfx_protocol_t *p, uint32_t task, const uint32_t *refs, uint32_t n) {
    mgr2_t *m = p ? p->a64_res : NULL;
    struct lagfx_vk_state *vk = vk_of(p);
    lagfx_task_entry_t *t = p ? lagfx_protocol_find_task(p, task) : NULL;
    if (!m || !vk || !t || !refs || BUSY(m)) return 0;
    VkCommandBuffer cb;
    if (!cb_begin(vk, &cb)) return 0;
    lagfx_a64_obj_t *sel[64];
    uint32_t ns = 0;
    m->epoch++;
    uint64_t gen = ++m->down_gen_seq;
    for (uint32_t i = 0; i < n && ns < 64; i++)
        for (uint32_t k = 0; k < m->n; k++) {
            lagfx_a64_obj_t *o = m->objs[k];
            if (o && o->task == task && o->ref == refs[i] && o->ms) { if (ms_record_down(m, cb, o->ms, gen)) sel[ns++] = o; break; }
            if (o && o->task == task && o->ref == refs[i] && o->host_valid && o->linear) {
                lagfx_a64_obj_t *b = obj_find(m, task, o->lin_buf);
                if (b && b->has_pages && lin_xfer(cb, b, o, m, false)) sel[ns++] = b;
                break;
            }
            if (o && o->task == task && o->ref == refs[i] && o->host_valid && o->has_pages && !wb_refused(m, o)) { sel[ns++] = o; if (o->kind == LAGFX_A64_TEXTURE) tex_record(cb, o, true); break; }
        }
    barrier(cb);
    if (ns) host_barrier(m, cb);   /* tex_record down / linear push copies (ms surfaces carry their own) */
    bool ok = vkEndCommandBuffer(cb) == VK_SUCCESS && lagfx_a64_test_hook != 8 && submit_wait(vk, m, &cb) == LAGFX_A64_DONE;   /* pending/failed: nothing is written to the guest */
    if (lagfx_a64_test_hook == 8) lagfx_a64_test_hook = 0;
    else if (lagfx_a64_test_hook == 9) lagfx_a64_test_hook = 0, ok = false;
    if (cb) lagfx_vk_cmdbuf_free(vk, cb);
    if (!ok) {   /* the recorded copies will not be read: not pending (a timed-out one is parked by submit_wait only for the fence, its staging bytes are never written) */
        for (uint32_t i = 0; i < ns; i++) if (sel[i]->ms && sel[i]->ms->down_pending && sel[i]->ms->down_gen == gen) { sel[i]->ms->down_pending = false; MRUN(p).wb_down_pending_cleared_on_fail++; ms_owe(p, sel[i]->ms); }
        return 0;
    }
    for (uint32_t i = 0; i < ns; i++) { if (sel[i]->ms) ms_finish_down(p, sel[i]->ms, gen); else guest_download(p, m, t, sel[i], LAGFX_WR_SYNC_TO_GUEST), sel[i]->guest_stale = false; }
    return ns;
}


/* The swap copy's fence signalled: pay the surfaces it carried. Only a surface actually written leaves the debt (swap_flushed); a re-mapped one is dropped
 * (swap_dropped); an unreadable one stays owed (swap_failed) for the next display command. */
/* A surface whose write-back was dropped once because the guest re-mapped it (ms_finish_down: id_pend) and that nothing owes any more: the GPU image is still the newer one. */
static bool ms_remap_cand(const msurf_t *ms) { return ms->id_pend && ms->id_set && ms->host_valid && !ms->owed && !ms->down_pending && ms->wb_retries < WB_RETRY_MAX; }
/* Without a further render / GPU completion no finish would ever look at such a surface again, and the new pages would stay stale until the next frame. Each display command / idle present
 * looks at the descriptor of every candidate: the SAME new mapping again = owe the surface (the finish then adopts it and writes the whole image); the original pages again = healed by nothing
 * (id_pend dropped, the next render writes them); another mapping = it becomes the pending one (A->B->C never adopts B); unreadable = counted. Every look but the adopting one counts in wb_retries, so
 * a descriptor that keeps changing or never comes back is given up after WB_RETRY_MAX looks. */
static void ms_remap_scan(lagfx_protocol_t *p, mgr2_t *m) {
    for (uint32_t i = 0; i < m->nms; i++) {
        msurf_t *ms = m->ms[i];
        if (!ms || !ms_remap_cand(ms) || ms->plane == MS_PLANE_RGB541) continue;
        lagfx_guest_surface_t gs;
        if (!ms_desc(p, ms->mapping, ms->plane, &gs)) { if (++ms->wb_retries >= WB_RETRY_MAX) ms->id_pend = 0, ms->wb_retries = 0; continue; }
        if (gs.width != ms->w || gs.height != ms->h || gs.fourcc != ms->fourcc || gs.plane != ms->plane) { ms->id_pend = 0; continue; }
        const uint64_t gi = gs_ident(&gs, ms_list_hash(p, &gs));
        if (gi == ms->id_pend) { ms_mark_all(ms, WBD_REMAP); ms->owed = true; }   /* the pages are verified (ms_pend_untouched) by the finish of the copy this owes, right before the write */
        else if (gs.page_list_gpa == ms->id_pl && gs.alloc == ms->id_alloc && gs.first_offset == ms->id_first && gs.npages == ms->id_np && gs.row_bytes == ms->id_row && (!ms->id_hash || ms_list_hash(p, &gs) == ms->id_hash)) ms->id_pend = 0;
        else { ms->id_pend = ms_pend_snapshot(p, ms, &gs) ? gi : 0; if (++ms->wb_retries >= WB_RETRY_MAX) ms->id_pend = 0, ms->wb_retries = 0; }
    }
}
static void swap_done(lagfx_protocol_t *p, mgr2_t *m, struct lagfx_vk_state *vk) {
    for (uint32_t i = 0; i < m->sw_n; i++) {
        msurf_t *ms = m->sw_sel[i];
        uint64_t sk = MRUN(p).mapped_pages_skipped;
        int r = ms_finish_down(p, ms, m->sw_gen);
        if (r > 0) { ms->owed = false, MRUN(p).swap_flushed++; if (MRUN(p).mapped_pages_skipped != sk) MRUN(p).swap_partial++; }   /* absent guest pages cannot be written now; counted, not retried */
        else if (r < 0) {   /* the pixels belong to a mapping that is gone */
            ms->owed = false, MRUN(p).swap_dropped++;
            if (!ms_remap_cand(ms)) ms->host_valid = false, ms->guest_stale = false, ms->id_set = false;   /* the image is not a copy of anything */
            /* else: a re-mapped surface whose first frame was dropped (ms_finish_down id_pend): the GPU image stays the newer one; ms_remap_scan (next display command / idle present) pays it to the new pages once the same mapping is seen again */
        }
        else MRUN(p).swap_failed++;
    }
    vkDestroyFence(vk->device, m->sw_fence, NULL);
    lagfx_vk_cmdbuf_free(vk, m->sw_cb);
    m->sw_fence = VK_NULL_HANDLE, m->sw_cb = VK_NULL_HANDLE, m->sw_n = 0;
    dead_flush(m, vk);
}
/* Hard limit for a parked swap copy: the same one the exec fences obey (completion queue: LAGFX_GPU_HARD_TIMEOUT_MS, default 30000, 0 = off). */
static uint64_t sw_hard_ms(lagfx_protocol_t *p) {
    if (p->a64cq) return lagfx_arm64_cq_hard_limit_ms(p);
    const char *t = getenv("LAGFX_GPU_HARD_TIMEOUT_MS");
    return t && *t ? strtoull(t, NULL, 10) : 30000ull;
}
/* The swap copy's fence never signalled within the hard limit (and the device did not report lost): same FAULT as an exec timeout. Fence, cmdbuf, images and staging
 * stay parked (leaked: the GPU may still write them); the surfaces stay owed (NOT written back, never counted as flushed). */
static void swap_fault(lagfx_protocol_t *p, mgr2_t *m) {
    m->sw_dead = true;
    MRUN(p).swap_fault++;
    for (uint32_t i = 0; i < m->sw_n; i++) if (m->sw_sel[i]) m->sw_sel[i]->down_pending = false, m->sw_sel[i]->owed = true;   /* the staging bytes are not ours to write: the debt stays */
    LAGFX_ERR("arm64 res: display-swap copy fence did not signal within %llu ms: GPU FAULT, copy parked (leaked), write-back not done", (unsigned long long)sw_hard_ms(p));
    lagfx_arm64_gpu_fault(p, "swap copy hard timeout");   /* no-op when already in FAULT (an exec timeout / device lost got there first) */
}
static lagfx_a64_status_t swap_poll(lagfx_protocol_t *p, mgr2_t *m, uint32_t wait_ms) {
    struct lagfx_vk_state *vk = vk_of(p);
    if (!m->sw_fence || !vk) return LAGFX_A64_DONE;
    if (m->sw_dead) return LAGFX_A64_FAILED;   /* faulted: stays parked, releases every hold (callers only hold on PENDING) */
    if (lagfx_a64_test_hook == 2) { lagfx_a64_test_hook = 0; return LAGFX_A64_PENDING; }
    lagfx_vk_wait_result_t r = lagfx_a64_test_hook == 13 ? LAGFX_VK_WAIT_TIMEOUT : fence_wait(vk, m->sw_fence, wait_ms);   /* 13: test, the swap fence never signals */
    if (r == LAGFX_VK_WAIT_OK) { swap_done(p, m, vk); return LAGFX_A64_DONE; }
    if (r == LAGFX_VK_WAIT_TIMEOUT) {
        const uint64_t lim = sw_hard_ms(p);
        if (lim && up_now_ns() - m->sw_t0 >= lim * 1000000ull) { swap_fault(p, m); return LAGFX_A64_FAILED; }
        return LAGFX_A64_PENDING;
    }
    return LAGFX_A64_FAILED;   /* FAILED: device lost; everything stays parked (leaked) */
}

/* A display command is about to reach the shell: write every owed mapped surface to the guest first (one copy per surface, however many execs drew into it).
 * Returns the number written now. An exec in flight is waited for (bounded, LAGFX_GPU_WAIT_MS); if the GPU is still not done the surfaces stay owed
 * (swap_deferred) and the next display command pays them: the command itself is still forwarded (the shell owns it), so a late frame shows one swap later. A swap copy
 * that times out is parked in the manager (sw_*) like a pending exec: nothing it touches is freed or reused until its fence signalled. */
static uint32_t display_swap_impl(lagfx_protocol_t *p, bool idle, uint32_t wait_ms) {
    mgr2_t *m = p ? p->a64_res : NULL;
    if (!m) return 0;
    ms_remap_scan(p, m);
    if (!mapped_wb_on_swap()) { bool any = false; for (uint32_t i = 0; i < m->nms && !any; i++) any = m->ms[i] && m->ms[i]->owed; if (!any) return 0; }   /* immediate mode owes nothing unless a write-back failed: then this pays the retry */
    if (!idle) MRUN(p).swap_events++;
    struct lagfx_vk_state *vk = vk_of(p);
    if (!vk || m->cur) { for (uint32_t i = 0; i < m->nms; i++) if (m->ms[i] && m->ms[i]->owed) MRUN(p).swap_deferred++; return 0; }
    if (m->pending || m->sw_fence) lagfx_a64_res_poll(p, wait_ms);   /* bounded (LAGFX_GPU_WAIT_MS); 0 would be a status poll only */
    uint32_t nowed = 0;
    for (uint32_t i = 0; i < m->nms; i++) if (m->ms[i] && m->ms[i]->owed) nowed++;
    if (!nowed) return 0;
    if (m->pending || m->sw_fence) { MRUN(p).swap_deferred += nowed; return 0; }
    VkCommandBuffer cb;
    if (!cb_begin(vk, &cb)) { MRUN(p).swap_deferred += nowed; return 0; }
    msurf_t *sel[MAX_MS];
    uint32_t ns = 0;
    m->epoch++;
    uint64_t gen = ++m->down_gen_seq;
    for (uint32_t i = 0; i < m->nms && ns < MAX_MS; i++) {
        msurf_t *ms = m->ms[i];
        if (!ms || !ms->owed) continue;
        if (ms_record_down(m, cb, ms, gen)) sel[ns++] = ms; else ms->owed = false;   /* nothing meaningful on the GPU: not owed */
    }
    barrier(cb);
    VkFence f = VK_NULL_HANDLE;
    bool sub = vkEndCommandBuffer(cb) == VK_SUCCESS && lagfx_a64_test_hook != 1 && submit_fence(vk, m, cb, &f);
    if (lagfx_a64_test_hook == 1) lagfx_a64_test_hook = 0;
    if (!sub) { for (uint32_t i = 0; i < ns; i++) { if (sel[i]->down_pending && sel[i]->down_gen == gen) MRUN(p).wb_down_pending_cleared_on_fail++; sel[i]->down_pending = false; ms_owe(p, sel[i]); } lagfx_vk_cmdbuf_free(vk, cb); MRUN(p).swap_deferred += ns; return 0; }
    memcpy(m->sw_sel, sel, ns * sizeof *sel);
    m->sw_n = ns, m->sw_cb = cb, m->sw_fence = f, m->sw_gen = gen, m->sw_t0 = up_now_ns(), m->sw_dead = false;
    uint64_t f0 = MRUN(p).swap_flushed;
    swap_poll(p, m, wait_ms);   /* done: paid now; timeout: stays parked (sw_fence set) and is finished by the next poll / swap */
    if (m->sw_fence) MRUN(p).swap_deferred += ns;
    return (uint32_t)(MRUN(p).swap_flushed - f0);
}

uint32_t lagfx_a64_res_display_swap(lagfx_protocol_t *p) { return display_swap_impl(p, false, (uint32_t)(wait_ns() / 1000000ull)); }

/* IDLE PRESENT (default ON for the ARM64 exec path, LAGFX_PRESENT_IDLE=0 turns it off). The =swap mode (and a write-back that failed in any mode) only OWES a rendered display surface
 * to the guest; the debt used to be paid only when the NEXT display command arrived, so the LAST frame before the guest went quiet (a static desktop, a long wait) stayed on the
 * GPU and the guest's pages kept the previous frame for good. Called from the shell's completion timer (lagfx_arm64_poll_completions, exec lock held): pays what is owed when no
 * exec is recording or in flight, never waits (0 ms: a copy that is not finished is parked and finished by a later call), and at most once per LAGFX_PRESENT_IDLE_MS (default 16).
 * Returns the number of surfaces written now. Counted in swap_idle_flushes. */
uint32_t lagfx_a64_res_present_idle(lagfx_protocol_t *p) {
    mgr2_t *m = p ? p->a64_res : NULL;
    if (!m) return 0;
    const char *off = getenv("LAGFX_PRESENT_IDLE");
    if (off && off[0] == '0' && !off[1]) return 0;
    if (!lagfx_a64_res_owed_or_parked(p)) return 0;
    if (m->cur) return 0;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    const char *ms_e = getenv("LAGFX_PRESENT_IDLE_MS"); long gap_ms = ms_e ? strtol(ms_e, NULL, 10) : 16;
    if (gap_ms < 1) gap_ms = 16;
    if (m->idle_last_ns && now - m->idle_last_ns < (uint64_t)gap_ms * 1000000ull) return 0;
    m->idle_last_ns = now;
    uint64_t f0 = MRUN(p).swap_flushed;
    if (m->sw_fence) { lagfx_a64_res_poll(p, 0); uint32_t k = (uint32_t)(MRUN(p).swap_flushed - f0); MRUN(p).swap_idle_flushes += k; return k; }   /* a parked copy: only look at its fence */
    if (m->pending) { lagfx_a64_res_poll(p, 0); return 0; }   /* an exec is in flight: its completion owes the surface, a later call pays */
    uint32_t n = display_swap_impl(p, true, 0);
    MRUN(p).swap_idle_flushes += n;
    return n;
}

/* true while a mapped surface is owed to the guest or a swap copy is parked: the shell's timer must keep calling lagfx_device_poll_completions() */
bool lagfx_a64_res_owed_or_parked(lagfx_protocol_t *p) {
    mgr2_t *m = p ? p->a64_res : NULL;
    if (!m) return false;
    if (m->sw_fence) return true;
    for (uint32_t i = 0; i < m->nms; i++) if (m->ms[i] && (m->ms[i]->owed || ms_remap_cand(m->ms[i]))) return true;
    return false;
}



uint32_t lagfx_a64_res_display_note(lagfx_protocol_t *p, uint64_t mapping) {
    mgr2_t *m = p ? p->a64_res : NULL;
    if (!m || mapping > 0xffffffffull) return 0;
    for (uint32_t i = m->nms; i-- > 0;) {
        const msurf_t *ms = m->ms[i];
        if (!ms || ms->mapping != (uint32_t)mapping) continue;
        uint32_t r = LAGFX_A64_DSP_RESOLVED;
        if (ms->host_valid) { r |= LAGFX_A64_DSP_GPU; if (!ms->guest_stale) r |= LAGFX_A64_DSP_WRITTEN; }
        return r;
    }
    return 0;
}

/* Diagnostics only (no side effects): size / fourcc / Metal format number / VkFormat number of the mirror surface a swap names. */
/* The task that created the mapped-texture object bound to display mapping `mapping` (the first, i.e. earliest allocated, object holding that surface). */
bool lagfx_a64_res_display_owner(lagfx_protocol_t *p, uint64_t mapping, uint32_t *task) {
    mgr2_t *m = p ? p->a64_res : NULL;
    if (!m || !task || mapping > 0xffffffffull) return false;
    for (uint32_t i = 0; i < m->n; i++) {
        const lagfx_a64_obj_t *o = m->objs[i];
        if (o && o->ms && o->ms->mapping == (uint32_t)mapping) { *task = o->task; return true; }
    }
    return false;
}

bool lagfx_a64_res_display_info(lagfx_protocol_t *p, uint64_t mapping, uint32_t *w, uint32_t *h, uint32_t *fourcc, uint32_t *mtl_format, int32_t *vk_format) {
    mgr2_t *m = p ? p->a64_res : NULL;
    if (!m || mapping > 0xffffffffull) return false;
    for (uint32_t i = m->nms; i-- > 0;) {
        const msurf_t *ms = m->ms[i];
        if (!ms || ms->mapping != (uint32_t)mapping) continue;
        if (w) *w = ms->w;
        if (h) *h = ms->h;
        if (fourcc) *fourcc = ms->fourcc;
        if (mtl_format) *mtl_format = ms->mtl_fmt;
        if (vk_format) *vk_format = (int32_t)ms->format;
        return true;
    }
    return false;
}

/* ---- render targets and readback ---- */

/* A surrogate-storage image (st_surr) was created with EXTENDED_USAGE: a view that does not say otherwise inherits the image's usage, including STORAGE, which its own format (BGRA8) cannot do. Every
 * non-storage view therefore states its usage explicitly. */
static void view_usage(const lagfx_a64_obj_t *o, VkImageViewCreateInfo *vi, VkImageViewUsageCreateInfo *u) {
    if (!o->st_surr) return;
    *u = (VkImageViewUsageCreateInfo){ .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, .usage = o->usage & ~VK_IMAGE_USAGE_STORAGE_BIT };
    vi->pNext = u;
}

static VkImageView tex_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, VkImageUsageFlags need) {
    if (!x || !o || o->kind != LAGFX_A64_TEXTURE || is_tex3d(o) || !(o->usage & need)) return VK_NULL_HANDLE;
    if (!o->view) {
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = o->format,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VkImageViewUsageCreateInfo vu; view_usage(o, &vi, &vu);
        if (vkCreateImageView(x->vk->device, &vi, NULL, &o->view) != VK_SUCCESS) { o->view = VK_NULL_HANDLE; return VK_NULL_HANDLE; }
    }
    return o->view;
}

bool lagfx_a64_res_is_3d(const lagfx_a64_obj_t *o) { return o && o->kind == LAGFX_A64_TEXTURE && is_tex3d(o); }
int lagfx_a64_res_view_numclass(const lagfx_a64_obj_t *o, VkImageView v) {
    if (!o || !o->ms || v == VK_NULL_HANDLE) return -1;
    if (o->ms->v53 && v == o->ms->v53) return fmt53_view_format() == VK_FORMAT_R32_UINT ? 1 : 0;
    if (o->format == VK_FORMAT_B8G8R8A8_UNORM && (v == o->view || v == o->sview)) return 0;
    return -1;
}
bool lagfx_a64_res_is_f53_mapped(const lagfx_a64_obj_t *o, uint32_t *mapping, uint32_t *w, uint32_t *h) {
    if (!o || o->mtl_format != 53u || !o->ms || o->ms->plane || o->ms->fourcc != LAGFX_FOURCC_BGRA) return false;
    if (mapping) *mapping = (uint32_t)o->ms->mapping; if (w) *w = o->ms->w; if (h) *h = o->ms->h;
    return true;
}

/* Sampled views. The image is created with the descriptor's real mip count and array length (create_image) and the guest's bytes of every level / slice are uploaded
 * (tex_record), so a sampled view covers the whole chain: levels [0, mips), and for a 2D_ARRAY view layers [0, layers). The view's level range is what bounds the sampler's LOD
 * (Vulkan clamps the LOD to the view's levels); the sampler's own min / max LOD (decoded from the guest's sampler) apply on top, and a sampler that is not mip mapped still reads
 * level 0 only (arm64_sampler.c: maxLod 0.25). Render-target / storage views stay level 0 / layer 0 (tex_view). A8Unorm (Metal format 1) reads as (0, 0, 0, a): a component swizzle. */
static VkImageView mk_sampled_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, VkImageView *slot, VkImageViewType type, uint32_t layers) {
    if (*slot) return *slot;
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = type, .format = o->format,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, o->mips ? o->mips : 1u, 0, layers } };
    if (o->mtl_format == 1u && !o->ms) vi.components = (VkComponentMapping){ VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R };
    VkImageViewUsageCreateInfo vu; view_usage(o, &vi, &vu);
    if (vkCreateImageView(x->vk->device, &vi, NULL, slot) != VK_SUCCESS) { *slot = VK_NULL_HANDLE; return VK_NULL_HANDLE; }
    return *slot;
}

VkImageView lagfx_a64_res_sample_view3d(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (!x || !o || o->kind != LAGFX_A64_TEXTURE || !is_tex3d(o) || o->ds_aspects || !(o->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return VK_NULL_HANDLE;
    return mk_sampled_view(x, o, &o->view3, VK_IMAGE_VIEW_TYPE_3D, 1u);
}

/* Level 0 / layer 0 sampled view (the render-target view; the A8Unorm component swizzle variant for format 1). */
static VkImageView base_sample_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (o && o->samples > 1u) return VK_NULL_HANDLE;   /* a multisampled image is no sampled 2D texture (texelFetch with a sample index is the only read; the translator does not emit it) (g7-msaa) */
    VkImageView v = tex_view(x, o, VK_IMAGE_USAGE_SAMPLED_BIT);
    if (!v || o->mtl_format != 1u || o->ms) return v;
    /* MTLPixelFormatA8Unorm (1) samples as (0, 0, 0, a) (Metal's documented read of an alpha-only format); the image is R8_UNORM, so the view moves red into alpha.
     * From Metal's documentation, not checked against a device. */
    if (!o->sview) {
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = o->format,
            .components = { VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R }, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VkImageViewUsageCreateInfo vu; view_usage(o, &vi, &vu);
        if (vkCreateImageView(x->vk->device, &vi, NULL, &o->sview) != VK_SUCCESS) { o->sview = VK_NULL_HANDLE; return v; }
    }
    return o->sview;
}

/* the Metal-53 raw-half sampled view (see lagfx_fmt53_rawhalf); NULL = not applicable (the caller takes the ordinary view) */
int lagfx_a64_test_fmt53_view_fail;   /* test only: one-shot, the next fmt 53 vkCreateImageView answers VK_ERROR_OUT_OF_HOST_MEMORY */
static VkImageView fmt53_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (!o || !o->ms || !o->ms->m16 || o->mtl_format != 53u || fmt53_view_format() == VK_FORMAT_UNDEFINED || o->ms->plane || o->ms->fourcc != LAGFX_FOURCC_BGRA) return VK_NULL_HANDLE;
    msurf_t *ms = o->ms;
    if (!ms->v53) {
        VkImageViewUsageCreateInfo vu = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, .usage = VK_IMAGE_USAGE_SAMPLED_BIT };
        const bool r32 = fmt53_view_format() == VK_FORMAT_R32_UINT;   /* LAGFX_FMT53_UINTVIEW=1 or auto */
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .pNext = &vu, .image = ms->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt53_view_format(),
            .components = { VK_COMPONENT_SWIZZLE_R, r32 ? VK_COMPONENT_SWIZZLE_IDENTITY : VK_COMPONENT_SWIZZLE_ZERO, r32 ? VK_COMPONENT_SWIZZLE_IDENTITY : VK_COMPONENT_SWIZZLE_ZERO, r32 ? VK_COMPONENT_SWIZZLE_IDENTITY : VK_COMPONENT_SWIZZLE_ZERO }, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VkResult vr = VK_SUCCESS;
        if (lagfx_a64_test_fmt53_view_fail) { lagfx_a64_test_fmt53_view_fail = 0; vr = VK_ERROR_OUT_OF_HOST_MEMORY; }
        else vr = vkCreateImageView(x->vk->device, &vi, NULL, &ms->v53);
        if (vr != VK_SUCCESS) { ms->v53 = VK_NULL_HANDLE; x->p->diag2.exec.cmp.f53_view_fail++; LAGFX_WARN("g7-fmt53: mapping %u surface %ux%u: vkCreateImageView(%s) failed (VkResult %d)", (unsigned)ms->mapping, ms->w, ms->h, r32 ? "R32_UINT" : "R16G16_SFLOAT", (int)vr); return VK_NULL_HANDLE; }
        x->p->diag2.exec.cmp.f53_views++;
        if (r32) LAGFX_WARN("g7-fmt53: mapping %u surface %ux%u BGRA8 gets an R32_UINT sampled view for its Metal-53 description (texel = 32-bit word A<<24|R<<16|G<<8|B as an unsigned integer; for texture2d<uint> kernels); default OFF, LAGFX_FMT53_UINTVIEW=1", (unsigned)ms->mapping, ms->w, ms->h);
        else LAGFX_WARN("g7-fmt53: mapping %u surface %ux%u BGRA8 gets an R16G16_SFLOAT sampled view (swizzle R,0,0,0) for its Metal-53 description: the low 16 bits of each texel as a half (Apple A17 Pro P1, 5 texels), default OFF, LAGFX_FMT53_RAWHALF=1", (unsigned)ms->mapping, ms->w, ms->h);
    }
    return ms->v53;
}

static VkImageView sample_view_impl(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, bool use53) {
    if (use53) { VkImageView f = fmt53_view(x, o); if (f) { o->life.rd_n++, o->life.rd_exec = x->gen; return f; } }
    if (lagfx_fmt53_uintview() && o && o->ms && o->mtl_format == 53u && !o->ms->plane && o->ms->fourcc == LAGFX_FOURCC_BGRA && !o->ms->v53) {
        /* the integer view was asked for (LAGFX_FMT53_UINTVIEW=1) and this Metal-53 surface cannot get one (image not MUTABLE_FORMAT-capable, view refused, or a p541 / multi-sample / depth surface):
         * NOT bound with the ordinary BGRA8 UNORM view -- an integer shader through a float view is VUID-vkCmdDispatch-format-07753. The caller sees NULL and skips the dispatch (counted as skip_tex). */
        x->p->diag2.exec.cmp.f53_refused++;
        static bool once; if (!once) { once = true; LAGFX_WARN("g7-fmt53: mapping %u surface %ux%u BGRA8: R32_UINT view NOT available (m16=%d); the Metal-53 binding is refused instead of falling back to the BGRA8 UNORM view", (unsigned)o->ms->mapping, o->ms->w, o->ms->h, (int)o->ms->m16); }
        return VK_NULL_HANDLE;
    }
    RH_EV("sample", o, "rd_n=%llu", (unsigned long long)(o->life.rd_n + 1u));
    o->life.rd_n++, o->life.rd_exec = x->gen; if (!o->life.wr_n && !o->life.up_n && !(o->ms && o->host_valid)) o->life.sampled_before_written = true;
    VkImageView v = base_sample_view(x, o);
    if (!v) return v;
    if (o->mips > 1u && !o->ms) {   /* the whole chain of layer 0; the level-0-only view is the counted fallback (lagfx_a64_res_sample_view_for reports it) */
        VkImageView m = mk_sampled_view(x, o, &o->mview, VK_IMAGE_VIEW_TYPE_2D, 1u);
        if (m) return m;
    }
    return v;
}
/* class-less callers: forced / off modes exactly as before; in auto the class is unknown here, so the safe ordinary view (never the integer one) -- the class-aware callers use lagfx_a64_res_sample_view_for_class */
VkImageView lagfx_a64_res_sample_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) { return sample_view_impl(x, o, !lagfx_fmt53_auto()); }

VkImageView lagfx_a64_res_sample_view_for(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, bool dim3, bool arr, bool base_only, uint32_t *flags) {
    uint32_t f = 0;
    VkImageView v = VK_NULL_HANDLE;
    if (x && o && o->kind == LAGFX_A64_TEXTURE && !o->ds_aspects) {
        if (dim3 && !arr) {
            v = lagfx_a64_res_sample_view3d(x, o);
            if (v && o->mips > 1u) f |= LAGFX_A64_SV_MIP_VIEW;
        } else if (arr && !dim3) {   /* texture2d_array: a texture without layers (type 2) is a one-layer array */
            if (!is_tex3d(o) && (o->usage & VK_IMAGE_USAGE_SAMPLED_BIT) && !o->ms && o->samples <= 1u) {   /* g7-msaa: never an array view of a multisampled image */
                v = mk_sampled_view(x, o, &o->aview, VK_IMAGE_VIEW_TYPE_2D_ARRAY, o->layers ? o->layers : 1u);
                if (v) f |= LAGFX_A64_SV_ARRAY_VIEW | (o->mips > 1u ? LAGFX_A64_SV_MIP_VIEW : 0u);
            }
        } else if (!dim3 && base_only) {   /* a sampler of the draw uses unnormalized coordinates: Vulkan wants a view of ONE level and ONE layer for it (counted) */
            v = base_sample_view(x, o);
            if (v && o->mips > 1u) f |= LAGFX_A64_SV_MIPS_DROPPED;
            if (v && o->layers > 1u) f |= LAGFX_A64_SV_LAYERS_DROPPED;
        } else if (!dim3) {
            v = lagfx_a64_res_sample_view(x, o);
            if (v && o->mips > 1u) f |= (o->mview && v == o->mview) ? LAGFX_A64_SV_MIP_VIEW : LAGFX_A64_SV_MIPS_DROPPED;
            if (v && o->layers > 1u) f |= LAGFX_A64_SV_LAYERS_DROPPED;
        }
    }
    if (flags) *flags = f;
    return v;
}

/* LAGFX_FMT53_UINTVIEW=auto: the view of a Metal-53 BGRA8 mapped surface chosen by the numeric class of the shader's image (OpTypeImage Sampled Type: 0 float, 1 uint, 2 sint, LAGFX_A64_CLS_UNKNOWN = not known).
 *   uint -> the R32_UINT view; float -> the ordinary BGRA8 UNORM view; sint, unknown class, uint with an unnormalized-coordinate sampler, no mutable-format image, view creation failed -> NULL = this dispatch / draw is
 *   REFUSED by the caller (counted per reason, the first 8 logged; no other view, no conversion). Anything that is not such a surface, and every mode but auto (1 forced, 0 / unset off), is lagfx_a64_res_sample_view_for unchanged. */
static const char *const f53_why_name[LAGFX_F53_WHY_COUNT] = { "ok", "sint", "class_unknown", "unnorm_uint", "m16_off", "view_create_failed" };
VkImageView lagfx_a64_res_sample_view_for_class(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, bool dim3, bool arr, bool base_only, uint8_t img_class, uint32_t *flags, lagfx_f53_site_t site) {
    if (!lagfx_fmt53_auto() || !x || !o || o->kind != LAGFX_A64_TEXTURE || o->ds_aspects || dim3 || arr || !lagfx_a64_res_is_f53_mapped(o, NULL, NULL, NULL))
        return lagfx_a64_res_sample_view_for(x, o, dim3, arr, base_only, flags);
    VkImageView v = VK_NULL_HANDLE;
    lagfx_f53_why_t why = LAGFX_F53_OK;
    if (img_class == 0u) {   /* float: the ordinary BGRA8 UNORM view (class-less sample_view does not take the integer one in auto) */
        v = lagfx_a64_res_sample_view_for(x, o, dim3, arr, base_only, flags);
        if (v) x->p->diag2.exec.cmp.f53_auto_float++;
    } else if (img_class == 1u) {
        if (flags) *flags = 0;
        if (base_only) why = LAGFX_F53_UNNORM_UINT;   /* an unnormalized-coordinate sampler is only combined with the base (UNORM) view */
        else if (!o->ms->m16) why = LAGFX_F53_M16_OFF;
        else { v = fmt53_view(x, o); if (v) o->life.rd_n++, o->life.rd_exec = x->gen, x->p->diag2.exec.cmp.f53_auto_uint++; else why = LAGFX_F53_VIEW_FAILED; }
    } else {
        if (flags) *flags = 0;
        why = img_class == 2u ? LAGFX_F53_SINT : LAGFX_F53_CLASS_UNKNOWN;
    }
    if (why != LAGFX_F53_OK) {
        static const char *const sn[3] = { "compute", "draw", "tile" };
        x->p->diag2.exec.cmp.f53_auto_refuse[why]++;
        x->p->diag2.exec.cmp.f53_auto_site[(unsigned)site < 3u ? site : 0]++;
        static _Atomic uint32_t logged;
        if (atomic_fetch_add(&logged, 1u) < 8u)
            LAGFX_WARN("g7-fmt53-auto: %s: mapping %u %ux%u: shader image class %s, reason %s: this %s is refused (no other view, no conversion; LAGFX_FMT53_UINTVIEW=auto)",
                       sn[(unsigned)site < 3u ? site : 0], (unsigned)o->ms->mapping, o->ms->w, o->ms->h, img_class == 0u ? "float" : img_class == 1u ? "uint" : img_class == 2u ? "sint" : "unknown", f53_why_name[why],
                       site == LAGFX_F53_SITE_COMPUTE ? "dispatch" : site == LAGFX_F53_SITE_DRAW ? "draw" : "tile dispatch");
        return VK_NULL_HANDLE;
    }
    return v;
}
/* the tile path: no dimension / array / unnormalized-sampler distinctions; forced / off modes and every other surface keep the class-less call */
VkImageView lagfx_a64_res_sample_view_cls(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint8_t img_class, lagfx_f53_site_t site) {
    if (!lagfx_fmt53_auto() || !x || !o || o->kind != LAGFX_A64_TEXTURE || o->ds_aspects || !lagfx_a64_res_is_f53_mapped(o, NULL, NULL, NULL)) return lagfx_a64_res_sample_view(x, o);
    return lagfx_a64_res_sample_view_for_class(x, o, false, false, false, img_class, NULL, site);
}

/* A caller-owned sampled view over a SUB-RANGE of a mirrored texture (a Metal texture view: newTextureView(pixelFormat, textureType, levels, slices)). Aliases the parent's image: later writes to the
 * parent (upload, blit, render) are what the view reads, and destroying the view leaves the parent untouched. Not cached in the object and not used by any guest path yet (the texture-view
 * object types 7 / 8 / 0x1b are not decoded); `why` (may be NULL) names the refusal. Same-format views only. */
VkImageView lagfx_a64_res_make_sub_view(struct lagfx_vk_state *vk, const lagfx_a64_obj_t *o, VkImageViewType type, const lagfx_a64_view_range_t *r, const char **why) {
    const char *w = NULL;
    VkImageView v = VK_NULL_HANDLE;
    uint32_t mips = o ? (o->mips ? o->mips : 1u) : 0u, layers = o ? (o->layers ? o->layers : 1u) : 0u;
    if (!vk || !o || !r) w = "null argument";
    else if (o->kind != LAGFX_A64_TEXTURE || !o->img) w = "not a mirrored texture";
    else if (is_tex3d(o) || o->ds_aspects || o->ms || o->samples > 1u || o->samples_req > 1u) w = "3D, depth/stencil or multisampled texture";
    else if (!(o->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) w = "no sampled usage";
    else if (type != VK_IMAGE_VIEW_TYPE_2D && type != VK_IMAGE_VIEW_TYPE_2D_ARRAY) w = "view type";
    else if (!r->levels || !r->layers) w = "empty range";
    else if (r->base_mip >= mips || r->levels > mips - r->base_mip) w = "mip range out of the texture";
    else if (r->base_layer >= layers || r->layers > layers - r->base_layer) w = "layer range out of the texture";
    else if (type == VK_IMAGE_VIEW_TYPE_2D && r->layers != 1u) w = "2D view with more than one layer";
    else {
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = type, .format = o->format,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, r->base_mip, r->levels, r->base_layer, r->layers } };
        if (o->mtl_format == 1u) vi.components = (VkComponentMapping){ VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R };
        VkImageViewUsageCreateInfo vu; view_usage(o, &vi, &vu);
        if (vkCreateImageView(vk->device, &vi, NULL, &v) != VK_SUCCESS) v = VK_NULL_HANDLE, w = "vkCreateImageView failed";
    }
    if (why) *why = w;
    return v;
}
void lagfx_a64_res_free_sub_view(struct lagfx_vk_state *vk, VkImageView v) { if (vk && v) vkDestroyImageView(vk->device, v, NULL); }

/* The same whole-image view, for a storage-image (shader write) descriptor: needs the image created with STORAGE usage (formats without storage support get none). */
VkImageView lagfx_a64_res_storage_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (x && o && o->ms) ms_mark_all(o->ms, WBD_W_STORAGE);   /* a shader may write anywhere: asked for = written (also when only read; conservative) */
    if (!x || !o || !o->st_surr) return tex_view(x, o, VK_IMAGE_USAGE_STORAGE_BIT);
    /* BGRA8 image, RGBA8 STORAGE-only view of the same bytes: shaders that use it are rewritten with lagfx_spv_swizzle_storage_rb so the stored bytes are BGRA-ordered */
    if (o->kind != LAGFX_A64_TEXTURE || is_tex3d(o) || !(o->usage & VK_IMAGE_USAGE_STORAGE_BIT)) return VK_NULL_HANDLE;
    if (!o->stview) {
        VkImageViewUsageCreateInfo vu = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, .usage = VK_IMAGE_USAGE_STORAGE_BIT };
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .pNext = &vu, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        if (vkCreateImageView(x->vk->device, &vi, NULL, &o->stview) != VK_SUCCESS) { o->stview = VK_NULL_HANDLE; return VK_NULL_HANDLE; }
    }
    return o->stview;
}

/* ---- RGBA32Uint (Metal 123, INFER) ShaderWrite view of a BGRA8 mapped surface ----
 * Y700 log: a type-11 description 960x2160 mtl_format 123 over a 3840x2160 BGRA surface (row 16384 = 15360 valid + 1024 padding): one 16-byte texel = four BGRA pixels = 16 consecutive bytes of one tight
 * row (INFER: Metal's texture view of the IOSurface reinterprets the bytes row by row; the guest's row padding is not part of a texel). Vulkan cannot alias that: a B8G8R8A8 image is not view-compatible
 * with R32G32B32A32_UINT (32 vs 128 bit texel class, no MUTABLE_FORMAT pair), vkCmdCopyImage between them is invalid, and the translated kernels use a 2D storage IMAGE (not a texel buffer / SSBO), so a
 * texel-buffer or byte-addressed alias would need a different shader. The surface image therefore stays the one truth (render passes, sampling, guest write-back keep working on it, row stride / padding are
 * the write-back's business as before) and the kernel gets a real R32G32B32A32_UINT image of the DESCRIPTION's extent which is filled from the surface image before the dispatch and copied back after it
 * through a tight scratch buffer (vkCmdCopyImageToBuffer is bytes-in-memory-order: B G R A of pixel 4x .. 4x+3 = the little-endian uint4 of texel x). Cost per dispatch: 2 x (image -> buffer -> image) of the
 * whole surface. Not verified against Metal (no oracle): the byte order and the 4:1 mapping are INFER. */
enum { MV_NONE = 0, MV_OK, MV_BAD_CLASS, MV_BAD_FORMAT, MV_BAD_GEOMETRY, MV_BAD_DEVICE };
int lagfx_a64_res_mapped_view_kind(const lagfx_a64_obj_t *o, uint8_t img_class) {
    if (!o || !o->ms || !o->mdesc_w || !o->mdesc_h || (o->mdesc_w == o->width && o->mdesc_h == o->height)) return MV_NONE;
    const msurf_t *ms = o->ms;
    if (o->mtl_format != 123u) return MV_BAD_GEOMETRY;
    if (ms->plane || ms->fourcc != LAGFX_FOURCC_BGRA || ms->format != VK_FORMAT_B8G8R8A8_UNORM || ms->bpp != 4u) return MV_BAD_FORMAT;
    if ((uint64_t)o->mdesc_w * 4u != ms->w || o->mdesc_h != ms->h) return MV_BAD_GEOMETRY;
    if (img_class != 1u) return MV_BAD_CLASS;   /* a texture2d<uint> kernel only: a float / int kernel on RGBA32Uint is not a Metal pairing */
    return MV_OK;
}
static bool mv_device_ok(struct lagfx_vk_state *vk, uint32_t w, uint32_t h) {
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(vk->phys_device, VK_FORMAT_R32G32B32A32_UINT, &fp);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((fp.optimalTilingFeatures & need) != need) return false;
    VkImageFormatProperties ip;
    if (vkGetPhysicalDeviceImageFormatProperties(vk->phys_device, VK_FORMAT_R32G32B32A32_UINT, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 0, &ip) != VK_SUCCESS) return false;
    return w <= ip.maxExtent.width && h <= ip.maxExtent.height && (uint64_t)w * h * 16u <= ip.maxResourceSize;
}
/* The storage view for a binding of kind MV_OK; marks the surface written (as lagfx_a64_res_storage_view). NULL = refused (counted by the caller). */
VkImageView lagfx_a64_res_mapped_view(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (!x || !o || !o->ms) return VK_NULL_HANDLE;
    msurf_t *ms = o->ms; struct lagfx_vk_state *vk = x->vk;
    if (ms->vbad) return VK_NULL_HANDLE;
    if (!ms->vview) {
        const uint32_t w = ms->w / 4u, h = ms->h;
        if (!mv_device_ok(vk, w, h)) { ms->vbad = true; return VK_NULL_HANDLE; }
        VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R32G32B32A32_UINT, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
        VkImage im = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; VkImageView vw = VK_NULL_HANDLE; VkBuffer sb = VK_NULL_HANDLE; VkDeviceMemory sm = VK_NULL_HANDLE; uint8_t *smap = NULL;
        if (vkCreateImage(vk->device, &ci, NULL, &im) != VK_SUCCESS) goto fail;
        VkMemoryRequirements rq; vkGetImageMemoryRequirements(vk->device, im, &rq);
        uint32_t mt = mem_type(vk, rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (mt == UINT32_MAX) mt = mem_type(vk, rq.memoryTypeBits, 0);
        VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size, .memoryTypeIndex = mt };
        if (mt == UINT32_MAX || vkAllocateMemory(vk->device, &ai, NULL, &mem) != VK_SUCCESS) { mem = VK_NULL_HANDLE; goto fail; }
        if (vkBindImageMemory(vk->device, im, mem, 0) != VK_SUCCESS) goto fail;
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R32G32B32A32_UINT, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        if (vkCreateImageView(vk->device, &vi, NULL, &vw) != VK_SUCCESS) { vw = VK_NULL_HANDLE; goto fail; }
        if (!make_buf(vk, (VkDeviceSize)ms->w * ms->h * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &sb, &sm, &smap)) goto fail;
        ms->vimg = im, ms->vimg_mem = mem, ms->vview = vw, ms->vbuf = sb, ms->vbuf_mem = sm, ms->vbuf_map = smap;
        x->p->diag2.exec.cmp.mv_created++;
        LAGFX_WARN("g7-mapped-view: mapping %u surface %ux%u BGRA8 gets a %ux%u R32G32B32A32_UINT view image (16-byte texel = 4 pixels; image <-> surface through a %llu byte scratch buffer, copied in before and out after every dispatch); ASSUMED byte mapping, not verified against Metal",
                   ms->mapping, ms->w, ms->h, w, h, (unsigned long long)ms->w * ms->h * 4u);
        goto ok;
fail:
        if (vw) vkDestroyImageView(vk->device, vw, NULL);
        if (im) vkDestroyImage(vk->device, im, NULL);
        if (mem) vkFreeMemory(vk->device, mem, NULL);
        free_buf(vk, sb, sm);
        ms->vbad = true;
        return VK_NULL_HANDLE;
    }
ok:
    ms_mark_all(ms, WBD_W_STORAGE);
    return ms->vview;
}
static void mv_barrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkPipelineStageFlags dst, VkImage vimg, bool discard_vimg) {
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    VkImageMemoryBarrier ib = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = vimg, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, src, dst, 0, 1, &mb, 0, NULL, discard_vimg ? 1u : 0u, discard_vimg ? &ib : NULL);
}
/* before the dispatch: surface image -> scratch -> view image (the view image's old contents are discarded: every texel is overwritten) */
void lagfx_a64_res_mapped_view_pre(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    msurf_t *ms = o->ms; VkCommandBuffer cb = lagfx_a64_res_cmdbuf(x);
    VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { ms->w, ms->h, 1 } };
    mv_barrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, ms->vimg, true);
    vkCmdCopyImageToBuffer(cb, ms->img, VK_IMAGE_LAYOUT_GENERAL, ms->vbuf, 1, &r);
    mv_barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, ms->vimg, false);
    r.imageExtent = (VkExtent3D){ ms->w / 4u, ms->h, 1 };
    vkCmdCopyBufferToImage(cb, ms->vbuf, ms->vimg, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    mv_barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, ms->vimg, false);
    x->p->diag2.exec.cmp.mv_copy_in++;
}
/* after the dispatch: view image -> scratch -> surface image */
void lagfx_a64_res_mapped_view_post(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    msurf_t *ms = o->ms; VkCommandBuffer cb = lagfx_a64_res_cmdbuf(x);
    VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { ms->w / 4u, ms->h, 1 } };
    mv_barrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, ms->vimg, false);
    vkCmdCopyImageToBuffer(cb, ms->vimg, VK_IMAGE_LAYOUT_GENERAL, ms->vbuf, 1, &r);
    mv_barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, ms->vimg, false);
    r.imageExtent = (VkExtent3D){ ms->w, ms->h, 1 };
    vkCmdCopyBufferToImage(cb, ms->vbuf, ms->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    mv_barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, ms->vimg, false);
    x->p->diag2.exec.cmp.mv_copy_out++;
}

/* TEST ACCESSOR (read only): the scratch buffer of a mapped 123 view. After lagfx_a64_res_mapped_view_post it holds the RAW bits of the R32G32B32A32_UINT image (copy image -> buffer = ledger T2; the image itself is T1 by definition of the copy). NULL when the object has no view. */
const uint8_t *lagfx_a64_res_mapped_scratch_for_test(const lagfx_a64_obj_t *o, size_t *n) {
    if (n) *n = 0;
    if (!o || !o->ms || !o->ms->vbuf_map) return NULL;
    if (n) *n = (size_t)o->ms->w * o->ms->h * 4u;
    return o->ms->vbuf_map;
}
/* TEST HOOK: optional usage bits removed from textures created while it is non-zero (simulates a device / format that refuses them). Always 0 in production. */
VkImageUsageFlags lagfx_a64_test_drop_usage = 0;
int lagfx_a64_test_img_fail_stage = 0;

/* Layout of ONE colour target while it is an attachment. Dynamic backend: unchanged (RENDERING_LOCAL_READ). Legacy backend: GENERAL ONLY for a 1x target whose image really carries
 * INPUT_ATTACHMENT usage (the usage is optional at create_image and may have been dropped), COLOR_ATTACHMENT_OPTIMAL otherwise - a fetch slot without the usage would be invalid. */
VkImageLayout lagfx_a64_res_target_layout(const lagfx_a64_rexec_t *x, const lagfx_a64_obj_t *o) {
    if (lagfx_vk_render_backend(x->vk) == LAGFX_RENDER_DYNAMIC) return lagfx_vk_fetch_layout(x->vk);
    return lagfx_a64_res_target_fetch(x, o) ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}
bool lagfx_a64_res_target_fetch(const lagfx_a64_rexec_t *x, const lagfx_a64_obj_t *o) {
    return x && o && lagfx_vk_fetch_capable(x->vk) && (o->usage & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT) && (o->samples <= 1u || lagfx_vk_fetch_ms_capable(x->vk));
}

bool lagfx_a64_res_target_begin(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, VkImageView *view, uint32_t *w, uint32_t *h) {
    if (!x || !o || o->kind != LAGFX_A64_TEXTURE || is_tex3d(o) || !(o->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) return false;
    if (o->linear && !lin_pull_x(x, o)) return false;   /* Load / blend reads the buffer's bytes: counted linear_unsupported when the backing buffer is unusable */
    if (o->ms && o->ms->plane == MS_PLANE_RGB541) p541_note_write(x->p, o->ms, x->gen, "colour attachment");
    RH_EV("att", o, "via=target_begin wr_n=%llu", (unsigned long long)(o->life.wr_n + 1u));
    o->life.wr_n++, o->life.wr_exec = x->gen, o->gw_n++;
    if (!o->view) {
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = o->format,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        VkImageViewUsageCreateInfo vu; view_usage(o, &vi, &vu);
        if (vkCreateImageView(x->vk->device, &vi, NULL, &o->view) != VK_SUCCESS) { o->view = VK_NULL_HANDLE; return false; }
    }
    const bool fetch = lagfx_vk_fetch_capable(x->vk) && (o->usage & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);   /* the fragment shader may read it as an input attachment: order that stage / access too (dynamic path as well) */
    VkImageMemoryBarrier ib = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | (fetch ? VK_ACCESS_INPUT_ATTACHMENT_READ_BIT : 0u),
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = lagfx_a64_res_target_layout(x, o), /* RENDERING_LOCAL_READ (dynamic) / GENERAL (legacy, input-attachment usage only) */
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = o->img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS } };
    vkCmdPipelineBarrier(x->cb, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | (fetch ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : 0u), 0, 0, NULL, 0, NULL, 1, &ib);
    if (o->ms && x->tb_mode != 1) ms_mark_all(o->ms, x->tb_mode == 2 ? WBD_W_LOADOP : WBD_W_TARGET);   /* a bounded colour attachment (load action Load) is marked row by row by its draws (lagfx_a64_res_rows_note) */
    *view = o->view, *w = o->width, *h = o->height;
    return true;
}

bool lagfx_a64_res_target_level(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, uint32_t level, uint32_t slice, VkImageView *view, uint32_t *w, uint32_t *h) {
    if (!level && !slice) return true;
    if (!x || !o || o->kind != LAGFX_A64_TEXTURE || is_tex3d(o) || o->ms || o->samples > 1u || o->samples_req > 1u || level >= o->mips || slice >= o->layers) return false;
    unsigned i = 0;
    for (; i < 4u && o->rview[i].v; i++) if (o->rview[i].level == level && o->rview[i].slice == slice) break;
    if (i == 4u) return false;
    if (!o->rview[i].v) {
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = o->format,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, level, 1, slice, 1 } };
        VkImageViewUsageCreateInfo vu; view_usage(o, &vi, &vu);
        if (vkCreateImageView(x->vk->device, &vi, NULL, &o->rview[i].v) != VK_SUCCESS) { o->rview[i].v = VK_NULL_HANDLE; return false; }
        o->rview[i].level = (uint16_t)level, o->rview[i].slice = (uint16_t)slice;
    }
    *view = o->rview[i].v, *w = o->width >> level ? o->width >> level : 1u, *h = o->height >> level ? o->height >> level : 1u;
    return true;
}

/* a pass that targeted this object was refused after target_begin: remember it so a later write-back of the same exec is counted (diagnostics only) */
void lagfx_a64_res_note_pass_refused(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) { if (x && o && o->ms) o->ms->refused_gen = x->gen; }
void lagfx_a64_res_target_end(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (!x || !o) return;
    VkImageMemoryBarrier ib = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .oldLayout = lagfx_a64_res_target_layout(x, o), .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = o->img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS } };
    vkCmdPipelineBarrier(x->cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
    if (o->linear) lin_push_x(x, o);   /* the render result goes back into the buffer */
}

/* Depth / stencil attachment of a mirrored texture. The image stays in GENERAL (a layout dynamic rendering accepts for these attachments), so begin / end only
 * order the accesses. The view covers every aspect of the format. */
bool lagfx_a64_res_ds_begin(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o, VkImageView *view, uint32_t *w, uint32_t *h) {
    if (!x || !o || o->kind != LAGFX_A64_TEXTURE || !o->ds_aspects || !(o->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) return false;
    if (!o->view) {
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = o->format,
            .subresourceRange = { ds_aspect_mask(o), 0, 1, 0, 1 } };
        if (vkCreateImageView(x->vk->device, &vi, NULL, &o->view) != VK_SUCCESS) { o->view = VK_NULL_HANDLE; return false; }
    }
    VkImageMemoryBarrier ib = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = o->img, .subresourceRange = { ds_aspect_mask(o), 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(x->cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
    *view = o->view, *w = o->width, *h = o->height;
    return true;
}

void lagfx_a64_res_ds_end(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (!x || !o || !o->ds_aspects) return;
    VkImageMemoryBarrier ib = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = o->img, .subresourceRange = { ds_aspect_mask(o), 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(x->cb, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
}

static bool readback_obj(lagfx_protocol_t *p, mgr2_t *m, lagfx_a64_obj_t *o, void *dst, size_t dst_size, uint32_t *w, uint32_t *h);
bool lagfx_a64_res_readback(lagfx_protocol_t *p, uint32_t task, uint32_t ref, void *dst, size_t dst_size, uint32_t *w, uint32_t *h) {
    mgr2_t *m = p ? p->a64_res : NULL;
    return readback_obj(p, m, m ? obj_find(m, task, ref) : NULL, dst, dst_size, w, h);
}
static bool readback_obj(lagfx_protocol_t *p, mgr2_t *m, lagfx_a64_obj_t *o, void *dst, size_t dst_size, uint32_t *w, uint32_t *h) {
    struct lagfx_vk_state *vk = vk_of(p);
    if (!vk || !o || o->kind != LAGFX_A64_TEXTURE || is_tex3d(o) || o->ds_aspects || o->samples_req > 1u || BUSY(m)) return false;
    if (o_compressed(o)) { txf_note(m, LAGFX_A64_TXF_READBACK_COMPRESSED); return false; }
    size_t need = (size_t)o->width * o->height * o->bpp;
    if (!dst || dst_size < need) return false;
    VkBuffer b; VkDeviceMemory bm; uint8_t *mp;
    if (!make_buf(vk, need, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b, &bm, &mp)) return false;
    VkCommandBuffer cb;
    bool ok = cb_begin(vk, &cb);
    if (ok) {
        VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { o->width, o->height, 1 } };
        lagfx_translate_blit_cmd_buffer_image(cb, b, o->img, &r, false);
        host_barrier(m, cb);
        barrier(cb);
        ok = vkEndCommandBuffer(cb) == VK_SUCCESS && submit_wait(vk, m, &cb) == LAGFX_A64_DONE;
        if (cb) lagfx_vk_cmdbuf_free(vk, cb);
    }
    if (ok) { memcpy(dst, mp, need); if (w) *w = o->width; if (h) *h = o->height; free_buf(vk, b, bm); }
    return ok;   /* on a timeout the staging buffer is leaked: the copy may still run */
}

bool lagfx_a64_res_readback_ds(lagfx_protocol_t *p, uint32_t task, uint32_t ref, uint32_t aspect, void *dst, size_t dst_size, uint32_t *w, uint32_t *h) {
    mgr2_t *m = p ? p->a64_res : NULL;
    struct lagfx_vk_state *vk = vk_of(p);
    lagfx_a64_obj_t *o = m ? obj_find(m, task, ref) : NULL;
    if (!vk || !o || o->kind != LAGFX_A64_TEXTURE || !o->ds_aspects || !(o->ds_aspects & aspect) || (aspect != 1u && aspect != 2u) || o->samples_req > 1u || BUSY(m)) return false;
    if (aspect == 1u && o->format != VK_FORMAT_D32_SFLOAT && o->format != VK_FORMAT_D32_SFLOAT_S8_UINT) return false;
    const size_t need = (size_t)o->width * o->height * (aspect == 1u ? 4u : 1u);
    if (!dst || dst_size < need) return false;
    VkBuffer b; VkDeviceMemory bm; uint8_t *mp;
    if (!make_buf(vk, need, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &b, &bm, &mp)) return false;
    VkCommandBuffer cb;
    bool ok = cb_begin(vk, &cb);
    if (ok) {
        VkBufferImageCopy r = { .imageSubresource = { aspect == 1u ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 }, .imageExtent = { o->width, o->height, 1 } };
        lagfx_translate_blit_cmd_buffer_image(cb, b, o->img, &r, false);
        host_barrier(m, cb);
        barrier(cb);
        ok = vkEndCommandBuffer(cb) == VK_SUCCESS && submit_wait(vk, m, &cb) == LAGFX_A64_DONE;
        if (cb) lagfx_vk_cmdbuf_free(vk, cb);
    }
    if (ok) { memcpy(dst, mp, need); if (w) *w = o->width; if (h) *h = o->height; free_buf(vk, b, bm); }
    return ok;
}

/* ---- explicit resource commands (Henge pvg_metal.m synchronize: / invalidate:) ---- */


/* 0x25 (arm64: remove ref from the task's object set): forget the mirror so a reused ref is rebuilt from its new table entry. */
/* test hook: run the flush a finished exec would (retries parked objects) */
void lagfx_a64_res_test_flush(lagfx_protocol_t *p) { mgr2_t *m = p ? p->a64_res : NULL; if (m) dead_flush(m, vk_of(p)); }
/* LAGFX_ARM64_MAPPED_RELEASE=1 only (read here, at the call): queue the mapper op-2 event of `mapping`. Callable from any thread, takes neither the exec lock nor the shell's lock (a spin flag around a 64-entry queue).
 * Returns 1 queued, 0 ignored (switch off: nothing at all changes), -1 queue full (counted in rel_overflow; that event is lost) or bad argument. */
int lagfx_a64_res_mapping_released(lagfx_protocol_t *p, uint32_t mapping) {
    if (!p) return -1;
    const char *e = getenv("LAGFX_ARM64_MAPPED_RELEASE");
    if (!(e && e[0] == '1' && e[1] == 0)) return 0;
    int r = 1;
    while (atomic_flag_test_and_set_explicit(&p->rel_lock, memory_order_acquire)) {}
    p->rel_in++;
    if (p->rel_n < sizeof p->rel_q / sizeof p->rel_q[0]) p->rel_q[p->rel_n++] = mapping, atomic_store_explicit(&p->rel_pending, 1, memory_order_release);
    else p->rel_overflow++, r = -1;
    atomic_flag_clear_explicit(&p->rel_lock, memory_order_release);
    return r;
}
/* Diagnostics: the mapped write-back running on THIS thread (the shell's write_memory is called from inside it). Lock-free (thread-local). */
bool lagfx_a64_res_write_context(lagfx_a64_write_ctx_t *out) {
    if (!out || !g_wbctx.on) return false;
    out->mapping = g_wbctx.mapping, out->mgen = g_wbctx.mgen, out->task = g_wbctx.task, out->ref = g_wbctx.ref, out->wgen = g_wbctx.wgen, out->gen = g_wbctx.gen, out->execs = g_wbctx.execs, out->ev = g_wbctx.ev;
    return true;
}
/* Diagnostics, no lock (a value that may be a moment old): the last write-back generation handed out; a copy recorded under a generation <= the value read at a release is "in flight at the release". */
uint64_t lagfx_a64_res_down_gen(lagfx_protocol_t *p) {
    mgr2_t *m = p ? (mgr2_t *)p->a64_res : NULL;
    return m ? __atomic_load_n(&m->down_gen_seq, __ATOMIC_RELAXED) : 0;
}

void lagfx_a64_res_forget(lagfx_protocol_t *p, uint32_t task, uint32_t ref) {
    mgr2_t *m = p ? p->a64_res : NULL;
    struct lagfx_vk_state *vk = vk_of(p);
    if (!m || !vk) return;
    for (uint32_t i = 0; i < m->n; i++)
        if (m->objs[i] && m->objs[i]->task == task && m->objs[i]->ref == ref) { if (m->objs[i]->ms) m->objs[i]->ms->ev |= 1u; OT(m).obj_rel_forget++; lagfx_robs_note(task, LAGFX_ROBS_MIRROR_FORGOT_0X25, 1); obj_release(m, vk, m->objs[i]); m->objs[i] = NULL; return; }
}

void lagfx_a64_res_drop_task(lagfx_protocol_t *p, uint32_t task) {
    mgr2_t *m = p ? p->a64_res : NULL;
    struct lagfx_vk_state *vk = vk_of(p);
    if (!m || !vk) return;
    for (uint32_t i = 0; i < m->n; i++)
        if (m->objs[i] && m->objs[i]->task == task) { if (m->objs[i]->ms) m->objs[i]->ms->ev |= 2u; OT(m).obj_rel_drop_task++; lagfx_robs_note(task, LAGFX_ROBS_MIRROR_DROPPED_0X20, 1); obj_release(m, vk, m->objs[i]); m->objs[i] = NULL; }
}

bool lagfx_a64_res_busy(lagfx_protocol_t *p) { mgr2_t *m = p ? p->a64_res : NULL; return m && BUSY(m); }

uint32_t lagfx_a64_res_task_live(lagfx_protocol_t *p, uint32_t task) {
    mgr2_t *m = p ? p->a64_res : NULL;
    uint32_t n = 0;
    for (uint32_t i = 0; m && i < m->n; i++) n += m->objs[i] && m->objs[i]->task == task;
    return n;
}

void lagfx_a64_res_counts(lagfx_protocol_t *p, uint32_t *live, uint64_t *created, uint64_t *destroyed) {
    mgr2_t *m = p ? p->a64_res : NULL;
    uint32_t n = 0;
    for (uint32_t i = 0; m && i < m->n; i++) n += m->objs[i] != NULL;
    if (live) *live = n;
    if (created) *created = m ? m->st.created : 0;
    if (destroyed) *destroyed = m ? m->st.destroyed : 0;
}

/* Read-only lookup of the render pass (texture bindings, tile bindings). An object built under another root_page_pfn than its task has now belongs to the OLD address space (the task was re-defined
 * by 0x38 and the ref was not resolved again yet): it is NOT returned. It is neither destroyed here (a submitted GPU job may still sample it: it is retired by obj_resolve's root-change path
 * through obj_release, deferred while the GPU may use it) nor replaced by a new mirror (creating + uploading inside a pass would record copies into it). Re-interpretation in the new address space
 * is obj_resolve's job and happens before the pass opens for the textures the pass names (prescan_pass_textures -> lagfx_a64_res_prepare_sampled) and for the resource list; a binding that was
 * not prepared that way is REFUSED here (NULL: the caller reports it unbound, counted lookup_root_refused, first lines logged), never answered with the old object and never with another one.
 * DEFAULT ON; LAGFX_RES_LOOKUP_VERIFY_ROOT=0 turns the check off (the old object is returned, as before). Independent of LAGFX_RENDER_PIPE_VERIFY_DEP. Read at every call (tests switch it). */
static bool lookup_verify_root_enabled(void) { const char *e = getenv("LAGFX_RES_LOOKUP_VERIFY_ROOT"); return !(e && e[0] == '0'); }

static lagfx_a64_obj_t *res_lookup(lagfx_protocol_t *p, uint32_t task, uint32_t ref, bool note) {
    mgr2_t *m = p ? p->a64_res : NULL;
    lagfx_a64_obj_t *o = m ? obj_find(m, task, ref) : NULL;
    if (m && !o) OT(m).obj_lookup_miss++;
    if (o && lookup_verify_root_enabled()) {
        const lagfx_task_entry_t *t = lagfx_protocol_find_task(p, task);
        if (t && o->root_pfn != t->root_page_pfn) {   /* proven mismatch only: an unknown task is not judged here */
            if (note) m->st.lookup_root_refused++, root_note("lookup refused", o, t->root_page_pfn);
            return NULL;
        }
    }
    return o;
}
lagfx_a64_obj_t *lagfx_a64_res_lookup(lagfx_protocol_t *p, uint32_t task, uint32_t ref) { return res_lookup(p, task, ref, true); }
/* The same answer without the refusal being counted or logged: for the pass-start prescan, which asks "does the mirror hold a current object for this ref?" only to decide whether it has to be (re)prepared
 * right now. That question is not a binding that was refused (lookup_root_refused counts the bindings of a pass that went unbound). */
lagfx_a64_obj_t *lagfx_a64_res_lookup_probe(lagfx_protocol_t *p, uint32_t task, uint32_t ref) { return res_lookup(p, task, ref, false); }

/* Names the reason texture handle (task, ref) has no usable mirror object. Read-only: the guest's object table entry is re-read and its payload peeked (format /
 * extent for the log; the offsets repeat obj_make's, which is the only place that decides what is creatable: the creation failure itself comes from the memo
 * obj_resolve keeps). Unverified assumption: an entry that is all zero is a slot the guest has not filled (or has deleted); nothing proves which of the two. */
bool lagfx_a64_res_diagnose(lagfx_protocol_t *p, uint32_t task, uint32_t ref, lagfx_a64_texdiag_t *out) {
    lagfx_a64_texdiag_t dg;
    mgr2_t *m = p ? p->a64_res : NULL;
    lagfx_task_entry_t *t = p ? lagfx_protocol_find_task(p, task) : NULL;
    if (!out) out = &dg;
    memset(out, 0, sizeof *out);
    if (!ref) { out->why = TEXWHY_REF_ZERO; return true; }
    if (!t || !lagfx_task_lists_ready(t) || !t->objects_addr || (t->objects_len && ((uint64_t)ref + 1u) * 12u > t->objects_len)) { out->why = TEXWHY_NO_TABLE; return true; }
    uint8_t eb[12];
    if (!lagfx_arm64_task_read(p, t, t->objects_addr + (uint64_t)ref * 12u, eb, 12)) { out->why = TEXWHY_ENTRY_READ; return true; }
    uint32_t e[3] = { lagfx_le32(eb), lagfx_le32(eb + 4), lagfx_le32(eb + 8) };
    uint32_t type = e[0] & 0xffu, size = e[0] >> 8;
    uint64_t at = (uint64_t)e[2] << 32 | e[1];
    out->type = type;
    if (!type) { out->why = TEXWHY_ENTRY_EMPTY; return true; }
    if (type == 1 || type == 19) { out->why = TEXWHY_NOT_TEXTURE; return true; }
    if (type != 2 && type != 8 && type != 9 && type != 11) { out->why = TEXWHY_UNKNOWN_TYPE; return true; }
    /* peek: format and extent as obj_make reads them (best effort, only for the log) */
    uint8_t d[704];
    uint32_t n = size < sizeof d ? size : (uint32_t)sizeof d;
    if (n >= 36u && lagfx_arm64_task_read(p, t, at, d, n)) {
        if (type == 2) {
            uint32_t mips = lagfx_le16(d + 12) & 0x3fffu;
            uint32_t ro = 12u + 0x18u + 36u * mips;
            if (mips >= 1 && mips <= LAGFX_A64_MAX_MIPS && ro + 12u + 24u <= n) {
                uint32_t tag = lagfx_le32(d + ro);
                const uint8_t *ds = d + ro + 12;
                if (tag == 0x34 || tag == 0x39) out->mtl_format = ds[1] | ds[2] << 8, out->width = lagfx_le32(ds + 7), out->height = lagfx_le32(ds + 11);
                else out->mtl_format = ds[2] | ds[3] << 8, out->width = lagfx_le32(ds + 4), out->height = lagfx_le32(ds + 8);
            }
        } else if (type == 8 || type == 9) {
            uint32_t tag = lagfx_le32(d);
            const uint8_t *ds = d + 12;
            if ((tag == 9 || tag == 0x37) && n >= 0x20u + 0x17u) {
                ds = d + 0x20;
                if (tag == 0x37) out->mtl_format = ds[1] | ds[2] << 8, out->width = lagfx_le32(ds + 7), out->height = lagfx_le32(ds + 11);
                else out->mtl_format = ds[2] | ds[3] << 8, out->width = lagfx_le32(ds + 4), out->height = lagfx_le32(ds + 8);
            } else if ((tag == 0x34 || tag == 0x39) && n >= 12u + 0x17u) out->mtl_format = ds[1] | ds[2] << 8, out->width = lagfx_le32(ds + 7), out->height = lagfx_le32(ds + 11);
            else if ((tag == 0x14 || tag == 1) && n >= 12u + 20u) out->mtl_format = ds[2] | ds[3] << 8, out->width = lagfx_le32(ds + 4), out->height = lagfx_le32(ds + 8);
        } else if (n >= 24u) {   /* mapped: {u64 mapping, u32 tag, ..., description at +20}; the extent is the shell surface's (below) */
            uint32_t tag = lagfx_le32(d + 8);
            out->mapping = (uint32_t)lagfx_le64(d);
            out->mtl_format = tag == 0x39u ? (uint32_t)(d[21] | d[22] << 8) : (uint32_t)(d[22] | d[23] << 8);
        }
    }
    if (type == 11) {   /* the surface behind the mapping id */
        lagfx_device_t *dev = (lagfx_device_t *)p->dev;
        const lagfx_shell_callbacks_t *sh = dev ? &dev->desc.shell : NULL;
        uint8_t sd[LAGFX_SURF_DESC_FULL]; size_t sn = 0; lagfx_guest_surface_t gs;
        memset(sd, 0, sizeof sd);
        if (sh && dev->shell_ext.get_surface_desc && dev->shell_ext.get_surface_desc(sh->opaque, out->mapping, sd, sizeof sd, &sn) && sn >= LAGFX_SURF_DESC_BYTES && sn <= sizeof sd && lagfx_guest_surface_decode_any(sd, sn, &gs) == LAGFX_OK)
            out->width = gs.width, out->height = gs.height;
    }
    if (m) {
        lagfx_a64_obj_t *o = obj_find(m, task, ref);
        if (o && o->kind != LAGFX_A64_TEXTURE) { out->why = TEXWHY_NOT_TEXTURE; return true; }
        for (uint32_t i = 0; i < 128u && i < m->nfail; i++)
            if (m->fail[i].task == task && m->fail[i].ref == ref && !memcmp(m->fail[i].entry, e, 12)) { out->why = (lagfx_a64_texwhy_t)m->fail[i].why; return true; }
    }
    out->why = TEXWHY_NOT_MIRRORED;
    return m != NULL;
}

bool lagfx_a64_resource_cmd(lagfx_protocol_t *p, const lagfx_cmd_header_t *hdr) {
    if (!p || !hdr || !lagfx_proto_arm64(p) || !lagfx_a64_res_enabled()) return false;
    uint32_t op = hdr->opcode;
    if (op != 0x34 && op != 0x35 && op != 0x3e && op != 0x3f) return false;
    mgr2_t *m = mgr_get(p, true);
    if (!m) return true;
    if (op == 0x3f) { m->st.hint_cmds++; return true; }   /* purgeable hint: the bytes just stay (Apple/Henge) */
    uint32_t skip = (uint32_t)hdr->arg_count_8b * 8u;
    if (!hdr->payload || hdr->payload_size < skip + 8u) { m->st.res_cmd_bad++; return true; }
    const uint8_t *a = hdr->payload + skip;
    uint32_t n = hdr->payload_size - skip, task = lagfx_le32(a), count = lagfx_le32(a + 4);
    if (op == 0x34) {   /* {task, count, {ref, host invalid, host valid, guest invalid, guest valid}} */
        if (count > LAGFX_EXEC_MAX_RES || 8ull + 8ull * count > n) { m->st.res_cmd_bad++; return true; }
        m->st.inv_cmds++;
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t *e = a + 8 + 8u * i;
            lagfx_a64_obj_t *o = obj_find(m, task, lagfx_le32(e));
            if (!o) { m->st.inv_missing++; continue; }
            if (e[6]) o_set_stale(o, true);
            if (e[7]) o_set_stale(o, false);
            if (e[4]) o_set_hv(o, false);
            if (e[5]) o_set_hv(o, true);
            m->st.inv_objs++;
        }
        return true;
    }
    /* 0x35 / 0x3e synchronize {task, count, refs}: GPU -> guest pages for the host-valid ones, then no longer stale */
    if (count > LAGFX_EXEC_MAX_RES || 8ull + 4ull * count > n) { m->st.res_cmd_bad++; return true; }
    m->st.sync_cmds++;
    uint32_t refs[64];
    for (uint32_t done = 0; done < count; ) {
        uint32_t k = count - done < 64 ? count - done : 64;
        for (uint32_t i = 0; i < k; i++) refs[i] = lagfx_le32(a + 8 + 4u * (done + i));
        uint32_t w = lagfx_a64_res_sync_to_guest(p, task, refs, k);
        m->st.sync_objs += w;
        m->st.sync_skipped += k - w;   /* not mirrored (unsupported kind/format, never used), not host-valid, no guest pages, or the GPU is busy */
        done += k;
    }
    return true;
}

/* ---- linear texture sampling support (see arm64_resources.h) ---- */
void lagfx_a64_res_buf_written(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *b) { if (b) RH_EV("compute_w", b, "buf"); gpu_wrote(x, b); }

/* A compute dispatch wrote texture o (storage image). The wire resource list only carries the 'GPU wrote it' bit (flag 2) when the guest's encoder named the texture with a write
 * usage (useResource); a texture bound by setTexture alone is not in the list, so the write-back rules (flag 2 -> owed / written back, see exec_finish and res_end) never saw it. Mark
 * it here: the entry of the list gets flag 2, or one is appended (room reserved at begin). Textures only; a buffer goes through lagfx_a64_res_buf_written. */
void lagfx_a64_res_tex_written(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (!x || !o || o->kind != LAGFX_A64_TEXTURE) return;
    RH_EV("compute_w", o, "tex");
    o->gw_n++;
    if (o->ms) ms_mark_all(o->ms, WBD_W_LISTED);
    for (uint32_t i = 0; i < x->nres; i++) if (x->res[i].o == o) { x->res[i].flags |= 2u; return; }
    if (x->nres >= x->nres_cap) { x->m->st.cw_dropped++; return; }   /* counted: the write cannot be reported to the guest */
    x->res[x->nres].o = o, x->res[x->nres].flags = 2u, x->nres++;
    x->m->st.cw_added++;
}

bool lagfx_a64_res_linear_fresh(lagfx_a64_rexec_t *x, lagfx_a64_obj_t *o) {
    if (!x || !o) return false;
    if (!o->linear) return true;
    lagfx_a64_obj_t *b = lin_backing(x->p, x->m, x->vk, x->t, o, false);
    return b && o->lin_pulled && o->lin_seen == b->wgen;
}

void lagfx_a64_res_sync_linear(lagfx_a64_rexec_t *x) {
    if (!x) return;
    bool any = false;
    for (uint32_t i = 0; i < x->nres; i++) {
        lagfx_a64_obj_t *o = x->res[i].o;
        if (o->kind != LAGFX_A64_TEXTURE || !o->linear || lagfx_a64_res_linear_fresh(x, o)) continue;
        any |= lin_pull_x(x, o);
    }
    if (any) x->m->st.linear_resync++;
}

bool lagfx_a64_res_prepare_sampled(lagfx_a64_rexec_t *x, uint32_t ref) {
    if (!x) return false;
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, ref);   /* created + first-use upload (+ first pull of a linear texture) */
    if (!o || o->kind != LAGFX_A64_TEXTURE) return false;
    if (o->linear) {
        lagfx_a64_obj_t *b = lin_backing(x->p, x->m, x->vk, x->t, o, true);
        /* The backing buffer is shared guest memory (as Apple's linear textures / buffers are). A listed buffer was re-read by begin(); one the list did not name is
         * re-read here, once per exec, unless the GPU wrote it since its last read (then the GPU's bytes are newer, as for a listed buffer marked stale).
         * Unverified on a device: that the guest changes unlisted buffers between execs. */
        if (b && b->has_pages && !b->guest_stale && !b->gpu_dirty && b->rd_epoch != x->m->epoch) guest_upload(x->p, x->m, x->t, b), b->host_valid = true;
        if (b && !lagfx_a64_res_linear_fresh(x, o)) { if (lin_pull_x(x, o)) x->m->st.linear_resync++; }
    }
    return true;
}


/* LAGFX_RES_LIFE=1: one 'g7-res-life' line per interesting texture object (sampled most first, at most 16). Called from the periodic diagnostics (diag.c). */
void lagfx_a64_res_life_log(lagfx_protocol_t *p) {
    const char *e = getenv("LAGFX_RES_LIFE"); if (!(e && e[0] == '1')) return;
    mgr2_t *m = mgr_get(p, false); if (!m) return;
    bool done[4096] = { 0 };
    for (int line = 0; line < 16; line++) {
        int best = -1; uint64_t bs = 0;
        for (uint32_t i = 0; i < m->n && i < 4096u; i++) {
            lagfx_a64_obj_t *o = m->objs[i]; if (!o || done[i] || o->kind != LAGFX_A64_TEXTURE) continue;
            uint64_t sc = o->life.rd_n + o->life.wr_n + o->life.up_n + o->life.dn_n + (o->life.sampled_before_written ? 1000000u : 0u) + (o->life.recreated ? 1000u : 0u);
            if (sc > bs) bs = sc, best = (int)i;
        }
        if (best < 0) break;
        done[best] = true; const lagfx_a64_obj_t *o = m->objs[best];
        LAGFX_LOG("g7-res-life: task=%u ref=%u gen=%llu img=%llx fmt=%d %ux%u writer(n=%llu exec=%llu) reader(n=%llu exec=%llu) upload(n=%llu hash=%016llx) download(n=%llu hash=%016llx) recreated=%u sampled_before_written=%d",
                  o->task, o->ref, (unsigned long long)o->gen, (unsigned long long)(uintptr_t)o->img, (int)o->format, o->width, o->height,
                  (unsigned long long)o->life.wr_n, (unsigned long long)o->life.wr_exec, (unsigned long long)o->life.rd_n, (unsigned long long)o->life.rd_exec,
                  (unsigned long long)o->life.up_n, (unsigned long long)o->life.up_hash, (unsigned long long)o->life.dn_n, (unsigned long long)o->life.dn_hash,
                  o->life.recreated, o->life.sampled_before_written ? 1 : 0);
    }
}
#endif /* LAGFX_HAVE_VULKAN */

/* The payload of an ARM64 display command: arg_count_8b barrier words (8 bytes each) first, then the arguments. Henge's decoder (pvg_lite.c) reads op 8 as 10 words
 * with the mapping id in words 2..3; ops 1 / 2 need 8 bytes. The meaning of op 1 / 2 / 8 is taken from there; nothing about Apple's behaviour is assumed here. */

/* g7-gpu-image (diagnostics, sampled): what the GPU image of the surface a swap names actually holds, read back from the Vulkan image (NOT from the guest pages: wbverify only
 * round-trips guest bytes). Taken at swaps 1, 2, 4, 8, ... (a readback is a queue wait + a full copy). Pixel "non-black" = any colour channel of R,G,B non-zero (RGBA16Float: any of the
 * three halves with a non-zero magnitude). Reports size / bpp, non-black count, bounding box, the first non-black pixel and its raw channels, a hash of the whole image, and
 * the number of distinct non-black raw pixel values (capped) so that a single flat colour, a few colours and a many-coloured picture are told apart. */
static float probe_half(uint16_t h) {   /* IEEE half -> float, for the brightness figures only */
    uint32_t e = (h >> 10) & 0x1fu, f = h & 0x3ffu; float v;
    if (e == 0u) v = (float)f * (1.0f / 16777216.0f);
    else if (e == 31u) v = f ? 0.0f : 65504.0f;
    else v = (1.0f + (float)f / 1024.0f) * (e >= 15u ? (float)(1u << (e - 15u)) : 1.0f / (float)(1u << (15u - e)));
    return v;
}

static void probe_swap_image(lagfx_protocol_t *p, uint64_t mapping_id, uint64_t swap_no) {
    mgr2_t *m = p ? p->a64_res : NULL;
    if (!m || mapping_id > 0xffffffffull) return;
    lagfx_a64_obj_t *o = NULL;
    for (uint32_t i = 0; i < m->n && !o; i++) { lagfx_a64_obj_t *c = m->objs[i]; if (c && c->kind == LAGFX_A64_TEXTURE && c->ms && c->ms->mapping == (uint32_t)mapping_id) o = c; }
    if (!o) { LAGFX_LOG("g7-gpu-image: swap=%llu mapping=%llu no texture object", (unsigned long long)swap_no, (unsigned long long)mapping_id); return; }
    if (o->bpp != 4u && o->bpp != 8u) return;
    size_t need = (size_t)o->width * o->height * o->bpp;
    uint8_t *img = malloc(need);
    if (!img) return;
    uint32_t w = 0, h = 0;
    if (!readback_obj(p, m, o, img, need, &w, &h)) { p->diag2.disp.image_probe_unavail++; LAGFX_LOG("g7-gpu-image: swap=%llu mapping=%llu readback_unavailable (busy / unsupported)", (unsigned long long)swap_no, (unsigned long long)mapping_id); free(img); return; }
    uint64_t hash = 1469598103934665603ull, nb = 0, nalpha = 0; uint32_t x0 = w, y0 = h, x1 = 0, y1 = 0, fx = 0, fy = 0; bool first = false; uint8_t fpx[8] = {0};
    uint64_t seen[16]; uint32_t nseen = 0; bool overflow = false;
    float maxv = 0.0f; uint32_t mx = 0, my = 0; uint64_t nbright = 0; uint8_t mpx[8] = {0};
    lagfx_half_census_t fpc; lagfx_half_census_init(&fpc, w, h);   /* NaN / Inf / >1 census over EVERY pixel (also those the black test hides) */
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
        const uint8_t *q = img + ((size_t)y * w + x) * o->bpp;
        for (uint32_t k = 0; k < o->bpp; k++) hash = (hash ^ q[k]) * 1099511628211ull;
        if (o->bpp == 8u) lagfx_half_census_px(&fpc, q, x, y);
        bool black;
        if (o->bpp == 8u) { uint16_t hr, hg, hb; memcpy(&hr, q, 2); memcpy(&hg, q + 2, 2); memcpy(&hb, q + 4, 2); black = !(((hr & 0x8000u) ? 0u : (hr & 0x7fffu)) | ((hg & 0x8000u) ? 0u : (hg & 0x7fffu)) | ((hb & 0x8000u) ? 0u : (hb & 0x7fffu)));   /* negative channels display as 0 (clamped), so a pixel whose channels are all <=0 is black, not 'non-black' */ if (q[7] & 0x7fu || q[6]) nalpha++; }
        else { black = !(q[0] | q[1] | q[2]); if (q[3]) nalpha++; }
        if (black) continue;
        nb++;
        {
            float c0, c1, c2;
            if (o->bpp == 8u) { uint16_t hr, hg, hb; memcpy(&hr, q, 2); memcpy(&hg, q + 2, 2); memcpy(&hb, q + 4, 2); c0 = (hr & 0x8000u) ? 0.0f : probe_half(hr), c1 = (hg & 0x8000u) ? 0.0f : probe_half(hg), c2 = (hb & 0x8000u) ? 0.0f : probe_half(hb);   /* negative = shown as 0 (pvg_half.h clamps to [0,1]); NaN/Inf: probe_half caps */ }
            else c0 = q[0] / 255.0f, c1 = q[1] / 255.0f, c2 = q[2] / 255.0f;
            float mv = c0 > c1 ? c0 : c1; if (c2 > mv) mv = c2;
            if (mv >= 0.25f) nbright++;
            if (mv > maxv) { maxv = mv; mx = x; my = y; memcpy(mpx, q, o->bpp); }
        }
        if (!first) { first = true, fx = x, fy = y; memcpy(fpx, q, o->bpp); }
        if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
        uint64_t v = 0; memcpy(&v, q, o->bpp);
        bool dup = false; for (uint32_t k = 0; k < nseen; k++) if (seen[k] == v) { dup = true; break; }
        if (!dup) { if (nseen < 16u) seen[nseen++] = v; else overflow = true; }
    }
    p->diag2.disp.image_probes++, p->diag2.disp.image_probe_nonblack_last = nb;
    LAGFX_LOG("g7-gpu-image: swap=%llu mapping=%llu %ux%u bpp=%u nonblack=%llu (%.4f%%) alpha_nonzero=%llu bbox=(%u,%u)-(%u,%u) first=(%u,%u) raw=%02x%02x%02x%02x%02x%02x%02x%02x distinct_nonblack=%u%s brightest=%.4f at (%u,%u) raw=%02x%02x%02x%02x%02x%02x%02x%02x bright>=0.25=%llu hash=%016llx (GPU image read back from the Vulkan image)",
              (unsigned long long)swap_no, (unsigned long long)mapping_id, w, h, o->bpp, (unsigned long long)nb, w && h ? 100.0 * (double)nb / ((double)w * (double)h) : 0.0, (unsigned long long)nalpha,
              nb ? x0 : 0u, nb ? y0 : 0u, nb ? x1 : 0u, nb ? y1 : 0u, fx, fy, fpx[0], fpx[1], fpx[2], fpx[3], fpx[4], fpx[5], fpx[6], fpx[7], nseen, overflow ? "+" : "", (double)maxv, mx, my, mpx[0], mpx[1], mpx[2], mpx[3], mpx[4], mpx[5], mpx[6], mpx[7], (unsigned long long)nbright, (unsigned long long)hash);
    if (o->bpp == 8u) LAGFX_LOG("g7-gpu-image-fp: swap=%llu mapping=%llu nan_px=%llu (sign-bit-set %llu) inf_channels=%llu gt1_channels=%llu first_nan=(%u,%u) raw=%02x%02x%02x%02x%02x%02x%02x%02x nan_bbox=(%u,%u)-(%u,%u) (counted per pixel / channel over the whole image, not only the non-black ones; nothing is clamped or replaced)",
              (unsigned long long)swap_no, (unsigned long long)mapping_id, (unsigned long long)fpc.nan_px, (unsigned long long)fpc.negnan_px, (unsigned long long)fpc.inf_ch, (unsigned long long)fpc.gt1_ch, fpc.fx, fpc.fy, fpc.fpx[0], fpc.fpx[1], fpc.fpx[2], fpc.fpx[3], fpc.fpx[4], fpc.fpx[5], fpc.fpx[6], fpc.fpx[7], fpc.nan_px ? fpc.x0 : 0u, fpc.nan_px ? fpc.y0 : 0u, fpc.nan_px ? fpc.x1 : 0u, fpc.nan_px ? fpc.y1 : 0u);
    free(img);
}

void lagfx_a64_display_count(lagfx_protocol_t *p, const lagfx_cmd_header_t *hdr) {
    if (!p || !hdr) return;
    uint32_t op = hdr->opcode & 0xffu;
    if (op == 1u) p->diag2.disp.op_setpage++;
    else if (op == 2u) p->diag2.disp.op_ack++;
    else if (op != 8u) return;
    else {
        p->diag2.disp.op_swap++;
        uint32_t skip = (uint32_t)hdr->arg_count_8b * 8u;
        if (!hdr->payload || hdr->payload_size < skip + 40u) { p->diag2.disp.swap_short++; return; }
        uint64_t mapping_id = lagfx_le64(hdr->payload + skip + 8u);
        uint32_t r = lagfx_a64_res_display_note(p, mapping_id);
        (void)lagfx_a64_cap_final_swap(p, mapping_id);   /* LAGFX_ARM64_DUMP_FINAL (default off: returns at once): writes the ring entry of the pass that rendered this mapping */
        {   /* g7-pvg-swap: diagnostics only */
            lagfx_dd_surface_t si; memset(&si, 0, sizeof si);
            si.resolved = (r & LAGFX_A64_DSP_RESOLVED) != 0u, si.gpu = (r & LAGFX_A64_DSP_GPU) != 0u, si.guest_current = (r & LAGFX_A64_DSP_WRITTEN) != 0u;
            if (si.resolved) lagfx_a64_res_display_info(p, mapping_id, &si.w, &si.h, &si.fourcc, &si.mtl_format, &si.vk_format);
            lagfx_dd_note_swap(mapping_id, &si);
        }
        if (!(r & LAGFX_A64_DSP_RESOLVED)) { p->diag2.disp.surface_unresolved++; return; }
        p->diag2.disp.surface_resolved++;
        if (!(r & LAGFX_A64_DSP_GPU)) return;
        p->diag2.disp.gpu_content++;
        { const uint64_t n = p->diag2.disp.gpu_content; if ((n & (n - 1u)) == 0u && !getenv("LAGFX_NO_GPU_IMAGE_PROBE")) probe_swap_image(p, mapping_id, n); }
        if (r & LAGFX_A64_DSP_WRITTEN) p->diag2.disp.written_back++; else p->diag2.disp.gpu_unwritten++;
    }
}
