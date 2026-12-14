/* ARM64 render exec on lavapipe (LAGFX_ARM64_EXEC=1): vertex step function / step rate / stride / instancing of the vertex layout, against a CPU model that is computed independently of the
 * executor. Every configuration is rasterised twice, by the Vulkan device through the executor and by a small CPU triangle model (pixel centres, edge distances; pixels within 0.03 px of an
 * edge are not compared), and the whole 16 x 16 image must match. The vertex layout reaches the executor the way the real resolver delivers it: a SERIALIZED MTLVertexDescriptor blob
 * (grammar of arm64_pipeline.c: attribute section, layout section; a property equal to its default is not serialized) -> lagfx_a64_pdesc_decode -> pipeline desc -> pipeline build.
 *
 * Wire facts the model relies on (see docs/field-audit-vertex-step.md for the source of each):
 *   layout entry: tag 0 buffer index, tag 1 step function, tag 2 step rate, tag 3 stride; step function = MTLVertexStepFunction (0 constant, 1 perVertex [default, not serialized],
 *   2 perInstance, 3 perPatch, 4 perPatchControlPoint); step rate default 1 (not serialized).
 * Metal semantics assumed by the model (NOT verified on Apple hardware, INFER): a perVertex stream is fetched at (first vertex + n); a perInstance stream at element
 * (base instance + instance / stepRate) of the instance numbered `instance` from 0; +y up in NDC, framebuffer y down.
 * Cases: per-vertex streams (stride larger than the attribute, attribute at an offset, vertex buffer at an offset, other buffer slots), several instances, base instance, first vertex; per-instance
 * streams with step rate 1..4 (rate > 1 needs the instance-rate divisor; with a base instance also supportsNonZeroFirstInstance: refused and counted otherwise); constant / patch / odd rates refused;
 * a guest stride (tag 165) that differs from the layout stride; the cache key; capture -> replay of such a draw (arm64-capture-replay-helper.h). ONE stream only here: a mixed per-vertex + per-instance layout is arm64-vertex-mixed-unit.c.
 * SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "arm64-vertex-step-shaders.h"
#include "protocol/arm64_pipeline.h"
#include "vulkan/pipeline_bundle.h"
#include "arm64-capture-replay-helper.h"
static float len2f(float x, float y) { float s = x * x + y * y, r = s > 1.f ? s : 1.f; for (int i = 0; i < 30; i++) r = 0.5f * (r + s / r); return r; }   /* no libm */
static float absf(float v) { return v < 0 ? -v : v; }
#define BLUE 0xff0000ffu

static void p16(uint8_t *b, uint32_t o, uint16_t v) { memcpy(b + o, &v, 2); }
static void p32(uint8_t *b, uint32_t o, uint32_t v) { memcpy(b + o, &v, 4); }
static void p64(uint8_t *b, uint32_t o, uint64_t v) { memcpy(b + o, &v, 8); }

typedef struct { float x, y; } v2;

