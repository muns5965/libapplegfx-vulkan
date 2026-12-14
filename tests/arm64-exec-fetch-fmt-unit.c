/* ARM64 exec: framebuffer fetch (input attachments) combined with blending on other colour formats / several attachments, overlapping primitives of ONE indexed strip draw (on the legacy
 * render-pass backend the draw is split so every primitive sees the previous one's result; with rasterization order it is one draw). Expected values come from a sequential model in this
 * file (binary16 and unorm8 conversions written here), never from the library:
 *   (a) ONE colour attachment RGBA16Float (the device's final surface format), blend ONE + ONE, shader o = dst + (0.5,0,0,0): per primitive v' = h(h?(v + (.5,0,0,0)) + v)
 *       (h = round to binary16; the rounding direction of the device's float -> half conversion (nearest even or toward zero, both allowed by Vulkan) is calibrated once by a clear, and
 *       the model is evaluated with the source rounded to half first AND not; a clear colour is picked for which both agree and for which the two rounding directions differ, so the check bites);
 *   (b) TWO attachments (slot 0 BGRA8, slot 1 RGBA16Float), shader o0 = dest1, o1 = dest0 + (.5,0,0,0): blend ONE + ONE on slot 0 only, slot 1 only, both, neither, 1..3 primitives.
 * Run on the default backend and with LAGFX_VK_FORCE_LEGACY_RENDERPASS=1 (see tests/meson.build). Harness: arm64-exec-run-unit.c (lavapipe + validation layer when enabled). SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
extern uint64_t lagfx_vk_validation_msg_count;

/* ---- conversions (IEEE binary16, round to nearest even) ---- */
static bool g_rtz;   /* the device converts float -> binary16 toward zero (llvmpipe) instead of to nearest even: the Vulkan spec allows either for attachment writes; calibrated at start */
static uint16_t f2h(float f) {
    uint32_t b; memcpy(&b, &f, 4);
    uint32_t sign = (b >> 16) & 0x8000u, e = (b >> 23) & 0xffu, m = b & 0x7fffffu;
    if (e == 0xffu) return (uint16_t)(sign | 0x7c00u | (m ? 0x200u : 0u));
    int32_t he = (int32_t)e - 127 + 15;
    if (he >= 31) return (uint16_t)(sign | 0x7c00u);
    uint32_t mant, shift;
    if (he <= 0) { if (he < -10) return (uint16_t)sign; mant = m | 0x800000u; shift = (uint32_t)(14 - he); he = 0; }
    else { mant = m; shift = 13; }
    uint32_t q = mant >> shift, rem = mant & ((1u << shift) - 1u), half = 1u << (shift - 1u);
    uint32_t out = he == 0 ? q : ((uint32_t)he << 10) | q;
    if (!g_rtz && (rem > half || (rem == half && (out & 1u)))) out++;
    return (uint16_t)(sign | out);
}
static float h2f(uint16_t h) {
    uint32_t s = (uint32_t)(h & 0x8000u) << 16, e = (h >> 10) & 0x1fu, m = h & 0x3ffu, b;
    if (e == 0) { if (!m) b = s; else { e = 1; while (!(m & 0x400u)) { m <<= 1; e--; } m &= 0x3ffu; b = s | ((e + 112u) << 23) | (m << 13); } }
    else if (e == 31) b = s | 0x7f800000u | (m << 13);
    else b = s | ((e + 112u) << 23) | (m << 13);
    float f; memcpy(&f, &b, 4); return f;
}
static float hr(float f) { return h2f(f2h(f)); }   /* round a float to binary16 and back */
static uint32_t u8r(float x, double *margin) {     /* unorm8 conversion, round to nearest; margin = distance of x * 255 from a rounding tie (0 = a tie) */
    if (x < 0) x = 0; if (x > 1) x = 1;
    double t = (double)x * 255.0; uint32_t k = (uint32_t)(t + 0.5);
    double fr = t - (double)(uint32_t)t; if (margin) { double d = fr > 0.5 ? fr - 0.5 : 0.5 - fr; if (d < *margin) *margin = d; }
    return k;
}

