/* Framebuffer-fetch SPLIT (fbf_draw_split) against vertex step functions, instance built-ins and base instance / base vertex, with an expected image computed independently of the executor.
 *
 * The same draw is executed through the real ARM64 exec path on lavapipe and compared with a CPU model. What is being exercised is the sub-draw bookkeeping of the split path (one Vulkan draw per primitive and
 * instance when the device has no rasterization-order attachment access: LAGFX_VK_NO_RASTER_ORDER=1 or the legacy render-pass backend); on a device WITH rasterization order the draw is recorded whole, so the
 * default run of this test is the non-split reference of the very same configurations (same pipelines, same model). Run it in all three modes:
 *   default (no split on lavapipe), LAGFX_VK_NO_RASTER_ORDER=1 (split, dynamic rendering), LAGFX_VK_FORCE_LEGACY_RENDERPASS=1 (split, legacy render pass).
 *
 * Fetch fragment shader: out = subpassLoad(colour attachment) + (0.5, 0, 0, 0). Clear colour blue (0,0,1,1). A pixel covered once ends up red 0.5 (0x7f / 0x80), covered twice or more red 1.0, uncovered blue: so the
 * coverage COUNT per pixel is visible, which is what separates "the same element drawn twice" from "two different elements".
 *
 * Metal semantics assumed by the model (NOT verified on Apple hardware; every line is INFER unless stated):
 *   - a perInstance stream is read at element (base instance + instance / stepRate) (the same model arm64-vertex-mixed-unit.c uses);
 *   - [[instance_id]] (Vulkan InstanceIndex) includes the base instance, [[base_instance]] (Vulkan BaseInstance) is the draw's base instance: so InstanceIndex - BaseInstance = the instance number n;
 *   - [[base_vertex]] (Vulkan BaseVertex) is the indexed draw's base vertex, and for a non-indexed draw the first vertex (what Vulkan defines; the Metal value for a non-indexed draw is not verified).
 * Expected product behaviour that is a CHOICE and not a Metal fact (docs/field-audit-fetch-split.md): the split keeps the draw's BaseInstance / BaseVertex / divided element by rebinding the vertex buffers
 * of the affected bindings (rate >= 2 without InstanceIndex, BaseInstance without InstanceIndex, non-indexed BaseVertex without VertexIndex: drawn, equal to the model). Drawn through the instance / base push-constant path (section 7 of the doc):
 * InstanceIndex AND BaseInstance with more than one instance, a rate >= 2 stream with InstanceIndex, a rate >= 2 stream with a base instance on a device without supportsNonZeroFirstInstance, BaseVertex AND VertexIndex of a non-indexed draw.
 * LAGFX_FBF_NO_INSTBASE=1 switches that path off: those combinations are then refused and counted as before (fmt.fbf_split_unsupported / run.vtx_step_split_skipped / run.vtx_step_base_instance_skipped).
 * SPDX-License-Identifier: MIT */
#define MIXED_NO_MAIN 1
#include "arm64-vertex-mixed-unit.c"

#ifdef LAGFX_HAVE_VULKAN
#include "arm64-fetch-split-shaders.h"
#define FSPLIT_FIXED 1   /* 1 once the split path refuses what it cannot express (the counters below exist) */

enum { VS_MIXED = 0, VS_II, VS_IB, VS_BV, VS_BO, VS_MII, VS_MBV, VS_MIB, VS_MXI, VS_M4, VS_BVX, VS_SIB, VS_N };   /* mixed: Location 0 per-vertex + Location 1 per-instance stream; ii: cell = InstanceIndex; ib: cell = InstanceIndex - BaseInstance; bv: cell = BaseVertex; bo: cell = BaseInstance (InstanceIndex not read); mii / mbv: mixed + a zero-weighted read of InstanceIndex / BaseVertex; mib: mixed, cell moved by (InstanceIndex - BaseInstance) and BaseInstance; mxi: mixed, cell moved by InstanceIndex; m4: FOUR streams (per-vertex, per-instance, per-instance, per-vertex) + the mib built-ins; bvx: BaseVertex AND VertexIndex (non-indexed) */
enum { E_DRAW = 0, E_STEPSKIP, E_BUILTIN, E_NZFI, E_NODIV };
typedef struct {
    int vs;
    st_t pv, pi;                 /* mixed only: per-vertex stream (Location 0), second stream (Location 1) */
    st_t pc, pd;                 /* m4 only: third stream (Location 2, per-instance), fourth (Location 3, per-vertex) */
    uint8_t nseq, seq_inst[4];   /* more than one draw of the SAME pipeline object in one pass: draw i has seq_inst[i] instances (the other fields as for a single draw); the pictures add up */
    bool d_in_a;                 /* m4: the fourth attribute lives in the first stream's buffer (three streams, not four) */
    bool indexed; uint32_t first, ioff, bvtx, count, instances, base;
    const char *what;
} fc_t;

static VkShaderModule g_ff_fs, g_ff_vs[VS_N]; static VkDescriptorSetLayout g_ff_dsl; static VkPipelineLayout g_ff_pl;
static int g_fetch_on;     /* 1: the pipeline reads the colour attachment (framebuffer fetch), 0: plain fragment shader (RED) */
static const fc_t *g_cur;
static bool ismix(const fc_t *c) { return c->vs == VS_MIXED || c->vs == VS_MII || c->vs == VS_MBV || c->vs == VS_MIB || c->vs == VS_MXI || c->vs == VS_M4; }
static bool uses_ii(const fc_t *c) { return c->vs == VS_II || c->vs == VS_IB || c->vs == VS_SIB || c->vs == VS_MII || c->vs == VS_MXI || c->vs == VS_MIB || c->vs == VS_M4; }   /* the shader reads InstanceIndex (mib / m4 through InstanceIndex - BaseInstance) */
static bool uses_bi(const fc_t *c) { return c->vs == VS_IB || c->vs == VS_SIB || c->vs == VS_BO || c->vs == VS_MIB || c->vs == VS_M4; }
static bool uses_bv(const fc_t *c) { return c->vs == VS_BV || c->vs == VS_MBV || c->vs == VS_BVX; }
static bool uses_vi(const fc_t *c) { return c->vs == VS_BVX; }
static const uint8_t k_cm2[16] = { 0, 5, 1, 4, 4, 1, 5, 0, 5, 0, 4, 1, 1, 4, 0, 5 };   /* mib / mxi / m4 per-instance data: element e names a cell of the 2x2 corner region {0, 1, 4, 5}; the built-ins move it by 0 or 2 cells */
static uint32_t cbit(uint32_t e) { return (0xB6A5u >> (e & 15u)) & 1u; }   /* m4 third stream: element e moves the cell 2 cells down (1) or not (0) */   /* two vertex streams: per-vertex Location 0 + per-instance Location 1 */

