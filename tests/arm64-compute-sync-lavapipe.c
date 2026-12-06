/* ARM64 exec: memory visibility / ordering BETWEEN GPU command classes inside ONE 0x43 exec (one command buffer, one submit), run on lavapipe against CPU references.
 *   (1) Compute -> Render : a compute dispatch writes (a) the vertex buffer / (b) a storage texture that a LATER draw of the same exec reads.
 *   (2) Render -> Compute : a draw writes (a) a storage buffer from the fragment shader / (b) its colour target, and a LATER dispatch of the same exec reads it.
 *   (3) Compute -> Compute: two dispatches, the second reads the first one's output (same segment, two segments, and a ping-pong that adds a write-after-read on the first input).
 * Each class is a separate guest buffer = segment of the exec (type 1 compute, type 0 render), exactly the shape the walker in arm64_exec_decode.c feeds to lagfx_a64_exec_segment.
 * Every case has a negative control (the producer is left out) so that a pass cannot be an accident of zero-filled memory. The scaffolding is the one of arm64-exec-run-unit.c (included, as
 * arm64-exec-texview-unit.c does) plus the compute fixtures of arm64-compute-unit.c (GLSL kernel k_cmp_spv: o[g] = a[g]*3+7) and arm64-compute-tex-unit.c (hand-written AIR kernel
 * cmp_tex_scale.air.bc: dst.write(src.sample(...) * scale[0])).
 *
 * WHAT THIS PROVES AND WHAT NOT: lavapipe is a CPU rasteriser that runs the recorded commands in order, so a missing barrier cannot corrupt a result here. These tests pin the DATA FLOW
 * (the right buffers / images are bound and read after being produced, no stale guest copy overwrites GPU data, write-back is intact) and, with LAGFX_VK_VALIDATION=1, that the recording is valid.
 * They do NOT prove GPU visibility on Adreno / Turnip. For the hazard question itself run this binary with the validation layer's synchronization validation, which checks the recorded
 * barriers against a hazard model independent of the ICD:  VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT LAGFX_VK_VALIDATION_PRINT=1 (see the file header notes in the report).
 * Compute stays default-OFF in the product: this file sets LAGFX_ARM64_COMPUTE / LAGFX_ARM64_COMPUTE_TEX itself, only for this process.
 * SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "protocol/arm64_compute.h"
#include "arm64-compute-kernel.h"
#include "arm64-compute-sync-shaders.h"
#include "air2spv/translate.h"

#ifndef LAGFX_TEST_FIXTURE_DIR
#define LAGFX_TEST_FIXTURE_DIR "tests/fixtures"
#endif
extern uint64_t lagfx_vk_validation_msg_count;

#define S_CIN    30u      /* compute input buffer (VPN_CIN) */
#define S_COUT   31u      /* compute output buffer */
#define S_CPIPE  32u      /* serialized compute pipeline (GLSL kernel via the injected resolver) */
#define S_MID    33u
#define S_SSBO   35u      /* storage buffer the fragment shader writes */
#define S_FN     36u
#define S_TSRC   37u
#define S_TDST   38u
#define S_TSCALE 39u
#define S_TRT    41u      /* 8 x 8 RGBA16Float render target of the Render -> Compute texture case */
#define VPN_TRT  22u
#define S_TPIPE  40u      /* serialized tile / kernel pipeline of the AIR kernel */
#define VPN_CIN   8u
#define VPN_COUT  9u
#define VPN_LIBS  6u
#define VPN_MID   21u
#define VPN_SSBO  20u
#define VPN_TSRC  17u
#define VPN_TDST  18u
#define VPN_TSCALE 19u
#define NELEM 256u
#define SEG_STRIDE 0x2000u   /* guest VA distance of the segments of one exec */

#define SY(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

/* ---- compute segment builder (records as in arm64-compute-unit.c) ---- */
static uint8_t sy_seg[1024]; static uint32_t sy_n;
static void sw32(uint8_t *b, uint32_t v) { memcpy(b, &v, 4); }
static void sw64(uint8_t *b, uint64_t v) { memcpy(b, &v, 8); }
static void srec(uint32_t tag, const void *pay, uint32_t n) { sw32(sy_seg + sy_n, tag); sw32(sy_seg + sy_n + 4, 8 + n); if (n) memcpy(sy_seg + sy_n + 8, pay, n); sy_n += 8 + n; }
static void c_begin(void) { memset(sy_seg, 0, sizeof sy_seg); sy_n = 8; }
static void c_pipe(uint32_t ref) { srec(208, &ref, 4); }
static void c_buf(uint32_t first, uint32_t ref, uint64_t off) { uint8_t r[20]; sw32(r, first); sw32(r + 4, 1); sw32(r + 8, ref); sw64(r + 12, off); srec(203, r, 20); }
static void c_disp(uint64_t gx, uint64_t gy, uint64_t tgx, uint64_t tgy) { uint8_t r[48] = {0}; sw64(r, gx); sw64(r + 8, gy); sw64(r + 16, 1); sw64(r + 24, tgx); sw64(r + 32, tgy); sw64(r + 40, 1); srec(200, r, 48); }
static void c_end(uint64_t va) { sw32(sy_seg, sy_n); sw32(sy_seg + 4, 1u); va_write(va, sy_seg, sy_n); }   /* type 1 */
static void r_end(uint64_t va) { uint32_t seglen = g_cbn, info = 0; memcpy(g_cb, &seglen, 4); memcpy(g_cb + 4, &info, 4); va_write(va, g_cb, g_cbn); }   /* type 0, no continuation */

