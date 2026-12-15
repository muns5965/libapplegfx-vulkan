/* LAGFX_ARM64_NAN_ATTR_DRAWS (default off): per-draw STATE census inside one pass on lavapipe through the real render executor (pass 166-like: two draws on one RGBA16F target).
 * Synthetic cases; every expectation comes from knowledge independent of the module under test (IEEE arithmetic, the clear colour, a rasteriser model of the triangle, an observer-free reference render):
 *   (a) draw 1 = 0/0 (fs_nan), draw 2 = framebuffer fetch +0.5: NaN CREATED by draw 1, CARRIED through draw 2 (NaN + 0.5 = NaN)
 *   (b) the target holds NaN from the guest upload and is LOADED; draw 1 = opaque red, draw 2 = fetch +0.5: NaN PRE-EXISTING from the load; draw 1 overwrites the triangle (lost), nothing is new
 *   (c) clear (0, 0.5, 1, 1); draw 1 = opaque red; draw 2 = fetch (g/g): g = 0 only where draw 1 wrote, so draw 2 CREATES NaN there (0/0 of the fetched value) and nowhere else
 *   (d) draw 1 = red, draw 2 samples a texture an earlier pass left with NaN: the new NaN comes FROM A SAMPLED INPUT
 * plus: per-draw mode off => zero records, rendered bytes (NaN included) / pass / draw / submit counts identical in all switch combinations; draw limit (DRAWS_MAX); cost on the host.
 * SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "nan-attr-shaders.h"
#include "nan-attr-draws-shaders.h"
#include "protocol/arm64_nanattr.h"
#include <math.h>
#include <unistd.h>

#define REF_SAMP 8u
#define REF_TF1 40u
#define REF_TF2 41u
#define REF_P_NAN 30u
#define REF_P_COPY 31u
#define REF_P_FADD 32u
#define REF_P_FGG 33u
#define REF_P_OPQ 34u   /* fs_red with blending OFF: an opaque overwrite (the default pipeline state of this harness is the premultiplied 'over' blend: ONE, ONE_MINUS_SRC_ALPHA) */
#define VPN_TF1 20u
#define VPN_TF2 21u

