/*
 * libapplegfx-vulkan — generic Blit operations (Vulkan lowering) and Render/Compute/Blit/Host synchronisation planner
 * src/translate/blit_ops.h
 *
 * SPDX-License-Identifier: MIT
 *
 * Self-contained recorders written from the Vulkan specification: they take a described image / buffer (no mirror object, no protocol payload), VALIDATE everything, and only
 * if the request is acceptable record into the caller's command buffer (a refusal records nothing and has its own status + counter). The ARM64 dispatcher's tags 300..303/306/319 (src/protocol/arm64_resources.c) record through them via src/protocol/arm64_blit_glue.c (docs/blit-sync-matrix.md section 4). The payload layouts of 304 / 307 / 318 / 320 / 321 are
 * unknown (docs/blit-coverage.md), so nothing here decodes them. Synchronisation rules: docs/blit-sync-matrix.md.
 */
#ifndef LIBAPPLEGFX_TRANSLATE_BLIT_OPS_H
#define LIBAPPLEGFX_TRANSLATE_BLIT_OPS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef LAGFX_HAVE_VULKAN
#include <vulkan/vulkan.h>

typedef enum {
    LAGFX_BLIT_OK = 0,
    LAGFX_BLIT_NOTHING_TO_DO,     /* zero-sized request: nothing recorded, not an error */
    LAGFX_BLIT_REFUSED_ARGS,      /* null handle / zero extent / unsupported layout argument */
    LAGFX_BLIT_REFUSED_FORMAT,    /* unknown format, or the two formats are not copy-compatible */
    LAGFX_BLIT_REFUSED_ASPECT,    /* aspect not a single aspect of the format */
    LAGFX_BLIT_REFUSED_SUBRES,    /* level / slice out of range, or 3D with slices */
    LAGFX_BLIT_REFUSED_BOUNDS,    /* region outside the level */
    LAGFX_BLIT_REFUSED_ALIGN,     /* origin / size / buffer offset not block (or 4 byte) aligned */
    LAGFX_BLIT_REFUSED_PITCH,     /* row / image pitch not a block multiple, too small, or not row-multiple */
    LAGFX_BLIT_REFUSED_FIT,       /* the transfer reaches past the end of the buffer */
    LAGFX_BLIT_REFUSED_OVERLAP,   /* source and destination overlap inside one image / buffer */
    LAGFX_BLIT_REFUSED_SAMPLES,   /* multisample count not allowed for this operation */
    LAGFX_BLIT_REASON_COUNT
} lagfx_blit_status_t;
const char *lagfx_blit_status_name(lagfx_blit_status_t s);
void lagfx_blit_ops_stats_get(uint64_t out[LAGFX_BLIT_REASON_COUNT]);   /* process-wide, one counter per status (BQL-serialised like the blit path) */
void lagfx_blit_ops_stats_reset(void);

/* ---- format table ---- */
typedef struct { uint32_t block_w, block_h; uint32_t bytes; /* per block (per texel when 1x1); for a combined depth/stencil format the sum is not used: see lagfx_blit_aspect_bytes */
                 VkImageAspectFlags aspects; bool compressed; } lagfx_blit_fmt_t;
bool lagfx_blit_format_info(VkFormat f, lagfx_blit_fmt_t *out);   /* false: not in the table (multi-planar, 4444 extensions, ...): every recorder refuses it */
uint32_t lagfx_blit_aspect_bytes(VkFormat f, VkImageAspectFlagBits aspect);   /* bytes one texel of `aspect` occupies in a BUFFER copy (D24 = 4, S8 = 1, D32S8 depth = 4 / stencil = 1); 0 = invalid */

typedef struct {
    VkImage image; VkFormat format; VkImageType type;   /* 2D (array_layers = slices) or 3D (array_layers = 1) */
    uint32_t width, height, depth;                       /* level 0 extent, depth 1 for 2D */
    uint32_t mip_levels, array_layers;                   /* 0 is read as 1 */
    VkSampleCountFlagBits samples;                       /* 0 is read as 1 */
} lagfx_blit_image_t;

/* ---- buffer <-> image (Metal copyFromBuffer:toTexture / copyFromTexture:toBuffer). Pitches are in BYTES as Metal passes them. ----
 * 2D / 2D-array: size.z = 1, `slice_count` consecutive slices from `first_slice`, bytes_per_image = stride between slices.
 * 3D: slice_count = 1, size.z = depth, bytes_per_image = stride between depth slices.
 * Compressed: bytes_per_row = bytes of one ROW OF BLOCKS; origin / size must be block multiples unless the region ends at the level's edge.
 * Depth/stencil: `aspect` must be exactly DEPTH or STENCIL (the other aspect is untouched). */