typedef struct { uint32_t ref, flags; } sy_res_t;
typedef struct { uint64_t va; uint32_t len; } sy_segd_t;
static void sy_exec(lagfx_protocol_t *p, const sy_res_t *res, uint32_t nres, const sy_segd_t *seg, uint32_t nseg) {
    uint32_t w[3 + 2 * 16 + 4 * 4], n = 0;
    w[n++] = 1; w[n++] = nres; w[n++] = nseg;
    for (uint32_t i = 0; i < nres; i++) { w[n++] = res[i].ref; w[n++] = res[i].flags; }
    for (uint32_t i = 0; i < nseg; i++) { uint64_t off = seg[i].va, l = seg[i].len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(p, 0x43, 0, w, n);
}

/* ---- compute resolvers ---- */
static bool sy_cresolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx; (void)p; (void)task;
    if (ref != S_CPIPE) return false;
    memset(out, 0, sizeof *out);
    out->spv = malloc(sizeof k_cmp_spv); memcpy(out->spv, k_cmp_spv, sizeof k_cmp_spv); out->spv_len = sizeof k_cmp_spv; strcpy(out->entry, "main");
    out->n_bind = 2;
    out->bind[0] = (lagfx_a64_bind_t){ .binding = 0, .kind = LAGFX_A64_BIND_BUFFER, .metal_index = 0, .writable = 0 };
    out->bind[1] = (lagfx_a64_bind_t){ .binding = 1, .kind = LAGFX_A64_BIND_BUFFER, .metal_index = 1, .writable = 1 };
    return true;
}

/* ---- render resolver: mode 0 = the constant-red pipeline of arm64-exec-run-unit.c, 1 = fragment shader writing a storage buffer, 2 = fragment shader fetching a texel of a sampled texture ---- */
static int sy_rmode;
static VkShaderModule sy_vs, sy_fs[3];
static VkDescriptorSetLayout sy_dsl[3]; static VkPipelineLayout sy_pl[3];
static bool sy_rresolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    if (sy_rmode == 0) return resolver(c, p, t, ref, e, out);
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    memset(out, 0, sizeof *out);
    if (!sy_vs) { VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_spv, .pCode = k_vs_spv }; assert(vkCreateShaderModule(vk->device, &ci, NULL, &sy_vs) == VK_SUCCESS); }
    int m = sy_rmode;
    if (!sy_fs[m]) {
        const uint32_t *code = m == 1 ? k_sy_fs_ssbo_spv : k_sy_fs_texfetch_spv; size_t bytes = m == 1 ? sizeof k_sy_fs_ssbo_spv : sizeof k_sy_fs_texfetch_spv;
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code };
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &sy_fs[m]) == VK_SUCCESS);
        VkDescriptorSetLayoutBinding b = { .binding = 24, .descriptorType = m == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &sy_dsl[m]) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &sy_dsl[m] };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &sy_pl[m]) == VK_SUCCESS);
    }
    out->desc.vertex_shader = sy_vs, out->desc.fragment_shader = sy_fs[m];
    out->desc.layout = sy_pl[m], out->dsl = sy_dsl[m];
    out->desc.n_vtx_inputs = 1, out->desc.vtx_in_loc[0] = 0, out->desc.vtx_in_comp[0] = 2, out->desc.vtx_stride = 8;
    out->vertex_buffer_index = 0;
    /* blending explicitly OFF, all channels written: the unset default of the pipeline builder is premultiplied-alpha blending (ONE, ONE_MINUS_SRC_ALPHA), which would mix the fetched texel with the clear colour */
    out->desc.blend_set = 1, out->desc.blend_enable = 0, out->desc.blend_src_rgb = out->desc.blend_src_a = VK_BLEND_FACTOR_ONE, out->desc.blend_dst_rgb = out->desc.blend_dst_a = VK_BLEND_FACTOR_ZERO;
    out->desc.color_write_mask = 0xf, out->desc.masks_valid = 1;
    for (int i = 0; i < 4; i++) out->desc.color_write_masks[i] = 0xf;
    out->n_bind = 1;
    out->bind[0].binding = 24, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
    if (m == 1) out->bind[0].kind = LAGFX_A64_BIND_BUFFER, out->bind[0].writable = 1; else out->bind[0].kind = LAGFX_A64_BIND_IMAGE;
    return true;
}

