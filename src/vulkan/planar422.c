/* SPDX-License-Identifier: MIT */
/* '422f' bi-planar surfaces as two device images. See planar422.h. */
#include "planar422.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static void say(char *why, size_t cap, const char *s) { if (why && cap) snprintf(why, cap, "%s", s); }

static bool mul_ovf(uint64_t a, uint64_t b, uint64_t *r) { return __builtin_mul_overflow(a, b, r); }
static bool add_ovf(uint64_t a, uint64_t b, uint64_t *r) { return __builtin_add_overflow(a, b, r); }

/* last byte + 1 of a plane's payload: off + pitch * (rows - 1) + row_bytes; false on overflow */
static bool plane_end(const lagfx_p422_layout_t *l, uint32_t plane, uint64_t *end) {
    const uint64_t off = plane == LAGFX_P422_Y ? l->y_off : l->c_off, pitch = plane == LAGFX_P422_Y ? l->y_pitch : l->c_pitch;
    uint64_t t;
    if (mul_ovf(pitch, (uint64_t)l->height - 1u, &t) || add_ovf(off, t, &t) || add_ovf(t, lagfx_p422_row_bytes(l, plane), end)) return false;
    return true;
}

int lagfx_p422_layout_check(const lagfx_p422_layout_t *l, char *why, size_t why_cap) {
    if (!l || !l->width || !l->height || l->width > 8192u || l->height > 8192u) { say(why, why_cap, "size outside 1..8192"); return LAGFX_P422_BAD_SIZE; }
    if (l->y_pitch < lagfx_p422_row_bytes(l, LAGFX_P422_Y) || l->c_pitch < lagfx_p422_row_bytes(l, LAGFX_P422_CBCR)) { say(why, why_cap, "pitch smaller than a row's payload"); return LAGFX_P422_BAD_PITCH; }
    uint64_t ye, ce;
    if (!plane_end(l, LAGFX_P422_Y, &ye) || !plane_end(l, LAGFX_P422_CBCR, &ce) || ye > l->alloc || ce > l->alloc) { say(why, why_cap, "a plane lies outside the allocation"); return LAGFX_P422_BAD_BOUNDS; }
    if (l->y_off < ce && l->c_off < ye) { say(why, why_cap, "the planes overlap"); return LAGFX_P422_BAD_OVERLAP; }
    return LAGFX_P422_OK;
}

bool lagfx_p422_layout_build(lagfx_p422_layout_mode_t mode, uint32_t width, uint32_t height, uint64_t first, uint64_t row, uint64_t alloc_end, lagfx_p422_layout_t *l) {
    if (!l) return false;
    memset(l, 0, sizeof *l);
    lagfx_p422_layout_t t = { .width = width, .height = height, .y_off = first, .y_pitch = row, .c_pitch = row, .alloc = alloc_end };
    if (mode == LAGFX_P422_LAYOUT_CONSISTENT) {
        uint64_t yb;
        if (mul_ovf(row, height, &yb) || add_ovf(first, yb, &t.c_off)) return false;   /* packed: CbCr directly behind the full Y plane */
    } else {
        t.c_off = lagfx_p422_cbcr_offset(lagfx_p422_cbcr_mode_from_env(), first, row, width, height, alloc_end, NULL);
    }
    if (lagfx_p422_layout_check(&t, NULL, 0) != LAGFX_P422_OK) return false;
    *l = t;
    return true;
}
lagfx_p422_layout_mode_t lagfx_p422_layout_mode_from_env(void) {
    const char *e = getenv("LAGFX_422F_LAYOUT");
    return e && (!strcmp(e, "consistent") || !strcmp(e, "data")) ? LAGFX_P422_LAYOUT_CONSISTENT : LAGFX_P422_LAYOUT_DEFAULT;
}

