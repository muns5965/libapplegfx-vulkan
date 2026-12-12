/* explore */
#undef NDEBUG
#define NVPN 48u
#define main exec_run_unit_main
#include "arm64-exec-run-unit.c"
#undef main
#ifdef LAGFX_HAVE_VULKAN
#include "protocol/arm64_pipeline.h"
#include "protocol/spec_rt.h"
#include "protocol/spec_fs.h"
#include "vulkan/pipeline_build.h"
#include "vulkan/pipeline_async.h"
#include <math.h>

#ifndef LAGFX_TEST_FIXTURE_DIR
#define LAGFX_TEST_FIXTURE_DIR "fixtures"
#endif
static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)l); if (!b || fread(b, 1, (size_t)l, f) != (size_t)l) { fclose(f); free(b); return NULL; }
    fclose(f); *n = (size_t)l; return b;
}
static void w16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void w32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void w64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
/* a minimal MTLB container (absolute OFFT, no BC_BASE) holding two functions */
static uint8_t *make_metallib(const uint8_t *vs, size_t vn, const uint8_t *fs, size_t fn, const char *vname, const char *fname, size_t *out_n) {
    const size_t hdr = 0x60, fet = hdr;
    uint8_t ent[2][128]; size_t el[2];
    const char *nm[2] = { vname, fname }; const size_t bl[2] = { vn, fn };
    size_t total_ent = 0;
    for (int i = 0; i < 2; i++) {
        uint8_t *e = ent[i] + 4; size_t o = 0;
        memcpy(e + o, "NAME", 4); w16(e + o + 4, (uint16_t)(strlen(nm[i]) + 1)); memcpy(e + o + 6, nm[i], strlen(nm[i]) + 1); o += 6 + strlen(nm[i]) + 1;
        memcpy(e + o, "TYPE", 4); w16(e + o + 4, 1); e[o + 6] = (uint8_t)i; o += 7;
        memcpy(e + o, "OFFT", 4); w16(e + o + 4, 8); o += 6; const size_t offt_at = o; o += 8;
        memcpy(e + o, "MDSZ", 4); w16(e + o + 4, 8); w64(e + o + 6, bl[i]); o += 14;
        memcpy(e + o, "ENDT", 4); o += 4;
        el[i] = 4 + o; w32(ent[i], (uint32_t)el[i]); total_ent += el[i];
        (void)offt_at;
    }
    const size_t bc0 = (fet + 4 + total_ent + 15u) & ~(size_t)15u, bc1 = (bc0 + vn + 15u) & ~(size_t)15u, total = bc1 + fn;
    uint8_t *b = calloc(1, total);
    memcpy(b, "MTLB", 4); w64(b + 0x18, fet); w64(b + 0x48, 0);
    w32(b + fet, 2);
    size_t pos = fet + 4; const size_t off[2] = { bc0, bc1 };
    for (int i = 0; i < 2; i++) {
        memcpy(b + pos, ent[i], el[i]);
        /* patch OFFT value: find it */
        for (size_t k = 4; k + 14 < el[i]; k++) if (!memcmp(ent[i] + k, "OFFT", 4)) { w64(b + pos + k + 6, off[i]); break; }
        pos += el[i];
    }
    memcpy(b + bc0, vs, vn); memcpy(b + bc1, fs, fn);
    *out_n = total; return b;
}


/* ---- guest layout of this test (objects above the harness's own refs / pages) ---- */
#define REF_RT0 40u
#define REF_RT1 41u
#define REF_VBUF 42u      /* 42..46: the vertex stage's five buffers (Metal slots 0..4) */
#define REF_FDATA 47u     /* fragment buffers other than slot 0 (all slots read this one) */
#define REF_FCFG 48u      /* fragment buffer slot 0: the 52 byte config */
#define REF_T2D 49u
#define REF_T3D 50u
#define REF_SAMP 51u
#define REF_PSO 60u
#define REF_FN_FS 11u
#define REF_FN_VS 12u
#define VPN_LIB 18u       /* 6 pages */
#define VPN_VBUF 24u      /* 24..28 */
#define VPN_FDATA 29u
#define VPN_FCFG 30u
#define VPN_RT0 31u
#define VPN_RT1 32u
#define VPN_T2D 33u
#define VPN_T3D 34u

