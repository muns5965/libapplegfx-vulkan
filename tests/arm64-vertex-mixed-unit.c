/* ARM64 render exec on lavapipe (LAGFX_ARM64_EXEC=1): a vertex layout with MORE THAN ONE vertex buffer (a per-vertex stream in one Metal buffer slot, a per-instance stream in another), against a CPU model that is
 * computed independently of the executor. Every configuration is rasterised twice, by the Vulkan device through the executor and by a small CPU triangle model (pixel centres, edge distances; pixels within 0.03 px of
 * an edge are not compared), and the whole 16 x 16 image must match. The layout reaches the executor the way the real resolver delivers it: a SERIALIZED MTLVertexDescriptor blob (grammar of arm64_pipeline.c) ->
 * lagfx_a64_pdesc_decode -> lagfx_a64_pdesc_to_vertex_desc -> pipeline desc -> pipeline build; the vertex function's inputs are paired to the attributes by (buffer slot, offset), as the real vertex fetch wrapper
 * does.
 *
 * Shader M: Location 0 = vec2 of the per-vertex stream (a corner of triangle variant e / 3, in cell 0), Location 1 = vec2 of the per-instance stream (NDC offset of the cell named by element e of k_cellmap);
 * position = a + b. Cases (non-indexed and indexed): streams in slots (0, 1) / (5, 2) / (3, 0); different strides and attribute offsets (the stream with the smaller attribute offset is Vulkan binding 0);
 * step rate 1, 2, 3; base instance; first vertex; buffer offsets; index buffer offset + base vertex. Refused (explicitly, with counters, never read per vertex): constant, perPatch, perVertex with a rate, rate 0,
 * a stream whose buffer the guest did not bind, more than LAGFX_VTX_MAX_BINDINGS buffers.
 * Metal semantics assumed by the model (NOT verified on Apple hardware, INFER): a perVertex stream is fetched at (first vertex / index + base vertex); a perInstance stream at element (base instance + instance / stepRate).
 * SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#define MIXED_NEW_API 1   /* the counters / fields this change adds (a baseline build of the test removes this line) */
#include "arm64-vertex-mixed-shaders.h"
#include "protocol/arm64_pipeline.h"
#include "vulkan/pipeline_bundle.h"
#ifdef MIXED_NEW_API
#include "arm64-capture-replay-helper.h"
#endif
static float len2f(float x, float y) { float s = x * x + y * y, r = s > 1.f ? s : 1.f; for (int i = 0; i < 30; i++) r = 0.5f * (r + s / r); return r; }   /* no libm */
static float absf(float v) { return v < 0 ? -v : v; }
#define BLUE 0xff0000ffu

static void p16(uint8_t *b, uint32_t o, uint16_t v) { memcpy(b + o, &v, 2); }
static void p32(uint8_t *b, uint32_t o, uint32_t v) { memcpy(b + o, &v, 4); }
static void p64(uint8_t *b, uint32_t o, uint64_t v) { memcpy(b + o, &v, 8); }
typedef struct { float x, y; } v2;

/* ---- the serialized MTLVertexDescriptor: attributes (location, Float2 = format 29, offset, buffer) and one layout entry per buffer (buffer, step function, step rate, stride) ---- */
typedef struct { uint32_t loc, fmt, off, buf; } sattr_t;
typedef struct { uint32_t buf, stride; int func; int64_t rate; } slay_t;
static uint32_t put_field(uint8_t *b, uint32_t o, uint8_t tag, uint32_t v) { b[o] = tag, b[o + 1] = 4; memcpy(b + o + 2, &v, 4); return o + 6; }
static uint32_t build_blob(uint8_t *b, size_t cap, const sattr_t *A, uint32_t na, const slay_t *L, uint32_t nl) {
    memset(b, 0, cap);
    uint32_t o = 16;
    b[o++] = 1; o = put_field(b, o, 3, 7);                          /* body entry: tag 3 = offset of the vertex descriptor root from the header end (7 = right behind this entry) */
    uint8_t asec[400], lsec[400]; uint32_t sa = 4u + 4u * na, sl = 4u + 4u * nl;
    memset(asec, 0, sizeof asec), memset(lsec, 0, sizeof lsec);
    p32(asec, 0, na), p32(lsec, 0, nl);
    for (uint32_t i = 0; i < na; i++) {
        p32(asec, 4 + 4 * i, sa);
        uint8_t *e = asec + sa; uint32_t n = 1u, nf = 2u + (A[i].off ? 1u : 0u) + (A[i].buf ? 1u : 0u);
        e[0] = (uint8_t)nf; n = put_field(e, n, 0, A[i].loc); n = put_field(e, n, 1, A[i].fmt);
        if (A[i].off) n = put_field(e, n, 2, A[i].off);
        if (A[i].buf) n = put_field(e, n, 3, A[i].buf);
        sa += n;
    }
    for (uint32_t i = 0; i < nl; i++) {
        p32(lsec, 4 + 4 * i, sl);
        uint8_t *e = lsec + sl; uint32_t n = 1u, nf = 1u + (L[i].buf ? 1u : 0u) + (L[i].func >= 0 ? 1u : 0u) + (L[i].rate >= 0 ? 1u : 0u);
        e[0] = (uint8_t)nf;
        if (L[i].buf) n = put_field(e, n, 0, L[i].buf);
        if (L[i].func >= 0) n = put_field(e, n, 1, (uint32_t)L[i].func);
        if (L[i].rate >= 0) n = put_field(e, n, 2, (uint32_t)L[i].rate);
        n = put_field(e, n, 3, L[i].stride);
        sl += n;
    }
    const uint32_t root_sz = 1u + 12u, as = root_sz, ls = as + sa;
    b[o++] = 2; o = put_field(b, o, 0, as); o = put_field(b, o, 1, ls);
    memcpy(b + o, asec, sa), o += sa;
    memcpy(b + o, lsec, sl), o += sl;
    p32(b, 0, 0xe), p32(b, 4, o), p32(b, 12, o - 16);
    return o;
}

