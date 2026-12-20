/* LAGFX_FMT53_UINTVIEW=auto (lagfx_a64_res_sample_view_for_class, the one function the compute, graphics-draw and tile paths call): the view of a Metal-53 BGRA8 mapped surface follows the numeric class of the
 * shader's image. Host test on lavapipe with the validation layer; checks selection, refusal reasons and counters on the resolver (the three call sites share this function), that =1 / =0 / unset are exactly
 * lagfx_a64_res_sample_view_for, the tile scan's class extraction (hand-built SPIR-V), and a REAL float kernel (VTMTS, texture2d<float>) reading a fmt 53 surface under auto == the unset result.
 * No Apple reference; nothing here says anything about the device. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define E2E_NO_MAIN 1
#include "arm64-compute-vtmts-541-e2e-unit.c"
#include "../src/protocol/diag.h"
#ifdef LAGFX_HAVE_VULKAN

extern int lagfx_a64_test_img_fail_stage;
extern int lagfx_a64_test_fmt53_view_fail;
extern int lagfx_a64_tile_test_scan_classes(const uint8_t *spv, size_t n, uint8_t *cls, uint32_t cap);

static lagfx_protocol_t *new_proto(void) {
    g_surf[0] = (surf_t){ MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 };
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_mapped(REF_SRC2, 0x600, MAP_DST1, 53, 1, 64, 16);   /* a Metal-53 description over a BGRA8 surface */
    return p;
}
static int numclass(lagfx_a64_obj_t *o, VkImageView v) { return lagfx_a64_res_view_numclass(o, v); }
static uint64_t refused_total(const __typeof__(((lagfx_protocol_t *)0)->diag2.exec.cmp) *C) { uint64_t s = 0; for (int w = 1; w < LAGFX_F53_WHY_COUNT; w++) s += C->f53_auto_refuse[w]; return s; }