/* ---- the serialized MTLVertexDescriptor of one attribute (Float2 = format 29, location 0) on one buffer ---- */
typedef struct {
    uint32_t attr_off;      /* byte offset of the attribute in the vertex (0: tag 2 is not serialized) */
    uint32_t buf;           /* Metal buffer index (0: tag 3 of the attribute / tag 0 of the layout not serialized) */
    uint32_t stride;        /* layout stride (tag 3) */
    int step_func;          /* layout tag 1; -1 = default (perVertex), not serialized */
    int64_t step_rate;      /* layout tag 2; -1 = default (1), not serialized */
} vdesc_t;
static uint32_t put_field(uint8_t *b, uint32_t o, uint8_t tag, uint32_t v) { b[o] = tag, b[o + 1] = 4; memcpy(b + o + 2, &v, 4); return o + 6; }
static uint32_t build_blob(uint8_t *b, const vdesc_t *d) {
    memset(b, 0, 256);
    uint32_t o = 16;
    b[o++] = 1; o = put_field(b, o, 3, 7);                          /* body entry: tag 3 = offset of the vertex descriptor root from the header end (7 = right behind this entry) */
    const uint32_t root = o;
    uint8_t attr[64], lay[64]; uint32_t na = 0, nl = 0;
    { uint32_t nf = 2u + (d->attr_off ? 1u : 0u) + (d->buf ? 1u : 0u); attr[na++] = (uint8_t)nf;
      na = put_field(attr, na, 0, 0); na = put_field(attr, na, 1, 29);
      if (d->attr_off) na = put_field(attr, na, 2, d->attr_off);
      if (d->buf) na = put_field(attr, na, 3, d->buf); }
    { uint32_t nf = 1u + (d->buf ? 1u : 0u) + (d->step_func >= 0 ? 1u : 0u) + (d->step_rate >= 0 ? 1u : 0u); lay[nl++] = (uint8_t)nf;
      if (d->buf) nl = put_field(lay, nl, 0, d->buf);
      if (d->step_func >= 0) nl = put_field(lay, nl, 1, (uint32_t)d->step_func);
      if (d->step_rate >= 0) nl = put_field(lay, nl, 2, (uint32_t)d->step_rate);
      nl = put_field(lay, nl, 3, d->stride); }
    const uint32_t root_sz = 1u + 12u, asec = root_sz, asec_sz = 8u + na, lsec = asec + asec_sz;
    b[o++] = 2; o = put_field(b, o, 0, asec); o = put_field(b, o, 1, lsec);
    p32(b, o, 1), p32(b, o + 4, 8), o += 8; memcpy(b + o, attr, na), o += na;       /* attribute section: n = 1, rel[0] = 8, entry */
    p32(b, o, 1), p32(b, o + 4, 8), o += 8; memcpy(b + o, lay, nl), o += nl;        /* layout section */
    (void)root;
    p32(b, 0, 0xe), p32(b, 4, o), p32(b, 12, o - 16);                                /* header: tag, size, ref, length of the body */
    return o;
}

/* ---- the pipeline: shader A = per-attribute position + cell from InstanceIndex, shader B = corner from VertexIndex + per-attribute cell offset ---- */
static struct { int shader; vdesc_t vd; VkShaderModule m[4]; } g_s;
static VkShaderModule mod(struct lagfx_vk_state *vk, int slot, const uint32_t *code, size_t bytes) {
    if (!g_s.m[slot]) {
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code };
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_s.m[slot]) == VK_SUCCESS);
    }
    return g_s.m[slot];
}
static bool resolver_s(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)ref; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    uint8_t blob[256]; lagfx_a64_pdesc_t pd;
    const uint32_t n = build_blob(blob, &g_s.vd);
    assert(lagfx_a64_pdesc_decode(blob, n, NULL, NULL, &pd) && pd.nattrs == 1 && pd.attrs[0].fmt == 29 && pd.attrs[0].off == g_s.vd.attr_off && pd.attrs[0].bufidx == g_s.vd.buf && pd.stride == g_s.vd.stride
           && pd.step_func == (g_s.vd.step_func >= 0 ? (uint32_t)g_s.vd.step_func : 1u) && pd.step_rate == (g_s.vd.step_rate >= 0 ? (uint32_t)g_s.vd.step_rate : 1u));   /* tags 1 / 2 parsed, defaults when absent */
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_s.shader == 0 ? mod(vk, 0, k_vs_step_a_spv, sizeof k_vs_step_a_spv) : mod(vk, 1, k_vs_step_b_spv, sizeof k_vs_step_b_spv);
    out->desc.fragment_shader = mod(vk, 2, k_fs_spv, sizeof k_fs_spv);
    out->desc.layout = vk->empty_layout;
    if (g_s.shader == 0) out->desc.vertex_spv = k_vs_step_a_spv, out->desc.vertex_spv_bytes = sizeof k_vs_step_a_spv; else out->desc.vertex_spv = k_vs_step_b_spv, out->desc.vertex_spv_bytes = sizeof k_vs_step_b_spv;   /* captured with the draw (replay matches by SPIR-V) */
    out->desc.fragment_spv = k_fs_spv, out->desc.fragment_spv_bytes = sizeof k_fs_spv;
    /* the same fields arm64_pipeline.c fills from the decoded descriptor (the shared helper) */
    out->desc.n_vtx_inputs = 1, out->desc.vtx_in_loc[0] = 0, out->desc.vtx_in_comp[0] = 2;
    out->desc.pso_attrs_serialized = 1;
    assert(lagfx_a64_pdesc_to_vertex_desc(&pd, &out->desc, &out->vertex_buffer_index));
    out->desc.vtx_divisor_max = vk->vtx_divisor_max;
    return true;
}