/* ---- the pipeline ---- */
typedef struct { uint32_t off, stride, slot; int func; int64_t rate; uint32_t vb_off; } st_t;   /* one stream: attribute offset, layout stride, Metal buffer slot, step function / rate (-1 = not serialized), buffer offset */
static struct { sattr_t A[8]; uint32_t na; slay_t L[8]; uint32_t nl; uint32_t in_off[2], in_buf[2]; uint32_t n_in; VkShaderModule m[3]; bool refused_decode; } g_s;
static VkShaderModule mod(struct lagfx_vk_state *vk, int slot, const uint32_t *code, size_t bytes) {
    if (!g_s.m[slot]) {
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code };
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_s.m[slot]) == VK_SUCCESS);
    }
    return g_s.m[slot];
}
static bool resolver_m(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)ref; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    uint8_t blob[512]; lagfx_a64_pdesc_t pd;
    const uint32_t n = build_blob(blob, sizeof blob, g_s.A, g_s.na, g_s.L, g_s.nl);
    assert(lagfx_a64_pdesc_decode(blob, n, NULL, NULL, &pd) && pd.nattrs == g_s.na);
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = mod(vk, 0, k_vs_mixed_spv, sizeof k_vs_mixed_spv);
    out->desc.fragment_shader = mod(vk, 1, k_fs_spv, sizeof k_fs_spv);
    out->desc.layout = vk->empty_layout;
    out->desc.vertex_spv = k_vs_mixed_spv, out->desc.vertex_spv_bytes = sizeof k_vs_mixed_spv, out->desc.fragment_spv = k_fs_spv, out->desc.fragment_spv_bytes = sizeof k_fs_spv;   /* captured with the draw (replay matches by SPIR-V) */
    out->desc.n_vtx_inputs = (uint8_t)g_s.n_in;
    for (uint32_t a = 0; a < g_s.n_in; a++) {   /* the vertex fetch wrapper of the real resolver: input a loads from (buffer slot, offset) */
        out->desc.vtx_in_loc[a] = (uint8_t)a, out->desc.vtx_in_comp[a] = 2;
        out->desc.vtx_in_src_known[a] = 1, out->desc.vtx_in_src_off[a] = g_s.in_off[a], out->desc.vtx_in_buf_known[a] = 1, out->desc.vtx_in_buf[a] = g_s.in_buf[a];
    }
    out->desc.pso_attrs_serialized = 1;
    if (!lagfx_a64_pdesc_to_vertex_desc(&pd, &out->desc, &out->vertex_buffer_index)) { p->diag2.exec.pipe.rf_multi_stream++; g_s.refused_decode = true; return false; }   /* what arm64_pipeline.c does */
    out->desc.vtx_divisor_max = vk->vtx_divisor_max;
    return true;
}