static VkShaderModule g_m[5]; static VkDescriptorSetLayout g_dsl, g_idsl; static VkPipelineLayout g_pl, g_ipl;
static bool resolver2(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_m[0]) {
        const uint32_t *code[5] = { k_vs_spv, k_fs_spv, k_fs_nan_spv, k_fs_copy_spv, k_fs_fgg_spv }; const size_t by[5] = { sizeof k_vs_spv, sizeof k_fs_spv, sizeof k_fs_nan_spv, sizeof k_fs_copy_spv, sizeof k_fs_fgg_spv };
        for (int i = 0; i < 5; i++) { VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = by[i], .pCode = code[i] }; assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_m[i]) == VK_SUCCESS); }
        VkDescriptorSetLayoutBinding b[2] = { { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT },
                                              { .binding = 25, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_dsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_dsl };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_pl) == VK_SUCCESS);
        VkDescriptorSetLayoutBinding lb = { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT };
        VkDescriptorSetLayoutCreateInfo il = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb };
        assert(vkCreateDescriptorSetLayout(vk->device, &il, NULL, &g_idsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo ipl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_idsl };
        assert(vkCreatePipelineLayout(vk->device, &ipl, NULL, &g_ipl) == VK_SUCCESS);
    }
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_m[0], out->desc.fragment_shader = g_m[1], out->desc.layout = vk->empty_layout;
    out->desc.n_vtx_inputs = 1, out->desc.vtx_in_loc[0] = 0, out->desc.vtx_in_comp[0] = 2, out->desc.vtx_stride = 8;
    out->vertex_buffer_index = 0;
    out->desc.fragment_spv = k_fs_spv, out->desc.fragment_spv_bytes = sizeof k_fs_spv; snprintf(out->fs_name, sizeof out->fs_name, "fs_red");
    if (ref == REF_P_NAN) { out->desc.fragment_shader = g_m[2], out->desc.fragment_spv = k_fs_nan_spv, out->desc.fragment_spv_bytes = sizeof k_fs_nan_spv; snprintf(out->fs_name, sizeof out->fs_name, "fs_nan"); }
    if (ref == REF_P_COPY) {
        out->desc.fragment_shader = g_m[3], out->desc.layout = g_pl, out->dsl = g_dsl, out->desc.fragment_spv = k_fs_copy_spv, out->desc.fragment_spv_bytes = sizeof k_fs_copy_spv; snprintf(out->fs_name, sizeof out->fs_name, "fs_copy");
        out->n_bind = 2;
        out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_IMAGE, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
        out->bind[1].binding = 25, out->bind[1].kind = LAGFX_A64_BIND_SAMPLER, out->bind[1].stage = 1, out->bind[1].metal_index = 0;
    }
    if (ref == REF_P_OPQ) { out->desc.blend_set = 1, out->desc.blend_enable = 0, out->desc.color_write_mask = 0xfu, out->desc.color_write_masks[0] = 0xfu, out->desc.color_write_masks[1] = out->desc.color_write_masks[2] = out->desc.color_write_masks[3] = 0xfu, out->desc.masks_valid = 1; snprintf(out->fs_name, sizeof out->fs_name, "fs_red_opaque"); }
    if (ref == REF_P_FADD || ref == REF_P_FGG) {   /* framebuffer fetch: input attachment 0 (binding 24) = colour attachment 0 */
        const bool add = ref == REF_P_FADD;
        if (add) { VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_fs_fetch_spv, .pCode = k_fs_fetch_spv }; static VkShaderModule fm; if (!fm) assert(vkCreateShaderModule(vk->device, &ci, NULL, &fm) == VK_SUCCESS); out->desc.fragment_shader = fm, out->desc.fragment_spv = k_fs_fetch_spv, out->desc.fragment_spv_bytes = sizeof k_fs_fetch_spv; }
        else out->desc.fragment_shader = g_m[4], out->desc.fragment_spv = k_fs_fgg_spv, out->desc.fragment_spv_bytes = sizeof k_fs_fgg_spv;
        snprintf(out->fs_name, sizeof out->fs_name, add ? "fs_fetch_add" : "fs_fetch_gg");
        out->desc.layout = g_ipl, out->dsl = g_idsl;
        out->n_bind = 1, out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_INPUT, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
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

static void nan_exec(lagfx_protocol_t *p, uint32_t len) {
    static const uint32_t res[2][2] = { { REF_TF1, 2 }, { REF_TF2, 2 } };
    uint32_t w[3 + 2 * 16 + 4], n = 0;
    w[n++] = 1; w[n++] = 8u + 2u; w[n++] = 1;
    w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = REF_P_NAN; w[n++] = 0; w[n++] = REF_P_COPY; w[n++] = 0; w[n++] = REF_P_FADD; w[n++] = 0; w[n++] = REF_P_FGG; w[n++] = 0; w[n++] = REF_P_OPQ; w[n++] = 0; w[n++] = REF_SAMP; w[n++] = 0;
    for (uint32_t i = 0; i < 2; i++) { w[n++] = res[i][0]; w[n++] = res[i][1]; }
    uint64_t off = VA_CMD, l = len;
    memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}
static void cb_tex_bind(uint32_t tex) { uint8_t r[12]; p32l(r, 0, 0), p32l(r, 4, 1), p32l(r, 8, tex); cb_cmd(114, r, 12); p32l(r, 8, REF_SAMP); cb_cmd(112, r, 12); }
static void cb_begin(uint32_t target, uint16_t load, const double clear[4]) { cb_pass(target, load, clear); cb_viewport(RT_W, RT_H); cb_vbuf(REF_VB, 0); }
static void cb_d(uint32_t pipe, uint32_t tex) { cb_pipeline(pipe); if (tex) cb_tex_bind(tex); cb_draw(0, 3); }