/* ---- the CPU model ---- */
/* triangle variants (pixel corners inside a 4 x 4 cell; pixel centres stay off every edge of their own triangle) */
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
typedef struct {
    int shader;                 /* 0 = A: per-vertex positions, cell from InstanceIndex;  1 = B: per-instance cell offsets */
    vdesc_t vd;
    uint32_t vb_off;            /* byte offset of the buffer binding */
    uint32_t first;             /* first vertex */
    uint32_t instances, base;   /* instance count, base instance */
    uint32_t slot;              /* buffer slot the vertex buffer is bound to */
    uint64_t guest_stride;      /* != 0: bound with tag 165 (setVertexBuffers with the guest's own attribute stride) instead of tag 125 */
    const char *what;
} cfg_t;
static const uint32_t k_junk = 0x7fc00001u;   /* a NaN: a stride / offset slip that reads padding gives a visibly wrong picture */
static void write_vb(const cfg_t *c) {
    uint8_t buf[0x1000]; const uint32_t stride = c->vd.stride, nel = c->shader == 0 ? 9u : NELEM;
    assert(nel * stride + c->vd.attr_off + 8 <= sizeof buf);
    for (uint32_t i = 0; i < sizeof buf; i += 4) memcpy(buf + i, &k_junk, 4);
    for (uint32_t e = 0; e < nel; e++) {
        v2 v;
        if (c->shader == 0) v = ndc_of_px((v2){ TRI[e / 3u][e % 3u][0], TRI[e / 3u][e % 3u][1] });   /* vertex e: corner e % 3 of triangle variant e / 3, in cell 0 */
        else { v2 o = cell_origin_px(k_cellmap[e]); v = (v2){ o.x / 8.0f, -o.y / 8.0f }; }          /* element e: NDC offset of its cell */
        memcpy(buf + e * stride + c->vd.attr_off, &v, 8);
    }
    va_write(((uint64_t)VPN_VB << 14) + c->vb_off, buf, nel * stride + c->vd.attr_off + 8);
}
static void model(const cfg_t *c, uint8_t *m) {
    memset(m, 0, RT_W * RT_H);
    const uint32_t rate = c->vd.step_rate > 0 && c->vd.step_func == 2 ? (uint32_t)c->vd.step_rate : 1u;
    for (uint32_t n = 0; n < c->instances; n++) {
        v2 p[3];
        for (uint32_t k = 0; k < 3; k++) {
            if (c->shader == 0) {   /* per-vertex stream: vertex first + k; the cell is the InstanceIndex (= base + n) */
                uint32_t e = c->first + k, I = c->base + n; v2 o = cell_origin_px((I & 3u) | (((I >> 2) & 3u) << 2));
                p[k] = (v2){ TRI[e / 3u][e % 3u][0] + o.x, TRI[e / 3u][e % 3u][1] + o.y };
            } else {                // per-instance stream: element base + n / rate; the corners are fixed (triangle variant 0)
                uint32_t e = c->base + n / rate; assert(e < NELEM); v2 o = cell_origin_px(k_cellmap[e]);
                p[k] = (v2){ TRI[0][k][0] + o.x, TRI[0][k][1] + o.y };
            }
        }
        raster(m, p[0], p[1], p[2]);
    }
}
static lagfx_protocol_t *run_cfg(const cfg_t *c, uint8_t *img) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    g_s.shader = c->shader, g_s.vd = c->vd;
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    write_vb(c);
    lagfx_a64_exec_set_pipeline_resolver(p, resolver_s, NULL);
    static const double blue[4] = { 0, 0, 1, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE);
    if (c->guest_stride) { uint8_t r[28]; p32(r, 0, c->slot), p32(r, 4, 1), p32(r, 8, REF_VB), p64(r, 12, c->vb_off), p64(r, 20, c->guest_stride); cb_cmd(165, r, 28); }
    else { uint8_t r[20]; p32(r, 0, c->slot), p32(r, 4, 1), p32(r, 8, REF_VB), p64(r, 12, c->vb_off); cb_cmd(125, r, 20); }
    { uint8_t r[12] = {0}; p16(r, 0, (uint16_t)c->first), p16(r, 2, 3), p16(r, 4, (uint16_t)c->instances), p16(r, 6, (uint16_t)c->base), p16(r, 8, 3); cb_cmd(5, r, 12); }   /* 0x05: start, count 3, instances, base instance, triangles */
    exec(p, 1, cb_finish(), true);
    assert(p->diag2.exec.run.submit_failed == 0);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, RT_W * RT_H * 4, NULL, NULL));
    return p;
}
static void done(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); free(p); }
static void check(const cfg_t *c) {
    uint8_t img[RT_W * RT_H * 4], m[RT_W * RT_H];
    model(c, m);
    lagfx_protocol_t *p = run_cfg(c, img);
    if (!(p->diag2.exec.run.draws == 1 && p->diag2.exec.run.draws_skipped == 0)) { fprintf(stderr, "config %u (%s): draws=%llu skipped=%llu\n", g_cfg, c->what, (unsigned long long)p->diag2.exec.run.draws, (unsigned long long)p->diag2.exec.run.draws_skipped); assert(!"draw not recorded"); }
    compare(img, m, c->what);
    done(p);
}

