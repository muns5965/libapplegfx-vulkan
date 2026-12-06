/* OLD-vs-NEW equivalence of the ARM64 dispatcher's blit commands 300 / 301 / 302 / 303 / 306 / 319 on lavapipe (validation layer on when installed).
 *
 * "OLD" below is the dispatcher's own pre-glue logic copied verbatim (box_ok / xfer_fits / pitch checks / VkBufferImageCopy / VkImageCopy / fill splitting with the staging copy), recorded
 * with the same Vulkan calls the old code used. "NEW" is src/protocol/arm64_blit_glue.c (-> src/translate/blit_ops.c). Each case records both on identical, independent state, executes on
 * the device and compares (a) accept / refuse and (b) every destination byte. Random parameter sets, seeded and deterministic, around every boundary of each check.
 * Supersets are tested separately and explicitly: depth / stencil aspects (D16 / D32 / S8, not combined formats), copy-compatible format pairs, compressed block sizes.
 * Host-verified only (lavapipe): nothing here says what an Adreno driver does.  SPDX-License-Identifier: MIT */
#include "protocol/arm64_blit_glue.h"
#include "blit-vk-harness.h"

#ifndef LAGFX_HAVE_VULKAN
int main(void) { printf("SKIP: built without Vulkan\n"); return 77; }
#else
static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------------------------------------------------------------- objects ---------------------------------------------------------------- */
typedef struct { lagfx_a64_obj_t o; VkDeviceMemory mem; } timg_t;
static bool timg_make(timg_t *t, VkFormat f, VkImageType ty, uint32_t w, uint32_t h, uint32_t d, uint32_t mips, uint32_t layers, uint32_t bpp, VkImageUsageFlags usage, VkImageAspectFlags asp) {
    memset(t, 0, sizeof *t);
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = ty, .format = f, .extent = { w, h, d }, .mipLevels = mips, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VkImageFormatProperties fp;
    if (vkGetPhysicalDeviceImageFormatProperties(g_phys, f, ty, VK_IMAGE_TILING_OPTIMAL, usage, 0, &fp) != VK_SUCCESS || fp.maxMipLevels < mips || fp.maxArrayLayers < layers) return false;
    if (vkCreateImage(g_dev, &ci, NULL, &t->o.img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, t->o.img, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = h_memtype(mr.memoryTypeBits, 0) };
    assert(vkAllocateMemory(g_dev, &mai, NULL, &t->mem) == VK_SUCCESS); assert(vkBindImageMemory(g_dev, t->o.img, t->mem, 0) == VK_SUCCESS);
    VkCommandBuffer cb = h_cb_begin(); h_to_general(cb, t->o.img, asp); h_cb_end(cb);
    t->o.kind = LAGFX_A64_TEXTURE; t->o.format = f; t->o.img_type = ty; t->o.width = w; t->o.height = h; t->o.depth = d; t->o.mips = mips; t->o.layers = layers; t->o.bpp = bpp; t->o.usage = usage;
    t->o.ds_aspects = asp == VK_IMAGE_ASPECT_COLOR_BIT ? 0 : (uint8_t)((asp & VK_IMAGE_ASPECT_DEPTH_BIT ? 1 : 0) | (asp & VK_IMAGE_ASPECT_STENCIL_BIT ? 2 : 0));
    return true;
}
static void timg_free(timg_t *t) { vkDestroyImage(g_dev, t->o.img, NULL); vkFreeMemory(g_dev, t->mem, NULL); }
static void bobj(lagfx_a64_obj_t *o, const h_buf_t *b) { memset(o, 0, sizeof *o); o->kind = LAGFX_A64_BUFFER; o->buf = b->b; o->length = b->n; }

static uint64_t g_rng = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
static uint64_t rr(uint64_t n) { return n ? rnd() % n : 0; }
static uint32_t lv(uint32_t v, uint32_t l) { v >>= l; return v ? v : 1u; }

/* readback of every level / layer of a colour image into a tight host buffer; returns the byte count */
static uint64_t readback(VkCommandBuffer cb, const lagfx_a64_obj_t *t, h_buf_t *out) {
    uint64_t off = 0;
    const bool d3 = t->img_type == VK_IMAGE_TYPE_3D;
    for (uint32_t l = 0; l < t->mips; l++) {
        const uint32_t w = lv(t->width, l), h = lv(t->height, l), d = d3 ? lv(t->depth, l) : 1u, lay = d3 ? 1u : t->layers;
        VkBufferImageCopy c = { .bufferOffset = off, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, lay }, .imageExtent = { w, h, d } };
        vkCmdCopyImageToBuffer(cb, t->img, VK_IMAGE_LAYOUT_GENERAL, out->b, 1, &c);
        off += (uint64_t)w * h * d * lay * t->bpp;
    }
    assert(off <= out->n);
    return off;
}
static void clear_img(VkCommandBuffer cb, const lagfx_a64_obj_t *t) {
    VkClearColorValue z; memset(&z, 0, sizeof z);
    VkImageSubresourceRange rg = { VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS };
    vkCmdClearColorImage(cb, t->img, VK_IMAGE_LAYOUT_GENERAL, &z, 1, &rg);
}
/* upload the bytes already in `scratch` (laid out tight, level after level) into every level / layer of a colour image */
static void upload_scratch(const lagfx_a64_obj_t *t, h_buf_t *scratch) {
    uint64_t off = 0; const bool d3 = t->img_type == VK_IMAGE_TYPE_3D;
    VkCommandBuffer cb = h_cb_begin();
    for (uint32_t l = 0; l < t->mips; l++) {
        const uint32_t w = lv(t->width, l), h = lv(t->height, l), d = d3 ? lv(t->depth, l) : 1u, lay = d3 ? 1u : t->layers;
        VkBufferImageCopy c = { .bufferOffset = off, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, lay }, .imageExtent = { w, h, d } };
        vkCmdCopyBufferToImage(cb, scratch->b, t->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
        off += (uint64_t)w * h * d * lay * t->bpp;
    }
    assert(off <= scratch->n);
    h_cb_end(cb);
}
static void fill_img_pattern(const lagfx_a64_obj_t *t, h_buf_t *scratch) {
    for (uint64_t i = 0; i < scratch->n; i++) scratch->p[i] = (uint8_t)(rnd() | 1u);
    upload_scratch(t, scratch);
}

