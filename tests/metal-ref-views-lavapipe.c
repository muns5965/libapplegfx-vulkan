/* Apple A17 Pro fixture t3sample, the cases that are NOT the sampler/border matrix (that is metal-ref-sampling-lavapipe.c): the 5 `read-<format>` cases (texture.read at five texels, class
 * documented) and the 22 `view-<name>-sample|read` cases (swizzled views, BGRA8 and sRGB pixel-format views of an RGBA8 texture, R8 views; sample is class documented, read class
 * observed-hardware). Five texels of a 4x4 texture whose texel value is 10*(3x+5y+1), output rgba32float (80 bytes per case), tolerance abs:1e-6 (sRGB view abs:2e-3).
 *
 * lagfx path (real): executor begin pass / viewport / pipeline / texture bind (tag 114) / sampler bind (tag 112, sampler object decoded by lagfx_a64_sampler_decode_ex) / draw, the mirror
 * texture creation + upload from guest pages for Metal pixel formats A8Unorm (1), R8Unorm (10), RG8Unorm (30), R16Float (25), RGBA8Unorm (70) (vulkan/pixfmt table), the sampled view that
 * arm64_resources.c builds (the A8Unorm component swizzle (0,0,0,R)), the RGBA32Float render target + read-back, colour state from a forged PSO via lagfx_a64_decode_color_att.
 * NOT real: the fragment shaders (SPIR-V stand-ins for the MSL compute kernel: OpImageFetch for read(), OpImageSampleExplicitLod for sample()) - the AIR translation of read() / sample()
 * is not exercised here - and the pipeline resolver (a test table). One draw covers five pixels (x = 0..4) instead of one compute thread per point.
 *
 * NOT COMPARABLE (no lagfx input exists for it, so there is no lagfx result and none is claimed): every case whose Apple operation is a texture VIEW with a per-view component swizzle or a
 * pixel-format reinterpretation (rgba8-swz-*, r8-swz-*, rgba8-view-bgra8, rgba8-view-srgb). arm64_resources.c has no swizzle input except the fixed A8Unorm one (lines 2840, 2924), and the
 * texture-view object types 7 / 8 / 0x1b are not decoded (lagfx_a64_res_make_sub_view, line 2905-2907: "Same-format views only", "not used by any guest path yet").
 * Lavapipe only; no Android / Adreno run. Exit 77 without a device. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define NVPN 48u
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main
#include "metal-ref-common.h"
#include "metal-ref-exec.h"
#include "metal-ref-shaders.h"

#define TT 1u      /* the sampled 4x4 texture */
#define TR 2u      /* the 5x1 RGBA32Float render target */
#define RS 3u      /* sampler object */
#define PREAD 10u
#define PSAMP 11u
#define VPN_TT 20u
#define VPN_TR 21u

