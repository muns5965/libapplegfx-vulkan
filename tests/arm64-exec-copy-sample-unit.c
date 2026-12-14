/* ARM64 exec: a Blit-segment buffer -> texture copy (tag 300) followed by SAMPLING that texture in a draw. The texture is the one the guest samples, the render target is read back and
 * compared with an expected image computed HERE from the bytes the test put into the source buffer (a CPU model of the copy: row stride, buffer offset, destination origin), never from
 * the library. A fragment shader with an unnormalized sampler reads texel (x, y) of the 16 x 16 BGRA8 texture for pixel (x, y) (arm64-exec-res-shaders.h k_fs_unorm_spv, explicit LOD 0).
 * Cases: copy + draw in ONE exec (a Blit buffer and a Render buffer); a GPU-dirty source (an earlier 301 buffer copy changed it with flag 2 and no write-back, the guest copy is stale);
 * the same texture reused for a second copy + draw, then copy and draw in two different execs; a task root change (0x38) between the copy and the draw.
 * Harness: arm64-exec-run-unit.c (lavapipe + validation layer when LAGFX_VK_VALIDATION=1). SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "arm64-exec-res-shaders.h"   /* k_fs_unorm_spv */
extern uint64_t lagfx_vk_validation_msg_count;

#define REF_SAMP 8u
#define REF_SRC  30u            /* guest buffer the copy reads (a type-1 buffer) */
#define REF_BUFB 31u            /* a second buffer, the source of a GPU-side buffer copy */
#define VPN_SRC  18u
#define VPN_BUFB 19u
#define VA_BLIT  0xC000u        /* the Blit segment (VPN 3) */
#define TW 16u
#define TH 16u
#define VPN_VB_ 10u

/* second address space (a task root change): its own root / top / leaf and data pages */
#define PFN_ROOT_B 19u
#define PFN_TOP_B  20u
#define PFN_LEAF_B 21u
#define PFN_DATA_B 80u

static struct { VkShaderModule vs, fs; VkDescriptorSetLayout dsl; VkPipelineLayout pl; } g_c;
static bool cs_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)ref; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    memset(out, 0, sizeof *out);
    if (!g_c.vs) {
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_spv, .pCode = k_vs_spv };
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_c.vs) == VK_SUCCESS);
        ci.codeSize = sizeof k_fs_unorm_spv, ci.pCode = k_fs_unorm_spv;
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_c.fs) == VK_SUCCESS);
        VkDescriptorSetLayoutBinding b[2] = { { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT },
                                              { .binding = 25, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_c.dsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_c.dsl };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_c.pl) == VK_SUCCESS);
    }
    out->desc.vertex_shader = g_c.vs, out->desc.fragment_shader = g_c.fs;
    out->desc.layout = g_c.pl, out->dsl = g_c.dsl;
    out->desc.n_vtx_inputs = 1, out->desc.vtx_in_loc[0] = 0, out->desc.vtx_in_comp[0] = 2, out->desc.vtx_stride = 8;
    out->vertex_buffer_index = 0;
    /* blending off (the default state is source-over, which would mix the texel's alpha with the clear colour): the pixel is the sampled texel */
    out->desc.blend_set = 1, out->desc.blend_enable = 0, out->desc.blend_src_rgb = out->desc.blend_src_a = VK_BLEND_FACTOR_ONE, out->desc.blend_dst_rgb = out->desc.blend_dst_a = VK_BLEND_FACTOR_ZERO;
    out->desc.color_write_mask = 0xf, out->desc.masks_valid = 1;
    for (int i = 0; i < 4; i++) out->desc.color_write_masks[i] = 0xf;
    out->n_bind = 2;
    out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_IMAGE, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
    out->desc.fragment_spv = k_fs_unorm_spv, out->desc.fragment_spv_bytes = sizeof k_fs_unorm_spv;   /* the exec rewrites it per unnormalized use */
    out->bind[1].binding = 25, out->bind[1].kind = LAGFX_A64_BIND_SAMPLER, out->bind[1].stage = 1, out->bind[1].metal_index = 0;
    return true;
}

