/* Mixed-format MRT: slot 0 BGRA8 and slot 1 RGBA16Float in ONE pass (two-output fragment shader: red at Location 0, green at Location 1), explicit bytes per slot, legacy vs dynamic.
 *  A) single pass CLEAR blue + draw: slot0 = red/blue BGRA8 bytes, slot1 = green/blue RGBA16F bytes, the same triangle coverage in both slots.
 *  B) pass 2 LOAD with no draw preserves both slots byte-for-byte (per-format LOAD/STORE).
 *  Negative: the BGRA8 expectation bytes must NOT match slot1 and vice versa (a swapped format/slot mapping would fail), and a pass-2 CLEAR changes both slots.
 *  DontCare is never used or asserted. SPDX-License-Identifier: MIT */
#include "pixel-harness.h"

static void run_path(bool legacy, uint8_t *keep0, uint8_t *keep1) {
    ph_cfg_t c = { .natt = 2, .fmt = { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT }, .bpp = { 4, 8 } };
    VkRenderPass rp = legacy ? ph_rp(&c, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) : VK_NULL_HANDLE;
    VkPipeline pipe = ph_pipe(&c, legacy, rp, k_fs_two_output_spv, sizeof k_fs_two_output_spv);
    VkClearColorValue cb_ = { .float32 = { 0.f, 0.f, 1.f, 1.f } }, cg = { .float32 = { 0.f, 1.f, 0.f, 1.f } };
    ph_pass_t p1 = { VK_ATTACHMENT_LOAD_OP_CLEAR, { cb_, cb_ }, pipe }, load_empty = { VK_ATTACHMENT_LOAD_OP_LOAD, { cg, cg }, NULL }, clear_green = { VK_ATTACHMENT_LOAD_OP_CLEAR, { cg, cg }, NULL };
    uint8_t s0[W * H * 4], s1[W * H * 8], t0[W * H * 4], t1[W * H * 8], n0[W * H * 4], n1[W * H * 8]; uint8_t *o[2];
    o[0] = s0; o[1] = s1; ph_run(&c, legacy, &p1, &load_empty, rp, o);
    uint32_t r0 = ph_count_eq(s0, BGRA8_RED, 4), b0 = ph_count_eq(s0, BGRA8_BLUE, 4), g1 = ph_count_eq(s1, F16_GREEN, 8), b1 = ph_count_eq(s1, F16_BLUE, 8);
    assert(r0 > 20u && b0 > 20u && r0 + b0 == W * H);                    /* slot0 (BGRA8): red triangle on blue, explicit bytes */
    assert(g1 > 20u && b1 > 20u && g1 + b1 == W * H);                    /* slot1 (RGBA16F): green triangle on blue, explicit bytes */
    assert(r0 == g1 && b0 == b1);                                        /* the same coverage in both slots */
    for (int i = 0; i < W * H; i++) assert((!memcmp(s0 + i * 4, BGRA8_RED, 4)) == (!memcmp(s1 + (size_t)i * 8, F16_GREEN, 8)));   /* pixel-for-pixel same triangle */
    /* B: the pass-2 LOAD (no draw, listed in s0/s1 above) preserved both slots; compare against a run whose pass 2 redraws the same triangle with a fresh clear */
    ph_pass_t again = p1; o[0] = t0; o[1] = t1; ph_run(&c, legacy, &p1, &again, rp, o);
    assert(memcmp(s0, t0, sizeof s0) == 0 && memcmp(s1, t1, sizeof s1) == 0);
    /* negative */
    assert(memcmp(BGRA8_RED, F16_GREEN, 4) != 0);
    o[0] = n0; o[1] = n1; ph_run(&c, legacy, &p1, &clear_green, rp, o);
    assert(ph_count_eq(n0, BGRA8_GREEN, 4) == W * H && ph_count_eq(n1, F16_GREEN, 8) == W * H && memcmp(n0, s0, sizeof n0) != 0 && memcmp(n1, s1, sizeof n1) != 0);   /* a CLEAR in pass 2 would be caught in both slots */
    assert(ph_count_eq(s0, BGRA8_GREEN, 4) == 0 && ph_count_eq(s1, F16_RED, 8) == 0);   /* no cross-slot colour mix-up (slot0 never green, slot1 never red) */
    memcpy(keep0, s0, sizeof s0); memcpy(keep1, s1, sizeof s1);
    vkDestroyPipeline(g_vk->device, pipe, NULL); if (rp) vkDestroyRenderPass(g_vk->device, rp, NULL);
    printf("PASS: %s: BGRA8 + RGBA16Float in one pass hold their own explicit bytes (red/green triangle on blue), LOAD preserves both\n", legacy ? "legacy render pass" : "dynamic rendering");
}

int main(void) {
    lagfx_device_t *dv = ph_open(); if (!dv) { puts("SKIP: no Vulkan device"); return 77; }
    uint8_t l0[W * H * 4], l1[W * H * 8], d0[W * H * 4], d1[W * H * 8];
    run_path(true, l0, l1);
    if (g_vk->have_dynamic_rendering) { run_path(false, d0, d1); assert(memcmp(l0, d0, sizeof l0) == 0 && memcmp(l1, d1, sizeof l1) == 0); puts("PASS: legacy and dynamic mixed-format images are byte-identical"); }
    else puts("NOTE: device without dynamic rendering: only the legacy path ran");
    lagfx_device_free(dv); return 0;
}
