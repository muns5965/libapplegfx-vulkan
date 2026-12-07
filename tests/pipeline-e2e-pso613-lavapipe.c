/*
 * libapplegfx-vulkan -- END-TO-END (decode -> arm64_exec_run.c pipeline_for / blend_for_formats -> builder -> draw -> read-back) for the S26 PSO 6_13 condition.
 * tests/pipeline-e2e-pso613-lavapipe.c
 *
 * SPDX-License-Identifier: MIT
 *
 * SCOPE: host (lavapipe or whatever Vulkan device the loader gives). NOT Adreno correctness. Harness: tests/arm64-exec-run-unit.c (included, main renamed): the REAL protocol ring ->
 * CmdExecIndirect -> render segment -> pipeline resolver hook -> the REAL static pipeline_for() + blend_for_formats() of arm64_exec_run.c (no re-implementation; n_color, independent_blend,
 * colour formats, dyn_state, samples, fmtcap are all set by production code) -> lagfx_pipeline_build -> vkCmdDraw -> lagfx_a64_exec_readback_texture.
 * What is NOT production code: the resolver below. It stands in for lagfx_a64_pipeline_resolve (which needs AIR shaders): it runs the PRODUCTION decode on the byte-exact S26 descriptor
 * (lagfx_a64_decode_color_att + lagfx_a64_blend_to_desc_ex, the calls arm64_pipeline.c makes at line ~722) and attaches hand-written GLSL SPIR-V (tests/pipeline-mrt-shaders.h).
 * Input origin: pso_6_13 = the 188 bytes of /tmp/ex1/dump/pso_6_13_9bdc301b104baec7.bin (S26 run 20261207-191424-997), copied from tests/pipeline-color-decode-unit.c; compared byte-for-byte with
 * the dump file when that file exists (reported, not required). The conditions come from the dump: slot0 BGRA8 (80) {4:5,7:5,9:0} blend off mask 0 | slot1 RGBA16F (115) mask 0 | slot2 R32Float (55)
 * {2:1,4:1,9:8} blend ON src ONE dst ONE (alpha 1/0) mask R. PSO ids are not used as keys.
 * Expected values are computed by hand from the pre-fill constants and Vulkan blend semantics (clear R 0.25 + fragment 0.5, ONE/ONE add = 0.75), not from the code under test.
 * Mutation checks (built into the run; each MUST give a different pixel than the fix): M1 slot_blend of attachments 1..3 cleared (the pre-slot_blend behaviour: RT2 overwritten with 0.5),
 * M2 masks_valid = 0 (the pre-per-slot-mask behaviour: RT0/RT1 overwritten), and the independentBlend = 0 case (RT2 never written, documented real behaviour).
 * independentBlend = 0 is produced by clearing the device flag vk->have_independent_blend for the case (the VkDevice keeps the feature; pipeline_for and the builder branch on the flag).
 * The case also reads the builder's `g7-pipe-final` log line (the Vulkan structs actually passed to vkCreateGraphicsPipelines) from LAGFX_LOG_FILE.
 * Exit 77 = SKIP (no Vulkan / independentBlend absent for the main cases / R32F not a blendable colour attachment). Planned vs executed counts are printed.
 */
#undef NDEBUG   /* the asserts ARE the test */
#include <unistd.h>
#include <sys/stat.h>
#define main exec_run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "pipeline-mrt-shaders.h"
#include "vulkan/format_caps.h"
#include "protocol/arm64_pipeline.h"

#define REF_R32 30u
#define VPN_R32 18u