static void p32(uint8_t *b, uint32_t o, uint32_t v) { memcpy(b + o, &v, 4); }
static void w32_(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void w64_(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

/* the guest texture: 16 x 16 BGRA8 (80), one level, data page VPN_TEX3 */
static void put_tex16(void) {
    uint8_t t[512]; memset(t, 0, sizeof t);
    uint64_t tlen = TW * TH * 4u, stride = tlen; uint32_t tvp = VPN_TEX3;
    memcpy(t, &tlen, 8); memcpy(t + 8, &tvp, 4);
    uint16_t m16 = 1, s16 = 1; memcpy(t + 12, &m16, 2); memcpy(t + 14, &s16, 2); memcpy(t + 12 + 12, &stride, 8);
    { uint8_t *mp = t + 12 + 0x18; uint64_t off = 0, row = TW * 4u; uint32_t mw = TW, mh = TH, md = 1;
      memcpy(mp, &off, 8); memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec = 12 + 0x18 + 36u, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 2; d[2] = 80;
    uint32_t w = TW, h = TH, dep = 1; memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &dep, 4);
    uint16_t m2 = 1, sm = 1, ar = 1; memcpy(d + 16, &m2, 2); memcpy(d + 18, &sm, 2); memcpy(d + 20, &ar, 2);
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + 0x600, t, tsize);
    entry(REF_TEX3, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + 0x600);
}

/* all guest objects of one address space (written through va_write into space A; space B is a page-wise copy of A, see make_space_b) */
static void build_all(void) {
    build_objects();
    put_buffer_object(REF_SRC, 0x700, 0x4000, VPN_SRC);
    put_buffer_object(REF_BUFB, 0x720, 0x4000, VPN_BUFB);
    put_tex16();
    uint8_t sm[36]; memset(sm, 0, sizeof sm);
    p32(sm, 0, 3), p32(sm, 4, 36), p32(sm, 8, REF_SAMP), p32(sm, 12, 0x06000000u);   /* unnormalized coordinates, nearest, no mip filter */
    float lo = 0.f, hi = 3.4028235e38f; memcpy(sm + 20, &lo, 4), memcpy(sm + 24, &hi, 4);
    va_write(VA_PAY + 0x500, sm, sizeof sm);
    entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, 36, VA_PAY + 0x500);
    const float v[6] = { -1.f, -1.f, 3.f, -1.f, -1.f, 3.f };   /* one triangle covering the whole target */
    va_write((uint64_t)VPN_VB << 14, v, sizeof v);
}

/* ---- commands of the 0x38 / 0x44 handlers (a task root change is the real 0x38 on an existing task) ---- */
static void cmd38(lagfx_protocol_t *p, uint32_t task, uint32_t root) { uint32_t w[4] = { task * 2u, 0, 0, root }; submit(p, 0x38, 0, w, 4); }
static void cmd44(lagfx_protocol_t *p, uint32_t task) { uint32_t l[7] = { task, VA_OBJ, 0, 0x30000, 0, 0x3000, 0x1000 }; submit(p, 0x44, 0, l, 7); }

static bool g_dual;   /* space B exists: command buffers written to A are mirrored into B's pages as well (the guest has its own copy in each space) */
static lagfx_protocol_t *cs_start(void) {
    g_dual = false;
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    cmd38(p, 1, ROOT_PFN); cmd44(p, 1);
    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, 1);
    assert(t && t->root_page_pfn == ROOT_PFN && t->lists_set);
    build_all();
    lagfx_a64_exec_set_pipeline_resolver(p, cs_resolver, NULL);
    return p;
}
static void cs_done(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); free(p); }