/* ---- guest objects ---- */
static void put_ser_compute_pipe(void) { uint8_t pl[16] = {0}; sw32(pl, 0x33); sw32(pl + 4, 16); sw32(pl + 8, S_CPIPE); va_write(VA_PAY + 0xa00, pl, 16); entry(S_CPIPE, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0xa00); }
static lagfx_protocol_t *sy_new(int rmode) {
    sy_rmode = rmode;
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, sy_rresolver, NULL);
    return p;
}
static void sy_done(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); unmk(p); }
static void put_floats_vb(const float *v, uint32_t nfloat) { uint8_t z[0x100] = {0}; va_write((uint64_t)VPN_VB << 14, z, sizeof z); va_write((uint64_t)VPN_VB << 14, v, nfloat * 4u); }
static void rd_guest(uint32_t vpn, void *dst, uint32_t n) { memcpy(dst, g_mem + ((uint64_t)(DATA_PFN0 + vpn) << 14), n); }
static void render_triangle_cmds(uint32_t rt_ref, uint16_t load, const double clr[4], double dim) {
    cb_reset(); cb_pass(rt_ref, load, clr); cb_viewport(dim, dim); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
}
static int common_checks(lagfx_protocol_t *p, const char *what, uint64_t want_disp, uint64_t want_draws) {
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run; __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    printf("  %s: execs=%llu submits=%llu submit_failed=%llu draws=%llu dispatches=%llu skip_unbound=%llu skip_tex=%llu desc_unbound=%llu\n", what, (unsigned long long)R->execs, (unsigned long long)R->submits,
           (unsigned long long)R->submit_failed, (unsigned long long)R->draws, (unsigned long long)C->dispatches, (unsigned long long)C->skip_unbound, (unsigned long long)C->skip_tex, (unsigned long long)p->diag2.exec.pipe.desc_unbound);
    SY(R->execs == 1 && R->submits == 1 && R->submit_failed == 0);
    SY(C->dispatches == want_disp && R->draws == want_draws);
    SY(p->diag2.exec.pipe.desc_unbound == 0);
    return 0;
}

/* The three words a thread writes: o = a*3+7 (k_cmp_spv). inv3 = 3^-1 mod 2^32, so a chosen `a` makes the output an exact bit pattern (here: float vertices). */
static uint32_t inv3_in(uint32_t want) { return (want - 7u) * 0xAAAAAAABu; }

/* ================= (1a) Compute -> Render: the dispatch produces the VERTEX BUFFER the draw uses ================= */
static int c2r_vertex(bool with_compute) {
    lagfx_protocol_t *p = sy_new(0);
    lagfx_a64_exec_set_compute_resolver(p, sy_cresolver, NULL);
    put_buffer_object(S_CIN, 0x800, 0x4000, VPN_CIN); put_buffer_object(S_COUT, 0x820, 0x4000, VPN_COUT); put_ser_compute_pipe();
    const float zero[6] = {0};
    put_floats_vb(zero, 6);                                         /* the guest's vertex data is all zero: a draw that sees only this is degenerate and paints nothing */
    const float tri[6] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f };
    uint32_t in[NELEM] = {0}; for (uint32_t i = 0; i < 6; i++) { uint32_t bits; memcpy(&bits, &tri[i], 4); in[i] = inv3_in(bits); }
    va_write((uint64_t)VPN_CIN << 14, in, sizeof in);
    /* the compute output buffer IS the draw's vertex buffer (REF_VB is the guest buffer at VPN_VB): bind REF_VB as the kernel's output */
    static const double green[4] = { 0, 1, 0, 1 };
    c_begin(); c_pipe(S_CPIPE); c_buf(0, S_CIN, 0); c_buf(1, REF_VB, 0); c_disp(4, 1, 64, 1); c_end(VA_CMD);
    render_triangle_cmds(REF_TEX, 2, green, RT_W); cb_draw(0, 3); r_end(VA_CMD + SEG_STRIDE);
    sy_segd_t sg[2] = { { VA_CMD, sy_n }, { VA_CMD + SEG_STRIDE, g_cbn } };
    const sy_res_t res[] = { { REF_TEX, 2 }, { S_CIN, 1 }, { REF_VB, 1 }, { REF_PIPE, 0 } };
    if (with_compute) sy_exec(p, res, 4, sg, 2); else sy_exec(p, res, 4, sg + 1, 1);
    uint8_t img[RT_W * RT_H * 4]; lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1);
    SY(te && lagfx_a64_exec_readback_texture(p, te, REF_TEX, img, sizeof img, NULL, NULL));
    if (common_checks(p, with_compute ? "compute -> render (vertex buffer)" : "control: no compute", with_compute ? 1 : 0, 1)) return 1;
    if (with_compute) { SY(px(img, 8, 8) == RED && px(img, 0, 0) == GREEN && px(img, 15, 15) == GREEN); }
    else { for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) SY(px(img, x, y) == GREEN); }   /* control: nothing was produced, nothing is drawn */
    sy_done(p);
    return 0;
}