/* S26 pso_6_13, byte-exact (same bytes as tests/pipeline-color-decode-unit.c) */
static const uint8_t pso_6_13[188] = {0x0e,0x00,0x00,0x00,0xbc,0x00,0x00,0x00,0x0d,0x00,0x00,0x00,0xa9,0x00,0x00,0x00,0x04,0x00,0x04,0x19,0x00,0x00,0x00,0x08,0x04,0x48,0x00,0x00,0x00,0x01,0x04,0x0c,0x00,0x00,0x00,0x02,0x04,0x0b,0x00,0x00,0x00,0x63,0x6f,0x6d,0x2e,0x61,0x70,0x70,0x6c,0x65,0x2e,0x63,0x6f,0x72,0x65,0x61,0x6e,0x69,0x6d,0x61,0x74,0x69,0x6f,0x6e,0x2e,0x50,0x42,0x47,0x52,0x41,0x42,0x73,0x6f,0x76,0x58,0x6d,0x77,0x5f,0x54,0x70,0x72,0x63,0x41,0x33,0x58,0x68,0x66,0x00,0x03,0x00,0x00,0x00,0x10,0x00,0x00,0x00,0x2f,0x00,0x00,0x00,0x42,0x00,0x00,0x00,0x05,0x00,0x04,0x00,0x00,0x00,0x00,0x01,0x04,0x50,0x00,0x00,0x00,0x04,0x04,0x05,0x00,0x00,0x00,0x07,0x04,0x05,0x00,0x00,0x00,0x09,0x04,0x00,0x00,0x00,0x00,0x03,0x00,0x04,0x01,0x00,0x00,0x00,0x01,0x04,0x73,0x00,0x00,0x00,0x09,0x04,0x00,0x00,0x00,0x00,0x05,0x00,0x04,0x02,0x00,0x00,0x00,0x01,0x04,0x37,0x00,0x00,0x00,0x02,0x04,0x01,0x00,0x00,0x00,0x04,0x04,0x01,0x00,0x00,0x00,0x09,0x04,0x08,0x00,0x00,0x00,0x00,0x00,0x00};

static int g_checks, g_fail;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void put_tex_e(uint32_t ref, uint32_t vpn, uint32_t mtl_fmt, uint32_t bpp) {
    uint8_t t[220]; memset(t, 0, sizeof t);
    uint64_t tlen = RT_W * RT_H * (uint64_t)bpp; memcpy(t, &tlen, 8); memcpy(t + 8, &vpn, 4);
    t[12] = 1;
    { uint8_t *mp = t + 12 + 0x18; uint64_t row = RT_W * (uint64_t)bpp; uint32_t mw = RT_W, mh = RT_H, md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec = 12 + 0x18 + 36, tag = 0x14; memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 2; d[2] = (uint8_t)mtl_fmt;
    uint32_t w = RT_W, h = RT_H, one = 1; memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &one, 4);
    d[16] = 1; d[18] = 1;
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + 0x700u, t, tsize);
    entry(ref, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + 0x700u);
}

/* three-attachment pass: refs[3] (texture refs), clear colours */
static void cb_pass3(const uint32_t ref[3], const double clear[3][4]) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    for (int k = 0; k < 3; k++) {
        uint8_t *c = r + 0x4c + 0x3c * k;
        uint16_t load = 2, store = 1;
        memcpy(c, &ref[k], 4); memcpy(c + 20, &load, 2); memcpy(c + 22, &store, 2); memcpy(c + 0x1c, clear[k], 32);
    }
    cb_cmd(26, r, sizeof r);
}
static void exec3(lagfx_protocol_t *p, uint32_t task, uint32_t len) {
    uint32_t w[3 + 12 + 4], n = 0;
    w[n++] = task; w[n++] = 6; w[n++] = 1;
    w[n++] = REF_TEX; w[n++] = 2; w[n++] = REF_TEX2; w[n++] = 2; w[n++] = REF_R32; w[n++] = 2; w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = REF_IB; w[n++] = 1;
    uint64_t off = VA_CMD, l = len;
    memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}

