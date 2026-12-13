/* Apple A17 Pro fixture t1blend (79 cases) versus lagfx's ARM64 executor on the host Vulkan device (lavapipe).
 * Apple test (ios/RefTest, Core/rt_s3.c T1 / App/Stage3/S3Blend.swift): an n x n target (16x16 for the 8-bit formats, 8x8 for RGBA16Float) is cleared to 0, a first draw WITHOUT blending
 * writes destination colour D[x] into every pixel of column x (n*n one-pixel quads), a second draw with the blend state under test writes source colour S[y] into row y, blend colour
 * (0.25, 0.5, 0.75, 0.125). 36 configurations (source factor 0..14 with destination ZERO; destination factor 0..14 except 10 with source ZERO; operations add / subtract / reverse subtract /
 * min / max with ONE, ONE; two further factor pairs), the same factor and operation for rgb and alpha. Formats RGBA8Unorm (36, class documented, tolerance lsb:1), BGRA8Unorm (7 of the
 * configurations, documented, lsb:1), RGBA16Float (36, observed-hardware, ulp:1) = 79 cases.
 *
 * lagfx path (real): the blend state of each pipeline is a forged colour-attachment descriptor in the real serialized grammar (pixel format 70 / 80 / 115, blendingEnabled, the six factor /
 * operation tokens) decoded by lagfx_a64_decode_color_att and mapped to VkBlendFactor / VkBlendOp by lagfx_a64_blend_to_desc_ex (the MTLBlendFactor / MTLBlendOperation numbers of the
 * serialization, mapped by the real table), built by the executor's pipeline builder (blend_for_formats, dynamic blend constants when a factor uses them), setBlendColor (tag 101 ->
 * vkCmdSetBlendConstants), clear / draw / viewport records of the executor, mirror render targets, read-back. NOT real: the two shaders (SPIR-V stand-ins that pass a per-vertex colour
 * through; tests/metal-ref-shaders/col_*.spvasm) and the pipeline resolver (a test table); the guest vertex data is a plain vertex buffer (interleaved float2 position + float4 colour) instead of
 * the Metal vertex_id / buffer indexing of the MSL source.
 * Mutation (LAGFX_TEST_MUTATION=1): configuration 4's source factor is changed to ONE_MINUS_SRC_ALPHA in the descriptor; registered as a test that must fail.
 * Lavapipe only; no Android / Adreno run. Exit 77 without a device. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define NVPN 48u
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main
#include "metal-ref-common.h"
#include "metal-ref-exec.h"
#include "metal-ref-shaders.h"

#define TT 1u
#define VBD 2u
#define VBS 3u
#define PRE 10u
#define PBL 11u
#define VPN_TT 20u
#define VPN_VBD 24u
#define VPN_VBS 30u

/* ---- the Apple tables (test parameters) and CPU model: premultiplied-agnostic fixed-function blend equations, result clamped to [0,1] and rounded to nearest for unorm8, IEEE half for RGBA16F ---- */
static const uint8_t S8[16][4] = { {0,0,0,0},{255,255,255,255},{255,0,0,128},{0,255,0,221},{0,0,255,1},{128,128,128,128},{200,100,50,254},{10,20,30,40},
    {255,128,0,255},{1,2,3,0},{64,191,32,96},{250,250,250,250},{17,34,51,68},{221,221,221,221},{127,129,255,127},{255,255,0,200} };
static const uint8_t D8[16][4] = { {0,0,0,0},{255,255,255,255},{0,0,255,255},{21,21,21,255},{255,128,0,128},{100,150,200,50},{0,0,0,255},{255,0,0,1},
    {64,64,64,64},{200,200,200,200},{3,6,9,12},{250,5,128,254},{128,128,128,255},{90,60,30,255},{1,1,1,1},{240,200,160,120} };