static lagfx_protocol_t *setup(bool tf2_guest_nan) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    build_objects();
    put_f16_tex(REF_TF1, 0x600, VPN_TF1); put_f16_tex(REF_TF2, 0x700, VPN_TF2);
    { uint8_t pl[16] = {0}; uint32_t ptag = 0xe; memcpy(pl, &ptag, 4); va_write(VA_PAY + 0x300, pl, 16);
      entry(REF_P_NAN, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300); entry(REF_P_COPY, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300); entry(REF_P_FADD, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300); entry(REF_P_FGG, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300); entry(REF_P_OPQ, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300); }
    { uint8_t sm[36]; memset(sm, 0, sizeof sm); p32l(sm, 0, 3), p32l(sm, 4, 36), p32l(sm, 8, REF_SAMP), p32l(sm, 12, 0x86000000u);
      float lo = 0.f, hi = 3.4028235e38f; memcpy(sm + 20, &lo, 4), memcpy(sm + 24, &hi, 4); va_write(VA_PAY + 0x500, sm, sizeof sm); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, 36, VA_PAY + 0x500); }
    lagfx_a64_exec_set_pipeline_resolver(p, resolver2, NULL);
    fill_f16(VPN_TF1, 0); fill_f16(VPN_TF2, tf2_guest_nan ? 0x7e00 : 0);
    unsetenv("LAGFX_ARM64_NAN_ATTR"); unsetenv("LAGFX_ARM64_NAN_ATTR_DRAWS");
    static const double clr[4] = { 0, 0, 1, 1 };
    cb_reset(); cb_begin(REF_TEX, 2, clr); cb_pipeline(REF_PIPE);   /* warm-up: only creates / uploads the objects */
    nan_exec(p, cb_finish());
    lagfx_a64_obj_t *o = lagfx_a64_res_lookup(p, 1, REF_TF2); assert(o && o->kind == LAGFX_A64_TEXTURE && o->format == VK_FORMAT_R16G16B16A16_SFLOAT);
    o->mapping = 77;   /* display-mapped: the module reads back every pass that writes it */
    assert(lagfx_a64_res_lookup(p, 1, REF_TF1));
    lagfx_a64_nan_reset();
    return p;
}
static void finish(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); unmk(p); }
static char g_logpath[64]; static long g_log_off;
static void log_begin(void) { FILE *f = fopen(g_logpath, "rb"); g_log_off = 0; if (f) { fseek(f, 0, SEEK_END); g_log_off = ftell(f); fclose(f); } }
static char *log_end(void) { FILE *f = fopen(g_logpath, "rb"); assert(f); fseek(f, 0, SEEK_END); long n = ftell(f) - g_log_off; fseek(f, g_log_off, SEEK_SET); char *b = calloc(1, (size_t)n + 1); size_t r = fread(b, 1, (size_t)n, f); b[r] = 0; fclose(f); return b; }
static void sw(int attr, int draws) { if (attr) setenv("LAGFX_ARM64_NAN_ATTR", "1", 1); else unsetenv("LAGFX_ARM64_NAN_ATTR"); if (draws) setenv("LAGFX_ARM64_NAN_ATTR_DRAWS", "1", 1); else unsetenv("LAGFX_ARM64_NAN_ATTR_DRAWS"); }

