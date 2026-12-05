/* LOAD / STORE preservation with explicit pixel bytes (BGRA8 and RGBA16Float), legacy render pass vs dynamic rendering, byte-for-byte compared.
 *  A) pass 1 CLEAR blue (no draw), pass 2 LOAD + red triangle: outside the triangle == blue bytes, inside == red bytes (the LOAD kept the clear).
 *  B) clear-then-preserve: pass 1 CLEAR blue, pass 2 LOAD with NO draw: every pixel is still the blue bytes.
 *  C) STORE keeps drawn content: pass 1 CLEAR blue + red triangle, pass 2 LOAD with no draw: identical to the single-pass result.
 *  Negative (the test discriminates): pass 2 with CLEAR to green instead of LOAD must produce a different image (all green), so a LOAD silently turned into a CLEAR could not pass A/B/C.
 *  DontCare is never used and never asserted. lavapipe only (S23/Y700 behaviour is not claimed). SPDX-License-Identifier: MIT */
#include "pixel-harness.h"

static void run_fmt(VkFormat fmt, unsigned bpp, const uint8_t *blue, const uint8_t *red, const uint8_t *green, bool legacy, uint8_t *keep_out) {
    ph_cfg_t c = { .natt = 1, .fmt = { fmt, fmt }, .bpp = { bpp, bpp } };
    VkRenderPass rp = legacy ? ph_rp(&c, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) : VK_NULL_HANDLE;
    VkPipeline pipe = ph_pipe(&c, legacy, rp, k_fs_spv, sizeof k_fs_spv);   /* FS writes red at Location 0 */
    VkClearColorValue cb_ = { .float32 = { 0.f, 0.f, 1.f, 1.f } }, cg = { .float32 = { 0.f, 1.f, 0.f, 1.f } };
    uint8_t a[W * H * 8], b[W * H * 8], s[W * H * 8], one[W * H * 8], neg[W * H * 8], *o[2];
    ph_pass_t clr_only = { VK_ATTACHMENT_LOAD_OP_CLEAR, { cb_, cb_ }, NULL }, clr_draw = { VK_ATTACHMENT_LOAD_OP_CLEAR, { cb_, cb_ }, pipe };
    ph_pass_t load_draw = { VK_ATTACHMENT_LOAD_OP_LOAD, { cg, cg }, pipe }, load_empty = { VK_ATTACHMENT_LOAD_OP_LOAD, { cg, cg }, NULL }, clear_green = { VK_ATTACHMENT_LOAD_OP_CLEAR, { cg, cg }, NULL };
    /* A */ o[0] = a; ph_run(&c, legacy, &clr_only, &load_draw, rp, o);
    uint32_t nred = ph_count_eq(a, red, bpp), nblue = ph_count_eq(a, blue, bpp);
    assert(nred > 20u && nblue > 20u && nred + nblue == W * H);          /* A: red triangle + the LOADed blue, nothing else (explicit bytes) */
    /* B */ o[0] = b; ph_run(&c, legacy, &clr_only, &load_empty, rp, o);
    assert(ph_count_eq(b, blue, bpp) == W * H);                          /* B: LOAD of an untouched clear preserves every pixel */
    /* C */ o[0] = one; ph_run(&c, legacy, &clr_draw, &clr_draw, rp, o);   /* reference: pass 2 re-clears + redraws -> the single-triangle image */
    o[0] = s; ph_run(&c, legacy, &clr_draw, &load_empty, rp, o);
    assert(memcmp(s, one, (size_t)W * H * bpp) == 0);                    /* C: STORE + LOAD preserved the drawn triangle byte-for-byte */
    assert(memcmp(s, a, (size_t)W * H * bpp) == 0);                      /* same triangle as A: LOAD-then-draw == clear-draw-then-LOAD */
    /* negative */ o[0] = neg; ph_run(&c, legacy, &clr_only, &clear_green, rp, o);
    assert(ph_count_eq(neg, green, bpp) == W * H && memcmp(neg, b, (size_t)W * H * bpp) != 0);   /* a CLEAR in pass 2 destroys the content: the expectations above can fail */
    assert(memcmp(blue, green, bpp) != 0 && memcmp(blue, red, bpp) != 0 && memcmp(red, green, bpp) != 0);   /* the explicit byte patterns are distinct (no vacuous equality) */
    memcpy(keep_out, a, (size_t)W * H * bpp);
    vkDestroyPipeline(g_vk->device, pipe, NULL); if (rp) vkDestroyRenderPass(g_vk->device, rp, NULL);
    printf("PASS: %s, %s: LOAD preserves the clear, STORE+LOAD preserves the drawn triangle, CLEAR in pass 2 is detected\n", legacy ? "legacy render pass" : "dynamic rendering", bpp == 8 ? "RGBA16Float" : "BGRA8");
}

int main(void) {
    lagfx_device_t *dv = ph_open(); if (!dv) { puts("SKIP: no Vulkan device"); return 77; }
    for (int f = 0; f < 2; f++) {
        VkFormat fmt = f ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_B8G8R8A8_UNORM; unsigned bpp = f ? 8 : 4;
        const uint8_t *bl = f ? F16_BLUE : BGRA8_BLUE, *re = f ? F16_RED : BGRA8_RED, *gr = f ? F16_GREEN : BGRA8_GREEN;
        uint8_t leg[W * H * 8], dyn[W * H * 8];
        run_fmt(fmt, bpp, bl, re, gr, true, leg);
        if (g_vk->have_dynamic_rendering) { run_fmt(fmt, bpp, bl, re, gr, false, dyn); assert(memcmp(leg, dyn, (size_t)W * H * bpp) == 0); printf("PASS: legacy and dynamic images are byte-identical (%s)\n", f ? "RGBA16Float" : "BGRA8"); }
        else puts("NOTE: device without dynamic rendering: only the legacy path ran");
    }
    lagfx_device_free(dv); return 0;
}
