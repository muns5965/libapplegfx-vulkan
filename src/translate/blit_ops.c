/* libapplegfx-vulkan — generic Blit operations + Render/Compute/Blit/Host dependency planner. SPDX-License-Identifier: MIT. See blit_ops.h and docs/blit-sync-matrix.md. */
#include "translate/blit_ops.h"
#include <string.h>

#ifdef LAGFX_HAVE_VULKAN
static uint64_t g_stats[LAGFX_BLIT_REASON_COUNT];
void lagfx_blit_ops_stats_get(uint64_t out[LAGFX_BLIT_REASON_COUNT]) { memcpy(out, g_stats, sizeof g_stats); }
void lagfx_blit_ops_stats_reset(void) { memset(g_stats, 0, sizeof g_stats); }
const char *lagfx_blit_status_name(lagfx_blit_status_t s) {
    static const char *n[] = { "ok", "nothing_to_do", "args", "format", "aspect", "subres", "bounds", "align", "pitch", "fit", "overlap", "samples" };
    return (unsigned)s < LAGFX_BLIT_REASON_COUNT ? n[s] : "?";
}
static lagfx_blit_status_t note(lagfx_blit_status_t s) { g_stats[s]++; return s; }

/* ---------------------------------------------------------------- formats ---------------------------------------------------------------- */
typedef struct { int lo, hi; uint32_t bytes; } fr_t;   /* contiguous core enum range of colour formats with the same texel size */
static const fr_t k_color[] = {
    { 1, 1, 1 }, { 2, 8, 2 }, { 9, 15, 1 }, { 16, 22, 2 }, { 23, 36, 3 }, { 37, 63, 4 }, { 64, 69, 4 }, { 70, 76, 2 }, { 77, 83, 4 }, { 84, 90, 6 }, { 91, 97, 8 },
    { 98, 100, 4 }, { 101, 103, 8 }, { 104, 106, 12 }, { 107, 109, 16 }, { 110, 112, 8 }, { 113, 115, 16 }, { 116, 118, 24 }, { 119, 121, 32 }, { 122, 123, 4 },
};
bool lagfx_blit_format_info(VkFormat vf, lagfx_blit_fmt_t *o) {
    const int f = (int)vf;
    lagfx_blit_fmt_t r = { 1, 1, 0, VK_IMAGE_ASPECT_COLOR_BIT, false };
    for (unsigned i = 0; i < sizeof k_color / sizeof k_color[0]; i++) if (f >= k_color[i].lo && f <= k_color[i].hi) { r.bytes = k_color[i].bytes; goto done; }
    r.aspects = VK_IMAGE_ASPECT_DEPTH_BIT;
    switch (f) {
    case VK_FORMAT_D16_UNORM: r.bytes = 2; goto done;
    case VK_FORMAT_X8_D24_UNORM_PACK32: case VK_FORMAT_D32_SFLOAT: r.bytes = 4; goto done;
    case VK_FORMAT_S8_UINT: r.bytes = 1; r.aspects = VK_IMAGE_ASPECT_STENCIL_BIT; goto done;
    case VK_FORMAT_D16_UNORM_S8_UINT: r.bytes = 3; r.aspects |= VK_IMAGE_ASPECT_STENCIL_BIT; goto done;
    case VK_FORMAT_D24_UNORM_S8_UINT: r.bytes = 4; r.aspects |= VK_IMAGE_ASPECT_STENCIL_BIT; goto done;
    case VK_FORMAT_D32_SFLOAT_S8_UINT: r.bytes = 5; r.aspects |= VK_IMAGE_ASPECT_STENCIL_BIT; goto done;
    default: break;
    }
    r.aspects = VK_IMAGE_ASPECT_COLOR_BIT; r.block_w = r.block_h = 4; r.compressed = true;
    if (f >= 131 && f <= 134) r.bytes = 8;                       /* BC1 RGB / RGBA */
    else if (f >= 135 && f <= 138) r.bytes = 16;                 /* BC2, BC3 */
    else if (f >= 139 && f <= 140) r.bytes = 8;                  /* BC4 */
    else if (f >= 141 && f <= 146) r.bytes = 16;                 /* BC5, BC6H, BC7 */
    else if (f >= 147 && f <= 150) r.bytes = 8;                  /* ETC2 RGB, RGB + A1 */
    else if (f >= 151 && f <= 152) r.bytes = 16;                 /* ETC2 RGBA8 */
    else if (f >= 153 && f <= 154) r.bytes = 8;                  /* EAC R11 */
    else if (f >= 155 && f <= 156) r.bytes = 16;                 /* EAC RG11 */
    else if (f >= 157 && f <= 184) {                             /* ASTC LDR: UNORM, SRGB pairs in the order 4x4 5x4 5x5 6x5 6x6 8x5 8x6 8x8 10x5 10x6 10x8 10x10 12x10 12x12 */
        static const uint8_t bw[14] = { 4, 5, 5, 6, 6, 8, 8, 8, 10, 10, 10, 10, 12, 12 }, bh[14] = { 4, 4, 5, 5, 6, 5, 6, 8, 5, 6, 8, 10, 10, 12 };
        r.block_w = bw[(f - 157) / 2]; r.block_h = bh[(f - 157) / 2]; r.bytes = 16;
    } else if (f >= 1000066000 && f <= 1000066013) {            /* ASTC HDR (SFLOAT_BLOCK_EXT), one per block size in the same order */
        static const uint8_t bw[14] = { 4, 5, 5, 6, 6, 8, 8, 8, 10, 10, 10, 10, 12, 12 }, bh[14] = { 4, 4, 5, 5, 6, 5, 6, 8, 5, 6, 8, 10, 10, 12 };
        r.block_w = bw[f - 1000066000]; r.block_h = bh[f - 1000066000]; r.bytes = 16;
    } else return false;
done:
    if (o) *o = r;
    return true;
}
uint32_t lagfx_blit_aspect_bytes(VkFormat f, VkImageAspectFlagBits a) {
    lagfx_blit_fmt_t fi; if (!lagfx_blit_format_info(f, &fi) || (a & (a - 1u)) || !(fi.aspects & a)) return 0;
    if (a == VK_IMAGE_ASPECT_COLOR_BIT) return fi.bytes;
    if (a == VK_IMAGE_ASPECT_STENCIL_BIT) return 1;
    switch (f) { case VK_FORMAT_D16_UNORM: case VK_FORMAT_D16_UNORM_S8_UINT: return 2; default: return 4; }   /* D24 occupies 4 bytes in a buffer copy */
}