/* ---- the CPU model ---- */
static const float TRI[3][3][2] = {
    { { 0.25f, 0.25f }, { 3.75f, 0.25f }, { 0.25f, 3.75f } },
    { { 3.75f, 0.30f }, { 0.25f, 3.80f }, { 3.75f, 3.80f } },
    { { 1.75f, 0.25f }, { 3.75f, 3.75f }, { 0.25f, 3.75f } },
};
static v2 cell_origin_px(uint32_t cell) { return (v2){ 4.0f * (float)(cell & 3u), 4.0f * (float)((cell >> 2) & 3u) }; }
static void raster(uint8_t *m, v2 a, v2 b, v2 c) {   /* 0 = clear colour, 1 = covered, 2 = not compared */
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (absf(area) < 1e-4f) return;
    const v2 P[3] = { a, b, c };
    for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) {
        float cx = (float)x + 0.5f, cy = (float)y + 0.5f; int pos = 0, neg = 0;
        for (int i = 0; i < 3; i++) {
            v2 s = P[i], e = P[(i + 1) % 3];
            float len = len2f(e.x - s.x, e.y - s.y), d = ((e.x - s.x) * (cy - s.y) - (e.y - s.y) * (cx - s.x)) / len * (area > 0 ? 1.f : -1.f);
            if (d > 0.03f) pos++; else if (d < -0.03f) neg++;
        }
        uint8_t *q = &m[y * RT_W + x];
        if (pos == 3) *q = 1;
        else if (pos && neg) continue;
        else if (*q != 1) *q = 2;
    }
}
static v2 ndc_of_px(v2 p) { return (v2){ p.x / 8.0f - 1.0f, 1.0f - p.y / 8.0f }; }
static uint32_t g_ndistinct, g_seen[128], g_cfg;
static void compare(const uint8_t *img, const uint8_t *m, const char *what) {
    uint32_t cmp = 0, red = 0, h = 2166136261u;
    for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) {
        uint8_t e = m[y * RT_W + x]; h = (h ^ e) * 16777619u;
        if (e == 2) continue;
        cmp++; red += e == 1;
        uint32_t got = px(img, x, y), want = e ? RED : BLUE;
        if (got != want) { fprintf(stderr, "config %u (%s): pixel (%u,%u) got %08x want %08x\n", g_cfg, what, x, y, got, want); assert(!"pixel differs from the CPU model"); }
    }
    if (!(cmp >= 150 && red >= 4)) fprintf(stderr, "config %u (%s): cmp=%u red=%u\n", g_cfg, what, cmp, red);
    assert(cmp >= 150 && red >= 4);   /* the comparison is meaningful: enough pixels, something drawn */
    bool seen = false;
    for (uint32_t i = 0; i < g_ndistinct; i++) seen |= g_seen[i] == h;
    if (!seen && g_ndistinct < 128) g_seen[g_ndistinct++] = h;
    g_cfg++;
}