static void test_guest_stride(void) {
    /* Tag 165 carries a stride of the guest's own. The device answer does NOT advertise supportsDynamicAttributeStride, so a real guest does not send it (docs/agx-tag-correspondence.md); this pins what the
     * executor does if it arrives anyway: the layout's stride builds the pipeline and fetches the data (the buffer is laid out with it), the guest stride is only compared and counted. */
    cfg_t c = { .shader = 0, .vd = { .attr_off = 8, .buf = 0, .stride = 24, .step_func = -1, .step_rate = -1 }, .vb_off = 0, .instances = 2, .base = 1, .slot = 0, .guest_stride = 40, .what = "tag 165 stride 40, layout stride 24" };
    uint8_t img[RT_W * RT_H * 4], m[RT_W * RT_H];
    model(&c, m);
    lagfx_protocol_t *p = run_cfg(&c, img);
    assert(p->diag2.exec.run.draws == 1 && p->diag2.exec.run.vbs_draws_diff == 1 && p->diag2.exec.run.vbs_draws_equal == 0);
    compare(img, m, c.what);
    done(p);
    c.guest_stride = 24; c.what = "tag 165 stride 24 = layout stride";
    p = run_cfg(&c, img);
    assert(p->diag2.exec.run.draws == 1 && p->diag2.exec.run.vbs_draws_equal == 1 && p->diag2.exec.run.vbs_draws_diff == 0);
    compare(img, m, c.what);
    done(p);
    puts("PASS: a tag 165 stride that differs from the layout stride is counted; the layout stride is used (dynamic stride is not supported, not advertised)");
}
static void test_per_vertex(void) {
    /* per-vertex stream (the default layout: no step function / rate serialized), position at an offset, stride larger than the attribute, instances and base instance through InstanceIndex */
    static const struct { uint32_t off, stride, vb_off, first, inst, base, buf; const char *w; } L[] = {
        { 0, 8, 0, 0, 1, 0, 0, "tight 8" },                       { 8, 24, 0, 0, 1, 0, 0, "stride 24, attribute @8" },
        { 0, 16, 4, 3, 1, 0, 0, "stride 16 > attribute 8, vb offset 4, first vertex 3" },  { 4, 40, 12, 0, 1, 0, 0, "stride 40, attribute @4" },
        { 8, 24, 0, 0, 3, 0, 0, "3 instances" },                  { 8, 24, 0, 3, 4, 0, 0, "4 instances, first vertex 3" },
        { 0, 16, 0, 0, 2, 5, 0, "2 instances, base instance 5" }, { 8, 32, 8, 6, 3, 9, 0, "3 instances, base instance 9, first vertex 6, stride 32" },
        { 8, 24, 0, 0, 2, 0, 3, "buffer slot 3" },                { 0, 16, 16, 3, 2, 2, 1, "buffer slot 1, vb offset 16, base 2" },
    };
    for (uint32_t i = 0; i < sizeof L / sizeof *L; i++) {
        cfg_t c = { .shader = 0, .vd = { .attr_off = L[i].off, .buf = L[i].buf, .stride = L[i].stride, .step_func = -1, .step_rate = -1 }, .vb_off = L[i].vb_off, .first = L[i].first,
                    .instances = L[i].inst, .base = L[i].base, .slot = L[i].buf, .what = L[i].w };
        check(&c);
    }
    puts("PASS: per-vertex streams (stride larger than the attribute, attribute offset, vertex buffer offset, buffer slots, first vertex, instances, base instance) match the CPU model on lavapipe");
}