/* ---------------------------------------------------------------- OLD logic (verbatim from the dispatcher before the glue) ---------------------------------------------------------------- */
typedef struct { uint64_t x, y, z, w, h, d; uint32_t slice, level; } box_t;
static bool old_is3d(const lagfx_a64_obj_t *o) { return o->img_type == VK_IMAGE_TYPE_3D; }
static uint32_t old_lvl_dim(uint32_t v, uint32_t l) { v >>= l; return v ? v : 1u; }
static bool old_xfer_fits(uint64_t off, uint64_t row, uint64_t img, uint64_t w, uint64_t h, uint64_t d, uint32_t bpp, uint64_t len) {
    unsigned __int128 end = (unsigned __int128)off + (unsigned __int128)(d - 1) * img + (unsigned __int128)(h - 1) * row + (unsigned __int128)w * bpp;
    return end <= len;
}
static bool old_box_ok(const lagfx_a64_obj_t *t, const box_t *b) {
    if (t->ds_aspects || t->samples_req > 1u) return false;
    if (!b->w || !b->h || !b->d || b->w > 65536 || b->h > 65536 || b->d > 65536 || b->x > 65536 || b->y > 65536 || b->z > 65536) return false;
    if (b->level >= t->mips) return false;
    if (old_is3d(t) ? b->slice != 0 : (b->slice >= t->layers || b->d != 1 || b->z != 0)) return false;
    return b->x + b->w <= old_lvl_dim(t->width, b->level) && b->y + b->h <= old_lvl_dim(t->height, b->level) && b->z + b->d <= old_lvl_dim(t->depth, b->level);
}
static bool old_bufimg(const lagfx_a64_obj_t *b, const lagfx_a64_obj_t *t, uint64_t off, uint64_t row, uint64_t img, const box_t *bx, VkBufferImageCopy *r) {
    if (!old_box_ok(t, bx)) return false;
    if (!row || row % t->bpp || row / t->bpp < bx->w || off % t->bpp || row > (1ull << 31)) return false;
    if (bx->d > 1 && (img < row * bx->h || img % row)) return false;
    if (!old_xfer_fits(off, row, bx->d > 1 ? img : 0, bx->w, bx->h, bx->d, t->bpp, b->length)) return false;
    *r = (VkBufferImageCopy){ .bufferOffset = off, .bufferRowLength = (uint32_t)(row / t->bpp), .bufferImageHeight = bx->d > 1 ? (uint32_t)(img / row) : 0,
        .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, bx->level, bx->slice, 1 },
        .imageOffset = { (int32_t)bx->x, (int32_t)bx->y, (int32_t)bx->z }, .imageExtent = { (uint32_t)bx->w, (uint32_t)bx->h, (uint32_t)bx->d } };
    return true;
}
static bool old_imgimg(const lagfx_a64_obj_t *a, const lagfx_a64_obj_t *b, const box_t *s, const box_t *d, VkImageCopy *c) {
    if (a->format != b->format || a->img_type != b->img_type) return false;
    if (a->samples_req > 1u || b->samples_req > 1u) return false;
    if (!old_box_ok(a, s) || !old_box_ok(b, d)) return false;
    if (a == b && s->slice == d->slice && s->level == d->level && s->x < d->x + d->w && d->x < s->x + s->w && s->y < d->y + d->h && d->y < s->y + s->h && s->z < d->z + d->d && d->z < s->z + s->d) return false;
    *c = (VkImageCopy){ .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, s->level, s->slice, 1 }, .srcOffset = { (int32_t)s->x, (int32_t)s->y, (int32_t)s->z },
                        .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, d->level, d->slice, 1 }, .dstOffset = { (int32_t)d->x, (int32_t)d->y, (int32_t)d->z },
                        .extent = { (uint32_t)s->w, (uint32_t)s->h, (uint32_t)s->d } };
    return true;
}
static void old_fill306(VkCommandBuffer cb, VkBuffer buf, VkBuffer stage, uint64_t loc, uint64_t n, uint8_t v) {
    uint64_t end = loc + n, a0 = (loc + 3) & ~3ull, a1 = end & ~3ull;
    if (a0 >= a1) a0 = a1 = end;
    uint64_t head = a0 - loc, tail = end - a1;
    if (a0 < a1) vkCmdFillBuffer(cb, buf, a0, a1 - a0, (uint32_t)v * 0x01010101u);
    if (head) { VkBufferCopy c = { 0, loc, head }; vkCmdCopyBuffer(cb, stage, buf, 1, &c); }
    if (tail) { VkBufferCopy c = { 0, a1, tail }; vkCmdCopyBuffer(cb, stage, buf, 1, &c); }
}
static void old_fill319(VkCommandBuffer cb, VkBuffer buf, VkBuffer stage, uint64_t loc, uint64_t n, uint32_t pat) {
    uint64_t mid = n & ~3ull, tail = n & 3ull;
    if (mid) vkCmdFillBuffer(cb, buf, loc, mid, pat);
    if (tail) { VkBufferCopy c = { 0, loc + mid, tail }; vkCmdCopyBuffer(cb, stage, buf, 1, &c); }
}