typedef struct {
    uint64_t buffer_offset, bytes_per_row, bytes_per_image;
    uint32_t origin[3], size[3];
    uint32_t level, first_slice, slice_count;   /* slice_count 0 is read as 1 */
    VkImageAspectFlagBits aspect;               /* 0 = COLOR */
} lagfx_blit_bufimg_t;
lagfx_blit_status_t lagfx_blit_copy_buffer_image(VkCommandBuffer cb, VkBuffer buf, uint64_t buf_len, const lagfx_blit_image_t *img, VkImageLayout layout,
                                                 bool buffer_to_image, const lagfx_blit_bufimg_t *r);

/* Validation only (same checks, same status counter, nothing recorded): fills the VkBufferImageCopy the recorder would use. For callers that must run their own work between
 * "acceptable" and "record" (the ARM64 dispatcher pulls a linear texture from its backing buffer in between). */
lagfx_blit_status_t lagfx_blit_plan_buffer_image(uint64_t buf_len, const lagfx_blit_image_t *img, VkImageLayout layout, bool buffer_to_image, const lagfx_blit_bufimg_t *r, VkBufferImageCopy *out);

/* ---- image -> image (copyFromTexture:toTexture, incl. the slice/level-count form: one VkImageCopy per level). Formats equal, or size-compatible
 * (same block bytes, compressed <-> uncompressed colour). `size` is in SOURCE texels; the destination extent is derived in blocks. ---- */
typedef struct {
    uint32_t src_origin[3], dst_origin[3], size[3];
    uint32_t src_level, dst_level, src_first_slice, dst_first_slice, slice_count, level_count;   /* 0 read as 1 */
    VkImageAspectFlags aspect;                                                                 /* 0 = COLOR; DEPTH|STENCIL both allowed for the same combined format */
} lagfx_blit_imgimg_t;
lagfx_blit_status_t lagfx_blit_copy_image(VkCommandBuffer cb, const lagfx_blit_image_t *src, VkImageLayout src_layout, const lagfx_blit_image_t *dst, VkImageLayout dst_layout,
                                          const lagfx_blit_imgimg_t *r);

/* Validation only, as above; `rg` receives `*count` (= level_count) VkImageCopy regions for one vkCmdCopyImage. */
lagfx_blit_status_t lagfx_blit_plan_image(const lagfx_blit_image_t *src, VkImageLayout src_layout, const lagfx_blit_image_t *dst, VkImageLayout dst_layout, const lagfx_blit_imgimg_t *r,
                                          VkImageCopy rg[32], uint32_t *count);

/* ---- buffer -> buffer and fill (vkCmdCopyBuffer / vkCmdFillBuffer). Fill needs offset and size multiples of 4 (a Vulkan rule; the ARM64 dispatcher's staging
 * path for unaligned edges stays where it is). `pattern` is a 32-bit little-endian pattern repeated from `offset` (a byte fill passes v * 0x01010101). ---- */
lagfx_blit_status_t lagfx_blit_copy_buffer(VkCommandBuffer cb, VkBuffer src, uint64_t src_len, uint64_t src_off, VkBuffer dst, uint64_t dst_len, uint64_t dst_off, uint64_t size);
lagfx_blit_status_t lagfx_blit_fill_buffer(VkCommandBuffer cb, VkBuffer buf, uint64_t buf_len, uint64_t offset, uint64_t size, uint32_t pattern);

/* ---- resolve (vkCmdResolveImage): colour only, 1-sample destination of the same format, one region of `layer_count` layers ---- */
typedef struct { uint32_t src_origin[3], dst_origin[3], size[3]; uint32_t src_level, dst_level, src_first_slice, dst_first_slice, layer_count; } lagfx_blit_resolve_t;
lagfx_blit_status_t lagfx_blit_resolve_image(VkCommandBuffer cb, const lagfx_blit_image_t *src, VkImageLayout src_layout, const lagfx_blit_image_t *dst, VkImageLayout dst_layout,
                                             const lagfx_blit_resolve_t *r);

/* ---- synchronizeResource / synchronizeTexture and optimizeContents* ----
 * synchronize (managed storage, GPU -> CPU): records the availability half of the read-back: every earlier device write -> HOST_READ (ALL_COMMANDS/MEMORY_WRITE -> HOST/HOST_READ).
 * For a TEXTURE the caller must also have recorded the image -> buffer copy the host reads (an image is not host readable); this does not invent one.
 * optimizeContents{ForGPU,ForCPU}Access: a documented NO-OP, nothing recorded (a hint about Apple's compression / tiling layout; every image here is a plain Vulkan image kept in
 * GENERAL, there is no layout to change and doing a transition would only add a stall) — returns LAGFX_BLIT_OK. */
