/* Apple A17 Pro fixtures t4clear (47 cases) and t4loadstore (14 cases) versus lagfx's ARM64 executor on the host Vulkan device (lavapipe).
 *
 * t4clear (Core/rt_s3.c T4): a 2x2 target of each of RGBA8Unorm, BGRA8Unorm, RGBA8Unorm_sRGB, RGB10A2Unorm, RGBA16Float, R8Unorm, RG8Unorm (six clear colours each: zero, one, (0.25,0.75,0.125,1),
 * (0.1,0.2,0.3,0.4), (1.5,-0.5,0.25,2) out of range, (0.2,0.4,0.6,0.8)) and R32Uint (five integer clear colours 0, 1, 255, 65535, 4294967295 in the first component); loadAction clear, storeAction
 * store, no draw, all four pixels compared. Classes as in the manifest (documented unless a rounding tie, an out-of-range value, sRGB or an integer format).
 * lagfx path (real): executor begin-pass record (tag 26: load action, store action, clear colour as eight doubles), lagfx_color_load_op, lagfx_fmtcap_clear_color (the clear value conversion per
 * format class, vulkan/format_caps.c), the clear in vkCmdBeginRendering, mirror render target creation for Metal pixel formats 70 / 80 / 71 / 90 / 115 / 10 / 30 / 53, read-back. Nothing is stood in for here:
 * no shader, no pipeline, no draw (as in the Apple cases).
 *
 * t4loadstore (S3LoadStore.swift): an 8x8 RGBA8 target holding pattern P or Q, a pass with load action clear (colour (1,0,1,1)) or load, store action store, one 4x4 block drawn in (0,1,0,1).
 * 6 cases are documented (2 positive controls `ctl-pattern-p*`: upload then read back, no pass; load=clear and load=load with store=store, for each pattern); the other 8 are class UNDEFINED
 * (a dontCare load or store action): they are NEVER compared and NEVER forced - they are not even run here, their .bin files are not read. lagfx path for the 4 pass cases: the target's previous
 * content is the guest-written texture uploaded by the mirror (flag 1) and loaded by lagfx_color_load_op = LOAD, or cleared; the block draw goes through the executor with a pass-through shader pair
 * (SPIR-V stand-ins, tests/metal-ref-shaders/col_*.spvasm) and a blend-off pipeline whose colour state is decoded from a forged PSO (lagfx_a64_decode_color_att).
 * Static facts about the product's dontCare handling, not compared with anything: lagfx_color_load_op maps DontCare to VK DONT_CARE unless LAGFX_COLOR_DONTCARE_LOAD=1/2 (color_load_op.h), and the
 * executor always uses storeOp STORE (arm64_exec_run.c:1850), so the store action of the record never reaches Vulkan.
 * Mutation (LAGFX_TEST_MUTATION=1): the clear colour of the clear cases is perturbed by 2/255 in green; the registered test must fail.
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
#define VBB 2u
#define PBL 10u
#define VPN_TT 20u
#define VPN_VB 24u

static int g_mut;

/* ---- CPU model of the clear cases (public definitions: unorm rounding, sRGB transfer function, IEEE half, packed 10:10:10:2, integer clamp) ---- */
static const char *CFN[8] = { "rgba8unorm", "bgra8unorm", "rgba8unorm_srgb", "rgb10a2unorm", "rgba16float", "r8unorm", "rg8unorm", "r32uint" };
static const uint32_t CFMT[8] = { 70, 80, 71, 90, 115, 10, 30, 53 };
static const int CBPP[8] = { 4, 4, 4, 4, 8, 1, 2, 4 };
static void clear_color(int f, int k, double c[4]) {
    static const double fc[6][4] = { {0,0,0,0}, {1,1,1,1}, {0.25,0.75,0.125,1}, {0.1,0.2,0.3,0.4}, {1.5,-0.5,0.25,2}, {0.2,0.4,0.6,0.8} };
    static const double ic[5] = { 0, 1, 255, 65535, 4294967295.0 };
    if (f == 7) { c[0] = ic[k]; c[1] = c[2] = c[3] = 0; } else memcpy(c, fc[k], sizeof fc[k]);
}
static double srgb_enc(double l) { return l <= 0.0031308 ? 12.92 * l : 1.055 * pow(l, 1.0 / 2.4) - 0.055; }
static uint8_t u8r(double v) { v = fmin(fmax(v, 0.0), 1.0) * 255.0; return (uint8_t)floor(v + 0.5); }
static int model_clear(int f, int k, uint8_t *px) {   /* bytes of ONE pixel */
    double c[4]; clear_color(f, k, c);
    switch (f) {
    case 0: case 1: case 2: { uint8_t v[4]; for (int i = 0; i < 4; i++) v[i] = u8r(f == 2 && i < 3 ? srgb_enc(fmin(fmax(c[i], 0), 1)) : c[i]);
        if (f == 1) { px[0] = v[2]; px[1] = v[1]; px[2] = v[0]; px[3] = v[3]; } else memcpy(px, v, 4); return 4; }
    case 3: { uint32_t r[4]; const double sc[4] = { 1023, 1023, 1023, 3 }; for (int i = 0; i < 4; i++) r[i] = (uint32_t)floor(fmin(fmax(c[i], 0), 1) * sc[i] + 0.5);
        uint32_t w = r[0] | r[1] << 10 | r[2] << 20 | r[3] << 30; for (int i = 0; i < 4; i++) px[i] = (uint8_t)(w >> (8 * i)); return 4; }
    case 4: for (int i = 0; i < 4; i++) { uint16_t h = mr_f16_from_double(c[i]); px[i * 2] = (uint8_t)h; px[i * 2 + 1] = (uint8_t)(h >> 8); } return 8;
    case 5: px[0] = u8r(c[0]); return 1;
    case 6: px[0] = u8r(c[0]); px[1] = u8r(c[1]); return 2;
    default: { double v = fmin(fmax(c[0], 0.0), 4294967295.0); uint32_t u = (uint32_t)v; for (int i = 0; i < 4; i++) px[i] = (uint8_t)(u >> (8 * i)); return 4; }
    }
}
static int clear_count(int f) { return f == 7 ? 5 : 6; }