/* ---- the resolver: PRODUCTION decode of the real bytes + hand-written shaders ---- */
enum { M_REAL = 0, M_NO_SLOT_BLEND, M_NO_MASKS };
static int g_mode;
static VkShaderModule g_mvs, g_mfs;
static bool e2e_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)e; (void)ref;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_mvs) {
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof mrt_vs_spv, .pCode = mrt_vs_spv };
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_mvs) == VK_SUCCESS);
        ci.codeSize = sizeof mrt_fs3_spv, ci.pCode = mrt_fs3_spv;
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_mfs) == VK_SUCCESS);
    }
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_mvs, out->desc.fragment_shader = g_mfs, out->desc.layout = vk->empty_layout;
    out->desc.vertex_spv = mrt_vs_spv, out->desc.vertex_spv_bytes = sizeof mrt_vs_spv, out->desc.fragment_spv = mrt_fs3_spv, out->desc.fragment_spv_bytes = sizeof mrt_fs3_spv;
    out->desc.vertex_entry_point = out->desc.fragment_entry_point = "main";
    lagfx_a64_blend_t o; lagfx_a64_slot_status_t st;
    lagfx_a64_decode_color_att(pso_6_13, sizeof pso_6_13, &o);
    assert(o.found && o.n_att == 3 && o.slot[0].pixfmt == 80 && o.slot[1].pixfmt == 115 && o.slot[2].pixfmt == 55);
    assert(lagfx_a64_blend_to_desc_ex(&o, &out->desc, &st));
    assert(st.s[0] == LAGFX_A64_SLOT_MAPPED && st.s[1] == LAGFX_A64_SLOT_MAPPED && st.s[2] == LAGFX_A64_SLOT_MAPPED);
    if (g_mode == M_NO_SLOT_BLEND) for (int i = 1; i < 4; i++) out->desc.slot_blend[i].set = 0;
    if (g_mode == M_NO_MASKS) out->desc.masks_valid = 0, out->desc.color_write_mask = 0xf;
    out->release = rel;
    return true;
}

/* ---- g7-pipe-final log reader ---- */
static char g_logpath[64];
static long log_size(void) { FILE *f = fopen(g_logpath, "r"); if (!f) return 0; fseek(f, 0, SEEK_END); long n = ftell(f); fclose(f); return n; }
/* last g7-pipe-final line written after offset `from` (empty string when none) */
static void last_final(long from, char *dst, size_t n) {
    dst[0] = 0; FILE *f = fopen(g_logpath, "r"); if (!f) return;
    fseek(f, from, SEEK_SET);
    char l[4096]; while (fgets(l, sizeof l, f)) if (strstr(l, "g7-pipe-final")) snprintf(dst, n, "%s", l);
    fclose(f);
}

/* ---- format-capability injection (the same wrapper as tests/arm64-render-compat-unit.c: clears one feature of one format) ---- */
typedef struct { lagfx_fmtcap_backend_t real; VkFormat fmt; VkFormatFeatureFlags clear; } inj_t;
static inj_t g_inj; static lagfx_fmtcap_backend_t g_inj_be;
static void inj_fp(void *c, VkFormat f, VkFormatProperties2 *o) { inj_t *i = c; i->real.format_props2(i->real.ctx, f, o); if (f == i->fmt) o->formatProperties.optimalTilingFeatures &= ~i->clear; }
static VkResult inj_ifp(void *c, const VkPhysicalDeviceImageFormatInfo2 *in, VkImageFormatProperties2 *o) { inj_t *i = c; return i->real.image_format_props2(i->real.ctx, in, o); }
static void inject(VkFormat f, VkFormatFeatureFlags clear) {
    static lagfx_fmtcap_backend_t st;
    const lagfx_fmtcap_backend_t *real = lagfx_fmtcap_device_backend(g_dev->vk->phys_device, &st);
    g_inj = (inj_t){ *real, f, clear }; g_inj_be = (lagfx_fmtcap_backend_t){ &g_inj, inj_fp, inj_ifp };
    lagfx_fmtcap_test_backend = &g_inj_be;
}