static uint64_t g_rng = 88172645463325252ull;
static uint32_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (uint32_t)(g_rng >> 16); }
static float rndf(void) { return (float)(rnd() & 0xffffffu) / 16777216.f; }
static uint16_t f2h(float f) {
    union { float f; uint32_t u; } v = { f };
    uint32_t s = (v.u >> 16) & 0x8000u; int e = (int)((v.u >> 23) & 0xff) - 127 + 15; uint32_t m = v.u & 0x7fffffu;
    if (e <= 0) return (uint16_t)s;
    if (e >= 31) return (uint16_t)(s | 0x7c00u);
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}
static float h2f(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023; float r;
    if (e == 0) r = ldexpf((float)m, -24); else if (e == 31) r = m ? NAN : INFINITY; else r = ldexpf((float)(m | 1024), (int)e - 25);
    return s ? -r : r;
}
/* the content profile of spv-pixel-equiv (word mixture: floats, packed halves, small ints, zeros) */
static void fill_words(uint8_t *p, size_t n) {
    for (size_t o = 0; o + 4 <= n; o += 4) {
        uint32_t r = rnd() % 100, w;
        if (r < 45) { float f = rndf() * 1.5f; memcpy(&w, &f, 4); }
        else if (r < 65) w = (uint32_t)f2h(rndf() * 1.5f) | ((uint32_t)f2h(rndf() * 1.5f) << 16);
        else if (r < 90) w = rnd() % 16; else w = 0;
        memcpy(p + o, &w, 4);
    }
}
static void put_tex_obj(uint32_t ref, uint32_t pay_off, uint32_t vpn, uint32_t mtl_fmt, uint32_t bpp, uint32_t type, uint32_t w, uint32_t h, uint32_t dep) {
    uint8_t t[260]; memset(t, 0, sizeof t);
    uint64_t tlen = (uint64_t)w * h * dep * bpp; memcpy(t, &tlen, 8); memcpy(t + 8, &vpn, 4);
    t[12] = 1;
    { uint8_t *mp = t + 12 + 0x18; uint64_t row = (uint64_t)w * bpp; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &w, 4); memcpy(mp + 0x1c, &h, 4); memcpy(mp + 0x20, &dep, 4); }
    uint32_t rec = 12 + 0x18 + 36, tag = 0x14; memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = (uint8_t)type; d[2] = (uint8_t)mtl_fmt;
    uint32_t one = 1; memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &dep, 4);
    d[16] = 1; d[18] = 1; (void)one;
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + pay_off, t, tsize);
    entry(ref, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + pay_off);
}