static VkShaderModule mkmod(struct lagfx_vk_state *vk, const uint32_t *code, size_t bytes) {
    VkShaderModule m; VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code };
    assert(vkCreateShaderModule(vk->device, &ci, NULL, &m) == VK_SUCCESS);
    return m;
}
static bool resolver_f(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)ref; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    const fc_t *k = g_cur;
    static const uint32_t *const tab[VS_N] = { k_vs_mixed_spv, k_vs_fs_ii_spv, k_vs_fs_ib_spv, k_vs_fs_bv_spv, k_vs_fs_bo_spv, k_vs_fs_mii_spv, k_vs_fs_mbv_spv, k_vs_fs_mib_spv, k_vs_fs_mxi_spv, k_vs_fs_m4ib_spv, k_vs_fs_bvx_spv, k_vs_fs_sib_spv };
    static const size_t tsz[VS_N] = { sizeof k_vs_mixed_spv, sizeof k_vs_fs_ii_spv, sizeof k_vs_fs_ib_spv, sizeof k_vs_fs_bv_spv, sizeof k_vs_fs_bo_spv, sizeof k_vs_fs_mii_spv, sizeof k_vs_fs_mbv_spv, sizeof k_vs_fs_mib_spv, sizeof k_vs_fs_mxi_spv, sizeof k_vs_fs_m4ib_spv, sizeof k_vs_fs_bvx_spv, sizeof k_vs_fs_sib_spv };
    const uint32_t *vsp = tab[k->vs]; const size_t vsz = tsz[k->vs];
    if (!g_ff_vs[k->vs]) g_ff_vs[k->vs] = mkmod(vk, vsp, vsz);
    if (!g_ff_fs) {
        g_ff_fs = mkmod(vk, k_fs_fetch_spv, sizeof k_fs_fetch_spv);
        VkDescriptorSetLayoutBinding lb = { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_ff_dsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_ff_dsl };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_ff_pl) == VK_SUCCESS);
    }
    uint8_t blob[512]; lagfx_a64_pdesc_t pd;
    const uint32_t n = build_blob(blob, sizeof blob, g_s.A, g_s.na, g_s.L, g_s.nl);
    assert(lagfx_a64_pdesc_decode(blob, n, NULL, NULL, &pd) && pd.nattrs == g_s.na);
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_ff_vs[k->vs];
    out->desc.vertex_spv = vsp, out->desc.vertex_spv_bytes = vsz;
    if (g_fetch_on) {
        out->desc.fragment_shader = g_ff_fs, out->desc.layout = g_ff_pl, out->dsl = g_ff_dsl;
        out->desc.fragment_spv = k_fs_fetch_spv, out->desc.fragment_spv_bytes = sizeof k_fs_fetch_spv;
        out->n_bind = 1, out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_INPUT, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
    } else {
        out->desc.fragment_shader = mod(vk, 1, k_fs_spv, sizeof k_fs_spv), out->desc.layout = vk->empty_layout;
        out->desc.fragment_spv = k_fs_spv, out->desc.fragment_spv_bytes = sizeof k_fs_spv;
    }
    out->desc.n_vtx_inputs = (uint8_t)g_s.n_in;
    for (uint32_t a = 0; a < g_s.n_in; a++) {
        out->desc.vtx_in_loc[a] = (uint8_t)a, out->desc.vtx_in_comp[a] = 2;
        out->desc.vtx_in_src_known[a] = 1, out->desc.vtx_in_src_off[a] = g_s.in_off[a], out->desc.vtx_in_buf_known[a] = 1, out->desc.vtx_in_buf[a] = g_s.in_buf[a];
    }
    out->desc.pso_attrs_serialized = 1;
    if (!lagfx_a64_pdesc_to_vertex_desc(&pd, &out->desc, &out->vertex_buffer_index)) { p->diag2.exec.pipe.rf_multi_stream++; return false; }
    out->desc.vtx_divisor_max = vk->vtx_divisor_max;
    return true;
}

