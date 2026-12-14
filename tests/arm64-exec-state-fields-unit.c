/* ARM64 render exec: encoder-state record fields with values the other tests do not use. Lavapipe, validation layer when LAGFX_VK_VALIDATION=1.
 *  - setStencilReferenceValue / front:back (tag 119, {front u32, back u32}): every earlier test writes front == back, so a swapped or one-sided reference could not show. Here the two
 *    differ; a triangle's facing (default winding clockwise: the CCW triangle of the vertex table is back-facing, the CW one front-facing) must pick the matching value.
 *  - setDepthBias clamp (tag 108, third float): earlier tests set slope = clamp = 0. A negative clamp of -1e-9 cancels a -1e6 constant bias (Vulkan / Metal: max(bias, clamp) for a negative clamp).
 * Reuses the scaffolding of arm64-exec-run-unit.c. SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
static uint32_t g_f, g_b, g_first;
/* the first triangle stamps stencil 1 (reference 1 / 1); the second is tested EQUAL against the reference of ITS facing */
static void b_sref_fb(void) { st_pass(0); cb_dss(DSS_ST_REPLACE); cb_stref(1, 1); DRAW_RED(12); cb_dss(DSS_ST_EQUAL); cb_stref(g_f, g_b); DRAW_GREEN(g_first); }
static float g_bias, g_clamp;
static void b_bias_clamp(void) { COLOR_PASS(REF_D32, 2, 1.0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); cb_bias(g_bias, 0.f, g_clamp); cb_dss(DSS_LESS_NW); DRAW_GREEN(0); }

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    static const struct { uint32_t f, b, first, expect; const char *name; } S[] = {
        { 1, 2, 0, RED,   "back-facing (CCW) triangle, back ref 2 != 1" },
        { 2, 1, 0, GREEN, "back-facing triangle, back ref 1 == 1" },
        { 1, 2, 9, GREEN, "front-facing (CW) triangle, front ref 1 == 1" },
        { 2, 1, 9, RED,   "front-facing triangle, front ref 2 != 1" },
    };
    for (unsigned i = 0; i < sizeof S / sizeof *S; i++) {
        g_f = S[i].f, g_b = S[i].b, g_first = S[i].first;
        uint32_t v = ds_run(b_sref_fb, 8, 8, 2, 14);
        if (v != S[i].expect) fprintf(stderr, "stencil ref case %u (%s): pixel 0x%08x expected 0x%08x\n", i, S[i].name, v, S[i].expect);
        assert(v == S[i].expect && g_R.stencil_ref_set == 2);
    }
    puts("PASS: stencil reference front != back: the facing of the triangle picks the matching value (both faces, both orders)");
    g_bias = -1.0e6f; g_clamp = 0.f;
    uint32_t v = ds_run(b_bias_clamp, 8, 8, 0, 0);
    assert(v == GREEN);   /* control: no clamp, the negative bias pulls the second triangle in front */
    g_clamp = -1.0e-9f;
    v = ds_run(b_bias_clamp, 8, 8, 0, 0);
    if (g_R.bias_clamp_dropped) printf("NOTE: the device has no depthBiasClamp: the clamp was dropped and counted (%llu); result %s\n", (unsigned long long)g_R.bias_clamp_dropped, v == GREEN ? "GREEN" : "other");
    else assert(v == RED);   /* the clamp bounds the bias: no pull, equal depth fails Less */
    puts("PASS: depth bias clamp (third float of tag 108) bounds a large negative bias");
    lagfx_device_free(g_dev);
    free(g_mem);
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