/* ---- one configuration ---- */
#define NELEM 16u
static const uint8_t k_cellmap[NELEM] = { 0, 5, 10, 15, 3, 6, 9, 12, 1, 4, 7, 11, 2, 8, 13, 14 };   /* per-instance data: element e names the cell it draws in (a scrambled order) */
static const uint32_t k_junk = 0x7fc00001u;   /* a NaN: a stride / offset slip that reads padding gives a visibly wrong picture */
enum { X_DRAW = 0, X_NZFI, X_REFUSED_STEP, X_UNBOUND };
typedef struct {
    st_t pv, pi;                /* the per-vertex stream (Location 0) and the second stream (Location 1) */
    bool pi_first;              /* the descriptor lists the second stream's attribute first (the decoder sorts by offset anyway) */
    bool indexed; uint32_t first;   /* non-indexed: first vertex */
    uint32_t ioff, bv;          /* indexed: byte offset into the index buffer, base vertex */
    uint32_t instances, base;
    bool bind_pi;               /* false: the guest never binds the second stream's buffer */
    int expect;
    const char *what;
} cfg_t;
static void layout_of(const cfg_t *c) {
    memset(&g_s.A, 0, sizeof g_s.A), memset(&g_s.L, 0, sizeof g_s.L);
    const sattr_t av = { 0, 29, c->pv.off, c->pv.slot }, ai = { 1, 29, c->pi.off, c->pi.slot };
    const slay_t lv = { c->pv.slot, c->pv.stride, c->pv.func, c->pv.rate }, li = { c->pi.slot, c->pi.stride, c->pi.func, c->pi.rate };
    g_s.na = 2, g_s.nl = 2;
    g_s.A[c->pi_first ? 1 : 0] = av, g_s.A[c->pi_first ? 0 : 1] = ai;
    g_s.L[c->pi_first ? 1 : 0] = lv, g_s.L[c->pi_first ? 0 : 1] = li;
    g_s.n_in = 2, g_s.in_off[0] = c->pv.off, g_s.in_buf[0] = c->pv.slot, g_s.in_off[1] = c->pi.off, g_s.in_buf[1] = c->pi.slot;
}
static void write_data(const cfg_t *c) {
    uint8_t buf[0x1000];
    assert(9u * c->pv.stride + c->pv.off + 8 <= sizeof buf && NELEM * c->pi.stride + c->pi.off + 8 <= sizeof buf);
    for (uint32_t i = 0; i < sizeof buf; i += 4) memcpy(buf + i, &k_junk, 4);
    for (uint32_t e = 0; e < 9; e++) { v2 v = ndc_of_px((v2){ TRI[e / 3u][e % 3u][0], TRI[e / 3u][e % 3u][1] }); memcpy(buf + e * c->pv.stride + c->pv.off, &v, 8); }   /* vertex e: corner e % 3 of triangle variant e / 3, in cell 0 */
    va_write(((uint64_t)VPN_VB << 14) + c->pv.vb_off, buf, 9u * c->pv.stride + c->pv.off + 8);
    for (uint32_t i = 0; i < sizeof buf; i += 4) memcpy(buf + i, &k_junk, 4);
    for (uint32_t e = 0; e < NELEM; e++) { v2 o = cell_origin_px(k_cellmap[e]); v2 v = { o.x / 8.0f, -o.y / 8.0f }; memcpy(buf + e * c->pi.stride + c->pi.off, &v, 8); }   /* element e: NDC offset of its cell */
    va_write(((uint64_t)VPN_CFG << 14) + c->pi.vb_off, buf, NELEM * c->pi.stride + c->pi.off + 8);
    uint16_t idx[32]; for (int i = 0; i < 32; i++) idx[i] = 0xfff0;   /* anything the draw must not read is far outside both buffers */
    if (c->indexed) idx[c->ioff / 2u] = 0, idx[c->ioff / 2u + 1u] = 1, idx[c->ioff / 2u + 2u] = 2;
    va_write((uint64_t)VPN_IB << 14, idx, sizeof idx);
}
static uint32_t eff_rate(const cfg_t *c) { return c->pi.func == 2 && c->pi.rate > 0 ? (uint32_t)c->pi.rate : 1u; }
static void model(const cfg_t *c, uint8_t *m) {
    memset(m, 0, RT_W * RT_H);
    const uint32_t rate = eff_rate(c);
    for (uint32_t n = 0; n < c->instances; n++) {
        v2 p[3];
        for (uint32_t k = 0; k < 3; k++) {
            const uint32_t e = c->indexed ? k + c->bv : c->first + k;   /* indices are 0, 1, 2 at the index offset */
            const uint32_t ie = c->base + n / rate; assert(ie < NELEM && e < 9u);
            v2 o = cell_origin_px(k_cellmap[ie]);
            p[k] = (v2){ TRI[e / 3u][e % 3u][0] + o.x, TRI[e / 3u][e % 3u][1] + o.y };
        }
        raster(m, p[0], p[1], p[2]);
    }
}
static lagfx_protocol_t *run_cfg(const cfg_t *c, uint8_t *img) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    layout_of(c); g_s.refused_decode = false;
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    put_buffer_object(REF_CFG, 0x240, 0x4000, VPN_CFG);
    g_res_cfg = 1;
    write_data(c);
    lagfx_a64_exec_set_pipeline_resolver(p, resolver_m, NULL);
    static const double blue[4] = { 0, 0, 1, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE);
    { uint8_t r[20]; p32(r, 0, c->pv.slot), p32(r, 4, 1), p32(r, 8, REF_VB), p64(r, 12, c->pv.vb_off); cb_cmd(125, r, 20); }
    if (c->bind_pi) { uint8_t r[20]; p32(r, 0, c->pi.slot), p32(r, 4, 1), p32(r, 8, REF_CFG), p64(r, 12, c->pi.vb_off); cb_cmd(125, r, 20); }
    if (c->indexed) { uint8_t r[20] = {0}; p16(r, 0, 3), p16(r, 2, 0), p32(r, 4, REF_IB), p16(r, 8, (uint16_t)c->ioff), p16(r, 10, 3), p16(r, 12, (uint16_t)c->instances), p16(r, 14, (uint16_t)c->bv), p16(r, 16, (uint16_t)c->base); cb_cmd(11, r, 20); }   /* 0x0b: prim, type, ref, index offset (bytes), count, instances, base vertex, base instance */
    else { uint8_t r[12] = {0}; p16(r, 0, (uint16_t)c->first), p16(r, 2, 3), p16(r, 4, (uint16_t)c->instances), p16(r, 6, (uint16_t)c->base), p16(r, 8, 3); cb_cmd(5, r, 12); }
    exec(p, 1, cb_finish(), true);
    assert(p->diag2.exec.run.submit_failed == 0);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, RT_W * RT_H * 4, NULL, NULL));
    return p;
}
static void done(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); free(p); g_res_cfg = 0; }
static uint32_t g_max_inst_div;