typedef struct { uint8_t bgra[RT_W * RT_H * 4]; uint16_t half[RT_W * RT_H * 4]; float r32[RT_W * RT_H]; uint64_t draws, submit_failed, multi_attach, indep_mismatch, blend_off_fmt, pipe_fail; char fin[4096]; } res_t;

/* one exec of the 3-attachment pass with the given resolver mode / device flag / injection; fills `o`. */
static void run3(int mode, bool indep_blend, bool inject_r32_noblend, res_t *o) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    put_tex_e(REF_R32, VPN_R32, 55, 4);
    lagfx_a64_exec_set_pipeline_resolver(p, e2e_resolver, NULL);
    g_mode = mode;
    const bool saved = g_dev->vk->have_independent_blend;
    g_dev->vk->have_independent_blend = indep_blend;
    if (inject_r32_noblend) inject(VK_FORMAT_R32_SFLOAT, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT);
    const uint32_t refs[3] = { REF_TEX, REF_TEX2, REF_R32 };
    const double clr[3][4] = { { 0.1, 0.2, 0.3, 0.4 }, { 0.5, 0.25, 0.125, 1.0 }, { 0.25, 0, 0, 0 } };
    long from = log_size();
    cb_reset(); cb_pass3(refs, clr); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_draw(0, 3);
    exec3(p, 1, cb_finish());
    g_dev->vk->have_independent_blend = saved;
    lagfx_fmtcap_test_backend = NULL;
    memset(o, 0, sizeof *o);
    uint32_t w, h;
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, o->bgra, sizeof o->bgra, &w, &h));
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX2, o->half, sizeof o->half, &w, &h));
    assert(lagfx_a64_exec_readback_texture(p, t, REF_R32, o->r32, sizeof o->r32, &w, &h));
    o->draws = p->diag2.exec.run.draws, o->submit_failed = p->diag2.exec.run.submit_failed, o->multi_attach = p->diag2.exec.run.multi_attach;
    o->indep_mismatch = p->diag2.exec.run.blend_indep_mismatch, o->blend_off_fmt = p->diag2.exec.fmt.blend_off_format, o->pipe_fail = p->diag2.exec.pipe.pipe_build_failed;
    last_final(from, o->fin, sizeof o->fin);
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
    g_mode = M_REAL;
}

static bool near_(int a, int b) { return abs(a - b) <= 1; }
/* RT0 / RT1 still hold their clear colours (bytes B8G8R8A8: A R G B word; hand-computed .1 .2 .3 .4 -> 26 51 77 102 +-1; halves exact) */
static bool rt01_unchanged(const res_t *r) {
    const uint32_t v = px(r->bgra, 8, 8); const uint16_t *h = &r->half[(8 * RT_W + 8) * 4];
    return near_(v >> 24, 102) && near_((v >> 16) & 255, 26) && near_((v >> 8) & 255, 51) && near_(v & 255, 77) && h[0] == 0x3800 && h[1] == 0x3400 && h[2] == 0x3000 && h[3] == 0x3C00;
}
static float rt2(const res_t *r) { return r->r32[8 * RT_W + 8]; }
#define RT2_PIXELS_UNIFORM(r) do { for (unsigned i_ = 1; i_ < RT_W * RT_H; i_++) CHECK((r)->r32[i_] == (r)->r32[0], "RT2 not uniform at %u", i_); } while (0)