/* mode: NULL = unset, else the value of LAGFX_FMT53_UINTVIEW; inject: 0 none, 1 first vkCreateImage fails (no mutable image), 2 the fmt 53 vkCreateImageView fails once */
static int run_mode(const char *mode, int inject) {
    int rcode = 0;
    if (mode) setenv("LAGFX_FMT53_UINTVIEW", mode, 1); else unsetenv("LAGFX_FMT53_UINTVIEW");
    const bool au = mode && !strcmp(mode, "auto"), fo = mode && !strcmp(mode, "1");
    lagfx_protocol_t *p = new_proto();
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    const uint64_t m0 = lagfx_vk_validation_msg_count;
    if (inject == 1) lagfx_a64_test_img_fail_stage = 1;
    uint32_t res[2] = { REF_SRC2, 1 };
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, 1, (const uint8_t *)res, 1);
    assert(x);
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, REF_SRC2);
    lagfx_a64_test_img_fail_stage = 0;
    CHECK(o && lagfx_a64_res_is_f53_mapped(o, NULL, NULL, NULL), "[%s/%d] no fmt 53 mapped object", mode ? mode : "unset", inject);
    if (!o) { pfree(p); return 1; }
    uint32_t f = 0;
    VkImageView ref_for = lagfx_a64_res_sample_view_for(x, o, false, false, false, &f);   /* what the class-less path gives in this mode */
    if (inject == 2) lagfx_a64_test_fmt53_view_fail = 1;
    VkImageView v1 = lagfx_a64_res_sample_view_for_class(x, o, false, false, false, 1, &f, LAGFX_F53_SITE_DRAW);
    lagfx_a64_test_fmt53_view_fail = 0;
    VkImageView v0 = lagfx_a64_res_sample_view_for_class(x, o, false, false, false, 0, &f, LAGFX_F53_SITE_COMPUTE);
    VkImageView v2 = lagfx_a64_res_sample_view_for_class(x, o, false, false, false, 2, &f, LAGFX_F53_SITE_COMPUTE);
    VkImageView vu = lagfx_a64_res_sample_view_for_class(x, o, false, false, false, LAGFX_A64_CLS_UNKNOWN, &f, LAGFX_F53_SITE_TILE);
    VkImageView vb1 = lagfx_a64_res_sample_view_for_class(x, o, false, false, true, 1, &f, LAGFX_F53_SITE_COMPUTE);   /* uint + unnormalized-coordinate sampler */
    VkImageView vb0 = lagfx_a64_res_sample_view_for_class(x, o, false, false, true, 0, &f, LAGFX_F53_SITE_COMPUTE);   /* float + unnormalized-coordinate sampler */
    VkImageView vt1 = lagfx_a64_res_sample_view_cls(x, o, 1, LAGFX_F53_SITE_TILE), vt0 = lagfx_a64_res_sample_view_cls(x, o, 0, LAGFX_F53_SITE_TILE);
    printf("  mode %-5s inject %d: uint=%p float=%p sint=%p unknown=%p unnorm_uint=%p unnorm_float=%p tile_uint=%p tile_float=%p | auto uint %llu float %llu refused %llu [sint %llu unk %llu unnorm %llu m16off %llu viewfail %llu] by_site c/d/t %llu/%llu/%llu\n",
           mode ? mode : "unset", inject, (void *)v1, (void *)v0, (void *)v2, (void *)vu, (void *)vb1, (void *)vb0, (void *)vt1, (void *)vt0, (unsigned long long)C->f53_auto_uint, (unsigned long long)C->f53_auto_float, (unsigned long long)refused_total(C),
           (unsigned long long)C->f53_auto_refuse[1], (unsigned long long)C->f53_auto_refuse[2], (unsigned long long)C->f53_auto_refuse[3], (unsigned long long)C->f53_auto_refuse[4], (unsigned long long)C->f53_auto_refuse[5],
           (unsigned long long)C->f53_auto_site[0], (unsigned long long)C->f53_auto_site[1], (unsigned long long)C->f53_auto_site[2]);
    if (!au) {   /* off / forced: the class is ignored; every answer is the class-less one, no auto counter moves (the pre-existing behaviour) */
        CHECK(v1 == ref_for && v0 == ref_for && v2 == ref_for && vu == ref_for && vt1 == vt0, "[%s] a class changed the answer of a non-auto mode", mode ? mode : "unset");
        CHECK(C->f53_auto_uint == 0 && C->f53_auto_float == 0 && refused_total(C) == 0, "[%s] auto counters moved", mode ? mode : "unset");
        if (fo) CHECK(ref_for && numclass(o, ref_for) == 1, "=1: the class-less view is not the R32_UINT view");
        if (!mode) CHECK(ref_for && numclass(o, ref_for) == 0, "unset: not the BGRA8 view");
    } else if (inject == 0) {
        CHECK(v1 && numclass(o, v1) == 1, "auto uint: not the R32_UINT view");
        CHECK(v0 && numclass(o, v0) == 0 && v0 != v1, "auto float: not the BGRA8 view (or the same view as uint)");
        CHECK(vb0 == v0 || (vb0 && numclass(o, vb0) == 0), "auto float with an unnormalized sampler: not a BGRA8 view");
        CHECK(!v2 && !vu && !vb1, "auto: sint / unknown / unnormalized uint must be refused (%p %p %p)", (void *)v2, (void *)vu, (void *)vb1);
        CHECK(vt1 == v1 && vt0 == v0, "tile wrapper answers differ from the unified function");
        CHECK(C->f53_auto_uint == 2 && C->f53_auto_float == 3, "auto decided uint %llu (want 2) float %llu (want 3)", (unsigned long long)C->f53_auto_uint, (unsigned long long)C->f53_auto_float);
        CHECK(C->f53_auto_refuse[LAGFX_F53_SINT] == 1 && C->f53_auto_refuse[LAGFX_F53_CLASS_UNKNOWN] == 1 && C->f53_auto_refuse[LAGFX_F53_UNNORM_UINT] == 1 && C->f53_auto_refuse[LAGFX_F53_M16_OFF] == 0 && C->f53_auto_refuse[LAGFX_F53_VIEW_FAILED] == 0, "refusal reasons wrong");
        CHECK(C->f53_auto_site[0] == 2 && C->f53_auto_site[1] == 0 && C->f53_auto_site[2] == 1, "refusals by site wrong (%llu %llu %llu)", (unsigned long long)C->f53_auto_site[0], (unsigned long long)C->f53_auto_site[1], (unsigned long long)C->f53_auto_site[2]);
        CHECK(C->f53_views == 1 && C->f53_view_fail == 0 && C->f53_refused == 0, "views made %llu (want exactly 1 R32_UINT view for the surface)", (unsigned long long)C->f53_views);
    } else if (inject == 1) {   /* no mutable-format image: the integer view cannot exist -> refused as m16_off, the float view still works, never the other way round */
        CHECK(!v1 && !vt1 && !vb1 && C->f53_auto_refuse[LAGFX_F53_M16_OFF] == 2 && v0 && numclass(o, v0) == 0 && vt0 == v0, "auto without a mutable image: uint must be refused as m16_off, float served (m16off %llu)", (unsigned long long)C->f53_auto_refuse[LAGFX_F53_M16_OFF]);
        CHECK(C->f53_views == 0, "a view was made without a mutable image");
    } else {   /* the R32_UINT view creation fails once: that binding is refused (view_create_failed), nothing substituted; a later request may succeed */
        CHECK(!v1 && C->f53_auto_refuse[LAGFX_F53_VIEW_FAILED] == 1 && C->f53_view_fail == 1, "auto view creation failure: v1 %p refused[viewfail] %llu f53_view_fail %llu", (void *)v1, (unsigned long long)C->f53_auto_refuse[LAGFX_F53_VIEW_FAILED], (unsigned long long)C->f53_view_fail);
        CHECK(v0 && numclass(o, v0) == 0, "float must not be affected by the failed integer view");
        CHECK(vt1 && numclass(o, vt1) == 1, "the retry after a failed creation must make the view");
    }
    lagfx_a64_status_t st = lagfx_a64_res_end(x);
    while (st == LAGFX_A64_PENDING) st = lagfx_a64_res_poll(p, 100);
    CHECK(st == LAGFX_A64_DONE, "exec did not finish");
    CHECK(lagfx_vk_validation_msg_count == m0, "[%s/%d] %llu validation messages", mode ? mode : "unset", inject, (unsigned long long)(lagfx_vk_validation_msg_count - m0));
    if (au && inject == 0) lagfx_diag_stats(p, 1000000000ull, true);   /* the end-of-run summary line "g7-gpu-fmt53-auto: ... fmt53 refused=N" (read it in the log) */
    pfree(p);
    return rcode;
}