static void check(const cfg_t *c) {
    uint8_t img[RT_W * RT_H * 4], m[RT_W * RT_H];
    lagfx_protocol_t *p = run_cfg(c, img);
    if (c->expect == X_DRAW) {
        model(c, m);
        if (!(p->diag2.exec.run.draws == 1 && p->diag2.exec.run.draws_skipped == 0)) { fprintf(stderr, "config %u (%s): draws=%llu skipped=%llu decode_refused=%d rf_multi_stream=%llu\n", g_cfg, c->what, (unsigned long long)p->diag2.exec.run.draws, (unsigned long long)p->diag2.exec.run.draws_skipped, (int)g_s.refused_decode, (unsigned long long)p->diag2.exec.pipe.rf_multi_stream); assert(!"draw not recorded"); }
        compare(img, m, c->what);
    } else {   /* refused: nothing drawn, the target keeps its clear colour, and the refusal is counted under its own name */
        if (p->diag2.exec.run.draws != 0) { fprintf(stderr, "(%s): expected a refused draw, draws=%llu\n", c->what, (unsigned long long)p->diag2.exec.run.draws); assert(!"draw not refused"); }
        for (uint32_t k = 0; k < RT_W * RT_H; k++) assert(px(img, k % RT_W, k / RT_W) == BLUE);
        if (c->expect == X_NZFI) assert(p->diag2.exec.run.vtx_step_base_instance_skipped == 1);
#ifdef MIXED_NEW_API
        if (c->expect == X_REFUSED_STEP) { assert(p->diag2.exec.run.vtx_step_unsupported_pipes == 1 && p->diag2.exec.run.vtx_step_unsupported_draws == 1); assert(p->diag2.exec.run.draws_skipped == 1); }
        else assert(p->diag2.exec.run.vtx_step_unsupported_pipes == 0 && p->diag2.exec.run.vtx_step_unsupported_draws == 0);
#endif
        if (c->expect == X_UNBOUND) assert(p->diag2.exec.run.no_vertex_buf == 1 && p->diag2.exec.run.draws_skipped == 1);
        g_cfg++;
    }
    done(p);
}

static void test_mixed_supported(void) {
    /* st_t = { attr offset, stride, slot, step func (-1 = default), step rate (-1 = default), buffer offset } */
#define PV(o, s, sl, vo) { o, s, sl, -1, -1, vo }
#define PI(o, s, sl, rate, vo) { o, s, sl, 2, rate, vo }
    static const cfg_t L[] = {
        { .pv = PV(0, 8, 0, 0),  .pi = PI(0, 8, 1, -1, 0),   .instances = 4, .what = "per-vertex slot 0 + per-instance slot 1, rate 1, strides 8 / 8, 4 instances" },
        { .pv = PV(8, 24, 0, 0), .pi = PI(4, 16, 1, -1, 0),  .instances = 5, .what = "strides 24 (attribute @8) / 16 (attribute @4), rate 1" },
        { .pv = PV(8, 24, 0, 0), .pi = PI(4, 16, 1, 2, 0),   .instances = 5, .what = "step rate 2, 5 instances, strides 24 / 16", .expect = X_DRAW },
        { .pv = PV(0, 16, 0, 16), .pi = PI(8, 24, 1, 3, 8),  .first = 3, .instances = 6, .what = "step rate 3, first vertex 3, buffer offsets 16 / 8, strides 16 / 24" },
        { .pv = PV(0, 8, 0, 0),  .pi = PI(0, 8, 1, -1, 0),   .instances = 3, .base = 6, .what = "rate 1, base instance 6" },
        { .pv = PV(0, 8, 0, 0),  .pi = PI(0, 8, 1, 2, 0),    .instances = 4, .base = 3, .expect = X_NZFI, .what = "rate 2 with base instance 3 (needs supportsNonZeroFirstInstance)" },
        { .pv = PV(0, 8, 5, 0),  .pi = PI(0, 8, 2, -1, 0),   .instances = 3, .first = 3, .what = "slots 5 (per-vertex) and 2 (per-instance), first vertex 3" },
        { .pv = PV(8, 24, 3, 4), .pi = PI(0, 8, 0, -1, 0),   .instances = 4, .pi_first = true, .what = "per-instance stream has the smaller attribute offset: it is Vulkan binding 0; slots 3 / 0" },
        { .pv = PV(0, 16, 0, 0), .pi = PI(0, 8, 3, 2, 12),   .instances = 4, .pi_first = true, .what = "both attributes @0 (listed second stream first), step rate 2, slots 0 / 3" },
        { .pv = PV(8, 16, 0, 0), .pi = PI(0, 8, 1, -1, 0),   .indexed = true, .ioff = 8, .bv = 3, .instances = 3, .what = "indexed: index offset 8 bytes, base vertex 3, rate 1" },
        { .pv = PV(0, 8, 0, 0),  .pi = PI(4, 24, 1, 2, 0),   .indexed = true, .ioff = 6, .bv = 6, .instances = 4, .what = "indexed: index offset 6 bytes, base vertex 6, step rate 2" },
        { .pv = PV(8, 24, 0, 0), .pi = PI(0, 8, 1, -1, 0),   .indexed = true, .ioff = 0, .bv = 0, .instances = 3, .base = 5, .what = "indexed: base instance 5, rate 1" },
        { .pv = PV(0, 8, 0, 0),  .pi = PI(0, 8, 1, 3, 0),    .indexed = true, .ioff = 2, .bv = 3, .instances = 6, .base = 0, .what = "indexed: index offset 2, base vertex 3, step rate 3, 6 instances" },
    };
    uint32_t n_refused = 0;
    for (uint32_t i = 0; i < sizeof L / sizeof *L; i++) {
        cfg_t c = L[i]; c.bind_pi = true;
        if (eff_rate(&c) > 1u && !g_max_inst_div) { c.expect = X_REFUSED_STEP; n_refused++; }   /* no divisor extension on the device: only rate 1 exists */
        else if (eff_rate(&c) > 1u && c.base && !g_dev->vk->vtx_divisor_nzfi) c.expect = X_NZFI, n_refused++;   /* a divisor with firstInstance != 0 needs supportsNonZeroFirstInstance (lavapipe: 0) */
        else c.expect = X_DRAW;
        check(&c);
    }
    fprintf(stderr, "mixed layouts: %u of %zu configurations refused (step rate > 1: no divisor on the device, or with a base instance and no supportsNonZeroFirstInstance)\n", n_refused, sizeof L / sizeof *L);
    puts("PASS: per-vertex + per-instance layouts in two buffers (slots, strides, attribute offsets, step rates, base instance, first vertex, indexed with index offset + base vertex) match the CPU model on lavapipe");
}