typedef struct { int b0, b1; } bl_t;   /* blend ONE + ONE enabled on slot 0 / slot 1; -1 = leave the harness state */
static bl_t g_bl = { -1, -1 };
static bool my_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    if (!resolver(c, p, t, ref, e, out)) return false;
    if (g_bl.b0 >= 0) {
        out->desc.blend_set = 1, out->desc.blend_enable = (uint8_t)g_bl.b0;
        out->desc.blend_src_rgb = out->desc.blend_src_a = out->desc.blend_dst_rgb = out->desc.blend_dst_a = VK_BLEND_FACTOR_ONE;
        out->desc.blend_op_rgb = out->desc.blend_op_a = VK_BLEND_OP_ADD;
        out->desc.color_write_mask = 0xfu; out->desc.masks_valid = 1;
        for (int i = 0; i < 4; i++) out->desc.color_write_masks[i] = 0xfu;
    }
    if (g_bl.b1 >= 0) {   /* slot 1 has its own state (independentBlend) */
        out->desc.slot_blend[1].set = 1, out->desc.slot_blend[1].enable = (uint8_t)g_bl.b1;
        out->desc.slot_blend[1].src_rgb = out->desc.slot_blend[1].dst_rgb = out->desc.slot_blend[1].src_a = out->desc.slot_blend[1].dst_a = VK_BLEND_FACTOR_ONE;
        out->desc.slot_blend[1].op_rgb = out->desc.slot_blend[1].op_a = VK_BLEND_OP_ADD;
    }
    return true;
}

static int g_fail;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, m); g_fail++; } } while (0)
static const char *backend(void) { return lagfx_vk_render_backend(g_dev->vk) == LAGFX_RENDER_LEGACY ? "legacy render pass" : "dynamic rendering"; }

/* inside the triangle (-.9,-.9) (.9,-.9) (0,.9) of the 16 x 16 target / outside it */
static const uint32_t IN_PX[5][2] = { { 8, 8 }, { 6, 8 }, { 10, 8 }, { 8, 7 }, { 8, 9 } };   /* inside whichever way the viewport flips y */
static const uint32_t OUT_PX[6][2] = { { 0, 0 }, { 15, 15 }, { 8, 0 }, { 8, 15 }, { 0, 8 }, { 15, 8 } };