/* a hand-built compute module with four sampled images: float, uint, sint and one whose Sampled Type is not a number type (void) */
static void sw(uint32_t **q, uint32_t w) { *(*q)++ = w; }
static size_t build_spv(uint32_t *buf) {
    uint32_t *q = buf;
    sw(&q, 0x07230203u); sw(&q, 0x00010000u); sw(&q, 0); sw(&q, 40); sw(&q, 0);
    sw(&q, 2u << 16 | 17u); sw(&q, 1);                                   /* OpCapability Shader */
    sw(&q, 3u << 16 | 14u); sw(&q, 0); sw(&q, 1);                        /* OpMemoryModel Logical GLSL450 */
    sw(&q, 5u << 16 | 15u); sw(&q, 5); sw(&q, 30); sw(&q, 0x6e69616du); sw(&q, 0);   /* OpEntryPoint GLCompute %30 "main" */
    for (uint32_t b = 0; b < 4; b++) { sw(&q, 4u << 16 | 71u); sw(&q, 20 + b); sw(&q, 34); sw(&q, 0); sw(&q, 4u << 16 | 71u); sw(&q, 20 + b); sw(&q, 33); sw(&q, b); }
    sw(&q, 2u << 16 | 19u); sw(&q, 1);                                   /* %1 void */
    sw(&q, 3u << 16 | 22u); sw(&q, 2); sw(&q, 32);                       /* %2 float */
    sw(&q, 4u << 16 | 21u); sw(&q, 3); sw(&q, 32); sw(&q, 0);            /* %3 uint */
    sw(&q, 4u << 16 | 21u); sw(&q, 4); sw(&q, 32); sw(&q, 1);            /* %4 int */
    const uint32_t st[4] = { 2, 3, 4, 1 };
    for (uint32_t b = 0; b < 4; b++) {
        sw(&q, 9u << 16 | 25u); sw(&q, 10 + b); sw(&q, st[b]); sw(&q, 1); sw(&q, 0); sw(&q, 0); sw(&q, 0); sw(&q, 1); sw(&q, 0);   /* OpTypeImage 2D sampled */
        sw(&q, 4u << 16 | 32u); sw(&q, 14 + b); sw(&q, 0); sw(&q, 10 + b);   /* OpTypePointer UniformConstant */
        sw(&q, 4u << 16 | 59u); sw(&q, 14 + b); sw(&q, 20 + b); sw(&q, 0);   /* OpVariable */
    }
    return (size_t)(q - buf) * 4u;
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE); g_422f_alloc_x2 = 1;
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1); setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    unsetenv("LAGFX_422F_MATRIX"); unsetenv("LAGFX_422F_RANGE"); unsetenv("LAGFX_422F_CHROMA"); unsetenv("LAGFX_422F_LAYOUT"); unsetenv("LAGFX_422F_CBCR_OFFSET"); unsetenv("LAGFX_FMT53_RAWHALF");
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    int rcode = 0;
    rcode |= run_mode("auto", 0); rcode |= run_mode("auto", 1); rcode |= run_mode("auto", 2);
    rcode |= run_mode("1", 0); rcode |= run_mode("0", 0); rcode |= run_mode(NULL, 0);
    {   /* the tile scan's class extraction */
        uint32_t w[256]; size_t n = build_spv(w); uint8_t cls[8] = {0};
        const int k = lagfx_a64_tile_test_scan_classes((const uint8_t *)w, n, cls, 8);
        CHECK(k == 4 && cls[0] == 0 && cls[1] == 1 && cls[2] == 2 && cls[3] == LAGFX_A64_CLS_UNKNOWN, "tile scan classes: n %d [%u %u %u %u] (want 4: float 0, uint 1, sint 2, unknown %u)", k, cls[0], cls[1], cls[2], cls[3], LAGFX_A64_CLS_UNKNOWN);
        printf("  tile scan: %d sampled images, classes float=%u uint=%u sint=%u void-sampled=%u\n", k, cls[0], cls[1], cls[2], cls[3]);
    }
    {   /* a REAL float kernel (VTMTS stage 2, texture2d<float>) over a fmt 53 surface: auto == unset == the fmt 80 result; 0 validation messages (run_point asserts it) */
        size_t ln = 0; uint8_t *lib = slurp("real_vtmts_compute_s23.metallib", &ln);
        if (!lib) { puts("SKIP: fixture real_vtmts_compute_s23.metallib missing"); return rcode ? 1 : 77; }
        setenv("LAGFX_422F_RGB541", "raw", 1);
        static const unsigned P[][3] = { {0,128,128}, {76,85,255}, {200,60,170} };
        for (unsigned i = 0; i < 3; i++) {
            px_t a1, a2, b1, b2, c1, c2, d1, d2; memset(&a1, 0, sizeof a1); a2 = b1 = b2 = c1 = c2 = d1 = d2 = a1;
            g_s2fmt = 53; unsetenv("LAGFX_FMT53_UINTVIEW"); rcode |= run_point(lib, ln, P[i][0], P[i][1], P[i][2], 1, &a1, &a2); const unsigned long long da = g_s2_dispatches, ka = g_s2_skip;
            setenv("LAGFX_FMT53_UINTVIEW", "auto", 1); rcode |= run_point(lib, ln, P[i][0], P[i][1], P[i][2], 1, &b1, &b2); const unsigned long long db = g_s2_dispatches, kb = g_s2_skip;
            g_s2fmt = 80; unsetenv("LAGFX_FMT53_UINTVIEW"); rcode |= run_point(lib, ln, P[i][0], P[i][1], P[i][2], 1, &c1, &c2);
            printf("  float kernel (Y %u Cb %u Cr %u): unset dispatches %llu skip %llu out (%d,%d,%d) | auto dispatches %llu skip %llu out (%d,%d,%d) | fmt80 out (%d,%d,%d)\n", P[i][0], P[i][1], P[i][2], da, ka, a2.rgb[0], a2.rgb[1], a2.rgb[2], db, kb, b2.rgb[0], b2.rgb[1], b2.rgb[2], c2.rgb[0], c2.rgb[1], c2.rgb[2]);
            CHECK(db == 2 && kb == 0 && da == db && !memcmp(a2.rgb, b2.rgb, sizeof a2.rgb) && a2.written == b2.written, "float kernel under auto differs from unset (dispatches %llu/%llu skip %llu/%llu)", da, db, ka, kb);
            CHECK(!memcmp(b2.rgb, c2.rgb, sizeof b2.rgb), "float kernel under auto differs from the fmt 80 reference");
        }
        g_s2fmt = 80; free(lib);
    }
    if (!rcode) puts("PASS: LAGFX_FMT53_UINTVIEW=auto selects the view by shader class (uint -> R32_UINT, float -> BGRA8), refuses sint / unknown / unnormalized-uint / no-mutable-image / view-failure per reason, =1/=0/unset unchanged, 0 validation messages");
    return rcode;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