static uint32_t lvl(uint32_t v, uint32_t l) { v >>= l < 31 ? l : 31; return v ? v : 1u; }
static uint64_t cdiv(uint64_t a, uint64_t b) { return (a + b - 1) / b; }
static bool img_ok(const lagfx_blit_image_t *i) {
    if (!i || !i->image || !i->width || !i->height) return false;
    if (i->type == VK_IMAGE_TYPE_2D) return i->depth <= 1;
    return i->type == VK_IMAGE_TYPE_3D && i->depth >= 1 && i->array_layers <= 1;
}
static uint32_t nlev(const lagfx_blit_image_t *i) { return i->mip_levels ? i->mip_levels : 1; }
static uint32_t nlay(const lagfx_blit_image_t *i) { return i->array_layers ? i->array_layers : 1; }
static bool layout_xfer_ok(VkImageLayout l, bool dst) {
    return l == VK_IMAGE_LAYOUT_GENERAL || l == (dst ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
}
/* region [o, o+s) of one level must lie in the level; blocks: o aligned, s aligned unless it ends at the level edge */
static lagfx_blit_status_t region_ok(const lagfx_blit_image_t *i, const lagfx_blit_fmt_t *f, uint32_t level, const uint32_t o[3], const uint32_t s[3]) {
    const uint32_t ext[3] = { lvl(i->width, level), lvl(i->height, level), i->type == VK_IMAGE_TYPE_3D ? lvl(i->depth, level) : 1u };
    for (int k = 0; k < 3; k++) if (!s[k] || (uint64_t)o[k] + s[k] > ext[k]) return LAGFX_BLIT_REFUSED_BOUNDS;
    const uint32_t bl[3] = { f->block_w, f->block_h, 1 };
    for (int k = 0; k < 3; k++) if (o[k] % bl[k] || (s[k] % bl[k] && (uint64_t)o[k] + s[k] != ext[k])) return LAGFX_BLIT_REFUSED_ALIGN;
    return LAGFX_BLIT_OK;
}

/* ---------------------------------------------------------------- buffer <-> image ---------------------------------------------------------------- */
/* Validation + VkBufferImageCopy construction, no recording and no counter: shared by the recorder and by lagfx_blit_plan_buffer_image (callers that must interleave their own work
 * between "is it acceptable" and "record it", e.g. the ARM64 dispatcher's linear-texture pull). */
static lagfx_blit_status_t plan_bi(uint64_t buf_len, const lagfx_blit_image_t *img, VkImageLayout layout, bool to_image, const lagfx_blit_bufimg_t *r, VkBufferImageCopy *out) {
    if (!r || !img_ok(img) || !layout_xfer_ok(layout, to_image)) return LAGFX_BLIT_REFUSED_ARGS;
    if (img->samples > VK_SAMPLE_COUNT_1_BIT) return LAGFX_BLIT_REFUSED_SAMPLES;
    lagfx_blit_fmt_t f; if (!lagfx_blit_format_info(img->format, &f)) return LAGFX_BLIT_REFUSED_FORMAT;
    const VkImageAspectFlagBits asp = r->aspect ? r->aspect : VK_IMAGE_ASPECT_COLOR_BIT;
    const uint32_t tb = lagfx_blit_aspect_bytes(img->format, asp);
    if (!tb) return LAGFX_BLIT_REFUSED_ASPECT;
    const bool is3d = img->type == VK_IMAGE_TYPE_3D;
    const uint32_t cnt = r->slice_count ? r->slice_count : 1u;
    if (r->level >= nlev(img)) return LAGFX_BLIT_REFUSED_SUBRES;
    if (is3d ? (r->first_slice != 0 || cnt != 1) : ((uint64_t)r->first_slice + cnt > nlay(img) || r->size[2] != 1 || r->origin[2] != 0)) return LAGFX_BLIT_REFUSED_SUBRES;
    lagfx_blit_status_t st = region_ok(img, &f, r->level, r->origin, r->size);
    if (st) return st;
    if (r->buffer_offset % tb || (f.aspects & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) && r->buffer_offset % 4u)) return LAGFX_BLIT_REFUSED_ALIGN;
    const uint64_t bpr = r->bytes_per_row, bpi = r->bytes_per_image, wblocks = cdiv(r->size[0], f.block_w), hblocks = cdiv(r->size[1], f.block_h);
    const uint64_t planes = is3d ? r->size[2] : cnt;
    /* VUID-vkCmdCopyBufferToImage-bufferRowLength-09108 / -09109: the row pitch in BYTES and the image (slice) pitch in bytes must each be <= 2^31 - 1 (found by the old-vs-new test: a row pitch of
     * exactly 2^31 bytes was recorded as bufferRowLength * texel size = 2^31) */
    if (!bpr || bpr % tb || bpr / tb < wblocks || bpr > 0x7fffffffu || bpr / tb * f.block_w > 0x7fffffffu) return LAGFX_BLIT_REFUSED_PITCH;
    if (planes > 1 && (bpi < bpr * hblocks || bpi % bpr || bpi > 0x7fffffffu || bpi / bpr * f.block_h > 0x7fffffffu)) return LAGFX_BLIT_REFUSED_PITCH;
    unsigned __int128 end = (unsigned __int128)r->buffer_offset + (unsigned __int128)(planes - 1) * (planes > 1 ? bpi : 0) + (unsigned __int128)(hblocks - 1) * bpr + (unsigned __int128)wblocks * tb;
    if (end > buf_len) return LAGFX_BLIT_REFUSED_FIT;
    VkBufferImageCopy c = { .bufferOffset = r->buffer_offset, .bufferRowLength = (uint32_t)(bpr / tb * f.block_w), .bufferImageHeight = planes > 1 ? (uint32_t)(bpi / bpr * f.block_h) : 0,
        .imageSubresource = { asp, r->level, is3d ? 0u : r->first_slice, is3d ? 1u : cnt },
        .imageOffset = { (int32_t)r->origin[0], (int32_t)r->origin[1], (int32_t)r->origin[2] }, .imageExtent = { r->size[0], r->size[1], is3d ? r->size[2] : 1u } };
    if (out) *out = c;
    return LAGFX_BLIT_OK;
}
lagfx_blit_status_t lagfx_blit_plan_buffer_image(uint64_t buf_len, const lagfx_blit_image_t *img, VkImageLayout layout, bool to_image, const lagfx_blit_bufimg_t *r, VkBufferImageCopy *out) {
    return note(plan_bi(buf_len, img, layout, to_image, r, out));
}
lagfx_blit_status_t lagfx_blit_copy_buffer_image(VkCommandBuffer cb, VkBuffer buf, uint64_t buf_len, const lagfx_blit_image_t *img, VkImageLayout layout, bool to_image, const lagfx_blit_bufimg_t *r) {
    VkBufferImageCopy c;
    if (!cb || !buf) return note(LAGFX_BLIT_REFUSED_ARGS);
    lagfx_blit_status_t st = plan_bi(buf_len, img, layout, to_image, r, &c);
    if (st) return note(st);
    if (to_image) vkCmdCopyBufferToImage(cb, buf, img->image, layout, 1, &c);
    else vkCmdCopyImageToBuffer(cb, img->image, layout, buf, 1, &c);
    return note(LAGFX_BLIT_OK);
}