/* ---- (a) one RGBA16Float attachment, blend ONE + ONE ---- */
static void half_model_step(float v[4], bool round_src) {
    float src[4] = { v[0] + 0.5f, v[1], v[2], v[3] };
    for (int i = 0; i < 4; i++) { if (round_src) src[i] = hr(src[i]); v[i] = hr(src[i] + v[i]); }
}
static void half_seq(const float c[4], int np, bool round_src, uint16_t out[4]) {
    float v[4]; for (int i = 0; i < 4; i++) v[i] = hr(c[i]);
    for (int k = 0; k < np; k++) half_model_step(v, round_src);
    for (int i = 0; i < 4; i++) out[i] = f2h(v[i]);
}
/* which way does the device convert float -> binary16 when it stores an attachment value? clear a target to 0.7 (not representable: nearest even 0x399a, toward zero 0x3999) and look */
static bool calibrate_half(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    g_res_tex2 = true;
    static const double clr[4] = { 0.7, 0.7, 0.7, 0.7 };
    cb_reset(); cb_pass(REF_TEX2, 2, clr); cb_viewport(RT_W, RT_H);
    exec(p, 1, cb_finish(), true);
    uint8_t img8[RT_W * RT_H * 8]; uint32_t w, h;
    bool ok = lagfx_a64_exec_readback_texture(p, t, REF_TEX2, img8, sizeof img8, &w, &h);
    uint16_t got = ok ? half_at(img8, 3, 3, 0) : 0;
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
    g_res_tex2 = false;
    if (got == 0x399au) g_rtz = false; else if (got == 0x3999u) g_rtz = true; else { fprintf(stderr, "calibration: a clear to 0.7 reads back as %04x (neither 399a nor 3999)\n", got); return false; }
    printf("calibration: this device converts float -> binary16 %s (0.7 -> %04x)\n", g_rtz ? "toward zero" : "to nearest even", got);
    return true;
}
static void test_half_target_blend(void) {
    int f0 = g_fail;
    /* a clear colour for which: both readings of the blend precision agree for 1..4 primitives, and the other rounding direction would give other bits (so the comparison tells them apart) */
    static const float CAND[][4] = { { 0.1f, 0.3f, 0.7f, 0.45f }, { 0.1f, 0.2f, 0.3f, 0.7f }, { 0.3f, 0.6f, 0.45f, 0.7f }, { 0.7f, 0.1f, 0.2f, 0.3f }, { 0.45f, 0.45f, 0.45f, 0.45f }, { 0.6f, 0.7f, 0.1f, 0.3f } };
    int pick = -1;
    for (size_t ci = 0; ci < sizeof CAND / sizeof CAND[0] && pick < 0; ci++) {
        bool agree = true, differs = false;
        for (int np = 1; np <= 4; np++) { uint16_t a[4], b[4], o[4]; half_seq(CAND[ci], np, true, a); half_seq(CAND[ci], np, false, b); for (int i = 0; i < 4; i++) if (a[i] != b[i]) agree = false;
            g_rtz = !g_rtz; half_seq(CAND[ci], np, false, o); g_rtz = !g_rtz; for (int i = 0; i < 4; i++) if (o[i] != b[i]) differs = true; }
        if (agree && differs) pick = (int)ci;
    }
    CHECK(pick >= 0, "a clear colour exists for which the model is unambiguous and rounding-sensitive");
    if (pick < 0) return;
    double clr[4]; for (int i = 0; i < 4; i++) clr[i] = (double)CAND[pick][i];
    for (int np = 1; np <= 4; np++) {
        uint16_t want[4]; half_seq(CAND[pick], np, false, want);
        setenv("LAGFX_ARM64_EXEC", "1", 1);
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        lagfx_task_entry_t *t = def_task(p, 1);
        build_objects();
        lagfx_a64_exec_set_pipeline_resolver(p, my_resolver, NULL);
        g_blend.fetch = 1; g_blend.set = 0; g_bl.b0 = 1; g_bl.b1 = -1; g_res_tex2 = true;
        cb_reset(); cb_pass(REF_TEX2, 2, clr); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
        cb_draw_indexed_prim(REF_IB, (uint32_t)np + 2u, 4);
        exec(p, 1, cb_finish(), true);
        __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
        CHECK(R->submit_failed == 0 && R->draws == 1 && p->diag2.exec.pipe.fbfetch_draws >= 1, "one fetch draw ran");
        uint8_t img8[RT_W * RT_H * 8]; uint32_t w, h;
        CHECK(lagfx_a64_exec_readback_texture(p, t, REF_TEX2, img8, sizeof img8, &w, &h), "readback");
        for (uint32_t k = 0; k < 5; k++) for (int c = 0; c < 4; c++) {
            uint16_t got = half_at(img8, IN_PX[k][0], IN_PX[k][1], (uint32_t)c);
            if (got != want[c]) { fprintf(stderr, "half target, %d primitives (%s) px(%u,%u) c%d: got %04x (%g), want %04x (%g)\n", np, backend(), IN_PX[k][0], IN_PX[k][1], c, got, h2f(got), want[c], h2f(want[c])); g_fail++; }
        }
        for (uint32_t k = 0; k < 6; k++) for (int c = 0; c < 4; c++) CHECK(half_at(img8, OUT_PX[k][0], OUT_PX[k][1], (uint32_t)c) == f2h(CAND[pick][c]), "outside the triangle: the clear colour");
        lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
        g_blend.fetch = 0; g_res_tex2 = false; g_bl.b0 = -1;
    }
    if (g_fail == f0) printf("PASS: framebuffer fetch on an RGBA16Float target, ONE + ONE blending, 1..4 overlapping primitives (%s): half-float bits equal the sequential model\n", backend());
}

