/* Compute kernel cache vs guest ref reuse (S26 20261217-025725-013: the same object ref was a pipeline, a texture and a pipeline again; 204 dispatches all ran the YCbCr kernel,
 * none the integer kernel). The cache is keyed by (task, ref) and validated by a dependency stamp (pipeline entry, descriptor, function-ref entries + payloads, library bytes,
 * root page, object table address). Every stage ASSERTS the library / SPIR-V hash of the selected kernel, the dispatch counters and, for YCbCr, the output pixels:
 *   A  YCbCr library, 541 source                      -> dispatch ran, library = YCbCr
 *   B  function ref rewritten to the integer library  -> re-resolved, library + SPIR-V differ, integer dispatch ran (fmt 53 source, LAGFX_FMT53_UINTVIEW=1)
 *   C  pipeline entry rewritten (new descriptor)      -> re-resolved, still integer
 *   D  back to YCbCr                                   -> re-resolved, SPIR-V == A, output pixels == A
 *   E  nothing changed                                 -> NOT re-resolved (cache hit), dispatch ran
 *   G  same address, same size, ONE library byte differs -> re-resolved (library hash differs)
 *   F  the function object becomes unusable            -> dispatch refused, the old kernel is NOT used, the failure is counted
 *   H  40 alternations on the same ref                  -> each re-resolved and dispatched, no slot exhaustion (kc_full == 0), replaced pipelines parked, no validation message
 *   I  task drop (0x20)                                 -> the task's kernels are invalidated
 * A defect makes this test FAIL by default. Host test, lavapipe, no Apple GPU. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define E2E_NO_MAIN 1
#include "arm64-compute-vtmts-541-e2e-unit.c"
#ifdef LAGFX_HAVE_VULKAN
static unsigned g_calls; static uint64_t g_lib[256], g_spv[256]; static bool g_ok[256];
static bool counting_resolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx; bool ok = lagfx_a64_cmp_resolve_default(NULL, p, task, ref, out);
    if (g_calls < 256) g_lib[g_calls] = ok ? out->lib_hash : 0, g_spv[g_calls] = ok ? out->spv_hash : 0, g_ok[g_calls] = ok;
    g_calls++; return ok;
}
static int g_fail;
#define ASSERT(c, ...) do { if (!(c)) { g_fail++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
#define U(x) ((unsigned long long)(x))
int main(void) {
    g_mem = calloc(1, MEM_SIZE); g_422f_alloc_x2 = 1;
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1); setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    setenv("LAGFX_422F_RGB541", "1", 1); setenv("LAGFX_FMT53_UINTVIEW", "1", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t la = 0, lb = 0; uint8_t *ycbcr = slurp("real_vtmts_compute_s23.metallib", &la), *intk = slurp("real_vtmts_intread_s26.metallib", &lb);
    if (!ycbcr || !intk) { puts("SKIP: fixtures missing"); return 77; }
    uint8_t *ycbcr2 = malloc(la); memcpy(ycbcr2, ycbcr, la); ycbcr2[136] ^= 0x01;   /* inside the library's tag area: same size, same address, different bytes */
    g_surf[0] = (surf_t){ MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 }; g_surf[1] = (surf_t){ MAP_SRC541, 16, 16, 16, 0, 62, 63, 1, 0x34323266u }; g_s3 = (surf_t){ MAP_DST2, 64, 16, 320, 40, 64, 65, 1, 0 };
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE); def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, ycbcr, la); put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_mapped(REF_SRC, 0x000, MAP_SRC541, 541, 1, 16, 16); put_mapped(REF_DSTV, 0x100, MAP_DST1, 123, 2, 16, 16);
    put_mapped(REF_SRC2, 0x600, MAP_DST1, 53, 1, 64, 16); put_mapped(REF_DSTV2, 0x680, MAP_DST2, 123, 2, 16, 16);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1); put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
      va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
    { uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
      w32(b0 + 0, 16); w32(b0 + 4, 16); wf(b0 + 32 + 0, 1.0f / 16.0f); wf(b0 + 32 + 12, 1.0f / 16.0f); wf(b0 + 32 + 16, 0.5f / 16.0f); wf(b0 + 32 + 20, 0.5f / 16.0f);
      wf(b1 + 24, g_ext_x1); wf(b1 + 28, g_ext_y1);
      va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3); }
    fill_422f(76, 85, 255); dst_init(&g_surf[0]); dst_init(&g_s3);
    lagfx_a64_exec_set_compute_resolver(p, counting_resolver, NULL);
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    const uint64_t v0 = lagfx_vk_validation_msg_count;
    px_t pa, pd; uint64_t lib_y, lib_i, spv_y, spv_i, d0;
    /* A */
    d0 = C->dispatches; stage_exec(p, REF_SRC, REF_DSTV, 1);
    ASSERT(C->dispatches == d0 + 1 && g_calls == 1 && g_ok[0], "A: dispatches +%llu calls %u", U(C->dispatches - d0), g_calls);
    lib_y = g_lib[0], spv_y = g_spv[0]; pa = read_view(&g_surf[0]);
    ASSERT(pa.written > 0, "A: the YCbCr output was not written");
    /* B */
    put_function(REF_FN, 0x300, VPN_LIB, intk, lb);
    d0 = C->dispatches; stage_exec(p, REF_SRC2, REF_DSTV2, 1);
    ASSERT(g_calls == 2 && g_ok[1], "B: kernel not re-resolved (calls %u)", g_calls);
    lib_i = g_lib[1], spv_i = g_spv[1];
    ASSERT(lib_i != 0 && lib_i != lib_y && spv_i != spv_y, "B: library/SPIR-V did not change (lib %016llx->%016llx spv %016llx->%016llx)", U(lib_y), U(lib_i), U(spv_y), U(spv_i));
    ASSERT(C->dispatches == d0 + 1, "B: the integer dispatch did not run (dispatches +%llu skip_tex %llu)", U(C->dispatches - d0), U(C->skip_tex));
    /* C */
    put_tile_pipeline(REF_PIPE, 0x440, REF_FN);
    d0 = C->dispatches; stage_exec(p, REF_SRC2, REF_DSTV2, 1);
    ASSERT(g_calls == 3 && g_lib[2] == lib_i && g_spv[2] == spv_i && C->dispatches == d0 + 1, "C: calls %u lib %016llx (want %016llx) dispatches +%llu", g_calls, U(g_lib[2]), U(lib_i), U(C->dispatches - d0));
    /* D */
    put_function(REF_FN, 0x300, VPN_LIB, ycbcr, la); fill_422f(76, 85, 255); dst_init(&g_surf[0]);
    d0 = C->dispatches; stage_exec(p, REF_SRC, REF_DSTV, 1);
    ASSERT(g_calls == 4 && g_lib[3] == lib_y && g_spv[3] == spv_y && C->dispatches == d0 + 1, "D: calls %u lib %016llx (want %016llx) spv %016llx (want %016llx) dispatches +%llu", g_calls, U(g_lib[3]), U(lib_y), U(g_spv[3]), U(spv_y), U(C->dispatches - d0));
    pd = read_view(&g_surf[0]);
    ASSERT(pd.written == pa.written && pd.rgb[0] == pa.rgb[0] && pd.rgb[1] == pa.rgb[1] && pd.rgb[2] == pa.rgb[2], "D: output differs from A (%d,%d,%d vs %d,%d,%d)", pd.rgb[0], pd.rgb[1], pd.rgb[2], pa.rgb[0], pa.rgb[1], pa.rgb[2]);
    /* E */
    d0 = C->dispatches; stage_exec(p, REF_SRC, REF_DSTV, 1);
    ASSERT(g_calls == 4 && C->dispatches == d0 + 1, "E: an unchanged object was re-resolved or not dispatched (calls %u)", g_calls);
    /* G */
    put_function(REF_FN, 0x300, VPN_LIB, ycbcr2, la);
    d0 = C->dispatches; stage_exec(p, REF_SRC, REF_DSTV, 1);
    ASSERT(g_calls == 5 && g_ok[4] && g_lib[4] != lib_y && C->dispatches == d0 + 1, "G: one library byte changed (same address and size): calls %u lib %016llx vs %016llx dispatches +%llu", g_calls, U(g_lib[4]), U(lib_y), U(C->dispatches - d0));
    /* F */
    entry(REF_FN, 0, 0, 0);
    d0 = C->dispatches; const uint64_t rf0 = C->kc_reresolve_failed; stage_exec(p, REF_SRC, REF_DSTV, 1);
    ASSERT(C->dispatches == d0, "F: the dispatch RAN although the function object no longer resolves (the old kernel was used)");
    ASSERT(C->kc_reresolve_failed > rf0, "F: the failed re-resolution was not counted");
    /* H */
    const uint64_t ret0 = C->kc_retired_pipes; unsigned ok_h = 0;
    for (int i = 0; i < 40; i++) {
        const bool y = !(i & 1);
        put_function(REF_FN, 0x300, VPN_LIB, y ? ycbcr : intk, y ? la : lb);
        const unsigned c0 = g_calls; d0 = C->dispatches;
        if (y) { fill_422f(76, 85, 255); stage_exec(p, REF_SRC, REF_DSTV, 1); } else stage_exec(p, REF_SRC2, REF_DSTV2, 1);
        if (g_calls == c0 + 1 && C->dispatches == d0 + 1) ok_h++;
    }
    ASSERT(ok_h == 40, "H: only %u of 40 alternations were re-resolved and dispatched", ok_h);
    ASSERT(C->kc_full == 0, "H: the cache ran full (%llu)", U(C->kc_full));
    ASSERT(C->kc_retired_pipes > ret0, "H: the replaced kernels' pipelines were not parked");
    /* I */
    const uint64_t td = C->kc_task_dropped;
    lagfx_a64_exec_drop_task(p, 1);
    ASSERT(C->kc_task_dropped > td, "I: the task drop did not invalidate a kernel");
    ASSERT(lagfx_vk_validation_msg_count == v0, "validation messages: %llu", U(lagfx_vk_validation_msg_count - v0));
    printf("resolves %u; stale %llu unverifiable %llu reresolved %llu failed %llu retired %llu dropped %llu full %llu; lib YCbCr %016llx integer %016llx\n", g_calls,
           U(C->kc_stale), U(C->kc_unverifiable), U(C->kc_reresolved), U(C->kc_reresolve_failed), U(C->kc_retired_pipes), U(C->kc_task_dropped), U(C->kc_full), U(lib_y), U(lib_i));
    printf("%s\n", g_fail ? "FAILED" : "kernel cache follows ref reuse");
    free(ycbcr); free(ycbcr2); free(intk);
    return g_fail ? 1 : 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