/* address space B: the page tables on PFN_ROOT_B, and every data page of A copied (identical object table / payloads), so the same refs mean the same objects there */
static uint8_t *pg_b(uint32_t vpn) { return g_mem + ((uint64_t)(PFN_DATA_B + vpn) << 14); }
static uint8_t *pg_a(uint32_t vpn) { return g_mem + ((uint64_t)(DATA_PFN0 + vpn) << 14); }
static void make_space_b(void) {
    g_dual = true;
    put32((uint64_t)PFN_ROOT_B << 14, PFN_TOP_B); put32(((uint64_t)PFN_ROOT_B << 14) + 4, 2);
    put32((uint64_t)PFN_TOP_B << 14, PFN_LEAF_B);
    for (uint32_t v = 0; v < NVPN; v++) { put32(((uint64_t)PFN_LEAF_B << 14) + 4u * v, PFN_DATA_B + v); memcpy(pg_b(v), pg_a(v), 0x4000); }
}

/* ---- Blit segment (tag 300 / 301 layouts as in tests/arm64-exec-blit-unit.c, from pvg_metal.m blit()) ---- */
typedef struct { uint8_t b[1024]; uint32_t n; } blit_t;
static uint8_t *badd(blit_t *c, uint32_t tag, uint32_t payload) { uint8_t *p = c->b + c->n; memset(p, 0, 8 + payload); w32_(p, tag); w32_(p + 4, 8 + payload); c->n += 8 + payload; return p + 8; }
static void b300(blit_t *c, uint32_t buf, uint32_t tex, uint64_t off, uint64_t row, uint64_t img, uint64_t w, uint64_t h, uint64_t ox, uint64_t oy) {
    uint8_t *p = badd(c, 300, 0x58); w32_(p, buf); w32_(p + 4, tex); w64_(p + 8, off); w64_(p + 0x10, row); w64_(p + 0x18, img); w64_(p + 0x20, w); w64_(p + 0x28, h); w64_(p + 0x30, 1);
    w64_(p + 0x38, ox); w64_(p + 0x40, oy);
}
static void b301(blit_t *c, uint32_t a, uint32_t b, uint64_t so, uint64_t dof, uint64_t n) { uint8_t *p = badd(c, 301, 0x20); w32_(p, a); w32_(p + 4, b); w64_(p + 8, so); w64_(p + 0x10, dof); w64_(p + 0x18, n); }

/* One exec: nres resources {ref, flags}; optionally a Blit buffer (blit != NULL) and / or a Render buffer (draw: pass on REF_TEX with the sampling draw, VA_CMD). */
static void cs_exec(lagfx_protocol_t *p, const uint32_t (*rf)[2], uint32_t nres, const blit_t *blit, bool draw) {
    uint32_t w[3 + 2 * 12 + 8], n = 0, nb = (blit ? 1u : 0u) + (draw ? 1u : 0u);
    uint64_t boff[2], blen[2]; uint32_t k = 0;
    if (blit) {
        uint8_t seg[1100]; uint32_t total = 8 + blit->n;
        w32_(seg, total); w32_(seg + 4, 2 /* Blit */); memcpy(seg + 8, blit->b, blit->n);
        va_write(VA_BLIT, seg, total); boff[k] = VA_BLIT, blen[k] = total; k++;
    }
    if (draw) {
        static const double blue[4] = { 0, 0, 1, 1 };   /* a skipped draw leaves the clear colour */
        cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
        uint8_t r[12]; p32(r, 0, 0), p32(r, 4, 1), p32(r, 8, REF_TEX3); cb_cmd(114, r, 12);
        p32(r, 8, REF_SAMP); cb_cmd(112, r, 12);
        cb_draw(0, 3);
        boff[k] = VA_CMD, blen[k] = cb_finish(); k++;
    }
    if (g_dual) { memcpy(pg_b(VA_CMD >> 14), pg_a(VA_CMD >> 14), 0x4000); memcpy(pg_b(VA_BLIT >> 14), pg_a(VA_BLIT >> 14), 0x4000); }
    w[n++] = 1; w[n++] = nres; w[n++] = nb;
    for (uint32_t i = 0; i < nres; i++) { w[n++] = rf[i][0]; w[n++] = rf[i][1]; }
    for (uint32_t i = 0; i < nb; i++) { w[n++] = (uint32_t)boff[i]; w[n++] = (uint32_t)(boff[i] >> 32); w[n++] = (uint32_t)blen[i]; w[n++] = (uint32_t)(blen[i] >> 32); }
    submit(p, 0x43, 0, w, n);
    assert(p->diag2.exec.run.submit_failed == 0);
}
static void cs_read(lagfx_protocol_t *p, uint8_t *img) {
    lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1);
    assert(te && lagfx_a64_exec_readback_texture(p, te, REF_TEX, img, RT_W * RT_H * 4, NULL, NULL));
}