/* ================= (2a) Render -> Compute: the FRAGMENT SHADER writes a storage buffer the next dispatch reads ================= */
static int r2c_ssbo(bool with_render) {
    lagfx_protocol_t *p = sy_new(1);
    lagfx_a64_exec_set_compute_resolver(p, sy_cresolver, NULL);
    put_buffer_object(S_SSBO, 0x800, 0x4000, VPN_SSBO); put_buffer_object(S_COUT, 0x820, 0x4000, VPN_COUT); put_ser_compute_pipe();
    const float full[6] = { -1.f, -1.f, 3.f, -1.f, -1.f, 3.f };    /* one triangle covering every pixel of the 16 x 16 target: the shader writes all 256 words */
    put_floats_vb(full, 6);
    uint32_t sent[NELEM]; memset(sent, 0xEE, sizeof sent); va_write((uint64_t)VPN_COUT << 14, sent, sizeof sent);
    static const double green[4] = { 0, 1, 0, 1 };
    render_triangle_cmds(REF_TEX, 2, green, RT_W);
    { uint8_t r[24]; uint32_t idx = 0, cnt = 1, ref = S_SSBO; uint64_t off = 0; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &ref, 4); memcpy(r + 12, &off, 8); cb_cmd(110, r, 20); }   /* setFragmentBuffer 0 */
    cb_draw(0, 3); r_end(VA_CMD);
    c_begin(); c_pipe(S_CPIPE); c_buf(0, S_SSBO, 0); c_buf(1, S_COUT, 0); c_disp(4, 1, 64, 1); c_end(VA_CMD + SEG_STRIDE);
    sy_segd_t sg[2] = { { VA_CMD, g_cbn }, { VA_CMD + SEG_STRIDE, sy_n } };
    const sy_res_t res[] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { S_SSBO, 1 }, { S_COUT, 1 | 4 } };
    if (with_render) sy_exec(p, res, 5, sg, 2); else sy_exec(p, res, 5, sg + 1, 1);
    uint32_t out[NELEM]; rd_guest(VPN_COUT, out, sizeof out);
    if (common_checks(p, with_render ? "render (fragment SSBO write) -> compute" : "control: no render", 1, with_render ? 1 : 0)) return 1;
    unsigned bad = 0;
    for (uint32_t i = 0; i < NELEM; i++) { uint32_t want = (with_render ? (i * 5u + 0x1000u) : 0u) * 3u + 7u; if (out[i] != want && bad++ < 4) printf("  mismatch [%u] got %08x want %08x\n", i, out[i], want); }
    SY(!bad);
    sy_done(p);
    return 0;
}

