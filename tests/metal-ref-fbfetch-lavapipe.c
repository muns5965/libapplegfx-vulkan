/* Apple A17 Pro fixture t5fbfetch (6 cases, all class documented) versus lagfx's ARM64 executor on the host Vulkan device (lavapipe).
 * Apple test (ios/RefTest, Core/rt_s3.c T5): 8x8 R32Uint target cleared, ONE init draw writes 1, then 64 overlapping full-target triangles each doing v = v*3 + tag (non-commutative, so
 * any change of the per-pixel order shows): prims (192 vertices, tag = vertex_id/3 + 1), instances (3 vertices x 64 instances, tag = instance + 1), two draws (96 + 96 vertices, tag
 * continuing), the same with the tag from the fragment-stage primitive_id, and two targets (R32Uint + RG32Uint, both read, only target 0 written, target 1 write mask empty,
 * v = v*3 + tag + c1.x with c1 = (7,9)).
 *
 * Mutation (LAGFX_TEST_MUTATION=1): the prims draw loses its last triangle; registered as a test that must FAIL (the comparison is sensitive to the per-pixel step order / count).
 * lagfx path (real): executor tags 26 (begin pass, clear), 116 (pipeline), 130 (viewport), 1/3 (draw / instanced draw), framebuffer-fetch binding (input attachment, fetch_barrier between
 * draws), fbf_split_plan / fbf_draw_split when the render backend has no rasterization order (forced with LAGFX_VK_FORCE_LEGACY_RENDERPASS=1, registered as a second test), the colour
 * attachment state (R32Uint / RG32Uint formats, write masks, blend off) decoded from a forged PSO by lagfx_a64_decode_color_att + lagfx_a64_blend_to_desc_ex, mirror textures,
 * read-back. NOT real: the shaders (hand-written SPIR-V stand-ins of the MSL functions, tests/metal-ref-shaders/fb_*.spvasm: there is no Metal compiler here, so the AIR -> SPIR-V
 * translation of a `[[color(n)]]` input is NOT exercised for these cases) and the pipeline resolver (a test table).
 * `two draws`: the Apple test passes `base` through setVertexBytes (vertexStart 0 both times); here the second draw uses vertexStart 96 and tag = vertex_index/3 + 1, which yields the same
 * tags 33..64 (not byte-identical commands).
 * Lavapipe only; no Android / Adreno run. Exit 77 without a device. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define NVPN 48u
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main
#include "metal-ref-common.h"
#include "metal-ref-exec.h"
#include "metal-ref-shaders.h"

#define T0 1u
#define T1 2u
#define VPN_T0 20u
#define VPN_T1 21u
enum { P_INIT = 10, P_STEP, P_STEP_INST, P_STEP_PID, P_INIT2, P_STEP_MRT };

static struct { VkShaderModule vs_prims, vs_inst, init, step, pid, init2, mrt; VkDescriptorSetLayout dsl1, dsl2; VkPipelineLayout pl1, pl2; } g_fb;

static bool fb_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_fb.vs_prims) {
        g_fb.vs_prims = mr_mod(k_mr_fb_vs_prims, sizeof k_mr_fb_vs_prims); g_fb.vs_inst = mr_mod(k_mr_fb_vs_inst, sizeof k_mr_fb_vs_inst);
        g_fb.init = mr_mod(k_mr_fb_fs_init, sizeof k_mr_fb_fs_init); g_fb.step = mr_mod(k_mr_fb_fs_step, sizeof k_mr_fb_fs_step); g_fb.pid = mr_mod(k_mr_fb_fs_step_pid, sizeof k_mr_fb_fs_step_pid);
        g_fb.init2 = mr_mod(k_mr_fb_fs_init2, sizeof k_mr_fb_fs_init2); g_fb.mrt = mr_mod(k_mr_fb_fs_step_mrt, sizeof k_mr_fb_fs_step_mrt);
        VkDescriptorSetLayoutBinding lb[2] = { { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT },
                                               { .binding = 25, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
        for (int k = 1; k <= 2; k++) {
            VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = (uint32_t)k, .pBindings = lb };
            VkDescriptorSetLayout *d = k == 1 ? &g_fb.dsl1 : &g_fb.dsl2; assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, d) == VK_SUCCESS);
            VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = d };
            assert(vkCreatePipelineLayout(vk->device, &pl, NULL, k == 1 ? &g_fb.pl1 : &g_fb.pl2) == VK_SUCCESS);
        }
    }
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = ref == P_STEP_INST ? g_fb.vs_inst : g_fb.vs_prims;
    out->desc.layout = vk->empty_layout;
    const bool mrt = ref == P_INIT2 || ref == P_STEP_MRT;
    switch (ref) {
    case P_INIT: out->desc.fragment_shader = g_fb.init; break;
    case P_STEP: case P_STEP_INST: out->desc.fragment_shader = g_fb.step; break;
    case P_STEP_PID: out->desc.fragment_shader = g_fb.pid; break;
    case P_INIT2: out->desc.fragment_shader = g_fb.init2; break;
    default: out->desc.fragment_shader = g_fb.mrt; break;
    }
    /* colour state from the forged descriptor through the real decoder: R32Uint (53), plus RG32Uint (103) for the two-target pipelines; slot 1's write mask is empty for the step pipeline */
    mr_att_t a[2] = { MR_ATT(53), MR_ATT(103) };
    if (ref == P_STEP_MRT) a[1].mask = 0;
    bool ok = mr_desc_from_pso(&out->desc, mrt ? 2 : 1, a, NULL); assert(ok);
    if (ref == P_STEP || ref == P_STEP_INST || ref == P_STEP_PID) {
        out->desc.layout = g_fb.pl1, out->dsl = g_fb.dsl1; out->n_bind = 1;
        out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_INPUT, out->bind[0].stage = 1, out->bind[0].metal_index = 0, out->bind[0].ia_class = 1;
    } else if (ref == P_STEP_MRT) {
        out->desc.layout = g_fb.pl2, out->dsl = g_fb.dsl2; out->n_bind = 2;
        for (int i = 0; i < 2; i++) out->bind[i].binding = (uint8_t)(24 + i), out->bind[i].kind = LAGFX_A64_BIND_INPUT, out->bind[i].stage = 1, out->bind[i].metal_index = (int16_t)i, out->bind[i].ia_class = 1;
    }
    return true;
}