static const float SH[8][4] = { {0,0,0,0},{1,1,1,1},{0.5f,0.25f,0.125f,0.5f},{2,-0.5f,1.5f,0.75f},{0.875f,0.875f,0.875f,0.875f},{-1,0.5f,3,0.25f},{0.25f,0.5f,1,1},{4,4,4,0.5f} };
static const float DH[8][4] = { {0,0,0,0},{1,1,1,1},{0.5f,0.5f,0.5f,0.5f},{-0.5f,2,1.5f,1},{0.125f,0.25f,0.375f,0.5f},{8,0.5f,-2,0.75f},{1,0,0,1},{0.0625f,0.9375f,0.5f,0.25f} };
static const float BC[4] = { 0.25f, 0.5f, 0.75f, 0.125f };
static void config(int i, int *sf, int *df, int *op) {
    static const int dsw[14] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14 };
    if (i < 15) { *sf = i; *df = 0; *op = 0; } else if (i < 29) { *sf = 0; *df = dsw[i - 15]; *op = 0; } else if (i < 34) { *sf = 1; *df = 1; *op = i - 29; }
    else if (i == 34) { *sf = 1; *df = 5; *op = 0; } else { *sf = 4; *df = 5; *op = 0; }
}
static double bfac(int f, int c, const double s[4], const double d[4], const double bc[4]) {
    switch (f) { case 0: return 0; case 1: return 1; case 2: return s[c]; case 3: return 1 - s[c]; case 4: return s[3]; case 5: return 1 - s[3]; case 6: return d[c]; case 7: return 1 - d[c];
        case 8: return d[3]; case 9: return 1 - d[3]; case 10: return c == 3 ? 1 : fmin(s[3], 1 - d[3]); case 11: return bc[c]; case 12: return 1 - bc[c]; case 13: return bc[3]; case 14: return 1 - bc[3]; }
    return 0;
}
static double bop(int op, double a, double b, double sf, double df) {   /* a = source, b = destination */
    switch (op) { case 0: return a * sf + b * df; case 1: return a * sf - b * df; case 2: return b * df - a * sf; case 3: return fmin(a, b); default: return fmax(a, b); }
}
static void tables(int half, float *S, float *D) {
    int n = half ? 8 : 16;
    for (int i = 0; i < n; i++) for (int c = 0; c < 4; c++) { S[i * 4 + c] = half ? SH[i][c] : S8[i][c] / 255.0f; D[i * 4 + c] = half ? DH[i][c] : D8[i][c] / 255.0f; }
}
static size_t model(int idx, int half, int bgra, uint8_t *out) {
    int sf, df, op, n = half ? 8 : 16; config(idx, &sf, &df, &op);
    float S[64], D[64]; tables(half, S, D); double bc[4] = { BC[0], BC[1], BC[2], BC[3] };
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
        double s[4], d[4], r[4];
        for (int c = 0; c < 4; c++) { s[c] = S[y * 4 + c]; d[c] = D[x * 4 + c]; }
        for (int c = 0; c < 4; c++) r[c] = bop(op, s[c], d[c], bfac(sf, c, s, d, bc), bfac(df, c, s, d, bc));
        if (half) { uint8_t *o = out + (size_t)(y * n + x) * 8; for (int c = 0; c < 4; c++) { uint16_t h = mr_f16_from_double(r[c]); o[c * 2] = (uint8_t)h; o[c * 2 + 1] = (uint8_t)(h >> 8); } }
        else { uint8_t *o = out + (size_t)(y * n + x) * 4, v[4]; for (int c = 0; c < 4; c++) { double t = fmin(fmax(r[c], 0.0), 1.0) * 255.0; v[c] = (uint8_t)floor(t + 0.5); }
               if (bgra) { o[0] = v[2]; o[1] = v[1]; o[2] = v[0]; o[3] = v[3]; } else memcpy(o, v, 4); }
    }
    return (size_t)n * n * (half ? 8 : 4);
}

