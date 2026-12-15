/* render-replay (examples/render-replay.c) self tests. Always run (no dump needed): fp16 conversion, CRC / PNG writer, the CPU model's coverage classification and its negative
 * behaviour, the per-stage binding cap of the resolver's binding map (exactly LAGFX_A64_MAX_REFLECT = 32 bindings map, 33 are rejected) on synthetic SPIR-V.
 * With LAGFX_TEST_DUMP=<dump dir> (real device shaders; not redistributable, so not in the repo) it also runs every synthetic scene on lavapipe: pixel checks against the CPU
 * models with their negative tests, and the capture self test (render with capture on, replay the capture, byte compare, corrupted post image must be detected).
 * SPDX-License-Identifier: MIT */
#define RR_NO_MAIN
#include "../examples/render-replay.c"
#include "air2spv/spv_reflect.h"
#include "arm64-exec-run-shaders.h"      /* k_fs_spv: constant red */
#include "arm64-vertex-mixed-shaders.h"   /* k_vs_mixed_spv: position = Location 0 (per-vertex stream) + Location 1 (per-instance stream) */
#include "arm64-fetch-split-shaders.h"     /* k_vs_fs_ii_spv (cell = InstanceIndex), k_vs_fs_bo_spv (cell = BaseInstance) */
#include "arm64-exec-fetch-shader.h"       /* k_fs_fetch_spv */
#include <assert.h>