/* ---- the CPU model ---- */
static uint32_t g_model[TH][TW];   /* texel (x, y) as the u32 a BGRA8 pixel reads back */
static uint32_t bg(uint32_t salt, uint32_t x, uint32_t y) { return 0xff000000u | ((x * 13u + salt) & 0xffu) << 16 | ((y * 11u + salt * 3u) & 0xffu) << 8 | (((x ^ y) * 7u + salt) & 0xffu); }
static void model_fill_bg(uint32_t salt) { for (uint32_t y = 0; y < TH; y++) for (uint32_t x = 0; x < TW; x++) g_model[y][x] = bg(salt, x, y); }
static void put_tex_guest(uint8_t *page_dst, uint32_t salt) {   /* the guest's texture bytes (what flag 1 uploads) */
    uint32_t d[TW * TH]; for (uint32_t y = 0; y < TH; y++) for (uint32_t x = 0; x < TW; x++) d[y * TW + x] = bg(salt, x, y);
    memcpy(page_dst, d, sizeof d);
}
/* copy from `src` (the buffer bytes the GPU holds): w x h texels at buffer offset off, row stride row, to origin (ox, oy) */
static void model_copy(const uint8_t *src, uint32_t off, uint32_t row, uint32_t w, uint32_t h, uint32_t ox, uint32_t oy) {
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) memcpy(&g_model[oy + y][ox + x], src + off + y * row + x * 4u, 4);
}
static void src_pattern(uint8_t *b, uint32_t n, uint32_t seed) { for (uint32_t i = 0; i < n; i++) b[i] = (uint8_t)((i * 37u + seed * 101u + (i >> 5) * 13u) ^ (seed * 29u)); }

static uint32_t cs_compare(const char *what, const uint8_t *img) {
    uint32_t bad = 0;
    for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) {
        uint32_t got = px(img, x, y), want = g_model[y][x];
        if (got != want) { if (bad < 6) fprintf(stderr, "%s (%u,%u): got %08x want %08x\n", what, x, y, got, want); bad++; }
    }
    if (bad) fprintf(stderr, "%s: %u of %u pixels differ\n", what, bad, RT_W * RT_H);
    return bad;
}
static int g_fail;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, m); g_fail++; } } while (0)

#define COPY_OFF 0x100u
#define COPY_ROW 80u

/* (1) copy and draw in ONE exec: buffer offset 0x100, row stride 80, destination origin (8, 4); the texture's other texels are the guest's own data (uploaded with flag 1) */
static void test_copy_then_draw_same_exec(void) {
    int f0 = g_fail;
    lagfx_protocol_t *p = cs_start();
    uint8_t src[0x4000]; src_pattern(src, sizeof src, 1); va_write((uint64_t)VPN_SRC << 14, src, sizeof src);
    uint8_t tg[0x4000]; memset(tg, 0, sizeof tg); put_tex_guest(tg, 5); va_write((uint64_t)VPN_TEX3 << 14, tg, TW * TH * 4u);
    model_fill_bg(5); model_copy(src, COPY_OFF, COPY_ROW, 8, 8, 8, 4);
    blit_t b = {0}; b300(&b, REF_SRC, REF_TEX3, COPY_OFF, COPY_ROW, COPY_ROW * 8u, 8, 8, 8, 4);
    const uint32_t rf2[5][2] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { REF_SRC, 1 }, { REF_TEX3, 1 | 2 } };
    cs_exec(p, rf2, 5, &b, true);
    uint8_t img[RT_W * RT_H * 4]; cs_read(p, img);
    CHECK(p->diag2.exec.run.draws == 1 && p->diag2.exec.run.draws_skipped == 0 && p->diag2.exec.pipe.desc_unbound == 0, "the sampling draw ran");
    CHECK(cs_compare("copy+draw, one exec", img) == 0, "the draw samples the texels the copy wrote (and the guest's texels around them)");
    /* control: the model of the texture WITHOUT the copy differs from the expected image, so the compare above tells copy from no copy */
    uint32_t differ = 0; for (uint32_t y = 4; y < 12; y++) for (uint32_t x = 8; x < 16; x++) differ += g_model[y][x] != bg(5, x, y);
    CHECK(differ > 40, "control: the copied region is distinguishable from the guest texture");
    cs_done(p);
    if (g_fail == f0) puts("PASS: Blit 300 (offset 0x100, row 80, origin (8,4)) then a draw sampling the texture in the same exec: render target == CPU model");
}