lagfx_p422_csc_t lagfx_p422_csc_from_env(void) {
    lagfx_p422_csc_t c = { LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL };
    const char *m = getenv("LAGFX_422F_MATRIX"), *r = getenv("LAGFX_422F_RANGE");
    if (m && !strcmp(m, "709")) c.matrix = LAGFX_P422_BT709;
    if (r && !strcmp(r, "video")) c.range = LAGFX_P422_RANGE_VIDEO;
    return c;
}
static uint8_t clamp8(float v) { return v <= 0.f ? 0u : v >= 255.f ? 255u : (uint8_t)(v + 0.5f); }
void lagfx_p422_yuv_to_rgb8(const lagfx_p422_csc_t *c, uint8_t y, uint8_t cb, uint8_t cr, uint8_t rgb[3]) {
    float fy = (float)y, fcb = (float)cb - 128.f, fcr = (float)cr - 128.f;
    if (c && c->range == LAGFX_P422_RANGE_VIDEO) fy = (fy - 16.f) * (255.f / 219.f), fcb *= 255.f / 224.f, fcr *= 255.f / 224.f;
    const bool b709 = c && c->matrix == LAGFX_P422_BT709;
    const float kr = b709 ? 1.5748f : 1.402f, kgb = b709 ? 0.187324f : 0.344136f, kgr = b709 ? 0.468124f : 0.714136f, kb = b709 ? 1.8556f : 1.772f;
    rgb[0] = clamp8(fy + kr * fcr);
    rgb[1] = clamp8(fy - kgb * fcb - kgr * fcr);
    rgb[2] = clamp8(fy + kb * fcb);
}
bool lagfx_p422_convert_rgba8(const lagfx_p422_csc_t *c, uint32_t width, uint32_t height, const uint8_t *yt, const uint8_t *ct, bool bgra, uint8_t *out) {
    if (!width || !height || !yt || !ct || !out) return false;
    const size_t cw = lagfx_p422_chroma_width(width);
    for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < width; x++) {
            const uint8_t *cc = ct + ((size_t)y * cw + x / 2u) * 2u;
            uint8_t rgb[3]; lagfx_p422_yuv_to_rgb8(c, yt[(size_t)y * width + x], cc[0], cc[1], rgb);
            uint8_t *o = out + ((size_t)y * width + x) * 4u;
            o[0] = bgra ? rgb[2] : rgb[0], o[1] = rgb[1], o[2] = bgra ? rgb[0] : rgb[2], o[3] = 255u;
        }
    return true;
}
bool lagfx_p422_read_rgba8(lagfx_p422_rw_fn rw, void *ctx, const lagfx_p422_layout_t *l, const lagfx_p422_csc_t *c, bool bgra, uint8_t *out, size_t out_bytes) {
    if (!rw || !l || !out || lagfx_p422_layout_check(l, NULL, 0) != LAGFX_P422_OK || out_bytes < (size_t)l->width * l->height * 4u) return false;
    uint8_t *yt = malloc((size_t)l->width * l->height), *ct = malloc((size_t)lagfx_p422_row_bytes(l, LAGFX_P422_CBCR) * l->height);
    bool ok = yt && ct && lagfx_p422_xfer_plane(rw, ctx, l, LAGFX_P422_Y, yt, false) && lagfx_p422_xfer_plane(rw, ctx, l, LAGFX_P422_CBCR, ct, false) &&
              lagfx_p422_convert_rgba8(c, l->width, l->height, yt, ct, bgra, out);
    free(yt); free(ct);
    return ok;
}