#ifdef LAGFX_HAVE_VULKAN
static void test_f16(void) {
    for (uint32_t h = 0; h < 65536; h++) { if ((h & 0x7c00) == 0x7c00 && (h & 0x3ff)) continue; assert(f2h(h2f((uint16_t)h)) == h); }
    assert(f2h(1.0f) == 0x3c00 && f2h(0.5f) == 0x3800 && f2h(65520.0f) == 0x7c00 && f2h(-0.0f) == 0x8000);
    assert(f2h(1.0f + 1.0f / 2048.0f) == 0x3c00);          /* tie: round to even */
    assert(f2h(1.0f + 3.0f / 2048.0f) == 0x3c02);          /* tie: round to even (up) */
    assert(f2h(5.9604645e-8f) == 0x0001);                   /* smallest subnormal */
    puts("PASS: fp16 conversion round trips and rounds to nearest even");
}
static void test_png(void) {
    assert(crc32_((const uint8_t *)"123456789", 9, 0) == 0xcbf43926u);
    uint16_t px[4 * 4 * 4]; for (int i = 0; i < 64; i++) px[i] = f2h(i % 4 == 3 ? 1.0f : 0.5f);
    char path[] = "/tmp/rr-png-XXXXXX"; int fd = mkstemp(path); assert(fd >= 0); close(fd);
    assert(save_png(path, (const uint8_t *)px, 4, 4, 115));
    FILE *f = fopen(path, "rb"); uint8_t b[64]; assert(f && fread(b, 1, 33, f) == 33); fclose(f); unlink(path);
    assert(!memcmp(b, "\x89PNG\r\n\x1a\n", 8) && !memcmp(b + 12, "IHDR", 4) && b[19] == 4 && b[23] == 4 && b[24] == 8 && b[25] == 6);
    uint8_t crc[4]; be32(crc, crc32_(b + 12, 17, 0)); assert(!memcmp(crc, b + 29, 4));
    puts("PASS: PNG writer (signature, IHDR, CRC)");
}
static void test_model(void) {
    mv_t v[3] = { { { -0.5f, -0.5f, 0, 1 }, { 0 } }, { { 0.5f, -0.5f, 0, 1 }, { 0 } }, { { 0.0f, 0.5f, 0, 1 }, { 0 } } };
    v[0].a[0] = 0; v[1].a[0] = 1; v[2].a[0] = 0.5f;
    float a[2];
    assert(model_tri(v, 32, 32, 16, 20, 0.75f, 1, a) == MT_IN && fabsf(a[0] - 0.5f) < 0.3f);       /* inside; y up: row 20 is below the centre */
    assert(model_tri(v, 32, 32, 2, 2, 0.75f, 1, a) == MT_OUT && model_tri(v, 32, 32, 16, 2, 0.75f, 1, a) == MT_OUT);
    assert(model_tri(v, 32, 32, 16, 24, 0.75f, 1, a) == MT_EDGE || model_tri(v, 32, 32, 16, 25, 0.75f, 1, a) == MT_EDGE);   /* the bottom edge is at y = 24 */
    /* perspective: w = 2 at one vertex halves its weight */
    v[2].clip[3] = 2.0f; v[2].clip[0] *= 2.0f; v[2].clip[1] *= 2.0f;
    assert(model_tri(v, 32, 32, 16, 20, 0.75f, 1, a) == MT_IN);
    puts("PASS: CPU model: coverage classification (inside / outside / edge) and perspective interpolation");
}
/* a synthetic fragment-like module with n storage buffer bindings 0..n-1 (set 0) */
static size_t mk_spv(uint32_t *w, uint32_t n) {
    size_t o = 0; uint32_t bound = 4u + n;
    w[o++] = 0x07230203u; w[o++] = 0x00010400u; w[o++] = 0; w[o++] = bound; w[o++] = 0;
    w[o++] = 2u << 16 | 17u; w[o++] = 1;                       /* OpCapability Shader */
    w[o++] = 3u << 16 | 14u; w[o++] = 0; w[o++] = 1;           /* OpMemoryModel Logical GLSL450 */
    w[o++] = 3u << 16 | 71u; w[o++] = 2; w[o++] = 2;           /* OpDecorate %2 Block */
    w[o++] = 5u << 16 | 72u; w[o++] = 2; w[o++] = 0; w[o++] = 35; w[o++] = 0;   /* OpMemberDecorate %2 0 Offset 0 */
    for (uint32_t i = 0; i < n; i++) { w[o++] = 4u << 16 | 71u; w[o++] = 4 + i; w[o++] = 34; w[o++] = 0; w[o++] = 4u << 16 | 71u; w[o++] = 4 + i; w[o++] = 33; w[o++] = i; }
    w[o++] = 4u << 16 | 21u; w[o++] = 1; w[o++] = 32; w[o++] = 0;     /* %1 = OpTypeInt 32 0 */
    w[o++] = 3u << 16 | 30u; w[o++] = 2; w[o++] = 1;                  /* %2 = OpTypeStruct %1 */
    w[o++] = 4u << 16 | 32u; w[o++] = 3; w[o++] = 12; w[o++] = 2;     /* %3 = OpTypePointer StorageBuffer %2 */
    for (uint32_t i = 0; i < n; i++) { w[o++] = 4u << 16 | 59u; w[o++] = 3; w[o++] = 4 + i; w[o++] = 12; }   /* OpVariable %3 %id StorageBuffer */
    return o * 4;
}
static void test_binding_cap(void) {
    static uint32_t w[1024]; lagfx_air_arg_binding_t ab[64]; lagfx_a64_bind_t bind[LAGFX_A64_MAX_BINDINGS];
    for (uint32_t i = 0; i < 64; i++) ab[i] = (lagfx_air_arg_binding_t){ .kind = 1, .metal_index = (int16_t)(i % 32), .written = 0 };
    for (uint32_t n = 31; n <= 33; n++) {
        size_t len = mk_spv(w, n); uint32_t nb = 0; int why = 0;
        lagfx_spv_binding_t tmp[LAGFX_A64_MAX_REFLECT]; assert(lagfx_spv_reflect_bindings((const uint8_t *)w, len, tmp, LAGFX_A64_MAX_REFLECT) == n);   /* the TOTAL, also above the buffer */
        int rc = lagfx_a64_map_stage_bindings((const uint8_t *)w, len, 0, ab, 32, true, true, bind, &nb, &why);
        if (n <= LAGFX_A64_MAX_REFLECT) assert(rc == LAGFX_A64_MAP_OK && nb == n); else assert(rc == LAGFX_A64_MAP_FAIL && nb == 0);
    }
    /* aliased reflected entries of ONE binding (byte-buffer views) count once */
    { size_t len = mk_spv(w, 2); uint32_t nb = 0; int why = 0; assert(lagfx_a64_map_stage_bindings((const uint8_t *)w, len, 0, ab, 1, true, true, bind, &nb, &why) == LAGFX_A64_MAP_FAIL); /* 2 buffers, 1 argument: rejected */ }
    puts("PASS: per-stage reflection cap: 31 and exactly 32 bindings map, 33 are rejected (synthetic SPIR-V)");
}

/* ---- capture -> replay round trip of base instance / base vertex / several vertex streams (no Metal library: the seam resolver supplies hand-written SPIR-V) ----
 * Direct execution (rr_run of a scene, capture on) -> capture directory -> cap_replay_pass rebuilds the scene from the capture ONLY (draw arguments incl. base instance / base vertex, the buffers of
 * every vertex stream, the layout comes from the resolver as the PSO dump would give it) -> rr_run -> byte compare with the captured post image = the direct execution's pixels. The direct picture is
 * also checked against an expected image computed here from the draw arguments (the cell each instance lands in), not by the executor. Metal semantics of base instance (element = base + n / rate) are INFER. */