/* ---- the Apple test's texture, points and CPU model (public definitions; same formulas as the Apple harness' model, rewritten here) ---- */
static const char *FN[5] = { "a8unorm", "r8unorm", "rg8unorm", "r16float", "rgba8unorm" };
static uint32_t FMT[5] = { 1, 10, 30, 25, 70 };   /* Metal pixel formats; LAGFX_TEST_MUTATION=1 makes the A8 texture an R8Unorm one (no (0,0,0,R) view swizzle), registered as a test that must fail */
static const int BPP[5] = { 1, 1, 2, 2, 4 };
static const int TX[5][2] = { { 0, 0 }, { 3, 0 }, { 0, 3 }, { 3, 3 }, { 1, 2 } };
static void make_texels(int f, uint8_t *o) {
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
        int v = 10 * (3 * x + 5 * y + 1); uint8_t *p = o + (y * 4 + x) * BPP[f];
        if (f <= 1) p[0] = (uint8_t)v;
        else if (f == 2) { p[0] = (uint8_t)v; p[1] = (uint8_t)(255 - v); }
        else if (f == 3) { uint16_t h = mr_f16_from_double(v / 32.0); p[0] = (uint8_t)h; p[1] = (uint8_t)(h >> 8); }
        else { p[0] = (uint8_t)v; p[1] = (uint8_t)(v + 1); p[2] = (uint8_t)(255 - v); p[3] = (uint8_t)(128 + 4 * x + y); }
    }
}
static void decode(int f, int x, int y, double o[4]) {   /* what Metal returns for a texel of that format: A8 -> (0,0,0,a); R8 -> (r,0,0,1); RG8 -> (r,g,0,1); R16F -> (r,0,0,1) */
    uint8_t t[64]; make_texels(f, t); const uint8_t *p = t + (y * 4 + x) * BPP[f]; double v = p[0] / 255.0;
    if (f == 0) { o[0] = o[1] = o[2] = 0; o[3] = v; } else if (f == 1) { o[0] = v; o[1] = o[2] = 0; o[3] = 1; } else if (f == 2) { o[0] = v; o[1] = p[1] / 255.0; o[2] = 0; o[3] = 1; }
    else if (f == 3) { o[0] = mr_f16_to_double((uint16_t)(p[0] | p[1] << 8)); o[1] = o[2] = 0; o[3] = 1; } else { o[0] = v; o[1] = p[1] / 255.0; o[2] = p[2] / 255.0; o[3] = p[3] / 255.0; }
}
static void model_read(int f, float *out) { for (int i = 0; i < 5; i++) { double d[4]; decode(f, TX[i][0], TX[i][1], d); for (int c = 0; c < 4; c++) out[i * 4 + c] = (float)d[c]; } }
/* views: swizzle raw values 0 zero, 1 one, 2 r, 3 g, 4 b, 5 a; kind 0 same format, 1 BGRA8 view, 2 RGBA8 sRGB view */
static const struct { const char *name; int base; int swz[4]; int kind; } VW[11] = {
    { "rgba8-base", 4, { 2, 3, 4, 5 }, 0 }, { "rgba8-swz-bgra", 4, { 4, 3, 2, 5 }, 0 }, { "rgba8-swz-argb", 4, { 5, 2, 3, 4 }, 0 }, { "rgba8-swz-zero-one-r-a", 4, { 0, 1, 2, 5 }, 0 },
    { "rgba8-swz-ones", 4, { 1, 1, 1, 1 }, 0 }, { "rgba8-swz-rrr1", 4, { 2, 2, 2, 1 }, 0 }, { "rgba8-swz-000a", 4, { 0, 0, 0, 5 }, 0 }, { "r8-swz-rrr1", 1, { 2, 2, 2, 1 }, 0 },
    { "r8-swz-000r", 1, { 0, 0, 0, 2 }, 0 }, { "rgba8-view-bgra8", 4, { 2, 3, 4, 5 }, 1 }, { "rgba8-view-srgb", 4, { 2, 3, 4, 5 }, 2 } };
static void model_view(int v, float *out) {
    for (int i = 0; i < 5; i++) {
        double b[4], s[6]; decode(VW[v].base, TX[i][0], TX[i][1], b);
        if (VW[v].kind == 1) { double t = b[0]; b[0] = b[2]; b[2] = t; }
        if (VW[v].kind == 2) for (int c = 0; c < 3; c++) b[c] = b[c] <= 0.04045 ? b[c] / 12.92 : pow((b[c] + 0.055) / 1.055, 2.4);
        s[0] = 0; s[1] = 1; s[2] = b[0]; s[3] = b[1]; s[4] = b[2]; s[5] = b[3];
        for (int c = 0; c < 4; c++) out[i * 4 + c] = (float)s[VW[v].swz[c]];
    }
}