/* (2) GPU-dirty source: a 301 buffer copy BUFB -> SRC changes SRC on the GPU only (flags 1|2, no flag 4: the guest's SRC bytes stay the OLD ones and are stale); a later exec (SRC flag 0)
 * copies SRC to the texture and draws: the texture holds the GPU bytes, not the stale guest bytes */
static void test_gpu_dirty_source(void) {
    int f0 = g_fail;
    lagfx_protocol_t *p = cs_start();
    uint8_t s[0x4000], bb[0x4000], model_src[0x4000];
    src_pattern(s, sizeof s, 2); src_pattern(bb, sizeof bb, 3);
    va_write((uint64_t)VPN_SRC << 14, s, sizeof s); va_write((uint64_t)VPN_BUFB << 14, bb, sizeof bb);
    uint8_t tg[0x4000]; memset(tg, 0, sizeof tg); put_tex_guest(tg, 9); va_write((uint64_t)VPN_TEX3 << 14, tg, TW * TH * 4u);
    memcpy(model_src, s, sizeof s); memcpy(model_src + 0x1c0, bb + 0x40, 0x400);   /* the GPU copy: BUFB[0x40, +0x400) -> SRC[0x1c0, ...) */
    blit_t b1 = {0}; b301(&b1, REF_BUFB, REF_SRC, 0x40, 0x1c0, 0x400);
    const uint32_t r1[2][2] = { { REF_BUFB, 1 }, { REF_SRC, 1 | 2 } };
    cs_exec(p, r1, 2, &b1, false);
    /* exec 2: copy SRC (offset 0x200, row 64, 8 x 8 -> origin (2, 6): inside the GPU-written range 0x1c0..0x5c0) then draw; the guest's SRC pages still hold `s` and are not re-uploaded */
    model_fill_bg(9); model_copy(model_src, 0x200, 64, 8, 8, 2, 6);
    blit_t b2 = {0}; b300(&b2, REF_SRC, REF_TEX3, 0x200, 64, 64 * 8u, 8, 8, 2, 6);
    const uint32_t r2[5][2] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { REF_SRC, 0 }, { REF_TEX3, 1 | 2 } };
    cs_exec(p, r2, 5, &b2, true);
    uint8_t img[RT_W * RT_H * 4]; cs_read(p, img);
    CHECK(p->diag2.exec.run.draws == 1, "the draw ran");
    CHECK(cs_compare("gpu-dirty source", img) == 0, "the copy read the GPU's bytes of the source buffer, not the stale guest copy");
    uint32_t differ = 0; { uint32_t save[TH][TW]; memcpy(save, g_model, sizeof save); model_fill_bg(9); model_copy(s, 0x200, 64, 8, 8, 2, 6);
      for (uint32_t y = 0; y < TH; y++) for (uint32_t x = 0; x < TW; x++) differ += g_model[y][x] != save[y][x];
      memcpy(g_model, save, sizeof save); }
    CHECK(differ > 40, "control: copying the stale guest bytes would give another image");
    cs_done(p);
    if (g_fail == f0) puts("PASS: GPU-dirty source buffer (301 copy, flag 2, no write-back) -> 300 into the texture -> draw: the GPU bytes are sampled, the stale guest bytes are not");
}

/* (3) the same texture again: a second copy + draw over the first one's texels (GPU content kept, guest zeros / old bytes not re-uploaded with flag 2 only), then the copy and the draw in two
 * different execs */
