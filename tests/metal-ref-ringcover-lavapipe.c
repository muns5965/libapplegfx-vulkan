/* Apple A17 Pro fixtures t2bring (12 cases: ring replica, 24x24 premultiplied texture drawn with ONE / ONE_MINUS_SRC_ALPHA over a 21/255 background, 1 quad or 4 band quads, nearest or linear,
 * RGBA8 / BGRA8 / RGBA16F targets) and t2acover (31 cases: 16x16 R8 coverage bitmaps for viewport / scissor / edge-tie geometry) versus lagfx's ARM64 executor on the host Vulkan device (lavapipe).
 * lagfx path (real): executor begin pass (clear colour), viewport tag 130 (double origin / size, no truncation) and scissor tag 117 -> lagfx_vk_region_to_vk / lagfx_vk_cmd_set_region, texture bind 114 and
 * sampler bind 112 (sampler object decoded by lagfx_a64_sampler_decode_ex, address mode clamp_to_zero), PSO blend state decoded by lagfx_a64_decode_color_att + lagfx_a64_blend_to_desc_ex (ring:
 * ONE / ONE_MINUS_SRC_ALPHA add on both RGB and alpha), draw tags, mirror textures, read-back. NOT real: the shaders (SPIR-V stand-ins ring_vs/ring_fs/col_vs/col_fs; there is no AIR here) and the
 * pipeline resolver (a test table). Columns: A = Apple .bin, M = CPU model written here from the Apple test's public definitions (must hash to the manifest's expected_sha256), L = lagfx result.
 * Classes and tolerances are the manifest's: ring RGBA16F is observed-hardware ulp:1 (the Apple hardware differs from its own model by up to 2 ulp; the model is the manifest's expected hash, the verdict
 * compares lagfx to the Apple bytes); coverage tie / fractional-edge cases are observed-hardware exact (report only unless LAGFX_METALREF_STRICT=1).
 * Mutation (LAGFX_TEST_MUTATION=1): ring uses destination factor ZERO; coverage case 3 has its viewport shifted by one pixel; the registered test must fail.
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
#define TS 2u
#define VB 3u
#define RS 4u
#define PRING 10u
#define PCOV 11u
#define VPN_TT 20u
#define VPN_TS 24u
#define VPN_VB 28u
static int g_mut;
static uint32_t g_cfgfmt;

/* ---- ring model (Core/rt_s3.c T2b definitions, restated) ---- */
#define RN 24
#define RT 32
static void ring_texture(uint8_t *out) {
    for (int y = 0; y < RN; y++) for (int x = 0; x < RN; x++) {
        double px = x + 0.5 - 12.0, py = y + 0.5 - 12.0, qx = fabs(px) - 2.0, qy = fabs(py) - 2.0;   /* rounded rect: half size 6, corner radius 4, centre (12,12) */
        double sd = hypot(fmax(qx, 0.0), fmax(qy, 0.0)) + fmin(fmax(qx, qy), 0.0) - 4.0;
        int a = sd <= 0 ? 0 : (int)floor(224.0 * fmax(0.0, 1.0 - sd / 6.0) + 0.5);
        if (x == 1 || x == 22 || y == 1 || y == 22) { if (x >= 1 && x <= 22 && y >= 1 && y <= 22) a = 221; }
        uint8_t *o = out + (y * RN + x) * 4; o[0] = o[1] = o[2] = 0; o[3] = (uint8_t)a;
    }
}
static int ring_quads(int bands, float *q) {
    static const float one[8] = { 4, 4, 28, 28, 0, 0, 24, 24 };
    static const float four[32] = { 4, 4, 28, 12, 0, 0, 24, 8,  4, 20, 28, 28, 0, 16, 24, 24,  4, 12, 12, 20, 0, 8, 8, 16,  20, 12, 28, 20, 16, 8, 24, 16 };
    if (!bands) { memcpy(q, one, sizeof one); return 1; }
    memcpy(q, four, sizeof four); return 4;
}
static size_t ring_model(int fmt, uint8_t *out) {   /* fmt 0 rgba8, 1 bgra8, 2 rgba16f */
    size_t px = fmt == 2 ? 8 : 4; uint8_t tex[RN * RN * 4]; ring_texture(tex);
    double bg = 21.0 / 255.0, bgs = fmt == 2 ? mr_f16_to_double(mr_f16_from_double(bg)) : bg;
    for (int y = 0; y < RT; y++) for (int x = 0; x < RT; x++) {
        double a = 0; if (x >= 4 && x < 28 && y >= 4 && y < 28) a = tex[((y - 4) * RN + (x - 4)) * 4 + 3] / 255.0;
        double r[4] = { bgs * (1 - a), bgs * (1 - a), bgs * (1 - a), a + 1.0 * (1 - a) }; uint8_t *o = out + (size_t)(y * RT + x) * px;
        if (fmt == 2) for (int c = 0; c < 4; c++) { uint16_t h = mr_f16_from_double(r[c]); o[c * 2] = (uint8_t)h; o[c * 2 + 1] = (uint8_t)(h >> 8); }
        else { uint8_t v[4]; for (int c = 0; c < 4; c++) v[c] = (uint8_t)floor(fmin(fmax(r[c], 0), 1) * 255.0 + 0.5); if (fmt == 1) { o[0] = v[2]; o[1] = v[1]; o[2] = v[0]; o[3] = v[3]; } else memcpy(o, v, 4); }
    }
    return (size_t)RT * RT * px;
}