/* independent knowledge: the NaN test of a half (R channel) and a rasteriser model of the triangle of the vertex buffer (-0.9,-0.9) (0.9,-0.9) (0,0.9) on 16x16 pixel centres */
static bool half_nan(uint16_t h) { return (h & 0x7c00) == 0x7c00 && (h & 0x3ff); }
static unsigned model_tri(unsigned *fx, unsigned *fy) {
    const double ax = -0.9, ay = -0.9, bx = 0.9, by = -0.9, cx = 0.0, cy = 0.9; unsigned n = 0; *fx = *fy = 99;
    for (unsigned y = 0; y < RT_H; y++) for (unsigned x = 0; x < RT_W; x++) {
        const double px = ((x + 0.5) / RT_W) * 2.0 - 1.0, py = ((y + 0.5) / RT_H) * 2.0 - 1.0;   /* y-flip of the viewport does not change the count; the first (row-major) pixel is taken from the reference render, only counts are compared */
        const double d1 = (px - bx) * (ay - by) - (ax - bx) * (py - by), d2 = (px - cx) * (by - cy) - (bx - cx) * (py - cy), d3 = (px - ax) * (cy - ay) - (cx - ax) * (py - ay);
        if (!((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0))) { if (!n) *fx = x, *fy = y; n++; }
    }
    return n;
}
static unsigned count_nan(const uint8_t *img, unsigned *fx, unsigned *fy) { unsigned n = 0; *fx = *fy = 99; for (unsigned i = 0; i < RT_W * RT_H; i++) { uint16_t h; memcpy(&h, img + i * 8, 2); if (half_nan(h)) { if (!n) *fx = i % RT_W, *fy = i / RT_W; n++; } } return n; }
static uint16_t px_r(const uint8_t *img, unsigned x, unsigned y) { uint16_t h; memcpy(&h, img + ((size_t)y * RT_W + x) * 8, 2); return h; }
static uint16_t px_g(const uint8_t *img, unsigned x, unsigned y) { uint16_t h; memcpy(&h, img + ((size_t)y * RT_W + x) * 8 + 2, 2); return h; }
static void rb(lagfx_protocol_t *p, uint32_t ref, uint8_t *img) { lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1); assert(te && lagfx_a64_exec_readback_texture(p, te, ref, img, RT_W * RT_H * 8, NULL, NULL)); }
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (double)ts.tv_sec + 1e-9 * (double)ts.tv_nsec; }

static const double k_clr[4] = { 0, 0, 1, 1 }, k_clr_g[4] = { 0, 0.5, 1, 1 };
static unsigned g_NT;   /* pixels of the triangle (reference render) */

/* the observer-free reference: draw 1 only = the triangle's pixel count and first pixel, checked against the model */
static void reference(void) {
    lagfx_protocol_t *p = setup(false); sw(0, 0);
    cb_reset(); cb_begin(REF_TF2, 2, k_clr); cb_d(REF_P_NAN, 0); nan_exec(p, cb_finish());
    uint8_t img[RT_W * RT_H * 8]; rb(p, REF_TF2, img);
    unsigned fx, fy, mx, my; g_NT = count_nan(img, &fx, &fy); const unsigned nm = model_tri(&mx, &my);
    printf("reference: triangle covers %u px (rasteriser model %u), first NaN px (%u,%u)\n", g_NT, nm, fx, fy);
    assert(g_NT >= 80 && g_NT <= 130 && (g_NT > nm ? g_NT - nm : nm - g_NT) <= 2u);
    finish(p);
}

static void expect_log(const char *lg, const char *s) { if (!strstr(lg, s)) { fprintf(stderr, "missing in log: %s\n--- log ---\n%s\n", s, lg); abort(); } }