static void layout_f(const fc_t *c) {
    memset(&g_s.A, 0, sizeof g_s.A), memset(&g_s.L, 0, sizeof g_s.L);
    if (c->vs == VS_M4) {
        g_s.na = 4, g_s.nl = c->d_in_a ? 3u : 4u;
        g_s.A[0] = (sattr_t){ 0, 29, c->pv.off, c->pv.slot }, g_s.A[1] = (sattr_t){ 1, 29, c->pi.off, c->pi.slot }, g_s.A[2] = (sattr_t){ 2, 29, c->pc.off, c->pc.slot }, g_s.A[3] = (sattr_t){ 3, 29, c->pd.off, c->d_in_a ? c->pv.slot : c->pd.slot };
        g_s.L[0] = (slay_t){ c->pv.slot, c->pv.stride, c->pv.func, c->pv.rate }, g_s.L[1] = (slay_t){ c->pi.slot, c->pi.stride, c->pi.func, c->pi.rate }, g_s.L[2] = (slay_t){ c->pc.slot, c->pc.stride, c->pc.func, c->pc.rate };
        if (!c->d_in_a) g_s.L[3] = (slay_t){ c->pd.slot, c->pd.stride, c->pd.func, c->pd.rate };
        g_s.n_in = 4, g_s.in_off[0] = c->pv.off, g_s.in_buf[0] = c->pv.slot, g_s.in_off[1] = c->pi.off, g_s.in_buf[1] = c->pi.slot, g_s.in_off[2] = c->pc.off, g_s.in_buf[2] = c->pc.slot, g_s.in_off[3] = c->pd.off, g_s.in_buf[3] = c->d_in_a ? c->pv.slot : c->pd.slot;
    } else if (ismix(c)) {
        g_s.na = g_s.nl = 2;
        g_s.A[0] = (sattr_t){ 0, 29, c->pv.off, c->pv.slot }, g_s.A[1] = (sattr_t){ 1, 29, c->pi.off, c->pi.slot };
        g_s.L[0] = (slay_t){ c->pv.slot, c->pv.stride, c->pv.func, c->pv.rate }, g_s.L[1] = (slay_t){ c->pi.slot, c->pi.stride, c->pi.func, c->pi.rate };
        g_s.n_in = 2, g_s.in_off[0] = c->pv.off, g_s.in_buf[0] = c->pv.slot, g_s.in_off[1] = c->pi.off, g_s.in_buf[1] = c->pi.slot;
    } else {
        g_s.na = g_s.nl = 1;
        g_s.A[0] = (sattr_t){ 0, 29, 0, 0 }, g_s.L[0] = (slay_t){ 0, 8, -1, -1 };
        g_s.n_in = 1, g_s.in_off[0] = 0, g_s.in_buf[0] = 0;
    }
}
static void data_f(const fc_t *c) {
    uint8_t buf[0x1000];
    const uint32_t stride = ismix(c) ? c->pv.stride : 8u, off = ismix(c) ? c->pv.off : 0u, vbo = ismix(c) ? c->pv.vb_off : 0u;
    for (uint32_t i = 0; i < sizeof buf; i += 4) memcpy(buf + i, &k_junk, 4);
    for (uint32_t e = 0; e < 9; e++) { v2 v = ndc_of_px((v2){ TRI[e / 3u][e % 3u][0], TRI[e / 3u][e % 3u][1] }); memcpy(buf + e * stride + off, &v, 8); }
    va_write(((uint64_t)VPN_VB << 14) + vbo, buf, 9u * stride + off + 8);
    if (ismix(c)) {
        for (uint32_t i = 0; i < sizeof buf; i += 4) memcpy(buf + i, &k_junk, 4);
        const bool cm2 = c->vs == VS_MIB || c->vs == VS_MXI || c->vs == VS_M4;
        for (uint32_t e = 0; e < NELEM; e++) { v2 o = cell_origin_px(cm2 ? k_cm2[e] : k_cellmap[e]); v2 v = { o.x / 8.0f, -o.y / 8.0f }; memcpy(buf + e * c->pi.stride + c->pi.off, &v, 8); }
        va_write(((uint64_t)VPN_CFG << 14) + c->pi.vb_off, buf, NELEM * c->pi.stride + c->pi.off + 8);
    }
    if (c->vs == VS_M4) {   /* third stream (per-instance, element e: y offset cbit(e) * 1.0 NDC down), fourth (per-vertex, vertex e: x offset 1.0 NDC for triangle variant 2); junk elsewhere */
        for (uint32_t i = 0; i < sizeof buf; i += 4) memcpy(buf + i, &k_junk, 4);
        for (uint32_t e = 0; e < NELEM; e++) { v2 v = { 0.0f, -(float)cbit(e) }; memcpy(buf + e * c->pc.stride + c->pc.off, &v, 8); }
        va_write(((uint64_t)VPN_CFG << 14) + c->pc.vb_off, buf, NELEM * c->pc.stride + c->pc.off + 8);
        for (uint32_t i = 0; i < sizeof buf; i += 4) memcpy(buf + i, &k_junk, 4);
        if (c->d_in_a) {   /* interleaved into the first stream's buffer: re-write the whole first stream with both attributes */
            for (uint32_t e = 0; e < 9; e++) { v2 v = ndc_of_px((v2){ TRI[e / 3u][e % 3u][0], TRI[e / 3u][e % 3u][1] }), dd = { e / 3u == 2u ? 1.0f : 0.0f, 0.0f }; memcpy(buf + e * c->pv.stride + c->pv.off, &v, 8); memcpy(buf + e * c->pv.stride + c->pd.off, &dd, 8); }
            va_write(((uint64_t)VPN_VB << 14) + c->pv.vb_off, buf, 9u * c->pv.stride + c->pv.off + c->pd.off + 8);
        } else {
            for (uint32_t e = 0; e < 9; e++) { v2 dd = { e / 3u == 2u ? 1.0f : 0.0f, 0.0f }; memcpy(buf + e * c->pd.stride + c->pd.off, &dd, 8); }
            va_write(((uint64_t)VPN_CFG << 14) + c->pd.vb_off, buf, 9u * c->pd.stride + c->pd.off + 8);
        }
    }
    uint16_t idx[64]; for (int i = 0; i < 64; i++) idx[i] = 0xfff0;
    if (c->indexed) for (uint32_t i = 0; i < c->count; i++) idx[c->ioff / 2u + i] = (uint16_t)i;
    va_write((uint64_t)VPN_IB << 14, idx, sizeof idx);
}
static uint32_t rate_of(const fc_t *c) { return ismix(c) && c->pi.func == 2 && c->pi.rate > 0 ? (uint32_t)c->pi.rate : 1u; }
static uint32_t rate_c(const fc_t *c) { return c->vs == VS_M4 && c->pc.func == 2 && c->pc.rate > 0 ? (uint32_t)c->pc.rate : 1u; }
static uint32_t maxrate(const fc_t *c) { const uint32_t a = rate_of(c), b = rate_c(c); return a > b ? a : b; }
/* the instance-dependent part of the picture of the instance-built-in shaders (cell origin in pixels): stream element(s) + the built-ins as Metal defines them (INFER: InstanceIndex = base + n, BaseInstance = base) */
static v2 origin_ib(const fc_t *c, uint32_t n) {
    const uint32_t ii = c->base + n;
    switch (c->vs) {
    case VS_MIB: { v2 o = cell_origin_px(k_cm2[c->base + n / rate_of(c)]); o.x += 8.0f * (float)(n & 1u), o.y += 8.0f * (float)(c->base & 1u); return o; }
    case VS_MXI: { v2 o = cell_origin_px(k_cm2[c->base + n / rate_of(c)]); o.x += 8.0f * (float)(ii & 1u), o.y += 8.0f * (float)((ii >> 1) & 1u); return o; }
    default: { v2 o = cell_origin_px(k_cm2[c->base + n / rate_of(c)]); o.x += 8.0f * (float)(n & 1u), o.y += 8.0f * (float)(c->base & 1u) + 8.0f * (float)cbit(c->base + n / rate_c(c)); return o; }   /* m4 */
    }
}
static uint32_t cell_of(const fc_t *c, uint32_t n) {
    switch (c->vs) {
    case VS_MIXED: case VS_MII: case VS_MBV: { const uint32_t ie = c->base + n / rate_of(c); assert(ie < NELEM); return k_cellmap[ie]; }
    case VS_II: return (c->base + n) & 15u;
    case VS_IB: case VS_SIB: return n & 15u;
    case VS_BO: return c->base & 15u;   /* BaseInstance: the draw's, the same for every instance */
    default: return (c->indexed ? c->bvtx : c->first) & 15u;
    }
}
/* coverage count per pixel (cnt) and "not compared" (unc): instance n draws count / 3 triangles, vertex k of triangle j = element (indexed ? index + base vertex : first + 3j + k) of the vertex data */
static void model_f(const fc_t *c, uint8_t *cnt, uint8_t *unc) {
    memset(cnt, 0, RT_W * RT_H), memset(unc, 0, RT_W * RT_H);
    if (c->nseq) {   /* the draws of a sequence: each one is the single-draw model with its own instance count; the coverage counts add */
        for (uint32_t i = 0; i < c->nseq; i++) {
            fc_t one_draw = *c; one_draw.nseq = 0, one_draw.instances = c->seq_inst[i];
            uint8_t c1[RT_W * RT_H], u1[RT_W * RT_H]; model_f(&one_draw, c1, u1);
            for (uint32_t q = 0; q < RT_W * RT_H; q++) { cnt[q] = (uint8_t)(cnt[q] + c1[q]); unc[q] |= u1[q]; }
        }
        return;
    }
    for (uint32_t n = 0; n < c->instances; n++) for (uint32_t j = 0; j < c->count / 3u; j++) {
        v2 p[3]; uint8_t m[RT_W * RT_H]; memset(m, 0, sizeof m);
        for (uint32_t k = 0; k < 3; k++) {
            const uint32_t e = c->indexed ? 3u * j + k + c->bvtx : c->first + 3u * j + k;
            assert(e < 9u);
            v2 o;
            if (c->vs == VS_MIB || c->vs == VS_MXI || c->vs == VS_M4) o = origin_ib(c, n);
            else if (c->vs == VS_BVX) o = cell_origin_px(((c->first & 15u) + 2u * ((c->first / 3u + j) & 1u)) & 15u);   /* BaseVertex = first vertex; VertexIndex / 3 = first / 3 + j (first is a multiple of 3) */
            else o = cell_origin_px(cell_of(c, n));
            if (c->vs == VS_M4 && e / 3u == 2u) o.x += 8.0f;   /* fourth stream: per-vertex x offset of triangle variant 2 */
            p[k] = (v2){ TRI[e / 3u][e % 3u][0] + o.x, TRI[e / 3u][e % 3u][1] + o.y };
        }
        raster(m, p[0], p[1], p[2]);
        for (uint32_t i = 0; i < RT_W * RT_H; i++) { if (m[i] == 1) cnt[i] = (uint8_t)(cnt[i] + 1u); else if (m[i] == 2) unc[i] = 1; }
    }
}
/* BaseVertex of a non-indexed draw is the first vertex of each SUB-draw in the split path (the model above says: of the draw): per-triangle cell for the bv shader is the draw's, so the model is the same for all j */