/* ---- coverage cases (Core/rt_s3.c T2a, restated) ---- */
typedef struct { char id[64]; double vp[4]; int has_sc, sc[4]; float v[256]; int nv; } cov_t;
static void px2n(double px, double py, float *o) { o[0] = (float)(px / 8.0 - 1.0); o[1] = (float)(1.0 - py / 8.0); }
static void quad_ndc(cov_t *c, double x0, double y0, double x1, double y1) {
    float *v = c->v + c->nv * 2; double P[4][2] = { {x0,y0}, {x1,y0}, {x0,y1}, {x1,y1} }; static const int ix[6] = { 0, 1, 2, 1, 3, 2 };
    for (int i = 0; i < 6; i++) { v[i * 2] = (float)P[ix[i]][0]; v[i * 2 + 1] = (float)P[ix[i]][1]; } c->nv += 6;
}
static void quad_px(cov_t *c, double x0, double y0, double x1, double y1) { float a[2], b[2]; px2n(x0, y0, a); px2n(x1, y1, b); quad_ndc(c, a[0], a[1], b[0], b[1]); }
static void tri_px(cov_t *c, double x0, double y0, double x1, double y1, double x2, double y2) { float *v = c->v + c->nv * 2; px2n(x0, y0, v); px2n(x1, y1, v + 2); px2n(x2, y2, v + 4); c->nv += 3; }
static void setid(cov_t *c, const char *s) { snprintf(c->id, sizeof c->id, "%s", s); }
#define COVN 31
static void cov_build(int i, cov_t *c) {
    memset(c, 0, sizeof *c); c->vp[2] = c->vp[3] = 16;
    #define VP(a, b, w, h) do { c->vp[0] = a; c->vp[1] = b; c->vp[2] = w; c->vp[3] = h; } while (0)
    #define SC(a, b, w, h) do { c->has_sc = 1; c->sc[0] = a; c->sc[1] = b; c->sc[2] = w; c->sc[3] = h; } while (0)
    switch (i) {
    case 0: setid(c, "vp-full"); quad_ndc(c, -1, -1, 1, 1); break;
    case 1: setid(c, "default-tl-quadrant"); quad_ndc(c, -1, 0, 0, 1); break;
    case 2: setid(c, "default-br-quadrant"); quad_ndc(c, 0, -1, 1, 0); break;
    case 3: setid(c, "vp-4-2-8x8-full"); VP(4, 2, 8, 8); quad_ndc(c, -1, -1, 1, 1); break;
    case 4: setid(c, "vp-4-2-8x8-tl"); VP(4, 2, 8, 8); quad_ndc(c, -1, 0, 0, 1); break;
    case 5: setid(c, "vp-6-9-8x6-br"); VP(6, 9, 8, 6); quad_ndc(c, 0, -1, 1, 0); break;
    case 6: setid(c, "vp-10-10-4x4-small"); VP(10, 10, 4, 4); quad_ndc(c, -0.5, -0.5, 0.5, 0.5); break;
    case 7: setid(c, "vp-4-2-8x8-sc-6-3-4x4"); VP(4, 2, 8, 8); SC(6, 3, 4, 4); quad_ndc(c, -1, -1, 1, 1); break;
    case 8: setid(c, "vp-full-sc-6-3-4x4"); SC(6, 3, 4, 4); quad_ndc(c, -1, -1, 1, 1); break;
    case 9: setid(c, "default-sc-6-3-4x4"); SC(6, 3, 4, 4); quad_ndc(c, -1, -1, 1, 1); break;
    case 10: setid(c, "vp-8-8-16x16-past"); VP(8, 8, 16, 16); quad_ndc(c, -1, -1, 1, 1); break;
    case 11: setid(c, "vp-8-8-16x16-past-tl"); VP(8, 8, 16, 16); quad_ndc(c, -1, 0, 0, 1); break;
    case 12: setid(c, "vp-neg-4-4-16x16"); VP(-4, -4, 16, 16); quad_ndc(c, -1, -1, 1, 1); break;
    case 13: setid(c, "vp-neg-4-4-16x16-br"); VP(-4, -4, 16, 16); quad_ndc(c, 0, -1, 1, 0); break;
    case 14: setid(c, "vp-frac-1.25-2.25-4x6"); VP(1.25, 2.25, 4, 6); quad_ndc(c, -1, -1, 1, 1); break;
    case 15: setid(c, "vp-frac-1.25-2.25-8.5x6-tl"); VP(1.25, 2.25, 8.5, 6); quad_ndc(c, -1, 0, 0, 1); break;
    case 16: setid(c, "vp-0-0-32x32-tl"); VP(0, 0, 32, 32); quad_ndc(c, -1, 0, 0, 1); break;
    case 17: setid(c, "vp-frac-2.5-2.5-8x8-edge-on-centre"); VP(2.5, 2.5, 8, 8); quad_ndc(c, -1, -1, 1, 1); break;
    case 18: setid(c, "sc-0-0-1x1"); SC(0, 0, 1, 1); quad_ndc(c, -1, -1, 1, 1); break;
    case 19: setid(c, "sc-15-15-1x1"); SC(15, 15, 1, 1); quad_ndc(c, -1, -1, 1, 1); break;
    case 20: setid(c, "sc-0-5-16x2"); SC(0, 5, 16, 2); quad_ndc(c, -1, -1, 1, 1); break;
    case 21: setid(c, "tie-left-edge-2.5"); quad_px(c, 2.5, 2, 12, 12); break;
    case 22: setid(c, "tie-right-edge-10.5"); quad_px(c, 2, 2, 10.5, 12); break;
    case 23: setid(c, "tie-top-edge-2.5"); quad_px(c, 2, 2.5, 12, 12); break;
    case 24: setid(c, "tie-bottom-edge-10.5"); quad_px(c, 2, 2, 12, 10.5); break;
    case 25: setid(c, "tie-diagonal-a"); tri_px(c, 0, 0, 16, 0, 0, 16); break;
    case 26: setid(c, "tie-diagonal-b"); tri_px(c, 0, 0, 16, 16, 0, 16); break;
    case 27: setid(c, "sweep-left-edge"); for (int k = 0; k < 13; k++) quad_px(c, 2 + (26 + k) / 64.0, k, 12, k + 1); break;
    case 28: setid(c, "sweep-right-edge"); for (int k = 0; k < 13; k++) quad_px(c, 0, k, 2 + (26 + k) / 64.0, k + 1); break;
    case 29: setid(c, "sweep-top-edge"); for (int k = 0; k < 13; k++) quad_px(c, k, 2 + (26 + k) / 64.0, k + 1, 12); break;
    default: setid(c, "sweep-bottom-edge"); for (int k = 0; k < 13; k++) quad_px(c, k, 0, k + 1, 2 + (26 + k) / 64.0); break;
    }
}
static void cov_model(const cov_t *c, uint8_t *bm) {   /* Metal's window mapping + the common top-left rule at exact pixel-centre ties */
    memset(bm, 0, 256);
    int sx0 = 0, sy0 = 0, sx1 = 16, sy1 = 16;
    if (c->has_sc) { sx0 = c->sc[0]; sy0 = c->sc[1]; sx1 = c->sc[0] + c->sc[2]; sy1 = c->sc[1] + c->sc[3]; }
    if (sx0 < 0) sx0 = 0;
    if (sy0 < 0) sy0 = 0;
    if (sx1 > 16) sx1 = 16;
    if (sy1 > 16) sy1 = 16;
    for (int t = 0; t < c->nv / 3; t++) {
        double P[3][2];
        for (int k = 0; k < 3; k++) { P[k][0] = c->vp[0] + (c->v[(t * 3 + k) * 2] + 1.0) / 2.0 * c->vp[2]; P[k][1] = c->vp[1] + (1.0 - c->v[(t * 3 + k) * 2 + 1]) / 2.0 * c->vp[3]; }
        double area = (P[1][0] - P[0][0]) * (P[2][1] - P[0][1]) - (P[1][1] - P[0][1]) * (P[2][0] - P[0][0]);
        if (area == 0) continue;
        double sg = area > 0 ? 1 : -1;
        for (int y = sy0; y < sy1; y++) for (int x = sx0; x < sx1; x++) {
            double px = x + 0.5, py = y + 0.5; int inside = 1;
            for (int e = 0; e < 3; e++) {
                const double *a = P[e], *b = P[(e + 1) % 3];
                double w = sg * ((b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0]));
                if (w < 0) { inside = 0; break; }
                if (w == 0) { double dx = sg * (b[0] - a[0]), dy = sg * (b[1] - a[1]); if (!(dy < 0 || (dy == 0 && dx > 0))) inside = 0; }
            }
            if (inside) bm[y * 16 + x] = 255;
        }
    }
}