lagfx_p422_chroma_t lagfx_p422_chroma_from_env(void) { const char *e = getenv("LAGFX_422F_CHROMA"); return e && !strcmp(e, "linear") ? LAGFX_P422_CHROMA_LINEAR : LAGFX_P422_CHROMA_NEAREST; }
int lagfx_p422_rgb541_mode(void) { const char *e = getenv("LAGFX_422F_RGB541"); return !e ? 0 : !strcmp(e, "1") ? 1 : !strcmp(e, "raw") ? 2 : 0; }
bool lagfx_p422_rgb541_enabled(void) { return lagfx_p422_rgb541_mode() != 0; }
/* RAW: the kernel (VTMTSComputeFunction) forms (g, b - .5, r - .5) and converts itself, so a sample must carry the unconverted (Cr, Y, Cb); nothing here depends on range / matrix. */
bool lagfx_p422_raw_rows(lagfx_p422_chroma_t chroma, uint32_t width, uint32_t height, const uint8_t *yp, size_t y_stride, const uint8_t *cp, size_t c_stride, bool bgra, uint8_t *out, size_t out_stride) {
    const uint32_t cw = lagfx_p422_chroma_width(width), pairs = width / 2u;
    if (!width || !height || !yp || !cp || !out || y_stride < width || c_stride < 2u * (size_t)cw || out_stride < 4u * (size_t)width) return false;
    const int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
    const bool lin = chroma == LAGFX_P422_CHROMA_LINEAR;
    for (uint32_t row = 0; row < height; row++) {
        const uint8_t *y = yp + (size_t)row * y_stride, *cc = cp + (size_t)row * c_stride;
        uint8_t *o = out + (size_t)row * out_stride;
        for (uint32_t k = 0; k < pairs; k++, y += 2, cc += 2, o += 8) {
            const uint32_t cb = cc[0], cr = cc[1];
            o[ri] = (uint8_t)cr, o[1] = y[0], o[bi] = (uint8_t)cb, o[3] = 255u;
            if (lin && k + 1u < cw) o[4 + ri] = (uint8_t)((cr + cc[3] + 1u) >> 1), o[5] = y[1], o[4 + bi] = (uint8_t)((cb + cc[2] + 1u) >> 1);
            else o[4 + ri] = (uint8_t)cr, o[5] = y[1], o[4 + bi] = (uint8_t)cb;
            o[7] = 255u;
        }
        if (width & 1u) o[ri] = cc[1], o[1] = y[0], o[bi] = cc[0], o[3] = 255u;
    }
    return true;
}

/* The format-541 conversion (planar422.h): 16.16 fixed point through tables, so the inner loop is two table sums and a clamp per channel. ty carries the rounding half. */
typedef struct { int32_t ty[256], cr_r[256], cb_g[256], cr_g[256], cb_b[256]; } p422_lut_t;
static void lut_build(const lagfx_p422_csc_t *c, p422_lut_t *t) {
    const bool video = c && c->range == LAGFX_P422_RANGE_VIDEO, b709 = c && c->matrix == LAGFX_P422_BT709;
    const double kr = b709 ? 1.5748 : 1.402, kgb = b709 ? 0.187324 : 0.344136, kgr = b709 ? 0.468124 : 0.714136, kb = b709 ? 1.8556 : 1.772;   /* the constants of lagfx_p422_yuv_to_rgb8 */
    const double ys = video ? 255.0 / 219.0 : 1.0, cs = video ? 255.0 / 224.0 : 1.0;
    for (int i = 0; i < 256; i++) {
        const double fy = ((double)i - (video ? 16.0 : 0.0)) * ys, fc = ((double)i - 128.0) * cs;
        t->ty[i] = (int32_t)lround(fy * 65536.0) + 32768;
        t->cr_r[i] = (int32_t)lround(kr * fc * 65536.0), t->cb_g[i] = (int32_t)lround(-kgb * fc * 65536.0), t->cr_g[i] = (int32_t)lround(-kgr * fc * 65536.0), t->cb_b[i] = (int32_t)lround(kb * fc * 65536.0);
    }
}
static inline uint8_t fx8(int32_t v) { return v <= 0 ? 0u : v >= (255 << 16) ? 255u : (uint8_t)(v >> 16); }
static inline void px541(const p422_lut_t *t, uint8_t y, uint32_t cb, uint32_t cr, int ri, int bi, uint8_t *o) {
    const int32_t fy = t->ty[y];
    o[ri] = fx8(fy + t->cr_r[cr]), o[1] = fx8(fy + t->cb_g[cb] + t->cr_g[cr]), o[bi] = fx8(fy + t->cb_b[cb]), o[3] = 255u;
}
bool lagfx_p422_convert_rows(const lagfx_p422_csc_t *c, lagfx_p422_chroma_t chroma, uint32_t width, uint32_t height, const uint8_t *yp, size_t y_stride, const uint8_t *cp, size_t c_stride,
                             bool bgra, uint8_t *out, size_t out_stride) {
    const uint32_t cw = lagfx_p422_chroma_width(width), pairs = width / 2u;   /* pairs: chroma samples that cover two pixels (an odd width leaves one sample with a single pixel) */
    if (!width || !height || !yp || !cp || !out || y_stride < width || c_stride < 2u * (size_t)cw || out_stride < 4u * (size_t)width) return false;
    p422_lut_t t; lut_build(c, &t);
    const int ri = bgra ? 2 : 0, bi = bgra ? 0 : 2;
    const bool lin = chroma == LAGFX_P422_CHROMA_LINEAR;
    for (uint32_t row = 0; row < height; row++) {
        const uint8_t *y = yp + (size_t)row * y_stride, *cc = cp + (size_t)row * c_stride;
        uint8_t *o = out + (size_t)row * out_stride;
        for (uint32_t k = 0; k < pairs; k++, y += 2, cc += 2, o += 8) {
            const uint32_t cb = cc[0], cr = cc[1];
            px541(&t, y[0], cb, cr, ri, bi, o);
            if (lin && k + 1u < cw) px541(&t, y[1], (cb + cc[2] + 1u) >> 1, (cr + cc[3] + 1u) >> 1, ri, bi, o + 4);   /* odd pixel: midway between sample k and k + 1 */
            else px541(&t, y[1], cb, cr, ri, bi, o + 4);
        }
        if (width & 1u) px541(&t, y[0], cc[0], cc[1], ri, bi, o);   /* the last (even) pixel of an odd width sits on its own sample */
    }
    return true;
}