static void mk_scene(bool two_targets) {
    mr_put_tex(T0, VPN_T0, 53, 8, 8, 4, NULL);
    if (two_targets) mr_put_tex(T1, VPN_T1, 103, 8, 8, 8, NULL);
    for (uint32_t r = P_INIT; r <= P_STEP_MRT; r++) mr_put_pipe(r);
}
static void cb_draw_prim(uint32_t first, uint32_t count) { cb_draw(first, count); }

static int g_mut;   /* LAGFX_TEST_MUTATION=1: the prims draw loses its last triangle (189 vertices): the comparison must then fail */
typedef enum { K_PRIMS, K_INST, K_TWO, K_PID, K_MRT } kind_t;
static void run_case(kind_t k, uint8_t *t0, uint8_t *t1, const char **note) {
    lagfx_protocol_t *p = mr_proto(fb_resolver);
    mk_scene(k == K_MRT);
    static const double z[4] = { 0, 0, 0, 0 };
    cb_reset();
    if (k == K_MRT) { const uint32_t refs[2] = { T0, T1 }; const uint16_t ld[2] = { 2, 2 }; const double cl[2][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } }; cb_pass_n(refs, ld, cl); }
    else cb_pass(T0, 2, z);
    cb_viewport(8, 8);
    cb_pipeline(k == K_MRT ? P_INIT2 : P_INIT); cb_draw_prim(0, 3);
    switch (k) {
    case K_PRIMS: cb_pipeline(P_STEP); cb_draw_prim(0, g_mut == 1 ? 189 : 192); break;
    case K_INST: cb_pipeline(P_STEP_INST); cb_draw_inst(0, 3, 64, 3); break;
    case K_TWO: cb_pipeline(P_STEP); cb_draw_prim(0, 96); cb_draw_prim(96, 96); break;
    case K_PID: cb_pipeline(P_STEP_PID); cb_draw_prim(0, 192); break;
    case K_MRT: cb_pipeline(P_STEP_MRT); cb_draw_prim(0, 192); break;
    }
    uint32_t refs[3] = { T0, T1, P_INIT }, fl[3] = { 2, 2, 0 }, nr = 0;
    uint32_t rl[10], fll[10];
    rl[nr] = T0; fll[nr++] = 2; if (k == K_MRT) { rl[nr] = T1; fll[nr++] = 2; }
    for (uint32_t r = P_INIT; r <= P_STEP_MRT; r++) { rl[nr] = r; fll[nr++] = 0; }
    (void)refs; (void)fl;
    mr_exec(p, 1, cb_finish(), rl, fll, nr);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    const char *nt = "";
    if (R->submit_failed || R->draws_skipped) { static char buf[160]; snprintf(buf, sizeof buf, "exec: submit_failed=%llu draws=%llu skipped=%llu split_draws=%llu subdraws=%llu", (unsigned long long)R->submit_failed, (unsigned long long)R->draws, (unsigned long long)R->draws_skipped, (unsigned long long)p->diag2.exec.fmt.fbf_split_draws, (unsigned long long)p->diag2.exec.fmt.fbf_split_subdraws); nt = buf; }
    else { static char buf[160]; snprintf(buf, sizeof buf, "exec ok: draws=%llu fbfetch_draws=%llu split_draws=%llu subdraws=%llu", (unsigned long long)R->draws, (unsigned long long)p->diag2.exec.pipe.fbfetch_draws, (unsigned long long)p->diag2.exec.fmt.fbf_split_draws, (unsigned long long)p->diag2.exec.fmt.fbf_split_subdraws); nt = buf; }
    *note = nt;
    memset(t0, 0xee, 256); if (k == K_MRT) memset(t1, 0xee, 512);
    mr_readback(p, T0, t0, 256);
    if (k == K_MRT) mr_readback(p, T1, t1, 512);
    mr_done(p);
}