int main(void) {
    mkdir("/tmp/agentB", 0777);
    snprintf(g_logpath, sizeof g_logpath, "/tmp/agentB/e2e-log-%d.txt", (int)getpid());
    FILE *lf = fopen(g_logpath, "w"); if (lf) fclose(lf);
    setenv("LAGFX_LOG_FILE", g_logpath, 1); setenv("LAGFX_LOG_LEVEL", "info", 1);
    lagfx_test_validation_allow_old_layer_localread();
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(g_dev->vk->phys_device, &pp);
    printf("device: %s independentBlend=%d dynamicRendering=%d (scope: host, NOT Adreno)\n", pp.deviceName, (int)g_dev->vk->have_independent_blend, (int)g_dev->vk->have_dynamic_rendering);
    if (!g_dev->vk->have_independent_blend) { puts("SKIP: independentBlend absent on this device"); return 77; }
    {   VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(g_dev->vk->phys_device, VK_FORMAT_R32_SFLOAT, &fp);
        if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)) { puts("SKIP: R32_SFLOAT is not a blendable colour attachment here"); return 77; } }
    {   /* the embedded bytes vs the dump file (when present) */
        FILE *f = fopen("/tmp/ex1/dump/pso_6_13_9bdc301b104baec7.bin", "rb");
        if (f) { uint8_t b[256]; size_t n = fread(b, 1, sizeof b, f); fclose(f); CHECK(n == sizeof pso_6_13 && !memcmp(b, pso_6_13, n), "embedded pso_6_13 differs from the dump file"); printf("input: embedded bytes %s the dump file\n", (n == sizeof pso_6_13 && !memcmp(b, pso_6_13, n)) ? "match" : "DIFFER from"); }
        else puts("input: dump file not present, embedded bytes used (labelled from tests/pipeline-color-decode-unit.c)");
    }
    int planned = 0, executed = 0;
    static res_t r;

    /* 1. production path, S26 conditions */
    planned++; executed++;
    run3(M_REAL, true, false, &r);
    printf("case1 real pipeline_for: RT2=%g draws=%llu\n  %s", (double)rt2(&r), (unsigned long long)r.draws, r.fin);
    CHECK(r.draws == 1 && r.submit_failed == 0 && r.pipe_fail == 0, "case1 draw/submit/build counters %llu %llu %llu", (unsigned long long)r.draws, (unsigned long long)r.submit_failed, (unsigned long long)r.pipe_fail);
    CHECK(r.multi_attach >= 1 && r.indep_mismatch == 0 && r.blend_off_fmt == 0, "case1 counters multi=%llu mismatch=%llu off=%llu", (unsigned long long)r.multi_attach, (unsigned long long)r.indep_mismatch, (unsigned long long)r.blend_off_fmt);
    CHECK(rt2(&r) == 0.75f, "case1 RT2 = %g, expected 0.75 (clear .25 + .5 ONE/ONE, mask R)", (double)rt2(&r)); RT2_PIXELS_UNIFORM(&r);
    CHECK(rt01_unchanged(&r), "case1 RT0 / RT1 (writeMask 0) changed");
    CHECK(strstr(r.fin, "n=3 indep=1") && strstr(r.fin, "a0{fmt=44 en=0") && strstr(r.fin, "wm=0x0} a1{fmt=97 en=0") && strstr(r.fin, "a2{fmt=100 en=1 rgb=1/1/0 a=1/0/0 wm=0x1}"),
          "case1 g7-pipe-final does not show the S26 per-slot state: %s", r.fin);

    /* 2. mutation M1: slot_blend cleared -> attachment 0's (off) blend: RT2 overwritten */
    planned++; executed++;
    run3(M_NO_SLOT_BLEND, true, false, &r);
    printf("case2 M1 (slot_blend cleared): RT2=%g\n", (double)rt2(&r));
    CHECK(r.draws == 1 && rt2(&r) == 0.5f && rt01_unchanged(&r), "case2 M1 expected RT2 0.5 (overwrite), got %g", (double)rt2(&r));
    CHECK(strstr(r.fin, "a2{fmt=100 en=0"), "case2 M1 final state: %s", r.fin);

    /* 3. mutation M2: no per-slot masks -> every attachment written */
    planned++; executed++;
    run3(M_NO_MASKS, true, false, &r);
    {   const uint32_t v = px(r.bgra, 8, 8); const uint16_t *h = &r.half[(8 * RT_W + 8) * 4];
        printf("case3 M2 (masks_valid=0): RT0 %08x RT1 %04x RT2=%g\n", v, h[0], (double)rt2(&r));
        CHECK(r.draws == 1 && v == 0xffff0000u && (h[0] == 0x3B33 || h[0] == 0x3B34) && rt2(&r) == 0.75f, "case3 M2 expected RT0 overwritten (ff ff 00 00), RT1 .9, RT2 .75"); }

    /* 4. independentBlend = 0: every attachment gets attachment 0's state (mask 0, blend off): RT2 is never written */
    planned++; executed++;
    run3(M_REAL, false, false, &r);
    printf("case4 independentBlend=0: RT2=%g mismatch=%llu\n  %s", (double)rt2(&r), (unsigned long long)r.indep_mismatch, r.fin);
    CHECK(r.draws == 1 && r.submit_failed == 0 && r.pipe_fail == 0, "case4 draw failed");
    CHECK(rt2(&r) == 0.25f && rt01_unchanged(&r), "case4 expected NOTHING written (attachment 0: mask 0), RT2 = %g", (double)rt2(&r));
    CHECK(r.indep_mismatch >= 1, "case4 blend_indep_mismatch not counted (%llu)", (unsigned long long)r.indep_mismatch);
    CHECK(strstr(r.fin, "indep=0") && strstr(r.fin, "a2{fmt=100 en=0") && !strstr(r.fin, "wm=0x1}") && !strstr(r.fin, "wm=0xf}"), "case4 final: every attachment must carry attachment 0's state: %s", r.fin);

    /* 5. blend_for_formats, independentBlend on, R32F cannot blend (injected): slot 2's blend is switched off and counted, the mask stays R: RT2 = overwrite 0.5 */
    planned++; executed++;
    run3(M_REAL, true, true, &r);
    printf("case5 R32F unblendable, indep: RT2=%g blend_off_format=%llu\n  %s", (double)rt2(&r), (unsigned long long)r.blend_off_fmt, r.fin);
    CHECK(r.draws == 1 && r.blend_off_fmt == 1 && rt2(&r) == 0.5f && rt01_unchanged(&r), "case5 expected blend_off_format 1, RT2 0.5, got %llu / %g", (unsigned long long)r.blend_off_fmt, (double)rt2(&r));
    CHECK(strstr(r.fin, "a2{fmt=100 en=0") && strstr(r.fin, "wm=0x1}"), "case5 final: %s", r.fin);

    /* 6. same injection, independentBlend = 0: slot 2's own state is never used (it copies attachment 0, blend off), so nothing is switched off and counted */
    planned++; executed++;
    run3(M_REAL, false, true, &r);
    printf("case6 R32F unblendable, no indep: RT2=%g blend_off_format=%llu mismatch=%llu\n", (double)rt2(&r), (unsigned long long)r.blend_off_fmt, (unsigned long long)r.indep_mismatch);
    CHECK(r.draws == 1 && r.blend_off_fmt == 0 && rt2(&r) == 0.25f && r.indep_mismatch >= 1, "case6 expected blend_off_format 0, RT2 0.25 (mask 0), mismatch >= 1");

    if (lagfx_test_validation_expect(g_dev->vk, "pipeline-e2e-pso613") != 0) { puts("FAIL: validation"); return 1; }
    if (g_mvs) vkDestroyShaderModule(g_dev->vk->device, g_mvs, NULL);
    if (g_mfs) vkDestroyShaderModule(g_dev->vk->device, g_mfs, NULL);
    printf("%s: planned %d cases, executed %d, skipped %d; %d checks, %d failed\n", g_fail ? "FAIL" : "PASS", planned, executed, planned - executed, g_checks, g_fail);
    lagfx_device_free(g_dev); free(g_mem);
    return g_fail ? 1 : 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