/* ---- (b) two attachments, o0 = dest1, o1 = dest0 + (.5,0,0,0), blend per slot ---- */
static void two_model_step(uint32_t k[4], float d1[4], bool b0, bool b1, bool round_src, double *margin) {
    float d0[4], o0[4], o1[4];
    for (int i = 0; i < 4; i++) d0[i] = (float)k[i] / 255.0f;
    for (int i = 0; i < 4; i++) o0[i] = d1[i];
    o1[0] = d0[0] + 0.5f; o1[1] = d0[1]; o1[2] = d0[2]; o1[3] = d0[3];
    uint32_t nk[4]; float nd1[4];
    for (int i = 0; i < 4; i++) {
        if (round_src) { uint32_t s8 = u8r(o0[i], margin); nk[i] = b0 ? (s8 + k[i] > 255u ? 255u : s8 + k[i]) : s8; }
        else nk[i] = u8r(b0 ? o0[i] + d0[i] : o0[i], margin);
        float s = round_src ? hr(o1[i]) : o1[i];
        nd1[i] = b1 ? hr(s + d1[i]) : hr(o1[i]);
    }
    for (int i = 0; i < 4; i++) k[i] = nk[i], d1[i] = nd1[i];
}
static const uint32_t C0K[4] = { 153, 64, 51, 64 };            /* slot 0 clear = k / 255, exact in unorm8 */
static double C1[4];                                            /* slot 1 clear (RGBA16Float), picked by pick_c1 */
static bool pick_c1(void) {
    static const double CAND[][4] = { { 0.8, 0.25, 0.25, 0.2 }, { 0.7, 0.3, 0.45, 0.6 }, { 0.1, 0.7, 0.3, 0.45 }, { 0.25, 0.25, 0.25, 0.25 }, { 0.6, 0.2, 0.8, 0.3 }, { 0.45, 0.1, 0.7, 0.2 } };
    for (size_t ci = 0; ci < sizeof CAND / sizeof CAND[0]; ci++) {
        bool ok = true; double margin = 1.0;
        for (int np = 1; np <= 3 && ok; np++) for (int b0 = 0; b0 < 2 && ok; b0++) for (int b1 = 0; b1 < 2 && ok; b1++) {
            uint32_t ka[4], kb[4]; float da[4], db[4];
            for (int i = 0; i < 4; i++) { ka[i] = kb[i] = C0K[i]; da[i] = db[i] = hr((float)CAND[ci][i]); }
            for (int s = 0; s < np; s++) { two_model_step(ka, da, b0, b1, true, &margin); two_model_step(kb, db, b0, b1, false, &margin); }
            for (int i = 0; i < 4; i++) if (ka[i] != kb[i] || f2h(da[i]) != f2h(db[i])) ok = false;
        }
        if (ok && margin > 0.15) { for (int i = 0; i < 4; i++) C1[i] = CAND[ci][i]; return true; }
    }
    return false;
}
static void two_case(int np, int b0, int b1) {
    double c0[4]; for (int i = 0; i < 4; i++) c0[i] = (double)C0K[i] / 255.0;
    uint32_t ka[4], kb[4]; float da[4], db[4]; double margin = 1.0;
    for (int i = 0; i < 4; i++) { ka[i] = kb[i] = C0K[i]; da[i] = db[i] = hr((float)C1[i]); }
    for (int s = 0; s < np; s++) { two_model_step(ka, da, b0, b1, true, &margin); two_model_step(kb, db, b0, b1, false, &margin); }
    for (int i = 0; i < 4; i++) CHECK(ka[i] == kb[i] && f2h(da[i]) == f2h(db[i]), "model self-check: both blend-precision readings agree");
    CHECK(margin > 0.15, "model self-check: no unorm8 conversion near a rounding tie");
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, my_resolver, NULL);
    g_blend.fetch = 2; g_blend.set = 0; g_res_tex2 = true; g_bl.b0 = b0; g_bl.b1 = b1;
    const uint32_t refs[2] = { REF_TEX, REF_TEX2 };
    const uint16_t loads[2] = { 2, 2 };
    const double clr[2][4] = { { c0[0], c0[1], c0[2], c0[3] }, { C1[0], C1[1], C1[2], C1[3] } };
    cb_reset(); cb_pass_n(refs, loads, clr); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
    cb_draw_indexed_prim(REF_IB, (uint32_t)np + 2u, 4);
    exec(p, 1, cb_finish(), true);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    CHECK(R->submit_failed == 0 && R->draws == 1, "one two-attachment fetch draw ran");
    uint8_t img[RT_W * RT_H * 4], img8[RT_W * RT_H * 8]; uint32_t w, h;
    CHECK(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h), "readback slot 0");
    CHECK(lagfx_a64_exec_readback_texture(p, t, REF_TEX2, img8, sizeof img8, &w, &h), "readback slot 1");
    for (uint32_t k = 0; k < 5; k++) {
        uint32_t v = px(img, IN_PX[k][0], IN_PX[k][1]), want = (ka[3] << 24) | (ka[0] << 16) | (ka[1] << 8) | ka[2];   /* memory order B G R A: u32 = A R G B */
        if (v != want) { fprintf(stderr, "two attachments, %d primitives, blend slot0=%d slot1=%d (%s) slot 0 px(%u,%u): got %08x want %08x\n", np, b0, b1, backend(), IN_PX[k][0], IN_PX[k][1], v, want); g_fail++; }
        for (int c = 0; c < 4; c++) {
            uint16_t got = half_at(img8, IN_PX[k][0], IN_PX[k][1], (uint32_t)c);
            if (got != f2h(da[c])) { fprintf(stderr, "two attachments, %d primitives, blend slot0=%d slot1=%d (%s) slot 1 px(%u,%u) c%d: got %04x (%g) want %04x (%g)\n", np, b0, b1, backend(), IN_PX[k][0], IN_PX[k][1], c, got, h2f(got), f2h(da[c]), da[c]); g_fail++; }
        }
    }
    for (uint32_t k = 0; k < 6; k++) {
        uint32_t v = px(img, OUT_PX[k][0], OUT_PX[k][1]), want = (C0K[3] << 24) | (C0K[0] << 16) | (C0K[1] << 8) | C0K[2];
        CHECK(v == want, "outside the triangle: slot 0 keeps its clear colour");
        for (int c = 0; c < 4; c++) CHECK(half_at(img8, OUT_PX[k][0], OUT_PX[k][1], (uint32_t)c) == f2h((float)C1[c]), "outside the triangle: slot 1 keeps its clear colour");
    }
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
    g_blend.fetch = 0; g_res_tex2 = false; g_bl.b0 = g_bl.b1 = -1;
}
static void test_two_attachments(void) {
    int f0 = g_fail;
    if (!g_dev->vk->have_independent_blend) { puts("SKIP: two attachments with per-slot blend need independentBlend"); return; }
    CHECK(pick_c1(), "a slot-1 clear colour exists for which the model is unambiguous");
    if (g_fail != f0) return;
    for (int np = 1; np <= 3; np++) for (int b0 = 0; b0 < 2; b0++) for (int b1 = 0; b1 < 2; b1++) two_case(np, b0, b1);
    if (g_fail == f0) printf("PASS: framebuffer fetch with TWO attachments (BGRA8 + RGBA16Float), blend ONE + ONE on slot 0 / slot 1 / both / neither, 1..3 overlapping primitives (%s): both slots equal the sequential model\n", backend());
}