/* ---------------------------------------------------------------- the table of formats the mirror creates (colour part of k_fmt in arm64_resources.c) ---------------------------------------------------------------- */
static const struct { VkFormat vk; uint32_t bpp; } k_tab[] = {
    { VK_FORMAT_R8_UNORM, 1 }, { VK_FORMAT_R8_SRGB, 1 }, { VK_FORMAT_R8_SNORM, 1 }, { VK_FORMAT_R8_UINT, 1 }, { VK_FORMAT_R8_SINT, 1 },
    { VK_FORMAT_R16_UNORM, 2 }, { VK_FORMAT_R16_SNORM, 2 }, { VK_FORMAT_R16_UINT, 2 }, { VK_FORMAT_R16_SINT, 2 }, { VK_FORMAT_R16_SFLOAT, 2 },
    { VK_FORMAT_R8G8_UNORM, 2 }, { VK_FORMAT_R8G8_SRGB, 2 }, { VK_FORMAT_R8G8_SNORM, 2 }, { VK_FORMAT_R8G8_UINT, 2 }, { VK_FORMAT_R8G8_SINT, 2 },
    { VK_FORMAT_R32_UINT, 4 }, { VK_FORMAT_R32_SINT, 4 }, { VK_FORMAT_R32_SFLOAT, 4 },
    { VK_FORMAT_R16G16_UNORM, 4 }, { VK_FORMAT_R16G16_SNORM, 4 }, { VK_FORMAT_R16G16_UINT, 4 }, { VK_FORMAT_R16G16_SINT, 4 }, { VK_FORMAT_R16G16_SFLOAT, 4 },
    { VK_FORMAT_R8G8B8A8_UNORM, 4 }, { VK_FORMAT_R8G8B8A8_SRGB, 4 }, { VK_FORMAT_R8G8B8A8_SNORM, 4 }, { VK_FORMAT_R8G8B8A8_UINT, 4 }, { VK_FORMAT_R8G8B8A8_SINT, 4 },
    { VK_FORMAT_B8G8R8A8_UNORM, 4 }, { VK_FORMAT_B8G8R8A8_SRGB, 4 },
    { VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4 }, { VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4 }, { VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, 4 },
    { VK_FORMAT_R32G32_UINT, 8 }, { VK_FORMAT_R32G32_SINT, 8 }, { VK_FORMAT_R32G32_SFLOAT, 8 },
    { VK_FORMAT_R16G16B16A16_UNORM, 8 }, { VK_FORMAT_R16G16B16A16_SNORM, 8 }, { VK_FORMAT_R16G16B16A16_UINT, 8 }, { VK_FORMAT_R16G16B16A16_SINT, 8 }, { VK_FORMAT_R16G16B16A16_SFLOAT, 8 },
    { VK_FORMAT_R32G32B32A32_UINT, 16 }, { VK_FORMAT_R32G32B32A32_SINT, 16 }, { VK_FORMAT_R32G32B32A32_SFLOAT, 16 },
};
static void test_format_table(void) {
    for (unsigned i = 0; i < sizeof k_tab / sizeof *k_tab; i++) {
        lagfx_blit_fmt_t f;
        CHECK(lagfx_blit_format_info(k_tab[i].vk, &f) && !f.compressed && f.block_w == 1 && f.block_h == 1 && f.bytes == k_tab[i].bpp && f.aspects == VK_IMAGE_ASPECT_COLOR_BIT, "format %d: blit_ops bytes != mirror bpp %u", (int)k_tab[i].vk, k_tab[i].bpp);
    }
    VkFormat list[256]; uint32_t mtl[256]; size_t n = lagfx_a64_res_format_list(list, mtl, 256 < 256 ? 256 : 256), unknown = 0;
    for (size_t i = 0; i < n && i < 256; i++) {
        lagfx_blit_fmt_t f; bool known = false;
        for (unsigned k = 0; k < sizeof k_tab / sizeof *k_tab; k++) if (k_tab[k].vk == list[i]) known = true;
        CHECK(lagfx_blit_format_info(list[i], &f), "mirror format %d is unknown to the generic recorders", (int)list[i]);
        if (!known && list[i] < VK_FORMAT_D16_UNORM) unknown++;
    }
    if (unknown) printf("NOTE: %zu mirror colour format(s) are not in this test's copy of the table (their bpp is not cross-checked)\n", unknown);
}