/* ---- load/store model ---- */
static void ls_pattern(int which, uint8_t *o) {
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { uint8_t *p = o + (y * 8 + x) * 4;
        if (which == 0) { p[0] = (uint8_t)(x * 30 + 10); p[1] = (uint8_t)(y * 30 + 10); p[2] = 100; p[3] = 255; } else { p[0] = (uint8_t)(250 - x * 30); p[1] = 200; p[2] = (uint8_t)(y * 30 + 5); p[3] = 255; } }
}
static void ls_model(int load_clear, int pat, uint8_t *out) {   /* store = store: block (2..5)x(2..5) in (0,1,0,1); elsewhere the clear colour (1,0,1,1) or the previous content */
    uint8_t p[256]; ls_pattern(pat, p);
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { uint8_t *o = out + (y * 8 + x) * 4;
        if (x >= 2 && x < 6 && y >= 2 && y < 6) { o[0] = 0; o[1] = 255; o[2] = 0; o[3] = 255; }
        else if (load_clear) { o[0] = 255; o[1] = 0; o[2] = 255; o[3] = 255; }
        else memcpy(o, p + (y * 8 + x) * 4, 4); }
}

/* ---- executor runs ---- */
static struct { VkShaderModule vs, fs; } g_c;
static bool c_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)ref; (void)e;
    if (!g_c.vs) { g_c.vs = mr_mod(k_mr_col_vs, sizeof k_mr_col_vs); g_c.fs = mr_mod(k_mr_col_fs, sizeof k_mr_col_fs); }
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_c.vs; out->desc.fragment_shader = g_c.fs; out->desc.layout = vk->empty_layout;
    out->desc.n_vtx_inputs = 2; out->desc.vtx_in_loc[0] = 0; out->desc.vtx_in_comp[0] = 2; out->desc.vtx_in_loc[1] = 1; out->desc.vtx_in_comp[1] = 4; out->desc.vtx_stride = 24;
    mr_att_t a = MR_ATT(70); bool ok = mr_desc_from_pso(&out->desc, 1, &a, NULL); assert(ok);
    return true;
}
static const char *g_note;
static bool run_clear(int f, int k, uint8_t *out, size_t nb) {
    lagfx_protocol_t *p = mr_proto(NULL);
    mr_put_tex(TT, VPN_TT, CFMT[f], 2, 2, (uint32_t)CBPP[f], NULL);
    double c[4]; clear_color(f, k, c); if (g_mut == 1 && f != 7) c[1] = c[1] + 2.0 / 255.0;
    cb_reset(); cb_pass(TT, 2, c);
    const uint32_t refs[1] = { TT }, fl[1] = { 2 };
    mr_exec(p, 1, cb_finish(), refs, fl, 1);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    static char buf[160]; snprintf(buf, sizeof buf, "exec: passes=%llu submit_failed=%llu", (unsigned long long)R->passes, (unsigned long long)R->submit_failed); g_note = buf;
    bool ok = R->passes == 1 && R->submit_failed == 0 && mr_readback(p, TT, out, nb);
    mr_done(p);
    return ok;
}
/* what: 0 = ctl (upload + read back, no pass), 1 = load clear, 2 = load load */
static bool run_ls(int what, int pat, uint8_t *out) {
    lagfx_protocol_t *p = mr_proto(c_resolver);
    uint8_t init[256]; ls_pattern(pat, init);
    mr_put_tex(TT, VPN_TT, 70, 8, 8, 4, init);
    static const float quad[6 * 6] = {   /* block (2..5)x(2..5) of the 8x8 target: NDC x = px/8*2-1, y = 1-py/8*2; colour (0,1,0,1) */
        -0.5f, 0.5f, 0, 1, 0, 1,   0.5f, 0.5f, 0, 1, 0, 1,   -0.5f, -0.5f, 0, 1, 0, 1,   0.5f, 0.5f, 0, 1, 0, 1,   0.5f, -0.5f, 0, 1, 0, 1,   -0.5f, -0.5f, 0, 1, 0, 1 };
    mr_put_buf(VBB, VPN_VB, quad, sizeof quad); mr_put_pipe(PBL);
    cb_reset();
    if (what) {
        static const double clr[4] = { 1, 0, 1, 1 };
        cb_pass(TT, (uint16_t)(what == 1 ? 2 : 1), clr); cb_viewport(8, 8); cb_pipeline(PBL); cb_vbuf(VBB, 0); cb_draw(0, 6);
    }
    const uint32_t refs[3] = { TT, VBB, PBL }, fl[3] = { 3, 1, 0 };
    mr_exec(p, 1, cb_finish(), refs, fl, 3);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    static char buf[160]; snprintf(buf, sizeof buf, "exec: passes=%llu draws=%llu submit_failed=%llu", (unsigned long long)R->passes, (unsigned long long)R->draws, (unsigned long long)R->submit_failed); g_note = buf;
    bool ok = R->submit_failed == 0 && (what == 0 || (R->passes == 1 && R->draws == 1)) && mr_readback(p, TT, out, 256);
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
    mr_stats_t sc = { .name = "t4clear" }, sl = { .name = "t4loadstore" };
    for (int f = 0; f < 8; f++) for (int k = 0; k < clear_count(f); k++) {
        char id[64]; snprintf(id, sizeof id, "clear-%s-c%d", CFN[f], k);
        uint8_t px[8], mdl[32], got[32]; int bpp = model_clear(f, k, px); for (int i = 0; i < 4; i++) memcpy(mdl + i * bpp, px, (size_t)bpp);
        memset(got, 0xee, sizeof got);
        if (!run_clear(f, k, got, (size_t)(4 * bpp))) { MR_FAIL("%s: executor run failed (%s)", id, g_note); continue; }
        mr_case(&sc, "t4clear", id, mdl, got, (size_t)(4 * bpp), g_note);
    }
    static const struct { const char *load; int what; } LM[3] = { { "clear", 1 }, { "load", 2 }, { "dontcare", 3 } };
    for (int pat = 0; pat < 2; pat++) {
        char id[96]; uint8_t mdl[256], got[256];
        snprintf(id, sizeof id, "ctl-pattern-p%d", pat); ls_pattern(pat, mdl); memset(got, 0xee, sizeof got);
        if (!run_ls(0, pat, got)) MR_FAIL("%s: executor run failed (%s)", id, g_note); else mr_case(&sl, "t4loadstore", id, mdl, got, 256, g_note);
        for (int l = 0; l < 3; l++) for (int s = 0; s < 2; s++) {
            snprintf(id, sizeof id, "loadstore-p%d-load-%s-store-%s", pat, LM[l].load, s ? "dontcare" : "store");
            if (LM[l].what == 3 || s) { mr_case(&sl, "t4loadstore", id, NULL, NULL, 256, "undefined: not run, not read, not compared"); continue; }   /* class undefined in the manifest: mr_case returns before touching anything */
            ls_model(LM[l].what == 1, pat, mdl); memset(got, 0xee, sizeof got);
            if (!run_ls(LM[l].what, pat, got)) { MR_FAIL("%s: executor run failed (%s)", id, g_note); continue; }
            mr_case(&sl, "t4loadstore", id, mdl, got, 256, g_note);
        }
    }
    mr_summary(&sc); mr_summary(&sl);
    printf("note: lavapipe only, no Android / Adreno run; undefined (dontCare) cases are not run and not read\n");
    if (lagfx_test_validation_expect(g_dev->vk, "metal-ref-clearls") != 0) { puts("FAIL: validation"); g_fail++; }
    printf("%s metal-ref-clearls-lavapipe (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