void lagfx_blit_synchronize(VkCommandBuffer cb);
lagfx_blit_status_t lagfx_blit_optimize_contents(void);

/* ---- GPU -> guest CPU / guest CPU -> GPU visibility helpers (rules: docs/blit-sync-matrix.md section 3) ---- */
/* Computes the VkMappedMemoryRange to flush (before submit, host wrote) or invalidate (after the fence wait, host reads) for [offset, offset+size) of a mapping of an allocation of
 * `alloc_size` bytes: rounded OUT to `atom` (VkPhysicalDeviceLimits::nonCoherentAtomSize), the end clamped to the allocation end (VK_WHOLE_SIZE when it reaches it). Returns false when
 * `host_coherent` (no call is needed). size 0 / range outside the allocation: false. */
bool lagfx_blit_mapped_range(uint64_t offset, uint64_t size, uint64_t alloc_size, uint64_t atom, bool host_coherent, uint64_t *out_offset, uint64_t *out_size);
VkResult lagfx_blit_invalidate_for_host(VkDevice dev, VkDeviceMemory mem, uint64_t offset, uint64_t size, uint64_t alloc_size, uint64_t atom, bool host_coherent);   /* after vkWaitForFences */
VkResult lagfx_blit_flush_from_host(VkDevice dev, VkDeviceMemory mem, uint64_t offset, uint64_t size, uint64_t alloc_size, uint64_t atom, bool host_coherent);        /* before vkQueueSubmit */

/* ---- Render / Compute / Blit / Host dependency planner ---- */
typedef enum { LAGFX_DOM_NONE = 0, LAGFX_DOM_RENDER, LAGFX_DOM_COMPUTE, LAGFX_DOM_BLIT, LAGFX_DOM_HOST, LAGFX_DOM_COUNT } lagfx_dom_t;
typedef struct { VkPipelineStageFlags src_stage, dst_stage; VkAccessFlags src_access, dst_access; } lagfx_sync_masks_t;
const char *lagfx_dom_name(lagfx_dom_t d);
/* Stage / access sets of a domain: what it can write, what it can read (docs/blit-sync-matrix.md section 1). */
void lagfx_dom_masks(lagfx_dom_t d, VkPipelineStageFlags *wr_stage, VkAccessFlags *wr_access, VkPipelineStageFlags *rd_stage, VkAccessFlags *rd_access);
/* The transition `prev` (which `wrote` or only read) -> `next`: src stage = every stage prev uses, src access = prev's write accesses (0 if it only read: a WAR hazard needs an
 * execution dependency only), dst = every stage / access of next. false: no dependency needed (prev is NONE). */
bool lagfx_sync_plan(lagfx_dom_t prev, bool prev_wrote, lagfx_dom_t next, lagfx_sync_masks_t *out);

#define LAGFX_SYNC_LOG_MAX 64
typedef struct { lagfx_dom_t from, to; bool memory; lagfx_sync_masks_t m; VkImageLayout old_layout, new_layout; bool image; } lagfx_sync_rec_t;
typedef struct { lagfx_dom_t cur; bool wrote; uint32_t nrec, nbarriers; lagfx_sync_rec_t rec[LAGFX_SYNC_LOG_MAX]; } lagfx_sync_t;
void lagfx_sync_init(lagfx_sync_t *s);
/* Begin a pass / command group of domain `next` (`will_write`: it writes memory). Emits and logs the planned vkCmdPipelineBarrier when the previous group exists (cb may be
 * VK_NULL_HANDLE: only plan + log, used by the unit test). Consecutive groups of the same domain also get the barrier (blit->blit, compute->compute, render->render pass reading the
 * previous pass's attachment), because the tracker is per stream, not per resource. Returns true if a barrier was emitted. */
bool lagfx_sync_enter(lagfx_sync_t *s, VkCommandBuffer cb, lagfx_dom_t next, bool will_write);
/* Same, plus an image layout transition on `range` (old -> new layout) in the same barrier. */
bool lagfx_sync_enter_image(lagfx_sync_t *s, VkCommandBuffer cb, lagfx_dom_t next, bool will_write, VkImage img, const VkImageSubresourceRange *range,
                            VkImageLayout old_layout, VkImageLayout new_layout);
/* The layout an image should be in for a domain use (GENERAL is the ARM64 executor's policy; this table is for callers using optimal layouts). */
typedef enum { LAGFX_USE_COLOR_ATTACH, LAGFX_USE_DEPTH_ATTACH, LAGFX_USE_SAMPLED, LAGFX_USE_STORAGE, LAGFX_USE_XFER_SRC, LAGFX_USE_XFER_DST, LAGFX_USE_HOST_READ } lagfx_use_t;
VkImageLayout lagfx_sync_layout_for(lagfx_use_t u);
#endif

#endif