/* ---------------------------------------------------------------- 300 / 302 ---------------------------------------------------------------- */
typedef struct { VkFormat f; uint32_t bpp; } fsel_t;
static void run_bufimg_campaign(const timg_t *shape_a, const timg_t *shape_b, h_buf_t *srcbuf, const timg_t *srcimg_a, const timg_t *srcimg_b, h_buf_t *dba, h_buf_t *dbb, h_buf_t *rba, h_buf_t *rbb,
                                unsigned ncases, unsigned *n_acc, unsigned *n_rej, unsigned *n_div) {
    unsigned known_div = 0;
    /* shape_a / shape_b: two identical images (old / new destinations for 300); srcimg_a / b: two identical source images (the same content) for 302 */
    lagfx_a64_obj_t sb; bobj(&sb, srcbuf);
    lagfx_a64_obj_t ba, bb; bobj(&ba, dba); bobj(&bb, dbb);
    const lagfx_a64_obj_t *t = &shape_a->o;
    for (unsigned c = 0; c < ncases; c++) {
        const bool to_tex = rnd() & 1;
        const uint32_t bpp = t->bpp, mips = t->mips, layers = t->layers;
        box_t bx; memset(&bx, 0, sizeof bx);
        bx.level = rr(10) == 0 ? (uint32_t)rr(mips + 2) : (uint32_t)rr(mips);
        bx.slice = old_is3d(t) ? (rr(12) == 0 ? (uint32_t)rr(2) : 0u) : (rr(10) == 0 ? (uint32_t)rr(layers + 2) : (uint32_t)rr(layers));
        const uint32_t lw = lv(t->width, bx.level < mips ? bx.level : 0), lh = lv(t->height, bx.level < mips ? bx.level : 0), ld = old_is3d(t) ? lv(t->depth, bx.level < mips ? bx.level : 0) : 1u;
        bx.x = rr(lw + (rr(8) == 0 ? 3 : 0)), bx.y = rr(lh + (rr(8) == 0 ? 3 : 0)), bx.z = old_is3d(t) ? rr(ld + (rr(10) == 0 ? 2 : 0)) : (rr(14) == 0 ? rr(3) : 0);
        bx.w = rr(10) == 0 ? rr(lw + 4) : 1 + rr(lw > bx.x ? lw - bx.x : 1);
        bx.h = rr(10) == 0 ? rr(lh + 4) : 1 + rr(lh > bx.y ? lh - bx.y : 1);
        bx.d = old_is3d(t) ? (rr(10) == 0 ? rr(ld + 3) : 1 + rr(ld > bx.z ? ld - bx.z : 1)) : (rr(12) == 0 ? 1 + rr(3) : 1);
        if (rr(40) == 0) bx.w = 65537 + rr(3);
        uint64_t row = (uint64_t)bx.w * bpp, off, img;
        switch (rr(8)) { case 0: row = rr(5) * bpp; break; case 1: row -= 1; break; case 2: row += 1 + rr(3); break; case 3: row += bpp * rr(9); break; case 4: row += bpp * rr(5) + 16; break; case 5: row = (1ull << 31) + (rr(3) - 1) * bpp; break; default: row += bpp * rr(4); break; }
        off = (rr(6) == 0 ? rr(40) : bpp * rr(48));
        if (rr(25) == 0) off = srcbuf->n - rr(64);
        img = row * bx.h + (rr(5) == 0 ? rr(7) : row * rr(3));
        if (rr(7) == 0) img = rr(row + 1);
        if (rr(9) == 0) img = row * bx.h + 1 + rr(row ? row : 1);
        VkBufferImageCopy orc; const bool old_ok = old_bufimg(&sb, t, off, row, img, &bx, &orc);
        lagfx_a64g_bufimg_t gp; const uint64_t org[3] = { bx.x, bx.y, bx.z }, sz[3] = { bx.w, bx.h, bx.d };
        const lagfx_a64g_why_t why = lagfx_a64g_bufimg_plan(&sb, &shape_b->o, off, row, img, org, sz, bx.slice, bx.level, to_tex, &gp);
        const bool new_ok = why == LAGFX_A64G_OK;
        if (old_ok && !new_ok && why == LAGFX_A64G_PITCH && (row >= (1ull << 31) || (bx.d > 1 && img >= (1ull << 31)))) {
            /* KNOWN, DELIBERATE divergence: the old check let a row pitch of exactly 2^31 bytes (or an image pitch >= 2^31) through, which makes bufferRowLength * texel size = 2^31 > 2^31 - 1
             * (VUID-vkCmdCopyBufferToImage-bufferRowLength-09108, found by this test with the validation layer). The recorder refuses it. Not recorded in the old form. */
            known_div++; continue;
        }
        CHECK(old_ok == new_ok, "case %u %s: old %s, new %s (why %d) | lvl %u slice %u org %llu,%llu,%llu size %llu,%llu,%llu off %llu row %llu img %llu", c, to_tex ? "300" : "302", old_ok ? "accepts" : "refuses",
              new_ok ? "accepts" : "refuses", (int)why, bx.level, bx.slice, (unsigned long long)bx.x, (unsigned long long)bx.y, (unsigned long long)bx.z, (unsigned long long)bx.w, (unsigned long long)bx.h,
              (unsigned long long)bx.d, (unsigned long long)off, (unsigned long long)row, (unsigned long long)img);
        if (old_ok != new_ok) continue;
        if (!old_ok) { (*n_rej)++; continue; }
        (*n_acc)++;
        if (!old_ok) continue;
        if (to_tex) {   /* source: srcbuf (shared) -> two destination images */
            VkCommandBuffer cb = h_cb_begin();
            clear_img(cb, &shape_a->o); clear_img(cb, &shape_b->o); h_all_barrier(cb);
            vkCmdCopyBufferToImage(cb, srcbuf->b, shape_a->o.img, VK_IMAGE_LAYOUT_GENERAL, 1, &orc);
            lagfx_a64g_bufimg_record(cb, &sb, &shape_b->o, &gp, true);
            h_all_barrier(cb);
            readback(cb, &shape_a->o, rba); readback(cb, &shape_b->o, rbb);
            h_cb_end(cb);
            CHECK(!memcmp(rba->p, rbb->p, rba->n), "case %u 300: destination image bytes differ (old vs new)", c);
        } else {        /* source image -> two destination buffers */
            VkCommandBuffer cb = h_cb_begin();
            vkCmdFillBuffer(cb, dba->b, 0, VK_WHOLE_SIZE, 0xEEEEEEEEu); vkCmdFillBuffer(cb, dbb->b, 0, VK_WHOLE_SIZE, 0xEEEEEEEEu); h_all_barrier(cb);
            vkCmdCopyImageToBuffer(cb, srcimg_a->o.img, VK_IMAGE_LAYOUT_GENERAL, dba->b, 1, &orc);
            lagfx_a64g_bufimg_record(cb, &bb, &srcimg_b->o, &gp, false);
            h_cb_end(cb);
            CHECK(!memcmp(dba->p, dbb->p, dba->n), "case %u 302: destination buffer bytes differ (old vs new)", c);
        }
    }
    *n_div += known_div;
}
static void test_bufimg(void) {
    static const struct { VkFormat f; uint32_t bpp; } fs[] = { { VK_FORMAT_R8_UNORM, 1 }, { VK_FORMAT_R8G8_UNORM, 2 }, { VK_FORMAT_R8G8B8A8_UNORM, 4 }, { VK_FORMAT_R16G16B16A16_SFLOAT, 8 }, { VK_FORMAT_R32G32B32A32_SFLOAT, 16 } };
    static const struct { VkImageType ty; uint32_t w, h, d, mips, layers; } sh[] = { { VK_IMAGE_TYPE_2D, 20, 12, 1, 3, 3 }, { VK_IMAGE_TYPE_3D, 9, 7, 5, 3, 1 }, { VK_IMAGE_TYPE_2D, 16, 16, 1, 1, 1 } };
    h_buf_t srcbuf = h_buf_make(1 << 15, 0), dba = h_buf_make(1 << 15, 0), dbb = h_buf_make(1 << 15, 0), stage = h_buf_make(1 << 20, 0), rba = h_buf_make(1 << 20, 0), rbb = h_buf_make(1 << 20, 0);
    unsigned acc = 0, rej = 0, div = 0;
    for (unsigned fi = 0; fi < sizeof fs / sizeof *fs; fi++) for (unsigned si = 0; si < sizeof sh / sizeof *sh; si++) {
        timg_t a, b, sa, sb2; const VkImageUsageFlags u = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (!timg_make(&a, fs[fi].f, sh[si].ty, sh[si].w, sh[si].h, sh[si].d, sh[si].mips, sh[si].layers, fs[fi].bpp, u, VK_IMAGE_ASPECT_COLOR_BIT)) continue;
        assert(timg_make(&b, fs[fi].f, sh[si].ty, sh[si].w, sh[si].h, sh[si].d, sh[si].mips, sh[si].layers, fs[fi].bpp, u, VK_IMAGE_ASPECT_COLOR_BIT));
        assert(timg_make(&sa, fs[fi].f, sh[si].ty, sh[si].w, sh[si].h, sh[si].d, sh[si].mips, sh[si].layers, fs[fi].bpp, u, VK_IMAGE_ASPECT_COLOR_BIT));
        assert(timg_make(&sb2, fs[fi].f, sh[si].ty, sh[si].w, sh[si].h, sh[si].d, sh[si].mips, sh[si].layers, fs[fi].bpp, u, VK_IMAGE_ASPECT_COLOR_BIT));
        for (uint64_t i = 0; i < srcbuf.n; i++) srcbuf.p[i] = (uint8_t)(rnd() | 1u);
        fill_img_pattern(&sa.o, &stage); upload_scratch(&sb2.o, &stage);   /* two source images with identical content */
        run_bufimg_campaign(&a, &b, &srcbuf, &sa, &sb2, &dba, &dbb, &rba, &rbb, 260, &acc, &rej, &div);
        timg_free(&a); timg_free(&b); timg_free(&sa); timg_free(&sb2);
    }
    printf("300/302 equivalence: %u accepted cases byte-compared, %u refused cases agreed, %u known divergences (row / image pitch >= 2^31 bytes: the old code emitted invalid Vulkan, the recorder refuses)\n", acc, rej, div);
    CHECK(acc > 300 && rej > 300, "campaign too thin (accepted %u refused %u)", acc, rej);
    h_buf_free(&srcbuf); h_buf_free(&dba); h_buf_free(&dbb); h_buf_free(&stage); h_buf_free(&rba); h_buf_free(&rbb);
}