/* ---- executor ---- */
static struct { VkShaderModule rvs, rfs, cvs, cfs; VkDescriptorSetLayout dsl; VkPipelineLayout pl; } g_r;
static bool r_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_r.rvs) {
        g_r.rvs = mr_mod(k_mr_ring_vs, sizeof k_mr_ring_vs); g_r.rfs = mr_mod(k_mr_ring_fs, sizeof k_mr_ring_fs); g_r.cvs = mr_mod(k_mr_col_vs, sizeof k_mr_col_vs); g_r.cfs = mr_mod(k_mr_col_fs, sizeof k_mr_col_fs);
        VkDescriptorSetLayoutBinding b[2] = { { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT },
                                              { .binding = 25, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_r.dsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_r.dsl };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_r.pl) == VK_SUCCESS);
    }
    memset(out, 0, sizeof *out);
    out->desc.n_vtx_inputs = 2; out->desc.vtx_in_loc[0] = 0; out->desc.vtx_in_comp[0] = 2; out->desc.vtx_in_loc[1] = 1; out->desc.vtx_in_comp[1] = 4; out->desc.vtx_stride = 24;
    mr_att_t a = MR_ATT(g_cfgfmt);
    if (ref == PRING) {
        a.blend = 1; a.sf = a.saf = 1; a.df = a.daf = g_mut == 1 ? 0 : 5; a.op = a.aop = 0;   /* ONE / ONE_MINUS_SOURCE_ALPHA add (Metal raw 1 and 5) */
        out->desc.vertex_shader = g_r.rvs; out->desc.fragment_shader = g_r.rfs; out->desc.layout = g_r.pl; out->dsl = g_r.dsl; out->n_bind = 2;
        out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_IMAGE, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
        out->bind[1].binding = 25, out->bind[1].kind = LAGFX_A64_BIND_SAMPLER, out->bind[1].stage = 1, out->bind[1].metal_index = 0;
    } else { out->desc.vertex_shader = g_r.cvs; out->desc.fragment_shader = g_r.cfs; out->desc.layout = vk->empty_layout; }
    bool ok = mr_desc_from_pso(&out->desc, 1, &a, NULL); assert(ok);
    return true;
}
static void p32(uint8_t *b, uint32_t o, uint32_t v) { memcpy(b + o, &v, 4); }
static bool run_ring(int bands, int lin, int fmt, uint8_t *out, size_t nb, const char **note) {
    static const uint32_t PF[3] = { 70, 80, 115 }; g_cfgfmt = PF[fmt];
    lagfx_protocol_t *p = mr_proto(r_resolver);
    uint8_t tx[RN * RN * 4]; ring_texture(tx);
    float q[32]; int nq = ring_quads(bands, q); static float vb[4 * 6 * 6];
    static const int CORNER[6] = { 0, 1, 2, 1, 3, 2 };
    for (int k = 0; k < nq; k++) for (int j = 0; j < 6; j++) {
        int idx = CORNER[j]; float cx = (float)(idx & 1), cy = (float)(idx >> 1); const float *pr = q + k * 8, *tr = q + k * 8 + 4; float *o = vb + (k * 6 + j) * 6;
        float px = pr[0] + (pr[2] - pr[0]) * cx, py = pr[1] + (pr[3] - pr[1]) * cy;
        o[0] = px / (float)RT * 2.0f - 1.0f; o[1] = 1.0f - py / (float)RT * 2.0f; o[2] = (tr[0] + (tr[2] - tr[0]) * cx) / (float)RN; o[3] = (tr[1] + (tr[3] - tr[1]) * cy) / (float)RN; o[4] = 0; o[5] = 1;
    }
    mr_put_tex(TT, VPN_TT, PF[fmt], RT, RT, fmt == 2 ? 8u : 4u, NULL);
    mr_put_tex(TS, VPN_TS, 70, RN, RN, 4, tx);
    mr_put_buf(VB, VPN_VB, vb, (uint32_t)nq * 6 * 24);
    mr_put_sampler(RS, (uint32_t)lin | (uint32_t)lin << 2 | 4u << 8 | 4u << 12 | 4u << 16 | 1u << 31);   /* min/mag nearest or linear, clamp_to_zero on s/t/r */
    mr_put_pipe(PRING);
    double bg = 21.0 / 255.0, clr[4] = { bg, bg, bg, 1 };
    cb_reset(); cb_pass(TT, 2, clr); cb_viewport(RT, RT); cb_pipeline(PRING);
    { uint8_t r[12]; p32(r, 0, 0), p32(r, 4, 1), p32(r, 8, TS); cb_cmd(114, r, 12); p32(r, 8, RS); cb_cmd(112, r, 12); }
    cb_vbuf(VB, 0); cb_draw(0, (uint32_t)nq * 6);
    const uint32_t refs[5] = { TT, TS, VB, RS, PRING }, fl[5] = { 2, 1, 1, 1, 0 };
    mr_exec(p, 1, cb_finish(), refs, fl, 5);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    static char buf[160]; snprintf(buf, sizeof buf, "exec: draws=%llu skipped=%llu blend_decoded=%llu", (unsigned long long)R->draws, (unsigned long long)R->draws_skipped, (unsigned long long)p->diag2.exec.pipe.blend_decoded); *note = buf;
    bool ok = R->draws == 1 && R->submit_failed == 0 && mr_readback(p, TT, out, nb);
    mr_done(p);
    return ok;
}
static bool run_cov(const cov_t *c0, uint8_t *out, const char **note) {
    cov_t c = *c0; if (g_mut == 1 && !strcmp(c.id, "vp-4-2-8x8-full")) c.vp[0] += 1;
    g_cfgfmt = 10;
    lagfx_protocol_t *p = mr_proto(r_resolver);
    static float vb[96 * 6]; memset(vb, 0, sizeof vb);
    for (int i = 0; i < c.nv; i++) { float *o = vb + i * 6; o[0] = c.v[i * 2]; o[1] = c.v[i * 2 + 1]; o[2] = o[3] = o[4] = o[5] = 1; }
    mr_put_tex(TT, VPN_TT, 10, 16, 16, 1, NULL);
    mr_put_buf(VB, VPN_VB, vb, (uint32_t)c.nv * 24); mr_put_pipe(PCOV);
    static const double z[4] = { 0, 0, 0, 0 };
    cb_reset(); cb_pass(TT, 2, z);
    { double v[6] = { c.vp[0], c.vp[1], c.vp[2], c.vp[3], 0, 1 }; cb_cmd(130, v, sizeof v); }
    if (c.has_sc) { uint64_t s[4] = { (uint64_t)c.sc[0], (uint64_t)c.sc[1], (uint64_t)c.sc[2], (uint64_t)c.sc[3] }; cb_cmd(117, s, sizeof s); }
    cb_pipeline(PCOV); cb_vbuf(VB, 0); cb_draw(0, (uint32_t)c.nv);
    const uint32_t refs[3] = { TT, VB, PCOV }, fl[3] = { 2, 1, 0 };
    mr_exec(p, 1, cb_finish(), refs, fl, 3);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    static char buf[160]; snprintf(buf, sizeof buf, "exec: draws=%llu skipped=%llu submit_failed=%llu", (unsigned long long)R->draws, (unsigned long long)R->draws_skipped, (unsigned long long)R->submit_failed); *note = buf;
    bool ok = R->draws == 1 && R->submit_failed == 0 && mr_readback(p, TT, out, 256);
    mr_done(p);
    return ok;
}