static void test_mixed_refused(void) {
    /* what Vulkan cannot express stays an explicit refusal with its own counter; a stream the guest did not bind is not drawn with fewer streams */
    static const cfg_t L[] = {
        { .pv = PV(0, 8, 0, 0), .pi = { 0, 8, 1, 0, -1, 0 },  .instances = 2, .expect = X_REFUSED_STEP, .what = "second stream constant" },
        { .pv = PV(0, 8, 0, 0), .pi = { 0, 8, 1, 4, -1, 0 },  .instances = 2, .expect = X_REFUSED_STEP, .what = "second stream perPatchControlPoint" },
        { .pv = { 0, 8, 0, 3, -1, 0 }, .pi = PI(0, 8, 1, -1, 0), .instances = 2, .expect = X_REFUSED_STEP, .what = "first stream perPatch" },
        { .pv = PV(0, 8, 0, 0), .pi = { 0, 8, 1, 1, 3, 0 },   .instances = 2, .expect = X_REFUSED_STEP, .what = "second stream perVertex with step rate 3" },
        { .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 0, 0),      .instances = 2, .expect = X_REFUSED_STEP, .what = "second stream perInstance with step rate 0" },
        { .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, -1, 0),     .instances = 2, .expect = X_UNBOUND, .what = "the guest does not bind the second stream's buffer" },
    };
    for (uint32_t i = 0; i < sizeof L / sizeof *L; i++) { cfg_t c = L[i]; c.bind_pi = c.expect != X_UNBOUND; check(&c); }
    puts("PASS: constant / patch / perVertex-with-rate / rate 0 streams and an unbound stream are refused (no draw), counted, never read per vertex");
}

#ifdef MIXED_NEW_API
static void test_stream_limit(void) {
    /* attributes on LAGFX_VTX_MAX_BINDINGS buffers decode to that many streams; one more buffer is refused (the caller counts rf_multi_stream), the streams are never merged */
    uint8_t blob[512]; lagfx_a64_pdesc_t pd; lagfx_pipeline_desc_t d;
    sattr_t A[5]; slay_t L[5];
    for (uint32_t i = 0; i < 5; i++) A[i] = (sattr_t){ i, 29, 8u * i, 2u * i + 1u }, L[i] = (slay_t){ 2u * i + 1u, 16u + 8u * i, i == 2 ? 2 : -1, i == 2 ? 2 : -1 };
    for (uint32_t nb = 1; nb <= 5; nb++) {
        const uint32_t n = build_blob(blob, sizeof blob, A, nb, L, nb);
        assert(lagfx_a64_pdesc_decode(blob, n, NULL, NULL, &pd) && pd.nattrs == nb && pd.nstreams == nb);
        memset(&d, 0, sizeof d);
        uint32_t vbi = 99;
        const bool ok = lagfx_a64_pdesc_to_vertex_desc(&pd, &d, &vbi);
        if (nb <= LAGFX_VTX_MAX_BINDINGS) {
            assert(ok && vbi == 1u && d.vtx_stride == 16u && d.n_pso_attrs == nb);
            assert(d.vtx_nbind == (nb >= 2 ? nb : 0));
            if (nb >= 3) assert(d.vtx_b_slot[2] == 5u && d.vtx_b_stride[2] == 32u && d.vtx_b_step_func_plus1[2] == 3u && d.vtx_b_step_rate_plus1[2] == 3u && d.vtx_b_slot[0] == 1u && d.vtx_b_step_func_plus1[0] == 0u);
        } else assert(!ok && d.vtx_nbind == 0 && d.n_pso_attrs == 0);   /* nothing is written for a refused layout */
    }
    puts("PASS: 1..4 vertex buffers decode to as many streams (slots, strides, steps per stream), a fifth is refused untouched");
}