static uint32_t model_v(int c1) { uint32_t v = 1; for (int i = 0; i < 64; i++) v = v * 3u + (uint32_t)(i + 1) + (c1 ? 7u : 0u); return v; }

int main(int argc, char **argv) {
    int rc = mr_init(argc, argv); if (rc) return rc;
    mr_validation_allows();
    { const char *m = getenv("LAGFX_TEST_MUTATION"); g_mut = m ? atoi(m) : 0; }
    g_mem = calloc(1, MEM_SIZE); g_dev = make_device(); assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    printf("host Vulkan device: %s; render backend %s, fetch_capable=%d, raster_order=%d (LAGFX_VK_FORCE_LEGACY_RENDERPASS=%s)%s\n", g_dev->vk->phys_props.deviceName,
           lagfx_vk_render_backend(g_dev->vk) == LAGFX_RENDER_LEGACY ? "LEGACY render pass" : "dynamic rendering", (int)lagfx_vk_fetch_capable(g_dev->vk), (int)lagfx_vk_raster_order(g_dev->vk),
           getenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS") ? getenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS") : "unset", g_mut ? " [MUTATION]" : "");
    mr_stats_t st = { .name = "t5fbfetch (framebuffer fetch)" };
    if (!lagfx_vk_fetch_capable(g_dev->vk)) { puts("SKIP: device has no local read / fetch capability"); return 77; }
    uint32_t m0[64], m1[64], mm[128];
    for (int i = 0; i < 64; i++) m0[i] = model_v(0), m1[i] = model_v(1), mm[2 * i] = 7, mm[2 * i + 1] = 9;
    static const struct { const char *id; kind_t k; } cs[] = { { "fbfetch-prims", K_PRIMS }, { "fbfetch-instances", K_INST }, { "fbfetch-two-draws", K_TWO }, { "fbfetch-prims-primitive-id", K_PID } };
    for (unsigned i = 0; i < 4; i++) {
        uint8_t t0[256], t1[512]; const char *nt; run_case(cs[i].k, t0, t1, &nt);
        mr_case(&st, "t5fbfetch", cs[i].id, (const uint8_t *)m0, t0, 256, nt);
    }
    { uint8_t t0[256], t1[512]; const char *nt; run_case(K_MRT, t0, t1, &nt);
      mr_case(&st, "t5fbfetch", "fbfetch-mrt-c0", (const uint8_t *)m1, t0, 256, nt);
      mr_case(&st, "t5fbfetch", "fbfetch-mrt-c1", (const uint8_t *)mm, t1, 512, nt); }
    mr_summary(&st);
    printf("note: lavapipe only, no Android / Adreno run; shaders are SPIR-V stand-ins, the AIR translation of [[color(n)]] inputs is not on this path\n");
    if (lagfx_test_validation_expect(g_dev->vk, "metal-ref-fbfetch") != 0) { puts("FAIL: validation"); g_fail++; }
    printf("%s metal-ref-fbfetch-lavapipe (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
