/* A fragment function whose output is Metal `[[color(N)]]` (AIR node `!{!"air.render_target", i32 N, i32 0, ...}`) must write colour attachment N.
 * Captured case (S26 run 20261208-080244-526, passes 48 / 53): pipe 127 = function TimgA2S1Xhfcu_IsrcM0, ONE output "color1" (render target 1), guest write masks 0,f: the
 * translated SPIR-V declared that output at Location 0, so Vulkan (a) wrote nothing to attachment 1 (the unwritten-output mask, pipeline_build.c, zeroes it) and (b) would have
 * written attachment 0, which the guest masks off. Attachment 1 (RGBA16F) then kept its undefined DONT_CARE contents (g7-focus-stat: NaN / Inf / negative).
 *  A) translate rt_out{0,1}_fragment.air.bc (hand-written with llvm-as, NOT Apple output; tests/fixtures/gen-rt-out-fixtures.sh): the single Output variable carries Location == N.
 *  B) lavapipe, BGRA8 + RGBA16Float, both cleared blue in pass 1, pass 2 LOAD + draw with the translated FS (red, 1,0,0,1): for N = 1 attachment 1 holds the red triangle on blue and
 *     attachment 0 is untouched (all blue); for N = 0 the mirror image. Expected bytes are literal (BGRA8_RED / F16_RED ...), not computed from the code under test.
 * Scope: source + host lavapipe. Nothing here is Adreno / device evidence. SPDX-License-Identifier: MIT */
#include "pixel-harness.h"
#include "air/bitcode_reader.h"
#include "air2spv/translate.h"

#ifndef SRCDIR
#define SRCDIR "."
#endif

static uint8_t *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb"); if (!f) return NULL; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *b = malloc((size_t)sz); if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; } fclose(f); *n = (size_t)sz; return b;
}
static uint32_t *translate(const char *name, size_t *bytes) {
    char path[512]; snprintf(path, sizeof path, SRCDIR "/fixtures/%s", name);
    size_t n = 0; uint8_t *air = slurp(path, &n); assert(air);
    lagfx_air_module_t *m = NULL; assert(lagfx_air_module_open(air, n, &m) == LAGFX_OK && m);
    uint8_t *spv = NULL; size_t sz = 0; assert(lagfx_air2spv_translate_module(m, &spv, &sz) == LAGFX_OK && spv && sz >= 20u);
    lagfx_air_module_free(m); free(air); *bytes = sz; return (uint32_t *)(void *)spv;
}
/* Location of the ONE fragment Output variable (plain SPIR-V walk; asserts there is exactly one) */
static int out_location(const uint32_t *w, size_t nw) {
    uint32_t out_id = 0, loc_of[256]; for (int i = 0; i < 256; i++) loc_of[i] = 0xffffffffu; int nout = 0;
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; assert(wc);
        if (op == 59u && wc >= 4u && w[i + 3] == 3u) { out_id = w[i + 2]; nout++; }                       /* OpVariable ... Output */
        if (op == 71u && wc >= 4u && w[i + 2] == 30u && w[i + 1] < 256u) loc_of[w[i + 1]] = w[i + 3];     /* OpDecorate Location */
        i += wc; }
    assert(nout == 1 && out_id < 256u && loc_of[out_id] != 0xffffffffu); return (int)loc_of[out_id];
}
static void run_case(int n, bool legacy) {
    size_t sz = 0; char nm[64]; snprintf(nm, sizeof nm, "rt_out%d_fragment.air.bc", n);
    uint32_t *spv = translate(nm, &sz);
    assert(out_location(spv, sz / 4u) == n);                                                            /* A */
    ph_cfg_t c = { .natt = 2, .fmt = { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT }, .bpp = { 4, 8 } };
    VkRenderPass rp = legacy ? ph_rp(&c, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) : VK_NULL_HANDLE;
    VkPipeline pipe = ph_pipe(&c, legacy, rp, spv, sz);
    VkClearColorValue cb_ = { .float32 = { 0.f, 0.f, 1.f, 1.f } };
    ph_pass_t p1 = { VK_ATTACHMENT_LOAD_OP_CLEAR, { cb_, cb_ }, NULL }, p2 = { VK_ATTACHMENT_LOAD_OP_LOAD, { cb_, cb_ }, pipe };
    uint8_t a0[W * H * 4], a1[W * H * 8], *o[2] = { a0, a1 };
    ph_run(&c, legacy, &p1, &p2, rp, o);
    uint32_t red0 = ph_count_eq(a0, BGRA8_RED, 4), blue0 = ph_count_eq(a0, BGRA8_BLUE, 4), red1 = ph_count_eq(a1, F16_RED, 8), blue1 = ph_count_eq(a1, F16_BLUE, 8);
    if (n == 1) { assert(red1 > 20u && red1 + blue1 == W * H); assert(blue0 == W * H && red0 == 0u); }   /* B: slot 1 drawn, slot 0 untouched */
    else        { assert(red0 > 20u && red0 + blue0 == W * H); assert(blue1 == W * H && red1 == 0u); }   /* control: slot 0 drawn, slot 1 untouched */
    printf("PASS: %s, function returns [[color(%d)]]: Location %d, red triangle in attachment %d only (%u px), the other attachment untouched\n", legacy ? "legacy render pass" : "dynamic rendering", n, n, n, n ? red1 : red0);
    vkDestroyPipeline(g_vk->device, pipe, NULL); if (rp) vkDestroyRenderPass(g_vk->device, rp, NULL); free(spv);
}
int main(void) {
    lagfx_device_t *dv = ph_open(); if (!dv) { puts("SKIP: no Vulkan device"); return 77; }
    for (int n = 0; n < 2; n++) { run_case(n, true); if (g_vk->have_dynamic_rendering) run_case(n, false); }
    lagfx_device_free(dv); return 0;
}