static unsigned g_fail, g_ran, g_refused;
static void fail(const char *fmt, const char *what, const char *mode, ...) { (void)fmt; g_fail++; fprintf(stderr, "FAIL [%s] %s\n", mode, what); }

static bool g_noib;   /* LAGFX_FBF_NO_INSTBASE=1: the push-constant path is off, the combinations it covers are refused as before */
/* Does the product take the instance / base push-constant path for this draw (mirrors fbf_ibr_wanted from the draw's arguments and the shader's built-ins, not from the executor)? */
static bool want_ibr(const fc_t *c, bool split, const struct lagfx_vk_state *vk) {
    const uint32_t nprim = c->count / 3u, rate = maxrate(c);
    if (!split || g_noib || nprim * c->instances <= 1u) return false;
    return (c->instances > 1u && uses_ii(c) && uses_bi(c)) || (c->instances > 1u && rate > 1u && uses_ii(c)) || (rate > 1u && c->base && !vk->vtx_divisor_nzfi) || (!c->indexed && nprim > 1u && uses_bv(c) && uses_vi(c));
}
static int expect_of(const fc_t *c, bool split, const struct lagfx_vk_state *vk) {
    const uint32_t nprim = c->count / 3u, rate = maxrate(c);
    if (ismix(c) && rate > 1u) {
        if (!vk->vtx_divisor_max) return E_NODIV;
        if (c->base && !vk->vtx_divisor_nzfi && !want_ibr(c, split, vk)) return E_NZFI;
    }
    if (want_ibr(c, split, vk)) return E_DRAW;
    if (split && nprim * c->instances > 1u) {   /* the refusals that stand where the push-constant path does not apply (LAGFX_FBF_NO_INSTBASE=1, or before it existed) */
        if (c->instances > 1u && ismix(c) && rate > 1u && uses_ii(c) && c->vs != VS_MIXED) return E_STEPSKIP;   /* InstanceIndex (base + n) and the element (base + n / rate) need one firstInstance */
        if (c->instances > 1u && uses_ii(c) && uses_bi(c)) return E_BUILTIN;      /* InstanceIndex AND BaseInstance: needs shader-side substitution */
        if (!c->indexed && nprim > 1u && uses_bv(c) && uses_vi(c)) return E_BUILTIN;   /* BaseVertex AND VertexIndex of a non-indexed draw */
    }
    return E_DRAW;
}