static void test_reuse_texture(void) {
    int f0 = g_fail;
    lagfx_protocol_t *p = cs_start();
    uint8_t s1[0x4000], s2[0x4000], s3[0x4000], img[RT_W * RT_H * 4];
    src_pattern(s1, sizeof s1, 4); src_pattern(s2, sizeof s2, 6); src_pattern(s3, sizeof s3, 8);
    va_write((uint64_t)VPN_SRC << 14, s1, sizeof s1);
    uint8_t tg[0x4000]; memset(tg, 0, sizeof tg); put_tex_guest(tg, 21); va_write((uint64_t)VPN_TEX3 << 14, tg, TW * TH * 4u);
    model_fill_bg(21); model_copy(s1, COPY_OFF, COPY_ROW, 8, 8, 8, 4);
    blit_t b = {0}; b300(&b, REF_SRC, REF_TEX3, COPY_OFF, COPY_ROW, COPY_ROW * 8u, 8, 8, 8, 4);
    const uint32_t ra[5][2] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { REF_SRC, 1 }, { REF_TEX3, 1 | 2 } };
    cs_exec(p, ra, 5, &b, true); cs_read(p, img);
    CHECK(cs_compare("reuse, first", img) == 0, "first copy + draw");
    /* second: the guest rewrites SRC (flag 1) and the texture is only GPU-changed (flag 2); the copy overlaps the first one's region (origin (4, 2), 8 x 8: columns 8..11, rows 4..9 overlap) */
    va_write((uint64_t)VPN_SRC << 14, s2, sizeof s2);
    model_copy(s2, 0x40, 48, 8, 8, 4, 2);
    blit_t b2 = {0}; b300(&b2, REF_SRC, REF_TEX3, 0x40, 48, 48 * 8u, 8, 8, 4, 2);
    const uint32_t rb[5][2] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { REF_SRC, 1 }, { REF_TEX3, 2 } };
    cs_exec(p, rb, 5, &b2, true); cs_read(p, img);
    CHECK(cs_compare("reuse, second", img) == 0, "second copy + draw: the new texels over the old ones, the rest kept");
    /* third: copy only (a row of 16 texels to the bottom), then the draw in the NEXT exec without any copy */
    va_write((uint64_t)VPN_SRC << 14, s3, sizeof s3);
    model_copy(s3, 0x300, 64, 16, 2, 0, 14);
    blit_t b3 = {0}; b300(&b3, REF_SRC, REF_TEX3, 0x300, 64, 64 * 2u, 16, 2, 0, 14);
    const uint32_t rc[2][2] = { { REF_SRC, 1 }, { REF_TEX3, 2 } };
    cs_exec(p, rc, 2, &b3, false);
    const uint32_t rd_[5][2] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { REF_SRC, 0 }, { REF_TEX3, 0 } };
    cs_exec(p, rd_, 5, NULL, true); cs_read(p, img);
    CHECK(cs_compare("reuse, copy and draw in two execs", img) == 0, "the draw of the next exec samples what the earlier exec's copy wrote");
    cs_done(p);
    if (g_fail == f0) puts("PASS: one texture reused: second copy + draw overlays the first, then copy in one exec and draw in the next: render target == CPU model each time");
}

/* (4) a task root change between the copy and the draw. Space A and space B hold the same object table; only the texture's data page and the source buffer's data differ. The copy runs in A;
 * after 0x38 (root B) + 0x44 the draw must sample a texture made from B's pages (a NEW object, the redefine tests' "FRESH"), never the image the copy wrote under A. A copy + draw in B then
 * uses B's source buffer. Control: without the root change the draw does see the copy. */
