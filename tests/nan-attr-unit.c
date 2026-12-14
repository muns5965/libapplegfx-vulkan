/* LAGFX_ARM64_NAN_ATTR (default off): first-occurrence attribution of NaN / Inf in float colour targets, on lavapipe through the real render executor.
 * Harness: arm64-exec-run-unit.c (included, as arm64-exec-res-unit.c does); fragment shaders tests/nan-attr-{nan,copy}-fs.spvasm (0/0 from a non-constant; sample of a bound texture).
 * Float targets: TF1 (plain RGBA16Float), TF2 (RGBA16Float, marked display-mapped by setting the mirror object's `mapping`, which is all the module looks at).
 * Checks: created in a pass / propagated through a sampled input / present before a Load or DontCare pass (uninitialised) / clean run logs nothing / switch unset records nothing and the
 * rendered bytes are identical (no clamp, no NaN replacement) / copies are recorded outside the render pass (no validation message).
 * SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "nan-attr-shaders.h"
#include "protocol/arm64_nanattr.h"

extern uint64_t lagfx_vk_validation_msg_count;

#define REF_SAMP 8u
#define REF_TF1 40u
#define REF_TF2 41u
#define REF_P_NAN 30u
#define REF_P_COPY 31u
#define VPN_TF1 20u
#define VPN_TF2 21u

static VkShaderModule g_m[4]; static VkDescriptorSetLayout g_dsl; static VkPipelineLayout g_pl;
static bool resolver2(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_m[0]) {
        const uint32_t *code[4] = { k_vs_spv, k_fs_spv, k_fs_nan_spv, k_fs_copy_spv }; const size_t by[4] = { sizeof k_vs_spv, sizeof k_fs_spv, sizeof k_fs_nan_spv, sizeof k_fs_copy_spv };
        for (int i = 0; i < 4; i++) { VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = by[i], .pCode = code[i] }; assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_m[i]) == VK_SUCCESS); }
        VkDescriptorSetLayoutBinding b[2] = { { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT },
                                              { .binding = 25, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_dsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_dsl };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_pl) == VK_SUCCESS);
    }
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_m[0], out->desc.fragment_shader = g_m[1], out->desc.layout = vk->empty_layout;
    out->desc.n_vtx_inputs = 1, out->desc.vtx_in_loc[0] = 0, out->desc.vtx_in_comp[0] = 2, out->desc.vtx_stride = 8;
    out->vertex_buffer_index = 0;
    out->desc.fragment_spv = k_fs_spv, out->desc.fragment_spv_bytes = sizeof k_fs_spv; snprintf(out->fs_name, sizeof out->fs_name, "fs_red");   /* what arm64_pipeline.c hands over: the SPIR-V words and the Metal function name */
    if (ref == REF_P_NAN) { out->desc.fragment_shader = g_m[2], out->desc.fragment_spv = k_fs_nan_spv, out->desc.fragment_spv_bytes = sizeof k_fs_nan_spv; snprintf(out->fs_name, sizeof out->fs_name, "fs_nan"); }
    if (ref == REF_P_COPY) {
        out->desc.fragment_shader = g_m[3], out->desc.layout = g_pl, out->dsl = g_dsl, out->desc.fragment_spv = k_fs_copy_spv, out->desc.fragment_spv_bytes = sizeof k_fs_copy_spv; snprintf(out->fs_name, sizeof out->fs_name, "fs_copy");
        out->n_bind = 2;
        out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_IMAGE, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
        out->bind[1].binding = 25, out->bind[1].kind = LAGFX_A64_BIND_SAMPLER, out->bind[1].stage = 1, out->bind[1].metal_index = 0;
    }
    return true;
}
static void put_f16_tex(uint32_t ref, uint32_t pay_off, uint32_t vpn) {
    uint8_t t2[220]; memset(t2, 0, sizeof t2);
    uint64_t len2 = RT_W * RT_H * 8u; uint32_t vp2 = vpn;
    memcpy(t2, &len2, 8); memcpy(t2 + 8, &vp2, 4);
    t2[12] = 1;
    { uint8_t *mp = t2 + 12 + 0x18; uint64_t row = RT_W * 8u; uint32_t mw = RT_W, mh = RT_H, md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec2 = 12 + 0x18 + 36, tag2 = 0x14;
    memcpy(t2 + rec2, &tag2, 4);
    uint8_t *d2 = t2 + rec2 + 12;
    d2[0] = 2; d2[2] = 115;
    uint32_t w2 = RT_W, h2 = RT_H, one2 = 1;
    memcpy(d2 + 4, &w2, 4); memcpy(d2 + 8, &h2, 4); memcpy(d2 + 12, &one2, 4);
    d2[16] = 1; d2[18] = 1;
    uint32_t ts2 = rec2 + 12 + 28;
    va_write(VA_PAY + pay_off, t2, ts2);
    entry(ref, LAGFX_A64_OBJ_TEXTURE, ts2, VA_PAY + pay_off);
}
static void fill_f16(uint32_t vpn, uint16_t v) { static uint16_t px[RT_W * RT_H * 4]; for (unsigned i = 0; i < RT_W * RT_H * 4; i++) px[i] = v; va_write((uint64_t)vpn << 14, px, sizeof px); }
static void p32l(uint8_t *b, uint32_t o, uint32_t v) { memcpy(b + o, &v, 4); }

/* one Render segment; nres = the resources besides VB / pipelines: {ref, flags} */
static void nan_exec(lagfx_protocol_t *p, uint32_t len, const uint32_t (*res)[2], uint32_t nres) {
    uint32_t w[3 + 2 * 16 + 4], n = 0;
    w[n++] = 1; w[n++] = 4u + nres; w[n++] = 1;
    w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = REF_P_NAN; w[n++] = 0; w[n++] = REF_P_COPY; w[n++] = 0;
    for (uint32_t i = 0; i < nres; i++) { w[n++] = res[i][0]; w[n++] = res[i][1]; }
    uint64_t off = VA_CMD, l = len;
    memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}
static void cb_tf_pass(uint32_t target, uint16_t load, const double clear[4], uint32_t pipe, uint32_t tex, bool draw) {
    cb_pass(target, load, clear); cb_viewport(RT_W, RT_H); cb_pipeline(pipe); cb_vbuf(REF_VB, 0);
    if (tex) { uint8_t r[12]; p32l(r, 0, 0), p32l(r, 4, 1), p32l(r, 8, tex); cb_cmd(114, r, 12); p32l(r, 8, REF_SAMP); cb_cmd(112, r, 12); }
    if (draw) cb_draw(0, 3);
}
static const double k_clr[4] = { 0, 0, 1, 1 };
static const uint32_t k_res_w[2][2] = { { REF_TF1, 2 }, { REF_TF2, 2 } };

/* a protocol with both float targets created (a warm-up exec that lists them; TF2 optionally uploaded with NaN halves) and TF2 marked display-mapped; module state cleared afterwards */
static lagfx_protocol_t *setup(bool tf2_guest_nan) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    build_objects();
    put_f16_tex(REF_TF1, 0x600, VPN_TF1); put_f16_tex(REF_TF2, 0x700, VPN_TF2);
    { uint8_t pl[16] = {0}; uint32_t ptag = 0xe; memcpy(pl, &ptag, 4); va_write(VA_PAY + 0x300, pl, 16); entry(REF_P_NAN, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300); entry(REF_P_COPY, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300); }
    { uint8_t sm[36]; memset(sm, 0, sizeof sm); p32l(sm, 0, 3), p32l(sm, 4, 36), p32l(sm, 8, REF_SAMP), p32l(sm, 12, 0x86000000u);
      float lo = 0.f, hi = 3.4028235e38f; memcpy(sm + 20, &lo, 4), memcpy(sm + 24, &hi, 4); va_write(VA_PAY + 0x500, sm, sizeof sm); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, 36, VA_PAY + 0x500); }
    lagfx_a64_exec_set_pipeline_resolver(p, resolver2, NULL);
    fill_f16(VPN_TF1, 0); fill_f16(VPN_TF2, tf2_guest_nan ? 0x7e00 : 0);
    unsetenv("LAGFX_ARM64_NAN_ATTR");
    cb_reset(); cb_pass(REF_TEX, 2, k_clr); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);   /* warm-up: only creates / uploads the objects */
    { const uint32_t res[3][2] = { { REF_TEX, 2 }, { REF_TF1, 3 }, { REF_TF2, 3 } }; nan_exec(p, cb_finish(), res, 3); }
    lagfx_a64_obj_t *o = lagfx_a64_res_lookup(p, 1, REF_TF2); assert(o && o->kind == LAGFX_A64_TEXTURE && o->format == VK_FORMAT_R16G16B16A16_SFLOAT);
    o->mapping = 77;
    assert(lagfx_a64_res_lookup(p, 1, REF_TF1));
    lagfx_a64_nan_reset();
    return p;
}
static void finish(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); unmk(p); }
static char g_logpath[64]; static long g_log_off;
static void log_begin(void) { FILE *f = fopen(g_logpath, "rb"); g_log_off = 0; if (f) { fseek(f, 0, SEEK_END); g_log_off = ftell(f); fclose(f); } }
static char *log_end(void) { FILE *f = fopen(g_logpath, "rb"); assert(f); fseek(f, 0, SEEK_END); long n = ftell(f) - g_log_off; fseek(f, g_log_off, SEEK_SET); char *b = calloc(1, (size_t)n + 1); size_t r = fread(b, 1, (size_t)n, f); b[r] = 0; fclose(f); return b; }
static void on(int v) { if (v) setenv("LAGFX_ARM64_NAN_ATTR", "1", 1); else unsetenv("LAGFX_ARM64_NAN_ATTR"); }
static bool nanf_px(const uint8_t *img) { for (unsigned i = 0; i < RT_W * RT_H; i++) { uint16_t h; memcpy(&h, img + i * 8, 2); if ((h & 0x7c00) == 0x7c00 && (h & 0x3ff)) return true; } return false; }
/* two passes: pass 1 -> TF1 with `fs1`, pass 2 -> TF2 sampling TF1 (copy) or running `fs2` */
static void two_pass(lagfx_protocol_t *p, uint32_t pipe1, uint32_t pipe2, uint32_t tex2) {
    cb_reset();
    cb_tf_pass(REF_TF1, 2, k_clr, pipe1, 0, true);
    cb_tf_pass(REF_TF2, 2, k_clr, pipe2, tex2, true);
    nan_exec(p, cb_finish(), k_res_w, 2);
}