//STEP-B-BEGIN
static uint32_t g_max_inst_div;   /* the device's instance-rate divisor maximum (0 = the feature is not enabled) */
static void expect_refused(const cfg_t *c, bool base_instance_counter) {   /* nothing drawn: the target keeps its clear colour */
    uint8_t img[RT_W * RT_H * 4];
    lagfx_protocol_t *p = run_cfg(c, img);
    if (p->diag2.exec.run.draws != 0 || (base_instance_counter && p->diag2.exec.run.vtx_step_base_instance_skipped != 1)) { fprintf(stderr, "(%s): expected a refused draw\n", c->what); assert(!"draw not refused"); }
    for (uint32_t k = 0; k < RT_W * RT_H; k++) assert(px(img, k % RT_W, k / RT_W) == BLUE);
    done(p);
}

static void test_per_instance(void) {
    /* the whole stream per instance (step function 2): element = base instance + instance / step rate. Rate 1 is serialized as an explicit tag 1 with the default rate omitted. */
    static const struct { uint32_t off, stride, vb_off, inst, base, buf; int64_t rate; const char *w; } L[] = {
        { 0, 8, 0, 1, 0, 0, -1, "per-instance rate 1 (default rate), 1 instance" },
        { 0, 8, 0, 4, 0, 0, -1, "per-instance rate 1, 4 instances" },
        { 8, 24, 0, 5, 0, 0, 1, "per-instance rate 1 (explicit), stride 24 attribute @8, 5 instances" },
        { 0, 16, 8, 3, 6, 0, -1, "per-instance rate 1, base instance 6, vb offset 8" },
        { 0, 8, 0, 4, 0, 0, 2, "per-instance rate 2, 4 instances" },
        { 8, 24, 0, 5, 0, 0, 2, "per-instance rate 2, 5 instances, stride 24" },
        { 0, 16, 4, 6, 3, 0, 3, "per-instance rate 3, 6 instances, base instance 3" },
        { 8, 32, 0, 8, 2, 1, 4, "per-instance rate 4, 8 instances, base instance 2, stride 32, buffer slot 1" },
        { 0, 8, 0, 2, 5, 3, 2, "per-instance rate 2, 2 instances, base instance 5, buffer slot 3" },
    };
    uint32_t n_refused = 0;
    for (uint32_t i = 0; i < sizeof L / sizeof *L; i++) {
        cfg_t c = { .shader = 1, .vd = { .attr_off = L[i].off, .buf = L[i].buf, .stride = L[i].stride, .step_func = 2, .step_rate = L[i].rate }, .vb_off = L[i].vb_off,
                    .instances = L[i].inst, .base = L[i].base, .slot = L[i].buf, .what = L[i].w };
        if (L[i].rate > 1 && !g_max_inst_div) { expect_refused(&c, false); n_refused++; continue; }   /* no divisor extension on the device: only rate 1 exists */
        if (L[i].rate > 1 && L[i].base && !g_dev->vk->vtx_divisor_nzfi) {
            /* a divisor other than 1 with firstInstance != 0 is only allowed when the device reports supportsNonZeroFirstInstance (lavapipe: 0): the draw is refused and counted, nothing is drawn */
            expect_refused(&c, true); n_refused++;
            continue;
        }
        check(&c);
    }
    fprintf(stderr, "per-instance: %u configurations refused (step rate > 1: no divisor on the device, or with a base instance and no supportsNonZeroFirstInstance)\n", n_refused);
    puts("PASS: per-instance streams (step rate 1, 2, 3, 4; base instance; stride larger than the attribute; buffer slots) match the CPU model on lavapipe");
}
static void test_cache_key(void) {
    /* the step function, the step rate and the device divisor limit select a different VkPipeline: all three are part of the descriptor identity (lagfx_pipeline_desc_hash: pipeline cache / quarantine key, bundle fields) */
    lagfx_pipeline_desc_t a; memset(&a, 0, sizeof a);
    a.n_vtx_inputs = 1, a.vtx_in_comp[0] = 2, a.vtx_stride = 8;
    const uint64_t h0 = lagfx_pipeline_desc_hash(&a);
    lagfx_pipeline_desc_t b = a; b.vtx_step_func_plus1 = 3;                     assert(lagfx_pipeline_desc_hash(&b) != h0);
    lagfx_pipeline_desc_t c = b; c.vtx_step_rate_plus1 = 3;                     assert(lagfx_pipeline_desc_hash(&c) != lagfx_pipeline_desc_hash(&b));
    lagfx_pipeline_desc_t d = c; d.vtx_divisor_max = 8;                         assert(lagfx_pipeline_desc_hash(&d) != lagfx_pipeline_desc_hash(&c));
    lagfx_pipeline_desc_t e = c; e.vtx_step_rate_plus1 = 4;                     assert(lagfx_pipeline_desc_hash(&e) != lagfx_pipeline_desc_hash(&c));
    assert(lagfx_pipeline_desc_hash(&a) == h0);
    puts("PASS: step function, step rate and the device divisor limit change the descriptor hash");
}
static void test_unsupported_steps(void) {
    /* step functions / rates Vulkan cannot express: the pipeline fails (nothing is drawn, nothing is read per vertex instead) */
    static const struct { int func; int64_t rate; const char *w; } U[] = {
        { 0, -1, "constant" }, { 0, 0, "constant, rate 0" }, { 3, -1, "perPatch" }, { 4, -1, "perPatchControlPoint" },
        { 1, 3, "perVertex with step rate 3" }, { 2, 0, "perInstance with step rate 0" },
    };
    for (uint32_t i = 0; i < sizeof U / sizeof *U; i++) {
        cfg_t c = { .shader = 1, .vd = { .attr_off = 0, .buf = 0, .stride = 8, .step_func = U[i].func, .step_rate = U[i].rate }, .vb_off = 0, .instances = 2, .base = 0, .slot = 0, .what = U[i].w };
        expect_refused(&c, false);
    }
    puts("PASS: constant / patch step functions, perVertex with a rate, rate 0 are refused (no draw), not read as per-vertex");
}