/* ---------------------------------------------------------------- 303 ---------------------------------------------------------------- */
static void test_imgimg(void) {
    static const struct { VkFormat f; uint32_t bpp; } fs[] = { { VK_FORMAT_R8_UNORM, 1 }, { VK_FORMAT_R8G8B8A8_UNORM, 4 }, { VK_FORMAT_R16G16B16A16_SFLOAT, 8 } };
    static const struct { VkImageType ty; uint32_t w, h, d, mips, layers; } sh[] = { { VK_IMAGE_TYPE_2D, 20, 12, 1, 3, 3 }, { VK_IMAGE_TYPE_3D, 9, 7, 5, 3, 1 } };
    h_buf_t stage = h_buf_make(1 << 20, 0), rba = h_buf_make(1 << 20, 0), rbb = h_buf_make(1 << 20, 0);
    unsigned acc = 0, rej = 0, same_img = 0;
    for (unsigned fi = 0; fi < sizeof fs / sizeof *fs; fi++) for (unsigned si = 0; si < sizeof sh / sizeof *sh; si++) {
        const VkImageUsageFlags u = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        timg_t src, dsa, dsb, xa, xb;
#define MK(t) assert(timg_make(&t, fs[fi].f, sh[si].ty, sh[si].w, sh[si].h, sh[si].d, sh[si].mips, sh[si].layers, fs[fi].bpp, u, VK_IMAGE_ASPECT_COLOR_BIT))
        MK(src); MK(dsa); MK(dsb); MK(xa); MK(xb);
        fill_img_pattern(&src.o, &stage);
        fill_img_pattern(&xa.o, &stage); upload_scratch(&xb.o, &stage);   /* xa / xb: two identical images used for copies inside one image */
        for (unsigned c = 0; c < 300; c++) {
            const bool same = rr(4) == 0;
            const lagfx_a64_obj_t *A = same ? &xa.o : &src.o, *Bo = same ? &xa.o : &dsa.o, *An = same ? &xb.o : &src.o, *Bn = same ? &xb.o : &dsb.o;
            box_t s, d; memset(&s, 0, sizeof s); memset(&d, 0, sizeof d);
            const bool d3 = sh[si].ty == VK_IMAGE_TYPE_3D;
            s.level = rr(8) == 0 ? (uint32_t)rr(sh[si].mips + 1) : (uint32_t)rr(sh[si].mips); d.level = rr(3) == 0 ? s.level : (rr(8) == 0 ? (uint32_t)rr(sh[si].mips + 1) : (uint32_t)rr(sh[si].mips));
            s.slice = d3 ? (rr(10) == 0 ? 1u : 0u) : (uint32_t)rr(sh[si].layers + (rr(10) == 0)); d.slice = d3 ? (rr(10) == 0 ? 1u : 0u) : (rr(2) ? s.slice : (uint32_t)rr(sh[si].layers + (rr(10) == 0)));
            const uint32_t sl = s.level < sh[si].mips ? s.level : 0, dl = d.level < sh[si].mips ? d.level : 0;
            const uint32_t lw = lv(sh[si].w, sl), lh = lv(sh[si].h, sl), ld = d3 ? lv(sh[si].d, sl) : 1u, mw = lv(sh[si].w, dl), mh = lv(sh[si].h, dl), md = d3 ? lv(sh[si].d, dl) : 1u;
            s.w = 1 + rr(lw + (rr(10) == 0 ? 3 : 0)); s.h = 1 + rr(lh + (rr(10) == 0 ? 3 : 0)); s.d = d3 ? 1 + rr(ld + (rr(10) == 0 ? 2 : 0)) : (rr(14) == 0 ? 2 : 1);
            if (rr(12) == 0) s.w = 0;
            s.x = rr(lw); s.y = rr(lh); s.z = d3 ? rr(ld) : (rr(16) == 0 ? 1 : 0);
            d.x = rr(mw); d.y = rr(mh); d.z = d3 ? rr(md) : (rr(16) == 0 ? 1 : 0);
            if (rr(3) == 0) { s.x = rr(lw > s.w ? lw - s.w + 1 : 1); s.y = rr(lh > s.h ? lh - s.h + 1 : 1); d.x = rr(mw > s.w ? mw - s.w + 1 : 1); d.y = rr(mh > s.h ? mh - s.h + 1 : 1); }
            d.w = s.w; d.h = s.h; d.d = s.d;
            VkImageCopy oc; const bool old_ok = old_imgimg(A, Bo, &s, &d, &oc);
            lagfx_a64g_imgimg_t gp; const uint64_t so[3] = { s.x, s.y, s.z }, dofs[3] = { d.x, d.y, d.z }, sz[3] = { s.w, s.h, s.d };
            const lagfx_a64g_why_t why = lagfx_a64g_imgimg_plan(An, Bn, so, dofs, sz, s.slice, s.level, d.slice, d.level, &gp);
            const bool new_ok = why == LAGFX_A64G_OK;
            CHECK(old_ok == new_ok, "303 case %u: old %s, new %s (why %d) | same-image %d lvl %u->%u slice %u->%u src %llu,%llu,%llu dst %llu,%llu,%llu size %llu,%llu,%llu", c, old_ok ? "accepts" : "refuses", new_ok ? "accepts" : "refuses", (int)why, same,
                  s.level, d.level, s.slice, d.slice, (unsigned long long)s.x, (unsigned long long)s.y, (unsigned long long)s.z, (unsigned long long)d.x, (unsigned long long)d.y, (unsigned long long)d.z, (unsigned long long)s.w, (unsigned long long)s.h, (unsigned long long)s.d);
            if (old_ok != new_ok) continue;
            if (!old_ok) { rej++; continue; }
            acc++; if (same) same_img++;
            VkCommandBuffer cb = h_cb_begin();
            clear_img(cb, &dsa.o); clear_img(cb, &dsb.o); h_all_barrier(cb);
            vkCmdCopyImage(cb, A->img, VK_IMAGE_LAYOUT_GENERAL, Bo->img, VK_IMAGE_LAYOUT_GENERAL, 1, &oc);
            lagfx_a64g_imgimg_record(cb, An, Bn, &gp);
            h_all_barrier(cb);
            readback(cb, Bo, &rba); readback(cb, Bn, &rbb);
            h_cb_end(cb);
            CHECK(!memcmp(rba.p, rbb.p, rba.n), "303 case %u (%s): destination bytes differ (old vs new)", c, same ? "same image" : "two images");
        }
        timg_free(&src); timg_free(&dsa); timg_free(&dsb); timg_free(&xa); timg_free(&xb);
    }
    printf("303 equivalence: %u accepted cases byte-compared (%u within one image), %u refused cases agreed\n", acc, same_img, rej);
    CHECK(acc > 100 && rej > 100, "campaign too thin (accepted %u refused %u)", acc, rej);
    h_buf_free(&stage); h_buf_free(&rba); h_buf_free(&rbb);
}