int main(void) {
    snprintf(g_logpath, sizeof g_logpath, "/tmp/lagfx-nandraws-log-%d", (int)getpid()); setenv("LAGFX_LOG_FILE", g_logpath, 1); setenv("LAGFX_LOG", "1", 1);
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    lagfx_test_validation_allow_old_layer_localread();   /* the same known old-validation-layer messages every framebuffer-fetch unit test allows (arm64-exec-fetch-fmt-unit.c) */
    if (lagfx_test_validation_layer_version() && lagfx_test_validation_layer_version() < VK_MAKE_API_VERSION(0, 1, 3, 287)) lagfx_test_validation_allow("VUID-VkGraphicsPipelineCreateInfo-flags-06482");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized) || !lagfx_vk_fetch_capable(g_dev->vk)) { puts("SKIP: no Vulkan device / no framebuffer fetch"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    lagfx_a64_nan_step_t S[16]; uint32_t ns; lagfx_a64_nan_stats_t st; lagfx_a64_nan_first_t f;
    reference();

    /* (a) draw 1 creates, draw 2 (fetch + 0.5) carries */
    { lagfx_protocol_t *p = setup(false); log_begin(); sw(1, 1);
      cb_reset(); cb_begin(REF_TF2, 2, k_clr); cb_d(REF_P_NAN, 0); cb_d(REF_P_FADD, 0); nan_exec(p, cb_finish());
      char *lg = log_end(); sw(0, 0);
      ns = lagfx_a64_nan_steps(S, 16); lagfx_a64_nan_get(&st, &f);
      assert(ns == 2 && st.splits == 1 && st.split_refused == 0 && st.split_resume_failed == 0 && st.steps == 2);
      assert(S[0].valid && S[0].step == 0 && S[0].nsteps == 2 && S[0].before_src == LAGFX_NANS_BEFORE_CLEAR && S[0].before_nan_px == 0 && S[0].after_nan_px == g_NT && S[0].new_px == g_NT && S[0].kept_px == 0 && S[0].lost_px == 0);
      assert(S[0].kind == LAGFX_NANS_CREATED && !S[0].fetch && S[0].ndraw == 1 && S[0].draw_lo == S[0].draw_hi && S[0].pipe_ref == REF_P_NAN && !strcmp(S[0].fs_name, "fs_nan") && S[0].diff_ok);
      assert(S[1].step == 1 && S[1].before_src == LAGFX_NANS_BEFORE_PREV && S[1].before_nan_px == g_NT && S[1].after_nan_px == g_NT && S[1].new_px == 0 && S[1].kept_px == g_NT && S[1].lost_px == 0);
      assert(S[1].kind == LAGFX_NANS_CARRIED && S[1].fetch && S[1].pipe_ref == REF_P_FADD && S[1].draw_lo == S[0].draw_hi + 1u);
      expect_log(lg, "g7-nan-step: pass="); expect_log(lg, "kind=created_by_these_draws"); expect_log(lg, "kind=carried_from_before_these_draws"); expect_log(lg, "before=clear_colour"); expect_log(lg, "fb_fetch=1");
      uint8_t img[RT_W * RT_H * 8]; rb(p, REF_TF2, img); unsigned fx, fy; assert(count_nan(img, &fx, &fy) == g_NT);   /* nothing was removed: the final image still has exactly those NaN pixels */
      assert(S[0].first_new_x == fx && S[0].first_new_y == fy);
      free(lg); finish(p); }
    puts("PASS (a): NaN created by draw 1 (before: clear colour, no NaN), carried through the fetch draw 2 (NaN + 0.5 = NaN): new=kept=triangle pixels");

    /* (b) the loaded target already holds NaN (guest upload). Draw 1 = the harness default blend (premultiplied over, srcA = 1): src + dst * (1 - 1) = 1 + NaN * 0 = NaN, so draw 1 does NOT remove it (IEEE: NaN * 0 = NaN); draw 2 adds. Nothing is created. */
    { lagfx_protocol_t *p = setup(true); log_begin(); sw(1, 1);
      cb_reset(); cb_begin(REF_TF2, 1, k_clr); cb_d(REF_PIPE, 0); cb_d(REF_P_FADD, 0); nan_exec(p, cb_finish());
      char *lg = log_end(); sw(0, 0);
      ns = lagfx_a64_nan_steps(S, 16); lagfx_a64_nan_get(&st, &f);
      const unsigned all = RT_W * RT_H;
      assert(ns == 2 && S[0].before_src == LAGFX_NANS_BEFORE_COPY && S[0].before_nan_px == all && S[0].after_nan_px == all && S[0].new_px == 0 && S[0].kept_px == all && S[0].lost_px == 0 && S[0].kind == LAGFX_NANS_CARRIED);
      assert(S[0].load == 1u && S[0].pipe_ref == REF_PIPE && !strcmp(S[0].fs_name, "fs_red") && !S[0].fetch && S[0].blend_set == 0u);
      assert(S[1].before_nan_px == all && S[1].after_nan_px == all && S[1].new_px == 0 && S[1].lost_px == 0 && S[1].kind == LAGFX_NANS_CARRIED && S[1].fetch);
      assert(f.valid && f.kind == LAGFX_NAN_UNINIT && f.load == 1u);   /* the pass-level verdict: present before the pass (loaded, never written before) */
      expect_log(lg, "before=copy_before_pass"); expect_log(lg, "kind=present_before_pass_uninitialised");
      uint8_t img[RT_W * RT_H * 8]; rb(p, REF_TF2, img); unsigned fx, fy; assert(count_nan(img, &fx, &fy) == all);
      free(lg); finish(p); }
    puts("PASS (b): NaN present BEFORE draw 1 (loaded from the upload) survives the blended draw 1 (NaN * 0 = NaN): before = after = 256, new = 0, carried through the fetch draw 2");
    /* (b2) the same with blending OFF: draw 1 overwrites its triangle (lost = triangle), nothing new */
    { lagfx_protocol_t *p = setup(true); sw(1, 1);
      cb_reset(); cb_begin(REF_TF2, 1, k_clr); cb_d(REF_P_OPQ, 0); cb_d(REF_P_FADD, 0); nan_exec(p, cb_finish());
      sw(0, 0); ns = lagfx_a64_nan_steps(S, 16);
      const unsigned all = RT_W * RT_H;
      assert(ns == 2 && S[0].before_nan_px == all && S[0].after_nan_px == all - g_NT && S[0].new_px == 0 && S[0].kept_px == all - g_NT && S[0].lost_px == g_NT && S[0].kind == LAGFX_NANS_CARRIED && S[0].blend_set == 1u && S[0].blend == 0u);
      assert(S[1].before_nan_px == all - g_NT && S[1].after_nan_px == all - g_NT && S[1].new_px == 0 && S[1].lost_px == 0);
      finish(p); }
    puts("PASS (b2): blending off: draw 1 overwrites the triangle (lost = triangle pixels), the remaining NaN is carried, none is created");

    /* (c) draw 1 finite, draw 2 (fetch g/g) creates NaN exactly where draw 1 wrote (g == 0) */
    { lagfx_protocol_t *p = setup(false); log_begin(); sw(1, 1);
      cb_reset(); cb_begin(REF_TF2, 2, k_clr_g); cb_d(REF_PIPE, 0); cb_d(REF_P_FGG, 0); nan_exec(p, cb_finish());
      char *lg = log_end(); sw(0, 0);
      ns = lagfx_a64_nan_steps(S, 16);
      assert(ns == 2 && S[0].kind == LAGFX_NANS_NONE && S[0].before_nan_px == 0 && S[0].after_nan_px == 0 && S[0].new_px == 0);
      assert(S[1].kind == LAGFX_NANS_CREATED && S[1].fetch && S[1].before_nan_px == 0 && S[1].after_nan_px == g_NT && S[1].new_px == g_NT && S[1].kept_px == 0 && S[1].pipe_ref == REF_P_FGG && S[1].n_inputs == 0);
      uint8_t img[RT_W * RT_H * 8]; rb(p, REF_TF2, img); unsigned fx, fy; assert(count_nan(img, &fx, &fy) == g_NT && S[1].first_new_x == fx && S[1].first_new_y == fy);
      assert(px_g(img, 0, 0) == 0x3800u || count_nan(img, &fx, &fy));   /* a pixel outside the triangle keeps the clear colour g = 0.5 (half 0x3800) */
      { unsigned outside = 0; for (unsigned y = 0; y < RT_H; y++) for (unsigned x = 0; x < RT_W; x++) if (!half_nan(px_r(img, x, y))) { assert(px_g(img, x, y) == 0x3800u); outside++; } assert(outside == RT_W * RT_H - g_NT); }
      expect_log(lg, "kind=created_by_these_draws"); expect_log(lg, "fb_fetch=1");
      free(lg); finish(p); }
    puts("PASS (c): draw 1 finite, NaN CREATED by draw 2 through framebuffer fetch (0/0 of the fetched value): before 0 NaN, after = triangle, kept 0");

    /* (d) the new NaN of draw 2 comes from a sampled texture an earlier pass left with NaN: from_sampled_input_with_nan with the producer pass */
    { lagfx_protocol_t *p = setup(false); log_begin(); sw(1, 1);
      cb_reset(); cb_begin(REF_TF1, 2, k_clr); cb_d(REF_P_NAN, 0);
      cb_begin(REF_TF2, 2, k_clr); cb_d(REF_PIPE, 0); cb_d(REF_P_COPY, REF_TF1); nan_exec(p, cb_finish());
      char *lg = log_end(); sw(0, 0);
      ns = lagfx_a64_nan_steps(S, 16);
      unsigned k = 0; while (k < ns && !(S[k].ref == REF_TF2 && S[k].step == 1)) k++;
      assert(k < ns && S[k].kind == LAGFX_NANS_FROM_INPUT && S[k].new_px > 0 && S[k].n_inputs == 1 && S[k].n_inputs_nan == 1 && S[k].producer_pass != 0 && S[k].pipe_ref == REF_P_COPY && !S[k].fetch);
      assert(S[k].new_px <= g_NT);   /* the copy covers the triangle; where draw 1's red is replaced by the sampled NaN */
      expect_log(lg, "kind=from_sampled_input_with_nan");
      free(lg); finish(p); }
    puts("PASS (d): new NaN of draw 2 attributed to a sampled input that already held NaN (producer pass, inputs_with_nan=1)");

    /* (e) switch combinations: records only with both switches; rendered bytes, pass / draw / submit counts identical in all four */
    uint8_t ref_img[RT_W * RT_H * 8]; uint64_t c_pass = 0, c_draw = 0, c_sub = 0;
    for (int cfg = 0; cfg < 4; cfg++) {
        const int attr = cfg & 1, dr = cfg >> 1;   /* 0 off, 1 attr only, 2 draws only (must be inert), 3 both */
        lagfx_protocol_t *p = setup(false); log_begin(); sw(attr, dr);
        cb_reset(); cb_begin(REF_TF2, 2, k_clr); cb_d(REF_P_NAN, 0); cb_d(REF_P_FADD, 0); cb_d(REF_P_FADD, 0); nan_exec(p, cb_finish());
        char *lg = log_end(); sw(0, 0);
        uint8_t img[RT_W * RT_H * 8]; rb(p, REF_TF2, img);
        lagfx_a64_nan_get(&st, &f); ns = lagfx_a64_nan_steps(S, 16);
        const uint64_t cp = p->diag2.exec.run.passes, cd = p->diag2.exec.run.draws, cs = p->diag2.exec.run.submits;
        printf("  cfg attr=%d draws=%d: passes=%llu draws=%llu submits=%llu snaps=%llu splits=%llu steps=%u\n", attr, dr, (unsigned long long)cp, (unsigned long long)cd, (unsigned long long)cs, (unsigned long long)st.snaps, (unsigned long long)st.splits, ns);
        if (cfg == 0) { memcpy(ref_img, img, sizeof img); c_pass = cp, c_draw = cd, c_sub = cs; }
        else { assert(!memcmp(ref_img, img, sizeof img) && cp == c_pass && cd == c_draw && cs == c_sub); }   /* NaN pixels included: nothing clamped or replaced, same number of submits */
        if (cfg == 0 || cfg == 2) assert(st.snaps == 0 && st.splits == 0 && st.passes_seen == 0 && ns == 0 && !strstr(lg, "g7-nan"));
        if (cfg == 1) assert(st.snaps == 1 && st.splits == 0 && ns == 0 && !strstr(lg, "g7-nan-step") && strstr(lg, "g7-nan-first"));
        if (cfg == 3) assert(st.splits == 2 && ns == 3 && S[2].ndraw == 1 && S[2].kind == LAGFX_NANS_CARRIED && strstr(lg, "g7-nan-step"));
        free(lg); finish(p);
    }
    puts("PASS (e): per-draw mode off (alone or without NAN_ATTR) records / splits / logs nothing; every combination renders identical bytes (NaN included) with the same pass / draw / submit counts");

    /* (f) the limit: DRAWS_MAX=2 with three draws tells draws 1 and (2..3) apart; DRAWS_MAX=1 does not split */
    for (int mx = 1; mx <= 2; mx++) {
        char v[8]; snprintf(v, sizeof v, "%d", mx); setenv("LAGFX_ARM64_NAN_ATTR_DRAWS_MAX", v, 1);
        lagfx_protocol_t *p = setup(false); sw(1, 1);
        cb_reset(); cb_begin(REF_TF2, 2, k_clr); cb_d(REF_P_NAN, 0); cb_d(REF_P_FADD, 0); cb_d(REF_P_FADD, 0); nan_exec(p, cb_finish());
        sw(0, 0); ns = lagfx_a64_nan_steps(S, 16); lagfx_a64_nan_get(&st, &f);
        assert(st.splits == (uint64_t)(mx - 1) && ns == (uint32_t)mx);
        if (mx == 1) assert(S[0].ndraw == 3 && S[0].kind == LAGFX_NANS_CREATED && S[0].before_src == LAGFX_NANS_BEFORE_CLEAR);   /* one state: draws 1..3 lumped; still 'created by these draws' (before = clear colour) */
        else assert(S[0].ndraw == 1 && S[1].ndraw == 2 && S[1].draw_lo == S[0].draw_hi + 1u && S[1].draw_hi == S[1].draw_lo + 1u && S[1].kind == LAGFX_NANS_CARRIED);
        finish(p);
    }
    unsetenv("LAGFX_ARM64_NAN_ATTR_DRAWS_MAX");
    puts("PASS (f): DRAWS_MAX bounds the told-apart draws (1: no split, draws lumped; 2: draw 1 and draws 2..3)");

    /* (g) cost on the host (lavapipe, 16x16 target, 3 draws, 40 execs each): wall time per exec and copies; not a device number */
    { const int N = 40; double t[3]; uint64_t sn[3], by[3], sp[3];
      for (int m = 0; m < 3; m++) {
          lagfx_protocol_t *p = setup(false); sw(m >= 1, m == 2);
          const double t0 = now_s();
          for (int i = 0; i < N; i++) { cb_reset(); cb_begin(REF_TF2, 2, k_clr); cb_d(REF_P_NAN, 0); cb_d(REF_P_FADD, 0); cb_d(REF_P_FADD, 0); nan_exec(p, cb_finish()); }
          t[m] = (now_s() - t0) / N; sw(0, 0); lagfx_a64_nan_get(&st, &f); sn[m] = st.snaps, by[m] = st.bytes, sp[m] = st.splits; finish(p);
      }
      printf("COST (host, 3-draw 16x16 RGBA16F pass, per exec): off %.3f ms | NAN_ATTR %.3f ms (%llu copies, %llu B per run) | NAN_ATTR+DRAWS %.3f ms (%llu copies, %llu B, %llu splits; MAX=4 -> %.2fx NAN_ATTR, %.2fx off)\n",
             t[0] * 1e3, t[1] * 1e3, (unsigned long long)sn[1], (unsigned long long)by[1], t[2] * 1e3, (unsigned long long)sn[2], (unsigned long long)by[2], (unsigned long long)sp[2], t[2] / t[1], t[2] / t[0]); }

    assert(lagfx_test_validation_expect(g_dev->vk, "nan-attr-draws") == 0);   /* no unexplained validation message: the copies are recorded outside the render pass, suspend / resume is valid usage */
    for (int i = 0; i < 5; i++) if (g_m[i]) vkDestroyShaderModule(g_dev->vk->device, g_m[i], NULL);
    if (g_pl) vkDestroyPipelineLayout(g_dev->vk->device, g_pl, NULL);
    if (g_dsl) vkDestroyDescriptorSetLayout(g_dev->vk->device, g_dsl, NULL);
    if (g_ipl) vkDestroyPipelineLayout(g_dev->vk->device, g_ipl, NULL);
    if (g_idsl) vkDestroyDescriptorSetLayout(g_dev->vk->device, g_idsl, NULL);
    lagfx_device_free(g_dev);
    free(g_mem);
    puts("PASS: nan attribution per draw");
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