int main(void) {
    /* the same explained validation-layer allowances as arm64-exec-run-unit.c (an installed layer that predates local read / the rasterization-order extension form) */
    lagfx_test_validation_allow_old_layer_localread();
    if (lagfx_test_validation_layer_version() && lagfx_test_validation_layer_version() < VK_MAKE_API_VERSION(0, 1, 3, 287)) lagfx_test_validation_allow("VUID-VkGraphicsPipelineCreateInfo-flags-06482");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    if (!lagfx_vk_fetch_capable(g_dev->vk)) { puts("SKIP: framebuffer fetch not available on this device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    if (!calibrate_half()) { g_fail++; } else test_half_target_blend();
    test_two_attachments();
    if (lagfx_test_validation_expect(g_dev->vk, "arm64-exec-fetch-fmt") != 0) { puts("FAIL: validation"); g_fail++; }
    struct lagfx_vk_state *vk = g_dev->vk;
    if (g_vs) vkDestroyShaderModule(vk->device, g_vs, NULL);
    if (g_fs) vkDestroyShaderModule(vk->device, g_fs, NULL);
    if (g_fs_fetch) vkDestroyShaderModule(vk->device, g_fs_fetch, NULL);
    if (g_fs_fetch2) vkDestroyShaderModule(vk->device, g_fs_fetch2, NULL);
    if (g_fetch_pl) vkDestroyPipelineLayout(vk->device, g_fetch_pl, NULL);
    if (g_fetch_dsl) vkDestroyDescriptorSetLayout(vk->device, g_fetch_dsl, NULL);
    if (g_fetch2_pl) vkDestroyPipelineLayout(vk->device, g_fetch2_pl, NULL);
    if (g_fetch2_dsl) vkDestroyDescriptorSetLayout(vk->device, g_fetch2_dsl, NULL);
    lagfx_device_free(g_dev);
    free(g_mem);
    puts(g_fail ? "FAILED" : "ALL PASS");
    return g_fail != 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