static void test_identity(void) {
    /* more than one stream is part of the descriptor identity (slot, stride, step per stream); a single-stream descriptor hashes exactly as before even when the multi-stream arrays hold other bytes */
    lagfx_pipeline_desc_t a; memset(&a, 0, sizeof a);
    a.n_vtx_inputs = 2, a.vtx_in_comp[0] = a.vtx_in_comp[1] = 2, a.vtx_stride = 8;
    const uint64_t h0 = lagfx_pipeline_desc_hash(&a);
    lagfx_pipeline_desc_t j = a; j.vtx_b_slot[1] = 7, j.vtx_b_stride[1] = 99, j.vtx_b_step_func_plus1[1] = 3; assert(lagfx_pipeline_desc_hash(&j) == h0);   /* vtx_nbind 0: ignored */
    lagfx_pipeline_desc_t b = a; b.vtx_nbind = 2, b.vtx_b_slot[1] = 1, b.vtx_b_stride[0] = 8, b.vtx_b_stride[1] = 8; const uint64_t hb = lagfx_pipeline_desc_hash(&b); assert(hb != h0);
    lagfx_pipeline_desc_t c = b; c.vtx_b_slot[1] = 2;               assert(lagfx_pipeline_desc_hash(&c) != hb);
    c = b; c.vtx_b_stride[1] = 16;                                  assert(lagfx_pipeline_desc_hash(&c) != hb);
    c = b; c.vtx_b_step_func_plus1[1] = 3;                          assert(lagfx_pipeline_desc_hash(&c) != hb);
    c = b; c.vtx_b_step_func_plus1[1] = 3; c.vtx_b_step_rate_plus1[1] = 3; lagfx_pipeline_desc_t e = c; e.vtx_b_step_rate_plus1[1] = 4; assert(lagfx_pipeline_desc_hash(&e) != lagfx_pipeline_desc_hash(&c));
    /* the single-stream entry point refuses a several-stream descriptor instead of returning binding 0 alone */
    VkVertexInputBindingDescription vb; VkVertexInputAttributeDescription va[8]; uint32_t n = 0, bad = 0; int why = 0;
    assert(!lagfx_pipeline_vertex_input_ex(&b, &vb, va, &n, &bad, &why) && why == LAGFX_VIN_MULTI_BINDING);
    puts("PASS: several vertex streams are part of the descriptor identity; a single stream keeps its hash; the single-binding entry point refuses several");
}