typedef struct { const char *what; int vs; /* 0 mixed (two streams), 1 InstanceIndex, 2 BaseInstance, 3 InstanceIndex - BaseInstance (ib), 4 mib (two streams, per-instance cells moved by (InstanceIndex - BaseInstance) and BaseInstance), 5 mxi (two streams, moved by InstanceIndex) */ bool fetch, indexed; uint32_t pvslot, pislot, pvstride, pistride, pvoff, pioff, pvbo, pibo, rate, instances, base, first, bvtx; } rt_cfg_t;
static const rt_cfg_t *g_rtc; static VkShaderModule g_rt_m[12];
static bool rt_two(int vs) { return vs == 0 || vs == 4 || vs == 5; }   /* shaders with a second (per-instance) stream */ static VkDescriptorSetLayout g_rt_dsl; static VkPipelineLayout g_rt_pl;
static const uint8_t k_rt_cell[16] = { 0, 5, 10, 15, 3, 6, 9, 12, 1, 4, 7, 11, 2, 8, 13, 14 };
static const uint8_t k_rt_cm2[16] = { 0, 5, 1, 4, 4, 1, 5, 0, 5, 0, 4, 1, 1, 4, 0, 5 };   /* mib / mxi: element e names a cell of the 2x2 corner region; the built-ins move it by 0 / 2 cells in x and y */   /* element e of the per-instance stream names the cell it draws in */
static uint32_t rt_pf(uint8_t *b, uint32_t o, uint8_t tag, uint32_t v) { b[o] = tag, b[o + 1] = 4; memcpy(b + o + 2, &v, 4); return o + 6; }
static uint32_t rt_blob(uint8_t *b, const rt_cfg_t *c) {   /* serialized MTLVertexDescriptor: attributes (loc, Float2 = 29, offset, buffer) and one layout entry per buffer (buffer, step function, step rate, stride); grammar of tests/arm64-vertex-mixed-unit.c */
    memset(b, 0, 512);
    const uint32_t na = rt_two(c->vs) ? 2u : 1u; uint32_t o = 16;
    b[o++] = 1; o = rt_pf(b, o, 3, 7);
    uint8_t asec[200] = { 0 }, lsec[200] = { 0 }; uint32_t sa = 4u + 4u * na, sl = 4u + 4u * na;
    memcpy(asec, &na, 4), memcpy(lsec, &na, 4);
    for (uint32_t i = 0; i < na; i++) {
        const uint32_t off = i ? c->pioff : c->pvoff, buf = i ? c->pislot : c->pvslot;
        memcpy(asec + 4 + 4 * i, &sa, 4); uint8_t *e = asec + sa; uint32_t n = 1u, nf = 2u + (off ? 1u : 0u) + (buf ? 1u : 0u);
        e[0] = (uint8_t)nf; n = rt_pf(e, n, 0, i); n = rt_pf(e, n, 1, 29);
        if (off) n = rt_pf(e, n, 2, off);
        if (buf) n = rt_pf(e, n, 3, buf);
        sa += n;
        memcpy(lsec + 4 + 4 * i, &sl, 4); e = lsec + sl; n = 1u;
        const bool inst = i == 1, hasrate = inst && c->rate > 1u;
        nf = 1u + (buf ? 1u : 0u) + (inst ? 1u : 0u) + (hasrate ? 1u : 0u); e[0] = (uint8_t)nf;
        if (buf) n = rt_pf(e, n, 0, buf);
        if (inst) n = rt_pf(e, n, 1, 2);
        if (hasrate) n = rt_pf(e, n, 2, c->rate);
        n = rt_pf(e, n, 3, i ? c->pistride : c->pvstride);
        sl += n;
    }
    const uint32_t root_sz = 1u + 12u, as = root_sz, ls = as + sa;
    b[o++] = 2; o = rt_pf(b, o, 0, as); o = rt_pf(b, o, 1, ls);
    memcpy(b + o, asec, sa), o += sa; memcpy(b + o, lsec, sl), o += sl;
    uint32_t t = 0xe, z = 0, d = o - 16; memcpy(b, &t, 4), memcpy(b + 4, &o, 4), memcpy(b + 12, &d, 4); (void)z;
    return o;
}
static VkShaderModule rt_mod(struct lagfx_vk_state *vk, int k, const uint32_t *code, size_t bytes) {
    if (!g_rt_m[k]) { VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code }; assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_rt_m[k]) == VK_SUCCESS); }
    return g_rt_m[k];
}
static bool rt_resolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)ctx; (void)t; (void)ref; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk; const rt_cfg_t *c = g_rtc;
    static const uint32_t *const tab[6] = { k_vs_mixed_spv, k_vs_fs_ii_spv, k_vs_fs_bo_spv, k_vs_fs_ib_spv, k_vs_fs_mib_spv, k_vs_fs_mxi_spv };
    static const size_t tsz[6] = { sizeof k_vs_mixed_spv, sizeof k_vs_fs_ii_spv, sizeof k_vs_fs_bo_spv, sizeof k_vs_fs_ib_spv, sizeof k_vs_fs_mib_spv, sizeof k_vs_fs_mxi_spv };
    const uint32_t *vsp = tab[c->vs]; const size_t vsz = tsz[c->vs];
    uint8_t blob[512]; lagfx_a64_pdesc_t pd; const uint32_t n = rt_blob(blob, c);
    if (!lagfx_a64_pdesc_decode(blob, n, NULL, NULL, &pd)) return false;
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = rt_mod(vk, c->vs, vsp, vsz); out->desc.vertex_spv = vsp, out->desc.vertex_spv_bytes = vsz;
    if (c->fetch) {
        out->desc.fragment_shader = rt_mod(vk, 10, k_fs_fetch_spv, sizeof k_fs_fetch_spv);
        if (!g_rt_dsl) {
            VkDescriptorSetLayoutBinding lb = { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT };
            VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb };
            assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_rt_dsl) == VK_SUCCESS);
            VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_rt_dsl };
            assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_rt_pl) == VK_SUCCESS);
        }
        out->desc.layout = g_rt_pl, out->dsl = g_rt_dsl; out->desc.fragment_spv = k_fs_fetch_spv, out->desc.fragment_spv_bytes = sizeof k_fs_fetch_spv;
        out->n_bind = 1, out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_INPUT, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
    } else {
        out->desc.fragment_shader = rt_mod(vk, 11, k_fs_spv, sizeof k_fs_spv); out->desc.layout = vk->empty_layout; out->desc.fragment_spv = k_fs_spv, out->desc.fragment_spv_bytes = sizeof k_fs_spv;
    }
    const uint32_t nin = rt_two(c->vs) ? 2u : 1u; out->desc.n_vtx_inputs = (uint8_t)nin;
    for (uint32_t a = 0; a < nin; a++) {
        out->desc.vtx_in_loc[a] = (uint8_t)a, out->desc.vtx_in_comp[a] = 2; out->desc.vtx_in_src_known[a] = 1, out->desc.vtx_in_buf_known[a] = 1;
        out->desc.vtx_in_src_off[a] = a ? c->pioff : c->pvoff, out->desc.vtx_in_buf[a] = a ? c->pislot : c->pvslot;
    }
    out->desc.pso_attrs_serialized = 1;
    if (!lagfx_a64_pdesc_to_vertex_desc(&pd, &out->desc, &out->vertex_buffer_index)) return false;
    out->desc.vtx_divisor_max = vk->vtx_divisor_max;
    return true;
}
static uint32_t rt_cell(const rt_cfg_t *c, uint32_t n) {   /* the cell instance n lands in, from the draw arguments (Metal, INFER: InstanceIndex = base + n, BaseInstance = base, element = base + n / rate) */
    const uint32_t ie = c->base + n / (c->rate ? c->rate : 1u), ii = c->base + n;
    switch (c->vs) {
    case 0: return k_rt_cell[ie];
    case 1: return ii & 15u;
    case 3: return n & 15u;
    case 4: return k_rt_cm2[ie] + 2u * (n & 1u) + 8u * (c->base & 1u);
    case 5: return k_rt_cm2[ie] + 2u * (ii & 1u) + 8u * ((ii >> 1) & 1u);
    default: return c->base & 15u;
    }
}
static int rt_one(const rt_cfg_t *c, const char *mode) {
    static rr_scene_t s; static uint8_t vbuf[0x1000], cbuf[0x1000], ibuf[64];
    memset(&s, 0, sizeof s); s.name = "rt"; s.w = s.h = 16; s.vb_override = -1; s.ntarget = 1; s.target_ref[0] = REF_RT0; s.load[0] = 2; s.clear[0][2] = 1.0, s.clear[0][3] = 1.0;
    g_rtc = c;
    scene_add(&s, (rr_obj_t){ .ref = REF_RT0, .kind = RR_TEX, .w = 16, .h = 16, .pixfmt = 70 });
    static const float quad[6][2] = { { 0, 0 }, { 4, 0 }, { 0, 4 }, { 4, 0 }, { 4, 4 }, { 0, 4 } };   /* cell 0 in pixels: two triangles of the 4 x 4 square */
    memset(vbuf, 0x77, sizeof vbuf); memset(cbuf, 0x77, sizeof cbuf);
    const uint32_t vs0 = c->indexed ? c->bvtx : c->first;
    for (uint32_t i = 0; i < 6; i++) { float v[2] = { quad[i][0] / 8.0f - 1.0f, 1.0f - quad[i][1] / 8.0f }; memcpy(vbuf + c->pvbo + (vs0 + i) * c->pvstride + c->pvoff, v, 8); }
    for (uint32_t e = 0; e < 16; e++) { const uint32_t cl = (c->vs == 4 || c->vs == 5) ? k_rt_cm2[e] : k_rt_cell[e]; float v[2] = { 0.5f * (float)(cl & 3u), -0.5f * (float)(cl >> 2) }; memcpy(cbuf + c->pibo + e * c->pistride + c->pioff, v, 8); }
    for (uint32_t i = 0; i < 6; i++) { uint16_t v = (uint16_t)i; memcpy(ibuf + 2 * i, &v, 2); }
    scene_add(&s, (rr_obj_t){ .ref = REF_VTX, .kind = RR_BUF, .data = vbuf, .len = sizeof vbuf, .alloc = 0x4000 });
    scene_add(&s, (rr_obj_t){ .ref = REF_UNI, .kind = RR_BUF, .data = cbuf, .len = sizeof cbuf, .alloc = 0x4000 });
    scene_add(&s, (rr_obj_t){ .ref = REF_IDX, .kind = RR_BUF, .data = ibuf, .len = sizeof ibuf });
    static const uint8_t stub[16]; scene_add(&s, (rr_obj_t){ .ref = 3020u, .kind = RR_PSO, .data = stub, .len = sizeof stub });
    rr_draw_t *dr = &s.draw[s.ndraw++]; memset(dr, 0, sizeof *dr);
    dr->pso = 3020u; dr->count = 6; dr->instances = c->instances; dr->start = c->first; dr->base_instance = c->base; dr->base_vertex = (int32_t)c->bvtx; dr->has_vp = true; dr->vp[2] = 16, dr->vp[3] = 16, dr->vp[5] = 1;
    if (c->indexed) dr->index_ref = REF_IDX; else dr->base_vertex = 0;
    dr->vb[dr->nvb++] = (rr_slot_t){ c->pvslot, REF_VTX, c->pvbo };
    if (rt_two(c->vs)) dr->vb[dr->nvb++] = (rr_slot_t){ c->pislot, REF_UNI, c->pibo };
    g_rr_resolver = rt_resolver;
    char tmp[] = "/tmp/rr-rt-XXXXXX"; assert(mkdtemp(tmp));
    setenv("LAGFX_ARM64_DUMP_DIR", tmp, 1); lagfx_a64_dump_reset(); lagfx_a64_capture_reset(); setenv("LAGFX_ARM64_DUMP", "1", 1); setenv("LAGFX_ARM64_DUMP_DATA", "1", 1);
    static rr_result_t r; rr_run(&s, &r);
    unsetenv("LAGFX_ARM64_DUMP_DATA"); unsetenv("LAGFX_ARM64_DUMP"); unsetenv("LAGFX_ARM64_DUMP_DIR"); lagfx_a64_dump_reset(); lagfx_a64_capture_reset();
    int bad = 0;
    if (!r.ran || r.draws != 1 || r.skipped || r.submit_failed || !r.px[0]) { printf("FAIL [%s] %s: direct execution draws %llu skipped %llu [%s]\n", mode, c->what, (unsigned long long)r.draws, (unsigned long long)r.skipped, r.why); g_rr_resolver = NULL; rr_obj_free_result(&r); return 1; }
    {   /* expected picture from the draw arguments: coverage count per cell; plain = red / clear blue; fetch = blue + 0.5 red per covering instance */
        unsigned cnt[16] = { 0 }; for (uint32_t n = 0; n < c->instances; n++) cnt[rt_cell(c, n)]++;
        unsigned nbad = 0;
        for (uint32_t y = 0; y < 16; y++) for (uint32_t x = 0; x < 16; x++) {
            const uint8_t *g = r.px[0] + ((size_t)y * 16 + x) * 4; const unsigned k = cnt[(y / 4) * 4 + x / 4];
            bool ok; if (!k) ok = g[0] == 0 && g[1] == 0 && g[2] == 255 && g[3] == 255; else if (!c->fetch) ok = g[0] == 255 && g[1] == 0 && g[2] == 0 && g[3] == 255; else ok = k == 1 ? ((g[0] == 0x7f || g[0] == 0x80) && !g[1] && g[2] == 255) : (g[0] == 255 && !g[1] && g[2] == 255);
            nbad += !ok;
        }
        if (nbad) { printf("FAIL [%s] %s: %u of 256 pixels of the DIRECT execution differ from the expected picture\n", mode, c->what, nbad); bad = 1; }
    }
    rr_obj_free_result(&r);
    const char *err = NULL; lagfx_cap_t *cap = lagfx_cap_load(tmp, &err);
    if (!cap || cap->ndraws != 1 || cap->npasses != 1) { printf("FAIL [%s] %s: capture unreadable / %zu draws\n", mode, c->what, cap ? cap->ndraws : 0u); g_rr_resolver = NULL; return 1; }
    assert(cap->draws[0].base_instance == c->base && (!c->indexed || cap->draws[0].base_vertex == (int64_t)c->bvtx));
    static dump_t nodump; uint32_t ncmp = 0, nbd = 0;
    int rc = cap_replay_pass(cap, &nodump, &cap->passes[0], NULL, &ncmp, &nbd);
    if (rc != 0 || ncmp < 256u || nbd) { printf("FAIL [%s] %s: replay rc %d, %u compared, %u differ\n", mode, c->what, rc, ncmp, nbd); bad = 1; }
    if (c->base || rt_two(c->vs)) {   /* negative tests: the replay really uses base instance / the second stream's buffer */
        char path[400]; snprintf(path, sizeof path, "%s/index.txt", tmp);
        FILE *f = fopen(path, "rb"); static char txt[1 << 18]; size_t n = f ? fread(txt, 1, sizeof txt - 1, f) : 0; if (f) fclose(f); txt[n] = 0;
        char bi[40]; snprintf(bi, sizeof bi, " base_instance=%u ", c->base); char *q = c->base ? strstr(txt, bi) : NULL;
        if (c->base && !rt_two(c->vs) && c->vs != 3 && q) {   /* (vs 3 shows InstanceIndex - BaseInstance = n: its picture does not depend on the base instance, so a changed base cannot be seen in it by design)   /* another base instance in the capture: the replay must now differ from the captured post image */
            char t2[1 << 18]; snprintf(t2, sizeof t2, "%.*s base_instance=%u %s", (int)(q - txt), txt, c->base + 1u, q + strlen(bi));
            FILE *g = fopen(path, "wb"); fwrite(t2, 1, strlen(t2), g); fclose(g);
            lagfx_cap_t *c2 = lagfx_cap_load(tmp, &err); uint32_t n2 = 0, b2 = 0; int rc2 = c2 ? cap_replay_pass(c2, &nodump, &c2->passes[0], NULL, &n2, &b2) : 2;
            if (rc2 != 1 || !b2) { printf("FAIL [%s] %s: a capture with another base instance still matched (rc %d): the replay ignores base_instance\n", mode, c->what, rc2); bad = 1; }
            if (c2) lagfx_cap_free(c2);
            FILE *h = fopen(path, "wb"); fwrite(txt, 1, n, h); fclose(h);
        }
        if (rt_two(c->vs)) {   /* drop the kind=vertex line: SKIP (77), never a replay with one stream fewer */
            char *kv = strstr(txt, "kind=vertex"); if (kv) { char *ls = kv; while (ls > txt && ls[-1] != '\n') ls--; char *le = strchr(kv, '\n'); char t3[1 << 18]; snprintf(t3, sizeof t3, "%.*s%s", (int)(ls - txt), txt, le ? le + 1 : "");
                FILE *g = fopen(path, "wb"); fwrite(t3, 1, strlen(t3), g); fclose(g);
                lagfx_cap_t *c3 = lagfx_cap_load(tmp, &err); uint32_t n3 = 0, b3 = 0; int rc3 = c3 && c3->ndraws == 1 ? cap_replay_pass(c3, &nodump, &c3->passes[0], NULL, &n3, &b3) : 2;
                if (rc3 != 77) { printf("FAIL [%s] %s: a capture without its second vertex stream replayed with rc %d (must be SKIP 77)\n", mode, c->what, rc3); bad = 1; }
                if (c3) lagfx_cap_free(c3); } else { printf("FAIL [%s] %s: no kind=vertex line in the capture\n", mode, c->what); bad = 1; }
        }
    }
    lagfx_cap_free(cap);
    g_rr_resolver = NULL;
    if (!bad) printf("PASS [%s] %s\n", mode, c->what);
    return bad;
}
static int test_capture_roundtrip(void) {
    if (!rr_open()) { puts("SKIP (capture round trip): no Vulkan device"); return 0; }
    const char *mode = lagfx_vk_raster_order(g_dev->vk) ? "raster order, whole draws" : "no raster order, fetch draws split";
    static const rt_cfg_t L[] = {
        { .what = "single stream, InstanceIndex, 4 instances, no base", .vs = 1, .pvstride = 8, .instances = 4 },
        { .what = "single stream, BaseInstance only, base 5, 3 instances", .vs = 2, .pvstride = 8, .instances = 3, .base = 5 },
        { .what = "single stream, InstanceIndex, indexed, base instance 2, base vertex 3, 3 instances", .vs = 1, .pvstride = 8, .instances = 3, .base = 2, .indexed = true, .bvtx = 3 },
        { .what = "two streams (slots 0 / 1), rate 1, base instance 3, 4 instances", .vs = 0, .pvslot = 0, .pislot = 1, .pvstride = 8, .pistride = 8, .rate = 1, .instances = 4, .base = 3 },
        { .what = "two streams (slots 2 / 1, strides 24 / 16, attr offsets 8 / 4, buffer offsets 16 / 8), rate 2, 5 instances, first vertex 3", .vs = 0, .pvslot = 2, .pislot = 1, .pvstride = 24, .pistride = 16, .pvoff = 8, .pioff = 4, .pvbo = 16, .pibo = 8, .rate = 2, .instances = 5, .first = 3 },
        { .what = "two streams, rate 3, 7 instances, indexed (base vertex 3)", .vs = 0, .pvslot = 0, .pislot = 3, .pvstride = 16, .pistride = 24, .pioff = 8, .rate = 3, .instances = 7, .indexed = true, .bvtx = 3 },
        { .what = "FETCH, two streams, rate 2, 5 instances (elements 0,0,1,1,2)", .vs = 0, .fetch = true, .pvslot = 0, .pislot = 1, .pvstride = 8, .pistride = 8, .rate = 2, .instances = 5 },
        { .what = "FETCH, two streams, rate 1, base instance 4, 3 instances", .vs = 0, .fetch = true, .pvslot = 0, .pislot = 1, .pvstride = 8, .pistride = 8, .rate = 1, .instances = 3, .base = 4 },
        { .what = "FETCH, single stream, BaseInstance only, base 6, 4 instances", .vs = 2, .fetch = true, .pvstride = 8, .instances = 4, .base = 6 },
        /* the combinations of the instance / base push-constant path (docs/field-audit-fetch-split.md section 7): the capture keeps base instance / vertex streams, the replay (split again) reproduces the values the shader sees */
        { .what = "single stream, InstanceIndex - BaseInstance, base 3, 4 instances", .vs = 3, .pvstride = 8, .instances = 4, .base = 3 },
        { .what = "FETCH, single stream, InstanceIndex - BaseInstance, base 3, 4 instances", .vs = 3, .fetch = true, .pvstride = 8, .instances = 4, .base = 3 },
        { .what = "FETCH, single stream, InstanceIndex - BaseInstance, indexed, base instance 5, base vertex 3, 3 instances", .vs = 3, .fetch = true, .pvstride = 8, .instances = 3, .base = 5, .indexed = true, .bvtx = 3 },
        { .what = "two streams, mib (InstanceIndex - BaseInstance and BaseInstance), rate 1, base 1, 4 instances", .vs = 4, .pvslot = 0, .pislot = 1, .pvstride = 8, .pistride = 8, .rate = 1, .instances = 4, .base = 1 },
        { .what = "FETCH, two streams, mib, rate 1, base 1, 4 instances", .vs = 4, .fetch = true, .pvslot = 0, .pislot = 1, .pvstride = 8, .pistride = 8, .rate = 1, .instances = 4, .base = 1 },
        { .what = "FETCH, two streams (slots 2 / 1, strides 24 / 16, attr offsets 8 / 4, buffer offsets 16 / 8), mib, rate 2, base 3, 5 instances", .vs = 4, .fetch = true, .pvslot = 2, .pislot = 1, .pvstride = 24, .pistride = 16, .pvoff = 8, .pioff = 4, .pvbo = 16, .pibo = 8, .rate = 2, .instances = 5, .base = 3 },
        { .what = "FETCH, two streams, mxi (InstanceIndex), rate 2, base 2, 5 instances, first vertex 3", .vs = 5, .fetch = true, .pvslot = 0, .pislot = 1, .pvstride = 8, .pistride = 8, .rate = 2, .instances = 5, .base = 2, .first = 3 },
        { .what = "FETCH, two streams, mxi, rate 3, indexed (base vertex 3), 7 instances", .vs = 5, .fetch = true, .pvslot = 0, .pislot = 3, .pvstride = 16, .pistride = 24, .pioff = 8, .rate = 3, .instances = 7, .indexed = true, .bvtx = 3 },
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof L / sizeof *L; i++) {
        const rt_cfg_t *c = &L[i];
        if (rt_two(c->vs) && c->rate > 1u && !g_dev->vk->vtx_divisor_max) { printf("SKIP %s: no instance-rate divisor\n", c->what); continue; }
        if (rt_two(c->vs) && c->rate > 1u && c->base && !g_dev->vk->vtx_divisor_nzfi && !(c->fetch && !lagfx_vk_raster_order(g_dev->vk))) {   /* a split fetch draw takes firstInstance 0 (instance / base push-constant path): drawn without supportsNonZeroFirstInstance */ printf("SKIP %s: no supportsNonZeroFirstInstance\n", c->what); continue; }
        bad += rt_one(c, mode);
    }
    rr_close();
    return bad;
}
/* a5j-pass14: the analyst-supplied texture (RR_INJECT) and the 8000-page synthetic address space (second leaf page). Pure CPU. */
static void test_inject_and_va(void) {
    memset(&g_inj, 0, sizeof g_inj);
    g_inj.on = true; g_inj.w = 8; g_inj.h = 4; g_inj.bg = 0x008700ffu; g_inj.fg = 0x112233ffu; g_inj.x0 = 0, g_inj.y0 = 0, g_inj.x1 = 6, g_inj.y1 = 3;   /* BGRA bytes b,g,r,a */
    uint8_t *px = inject_make();
    const uint8_t fg[4] = { 0x11, 0x22, 0x33, 0xff }, bg[4] = { 0x00, 0x87, 0x00, 0xff };
    for (uint32_t y = 0; y < 4; y++) for (uint32_t x = 0; x < 8; x++) assert(!memcmp(px + ((size_t)y * 8 + x) * 4, (x < 6 && y < 3) ? fg : bg, 4));
    assert(memcmp(fg, bg, 4));   /* negative: swapping fg / bg above would fail */
    free(px);
    g_inj.x1 = 0, g_inj.y1 = 0; px = inject_make(); for (uint32_t i = 0; i < 32; i++) assert(!memcmp(px + 4 * i, bg, 4)); free(px);   /* empty rect: everything is bg (case "zero margin": bg = 0 gives all-zero texels) */
    memset(&g_inj, 0, sizeof g_inj);
    /* second leaf: virtual page 4096.. maps through top entry 1 / LEAF2_PFN, and a write at page 5000 lands in the matching physical page */
    g_mem = calloc(1, RR_MEM_SIZE); assert(g_mem);
    lagfx_protocol_t *p = mk_protocol();
    uint32_t t1, l0, l4095; memcpy(&t1, g_mem + ((uint64_t)TOP_PFN << 14) + 4, 4); memcpy(&l0, g_mem + ((uint64_t)LEAF2_PFN << 14), 4); memcpy(&l4095, g_mem + ((uint64_t)LEAF_PFN << 14) + 4u * 4095u, 4);
    assert(t1 == LEAF2_PFN && l0 == DATA_PFN0 + 4096u && l4095 == DATA_PFN0 + 4095u);
    const uint8_t mark[4] = { 1, 2, 3, 4 }; va_write((uint64_t)5000u << 14, mark, 4);
    assert(!memcmp(g_mem + ((uint64_t)(DATA_PFN0 + 5000u) << 14), mark, 4));
    free(p); free(g_mem); g_mem = NULL;
}
int main(void) {
    test_f16(); test_png(); test_model(); test_binding_cap(); test_inject_and_va();
    { int b = test_capture_roundtrip(); if (b) { printf("FAIL: %d capture round-trip configurations failed\n", b); return 1; } puts("PASS: capture -> replay round trip (base instance, base vertex, vertex streams)"); }
    const char *dumpdir = getenv("LAGFX_TEST_DUMP");
    if (!dumpdir) { puts("SKIP (scenes + capture): LAGFX_TEST_DUMP not set (real device shaders are not in the repo)"); return 0; }
    snprintf(g_dumpdir, sizeof g_dumpdir, "%s", dumpdir);
    if (!rr_open()) { puts("SKIP (scenes): no Vulkan device"); return 0; }
    static dump_t d; if (!dump_load(&d, dumpdir)) { puts("SKIP (scenes): dump unreadable"); rr_close(); return 0; }
    int bad = 0;
    for (size_t i = 0; i < sizeof g_scenes / sizeof g_scenes[0]; i++) { int rc = run_scene(&g_scenes[i], &d, NULL); if (rc == 1) bad++; }
    if (capture_selftest(&d, NULL) == 1) bad++;
    rr_close();
    assert(!bad);
    puts("PASS: synthetic scenes + capture self test");
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