/* ================= (3) Compute -> Compute ================= */
/* mode 0: two dispatches in ONE segment, A -> MID -> OUT. mode 1: the same in TWO segments. mode 2: ping-pong A -> B, B -> A (second dispatch writes what the first one read). */
static int c2c(int mode, bool with_first) {
    lagfx_protocol_t *p = sy_new(0);
    lagfx_a64_exec_set_compute_resolver(p, sy_cresolver, NULL);
    put_buffer_object(S_CIN, 0x800, 0x4000, VPN_CIN); put_buffer_object(S_COUT, 0x820, 0x4000, VPN_COUT); put_buffer_object(S_MID, 0x840, 0x4000, VPN_MID); put_ser_compute_pipe();
    uint32_t in[NELEM]; for (uint32_t i = 0; i < NELEM; i++) in[i] = i * 11u + 1u;
    va_write((uint64_t)VPN_CIN << 14, in, sizeof in);
    uint32_t sent[NELEM]; memset(sent, 0xEE, sizeof sent); va_write((uint64_t)VPN_COUT << 14, sent, sizeof sent); va_write((uint64_t)VPN_MID << 14, sent, sizeof sent);
    uint32_t b1 = mode == 2 ? S_COUT : S_MID;                        /* where dispatch 1 writes */
    uint32_t src2 = b1, dst2 = mode == 2 ? S_CIN : S_COUT;          /* dispatch 2: reads dispatch 1's output, writes OUT (or, ping-pong, the first input) */
    sy_segd_t sg[2]; uint32_t nseg = 0;
    if (mode == 1) {
        c_begin(); c_pipe(S_CPIPE); c_buf(0, S_CIN, 0); c_buf(1, b1, 0); c_disp(4, 1, 64, 1); c_end(VA_CMD); sg[nseg++] = (sy_segd_t){ VA_CMD, sy_n };
        c_begin(); c_pipe(S_CPIPE); c_buf(0, src2, 0); c_buf(1, dst2, 0); c_disp(4, 1, 64, 1); c_end(VA_CMD + SEG_STRIDE); sg[nseg++] = (sy_segd_t){ VA_CMD + SEG_STRIDE, sy_n };
        if (!with_first) { sg[0] = sg[1]; nseg = 1; }
    } else {
        c_begin(); c_pipe(S_CPIPE);
        if (with_first) { c_buf(0, S_CIN, 0); c_buf(1, b1, 0); c_disp(4, 1, 64, 1); }
        c_buf(0, src2, 0); c_buf(1, dst2, 0); c_disp(4, 1, 64, 1); c_end(VA_CMD); sg[nseg++] = (sy_segd_t){ VA_CMD, sy_n };
    }
    const sy_res_t res[] = { { S_CIN, 1 | 4 }, { S_COUT, 1 | 4 }, { S_MID, 1 } };
    sy_exec(p, res, 3, sg, nseg);
    uint32_t a[NELEM], o[NELEM];
    rd_guest(VPN_CIN, a, sizeof a); rd_guest(mode == 2 ? VPN_COUT : VPN_COUT, o, sizeof o);
    char nm[96]; snprintf(nm, sizeof nm, "compute -> compute mode %d%s", mode, with_first ? "" : " (control: first dispatch left out)");
    if (common_checks(p, nm, with_first ? 2 : 1, 0)) return 1;
    unsigned bad = 0;
    for (uint32_t i = 0; i < NELEM; i++) {
        uint32_t x = in[i], once = x * 3u + 7u, twice = once * 3u + 7u;
        if (mode == 2) {   /* B = f(A); then A = f(B). B keeps f(A); A becomes f(f(A)). Control: the second dispatch reads the untouched B (0xEEEEEEEE) */
            uint32_t wantB = with_first ? once : 0xEEEEEEEEu, wantA = with_first ? twice : 0xEEEEEEEEu * 3u + 7u;
            if (o[i] != wantB || a[i] != wantA) { if (bad++ < 4) printf("  pingpong mismatch [%u] B got %08x want %08x, A got %08x want %08x\n", i, o[i], wantB, a[i], wantA); }
        } else {
            uint32_t want = with_first ? twice : 0xEEEEEEEEu * 3u + 7u;
            if (o[i] != want || a[i] != x) { if (bad++ < 4) printf("  mismatch [%u] out got %08x want %08x\n", i, o[i], want); }
        }
    }
    SY(!bad);
    sy_done(p);
    return 0;
}