/* ---------------------------------------------------------------- image -> image ---------------------------------------------------------------- */
static bool fmt_compat(VkFormat a, VkFormat b, const lagfx_blit_fmt_t *fa, const lagfx_blit_fmt_t *fb) {
    if (a == b) return true;
    if ((fa->aspects | fb->aspects) & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) return false;
    if (fa->bytes != fb->bytes) return false;
    if (fa->compressed && fb->compressed) return ((int)a - 131) / 2 == ((int)b - 131) / 2;   /* UNORM / SRGB twins of one compressed family only */
    return true;                                                                                /* same texel / block size: copy-compatible class */
}
static bool boxes_meet(const uint32_t ao[3], const uint32_t bo[3], const uint32_t s[3]) {
    for (int k = 0; k < 3; k++) if (ao[k] >= bo[k] + s[k] || bo[k] >= ao[k] + s[k]) return false;
    return true;
}
static lagfx_blit_status_t plan_ii(const lagfx_blit_image_t *src, VkImageLayout sl, const lagfx_blit_image_t *dst, VkImageLayout dl, const lagfx_blit_imgimg_t *r, VkImageCopy rg[32], uint32_t *count) {
    if (!r || !img_ok(src) || !img_ok(dst) || !layout_xfer_ok(sl, false) || !layout_xfer_ok(dl, true) || src->type != dst->type) return LAGFX_BLIT_REFUSED_ARGS;
    if (src->samples > VK_SAMPLE_COUNT_1_BIT || dst->samples > VK_SAMPLE_COUNT_1_BIT) return LAGFX_BLIT_REFUSED_SAMPLES;
    lagfx_blit_fmt_t fs, fd;
    if (!lagfx_blit_format_info(src->format, &fs) || !lagfx_blit_format_info(dst->format, &fd) || !fmt_compat(src->format, dst->format, &fs, &fd)) return LAGFX_BLIT_REFUSED_FORMAT;
    VkImageAspectFlags asp = r->aspect ? r->aspect : VK_IMAGE_ASPECT_COLOR_BIT;
    if ((asp & ~fs.aspects) || (asp & ~fd.aspects)) return LAGFX_BLIT_REFUSED_ASPECT;
    const bool is3d = src->type == VK_IMAGE_TYPE_3D;
    const uint32_t cnt = r->slice_count ? r->slice_count : 1u, nl = r->level_count ? r->level_count : 1u;
    if (nl > 32u || (uint64_t)r->src_level + nl > nlev(src) || (uint64_t)r->dst_level + nl > nlev(dst)) return LAGFX_BLIT_REFUSED_SUBRES;
    if (is3d ? (r->src_first_slice || r->dst_first_slice || cnt != 1) : ((uint64_t)r->src_first_slice + cnt > nlay(src) || (uint64_t)r->dst_first_slice + cnt > nlay(dst))) return LAGFX_BLIT_REFUSED_SUBRES;
    if (!is3d && r->size[2] > 1) return LAGFX_BLIT_REFUSED_SUBRES;
    for (uint32_t i = 0; i < nl; i++) {
        uint32_t so[3] = { r->src_origin[0], r->src_origin[1], r->src_origin[2] }, dof[3] = { r->dst_origin[0], r->dst_origin[1], r->dst_origin[2] }, sz[3] = { r->size[0], r->size[1], r->size[2] };
        if (!is3d) so[2] = dof[2] = 0, sz[2] = 1;
        if (nl > 1) {   /* whole subresources: origins 0, extent = the source level */
            if (so[0] | so[1] | so[2] | dof[0] | dof[1] | dof[2]) return LAGFX_BLIT_REFUSED_ARGS;
            sz[0] = lvl(src->width, r->src_level + i), sz[1] = lvl(src->height, r->src_level + i), sz[2] = is3d ? lvl(src->depth, r->src_level + i) : 1u;
        }
        lagfx_blit_status_t st = region_ok(src, &fs, r->src_level + i, so, sz);
        if (st) return st;
        const uint32_t ds[3] = { (uint32_t)(cdiv(sz[0], fs.block_w) * fd.block_w), (uint32_t)(cdiv(sz[1], fs.block_h) * fd.block_h), sz[2] };   /* extent in destination texels */
        if (nl > 1) {   /* a whole source level must land in the whole destination level */
            if (lvl(dst->width, r->dst_level + i) != ds[0] || lvl(dst->height, r->dst_level + i) != ds[1] || (is3d && lvl(dst->depth, r->dst_level + i) != ds[2])) return LAGFX_BLIT_REFUSED_BOUNDS;
        }
        st = region_ok(dst, &fd, r->dst_level + i, dof, ds);
        if (st) return st;
        if (src->image == dst->image && r->src_level == r->dst_level && (is3d || ((uint64_t)r->src_first_slice < (uint64_t)r->dst_first_slice + cnt && (uint64_t)r->dst_first_slice < (uint64_t)r->src_first_slice + cnt))
            && boxes_meet(so, dof, sz)) return LAGFX_BLIT_REFUSED_OVERLAP;
        rg[i] = (VkImageCopy){ .srcSubresource = { asp, r->src_level + i, is3d ? 0u : r->src_first_slice, is3d ? 1u : cnt }, .srcOffset = { (int32_t)so[0], (int32_t)so[1], (int32_t)so[2] },
                               .dstSubresource = { asp, r->dst_level + i, is3d ? 0u : r->dst_first_slice, is3d ? 1u : cnt }, .dstOffset = { (int32_t)dof[0], (int32_t)dof[1], (int32_t)dof[2] },
                               .extent = { sz[0], sz[1], sz[2] } };
    }
    *count = nl;
    return LAGFX_BLIT_OK;
}
lagfx_blit_status_t lagfx_blit_plan_image(const lagfx_blit_image_t *src, VkImageLayout sl, const lagfx_blit_image_t *dst, VkImageLayout dl, const lagfx_blit_imgimg_t *r, VkImageCopy rg[32], uint32_t *count) {
    if (!rg || !count) return note(LAGFX_BLIT_REFUSED_ARGS);
    return note(plan_ii(src, sl, dst, dl, r, rg, count));
}
lagfx_blit_status_t lagfx_blit_copy_image(VkCommandBuffer cb, const lagfx_blit_image_t *src, VkImageLayout sl, const lagfx_blit_image_t *dst, VkImageLayout dl, const lagfx_blit_imgimg_t *r) {
    VkImageCopy rg[32]; uint32_t nl = 0;
    if (!cb) return note(LAGFX_BLIT_REFUSED_ARGS);
    lagfx_blit_status_t st = plan_ii(src, sl, dst, dl, r, rg, &nl);
    if (st) return note(st);
    vkCmdCopyImage(cb, src->image, sl, dst->image, dl, nl, rg);
    return note(LAGFX_BLIT_OK);
}