int main(int argc, char **argv) {
    int rc = mr_init(argc, argv); if (rc) return rc;
    mr_validation_allows();
    { const char *m = getenv("LAGFX_TEST_MUTATION"); g_mut = m ? atoi(m) : 0; }   /* not strict: ring RGBA16F is a known observed-hardware difference; the mutation is caught by the documented cases */
    g_mem = calloc(1, MEM_SIZE); g_dev = make_device(); assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    printf("host Vulkan device: %s%s\n", g_dev->vk->phys_props.deviceName, g_mut ? " [MUTATION]" : "");
    mr_stats_t sr = { .name = "t2bring" }, sc = { .name = "t2acover" };
    static const char *FN[3] = { "rgba8", "bgra8", "rgba16f" };
    for (int bands = 0; bands < 2; bands++) for (int lin = 0; lin < 2; lin++) for (int f = 0; f < 3; f++) {
        char id[96]; snprintf(id, sizeof id, "ring-%s-%s-%s", bands ? "bands" : "single", lin ? "linear" : "nearest", FN[f]);
        static uint8_t mdl[RT * RT * 8], got[RT * RT * 8]; size_t nb = ring_model(f, mdl); memset(got, 0xee, sizeof got); const char *note = "";
        if (!run_ring(bands, lin, f, got, nb, &note)) { MR_FAIL("%s: executor run failed (%s)", id, note); continue; }
        mr_case(&sr, "t2bring", id, mdl, got, nb, note);
    }
    for (int i = 0; i < COVN; i++) {
        cov_t c; cov_build(i, &c); char id[96]; snprintf(id, sizeof id, "cover-%02d-%s", i, c.id);
        uint8_t mdl[256], got[256]; cov_model(&c, mdl); memset(got, 0xee, sizeof got); const char *note = "";
        if (!run_cov(&c, got, &note)) { MR_FAIL("%s: executor run failed (%s)", id, note); continue; }
        mr_case(&sc, "t2acover", id, mdl, got, 256, note);
    }
    mr_summary(&sr); mr_summary(&sc);
    printf("note: lavapipe only, no Android / Adreno run\n");
    if (lagfx_test_validation_expect(g_dev->vk, "metal-ref-ringcover") != 0) { puts("FAIL: validation"); g_fail++; }
    printf("%s metal-ref-ringcover-lavapipe (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