static void one(const fc_t *c, int fetch, const char *mode) {
    g_cur = c; g_fetch_on = fetch;
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    layout_f(c);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    put_buffer_object(REF_CFG, 0x240, 0x4000, VPN_CFG);
    g_res_cfg = 1;
    data_f(c);
    lagfx_a64_exec_set_pipeline_resolver(p, resolver_f, NULL);
    static const double blue[4] = { 0, 0, 1, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE);
    const uint32_t s0 = ismix(c) ? c->pv.slot : 0u, o0 = ismix(c) ? c->pv.vb_off : 0u;
    { uint8_t r[20]; p32(r, 0, s0), p32(r, 4, 1), p32(r, 8, REF_VB), p64(r, 12, o0); cb_cmd(125, r, 20); }
    if (ismix(c)) { uint8_t r[20]; p32(r, 0, c->pi.slot), p32(r, 4, 1), p32(r, 8, REF_CFG), p64(r, 12, c->pi.vb_off); cb_cmd(125, r, 20); }
    if (c->vs == VS_M4) {
        { uint8_t r[20]; p32(r, 0, c->pc.slot), p32(r, 4, 1), p32(r, 8, REF_CFG), p64(r, 12, c->pc.vb_off); cb_cmd(125, r, 20); }
        if (!c->d_in_a) { uint8_t r[20]; p32(r, 0, c->pd.slot), p32(r, 4, 1), p32(r, 8, REF_CFG), p64(r, 12, c->pd.vb_off); cb_cmd(125, r, 20); }
    }
    for (uint32_t di = 0; di < (c->nseq ? c->nseq : 1u); di++) {
        const uint32_t ninst = c->nseq ? c->seq_inst[di] : c->instances;
        if (c->indexed) { uint8_t r[20] = {0}; p16(r, 0, 3), p16(r, 2, 0), p32(r, 4, REF_IB), p16(r, 8, (uint16_t)c->ioff), p16(r, 10, (uint16_t)c->count), p16(r, 12, (uint16_t)ninst), p16(r, 14, (uint16_t)c->bvtx), p16(r, 16, (uint16_t)c->base); cb_cmd(11, r, 20); }
        else { uint8_t r[12] = {0}; p16(r, 0, (uint16_t)c->first), p16(r, 2, (uint16_t)c->count), p16(r, 4, (uint16_t)ninst), p16(r, 6, (uint16_t)c->base), p16(r, 8, 3); cb_cmd(5, r, 12); }
    }
    exec(p, 1, cb_finish(), true);
    uint8_t img[RT_W * RT_H * 4];
    const bool rb = lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL);
    const bool split = fetch && !lagfx_vk_raster_order(g_dev->vk);
    const int ex = expect_of(c, split, g_dev->vk);
    const uint64_t draws = p->diag2.exec.run.draws, skipped = p->diag2.exec.run.draws_skipped;
    g_ran++;
    if (!rb || p->diag2.exec.run.submit_failed) { fail("", c->what, mode); goto out; }
    if (ex == E_DRAW) {
        uint8_t cnt[RT_W * RT_H], unc[RT_W * RT_H];
        model_f(c, cnt, unc);
        if (draws != (c->nseq ? c->nseq : 1u) || skipped != 0) { fprintf(stderr, "  draws=%llu skipped=%llu base_instance_skipped=%llu split_unsupported=%llu\n", (unsigned long long)draws, (unsigned long long)skipped, (unsigned long long)p->diag2.exec.run.vtx_step_base_instance_skipped, (unsigned long long)p->diag2.exec.fmt.fbf_split_unsupported); fail("", c->what, mode); goto out; }
        unsigned bad = 0, cmpd = 0;
        for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) {
            if (unc[y * RT_W + x]) continue;
            const uint8_t n = cnt[y * RT_W + x]; const uint32_t got = px(img, x, y); cmpd++;
            bool ok;
            if (!fetch) ok = got == (n ? RED : BLUE);
            else if (!n) ok = got == BLUE;
            else if (n == 1) ok = (got == 0xff7f00ffu || got == 0xff8000ffu);
            else ok = got == 0xffff00ffu;
            if (!ok) { if (!bad++) fprintf(stderr, "  first mismatch at (%u,%u): got %08x, model coverage %u\n", x, y, got, n); }
        }
        if (bad) { fprintf(stderr, "  %u of %u compared pixels differ\n", bad, cmpd); fail("", c->what, mode); }
        else if (split && !c->nseq && c->instances * (c->count / 3u) > 1u && !(p->diag2.exec.fmt.fbf_split_draws == 1 && p->diag2.exec.fmt.fbf_split_subdraws == c->instances * (c->count / 3u))) { fprintf(stderr, "  split counters: draws=%llu subdraws=%llu\n", (unsigned long long)p->diag2.exec.fmt.fbf_split_draws, (unsigned long long)p->diag2.exec.fmt.fbf_split_subdraws); fail("", c->what, mode); }
        else if (!split && p->diag2.exec.fmt.fbf_split_draws) { fprintf(stderr, "  unexpected split\n"); fail("", c->what, mode); }
        else if (c->nseq && p->diag2.exec.pipe.pipes_built != (want_ibr(c, split, g_dev->vk) ? 2u : 1u)) { fprintf(stderr, "  sequence: %llu VkPipelines built, expected %u (the push-constant variant and the plain pipeline are different cache entries, each built once)\n", (unsigned long long)p->diag2.exec.pipe.pipes_built, want_ibr(c, split, g_dev->vk) ? 2u : 1u); fail("", c->what, mode); }
        else if (p->diag2.exec.fmt.fbf_ibr_draws != (want_ibr(c, split, g_dev->vk) ? 1u : 0u) || p->diag2.exec.fmt.fbf_ibr_variants != (p->diag2.exec.fmt.fbf_ibr_draws && (uses_ii(c) || uses_bi(c) || uses_bv(c)) ? 1u : 0u) || p->diag2.exec.fmt.fbf_ibr_refused) {   /* the push-constant variant is used exactly when the model says the draw needs it, once, and never refused */
            fprintf(stderr, "  ibr counters: draws=%llu variants=%llu refused=%llu, expected %d\n", (unsigned long long)p->diag2.exec.fmt.fbf_ibr_draws, (unsigned long long)p->diag2.exec.fmt.fbf_ibr_variants, (unsigned long long)p->diag2.exec.fmt.fbf_ibr_refused, (int)want_ibr(c, split, g_dev->vk)); fail("", c->what, mode); }
    } else {   /* refused: nothing drawn, the clear colour is intact, and the refusal is counted under its own name */
        g_refused++;
        bool clear = true; for (uint32_t k = 0; k < RT_W * RT_H; k++) clear &= px(img, k % RT_W, k / RT_W) == BLUE;
        if (c->nseq) clear = true;   /* the sequence's other draws were drawn: only the refused draw is missing (and counted) */
        bool cnt_ok = draws == (c->nseq ? c->nseq - 1u : 0u) && skipped == 1;
        if (ex == E_STEPSKIP) {
#if FSPLIT_FIXED
            cnt_ok &= p->diag2.exec.run.vtx_step_split_skipped == 1 && p->diag2.exec.run.vtx_step_base_instance_skipped == 0;
#else
            cnt_ok = false;
#endif
        } else if (ex == E_BUILTIN) {
#if FSPLIT_FIXED
            cnt_ok &= p->diag2.exec.fmt.fbf_split_unsupported == 1;
#else
            cnt_ok = false;
#endif
        } else if (ex == E_NZFI) cnt_ok &= p->diag2.exec.run.vtx_step_base_instance_skipped == 1;
        else if (ex == E_NODIV) cnt_ok &= p->diag2.exec.run.vtx_step_unsupported_pipes == 1;
#if !FSPLIT_FIXED
        if (draws == 1) {   /* baseline diagnosis: the draw was recorded; how far is its picture from the model of what Metal would draw? */
            uint8_t cnt[RT_W * RT_H], unc[RT_W * RT_H]; unsigned bad = 0;
            model_f(c, cnt, unc);
            for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) {
                if (unc[y * RT_W + x]) continue;
                const uint8_t n = cnt[y * RT_W + x]; const uint32_t got = px(img, x, y);
                bad += !(!n ? got == BLUE : n == 1 ? (got == 0xff7f00ffu || got == 0xff8000ffu) : got == 0xffff00ffu);
            }
            fprintf(stderr, "  baseline: draw recorded, %u pixels differ from the model of the correct picture\n", bad);
        }