static uint8_t *g_vb_bc, *g_fs_bc, *g_lib; static size_t g_vb_n, g_fs_n, g_lib_n;
static VkShaderModule g_orig_fs;        /* the fragment module the real resolve made from the whole uber function (what the fake driver refuses) */
static int g_refuse;                     /* the fake driver refuses the original (large) fragment module */
static int g_builds_orig, g_builds_spec;
typedef int (*spec_fn_t)(const lagfx_a64_pipeline_src_t *, lagfx_protocol_t *, const uint8_t *, uint32_t, uint64_t *, uint8_t **, size_t *);
static spec_fn_t g_real_spec; static int g_tamper, g_spec_calls, g_spec_spv_calls;
/* the real spec_fs callback of the resolver, observed; with g_tamper the module it returns names a binding the original pipeline does not have (lagfx_a64_conform_spec_bindings must refuse it) */
static int observed_spec(const lagfx_a64_pipeline_src_t *src, lagfx_protocol_t *p, const uint8_t *cfg, uint32_t len, uint64_t *rid, uint8_t **spv, size_t *sz) {
    g_spec_calls++;
    const int rc = g_real_spec(src, p, cfg, len, rid, spv, sz);
    if (rc == 1 && spv && *spv) {
        g_spec_spv_calls++;
        if (g_tamper) { uint32_t *w = (uint32_t *)(void *)*spv; for (size_t i = 5; i < *sz / 4u && w[i] >> 16;) { if ((w[i] & 0xffffu) == 71u && w[i + 2] == 33u) { w[i + 3] = 999u; break; } i += w[i] >> 16; } }
    }
    return rc;
}
static bool resolver_real(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    bool ok = lagfx_a64_pipeline_resolve(c, p, t, ref, e, out);
    if (ok && out->spec_fs) { g_real_spec = out->spec_fs; out->spec_fs = observed_spec; }
    if (ok) g_orig_fs = out->desc.fragment_shader;
    return ok;
}
/* the fake driver of pipeline-fallback-draw-lavapipe (original build + every value-preserving variant refused, here for a >= 64 KiB fragment module) applied to the module the draw really uses */
static int32_t refuse_big_fs(const uint32_t *vs, size_t vn, const uint32_t *fs, size_t fn) { (void)vs; (void)vn; (void)fs; return fn * 4u >= 65536u ? -13 : 0; }
static lagfx_status_t fake_driver(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {
    const bool orig = d->fragment_shader == g_orig_fs;
    if (orig) g_builds_orig++; else g_builds_spec++;
    if (g_refuse && orig) {
        lagfx_pipeline_test_fail_original = 1; lagfx_pipeline_test_module_vr = refuse_big_fs;
        lagfx_status_t st = lagfx_pipeline_build_fallback(dev, d, out, var);
        lagfx_pipeline_test_fail_original = 0; lagfx_pipeline_test_module_vr = NULL;
        return st;
    }
    lagfx_status_t st = lagfx_pipeline_build_fallback(dev, d, out, var);
    lagfx_pipeline_test_fail_original = 0; lagfx_pipeline_test_module_vr = NULL;
    return st;
}

typedef struct { uint16_t rt0[RT_W * RT_H * 4], rt1[RT_W * RT_H * 4]; } img_t;
static void setup_objects(lagfx_protocol_t *p, uint32_t pso_addr_off) {
    g_rng = 88172645463325252ull;   /* every task gets the same guest data: the outputs of different runs are comparable */
    build_objects();
    va_write((uint64_t)VPN_LIB << 14, g_lib, (uint32_t)g_lib_n);
    uint8_t h[20] = {0}; w64(h, (uint64_t)VPN_LIB << 14); w32(h + 8, (uint32_t)g_lib_n);
    va_write(VA_PAY + 0x1000, h, 20);
    entry(REF_FN_FS, LAGFX_A64_OBJ_FUNCTION, 20, VA_PAY + 0x1000); entry(REF_FN_VS, LAGFX_A64_OBJ_FUNCTION, 20, VA_PAY + 0x1000);
    static const uint8_t pso[] = {0x0e,0x00,0x00,0x00,0x29,0x00,0x00,0x00,0x0d,0x00,0x00,0x00,0x19,0x00,0x00,0x00,0x04,0x00,0x04,0x19,0x00,0x00,0x00,0x08,0x04,0x48,0x00,0x00,0x00,0x01,0x04,0x0c,0x00,0x00,0x00,0x02,0x04,0x0b,0x00,0x00,0x00};
    va_write(VA_PAY + 0x1100 + pso_addr_off, pso, sizeof pso); entry(REF_PSO, LAGFX_A64_OBJ_SERIALIZED, sizeof pso, VA_PAY + 0x1100 + pso_addr_off);
    /* render targets (RGBA16Float, VkFormat 97 as in the capture), a 2D and a 3D sampled texture, one sampler, the buffers */
    put_tex_obj(REF_RT0, 0x1200, VPN_RT0, 115, 8, 2, RT_W, RT_H, 1);
    put_tex_obj(REF_RT1, 0x1300, VPN_RT1, 115, 8, 2, RT_W, RT_H, 1);
    uint8_t tx[16 * 16 * 4]; for (size_t i = 0; i < sizeof tx; i++) tx[i] = (uint8_t)rnd();
    va_write((uint64_t)VPN_T2D << 14, tx, sizeof tx); put_tex_obj(REF_T2D, 0x1400, VPN_T2D, 80, 4, 2, 16, 16, 1);
    va_write((uint64_t)VPN_T3D << 14, tx, 4 * 4 * 4 * 4); put_tex_obj(REF_T3D, 0x1500, VPN_T3D, 80, 4, 7, 4, 4, 4);
    uint8_t sm[36]; memset(sm, 0, sizeof sm); w32(sm, 3), w32(sm + 4, 36), w32(sm + 8, REF_SAMP), w32(sm + 12, 0x86000000u);
    float hi = 3.4028235e38f; memcpy(sm + 24, &hi, 4);
    va_write(VA_PAY + 0x1600, sm, sizeof sm); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, 36, VA_PAY + 0x1600);
    /* vertex stage: buffer fetch of a full-target quad (mode 1: float2 position + half4 per vertex), identity matrix, uv scale / offset (the layout of spv-pixel-equiv fill_vs) */
    static uint8_t vbuf[5][0x400];
    memset(vbuf, 0, sizeof vbuf);
    static const float q[6][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
    vbuf[0][0] = 0, vbuf[0][1] = 0, vbuf[0][2] = 1;                     /* Metal slot 0: struct { uchar flags[2]; uchar mode; } */
    for (int v = 0; v < 6; v++) { uint8_t *pp = vbuf[1] + v * 16; memcpy(pp, q[v], 8); uint16_t hh[4] = { f2h(rndf()), f2h(rndf()), f2h(rndf()), f2h(rndf()) }; memcpy(pp + 8, hh, 8); }   /* slot 1: the vertices */
    { const float id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; memcpy(vbuf[2], id, 64); }   /* slot 2: matrix */
    for (int b = 3; b < 5; b++) for (int k = 0; k < 8; k++) { float v = k % 4 < 2 ? 0.5f + rndf() : (rndf() - 0.5f) * 0.5f; memcpy(vbuf[b] + k * 4, &v, 4); }
    for (uint32_t i = 0; i < 5; i++) { va_write((uint64_t)(VPN_VBUF + i) << 14, vbuf[i], sizeof vbuf[i]); put_buffer_object(REF_VBUF + i, 0x1700 + 0x20 * i, 0x4000, VPN_VBUF + i); }
    uint8_t fd[0x2000]; fill_words(fd, sizeof fd);
    va_write((uint64_t)VPN_FDATA << 14, fd, sizeof fd); put_buffer_object(REF_FDATA, 0x1800, 0x4000, VPN_FDATA);
    put_buffer_object(REF_FCFG, 0x1820, 0x4000, VPN_FCFG);
    lagfx_a64_exec_set_pipeline_resolver(p, resolver_real, NULL);
}
static void setup_task(lagfx_protocol_t *p) { def_task(p, 1); setup_objects(p, 0); }
static void bind_cmd(uint32_t tag, uint32_t idx, uint32_t n, const uint32_t *refs, int stride12) {
    uint8_t r[8 + 12 * 16]; memset(r, 0, sizeof r); w32(r, idx), w32(r + 4, n);
    for (uint32_t i = 0; i < n; i++) { if (stride12) w32(r + 8 + 12 * i, refs[i]); else w32(r + 8 + 4 * i, refs[i]); }
    cb_cmd(tag, r, 8 + (stride12 ? 12u : 4u) * n);
}
static void exec_list(lagfx_protocol_t *p, uint32_t len) {
    uint32_t w[64], n = 0; const uint32_t res[][2] = { { REF_RT0, 2 }, { REF_RT1, 2 }, { REF_T2D, 2 }, { REF_T3D, 2 }, { REF_VBUF, 1 }, { REF_VBUF + 1, 1 }, { REF_VBUF + 2, 1 }, { REF_VBUF + 3, 1 }, { REF_VBUF + 4, 1 }, { REF_FDATA, 1 }, { REF_FCFG, 1 }, { REF_PSO, 0 } };
    const uint32_t nr = sizeof res / sizeof res[0];
    w[n++] = 1; w[n++] = nr; w[n++] = 1;
    for (uint32_t i = 0; i < nr; i++) w[n++] = res[i][0], w[n++] = res[i][1];
    uint64_t off = VA_CMD, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}
/* One exec = one draw of the quad with the given 52 byte config in fragment buffer 0; returns both attachments */
static void draw_cfg(lagfx_protocol_t *p, const uint8_t cfg[52], img_t *out) {
    uint8_t page[0x400]; memset(page, 0, sizeof page); memcpy(page, cfg, 52);
    va_write((uint64_t)VPN_FCFG << 14, page, sizeof page);
    const uint32_t rts[2] = { REF_RT0, REF_RT1 }; const uint16_t load[2] = { 2, 2 };
    const double clear[2][4] = { { 0.25, 0.5, 0.75, 1.0 }, { 0.625, 0.375, 0.125, 0.5 } };
    cb_reset(); cb_pass_n(rts, load, clear); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PSO);
    { uint32_t vr[5]; for (uint32_t i = 0; i < 5; i++) vr[i] = REF_VBUF + i; bind_cmd(125, 0, 5, vr, 1); }
    { uint32_t fr[9]; fr[0] = REF_FCFG; for (uint32_t i = 1; i < 9; i++) fr[i] = REF_FDATA; bind_cmd(110, 0, 9, fr, 1); }
    { uint32_t tr[12]; for (uint32_t i = 0; i < 9; i++) tr[i] = REF_T2D; for (uint32_t i = 9; i < 12; i++) tr[i] = REF_T3D; bind_cmd(114, 3, 12, tr, 0); }   /* fragment textures 3..14 (12..14 are 3D) */
    { uint32_t sr[2] = { REF_SAMP, REF_SAMP }; bind_cmd(112, 0, 2, sr, 0); }
    cb_draw(0, 6);
    exec_list(p, cb_finish());
    { struct timespec ts = { 0, 5 * 1000000 }; for (int i = 0; i < 4000 && lagfx_a64_exec_poll(p); i++) nanosleep(&ts, NULL); assert(lagfx_a64_exec_poll(p) == 0); }
    lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1);
    assert(te && p->diag2.exec.run.submit_failed == 0);
    if (out) {
        assert(lagfx_a64_exec_readback_texture(p, te, REF_RT0, (uint8_t *)out->rt0, sizeof out->rt0, NULL, NULL));
        assert(lagfx_a64_exec_readback_texture(p, te, REF_RT1, (uint8_t *)out->rt1, sizeof out->rt1, NULL, NULL));
    }
}
static unsigned unhex(const char *hx, uint8_t cfg[52]) { for (unsigned i = 0; i < 52; i++) { unsigned v; sscanf(hx + 2 * i, "%2x", &v); cfg[i] = (uint8_t)v; } return 52; }
static const char *K_TABLE = "0000000000000000000000000000ff000000000000000000000000000000ff000000030000000100010000000000000000000000";
static const char *K_C = "1500000000000000000000000101ff000000000000000000000000000000ff000001030001010100000000010000000000000000";
static const char *K_A = "0100000000000000000000000101ff000000000000000000000000000000ff0000013b0001000000000000010000000000000000";
static const char *K_B = "0000000000000000000000000000ff000000000000000000000000000000ff0000003b0000010000010000010000000000bf4100";