/* ---------------------------------------------------------------- 301 / 306 / 319 ---------------------------------------------------------------- */
static void test_buffers(void) {
    h_buf_t a0 = h_buf_make(4096, 0), a1 = h_buf_make(4096, 0), b0 = h_buf_make(4096, 0), b1 = h_buf_make(4096, 0), st = h_buf_make(64, 0);
    lagfx_a64_obj_t oa0, oa1, ob0, ob1; bobj(&oa0, &a0); bobj(&oa1, &a1); bobj(&ob0, &b0); bobj(&ob1, &b1);
    unsigned acc = 0, rej = 0, fills = 0;
    for (unsigned c = 0; c < 400; c++) {
        const unsigned kind = (unsigned)rr(3);   /* 0: 301 (buffer to buffer, sometimes within one buffer), 1: 306, 2: 319 */
        for (uint64_t i = 0; i < 4096; i++) { uint8_t v = (uint8_t)(rnd() | 1u); a0.p[i] = a1.p[i] = v; b0.p[i] = b1.p[i] = (uint8_t)(rnd() | 1u); b1.p[i] = b0.p[i]; }
        VkCommandBuffer cb = h_cb_begin();
        if (kind == 0) {
            const bool within = rr(3) == 0;
            uint64_t so = rr(4200), dof = rr(4200), n = rr(8) == 0 ? 0 : 1 + rr(300);
            if (within && rr(2)) dof = so + rr(64) - 32 + 32;
            const lagfx_a64_obj_t *A0 = &oa0, *B0 = within ? &oa0 : &ob0, *A1 = &oa1, *B1 = within ? &oa1 : &ob1;
            /* the dispatcher keeps its own range check (and the n == 0 shortcut) before the recorder */
            const bool range_ok = !(so > A0->length || n > A0->length - so || dof > B0->length || n > B0->length - dof);
            bool old_ok = range_ok && n && !(A0 == B0 && so < dof + n && dof < so + n);
            const bool zero_ok = range_ok && !n;
            lagfx_a64g_why_t why = LAGFX_A64G_RANGE;
            if (range_ok && n) {
                if (old_ok) { VkBufferCopy bc = { so, dof, n }; vkCmdCopyBuffer(cb, A0->buf, B0->buf, 1, &bc); }
                why = lagfx_a64g_buffer_copy(cb, A1, so, B1, dof, n);
            }
            if (range_ok && n) CHECK(old_ok == (why == LAGFX_A64G_OK), "301 case %u: old %s, new why %d (so %llu dof %llu n %llu within %d)", c, old_ok ? "accepts" : "refuses", (int)why, (unsigned long long)so, (unsigned long long)dof, (unsigned long long)n, within);
            if (old_ok || zero_ok) acc++; else rej++;
        } else {
            uint64_t loc = rr(4096 + 8), n = rr(10) == 0 ? 1 + rr(8) : 1 + rr(200);
            if (kind == 2) loc &= ~3ull;
            if (rr(12) == 0) n = 4096 - loc + rr(3);
            if (loc > 4096 || n > 4096 - loc) { h_cb_end(cb); rej++; continue; }
            const uint8_t v = (uint8_t)rr(256); const uint32_t pat = (uint32_t)rnd();
            for (int i = 0; i < 8; i++) st.p[i] = kind == 1 ? v : (uint8_t)(pat >> (8 * i));
            /* old on b0 / new on b1 (both started identical) */
            if (kind == 1) old_fill306(cb, b0.b, st.b, loc, n, v); else old_fill319(cb, b0.b, st.b, loc, n, pat);
            lagfx_a64g_fillplan_t fp; if (kind == 1) lagfx_a64g_fill_plan_byte(loc, n, &fp); else lagfx_a64g_fill_plan_pattern(loc, n, &fp);
            const lagfx_a64g_why_t w = lagfx_a64g_fill_record(cb, &ob1, &fp, kind == 1 ? (uint32_t)v * 0x01010101u : pat, st.b, 8);
            CHECK(w == LAGFX_A64G_OK, "%d case %u: new refused a valid fill (why %d) loc %llu n %llu", kind == 1 ? 306 : 319, c, (int)w, (unsigned long long)loc, (unsigned long long)n);
            fills++; acc++;
        }
        h_cb_end(cb);
        CHECK(!memcmp(a0.p, a1.p, 4096), "case %u kind %u: buffer A differs", c, kind);
        CHECK(!memcmp(b0.p, b1.p, 4096), "case %u kind %u: buffer B differs", c, kind);
    }
    printf("301/306/319 equivalence: %u cases compared (%u fills), %u refusals agreed\n", acc, fills, rej);
    CHECK(acc > 200, "campaign too thin");
    h_buf_free(&a0); h_buf_free(&a1); h_buf_free(&b0); h_buf_free(&b1); h_buf_free(&st);
}