/* ---------------------------------------------------------------- buffers ---------------------------------------------------------------- */
lagfx_blit_status_t lagfx_blit_copy_buffer(VkCommandBuffer cb, VkBuffer src, uint64_t sl, uint64_t so, VkBuffer dst, uint64_t dl, uint64_t dof, uint64_t n) {
    if (!cb || !src || !dst) return note(LAGFX_BLIT_REFUSED_ARGS);
    if (!n) return note(LAGFX_BLIT_NOTHING_TO_DO);
    if (so > sl || n > sl - so || dof > dl || n > dl - dof) return note(LAGFX_BLIT_REFUSED_FIT);
    if (src == dst && so < dof + n && dof < so + n) return note(LAGFX_BLIT_REFUSED_OVERLAP);
    VkBufferCopy c = { so, dof, n };
    vkCmdCopyBuffer(cb, src, dst, 1, &c);
    return note(LAGFX_BLIT_OK);
}
lagfx_blit_status_t lagfx_blit_fill_buffer(VkCommandBuffer cb, VkBuffer buf, uint64_t len, uint64_t off, uint64_t n, uint32_t pattern) {
    if (!cb || !buf) return note(LAGFX_BLIT_REFUSED_ARGS);
    if (!n) return note(LAGFX_BLIT_NOTHING_TO_DO);
    if (off > len || n > len - off) return note(LAGFX_BLIT_REFUSED_FIT);
    if ((off | n) & 3u) return note(LAGFX_BLIT_REFUSED_ALIGN);
    vkCmdFillBuffer(cb, buf, off, n, pattern);
    return note(LAGFX_BLIT_OK);
}