/* ================= textured fixtures (hand-written AIR kernel, as arm64-compute-tex-unit.c) ================= */
static uint8_t *slurp(const char *name, size_t *n) {
    char path[512]; snprintf(path, sizeof path, "%s/%s", LAGFX_TEST_FIXTURE_DIR, name);
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n);
    if (!b || fread(b, 1, *n, f) != *n) { fclose(f); free(b); return NULL; }
    fclose(f); return b;
}
static uint8_t *synth_mtlb(const uint8_t *bc, size_t bclen, const char *name, uint8_t stage, size_t *out) {
    size_t cap = 0x200 + bclen + 16; uint8_t *b = calloc(1, cap);
    memcpy(b, "MTLB", 4);
    uint64_t fet = 0x60, base = 0x200; memcpy(b + 0x18, &fet, 8); memcpy(b + 0x48, &base, 8); memcpy(b + base, bc, bclen);
    size_t q = fet; uint32_t one = 1; memcpy(b + q, &one, 4); q += 4; size_t es = q; q += 4;
    uint16_t l; size_t nl = strlen(name) + 1;
    memcpy(b + q, "NAME", 4); l = (uint16_t)nl; memcpy(b + q + 4, &l, 2); memcpy(b + q + 6, name, nl); q += 6 + nl;
    memcpy(b + q, "TYPE", 4); l = 1; memcpy(b + q + 4, &l, 2); b[q + 6] = stage; q += 7;
    uint64_t z = 0; memcpy(b + q, "OFFT", 4); l = 24; memcpy(b + q + 4, &l, 2); memcpy(b + q + 6, &z, 8); memcpy(b + q + 14, &z, 8); memcpy(b + q + 22, &z, 8); q += 30;
    uint64_t sz = bclen; memcpy(b + q, "MDSZ", 4); l = 8; memcpy(b + q + 4, &l, 2); memcpy(b + q + 6, &sz, 8); q += 14;
    memcpy(b + q, "ENDT", 4); q += 4;
    uint32_t esz = (uint32_t)(q - es); memcpy(b + es, &esz, 4);
    *out = cap; return b;
}
static void put_function(uint32_t ref, uint32_t pay_off, uint32_t vpn, const uint8_t *lib, size_t len) {
    va_write((uint64_t)vpn << 14, lib, (uint32_t)len);
    uint8_t h[20] = {0}; uint64_t va = (uint64_t)vpn << 14; uint32_t l = (uint32_t)len, tag = 1, sz = 20;
    memcpy(h, &va, 8); memcpy(h + 8, &l, 4); memcpy(h + 12, &tag, 4); memcpy(h + 16, &sz, 4);
    va_write(VA_PAY + pay_off, h, 20); entry(ref, LAGFX_A64_OBJ_FUNCTION, 20, VA_PAY + pay_off);
}
static void put_tile_pipeline(uint32_t ref, uint32_t pay_off, uint32_t fn) {
    uint8_t b[64]; memset(b, 0, sizeof b); uint32_t o = 16;
    b[o++] = 0x03; b[o++] = 0x00; b[o++] = 0x04; uint32_t v = 0x13; memcpy(b + o, &v, 4); o += 4;
    b[o++] = 0x03; b[o++] = 0x04; v = 0x40; memcpy(b + o, &v, 4); o += 4;
    b[o++] = 0x01; b[o++] = 0x04; memcpy(b + o, &fn, 4); o += 4;
    uint32_t tag = 0x33, len = o - 16; memcpy(b, &tag, 4); memcpy(b + 4, &o, 4); memcpy(b + 8, &ref, 4); memcpy(b + 12, &len, 4);
    va_write(VA_PAY + pay_off, b, o); entry(ref, LAGFX_A64_OBJ_SERIALIZED, o, VA_PAY + pay_off);
}
static void put_texture(uint32_t ref, uint32_t pay_off, uint32_t w, uint32_t h, uint32_t mtl_fmt, uint32_t bpp, uint32_t vpage) {
    uint8_t t[200]; memset(t, 0, sizeof t);
    uint64_t tlen = (uint64_t)w * h * bpp; memcpy(t, &tlen, 8); memcpy(t + 8, &vpage, 4); t[12] = 1;
    { uint8_t *mp = t + 12 + 0x18; uint64_t row = (uint64_t)w * bpp; uint32_t md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &w, 4); memcpy(mp + 0x1c, &h, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec_ = 12 + 0x18 + 36, tag = 0x14; memcpy(t + rec_, &tag, 4);
    uint8_t *d = t + rec_ + 12; d[0] = 2; d[2] = (uint8_t)mtl_fmt;
    uint32_t one = 1; memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &one, 4); d[16] = 1; d[18] = 1;
    uint32_t tsize = rec_ + 12 + 28; va_write(VA_PAY + pay_off, t, tsize); entry(ref, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + pay_off);
}
static uint16_t f2h(float f) {
    union { float f; uint32_t u; } v = { f };
    uint32_t s = (v.u >> 16) & 0x8000u; int e = (int)((v.u >> 23) & 0xff) - 127 + 15; uint32_t m = v.u & 0x7fffffu;
    if (f == 0.0f) return (uint16_t)s;
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}
static float h2f(uint16_t h) {
    uint32_t s = (h >> 15) & 1u, e = (h >> 10) & 0x1fu, m = h & 0x3ffu; float r;
    if (e == 0) r = (float)m / 1024.0f / 16384.0f;
    else { r = 1.0f + (float)m / 1024.0f; for (int k = (int)e - 15; k > 0; k--) r *= 2.0f; for (int k = (int)e - 15; k < 0; k++) r *= 0.5f; }
    return s ? -r : r;
}
static int sy_tex_kernel(lagfx_protocol_t *p, const uint8_t *bc, size_t bn) {
    size_t ln = 0; uint8_t *lib = synth_mtlb(bc, bn, "cmp_tex_scale", 2, &ln);
    SY(lib && ln < 0x4000u);
    put_function(S_FN, 0xb00, VPN_LIBS, lib, ln); put_tile_pipeline(S_TPIPE, 0xc00, S_FN);
    free(lib); (void)p;
    return 0;
}
/* the tex kernel's segment: texture table 0 = src, 1 = dst, buffer 0 = scale, dispatch gx x gy groups of 4 x 4 */
static void c_tex_seg(uint32_t src, uint32_t dst, uint32_t groups, uint64_t va) {
    c_begin(); c_pipe(S_TPIPE); c_buf(0, S_TSCALE, 0);
    { uint8_t r[16]; sw32(r, 0); sw32(r + 4, 2); sw32(r + 8, src); sw32(r + 12, dst); srec(206, r, 16); }
    c_disp(groups, groups, 4, 4); c_end(va);
}

