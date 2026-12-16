/* The S26 fmt 53 consumer: the REAL integer VTMTS kernel (lib c77834ba..., texture2d<uint, read> -> texture2d<uint, write>, fixture real_vtmts_intread_s26.metallib) run on lavapipe with
 * validation, source = a mapped BGRA8 surface described as Metal 53 (R32Uint), destination = Metal 123 over a second BGRA8 surface.
 * Phase A (LAGFX_FMT53_UINTVIEW unset): the source is bound with its ordinary BGRA8 UNORM view while the module's image type is unsigned integer -> the validation layer is EXPECTED to complain (informational count,
 *   not asserted: it is the control showing why the view matters; a driver without the layer prints 0).
 * Phase B (LAGFX_FMT53_UINTVIEW=1): the source gets an R32_UINT view -> the dispatch runs (dispatches 1, nothing skipped) with NO validation message, and exactly one R32_UINT view is made.
 * The kernel's parameter buffers are zero filled (the real layout of VTMTSScaleAndOffset is not modelled), so the PIXELS written are NOT asserted: this test shows type/view compatibility and execution only.
 * Host test, lavapipe, no Apple GPU. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define E2E_NO_MAIN 1
#include "arm64-compute-vtmts-541-e2e-unit.c"
#ifdef LAGFX_HAVE_VULKAN

extern void (*lagfx_vk_validation_hook)(const char *msg);
static char g_firstmsg[1200];
static int g_saw_07753;
static void vhook(const char *m) { if (!g_firstmsg[0]) snprintf(g_firstmsg, sizeof g_firstmsg, "%s", m); if (strstr(m, "VUID-vkCmdDispatch-format-07753")) g_saw_07753++; }

extern int lagfx_a64_test_img_fail_stage;
extern int lagfx_a64_test_fmt53_view_fail;
static int run_phase(const uint8_t *lib, size_t ln, int uintview, uint64_t *msgs, unsigned long long *views, int refuse) {   /* refuse: 0 normal, 1 first vkCreateImage fails, 2 the fmt 53 vkCreateImageView fails */
    int rcode = 0;
    if (uintview) setenv("LAGFX_FMT53_UINTVIEW", "1", 1); else unsetenv("LAGFX_FMT53_UINTVIEW");
    g_surf[0] = (surf_t){ MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 };   /* source surface (BGRA8 64x16), read as Metal 53 */
    g_s3 = (surf_t){ MAP_DST2, 64, 16, 320, 40, 64, 65, 1, 0 };         /* destination surface */
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_mapped(REF_SRC2, 0x600, MAP_DST1, 53, 1, 64, 16);      /* the source: R32Uint description over the BGRA8 surface */
    put_mapped(REF_DSTV2, 0x680, MAP_DST2, 123, 2, 16, 16);    /* the destination: RGBA32Uint view (4 pixels per texel) */
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
      va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
    { uint8_t *src = g_mem + ((uint64_t)g_surf[0].pg_pfn0 << 14) + g_surf[0].first;   /* a distinct 32-bit word per texel */
      for (uint32_t y = 0; y < 16; y++) for (uint32_t x = 0; x < 64; x++) { uint8_t *t = src + (size_t)y * g_surf[0].row + 4u * x; t[0] = (uint8_t)(x * 3 + 1); t[1] = (uint8_t)(y * 5 + 2); t[2] = (uint8_t)(x + y); t[3] = 0xFF; } }
    dst_init(&g_s3);
    uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);
    g_firstmsg[0] = 0; g_saw_07753 = 0; lagfx_vk_validation_hook = vhook;
    const uint64_t v0 = lagfx_vk_validation_msg_count;
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    if (refuse == 1) lagfx_a64_test_img_fail_stage = 1;
    if (refuse == 2) lagfx_a64_test_fmt53_view_fail = 1;   /* one-shot: the first vkCreateImage (the mutable-format source mirror) fails -> plain image, no R32_UINT view possible */
    stage_exec(p, REF_SRC2, REF_DSTV2, 1);
    lagfx_a64_test_img_fail_stage = 0; lagfx_a64_test_fmt53_view_fail = 0;
    *msgs = lagfx_vk_validation_msg_count - v0;
    if (!uintview) {   /* the control MUST report the integer-shader / UNORM-view mismatch whenever the validation layer is on (LAGFX_VK_VALIDATION=1, as meson sets it); any message counts, not only the first */
        const char *ve = getenv("LAGFX_VK_VALIDATION");
        if (ve && ve[0] == '1') CHECK(g_saw_07753 >= 1, "phase A: validation is on but VUID-vkCmdDispatch-format-07753 was not reported (messages %llu, first: %.300s) -- layer missing, or the control no longer binds a UNORM view", (unsigned long long)*msgs, g_firstmsg);
        if (g_saw_07753) printf("  control message (VUID-vkCmdDispatch-format-07753 x%d): %.240s ...\n", g_saw_07753, g_firstmsg);
    } *views = C->f53_views;
    printf("  phase %s: dispatches %llu skip_tex %llu, R32_UINT/half views made %llu, validation messages %llu\n", uintview ? "B (UINTVIEW=1)" : "A (control, UINTVIEW unset)",
           (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex, *views, (unsigned long long)*msgs);
    if (!refuse) CHECK(C->dispatches == 1 && C->skip_tex == 0, "phase %c: the integer consumer did not run (dispatches %llu skip_tex %llu)", uintview ? 'B' : 'A', (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex);
    else {   /* the view could not be made: the binding is REFUSED (no dispatch, skip counted), never bound through the BGRA8 UNORM view (no VUID-vkCmdDispatch-format-07753) */
        CHECK(C->dispatches == 0 && C->skip_tex == 1 && *msgs == 0 && C->f53_refused >= 1, "phase C/D: expected a refused dispatch without validation messages (dispatches %llu skip_tex %llu msgs %llu)", (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex, (unsigned long long)*msgs);
        if (refuse == 2) CHECK(C->f53_view_fail == 1, "phase D: vkCreateImageView failure not counted (%llu)", (unsigned long long)C->f53_view_fail);
        printf("  phase %c (UINTVIEW=1, %s): dispatch refused (skip_tex %llu, bindings_refused %llu, view_create_failed %llu), no BGRA8 fallback\n", refuse == 1 ? 'C' : 'D', refuse == 1 ? "vkCreateImage failed: no mutable image" : "vkCreateImageView(R32_UINT) failed", (unsigned long long)C->skip_tex, (unsigned long long)C->f53_refused, (unsigned long long)C->f53_view_fail);
    }
    pfree(p);
    return rcode;
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE); g_422f_alloc_x2 = 1;
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1); setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    unsetenv("LAGFX_FMT53_RAWHALF");
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t ln = 0; uint8_t *lib = slurp("real_vtmts_intread_s26.metallib", &ln);
    if (!lib) { puts("SKIP: fixture real_vtmts_intread_s26.metallib missing"); return 77; }
    uint64_t ma = 0, mb = 0; unsigned long long va = 0, vb = 0;
    int rcode = run_phase(lib, ln, 0, &ma, &va, 0);
    rcode |= run_phase(lib, ln, 1, &mb, &vb, 0);
    uint64_t mc = 0; unsigned long long vc = 0;
    rcode |= run_phase(lib, ln, 1, &mc, &vc, 1);
    rcode |= run_phase(lib, ln, 1, &mc, &vc, 2);
    CHECK(va == 0, "phase A made %llu fmt-53 views with the switch off", va);
    CHECK(vb == 1, "phase B made %llu R32_UINT views (want exactly 1)", vb);
    CHECK(mb == 0, "phase B: %llu validation messages with the R32_UINT view", (unsigned long long)mb);
    free(lib);
    if (!rcode) printf("PASS: integer VTMTS consumer runs with an R32_UINT view of a Metal-53 BGRA8 surface, 0 validation messages (control without the view: %llu messages)\n", (unsigned long long)ma);
    return rcode;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