/* ---------------------------------------------------------------- resolve ---------------------------------------------------------------- */
lagfx_blit_status_t lagfx_blit_resolve_image(VkCommandBuffer cb, const lagfx_blit_image_t *src, VkImageLayout sl, const lagfx_blit_image_t *dst, VkImageLayout dl, const lagfx_blit_resolve_t *r) {
    if (!cb || !r || !img_ok(src) || !img_ok(dst) || !layout_xfer_ok(sl, false) || !layout_xfer_ok(dl, true) || src->type != VK_IMAGE_TYPE_2D || dst->type != VK_IMAGE_TYPE_2D) return note(LAGFX_BLIT_REFUSED_ARGS);
    if (src->samples <= VK_SAMPLE_COUNT_1_BIT || (dst->samples > VK_SAMPLE_COUNT_1_BIT)) return note(LAGFX_BLIT_REFUSED_SAMPLES);
    lagfx_blit_fmt_t f;
    if (src->format != dst->format || !lagfx_blit_format_info(src->format, &f)) return note(LAGFX_BLIT_REFUSED_FORMAT);
    if (f.aspects != VK_IMAGE_ASPECT_COLOR_BIT || f.compressed) return note(LAGFX_BLIT_REFUSED_ASPECT);   /* vkCmdResolveImage resolves colour only */
    const uint32_t n = r->layer_count ? r->layer_count : 1u;
    if (r->src_level >= nlev(src) || r->dst_level >= nlev(dst) || (uint64_t)r->src_first_slice + n > nlay(src) || (uint64_t)r->dst_first_slice + n > nlay(dst)) return note(LAGFX_BLIT_REFUSED_SUBRES);
    const uint32_t s3[3] = { r->size[0], r->size[1], 1 }, so[3] = { r->src_origin[0], r->src_origin[1], 0 }, dofs[3] = { r->dst_origin[0], r->dst_origin[1], 0 };
    lagfx_blit_status_t st = region_ok(src, &f, r->src_level, so, s3);
    if (!st) st = region_ok(dst, &f, r->dst_level, dofs, s3);
    if (st) return note(st);
    VkImageResolve c = { .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, r->src_level, r->src_first_slice, n }, .srcOffset = { (int32_t)so[0], (int32_t)so[1], 0 },
                         .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, r->dst_level, r->dst_first_slice, n }, .dstOffset = { (int32_t)dofs[0], (int32_t)dofs[1], 0 }, .extent = { s3[0], s3[1], 1 } };
    vkCmdResolveImage(cb, src->image, sl, dst->image, dl, 1, &c);
    return note(LAGFX_BLIT_OK);
}