static void test_capture_replay(void) {
    /* a draw of a layout with two vertex buffers, executed with capture on, loaded and replayed through the pipeline repro: both streams (step function / rate / stride / slot and the second buffer) are in the capture
     * and the replay draws what the executor drew (mirrored: the repro uses a positive-height viewport) and what the CPU model says */
    static const cfg_t L[] = {
        { .pv = PV(0, 8, 0, 0),   .pi = PI(0, 8, 1, 2, 0),    .instances = 4, .what = "rate 2, strides 8 / 8" },
        { .pv = PV(8, 24, 0, 16), .pi = PI(4, 16, 3, -1, 8),  .instances = 10, .first = 3, .what = "rate 1, 10 instances (more elements than vertices), first vertex 3, buffer offsets 16 / 8, slots 0 / 3" },
        { .pv = PV(0, 16, 2, 0),  .pi = PI(8, 24, 1, 3, 12),  .pi_first = true, .indexed = true, .ioff = 6, .bv = 3, .instances = 7, .what = "indexed (offset 6, base vertex 3), rate 3, 7 instances" },
        { .pv = PV(0, 8, 0, 0),   .pi = PI(0, 8, 1, -1, 0),   .instances = 3, .base = 6, .what = "rate 1, base instance 6" },
    };
    uint32_t nrep = 0;
    for (uint32_t i = 0; i < sizeof L / sizeof *L; i++) {
        cfg_t c = L[i]; c.bind_pi = true; c.expect = X_DRAW;
        if (eff_rate(&c) > 1u && !g_max_inst_div) continue;
        if (eff_rate(&c) > 1u && c.base && !g_dev->vk->vtx_divisor_nzfi) continue;
        uint8_t img[RT_W * RT_H * 4], m[RT_W * RT_H], rimg[RT_W * RT_H * 4], rflip[RT_W * RT_H * 4];
        cap_fresh_dir(); cap_on();
        model(&c, m);
        lagfx_protocol_t *p = run_cfg(&c, img);
        assert(p->diag2.exec.run.draws == 1 && p->diag2.exec.pipe.cap_draws == 1 && p->diag2.exec.pipe.cap_failed == 0);
        compare(img, m, c.what);
        lagfx_a64_pipeline_src_t src; assert(resolver_m(NULL, p, NULL, 0, NULL, &src));
        const lagfx_pipeline_desc_t desc = src.desc;
        assert(desc.vtx_nbind == 2);
        const char *err = NULL; lagfx_cap_t *cap = lagfx_cap_load(g_capdir, &err);
        assert(cap && cap->ndraws == 1);
        const lagfx_cap_draw_t *cd = &cap->draws[0];
        const uint32_t sp = c.pi.off < c.pv.off || (c.pi.off == c.pv.off && c.pi_first) ? 0u : 1u;   /* index of the per-instance stream = its Vulkan binding (the decoder sorts by attribute offset, stable) */
        assert(cd->has_vtx_step && cd->n_stream == 2 && cd->has_vtx_attr_slot);
        assert(cd->stream[sp].slot == c.pi.slot && cd->stream[sp].stride == c.pi.stride && cd->stream[sp].step_func == 2u && cd->stream[sp].step_rate == eff_rate(&c));
        assert(cd->stream[1u - sp].slot == c.pv.slot && cd->stream[1u - sp].stride == c.pv.stride && cd->stream[1u - sp].step_func == 1u && cd->stream[1u - sp].step_rate == 1u);
        assert(cd->vtx_buf_slot == cd->stream[0].slot);
        bool vbind = false; for (uint32_t q = 0; q < cd->nbind; q++) { const lagfx_cap_bind_t *bd = &cap->binds[cd->first_bind + q]; if (!strcmp(bd->kind, "vertex")) { vbind = true; assert(bd->binding == 1u && bd->idx == cd->stream[1].slot && bd->buf); } }
        assert(vbind);   /* the second stream's buffer is in the capture */
        lagfx_cap_free(cap);
        cap_off();
        done(p);
        static lagfx_bundle_t b;
        bundle_from_desc(g_dev->vk, &b, &desc, k_vs_mixed_spv, sizeof k_vs_mixed_spv, k_fs_spv, sizeof k_fs_spv, REF_PIPE);
        char why[300] = "";
        if (!replay_capture(g_dev->vk, &b, g_capdir, rimg, why, sizeof why)) { fprintf(stderr, "replay of '%s' failed: %s\n", c.what, why); assert(!"replay"); }
        flip_rows(rimg, rflip);
        compare(rflip, m, c.what);
        for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) if (m[y * RT_W + x] != 2) assert(px(rflip, x, y) == px(img, x, y));
        {   /* a bundle of a single-stream pipeline against this capture is refused, and so is a capture whose second stream line is gone */
            lagfx_bundle_t b1 = b; b1.desc.vtx_nbind = 0; uint8_t t[RT_W * RT_H * 4];
            assert(!replay_capture(g_dev->vk, &b1, g_capdir, t, why, sizeof why) && strstr(why, "not the bundle pipeline's"));
            char od[] = "/tmp/lagfx-capold-XXXXXX"; assert(mkdtemp(od));
            static const char *const k_new[] = { "vtx_step=", "vtx_nstream=", "vtx_stream=", "vtx_attr_slot=" };
            cap_lines_filtered(g_capdir, od, k_new, 4), cap_copy_blobs(g_capdir, od);
            lagfx_cap_t *oc = lagfx_cap_load(od, &err); assert(oc && !oc->draws[0].has_vtx_step); lagfx_cap_free(oc);
            assert(replay_capture(g_dev->vk, &b, od, t, why, sizeof why));   /* an older writer's file (step unknown) with a two-stream bundle: the streams come from its kind=vertex bind line */
            flip_rows(t, rflip); uint8_t f2[RT_W * RT_H * 4]; flip_rows(rimg, f2); assert(!memcmp(rflip, f2, sizeof f2));
        }
        free(b.vs_spv), free(b.fs_spv);
        nrep++;
    }
    fprintf(stderr, "capture/replay of two-stream layouts: %u draws replayed\n", nrep);
    assert(nrep >= 2);
    puts("PASS: capture -> replay of per-vertex + per-instance layouts in two buffers: both streams captured and replayed, replay == direct execution == CPU model, a single-stream bundle is refused");
}
#endif /* MIXED_NEW_API */

#ifndef MIXED_NO_MAIN   /* arm64-fetch-split-unit.c reuses the helpers above with its own main */
int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    g_max_inst_div = g_dev->vk->vtx_divisor_max;
    fprintf(stderr, "device: instance-rate divisor max=%u supportsNonZeroFirstInstance=%d\n", (unsigned)g_dev->vk->vtx_divisor_max, (int)g_dev->vk->vtx_divisor_nzfi);
    test_mixed_supported();
    assert(g_ndistinct >= (g_max_inst_div ? 6u : 4u));
    test_mixed_refused();
#ifdef MIXED_NEW_API
    test_stream_limit();
    test_identity();
    test_capture_replay();
#endif
    printf("%u distinct expected pictures over %u configurations\n", g_ndistinct, g_cfg);
    lagfx_device_free(g_dev); free(g_mem);
    return 0;
}
#endif /* MIXED_NO_MAIN */
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