/* ================= (2b) Render -> Compute: the draw's COLOUR TARGET (RGBA16F) is sampled by the next dispatch ================= */
static int r2c_target(const uint8_t *bc, size_t bn, bool with_render) {
    lagfx_protocol_t *p = sy_new(0);
    setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    SY(!sy_tex_kernel(p, bc, bn));
    put_texture(S_TDST, 0x900, 8, 8, 115, 8, VPN_TDST); put_texture(S_TRT, 0x980, 8, 8, 115, 8, VPN_TRT);   /* the kernel is written for 8 x 8 images (cmp_tex_scale.air.bc) */
    put_buffer_object(S_TSCALE, 0xa40, 0x4000, VPN_TSCALE);
    float scale = 0.5f; va_write((uint64_t)VPN_TSCALE << 14, &scale, 4);
    uint16_t sent[8 * 8 * 4]; memset(sent, 0x77, sizeof sent); va_write((uint64_t)VPN_TDST << 14, sent, sizeof sent);
    static const double green[4] = { 0, 1, 0, 1 };
    render_triangle_cmds(S_TRT, 2, green, 8); cb_draw(0, 3); r_end(VA_CMD);                                   /* an 8 x 8 RGBA16Float target; its guest copy is all zero */
    c_tex_seg(S_TRT, S_TDST, 2, VA_CMD + SEG_STRIDE);
    sy_segd_t sg[2] = { { VA_CMD, g_cbn }, { VA_CMD + SEG_STRIDE, sy_n } };
    const sy_res_t res[] = { { S_TRT, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { S_TDST, 2 | 4 }, { S_TSCALE, 1 } };
    if (with_render) sy_exec(p, res, 5, sg, 2); else sy_exec(p, res, 5, sg + 1, 1);
    uint16_t dst[8 * 8 * 4]; rd_guest(VPN_TDST, dst, sizeof dst);
    uint16_t rt[8 * 8 * 4]; uint32_t w = 0, h = 0; lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1);
    if (with_render) SY(te && lagfx_a64_exec_readback_texture(p, te, S_TRT, rt, sizeof rt, &w, &h) && w == 8u && h == 8u);
    if (common_checks(p, with_render ? "render (colour target) -> compute (sampled)" : "control: no render", 1, with_render ? 1 : 0)) return 1;
    unsigned bad = 0, red = 0, grn = 0;
    for (uint32_t i = 0; i < 64u; i++) {
        if (with_render) {
            red += h2f(rt[i * 4]) == 1.0f && h2f(rt[i * 4 + 1]) == 0.0f; grn += h2f(rt[i * 4]) == 0.0f && h2f(rt[i * 4 + 1]) == 1.0f;
            for (int c = 0; c < 4; c++) if (h2f(dst[i * 4 + c]) != 0.5f * h2f(rt[i * 4 + c])) { if (bad++ < 4) printf("  texel %u ch %d: dst %g, 0.5 * rendered %g\n", i, c, h2f(dst[i * 4 + c]), 0.5f * h2f(rt[i * 4 + c])); }
        } else {   /* the target was never rendered: the compute reads the never-written target (zero-filled) and must not touch anything else */
            for (int c = 0; c < 4; c++) if (h2f(dst[i * 4 + c]) != 0.0f) bad++;
        }
    }
    if (with_render) { printf("  rendered target: %u red texels, %u clear texels\n", red, grn); SY(red > 0 && grn > 0); }
    SY(!bad);
    sy_done(p);
    return 0;
}