bool lagfx_p422_xfer_plane(lagfx_p422_rw_fn rw, void *ctx, const lagfx_p422_layout_t *l, uint32_t plane, uint8_t *tight, bool to_guest) {
    if (!rw || !l || !tight || plane > LAGFX_P422_CBCR || lagfx_p422_layout_check(l, NULL, 0) != LAGFX_P422_OK) return false;
    const uint64_t off = plane == LAGFX_P422_Y ? l->y_off : l->c_off, pitch = plane == LAGFX_P422_Y ? l->y_pitch : l->c_pitch, rb = lagfx_p422_row_bytes(l, plane);
    for (uint32_t y = 0; y < l->height; y++)
        if (!rw(ctx, off + (uint64_t)y * pitch, rb, tight + (size_t)y * rb, to_guest)) return false;
    return true;
}

#ifdef LAGFX_HAVE_VULKAN
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; VkBuffer stage; VkDeviceMemory smem; uint8_t *map; uint64_t bytes; bool storage, inited; } plane_t;
struct lagfx_p422 {
    VkPhysicalDevice pd; VkDevice dev; VkQueue q; uint32_t qf;
    lagfx_p422_layout_t l; plane_t pl[2]; uint32_t dirty;
};
static const VkFormat k_fmt[2] = { VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM };

static uint32_t mem_type(VkPhysicalDevice pd, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return ~0u;
}
static void plane_destroy(lagfx_p422_t *p, plane_t *pl) {
    if (pl->map) vkUnmapMemory(p->dev, pl->smem);
    if (pl->view) vkDestroyImageView(p->dev, pl->view, NULL);
    if (pl->img) vkDestroyImage(p->dev, pl->img, NULL);
    if (pl->mem) vkFreeMemory(p->dev, pl->mem, NULL);
    if (pl->stage) vkDestroyBuffer(p->dev, pl->stage, NULL);
    if (pl->smem) vkFreeMemory(p->dev, pl->smem, NULL);
    memset(pl, 0, sizeof *pl);
}
static bool plane_make(lagfx_p422_t *p, uint32_t i, const lagfx_p422_layout_t *l, char *why, size_t cap) {
    plane_t *pl = &p->pl[i];
    const uint32_t w = i == LAGFX_P422_Y ? l->width : lagfx_p422_chroma_width(l->width), h = l->height;
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(p->pd, k_fmt[i], &fp);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((fp.optimalTilingFeatures & need) != need) { say(why, cap, "plane format cannot be sampled and transferred on this device"); return false; }
    VkImageUsageFlags u = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) u |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    pl->storage = (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
    if (pl->storage) u |= VK_IMAGE_USAGE_STORAGE_BIT;
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = k_fmt[i], .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u, .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    if (vkCreateImage(p->dev, &ci, NULL, &pl->img) != VK_SUCCESS) { pl->img = VK_NULL_HANDLE; say(why, cap, "vkCreateImage failed"); return false; }
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(p->dev, pl->img, &mr);
    uint32_t mt = mem_type(p->pd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT); if (mt == ~0u) mt = mem_type(p->pd, mr.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
    if (mt == ~0u || vkAllocateMemory(p->dev, &ai, NULL, &pl->mem) != VK_SUCCESS) { pl->mem = VK_NULL_HANDLE; say(why, cap, "image memory allocation failed"); return false; }
    if (vkBindImageMemory(p->dev, pl->img, pl->mem, 0) != VK_SUCCESS) { say(why, cap, "bind failed"); return false; }
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = pl->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = k_fmt[i],
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    if (vkCreateImageView(p->dev, &vi, NULL, &pl->view) != VK_SUCCESS) { pl->view = VK_NULL_HANDLE; say(why, cap, "view failed"); return false; }
    pl->bytes = (uint64_t)w * h * (i == LAGFX_P422_Y ? 1u : 2u);
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = pl->bytes, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    if (vkCreateBuffer(p->dev, &bi, NULL, &pl->stage) != VK_SUCCESS) { pl->stage = VK_NULL_HANDLE; say(why, cap, "staging buffer failed"); return false; }
    vkGetBufferMemoryRequirements(p->dev, pl->stage, &mr);
    VkMemoryAllocateInfo sa = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
        .memoryTypeIndex = mem_type(p->pd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    void *m = NULL;
    if (sa.memoryTypeIndex == ~0u || vkAllocateMemory(p->dev, &sa, NULL, &pl->smem) != VK_SUCCESS) { pl->smem = VK_NULL_HANDLE; say(why, cap, "staging memory failed"); return false; }
    if (vkBindBufferMemory(p->dev, pl->stage, pl->smem, 0) != VK_SUCCESS || vkMapMemory(p->dev, pl->smem, 0, VK_WHOLE_SIZE, 0, &m) != VK_SUCCESS) { say(why, cap, "staging map failed"); return false; }
    pl->map = m;
    return true;
}

/* one-shot: record, submit, wait */
typedef void (*rec_fn)(VkCommandBuffer cb, void *u);
static bool one_shot(lagfx_p422_t *p, rec_fn rec, void *u) {
    VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, .queueFamilyIndex = p->qf };
    VkCommandPool pool; if (vkCreateCommandPool(p->dev, &pi, NULL, &pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; bool ok = false;
    if (vkAllocateCommandBuffers(p->dev, &ai, &cb) == VK_SUCCESS) {
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        if (vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS) {
            rec(cb, u);
            if (vkEndCommandBuffer(cb) == VK_SUCCESS) {
                VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
                ok = vkQueueSubmit(p->q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(p->q) == VK_SUCCESS;
            }
        }
    }
    vkDestroyCommandPool(p->dev, pool, NULL);
    return ok;
}
static void to_general(VkCommandBuffer cb, VkImage img, VkImageLayout from) {
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        .oldLayout = from, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static void mem_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier m = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &m, 0, NULL, 0, NULL);
}
typedef struct { lagfx_p422_t *p; uint32_t plane; bool up; const float *v; } xfer_job_t;
static VkExtent3D plane_extent(const lagfx_p422_t *p, uint32_t plane) { return (VkExtent3D){ plane == LAGFX_P422_Y ? p->l.width : lagfx_p422_chroma_width(p->l.width), p->l.height, 1 }; }
static void rec_xfer(VkCommandBuffer cb, void *u) {
    xfer_job_t *j = u; plane_t *pl = &j->p->pl[j->plane];
    VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = plane_extent(j->p, j->plane) };
    to_general(cb, pl->img, pl->inited ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED);
    if (j->up) vkCmdCopyBufferToImage(cb, pl->stage, pl->img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    else vkCmdCopyImageToBuffer(cb, pl->img, VK_IMAGE_LAYOUT_GENERAL, pl->stage, 1, &r);
    mem_barrier(cb);
}
static void rec_fill(VkCommandBuffer cb, void *u) {
    xfer_job_t *j = u; plane_t *pl = &j->p->pl[j->plane];
    VkClearColorValue c = { .float32 = { j->v[0], j->plane == LAGFX_P422_CBCR ? j->v[1] : 0.f, 0.f, 1.f } };
    VkImageSubresourceRange rg = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    to_general(cb, pl->img, pl->inited ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED);
    vkCmdClearColorImage(cb, pl->img, VK_IMAGE_LAYOUT_GENERAL, &c, 1, &rg);
    mem_barrier(cb);
}

static bool make_all(lagfx_p422_t *p, const lagfx_p422_layout_t *l, char *why, size_t cap) {
    for (uint32_t i = 0; i < 2; i++) plane_destroy(p, &p->pl[i]);
    p->l = *l; p->dirty = 0;
    for (uint32_t i = 0; i < 2; i++) if (!plane_make(p, i, l, why, cap)) { for (uint32_t k = 0; k < 2; k++) plane_destroy(p, &p->pl[k]); return false; }
    return true;
}

lagfx_p422_t *lagfx_p422_create(VkPhysicalDevice pd, VkDevice dev, VkQueue q, uint32_t qf, const lagfx_p422_layout_t *l, char *why, size_t cap) {
    if (why && cap) why[0] = 0;
    if (!pd || !dev || !q || !l || lagfx_p422_layout_check(l, why, cap) != LAGFX_P422_OK) return NULL;
    lagfx_p422_t *p = calloc(1, sizeof *p);
    if (!p) { say(why, cap, "out of memory"); return NULL; }
    p->pd = pd, p->dev = dev, p->q = q, p->qf = qf;
    if (!make_all(p, l, why, cap)) { free(p); return NULL; }
    return p;
}
void lagfx_p422_free(lagfx_p422_t *p) { if (!p) return; for (uint32_t i = 0; i < 2; i++) plane_destroy(p, &p->pl[i]); free(p); }
VkImage lagfx_p422_image(const lagfx_p422_t *p, uint32_t plane) { return p && plane < 2 ? p->pl[plane].img : VK_NULL_HANDLE; }
VkImageView lagfx_p422_view(const lagfx_p422_t *p, uint32_t plane) { return p && plane < 2 ? p->pl[plane].view : VK_NULL_HANDLE; }
bool lagfx_p422_has_storage(const lagfx_p422_t *p, uint32_t plane) { return p && plane < 2 && p->pl[plane].storage; }
const lagfx_p422_layout_t *lagfx_p422_layout(const lagfx_p422_t *p) { return p ? &p->l : NULL; }
uint32_t lagfx_p422_dirty(const lagfx_p422_t *p) { return p ? p->dirty : 0; }
void lagfx_p422_mark_gpu_written(lagfx_p422_t *p, uint32_t mask) { if (p) p->dirty |= mask & LAGFX_P422_PLANES_ALL; }

bool lagfx_p422_image_rgba8(lagfx_p422_t *p, const lagfx_p422_csc_t *c, bool bgra, uint8_t *out, size_t out_bytes) {
    if (!p || !out || out_bytes < (size_t)p->l.width * p->l.height * 4u) return false;
    for (uint32_t i = 0; i < 2; i++) {
        xfer_job_t j = { p, i, false, NULL };
        if (!one_shot(p, rec_xfer, &j)) return false;
        p->pl[i].inited = true;
    }
    return lagfx_p422_convert_rgba8(c, p->l.width, p->l.height, p->pl[LAGFX_P422_Y].map, p->pl[LAGFX_P422_CBCR].map, bgra, out);
}

bool lagfx_p422_upload(lagfx_p422_t *p, lagfx_p422_rw_fn rw, void *ctx, uint32_t mask) {
    if (!p || !rw) return false;
    for (uint32_t i = 0; i < 2; i++) {
        if (!(mask & (1u << i))) continue;
        if (!lagfx_p422_xfer_plane(rw, ctx, &p->l, i, p->pl[i].map, false)) return false;
        xfer_job_t j = { p, i, true, NULL };
        if (!one_shot(p, rec_xfer, &j)) return false;
        p->pl[i].inited = true;
        p->dirty &= ~(1u << i);
    }
    return true;
}
uint32_t lagfx_p422_download(lagfx_p422_t *p, lagfx_p422_rw_fn rw, void *ctx, uint32_t mask, bool force) {
    uint32_t done = 0;
    if (!p || !rw) return 0;
    for (uint32_t i = 0; i < 2; i++) {
        if (!(mask & (1u << i)) || (!force && !(p->dirty & (1u << i)))) continue;
        xfer_job_t j = { p, i, false, NULL };
        if (!one_shot(p, rec_xfer, &j)) continue;
        p->pl[i].inited = true;
        if (!lagfx_p422_xfer_plane(rw, ctx, &p->l, i, p->pl[i].map, true)) continue;
        p->dirty &= ~(1u << i); done |= 1u << i;
    }
    return done;
}
bool lagfx_p422_fill(lagfx_p422_t *p, uint32_t plane, const float v[2]) {
    if (!p || plane > 1 || !v) return false;
    xfer_job_t j = { p, plane, true, v };
    if (!one_shot(p, rec_fill, &j)) return false;
    p->pl[plane].inited = true;
    p->dirty |= 1u << plane;
    return true;
}
bool lagfx_p422_remap(lagfx_p422_t *p, const lagfx_p422_layout_t *l, char *why, size_t cap) {
    if (why && cap) why[0] = 0;
    if (!p || !l || lagfx_p422_layout_check(l, why, cap) != LAGFX_P422_OK) return false;
    if (l->width == p->l.width && l->height == p->l.height) { p->l = *l; return true; }
    lagfx_p422_t keep = *p;   /* a failed re-make must leave the old state: build the new planes first */
    lagfx_p422_t fresh = { .pd = p->pd, .dev = p->dev, .q = p->q, .qf = p->qf };
    fresh.l = *l;
    for (uint32_t i = 0; i < 2; i++) if (!plane_make(&fresh, i, l, why, cap)) { for (uint32_t k = 0; k < 2; k++) plane_destroy(&fresh, &fresh.pl[k]); *p = keep; return false; }
    for (uint32_t i = 0; i < 2; i++) plane_destroy(&keep, &keep.pl[i]);
    *p = fresh;
    return true;
}
#endif /* LAGFX_HAVE_VULKAN */

lagfx_p422_cbcr_mode_t lagfx_p422_cbcr_mode_from_env(void) {
    const char *e = getenv("LAGFX_422F_CBCR_OFFSET");
    if (!e) return LAGFX_P422_CBCR_PACKED;
    if (!strcmp(e, "align4k")) return LAGFX_P422_CBCR_ALIGN4K;
    if (!strcmp(e, "align16k")) return LAGFX_P422_CBCR_ALIGN16K;
    if (!strcmp(e, "exact")) return LAGFX_P422_CBCR_EXACT;
    return LAGFX_P422_CBCR_PACKED;
}
uint64_t lagfx_p422_cbcr_candidate(uint32_t i, uint64_t y_off, uint64_t pitch, uint32_t width, uint32_t height, uint64_t *end_out) {
    uint64_t packed = y_off + pitch * height, a = i == 1u ? 4096u : i == 2u ? 16384u : 1u;
    uint64_t off = (packed + a - 1u) / a * a;
    if (end_out) *end_out = off + (height ? pitch * (height - 1u) : 0u) + 2ull * lagfx_p422_chroma_width(width);
    return off;
}
uint64_t lagfx_p422_cbcr_offset(lagfx_p422_cbcr_mode_t mode, uint64_t y_off, uint64_t pitch, uint32_t width, uint32_t height, uint64_t surface_end, uint32_t *exact_mask) {
    uint64_t off[3], end[3]; uint32_t m = 0;
    for (uint32_t i = 0; i < 3u; i++) { off[i] = lagfx_p422_cbcr_candidate(i, y_off, pitch, width, height, &end[i]); if (end[i] == surface_end) m |= 1u << i; }
    if (exact_mask) *exact_mask = m;
    switch (mode) {
    case LAGFX_P422_CBCR_ALIGN4K: return off[1];
    case LAGFX_P422_CBCR_ALIGN16K: return off[2];
    case LAGFX_P422_CBCR_EXACT:
        if (m & 1u) return off[0];                       /* packed fits exactly: the long-standing choice stays */
        for (uint32_t i = 1; i < 3u; i++) if (m & (1u << i)) return off[i];
        return off[0];
    default: return off[0];
    }
}