static void test_root_change_between_copy_and_draw(void) {
    int f0 = g_fail;
    uint8_t img[RT_W * RT_H * 4], sa[0x4000], sbv[0x4000];
    src_pattern(sa, sizeof sa, 10); src_pattern(sbv, sizeof sbv, 11);
    for (int change = 0; change < 2; change++) {
        for (int flags_b = 0; flags_b < 2; flags_b++) {
            if (!change && flags_b) continue;
            lagfx_protocol_t *p = cs_start();
            va_write((uint64_t)VPN_SRC << 14, sa, sizeof sa);
            uint8_t tg[0x4000]; memset(tg, 0, sizeof tg); put_tex_guest(tg, 30); va_write((uint64_t)VPN_TEX3 << 14, tg, TW * TH * 4u);
            make_space_b();
            memcpy(pg_b(VPN_SRC), sbv, sizeof sbv); memset(pg_b(VPN_TEX3), 0, 0x4000); put_tex_guest(pg_b(VPN_TEX3), 77);
            blit_t b = {0}; b300(&b, REF_SRC, REF_TEX3, COPY_OFF, COPY_ROW, COPY_ROW * 8u, 8, 8, 8, 4);
            const uint32_t r1[3][2] = { { REF_SRC, 1 }, { REF_TEX3, 1 | 2 }, { REF_TEX, 2 } };
            cs_exec(p, r1, 3, &b, false);
            model_fill_bg(30); model_copy(sa, COPY_OFF, COPY_ROW, 8, 8, 8, 4);
            uint32_t r2f = change ? (flags_b ? 1u : 0u) : 0u;
            if (change) { cmd38(p, 1, PFN_ROOT_B); cmd44(p, 1); lagfx_task_entry_t *t = lagfx_protocol_find_task(p, 1); assert(t && t->root_page_pfn == PFN_ROOT_B); model_fill_bg(77); }
            const uint32_t r2[5][2] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { REF_SRC, 0 }, { REF_TEX3, r2f } };
            cs_exec(p, r2, 5, NULL, true); cs_read(p, img);
            char nm[96]; snprintf(nm, sizeof nm, "root change=%d guest flag on texture=%u: draw after the change", change, r2f);
            CHECK(p->diag2.exec.run.draws == 1, "the draw ran");
            CHECK(cs_compare(nm, img) == 0, change ? "after a root change the draw samples a fresh texture from the new address space, not the copy's result"
                                                    : "control: without a root change the draw samples the copy");
            if (change) {   /* a copy + draw in the new space reads the NEW space's source buffer */
                model_fill_bg(77); model_copy(sbv, COPY_OFF, COPY_ROW, 8, 8, 8, 4);
                const uint32_t r3[5][2] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { REF_SRC, 1 }, { REF_TEX3, 2 } };
                cs_exec(p, r3, 5, &b, true); cs_read(p, img);
                CHECK(cs_compare("copy + draw in the new address space", img) == 0, "copy + draw after the root change reads the new space's source buffer");
                /* and the old space's pages never saw the GPU's texels */
                uint8_t chk[TW * TH * 4]; memcpy(chk, pg_a(VPN_TEX3), sizeof chk);
                uint32_t exp_a[TW * TH]; for (uint32_t y = 0; y < TH; y++) for (uint32_t x = 0; x < TW; x++) exp_a[y * TW + x] = bg(30, x, y);
                CHECK(!memcmp(chk, exp_a, sizeof chk), "space A's texture page was not touched");
            }
            cs_done(p);
        }
    }
    if (g_fail == f0) puts("PASS: task root change (0x38) between a copy and the draw: the draw samples the new address space's texture, not the old copy; control without a change sees the copy");
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    test_copy_then_draw_same_exec();
    test_gpu_dirty_source();
    test_reuse_texture();
    test_root_change_between_copy_and_draw();
    CHECK(lagfx_vk_validation_msg_count == 0, "no validation-layer messages");
    struct lagfx_vk_state *vk = g_dev->vk;
    if (g_c.vs) vkDestroyShaderModule(vk->device, g_c.vs, NULL);
    if (g_c.fs) vkDestroyShaderModule(vk->device, g_c.fs, NULL);
    if (g_c.pl) vkDestroyPipelineLayout(vk->device, g_c.pl, NULL);
    if (g_c.dsl) vkDestroyDescriptorSetLayout(vk->device, g_c.dsl, NULL);
    lagfx_device_free(g_dev);
    free(g_mem);
    puts(g_fail ? "FAILED" : "ALL PASS");
    return g_fail != 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