/* ---- lagfx executor run ---- */
static int g_mut;
static struct { VkShaderModule vs, fs; } g_b;
static struct { uint32_t fmt; int sf, df, op; } g_cfg;
static bool b_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)e;
    if (!g_b.vs) { g_b.vs = mr_mod(k_mr_col_vs, sizeof k_mr_col_vs); g_b.fs = mr_mod(k_mr_col_fs, sizeof k_mr_col_fs); }
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_b.vs; out->desc.fragment_shader = g_b.fs; out->desc.layout = vk->empty_layout;
    out->desc.n_vtx_inputs = 2; out->desc.vtx_in_loc[0] = 0; out->desc.vtx_in_comp[0] = 2; out->desc.vtx_in_loc[1] = 1; out->desc.vtx_in_comp[1] = 4; out->desc.vtx_stride = 24;
    out->vertex_buffer_index = 0;
    mr_att_t a = MR_ATT(g_cfg.fmt);
    if (ref == PBL) a.blend = 1, a.sf = a.saf = (uint32_t)g_cfg.sf, a.df = a.daf = (uint32_t)g_cfg.df, a.op = a.aop = (uint32_t)g_cfg.op;
    lagfx_a64_slot_status_t st; bool ok = mr_desc_from_pso(&out->desc, 1, &a, &st); assert(ok);
    return true;
}
static const int CORNER[6] = { 0, 1, 2, 1, 3, 2 };
static void fill_vb(float *v, int n, const float *tab, bool by_x) {   /* quad q = y*n + x covers pixel (x,y); colour = tab[x] (destination table) or tab[y] (source table) */
    for (int q = 0; q < n * n; q++) for (int k = 0; k < 6; k++) {
        int idx = CORNER[k], cx = idx & 1, cy = idx >> 1, x = q % n, y = q / n; float *o = v + (size_t)(q * 6 + k) * 6;
        o[0] = (float)(x + cx) / (float)n * 2.0f - 1.0f; o[1] = 1.0f - (float)(y + cy) / (float)n * 2.0f;
        memcpy(o + 2, tab + (by_x ? x : y) * 4, 16);
    }
}
static bool run_blend(uint32_t fmt, int idx, uint8_t *out, size_t nbytes, const char **note) {
    int half = fmt == 115, n = half ? 8 : 16, sf, df, op; config(idx, &sf, &df, &op);
    if (g_mut == 1 && idx == 4) sf = 5;
    g_cfg.fmt = fmt; g_cfg.sf = sf; g_cfg.df = df; g_cfg.op = op;
    lagfx_protocol_t *p = mr_proto(b_resolver);
    float S[64], D[64]; tables(half, S, D);
    static float vd[16 * 16 * 6 * 6], vs[16 * 16 * 6 * 6];
    fill_vb(vd, n, D, true); fill_vb(vs, n, S, false);
    uint32_t vbytes = (uint32_t)n * n * 6 * 24;
    mr_put_tex(TT, VPN_TT, fmt, (uint32_t)n, (uint32_t)n, half ? 8u : 4u, NULL);
    mr_put_buf(VBD, VPN_VBD, vd, vbytes); mr_put_buf(VBS, VPN_VBS, vs, vbytes);
    mr_put_pipe(PRE); mr_put_pipe(PBL);
    static const double z[4] = { 0, 0, 0, 0 };
    cb_reset(); cb_pass(TT, 2, z); cb_viewport(n, n);
    cb_pipeline(PRE); cb_vbuf(VBD, 0); cb_draw(0, (uint32_t)n * n * 6);
    cb_pipeline(PBL); cb_cmd(101, BC, 16); cb_vbuf(VBS, 0); cb_draw(0, (uint32_t)n * n * 6);
    const uint32_t refs[5] = { TT, VBD, VBS, PRE, PBL }, fl[5] = { 2, 1, 1, 0, 0 };
    mr_exec(p, 1, cb_finish(), refs, fl, 5);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    static char buf[200]; snprintf(buf, sizeof buf, "exec: draws=%llu skipped=%llu blend_decoded=%llu stub_blend=%llu", (unsigned long long)R->draws, (unsigned long long)R->draws_skipped, (unsigned long long)p->diag2.exec.pipe.blend_decoded, (unsigned long long)p->diag2.exec.pipe.stub_blend); *note = buf;
    bool ok = R->draws == 2 && R->submit_failed == 0 && mr_readback(p, TT, out, nbytes);
    mr_done(p);
    return ok;
}

int main(int argc, char **argv) {
    int rc = mr_init(argc, argv); if (rc) return rc;
    mr_validation_allows();
    { const char *m = getenv("LAGFX_TEST_MUTATION"); g_mut = m ? atoi(m) : 0; if (g_mut) g_strict = true; }
    g_mem = calloc(1, MEM_SIZE); g_dev = make_device(); assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    printf("host Vulkan device: %s%s\n", g_dev->vk->phys_props.deviceName, g_mut ? " [MUTATION]" : "");
    static const struct { const char *name; uint32_t fmt; int bgra, half; } F[3] = { { "rgba8", 70, 0, 0 }, { "bgra8", 80, 1, 0 }, { "rgba16f", 115, 0, 1 } };
    mr_stats_t st[3] = { { .name = "t1blend rgba8unorm" }, { .name = "t1blend bgra8unorm" }, { .name = "t1blend rgba16float" } };
    for (int f = 0; f < 3; f++) for (int idx = 0; idx < 36; idx++) {
        if (F[f].bgra && idx < 29) continue;
        int sf, df, op; config(idx, &sf, &df, &op);
        char id[80]; snprintf(id, sizeof id, "blend-%s-c%02d-s%d-d%d-o%d", F[f].name, idx, sf, df, op);
        uint8_t mdl[1024], got[1024]; memset(got, 0xee, sizeof got); const char *note = "";
        size_t nb = model(idx, F[f].half, F[f].bgra, mdl);
        if (!run_blend(F[f].fmt, idx, got, nb, &note)) { MR_FAIL("%s: executor run failed (%s)", id, note); continue; }
        mr_case(&st[f], "t1blend", id, mdl, got, nb, note);
    }
    for (int f = 0; f < 3; f++) mr_summary(&st[f]);
    printf("note: lavapipe only, no Android / Adreno run; the blend STATE goes through lagfx's decoder + mapper + pipeline builder, the shaders are pass-through SPIR-V stand-ins\n");
    if (lagfx_test_validation_expect(g_dev->vk, "metal-ref-blend") != 0) { puts("FAIL: validation"); g_fail++; }
    printf("%s metal-ref-blend-lavapipe (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