/* ---- lagfx executor run: one draw, 5 pixels ---- */
static struct { VkShaderModule vs, fread, fsamp; VkDescriptorSetLayout dsl; VkPipelineLayout pl; } g_v;
static bool v_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_v.vs) {
        g_v.vs = mr_mod(k_mr_fb_vs_prims, sizeof k_mr_fb_vs_prims); g_v.fread = mr_mod(k_mr_view_fs_read, sizeof k_mr_view_fs_read); g_v.fsamp = mr_mod(k_mr_view_fs_sample, sizeof k_mr_view_fs_sample);
        VkDescriptorSetLayoutBinding b[2] = { { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT },
                                              { .binding = 25, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_v.dsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_v.dsl };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_v.pl) == VK_SUCCESS);
    }
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_v.vs; out->desc.fragment_shader = ref == PREAD ? g_v.fread : g_v.fsamp;
    out->desc.layout = g_v.pl; out->dsl = g_v.dsl; out->n_bind = 2;
    out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_IMAGE, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
    out->bind[1].binding = 25, out->bind[1].kind = LAGFX_A64_BIND_SAMPLER, out->bind[1].stage = 1, out->bind[1].metal_index = 0;
    mr_att_t a[1] = { MR_ATT(125) }; bool ok = mr_desc_from_pso(&out->desc, 1, a, NULL); assert(ok);
    return true;
}
static uint32_t sampler_word(int mode) { return (uint32_t)mode << 8 | (uint32_t)mode << 12 | (uint32_t)mode << 16 | 1u << 31; }   /* nearest, address mode `mode` (4 = clamp_to_zero) on s/t/r */
static void p32(uint8_t *b, uint32_t o, uint32_t v) { memcpy(b + o, &v, 4); }
static bool run_view(int f, bool sample, float *out20, const char **note) {
    lagfx_protocol_t *p = mr_proto(v_resolver);
    uint8_t tex[64]; make_texels(f, tex);
    mr_put_tex(TT, VPN_TT, FMT[f], 4, 4, (uint32_t)BPP[f], tex);
    mr_put_tex(TR, VPN_TR, 125, 5, 1, 16, NULL);
    mr_put_sampler(RS, sampler_word(4));
    mr_put_pipe(PREAD); mr_put_pipe(PSAMP);
    static const double z[4] = { 0, 0, 0, 0 };
    cb_reset(); cb_pass(TR, 2, z); cb_viewport(5, 1); cb_pipeline(sample ? PSAMP : PREAD);
    { uint8_t r[12]; p32(r, 0, 0), p32(r, 4, 1), p32(r, 8, TT); cb_cmd(114, r, 12); p32(r, 8, RS); cb_cmd(112, r, 12); }
    cb_draw(0, 3);
    const uint32_t refs[5] = { TT, TR, RS, PREAD, PSAMP }, fl[5] = { 1, 2, 1, 0, 0 };
    mr_exec(p, 1, cb_finish(), refs, fl, 5);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    static char buf[160]; snprintf(buf, sizeof buf, "exec: draws=%llu skipped=%llu submit_failed=%llu", (unsigned long long)R->draws, (unsigned long long)R->draws_skipped, (unsigned long long)R->submit_failed); *note = buf;
    bool ok = R->draws == 1 && R->submit_failed == 0 && mr_readback(p, TR, out20, 80);
    mr_done(p);
    return ok;
}

int main(int argc, char **argv) {
    int rc = mr_init(argc, argv); if (rc) return rc;
    mr_validation_allows();
    { const char *m = getenv("LAGFX_TEST_MUTATION"); if (m && atoi(m) == 1) { FMT[0] = 10; g_strict = true; printf("[MUTATION 1: A8 texture created as R8Unorm]\n"); } }
    g_mem = calloc(1, MEM_SIZE); g_dev = make_device(); assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    printf("host Vulkan device: %s\n", g_dev->vk->phys_props.deviceName);
    mr_stats_t st = { .name = "t3sample views + read (27 cases)" };
    float rd[5][20], sm[5][20], model[20]; const char *nrd[5], *nsm[5];
    for (int f = 0; f < 5; f++) { if (!run_view(f, false, rd[f], &nrd[f])) MR_FAIL("read run failed for %s (%s)", FN[f], nrd[f]); if (!run_view(f, true, sm[f], &nsm[f])) MR_FAIL("sample run failed for %s (%s)", FN[f], nsm[f]); }
    /* read-<format>: five documented cases */
    for (int f = 0; f < 5; f++) { char id[64]; snprintf(id, sizeof id, "read-%s", FN[f]); model_read(f, model); mr_case(&st, "t3sample", id, (const uint8_t *)model, (const uint8_t *)rd[f], 80, nrd[f]); }
    /* view-*: comparable only where the product has the input: the base (unswizzled, same format) view. A swizzle / BGRA8 / sRGB view has no lagfx input (header). */
    for (int v = 0; v < 11; v++) for (int mode = 0; mode < 2; mode++) {
        char id[96]; snprintf(id, sizeof id, "view-%s-%s", VW[v].name, mode == 0 ? "sample" : "read"); model_view(v, model);
        if (v == 0) mr_case(&st, "t3sample", id, (const uint8_t *)model, (const uint8_t *)(mode == 0 ? sm[4] : rd[4]), 80, mode == 0 ? nsm[4] : nrd[4]);
        else mr_case_nc(&st, "t3sample", id, (const uint8_t *)model, 80, v == 8 ? "R8 + swizzle (0,0,0,R): no per-view swizzle input in lagfx (only the fixed A8Unorm format maps to it)" :
                         VW[v].kind ? "pixel-format view (texture-view object types 7/8/0x1b are not decoded; arm64_resources.c:2905)" : "per-view component swizzle: no lagfx input (arm64_resources.c:2840/2924 only A8Unorm)");
    }
    mr_summary(&st);
    printf("note: lavapipe only, no Android / Adreno run; read()/sample() are SPIR-V stand-ins, not translated AIR\n");
    if (lagfx_test_validation_expect(g_dev->vk, "metal-ref-views") != 0) { puts("FAIL: validation"); g_fail++; }
    printf("%s metal-ref-views-lavapipe (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