/* ---------------------------------------------------------------- synchronize / host visibility ---------------------------------------------------------------- */
void lagfx_blit_synchronize(VkCommandBuffer cb) {
    if (!cb) return;
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}
lagfx_blit_status_t lagfx_blit_optimize_contents(void) { return LAGFX_BLIT_OK; }

bool lagfx_blit_mapped_range(uint64_t off, uint64_t n, uint64_t alloc, uint64_t atom, bool coherent, uint64_t *oo, uint64_t *on) {
    if (coherent || !n || off >= alloc || n > alloc - off) return false;
    if (!atom) atom = 1;
    uint64_t a = off / atom * atom, e = cdiv(off + n, atom) * atom;
    if (e >= alloc) e = alloc;
    if (oo) *oo = a;
    if (on) *on = e == alloc ? VK_WHOLE_SIZE : e - a;
    return true;
}
static VkResult range_call(VkDevice dev, VkDeviceMemory mem, uint64_t off, uint64_t n, uint64_t alloc, uint64_t atom, bool coh, bool inval) {
    uint64_t o, s;
    if (!lagfx_blit_mapped_range(off, n, alloc, atom, coh, &o, &s)) return VK_SUCCESS;
    VkMappedMemoryRange mr = { .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = mem, .offset = o, .size = s };
    return inval ? vkInvalidateMappedMemoryRanges(dev, 1, &mr) : vkFlushMappedMemoryRanges(dev, 1, &mr);
}
VkResult lagfx_blit_invalidate_for_host(VkDevice d, VkDeviceMemory m, uint64_t o, uint64_t n, uint64_t a, uint64_t at, bool c) { return range_call(d, m, o, n, a, at, c, true); }
VkResult lagfx_blit_flush_from_host(VkDevice d, VkDeviceMemory m, uint64_t o, uint64_t n, uint64_t a, uint64_t at, bool c) { return range_call(d, m, o, n, a, at, c, false); }