/* ---------------------------------------------------------------- explicit supersets ---------------------------------------------------------------- */
static void test_supersets(void) {
    h_buf_t sb = h_buf_make(1 << 12, 0), rb = h_buf_make(1 << 12, 0);
    lagfx_a64_obj_t bo; bobj(&bo, &sb);
    for (unsigned i = 0; i < sb.n; i++) sb.p[i] = (uint8_t)(i * 7 + 3);
    /* depth / stencil: single-aspect formats take part (old refused them), combined formats and a texture without the needed usage stay refused */
    struct { VkFormat f; uint32_t bytes; VkImageAspectFlags asp; bool accept; } ds[] = {
        { VK_FORMAT_D32_SFLOAT, 4, VK_IMAGE_ASPECT_DEPTH_BIT, true }, { VK_FORMAT_D16_UNORM, 2, VK_IMAGE_ASPECT_DEPTH_BIT, true }, { VK_FORMAT_S8_UINT, 1, VK_IMAGE_ASPECT_STENCIL_BIT, true },
        { VK_FORMAT_D32_SFLOAT_S8_UINT, 0, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, false },
    };
    for (unsigned i = 0; i < sizeof ds / sizeof *ds; i++) {
        timg_t t;
        if (!timg_make(&t, ds[i].f, VK_IMAGE_TYPE_2D, 8, 6, 1, 1, 1, ds[i].bytes, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, ds[i].asp)) { printf("SKIP ds format %d (no support)\n", (int)ds[i].f); continue; }
        lagfx_a64_obj_t m = t.o; m.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;   /* what the mirror creates: TRANSFER_DST only */
        const uint64_t org[3] = { 1, 1, 0 }, sz[3] = { 5, 3, 1 }; const uint32_t row = 8 * (ds[i].bytes ? ds[i].bytes : 4);
        lagfx_a64g_bufimg_t gp;
        box_t bx = { 1, 1, 0, 5, 3, 1, 0, 0 }; VkBufferImageCopy dummy;
        CHECK(!old_bufimg(&bo, &m, 16, row, 0, &bx, &dummy), "old code must refuse a depth / stencil texture");
        lagfx_a64g_why_t w = lagfx_a64g_bufimg_plan(&bo, &m, 16, row, 0, org, sz, 0, 0, true, &gp);
        CHECK((w == LAGFX_A64G_OK) == ds[i].accept, "ds format %d: 300 plan %s (why %d)", (int)ds[i].f, w == LAGFX_A64G_OK ? "accepted" : "refused", (int)w);
        w = lagfx_a64g_bufimg_plan(&bo, &m, 16, row, 0, org, sz, 0, 0, false, &gp);
        CHECK(w != LAGFX_A64G_OK, "ds format %d: 302 (needs TRANSFER_SRC the mirror does not give) must stay refused", (int)ds[i].f);
        if (ds[i].accept && w != LAGFX_A64G_OK) {
            w = lagfx_a64g_bufimg_plan(&bo, &m, 16, row, 0, org, sz, 0, 0, true, &gp);
            VkCommandBuffer cb = h_cb_begin();
            { VkClearDepthStencilValue z = { 0, 0 }; VkImageSubresourceRange rg = { ds[i].asp, 0, 1, 0, 1 }; vkCmdClearDepthStencilImage(cb, t.o.img, VK_IMAGE_LAYOUT_GENERAL, &z, 1, &rg); }
            h_all_barrier(cb);
            lagfx_a64g_bufimg_record(cb, &bo, &m, &gp, true);
            h_all_barrier(cb);
            VkBufferImageCopy back = { .bufferOffset = 0, .bufferRowLength = 8, .imageSubresource = { ds[i].asp, 0, 0, 1 }, .imageExtent = { 8, 6, 1 } };
            memset(rb.p, 0xEE, rb.n);
            vkCmdCopyImageToBuffer(cb, t.o.img, VK_IMAGE_LAYOUT_GENERAL, rb.b, 1, &back);
            h_cb_end(cb);
            /* the 5x3 box at (1,1) holds the source rows (row pitch `row`, offset 16); the rest of the image is the cleared 0 */
            bool ok = true;
            for (unsigned y = 0; y < 6; y++) for (unsigned x = 0; x < 8; x++) for (unsigned k = 0; k < ds[i].bytes; k++) {
                const bool in = x >= 1 && x < 6 && y >= 1 && y < 4;
                const uint8_t want = in ? sb.p[16 + (y - 1) * row + (x - 1) * ds[i].bytes + k] : 0;
                if (rb.p[(y * 8 + x) * ds[i].bytes + k] != want) ok = false;
            }
            CHECK(ok, "ds format %d: bytes after the buffer -> depth/stencil copy do not match the source", (int)ds[i].f);
        }
        timg_free(&t);
    }
    /* copy-compatible formats: old refused every format mismatch; the recorder takes size-compatible pairs (bit copy) and still refuses different texel sizes */
    {
        timg_t a, b, c;
        const VkImageUsageFlags u = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        assert(timg_make(&a, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, 8, 8, 1, 1, 1, 4, u, VK_IMAGE_ASPECT_COLOR_BIT));
        assert(timg_make(&b, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_TYPE_2D, 8, 8, 1, 1, 1, 4, u, VK_IMAGE_ASPECT_COLOR_BIT));
        assert(timg_make(&c, VK_FORMAT_R8_UNORM, VK_IMAGE_TYPE_2D, 8, 8, 1, 1, 1, 1, u, VK_IMAGE_ASPECT_COLOR_BIT));
        const uint64_t so[3] = { 0, 0, 0 }, sz[3] = { 8, 8, 1 };
        box_t s = { 0, 0, 0, 8, 8, 1, 0, 0 }; VkImageCopy dummy;
        CHECK(!old_imgimg(&a.o, &b.o, &s, &s, &dummy), "old code refused UNORM -> SRGB");
        lagfx_a64g_imgimg_t gp;
        CHECK(lagfx_a64g_imgimg_plan(&a.o, &b.o, so, so, sz, 0, 0, 0, 0, &gp) == LAGFX_A64G_OK, "UNORM -> SRGB (same texel size) is accepted by the recorder");
        CHECK(lagfx_a64g_imgimg_plan(&a.o, &c.o, so, so, sz, 0, 0, 0, 0, &gp) == LAGFX_A64G_FORMAT, "RGBA8 -> R8 (different texel size) stays refused");
        { h_buf_t pat = h_buf_make(1 << 12, 0); fill_img_pattern(&a.o, &pat); h_buf_free(&pat); }
        VkCommandBuffer cb = h_cb_begin(); clear_img(cb, &b.o); h_all_barrier(cb);
        lagfx_a64g_imgimg_plan(&a.o, &b.o, so, so, sz, 0, 0, 0, 0, &gp);
        lagfx_a64g_imgimg_record(cb, &a.o, &b.o, &gp);
        h_all_barrier(cb);
        h_buf_t r1 = h_buf_make(1 << 12, 0), r2 = h_buf_make(1 << 12, 0);
        readback(cb, &a.o, &r1); readback(cb, &b.o, &r2);
        h_cb_end(cb);
        CHECK(!memcmp(r1.p, r2.p, 8 * 8 * 4), "UNORM -> SRGB copy must be a bit copy");
        h_buf_free(&r1); h_buf_free(&r2); timg_free(&a); timg_free(&b); timg_free(&c);
    }
    /* compressed block sizes (uses the device's BC support when present): bytes_per_row is per row of blocks, extents round to blocks at the level edge */
    {
        VkPhysicalDeviceFeatures ft; vkGetPhysicalDeviceFeatures(g_phys, &ft);
        timg_t t; const VkImageUsageFlags u = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (ft.textureCompressionBC && timg_make(&t, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_IMAGE_TYPE_2D, 16, 12, 1, 1, 1, 8, u, VK_IMAGE_ASPECT_COLOR_BIT)) {
            const uint64_t org[3] = { 4, 4, 0 }, sz[3] = { 8, 8, 1 }; lagfx_a64g_bufimg_t gp;
            CHECK(lagfx_a64g_bufimg_plan(&bo, &t.o, 0, 16 /* 2 blocks x 8 B */, 0, org, sz, 0, 0, true, &gp) == LAGFX_A64G_OK && gp.c.bufferRowLength == 8, "BC1 8x8 box at 4,4: row of 2 blocks");
            const uint64_t org2[3] = { 2, 0, 0 };
            CHECK(lagfx_a64g_bufimg_plan(&bo, &t.o, 0, 16, 0, org2, sz, 0, 0, true, &gp) == LAGFX_A64G_BOX, "BC1 origin not on a block boundary is refused");
            CHECK(lagfx_a64g_bufimg_plan(&bo, &t.o, 0, 12, 0, org, sz, 0, 0, true, &gp) != LAGFX_A64G_OK, "BC1 row pitch smaller than the blocks of a row is refused");
            timg_free(&t);
        } else printf("SKIP compressed (no BC support on this device)\n");
    }
    h_buf_free(&sb); h_buf_free(&rb);
}

int main(void) {
    if (!h_vk_init(false)) { printf("SKIP: no Vulkan device\n"); return 77; }
    printf("validation layer: %s\n", g_val_on ? "on" : "absent (validation errors not counted)");
    test_format_table();
    test_bufimg();
    test_imgimg();
    test_buffers();
    test_supersets();
    CHECK(g_valerr == 0, "%u validation errors", g_valerr);
    printf("%d checks, %d failed, %u validation errors\n", g_checks, g_fail, g_valerr);
    printf(g_fail ? "FAIL\n" : "ALL PASS\n");
    return g_fail != 0;
}
#endif