#endif
        if (!clear || !cnt_ok) { fprintf(stderr, "  refusal expected (%d): clear=%d draws=%llu skipped=%llu step_unsup_pipes=%llu bi_skipped=%llu split_unsupported=%llu\n", ex, (int)clear, (unsigned long long)draws, (unsigned long long)skipped, (unsigned long long)p->diag2.exec.run.vtx_step_unsupported_pipes, (unsigned long long)p->diag2.exec.run.vtx_step_base_instance_skipped, (unsigned long long)p->diag2.exec.fmt.fbf_split_unsupported); fail("", c->what, mode); }
    }
out:
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); free(p); g_res_cfg = 0;
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    (void)test_mixed_supported, (void)test_mixed_refused, (void)test_stream_limit, (void)test_identity, (void)test_capture_replay;   /* the helpers of arm64-vertex-mixed-unit.c are used, its tests are not run here */
    const bool split = !lagfx_vk_raster_order(g_dev->vk);
    { const char *e = getenv("LAGFX_FBF_NO_INSTBASE"); g_noib = e && e[0] == '1' && !e[1]; }
    const char *mode = split ? (lagfx_vk_render_backend(g_dev->vk) == LAGFX_RENDER_LEGACY ? "split, legacy render pass" : "split, dynamic rendering") : "no split (rasterization order)";
    fprintf(stderr, "device: raster_order=%d divisor max=%u supportsNonZeroFirstInstance=%d -> %s\n", (int)lagfx_vk_raster_order(g_dev->vk), (unsigned)g_dev->vk->vtx_divisor_max, (int)g_dev->vk->vtx_divisor_nzfi, mode);
    if (g_noib) fprintf(stderr, "LAGFX_FBF_NO_INSTBASE=1: the instance / base push-constant path is off; its combinations are expected to be refused as before\n");
    /* st_t = { attr offset, stride, slot, step func (-1 = default), step rate (-1 = default), buffer offset } */
    static const fc_t L[] = {
        /* instance built-ins, no vertex step: InstanceIndex = base + n; BaseInstance = base */
        { .vs = VS_II, .count = 3, .instances = 4,                   .what = "InstanceIndex, 4 instances, base 0" },
        { .vs = VS_II, .count = 3, .instances = 4, .base = 5,        .what = "InstanceIndex, 4 instances, base instance 5 (cell = base + n)" },
        { .vs = VS_II, .count = 6, .instances = 3, .base = 2, .first = 3, .what = "InstanceIndex, 2 triangles x 3 instances, base 2, first vertex 3" },
        { .vs = VS_II, .count = 6, .instances = 3, .base = 7, .indexed = true, .ioff = 4, .bvtx = 3, .what = "InstanceIndex, indexed 2 triangles x 3 instances, base 7, index offset 4, base vertex 3" },
        { .vs = VS_IB, .count = 3, .instances = 1, .base = 4,        .what = "InstanceIndex - BaseInstance, 1 instance, base 4 (no split possible)" },
        { .vs = VS_IB, .count = 3, .instances = 4,                   .what = "InstanceIndex - BaseInstance, 4 instances, base 0" },
        { .vs = VS_IB, .count = 3, .instances = 4, .base = 3,        .what = "InstanceIndex - BaseInstance, 4 instances, base instance 3 (cell = n)" },
        { .vs = VS_IB, .count = 6, .instances = 3, .base = 6, .indexed = true, .ioff = 2, .bvtx = 3, .what = "InstanceIndex - BaseInstance, indexed, 3 instances, base 6" },
        { .vs = VS_SIB, .count = 3, .instances = 5, .base = 3,       .what = "InstanceIndex - BaseInstance with SIGNED 32-bit built-in types, 5 instances, base 3" },
        /* BaseVertex */
        { .vs = VS_BV, .count = 3, .instances = 3, .first = 3,       .what = "BaseVertex non-indexed, 1 triangle x 3 instances, first vertex 3" },
        { .vs = VS_BV, .count = 6, .instances = 1, .first = 3,       .what = "BaseVertex non-indexed, 2 triangles, first vertex 3 (cell = first vertex)" },
        { .vs = VS_BV, .count = 6, .instances = 2, .first = 3,       .what = "BaseVertex non-indexed, 2 triangles x 2 instances, first vertex 3" },
        { .vs = VS_BV, .count = 9, .instances = 1, .first = 0,       .what = "BaseVertex non-indexed, 3 triangles, first vertex 0" },
        { .vs = VS_BV, .count = 6, .instances = 1, .indexed = true, .ioff = 2, .bvtx = 3, .what = "BaseVertex indexed, 2 triangles, base vertex 3 (cell = base vertex)" },
        /* BaseInstance without InstanceIndex: the sub-draws keep firstInstance = base and move the instance-rate data */
        { .vs = VS_BO, .count = 3, .instances = 4,                   .what = "BaseInstance only, 4 instances, base 0" },
        { .vs = VS_BO, .count = 3, .instances = 4, .base = 3,        .what = "BaseInstance only, 4 instances, base instance 3 (cell = base for every instance: coverage 4)" },
        { .vs = VS_BO, .count = 6, .instances = 3, .base = 5, .first = 3, .what = "BaseInstance only, 2 triangles x 3 instances, base 5, first vertex 3" },
        { .vs = VS_BO, .count = 6, .instances = 2, .base = 9, .indexed = true, .ioff = 2, .bvtx = 3, .what = "BaseInstance only, indexed 2 triangles x 2 instances, base 9, base vertex 3" },
        /* mixed streams + the built-ins that need the draw's logical values */
        { .vs = VS_MBV, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, -1, 0), .count = 6, .instances = 3, .first = 3, .what = "mixed streams, BaseVertex read, rate 1, 2 triangles x 3 instances, first vertex 3" },
        { .vs = VS_MBV, .pv = PV(8, 24, 0, 16), .pi = PI(4, 16, 1, 2, 8), .count = 6, .instances = 5, .first = 3, .what = "mixed streams, BaseVertex read, rate 2, strides 24 / 16, buffer offsets 16 / 8, 2 triangles x 5 instances, first vertex 3" },
        { .vs = VS_MII, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, -1, 0), .count = 6, .instances = 4, .base = 2, .what = "mixed streams, InstanceIndex read, rate 1, base 2 (firstInstance = base + n, no data moved)" },
        { .vs = VS_MII, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0), .count = 3, .instances = 4, .what = "mixed streams, InstanceIndex read, rate 2, 4 instances: drawn through the push-constant path (refused when LAGFX_FBF_NO_INSTBASE=1)" },
        { .vs = VS_MII, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0), .count = 6, .instances = 1, .what = "mixed streams, InstanceIndex read, rate 2, 1 instance: drawn" },
        /* vertex step: per-vertex + per-instance stream */
        { .vs = VS_MIXED, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, -1, 0), .count = 3, .instances = 4,                .what = "step rate 1 (implicit), 4 instances" },
        { .vs = VS_MIXED, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 1, 0),  .count = 3, .instances = 5, .base = 6,      .what = "step rate 1, 5 instances, base instance 6" },
        { .vs = VS_MIXED, .pv = PV(8, 24, 0, 0), .pi = PI(4, 16, 1, -1, 0), .count = 6, .instances = 3, .first = 3, .base = 2, .what = "step rate 1, 2 triangles x 3 instances, first vertex 3, base 2, strides 24 / 16" },
        { .vs = VS_MIXED, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 3, .instances = 4,                .what = "step rate 2, 4 instances (elements 0,0,1,1)" },
        { .vs = VS_MIXED, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 3, 0),  .count = 3, .instances = 6,                .what = "step rate 3, 6 instances (elements 0,0,0,1,1,1)" },
        { .vs = VS_MIXED, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 3, .instances = 4, .base = 3,      .what = "step rate 2, 4 instances, base instance 3" },
        { .vs = VS_MIXED, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 6, .instances = 1,                .what = "step rate 2, 1 instance, 2 triangles (sub-draws of instance 0 only)" },
        { .vs = VS_MIXED, .pv = PV(0, 8, 0, 0), .pi = PI(4, 24, 1, 2, 8), .count = 6, .instances = 3, .indexed = true, .ioff = 6, .bvtx = 3, .what = "step rate 2, indexed (offset 6, base vertex 3), 2 triangles x 3 instances" },
        { .vs = VS_MIXED, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 6, .instances = 5,                .what = "step rate 2, 5 instances, 2 triangles (elements 0,0,1,1,2)" },
        { .vs = VS_MIXED, .pv = PV(8, 24, 0, 16), .pi = PI(4, 16, 1, 3, 8), .count = 6, .instances = 7, .first = 3,   .what = "step rate 3, 7 instances, 2 triangles, first vertex 3, strides 24 / 16, buffer offsets 16 / 8 (elements 0,0,0,1,1,1,2)" },
        { .vs = VS_MIXED, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 4, 0),  .count = 3, .instances = 2,                .what = "step rate 4, 2 instances (both element 0: coverage twice)" },
        /* InstanceIndex AND BaseInstance (cell = built-ins moved by the stream element), instance / base push-constant path (docs/field-audit-fetch-split.md section 7) */
        { .vs = VS_MIB, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, -1, 0), .count = 3, .instances = 4,                  .what = "mib: InstanceIndex - BaseInstance and BaseInstance, rate 1, 4 instances, base 0" },
        { .vs = VS_MIB, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 1, 0),  .count = 6, .instances = 5, .base = 3, .first = 3, .what = "mib: rate 1, 2 triangles x 5 instances, base 3, first vertex 3" },
        { .vs = VS_MIB, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 3, .instances = 6,                  .what = "mib: step rate 2, 6 instances, base 0 (elements 0,0,1,1,2,2)" },
        { .vs = VS_MIB, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 3, .instances = 4, .base = 3,        .what = "mib: step rate 2, 4 instances, base instance 3 (elements 3,3,4,4; needs firstInstance 0 on a device without supportsNonZeroFirstInstance)" },
        { .vs = VS_MIB, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 6, .instances = 1, .base = 3,        .what = "mib: step rate 2, 1 instance, 2 triangles, base 3 (the sub-draws of one instance)" },
        { .vs = VS_MIB, .pv = PV(8, 24, 0, 16), .pi = PI(4, 16, 1, 3, 8), .count = 6, .instances = 7, .base = 5, .first = 3, .what = "mib: step rate 3, 7 instances, base 5, 2 triangles, first vertex 3, strides 24 / 16, buffer offsets 16 / 8 (elements 5,5,5,6,6,6,7)" },
        { .vs = VS_MIB, .pv = PV(0, 8, 0, 0), .pi = PI(4, 24, 1, 2, 8), .count = 6, .instances = 3, .base = 1, .indexed = true, .ioff = 6, .bvtx = 3, .what = "mib: step rate 2, indexed (offset 6, base vertex 3), 2 triangles x 3 instances, base 1" },
        /* InstanceIndex alone with a step rate >= 2 */
        { .vs = VS_MXI, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 3, .instances = 4,                  .what = "mxi: InstanceIndex, step rate 2, 4 instances, base 0 (elements 0,0,1,1; cell moved by InstanceIndex & 3)" },
        { .vs = VS_MXI, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 3, .instances = 5, .base = 3,        .what = "mxi: InstanceIndex, step rate 2, 5 instances, base 3" },
        { .vs = VS_MXI, .pv = PV(8, 24, 0, 16), .pi = PI(4, 16, 1, 3, 8), .count = 6, .instances = 6, .base = 2, .first = 3, .what = "mxi: InstanceIndex, step rate 3, 2 triangles x 6 instances, base 2, strides 24 / 16, buffer offsets 16 / 8" },
        { .vs = VS_MXI, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .count = 6, .instances = 3, .indexed = true, .ioff = 4, .bvtx = 3, .what = "mxi: InstanceIndex, step rate 2, indexed, 2 triangles x 3 instances" },
        { .vs = VS_MXI, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, -1, 0), .count = 3, .instances = 4, .base = 1,        .what = "mxi: InstanceIndex, rate 1, base 1 (already drawn by the data-movement path: unchanged)" },
        /* BaseVertex AND VertexIndex of a non-indexed draw */
        { .vs = VS_BVX, .count = 6, .instances = 1, .first = 0,       .what = "bvx: BaseVertex and VertexIndex, non-indexed, 2 triangles, first vertex 0" },
        { .vs = VS_BVX, .count = 9, .instances = 1, .first = 0,       .what = "bvx: 3 triangles, first vertex 0" },
        { .vs = VS_BVX, .count = 6, .instances = 2, .first = 3,       .what = "bvx: 2 triangles x 2 instances, first vertex 3" },
        { .vs = VS_BVX, .count = 3, .instances = 3, .first = 3,       .what = "bvx: 1 triangle x 3 instances, first vertex 3 (no split of vertices: the draw has one primitive per instance)" },
        { .vs = VS_BVX, .count = 6, .instances = 1, .first = 3, .indexed = true, .ioff = 2, .bvtx = 3, .what = "bvx: indexed (VertexIndex = index + base vertex, BaseVertex = base vertex): not a refused combination" },
        /* one pipeline object, three draws in one pass: the plain pipeline (1 instance), the push-constant variant (4 instances), the plain pipeline again (1 instance): the cache keeps them apart */
        { .vs = VS_MIB, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, -1, 0), .count = 3, .instances = 4, .nseq = 3, .seq_inst = { 1, 4, 1 }, .base = 1, .what = "mib: sequence 1 / 4 / 1 instances on one pipeline object, base 1" },
        /* four and three vertex streams (per-vertex, per-instance, per-instance, per-vertex) with the built-ins */
        { .vs = VS_M4, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, -1, 0), .pc = PI(0, 8, 2, -1, 0x400), .pd = PV(0, 8, 3, 0x800), .count = 6, .instances = 4, .first = 3, .what = "m4: four streams, rates 1 / 1, 2 triangles x 4 instances, first vertex 3, base 0" },
        { .vs = VS_M4, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .pc = PI(0, 8, 2, 3, 0x400), .pd = PV(0, 8, 3, 0x800), .count = 6, .instances = 6, .base = 3, .first = 3, .what = "m4: four streams, rates 2 / 3, 2 triangles x 6 instances, base 3, first vertex 3" },
        { .vs = VS_M4, .pv = PV(8, 24, 0, 16), .pi = PI(4, 16, 1, 3, 8), .pc = PI(0, 24, 2, 2, 0x408), .pd = PV(4, 16, 3, 0x810), .count = 6, .instances = 7, .base = 2, .first = 3, .what = "m4: four streams, rates 3 / 2, strides 24 / 16 / 24 / 16, buffer offsets 16 / 8 / 8 / 16, 2 triangles x 7 instances, base 2" },
        { .vs = VS_M4, .pv = PV(0, 8, 0, 0), .pi = PI(0, 8, 1, 2, 0),  .pc = PI(0, 8, 2, -1, 0x400), .pd = PV(0, 8, 3, 0x800), .count = 6, .instances = 3, .indexed = true, .ioff = 6, .bvtx = 3, .base = 1, .what = "m4: four streams, indexed (offset 6, base vertex 3), rates 2 / 1, 3 instances, base 1" },
        { .vs = VS_M4, .pv = PV(0, 24, 0, 0), .pi = PI(0, 8, 1, 2, 0), .pc = PI(0, 8, 2, 2, 0x400), .pd = PV(16, 24, 0, 0), .d_in_a = true, .count = 6, .instances = 5, .base = 4, .first = 3, .what = "m4: THREE streams (the fourth attribute interleaved into the first stream), rates 2 / 2, 2 triangles x 5 instances, base 4" },
        { .vs = VS_M4, .pv = PV(0, 24, 0, 0), .pi = PI(0, 8, 1, -1, 0), .pc = PI(0, 8, 2, 3, 0x400), .pd = PV(16, 24, 0, 0), .d_in_a = true, .count = 3, .instances = 6, .what = "m4: three streams, rates 1 / 3, 6 instances" },
    };
    for (uint32_t i = 0; i < sizeof L / sizeof *L; i++) {
        one(&L[i], 0, "plain fragment shader (non-split reference)");
        one(&L[i], 1, mode);
    }
    printf("%s: %u runs, %u refused as expected-by-model, %u failures [%s]\n", g_fail ? "FAIL" : "PASS", g_ran, g_refused, g_fail, mode);
    lagfx_device_free(g_dev); free(g_mem);
    return g_fail ? 1 : 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