static void test_capture_replay(void) {
    /* A draw is executed with capture on; the capture is loaded, replayed through the pipeline repro (bundle desc = what the executor built from) and the replay image must be the executor's image (mirrored: the repro
     * draws with a positive-height viewport) and the CPU model's. The step function / rate must be in the capture (cap_draw vtx_step=), and the replay of a capture whose step disagrees with the bundle is refused. */
    static const struct { uint32_t shader, off, stride, vb_off, first, inst, base; int func; int64_t rate; const char *w; } L[] = {
        { 1, 0, 8, 0, 0, 4, 0, 2, 2, "per-instance rate 2, 4 instances" },
        { 1, 8, 24, 8, 0, 10, 0, 2, 1, "per-instance rate 1, 10 instances (more elements than vertices), stride 24, vb offset 8" },
        { 1, 4, 16, 0, 0, 7, 0, 2, 3, "per-instance rate 3, 7 instances" },
        { 1, 0, 8, 0, 0, 3, 6, 2, -1, "per-instance rate 1 (default), base instance 6" },
        { 0, 8, 24, 4, 3, 3, 2, -1, -1, "per-vertex default, first vertex 3, 3 instances, base instance 2" },
    };
    uint32_t nrep = 0, nskip = 0;
    for (uint32_t i = 0; i < sizeof L / sizeof *L; i++) {
        cfg_t c = { .shader = (int)L[i].shader, .vd = { .attr_off = L[i].off, .buf = 0, .stride = L[i].stride, .step_func = L[i].func, .step_rate = L[i].rate }, .vb_off = L[i].vb_off, .first = L[i].first, .instances = L[i].inst, .base = L[i].base, .what = L[i].w };
        if (L[i].func == 2 && L[i].rate > 1 && !g_max_inst_div) { nskip++; continue; }
        if (L[i].func == 2 && L[i].rate > 1 && L[i].base && !g_dev->vk->vtx_divisor_nzfi) { nskip++; continue; }
        const uint32_t exp_func = L[i].func >= 0 ? (uint32_t)L[i].func : 1u, exp_rate = L[i].rate >= 0 ? (uint32_t)L[i].rate : 1u;
        uint8_t img[RT_W * RT_H * 4], m[RT_W * RT_H], rimg[RT_W * RT_H * 4], rflip[RT_W * RT_H * 4];
        cap_fresh_dir(); cap_on();
        model(&c, m);
        lagfx_protocol_t *p = run_cfg(&c, img);
        assert(p->diag2.exec.run.draws == 1 && p->diag2.exec.pipe.cap_draws == 1 && p->diag2.exec.pipe.cap_failed == 0);
        compare(img, m, c.what);                                                                              /* the direct execution matches the model */
        lagfx_a64_pipeline_src_t src; assert(resolver_s(NULL, p, NULL, 0, NULL, &src));
        const lagfx_pipeline_desc_t desc = src.desc;
        const char *err = NULL; lagfx_cap_t *cap = lagfx_cap_load(g_capdir, &err);
        assert(cap && cap->ndraws == 1);
        const lagfx_cap_draw_t *cd = &cap->draws[0];
        assert(cd->has_vtx_step && cd->vtx_step_func == exp_func && cd->vtx_step_rate == exp_rate && cd->n_stream == 1u && cd->vtx_stride == L[i].stride && cd->vtx_off == L[i].vb_off);   /* step function / rate are IN the capture */
        lagfx_cap_free(cap);
        cap_off();
        done(p);
        static lagfx_bundle_t b;
        bundle_from_desc(g_dev->vk, &b, &desc, c.shader == 0 ? k_vs_step_a_spv : k_vs_step_b_spv, c.shader == 0 ? sizeof k_vs_step_a_spv : sizeof k_vs_step_b_spv, k_fs_spv, sizeof k_fs_spv, REF_PIPE);
        char why[300] = "";
        if (!replay_capture(g_dev->vk, &b, g_capdir, rimg, why, sizeof why)) { fprintf(stderr, "replay of '%s' failed: %s\n", c.what, why); assert(!"replay"); }
        flip_rows(rimg, rflip);
        compare(rflip, m, c.what);                                                                            /* the replay matches the model ... */
        for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) if (m[y * RT_W + x] != 2) assert(px(rflip, x, y) == px(img, x, y));   /* ... and the direct execution */
        if (L[i].func == 2) {   /* the same replay with the step stripped from the capture (an older file): the bundle's step is used, the image is the same; a capture that CLAIMS another step is refused */
            char od[] = "/tmp/lagfx-capold-XXXXXX"; assert(mkdtemp(od));
            static const char *const k_new[] = { "vtx_step=", "vtx_nstream=", "vtx_stream=", "vtx_attr_slot=" };
            cap_lines_filtered(g_capdir, od, k_new, 4), cap_copy_blobs(g_capdir, od);
            const char *e2 = NULL; lagfx_cap_t *oc = lagfx_cap_load(od, &e2);
            assert(oc && oc->ndraws == 1 && !oc->draws[0].has_vtx_step && oc->draws[0].n_stream == 0 && oc->draws[0].vtx_stride == L[i].stride);   /* loads; the step is UNKNOWN, not perVertex */
            lagfx_cap_free(oc);
            uint8_t oimg[RT_W * RT_H * 4], oflip[RT_W * RT_H * 4];
            assert(replay_capture(g_dev->vk, &b, od, oimg, why, sizeof why));
            flip_rows(oimg, oflip);
            assert(!memcmp(oflip, rflip, sizeof oflip));                                                       /* identical to the replay of the new file */
            lagfx_bundle_t bdef = b; bdef.desc.vtx_step_func_plus1 = 0, bdef.desc.vtx_step_rate_plus1 = 0;   /* a bundle that predates the step fields (per-vertex) against a per-instance capture */
            assert(!replay_capture(g_dev->vk, &bdef, g_capdir, oimg, why, sizeof why) && strstr(why, "not the bundle pipeline's"));
            fprintf(stderr, "  refused as expected: %s\n", why);
        }
        free(b.vs_spv), free(b.fs_spv);
        nrep++;
    }
    fprintf(stderr, "capture/replay: %u draws replayed, %u configurations skipped (divisor / supportsNonZeroFirstInstance not available)\n", nrep, nskip);
    assert(nrep >= 3);
    puts("PASS: capture -> replay of per-vertex and per-instance draws (rate 1, 2, 3, base instance, vertex offsets): step function / rate captured, replay == direct execution == CPU model, older files load and replay identically, a disagreeing step is refused");
}
//STEP-B-END

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    g_max_inst_div = g_dev->vk->vtx_divisor_max;
    fprintf(stderr, "device: instance-rate divisor max=%u supportsNonZeroFirstInstance=%d\n", (unsigned)g_dev->vk->vtx_divisor_max, (int)g_dev->vk->vtx_divisor_nzfi);
    test_per_vertex();
    assert(g_ndistinct >= 6);
    test_guest_stride();
    //STEP-B-BEGIN
    test_per_instance();
    test_unsupported_steps();
    test_cache_key();
    test_capture_replay();
    //STEP-B-END
    printf("%u distinct expected pictures over %u configurations\n", g_ndistinct, g_cfg);
    lagfx_device_free(g_dev); free(g_mem);
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