/* ---------------------------------------------------------------- dependency planner ---------------------------------------------------------------- */
const char *lagfx_dom_name(lagfx_dom_t d) { static const char *n[] = { "none", "render", "compute", "blit", "host" }; return (unsigned)d < LAGFX_DOM_COUNT ? n[d] : "?"; }
void lagfx_dom_masks(lagfx_dom_t d, VkPipelineStageFlags *ws, VkAccessFlags *wa, VkPipelineStageFlags *rs, VkAccessFlags *ra) {
    VkPipelineStageFlags w = 0, rd = 0; VkAccessFlags wacc = 0, racc = 0;
    switch (d) {
    case LAGFX_DOM_RENDER:
        w = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        wacc = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        rd = w | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
        racc = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
               VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
        break;
    case LAGFX_DOM_COMPUTE:
        w = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT; wacc = VK_ACCESS_SHADER_WRITE_BIT;
        rd = w | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT; racc = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        break;
    case LAGFX_DOM_BLIT: w = rd = VK_PIPELINE_STAGE_TRANSFER_BIT; wacc = VK_ACCESS_TRANSFER_WRITE_BIT; racc = VK_ACCESS_TRANSFER_READ_BIT; break;
    case LAGFX_DOM_HOST: w = rd = VK_PIPELINE_STAGE_HOST_BIT; wacc = VK_ACCESS_HOST_WRITE_BIT; racc = VK_ACCESS_HOST_READ_BIT; break;
    default: break;
    }
    if (ws) *ws = w;
    if (wa) *wa = wacc;
    if (rs) *rs = rd;
    if (ra) *ra = racc;
}
bool lagfx_sync_plan(lagfx_dom_t prev, bool prev_wrote, lagfx_dom_t next, lagfx_sync_masks_t *o) {
    if (prev == LAGFX_DOM_NONE || next == LAGFX_DOM_NONE || (unsigned)prev >= LAGFX_DOM_COUNT || (unsigned)next >= LAGFX_DOM_COUNT) return false;
    VkPipelineStageFlags pws, prs, nws, nrs; VkAccessFlags pwa, pra, nwa, nra;
    lagfx_dom_masks(prev, &pws, &pwa, &prs, &pra); lagfx_dom_masks(next, &nws, &nwa, &nrs, &nra);
    o->src_stage = prs; o->src_access = prev_wrote ? pwa : 0;
    o->dst_stage = nrs | nws; o->dst_access = nra | nwa;
    if (next == LAGFX_DOM_HOST) o->dst_access = VK_ACCESS_HOST_READ_BIT;   /* the host side only reads back what the GPU wrote */
    return true;
}
void lagfx_sync_init(lagfx_sync_t *s) { memset(s, 0, sizeof *s); }
static bool enter(lagfx_sync_t *s, VkCommandBuffer cb, lagfx_dom_t next, bool will_write, VkImage img, const VkImageSubresourceRange *rg, VkImageLayout ol, VkImageLayout nl) {
    lagfx_sync_masks_t m; bool emitted = false;
    const bool layout = img != VK_NULL_HANDLE && ol != nl;
    bool have = lagfx_sync_plan(s->cur, s->wrote, next, &m);
    if (!have && layout && next != LAGFX_DOM_NONE && (unsigned)next < LAGFX_DOM_COUNT) {   /* first use of an image: only its layout change, nothing to wait for */
        VkPipelineStageFlags nws, nrs; VkAccessFlags nwa, nra;
        lagfx_dom_masks(next, &nws, &nwa, &nrs, &nra);
        m = (lagfx_sync_masks_t){ VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, nrs | nws, 0, nra | nwa };
        have = true;
    }
    if (have) {
        if (s->nrec < LAGFX_SYNC_LOG_MAX) s->rec[s->nrec++] = (lagfx_sync_rec_t){ s->cur, next, m.src_access || m.dst_access, m, layout ? ol : VK_IMAGE_LAYOUT_UNDEFINED, layout ? nl : VK_IMAGE_LAYOUT_UNDEFINED, layout };
        s->nbarriers++; emitted = true;
        if (cb != VK_NULL_HANDLE) {
            VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = m.src_access, .dstAccessMask = m.dst_access };
            VkImageMemoryBarrier ib = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = m.src_access, .dstAccessMask = m.dst_access, .oldLayout = ol, .newLayout = nl,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = rg ? *rg : (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            const bool mem = m.src_access || m.dst_access;
            vkCmdPipelineBarrier(cb, m.src_stage, m.dst_stage, 0, mem && !layout ? 1 : 0, &mb, 0, NULL, layout ? 1 : 0, &ib);
        }
    }
    s->cur = next; s->wrote = will_write;
    return emitted;
}
bool lagfx_sync_enter(lagfx_sync_t *s, VkCommandBuffer cb, lagfx_dom_t next, bool will_write) { return s && enter(s, cb, next, will_write, VK_NULL_HANDLE, NULL, 0, 0); }
bool lagfx_sync_enter_image(lagfx_sync_t *s, VkCommandBuffer cb, lagfx_dom_t next, bool w, VkImage img, const VkImageSubresourceRange *rg, VkImageLayout ol, VkImageLayout nl) {
    return s && enter(s, cb, next, w, img, rg, ol, nl);
}
VkImageLayout lagfx_sync_layout_for(lagfx_use_t u) {
    switch (u) {
    case LAGFX_USE_COLOR_ATTACH: return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    case LAGFX_USE_DEPTH_ATTACH: return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    case LAGFX_USE_SAMPLED: return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    case LAGFX_USE_XFER_SRC: return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    case LAGFX_USE_XFER_DST: return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    default: return VK_IMAGE_LAYOUT_GENERAL;   /* storage image, host read */
    }
}
#else
typedef int lagfx_blit_ops_unused_t;
#endif