/* the largest distance, in half-float steps (ULPs), between two outputs; sign changes / NaN count as large */
static unsigned max_ulp(const img_t *a, const img_t *b) {
    unsigned m = 0;
    for (unsigned i = 0; i < RT_W * RT_H * 4; i++) for (int k = 0; k < 2; k++) {
        const uint16_t x = k ? a->rt1[i] : a->rt0[i], y = k ? b->rt1[i] : b->rt0[i];
        if (x == y) continue;
        unsigned d = (x ^ y) & 0x8000u ? 1000u : (unsigned)(x > y ? x - y : y - x);
        if ((x & 0x7c00u) == 0x7c00u || (y & 0x7c00u) == 0x7c00u) d = 1000u;
        if (d > m) m = d;
    }
    return m;
}
static unsigned diff_px(const img_t *a, const img_t *b, double *maxd) {
    unsigned n = 0; double m = 0;
    for (unsigned i = 0; i < RT_W * RT_H * 4; i++) {
        for (int k = 0; k < 2; k++) {
            const uint16_t x = k ? a->rt1[i] : a->rt0[i], y = k ? b->rt1[i] : b->rt0[i];
            const double d = fabs((double)h2f(x) - (double)h2f(y));
            if (x != y) n++;
            if (d > m) m = d;
        }
    }
    if (maxd) *maxd = m;
    return n;
}
static unsigned changed_px(const img_t *a) {   /* pixels the draw changed from the clear colours */
    unsigned n = 0; const uint16_t c0[4] = { f2h(0.25f), f2h(0.5f), f2h(0.75f), f2h(1.0f) }, c1[4] = { f2h(0.625f), f2h(0.375f), f2h(0.125f), f2h(0.5f) };
    for (unsigned i = 0; i < RT_W * RT_H; i++) if (memcmp(&a->rt0[i * 4], c0, 8) || memcmp(&a->rt1[i * 4], c1, 8)) n++;
    return n;
}
#define RUN(p) ((p)->diag2.exec.run)