int main(void) {
    snprintf(g_logpath, sizeof g_logpath, "/tmp/lagfx-nan-log-%d", (int)getpid()); setenv("LAGFX_LOG_FILE", g_logpath, 1); setenv("LAGFX_LOG", "1", 1);
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    const uint64_t vm0 = lagfx_vk_validation_msg_count;
    lagfx_a64_nan_stats_t st; lagfx_a64_nan_first_t f, hits[8]; uint32_t nh;

    /* (1) clean run: red in pass 1, pass 2 samples it: nothing found, nothing logged; the census did run (two float targets, both display-relevant) */
    { lagfx_protocol_t *p = setup(false); log_begin(); on(1);
      two_pass(p, REF_PIPE, REF_P_COPY, REF_TF1);
      char *lg = log_end(); on(0);
      lagfx_a64_nan_get(&st, &f);
      assert(!f.valid && lagfx_a64_nan_hits(hits, 8) == 0 && st.census == 2 && st.census_hits == 0 && st.snaps == 2 && !strstr(lg, "g7-nan-first") && !strstr(lg, "g7-nan-next"));
      free(lg); finish(p); }
    puts("PASS: clean run: census ran on both float passes, nothing found, nothing logged");

    /* (2) 0/0 in pass 1 (TF1, only reachable by the display-mapped pass 2 through sampling), sampled in pass 2: pass 1 = created, pass 2 = propagated from the input pass 1 produced */
    { lagfx_protocol_t *p = setup(false); log_begin(); on(1);
      two_pass(p, REF_P_NAN, REF_P_COPY, REF_TF1);
      char *lg = log_end(); on(0);
      nh = lagfx_a64_nan_hits(hits, 8); lagfx_a64_nan_get(&st, &f);
      assert(nh == 2 && f.valid && f.kind == LAGFX_NAN_CREATED && hits[0].kind == LAGFX_NAN_CREATED && hits[1].kind == LAGFX_NAN_PROPAGATED);
      assert(hits[1].pass_n == hits[0].pass_n + 1u && hits[1].producer_pass == hits[0].pass_n && hits[1].n_inputs == 1 && hits[1].n_inputs_nan == 1);
      assert(hits[0].ref == REF_TF1 && hits[0].load == 2u && !hits[0].mapped && hits[0].feeds_display && hits[0].ndraw == 1 && hits[0].pipe_ref == REF_P_NAN && hits[0].fs_hash != 0 && !strcmp(hits[0].fs_name, "fs_nan") && hits[0].nan_px > 0);
      assert(hits[1].ref == REF_TF2 && hits[1].mapped && hits[1].pipe_ref == REF_P_COPY && hits[1].nan_px > 0);
      assert(strstr(lg, "g7-nan-first: n=1 kind=created_in_this_pass") && strstr(lg, "g7-nan-next: n=2 kind=propagated_from_input") && strstr(lg, "nothing is clamped or replaced"));
      free(lg); finish(p); }
    puts("PASS: 0/0 in pass 1 sampled by pass 2: pass 1 created, pass 2 propagated (producer pass, input counts, pipeline, load, draw range)");

    /* (3) NaN only in the final (display-mapped) pass: created; the clean pass 1 feeding nothing is not read back */
    { lagfx_protocol_t *p = setup(false); log_begin(); on(1);
      two_pass(p, REF_PIPE, REF_P_NAN, 0);
      char *lg = log_end(); on(0);
      nh = lagfx_a64_nan_hits(hits, 8); lagfx_a64_nan_get(&st, &f);
      assert(nh == 1 && f.kind == LAGFX_NAN_CREATED && f.ref == REF_TF2 && f.mapped && f.n_inputs == 0 && f.pipe_ref == REF_P_NAN && f.load == 2u && st.skipped_irrelevant == 1 && st.census == 1);
      assert(strstr(lg, "g7-nan-first: n=1 kind=created_in_this_pass"));
      free(lg); finish(p); }
    puts("PASS: NaN produced in the final display-mapped pass only: created in that pass; the unrelated clean float pass is not read back (skipped_irrelevant=1)");

    /* (4) uninitialised: the display-mapped target holds NaN from its upload and is loaded (Load, then DontCare) without any earlier write: present before the pass */
    for (int dc = 0; dc < 2; dc++) {
        lagfx_protocol_t *p = setup(true); log_begin(); on(1);
        cb_reset(); cb_tf_pass(REF_TF2, dc ? 0 : 1, k_clr, REF_PIPE, 0, true);
        nan_exec(p, cb_finish(), k_res_w, 2);
        char *lg = log_end(); on(0);
        nh = lagfx_a64_nan_hits(hits, 8); lagfx_a64_nan_get(&st, &f);
        assert(nh >= 1 && f.kind == LAGFX_NAN_UNINIT && f.ref == REF_TF2 && f.load == (dc ? 0u : 1u) && !f.written_before && f.pre_checked && f.pipe_ref == REF_PIPE);
        assert(strstr(lg, "g7-nan-first: n=1 kind=present_before_pass_uninitialised"));
        free(lg); finish(p);
    }
    puts("PASS: target loaded (Load and DontCare) without an earlier write and already holding NaN: present before the pass (uninitialised), not created");
    /* the same Load pass AFTER a clean clearing pass of the same exec is not 'uninitialised': it has an earlier write, so no before-copy is taken and the NaN count stays 0 */
    { lagfx_protocol_t *p = setup(true); log_begin(); on(1);
      cb_reset(); cb_tf_pass(REF_TF2, 2, k_clr, REF_PIPE, 0, true); cb_tf_pass(REF_TF2, 1, k_clr, REF_PIPE, 0, true);
      nan_exec(p, cb_finish(), k_res_w, 2);
      char *lg = log_end(); on(0);
      lagfx_a64_nan_get(&st, &f);
      assert(!f.valid && !strstr(lg, "g7-nan-first"));
      free(lg); finish(p); }
    puts("PASS: a cleared target loaded by the next pass is not reported (an earlier write exists)");

    /* (5) switch unset: nothing recorded / counted, and the rendered bytes are identical with the switch on (no clamp, no NaN replacement) */
    uint8_t off1[RT_W * RT_H * 8], off2[RT_W * RT_H * 8], on1[RT_W * RT_H * 8], on2[RT_W * RT_H * 8];
    for (int sw = 0; sw < 2; sw++) {
        lagfx_protocol_t *p = setup(false); on(sw); log_begin();
        two_pass(p, REF_P_NAN, REF_P_COPY, REF_TF1);
        char *lg = log_end(); on(0);
        lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1);
        assert(te && lagfx_a64_exec_readback_texture(p, te, REF_TF1, sw ? on1 : off1, RT_W * RT_H * 8, NULL, NULL) && lagfx_a64_exec_readback_texture(p, te, REF_TF2, sw ? on2 : off2, RT_W * RT_H * 8, NULL, NULL));
        lagfx_a64_nan_get(&st, &f);
        if (!sw) assert(!f.valid && st.passes_seen == 0 && st.census == 0 && st.snaps == 0 && st.bytes == 0 && !strstr(lg, "g7-nan"));
        else assert(f.valid);
        free(lg); finish(p);
    }
    assert(nanf_px(off1) && nanf_px(off2));                                  /* the NaN really is in the rendered images (not an empty comparison) */
    assert(!memcmp(off1, on1, sizeof off1) && !memcmp(off2, on2, sizeof off2));
    puts("PASS: switch unset records / counts / logs nothing; rendered float images (NaN included) are byte-identical with the switch on");

    /* (6) per-exec and per-run bounds: PER_EXEC=1 allows one copy (the first pass), the second is counted as skipped_budget */
    { lagfx_protocol_t *p = setup(false); setenv("LAGFX_ARM64_NAN_ATTR_PER_EXEC", "1", 1); on(1);
      two_pass(p, REF_PIPE, REF_P_COPY, REF_TF1); on(0); unsetenv("LAGFX_ARM64_NAN_ATTR_PER_EXEC");
      lagfx_a64_nan_get(&st, &f);
      assert(st.snaps == 1 && st.skipped_budget == 1 && st.census == 1);
      finish(p); }
    puts("PASS: copies are bounded per exec (PER_EXEC=1: one copy, the other counted as skipped_budget)");

    assert(lagfx_vk_validation_msg_count == vm0);   /* the copies are recorded outside the render pass, between the attachment barriers */
    for (int i = 0; i < 4; i++) if (g_m[i]) vkDestroyShaderModule(g_dev->vk->device, g_m[i], NULL);
    if (g_pl) vkDestroyPipelineLayout(g_dev->vk->device, g_pl, NULL);
    if (g_dsl) vkDestroyDescriptorSetLayout(g_dev->vk->device, g_dsl, NULL);
    lagfx_device_free(g_dev);
    free(g_mem);
    puts("PASS: nan attribution");
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