/* ================= (1b) Compute -> Render: the dispatch writes a TEXTURE (storage image) the fragment shader fetches ================= */
static uint8_t patt(uint32_t x, uint32_t y, int c) {
    switch (c) { case 0: return (uint8_t)(x * 31u + y * 17u); case 1: return (uint8_t)(x * 7u + y * 29u + 3u); case 2: return (uint8_t)(x * y * 5u + 11u); default: return (uint8_t)(200u + x); }
}
static int c2r_texture(const uint8_t *bc, size_t bn, bool with_compute) {
    lagfx_protocol_t *p = sy_new(2);
    setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    SY(!sy_tex_kernel(p, bc, bn));
    put_texture(S_TSRC, 0x900, 8, 8, 115, 8, VPN_TSRC); put_texture(S_TDST, 0x980, 8, 8, 115, 8, VPN_TDST); put_buffer_object(S_TSCALE, 0xa40, 0x4000, VPN_TSCALE);
    uint16_t src[8 * 8 * 4]; for (uint32_t y = 0; y < 8; y++) for (uint32_t x = 0; x < 8; x++) for (int c = 0; c < 4; c++) src[(y * 8 + x) * 4 + c] = f2h((float)patt(x, y, c) / 255.0f);
    va_write((uint64_t)VPN_TSRC << 14, src, sizeof src);
    float scale = 1.0f; va_write((uint64_t)VPN_TSCALE << 14, &scale, 4);
    uint16_t zero[8 * 8 * 4] = {0}; va_write((uint64_t)VPN_TDST << 14, zero, sizeof zero);        /* the guest copy of the written texture is all zero: a stale upload would show as black */
    const float full[6] = { -1.f, -1.f, 3.f, -1.f, -1.f, 3.f }; put_floats_vb(full, 6);
    static const double blue[4] = { 0, 0, 1, 1 };
    c_tex_seg(S_TSRC, S_TDST, 2, VA_CMD);
    render_triangle_cmds(REF_TEX, 2, blue, RT_W);
    { uint8_t r[12]; sw32(r, 0); sw32(r + 4, 1); sw32(r + 8, S_TDST); cb_cmd(114, r, 12); }       /* setFragmentTexture 0 = the texture the compute wrote */
    cb_draw(0, 3); r_end(VA_CMD + SEG_STRIDE);
    sy_segd_t sg[2] = { { VA_CMD, sy_n }, { VA_CMD + SEG_STRIDE, g_cbn } };
    const sy_res_t res[] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { S_TSRC, 1 }, { S_TDST, 2 }, { S_TSCALE, 1 } };
    if (with_compute) sy_exec(p, res, 6, sg, 2); else sy_exec(p, res, 6, sg + 1, 1);
    uint8_t img[RT_W * RT_H * 4]; lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1);
    SY(te && lagfx_a64_exec_readback_texture(p, te, REF_TEX, img, sizeof img, NULL, NULL));
    if (common_checks(p, with_compute ? "compute (storage texture) -> render (texelFetch)" : "control: no compute", with_compute ? 1 : 0, 1)) return 1;
    unsigned bad = 0, match = 0;
    for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) {
        uint32_t want = (uint32_t)patt(x & 7u, y & 7u, 3) << 24 | (uint32_t)patt(x & 7u, y & 7u, 0) << 16 | (uint32_t)patt(x & 7u, y & 7u, 1) << 8 | patt(x & 7u, y & 7u, 2);
        match += px(img, x, y) == want;
        if (with_compute && px(img, x, y) != want) { if (bad++ < 4) printf("  pixel (%u,%u) got %08x want %08x\n", x, y, px(img, x, y), want); }
    }
    if (!with_compute) { printf("  control: %u of 256 pixels equal the compute pattern\n", match); SY(match == 0); }   /* nothing produced the texture: the draw cannot show the pattern */
    SY(!bad);
    sy_done(p);
    return 0;
}

int main(void) {
    lagfx_test_validation_allow_old_layer_localread();
    if (lagfx_test_validation_layer_version() && lagfx_test_validation_layer_version() < VK_MAKE_API_VERSION(0, 1, 3, 287)) lagfx_test_validation_allow("VUID-VkGraphicsPipelineCreateInfo-flags-06482");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    size_t bn = 0; uint8_t *bc = slurp("cmp_tex_scale.air.bc", &bn);
    int have_tex = bc && g_dev->vk->have_storage_img_write;
    int rc = 0;
    rc |= c2r_vertex(true);   rc |= c2r_vertex(false);
    rc |= r2c_ssbo(true);     rc |= r2c_ssbo(false);
    rc |= c2c(0, true);       rc |= c2c(0, false);
    rc |= c2c(1, true);       rc |= c2c(1, false);
    rc |= c2c(2, true);       rc |= c2c(2, false);
    if (have_tex) { rc |= r2c_target(bc, bn, true); rc |= r2c_target(bc, bn, false); rc |= c2r_texture(bc, bn, true); rc |= c2r_texture(bc, bn, false); }
    else puts("NOTE: textured cases skipped (fixture cmp_tex_scale.air.bc missing or no unformatted storage image writes)");
    free(bc);
    if (lagfx_test_validation_expect(g_dev->vk, "arm64-compute-sync") != 0) { puts("FAIL: validation"); rc |= 1; }
    struct lagfx_vk_state *vk = g_dev->vk;
    if (sy_vs) vkDestroyShaderModule(vk->device, sy_vs, NULL);
    for (int i = 0; i < 3; i++) { if (sy_fs[i]) vkDestroyShaderModule(vk->device, sy_fs[i], NULL); if (sy_pl[i]) vkDestroyPipelineLayout(vk->device, sy_pl[i], NULL); if (sy_dsl[i]) vkDestroyDescriptorSetLayout(vk->device, sy_dsl[i], NULL); }
    if (g_vs) vkDestroyShaderModule(vk->device, g_vs, NULL);
    if (g_fs) vkDestroyShaderModule(vk->device, g_fs, NULL);
    lagfx_device_free(g_dev);
    free(g_mem);
    if (!rc) puts("PASS: compute/render/compute ordering cases (lavapipe, CPU reference; NOT a proof of GPU visibility on Adreno / Turnip)");
    return rc;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