static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)
#define NOW(p) (RUN(p))
/* counters of one run block, for deltas */
typedef struct { uint64_t draws, skipped, spec_draws, spec_built, spec_rt_built, spec_rt_hit, spec_rt_declined, spec_rt_failed, spec_variant_full, spec_cfg_nomatch, spec_cfg_dirty, spec_cfg_unread, spec_build_failed, pair_miss; } cnt_t;
static cnt_t snap(lagfx_protocol_t *p) {
    __typeof__(RUN(p)) *R = &RUN(p);
    return (cnt_t){ R->draws, R->draws_skipped, R->spec_draws, R->spec_built, R->spec_rt_built, R->spec_rt_hit, R->spec_rt_declined, R->spec_rt_failed, R->spec_variant_full, R->spec_cfg_nomatch, R->spec_cfg_dirty, R->spec_cfg_unread, R->spec_build_failed, R->spec_pair_miss };
}
static cnt_t delta(cnt_t a, cnt_t b) { cnt_t d; const uint64_t *x = (const uint64_t *)&a, *y = (const uint64_t *)&b; uint64_t *o = (uint64_t *)&d; for (unsigned i = 0; i < sizeof d / 8; i++) o[i] = x[i] - y[i]; return d; }
/* the expected counter delta of one draw */
static void expect(const char *what, cnt_t d, uint64_t draws, uint64_t skipped, uint64_t spec_draws, uint64_t table_built, uint64_t rt_built, uint64_t rt_hit) {
    CHECK(d.draws == draws && d.skipped == skipped && d.spec_draws == spec_draws && d.spec_built == table_built && d.spec_rt_built == rt_built && d.spec_rt_hit == rt_hit && d.spec_rt_declined == 0 && d.spec_rt_failed == 0 && d.spec_variant_full == 0 && d.spec_build_failed == 0,
          "%s: draws %llu skipped %llu spec_draws %llu table_built %llu rt_built %llu rt_hit %llu declined %llu failed %llu full %llu build_failed %llu (expected %llu/%llu/%llu/%llu/%llu/%llu)", what, (unsigned long long)d.draws, (unsigned long long)d.skipped, (unsigned long long)d.spec_draws,
          (unsigned long long)d.spec_built, (unsigned long long)d.spec_rt_built, (unsigned long long)d.spec_rt_hit, (unsigned long long)d.spec_rt_declined, (unsigned long long)d.spec_rt_failed, (unsigned long long)d.spec_variant_full, (unsigned long long)d.spec_build_failed,
          (unsigned long long)draws, (unsigned long long)skipped, (unsigned long long)spec_draws, (unsigned long long)table_built, (unsigned long long)rt_built, (unsigned long long)rt_hit);
}
/* ulps = 0: bit-identical; 1: every output value within one half-float step of the original module's (the documented K-B deviation) */
static void same(const char *what, const img_t *got, const img_t *want, unsigned ulps) {
    double md; unsigned n = diff_px(got, want, &md), mu = max_ulp(got, want);
    CHECK(mu <= ulps, "%s: %u half values differ from the original module's output (max %u half-float steps, max abs diff %g; allowed %u steps)", what, n, mu, md, ulps);
    if (mu || getenv("E2E_VERBOSE")) printf("  %s: %u of %u half values differ, max %u half-float step(s), max abs diff %g\n", what, n, RT_W * RT_H * 8u, mu, md);
}
#define DRAW(which, what, tol, nd, nskip, nspec, ntab, nbuilt, nhit) do { a = snap(p); g_rng = 12345; draw_cfg(p, cfg[which], &got); expect(what, delta(snap(p), a), nd, nskip, nspec, ntab, nbuilt, nhit); same(what, &got, &ref[which], tol); } while (0)
#define K_B_ULPS 1u   /* the documented K-B deviation: one half-float step (2^-11 relative; tests/spec-rt-pixel-equiv.sh) */

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device(); assert(g_dev);
    lagfx_test_validation_allow("WARNING-Shader-OutputNotConsumed");   /* performance warning only: the captured vertex function writes outputs the fragment function never reads (every pipeline of this pair, original or specialized) */
    lagfx_test_validation_allow_old_layer_localread();   /* explained by the layer's age (validation-control.h) */
    if (lagfx_test_validation_layer_version() && lagfx_test_validation_layer_version() < VK_MAKE_API_VERSION(0, 1, 3, 287)) lagfx_test_validation_allow("VUID-VkGraphicsPipelineCreateInfo-flags-06482");
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    g_vb_bc = slurp(LAGFX_TEST_FIXTURE_DIR "/a2xghfc-spec-rt/vs.bc", &g_vb_n); g_fs_bc = slurp(LAGFX_TEST_FIXTURE_DIR "/uber_a2xghfc_231501.air.bc", &g_fs_n);
    if (!g_vb_bc || !g_fs_bc) { puts("SKIP: fixtures missing"); return 77; }
    g_lib = make_metallib(g_vb_bc, g_vb_n, g_fs_bc, g_fs_n, "VfxXgh", "A2Xghfc", &g_lib_n);
    assert(g_lib_n <= 6u * 0x4000u);
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    setenv("LAGFX_VK_WAIT_MS", "120000", 1);   /* the first draw of a 277 KB fragment module compiles it inside lavapipe */
    /* configs: 0 = a table config (entry 6 of the product table), 1 = K-C (also in the table), 2 = K-A and 3 = K-A with only unmasked bytes changed, 4 = K-C with one MASKED byte changed (the table has no module for it),
     * 5 = K-B (the documented deviation) */
    enum { C_TAB, C_KC, C_KA, C_KA2, C_KD, C_KB, NC };
    uint8_t cfg[NC][52]; unhex(K_TABLE, cfg[C_TAB]); unhex(K_C, cfg[C_KC]); unhex(K_A, cfg[C_KA]); unhex(K_A, cfg[C_KA2]); cfg[C_KA2][50] = 0x80, cfg[C_KA2][51] = 0x3f; unhex(K_C, cfg[C_KD]); cfg[C_KD][0] = 0x14; unhex(K_B, cfg[C_KB]);
    static img_t ref[NC], got;
    lagfx_specrt_clear();
    CHECK(lagfx_specfs_match(cfg[C_TAB]) && lagfx_specfs_match(cfg[C_KC]) && !lagfx_specfs_match(cfg[C_KA]) && !lagfx_specfs_match(cfg[C_KA2]) && !lagfx_specfs_match(cfg[C_KD]) && !lagfx_specfs_match(cfg[C_KB]), "premise: which configs the product table covers");

    /* 1. NORMAL PATH: the original pipeline builds. No specialization of any kind is attempted; this is also the reference output of every config */
    {   lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE); setup_task(p);
        for (int k = 0; k < NC; k++) { g_rng = 12345; cnt_t a = snap(p); draw_cfg(p, cfg[k], &ref[k]); expect("normal path", delta(snap(p), a), 1, 0, 0, 0, 0, 0); CHECK(changed_px(&ref[k]) > 0, "config %d: the draw changed nothing (vacuous test)", k); }
        unsigned n; lagfx_specrt_stats(&n, NULL, NULL); CHECK(n == 0, "normal path put %u entries into the runtime cache", n);
        CHECK(RUN(p).spec_pair_miss == 0, "pair miss on the normal path");
        double md; CHECK(diff_px(&ref[C_KD], &ref[C_KA], &md) > 0 && diff_px(&ref[C_KC], &ref[C_KA], &md) > 0, "the configs give the same picture: alternating them could not tell a stale module");
        printf("PASS: normal path (original pipeline builds): %d configs drawn, no specialization attempted, no cache entry\n", NC);
        lagfx_a64_exec_drop_task(p, 1); unmk(p);
    }

    /* 2. THE ORIGINAL IS REFUSED (the fake driver refuses the >= 64 KiB fragment module and every value-preserving variant of it) */
    lagfx_pipe_test_sync_builder = fake_driver; g_refuse = 1; lagfx_specrt_clear();
    {   lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE); setup_task(p);
        unsigned n; cnt_t a;
        DRAW(C_KA, "K-A (not in the table): runtime-specialized", 0, 1, 0, 1, 0, 1, 0);
        lagfx_specrt_stats(&n, NULL, NULL); CHECK(n == 1, "cache entries after K-A: %u", n);
        DRAW(C_KA2, "K-A, only unmasked bytes changed: the same module, the buffer's current bytes", 0, 1, 0, 1, 0, 0, 1);
        lagfx_specrt_stats(&n, NULL, NULL); CHECK(n == 1, "an unmasked-only change added a cache entry: %u", n);
        DRAW(C_KD, "K-D (one masked byte differs from a table config): its own module", 0, 1, 0, 1, 0, 1, 0);
        lagfx_specrt_stats(&n, NULL, NULL); CHECK(n == 2, "cache entries after K-D: %u", n);
        DRAW(C_KA, "K-A again after K-D: the K-A module, not the last one", 0, 1, 0, 1, 0, 0, 1);
        DRAW(C_KD, "K-D again after K-A", 0, 1, 0, 1, 0, 0, 1);
        DRAW(C_KC, "K-C (in the table): the pre-built module wins", 0, 1, 0, 1, 1, 0, 0);
        DRAW(C_TAB, "table config", 0, 1, 0, 1, 1, 0, 0);
        DRAW(C_KB, "K-B (documented deviation allowed)", K_B_ULPS, 1, 0, 1, 0, 1, 0);
        CHECK(g_builds_orig == 1, "the original build was attempted %d times (a cached failure must not be retried per draw)", g_builds_orig);
        CHECK(g_builds_spec == 5, "%d specialized pipelines built (expected 5: K-A, K-D, K-C, table config, K-B)", g_builds_spec);
        printf("PASS: original refused: runtime specialization for configs outside the table, unmasked-only change reuses the module, config changes pick the right module, table match wins, K-B within 2^-11\n");
        lagfx_a64_exec_drop_task(p, 1); unmk(p);
    }

    /* 3. TASK RE-CREATION (guest 0x20 -> lagfx_a64_exec_drop_task, the guest builds its objects again): the pipeline object is new, so is its variant slot and its VkShaderModule; the SPIR-V bytes come from the
     * process-wide cache (no second translation), nothing refers to the dropped pipeline */
    {   lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE); setup_task(p);
        unsigned n0, n; cnt_t a; lagfx_specrt_stats(&n0, NULL, NULL);
        DRAW(C_KA, "K-A on the first pipeline object", 0, 1, 0, 1, 0, 1, 0);
        DRAW(C_KD, "K-D on the first pipeline object", 0, 1, 0, 1, 0, 1, 0);
        lagfx_a64_exec_drop_task(p, 1);
        setup_objects(p, 0);
        const int calls0 = g_spec_calls; unsigned long long ev0; lagfx_specrt_stats(&n, NULL, (uint64_t *)&ev0);
        DRAW(C_KD, "K-D after the task was dropped and re-created: a new module on the new pipeline object", 0, 1, 0, 1, 0, 1, 0);
        DRAW(C_KA, "K-A after re-creation", 0, 1, 0, 1, 0, 1, 0);
        DRAW(C_KD, "K-D again", 0, 1, 0, 1, 0, 0, 1);
        unsigned n2; lagfx_specrt_stats(&n2, NULL, NULL); CHECK(n2 == n, "re-creation changed the cache: %u -> %u entries", n, n2);
        CHECK(g_spec_calls > calls0, "the new pipeline object never asked for a module");
        /* the guest rewrites the pipeline object's entry in place (another payload address): the old object and its modules are released, the new one starts empty */
        setup_objects(p, 0x40);
        DRAW(C_KA, "K-A after the pipeline entry was rewritten: new object, new module", 0, 1, 0, 1, 0, 1, 0);
        DRAW(C_KA, "K-A again", 0, 1, 0, 1, 0, 0, 1);
        printf("PASS: task / pipeline re-creation: new object -> new variant slot and module (bytes from the cache), no stale module, same output\n");
        lagfx_a64_exec_drop_task(p, 1); unmk(p);
    }

    /* 4. A SPECIALIZED MODULE THAT DOES NOT CONFORM to the original's resources is refused: the draw stays skipped, and the refusal is remembered for the pipeline object (no new module fetch / conformity
     * check / warning per draw) */
    {   lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE); setup_task(p);
        cnt_t a; g_tamper = 1; const int sp0 = g_spec_spv_calls;
        for (int i = 0; i < 3; i++) { a = snap(p); g_rng = 12345; draw_cfg(p, cfg[C_KA], &got); cnt_t d = delta(snap(p), a); CHECK(d.draws == 0 && d.skipped == 1 && d.spec_draws == 0, "non-conforming module was drawn with: draws %llu skipped %llu", (unsigned long long)d.draws, (unsigned long long)d.skipped); }
        const cnt_t t = snap(p);
        CHECK(g_spec_spv_calls - sp0 == 1 && t.spec_rt_failed == 1 && t.spec_rt_built == 0, "refusal not remembered: module fetched %d times, spec_rt_failed %llu, built %llu (expected 1 / 1 / 0)", g_spec_spv_calls - sp0, (unsigned long long)t.spec_rt_failed, (unsigned long long)t.spec_rt_built);
        g_tamper = 0; a = snap(p); g_rng = 12345; draw_cfg(p, cfg[C_KA], &got);
        CHECK(delta(snap(p), a).draws == 0, "a refused module is not retried on the same pipeline object");
        printf("PASS: a non-conforming specialized module: draw skipped, counted once, remembered (no per-draw work)\n");
        lagfx_a64_exec_drop_task(p, 1); unmk(p);
    }

    /* 5. TWO SEPARATE LIMITS: the process-wide SPIR-V cache holds LAGFX_SPECRT_MAX_ENTRIES (24) entries, one pipeline object has A64_FS_VARIANTS (48) fragment-variant slots. 26 distinct configs (K-C with its masked byte 0
     * set to 0x01..0x14 and 0x16..0x1b, none in the product table): the cache evicts, the slots (which own the VkShaderModules) do not; a config whose SPIR-V was evicted is translated again for its identity and found in its slot,
     * not given a second one */
    {   enum { NX = 26 };
        static uint8_t xc[NX][52]; static img_t xref[NX];
        for (int i = 0; i < NX; i++) { unhex(K_C, xc[i]); xc[i][0] = (uint8_t)(i < 20 ? i + 1 : i + 2);   /* 0x15 is K-C itself */ CHECK(!lagfx_specfs_match(xc[i]), "premise: config %d is in the table", i); }
        g_refuse = 0; lagfx_specrt_clear();
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE); setup_task(p);
        for (int i = 0; i < NX; i++) { g_rng = 12345; draw_cfg(p, xc[i], &xref[i]); }
        lagfx_a64_exec_drop_task(p, 1); unmk(p);
        g_refuse = 1; lagfx_specrt_clear();
        p = mk(LAGFX_PROTO_ARM64_VMAPPLE); setup_task(p);
        cnt_t a;
        for (int i = 0; i < NX; i++) { a = snap(p); g_rng = 12345; draw_cfg(p, xc[i], &got); expect("26 distinct configs", delta(snap(p), a), 1, 0, 1, 0, 1, 0); same("config", &got, &xref[i], 0); }
        unsigned n; uint64_t ev; size_t by; lagfx_specrt_stats(&n, &by, &ev);
        CHECK(n == LAGFX_SPECRT_MAX_ENTRIES && ev == NX - LAGFX_SPECRT_MAX_ENTRIES && by <= LAGFX_SPECRT_MAX_BYTES, "cache after 26 configs: %u entries, %llu evicted, %zu bytes", n, (unsigned long long)ev, by);
        CHECK(snap(p).spec_variant_full == 0 && snap(p).spec_rt_built == NX, "slots: %llu built", (unsigned long long)snap(p).spec_rt_built);
        a = snap(p); g_rng = 12345; draw_cfg(p, xc[0], &got);   /* the first config: its SPIR-V was evicted, its slot was not */
        expect("config 0 after its cache entry was evicted", delta(snap(p), a), 1, 0, 1, 0, 0, 1); same("config 0 again", &got, &xref[0], 0);
        lagfx_specrt_stats(&n, NULL, &ev); CHECK(n == LAGFX_SPECRT_MAX_ENTRIES, "cache entries %u", n);
        printf("PASS: 26 distinct configs: the 24-entry SPIR-V cache evicted %llu, no variant slot was lost or duplicated (26 of 48 used), the evicted config still maps to its slot\n", (unsigned long long)ev);
        lagfx_a64_exec_drop_task(p, 1); unmk(p);
    }
    g_refuse = 0;
    lagfx_pipe_test_sync_builder = NULL;
    if (lagfx_test_validation_expect(g_dev->vk, "spec-rt-e2e") != 0) { puts("FAIL: validation"); return 1; }
    printf("PASS: spec-rt e2e (%d checks)\n", g_checks);
    lagfx_device_free(g_dev); free(g_mem);
    return 0;
}
#else
int main(void) { return 77; }
#endif
