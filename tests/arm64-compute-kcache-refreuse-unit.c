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
#include "dispatchers/channel_0_dispatcher.h"
#ifdef LAGFX_HAVE_VULKAN
static unsigned g_calls; static uint64_t g_lib[256], g_spv[256]; static bool g_ok[256];
static void (*g_hook)(unsigned call);   /* GPU-009: called from INSIDE a dispatch's kernel lookup (an exec is recording), with the index of the resolve about to run */
static bool counting_resolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx; if (g_hook) g_hook(g_calls); bool ok = lagfx_a64_cmp_resolve_default(NULL, p, task, ref, out);
    if (g_calls < 256) g_lib[g_calls] = ok ? out->lib_hash : 0, g_spv[g_calls] = ok ? out->spv_hash : 0, g_ok[g_calls] = ok;
    g_calls++; return ok;
}
static int g_fail;
typedef struct { lagfx_protocol_t *p; unsigned mut, probe; bool busy_seen; uint32_t pend_a, pend_b; uint64_t dest_a, dest_b; const uint8_t *k2; size_t k2len; } n1_t;   /* GPU-009 stage N1 */
static n1_t g_n1;
#define ASSERT(c, ...) do { if (!(c)) { g_fail++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
#define U(x) ((unsigned long long)(x))
static uint32_t g_pipe = REF_PIPE;   /* the pipeline ref the next stage dispatches */
static void stage_pipe(lagfx_protocol_t *p, uint32_t pipe, uint32_t src, uint32_t dst) {
    seg_begin(); seg_pipe(pipe);
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t r[8 + 48]; w32(r, 0); w32(r + 4, 4); const uint32_t refs[4] = { REF_B0, REF_B1, REF_B2, REF_B3 }; for (int i = 0; i < 4; i++) w32(r + 8 + 12 * i, refs[i]), w64(r + 12 + 12 * i, 0); rec(203, r, sizeof r); }
    { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SAMP); rec(204, r, 12); }
    seg_tex2(src, dst); seg_dispatch(1, 1, 32, 32);
    const uint32_t res[6][2] = { { src, 1 }, { dst, 1 | 2 | 4 }, { REF_B0, 1 }, { REF_B1, 1 }, { REF_B2, 1 }, { REF_B3, 1 } };
    exec_compute(p, 1, res, 6);
}
/* parameters of the two kernels (they read the same buffers with different meaning) */
static void params_ycbcr(void) {
    uint8_t b0[512] = {0}, b1[64] = {0};
    w32(b0 + 0, 16); w32(b0 + 4, 16); wf(b0 + 32 + 0, 1.0f / 16.0f); wf(b0 + 32 + 12, 1.0f / 16.0f); wf(b0 + 32 + 16, 0.5f / 16.0f); wf(b0 + 32 + 20, 0.5f / 16.0f); wf(b1 + 24, g_ext_x1); wf(b1 + 28, g_ext_y1);
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1);
}
/* integer kernel: the arithmetic model of tests/arm64-compute-intread-uintview-unit.c (case "identity+offset+extent"; our translated kernel's arithmetic, not an Apple reference) */
static uint32_t src_word(uint32_t x, uint32_t y) { return (x < 64u && y < 16u) ? ((3u * x + 1u) & 255u) | (((5u * y + 2u) & 255u) << 8) | (((x + y) & 255u) << 16) | 0xFF000000u : 0u; }
static void params_int(void) {
    uint8_t b0[512] = {0}, b1[64] = {0}; const float m[6] = { 1, 0, 0, 1, 3, 1 }, ext[4] = { 2, 2, 13, 13 };
    w32(b0 + 8, 8); w32(b0 + 12, 2); for (int i = 0; i < 6; i++) wf(b0 + 32 + 4 * i, m[i]); for (int i = 0; i < 4; i++) wf(b1 + 16 + 4 * i, ext[i]);
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1);
    for (uint32_t i = 0; i < g_surf[0].npages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)g_surf[0].list_pfn << 14)))[i] = ((g_surf[0].pg_pfn0 + i) << 2) | 1u;
    uint8_t *src = g_mem + ((uint64_t)g_surf[0].pg_pfn0 << 14) + g_surf[0].first;
    for (uint32_t y = 0; y < 16; y++) for (uint32_t x = 0; x < 64; x++) { const uint32_t w = src_word(x, y); memcpy(src + (size_t)y * g_surf[0].row + 4u * x, &w, 4); }
    dst_init(&g_s3);
}
/* every word of the 16x16 RGBA32Uint destination against the model; returns the number of differing words (0 = identical), *written = words that left the 0x5A5A5A5A fill */
static unsigned int_check(unsigned *written) {
    const float m[6] = { 1, 0, 0, 1, 3, 1 }, ext[4] = { 2, 2, 13, 13 }; const uint32_t ox = 8, oy = 2;
    uint32_t exp[16][16][4]; for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) for (int q = 0; q < 4; q++) exp[y][x][q] = 0x5A5A5A5Au;
    for (int gy = 0; gy < 32; gy++) for (int gx = 0; gx < 32; gx++) {
        const float fx = (float)gx * 4.0f, fy = (float)gy * 2.0f;
        int sx = (int)(fx * m[0] + fy * m[2] + m[4]), sy = (int)(fx * m[1] + fy * m[3] + m[5]);
        for (int r = 0; r < 2; r++) {
            const int dx = (int)(ox / 4u) + gx, dy = (int)oy + 2 * gy + r, tx = (int)m[0], ty = (int)m[1];
            int x0 = sx + (r ? (int)m[2] : 0), y0 = sy + (r ? (int)m[3] : 0);
            if (dx < (int)(uint32_t)ext[0] || dx > (int)(uint32_t)ext[2] || dy < (int)(uint32_t)ext[1] || dy > (int)(uint32_t)ext[3]) continue;
            for (int q = 0; q < 4; q++) { int xx = x0 + q * tx, yy = y0 + q * ty; if (xx < 0) xx = 0; if (yy < 0) yy = 0; exp[dy][dx][q] = src_word((uint32_t)xx, (uint32_t)yy); }
        }
    }
    const uint8_t *got = g_mem + ((uint64_t)g_s3.pg_pfn0 << 14); unsigned bad = 0, w = 0;
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) for (int q = 0; q < 4; q++) { uint32_t v; memcpy(&v, got + g_s3.first + (size_t)y * g_s3.row + 16u * x + 4u * q, 4); if (v != 0x5A5A5A5Au) w++; if (v != exp[y][x][q]) bad++; }
    if (written) *written = w;
    return bad;
}
static void cmd_0x38(lagfx_protocol_t *p, uint32_t task, uint32_t root) {   /* the real handler (CmdDefineHostTask) */
    uint8_t b[16] = {0}; uint32_t slot = task << 1; memcpy(b, &slot, 4); memcpy(b + 12, &root, 4);
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h); h.opcode = 0x38; h.length = 12 + 16; h.payload = b; h.payload_size = 16;
    ASSERT(lagfx_define_host_task(p, &h), "0x38 refused");
}
static void cmd_0x20(lagfx_protocol_t *p, uint32_t arg) {   /* as channel_compute_dispatcher.c: tasks[arg >> 1] */
    uint32_t tid = arg >> 1; lagfx_task_entry_t *t = lagfx_protocol_find_task(p, tid);
    if (t && t->live) t->active_objects.count = 0;
    lagfx_a64_exec_drop_task(p, tid);
}
static void n1_hook(unsigned call) {   /* resolver hook of stage N1 (an exec is recording when it runs) */
    n1_t *h = &g_n1;
    if (call == h->mut) put_function(REF_FN, 0x300, VPN_LIB, h->k2, h->k2len);   /* B is being resolved: A's library changes under the recording */
    if (call == h->probe) {
        h->busy_seen = lagfx_a64_res_busy(h->p) && !lagfx_a64_res_is_pending(h->p);   /* recording, nothing submitted */
        lagfx_a64_exec_cmp_test(h->p, UINT32_MAX, &h->pend_a, &h->dest_a, false);
        lagfx_a64_exec_cmp_test(h->p, UINT32_MAX, &h->pend_b, &h->dest_b, true);   /* the executor's own flush, asked while the exec records */
    }
}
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
    params_int(); d0 = C->dispatches; stage_exec(p, REF_SRC2, REF_DSTV2, 1);
    { unsigned w = 0, bad = int_check(&w); ASSERT(bad == 0 && w > 0, "B: integer output differs from the model in %u of 1024 words (written %u)", bad, w); }
    ASSERT(g_calls == 2 && g_ok[1], "B: kernel not re-resolved (calls %u)", g_calls);
    lib_i = g_lib[1], spv_i = g_spv[1];
    ASSERT(lib_i != 0 && lib_i != lib_y && spv_i != spv_y, "B: library/SPIR-V did not change (lib %016llx->%016llx spv %016llx->%016llx)", U(lib_y), U(lib_i), U(spv_y), U(spv_i));
    ASSERT(C->dispatches == d0 + 1, "B: the integer dispatch did not run (dispatches +%llu skip_tex %llu)", U(C->dispatches - d0), U(C->skip_tex));
    /* C */
    put_tile_pipeline(REF_PIPE, 0x440, REF_FN);
    params_int(); d0 = C->dispatches; stage_exec(p, REF_SRC2, REF_DSTV2, 1);
    { unsigned w = 0, bad = int_check(&w); ASSERT(bad == 0 && w > 0, "C: integer output differs from the model in %u of 1024 words (written %u)", bad, w); }
    ASSERT(g_calls == 3 && g_lib[2] == lib_i && g_spv[2] == spv_i && C->dispatches == d0 + 1, "C: calls %u lib %016llx (want %016llx) dispatches +%llu", g_calls, U(g_lib[2]), U(lib_i), U(C->dispatches - d0));
    /* D */
    put_function(REF_FN, 0x300, VPN_LIB, ycbcr, la); params_ycbcr(); fill_422f(76, 85, 255); dst_init(&g_surf[0]);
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
        if (y) { params_ycbcr(); fill_422f(76, 85, 255); stage_exec(p, REF_SRC, REF_DSTV, 1); } else { params_int(); stage_exec(p, REF_SRC2, REF_DSTV2, 1); unsigned w = 0; if (int_check(&w) != 0 || !w) g_fail++; }
        if (g_calls == c0 + 1 && C->dispatches == d0 + 1) ok_h++;
    }
    ASSERT(ok_h == 40, "H: only %u of 40 alternations were re-resolved and dispatched", ok_h);
    ASSERT(C->kc_full == 0, "H: the cache ran full (%llu)", U(C->kc_full));
    ASSERT(C->kc_retired_pipes > ret0, "H: the replaced kernels' pipelines were not parked");
    { uint32_t pend = 0; uint64_t dest = 0; lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend, &dest, true);   /* nothing recorded or in flight here: the executor's own flush destroys the parked pipelines */
      ASSERT(pend == 0 && dest > 0, "H: parked pipelines not destroyed by the flush (pending %u destroyed %llu retired %llu)", pend, U(dest), U(C->kc_retired_pipes)); }
    /* I: the real 0x20 path */
    const uint64_t td = C->kc_task_dropped;
    cmd_0x20(p, 1u << 1);
    ASSERT(C->kc_task_dropped > td, "I: the task drop did not invalidate a kernel");
    /* J: the real 0x38 on an existing task. Same root: the address space is unchanged, an unchanged object stays cached. A different, unmapped root: the old kernel must NOT be reused. */
    put_function(REF_FN, 0x300, VPN_LIB, ycbcr, la); put_tile_pipeline(REF_PIPE, 0x400, REF_FN); params_ycbcr(); fill_422f(76, 85, 255); dst_init(&g_surf[0]);
    stage_exec(p, REF_SRC, REF_DSTV, 1);   /* resolves anew after the drop */
    { const unsigned c0 = g_calls; d0 = C->dispatches; cmd_0x38(p, 1, ROOT_PFN); stage_exec(p, REF_SRC, REF_DSTV, 1);
      ASSERT(g_calls == c0 && C->dispatches == d0 + 1, "J: 0x38 with the unchanged root re-resolved (calls +%u) or did not dispatch", g_calls - c0); }
    { const unsigned c0 = g_calls; d0 = C->dispatches; cmd_0x38(p, 1, ROOT_PFN + 40u); stage_exec(p, REF_SRC, REF_DSTV, 1);
      ASSERT(C->dispatches == d0, "J: after 0x38 to another root the dispatch ran (the old kernel / old address space was used)");
      (void)c0; }   /* NOTE: the other root is unmapped, so this shows "refused", not "a different valid address space selects a different kernel" (two valid address spaces are not built here) */
    cmd_0x38(p, 1, ROOT_PFN); fill_422f(76, 85, 255); dst_init(&g_surf[0]);
    { d0 = C->dispatches; stage_exec(p, REF_SRC, REF_DSTV, 1); ASSERT(C->dispatches == d0 + 1, "J: back on the original root the dispatch did not run again"); }
    /* TEST-002: the real 0x38 to a DIFFERENT, VALID address space. Both roots map every page to the same memory except the function payload page (VPN 1) and the library page (VPN_LIB):
     * root 1 holds the YCbCr library, root 2 the integer one, at the same virtual addresses and with the same (task, ref). Switching roots must select the kernel of the address space that is current,
     * in both directions, and an unchanged root afterwards must keep the cached kernel. */
    { enum { ROOT2 = 100, TOP2 = 101, LEAF2 = 102, QPAY = 103, QLIB = 104 };
      put_function(REF_FN, 0x300, VPN_LIB, intk, lb);   /* write the integer library + its function payload into root 1's pages, copy them aside, then put the YCbCr pair back */
      memcpy(g_mem + ((uint64_t)QPAY << 14), g_mem + ((uint64_t)(DATA_PFN0 + 1u) << 14), 0x4000); memcpy(g_mem + ((uint64_t)QLIB << 14), g_mem + ((uint64_t)(DATA_PFN0 + VPN_LIB) << 14), 0x4000);
      put_function(REF_FN, 0x300, VPN_LIB, ycbcr, la);
      put32((uint64_t)ROOT2 << 14, TOP2); put32(((uint64_t)ROOT2 << 14) + 4, 2); put32((uint64_t)TOP2 << 14, LEAF2);
      for (uint32_t v = 0; v < NVPN; v++) put32(((uint64_t)LEAF2 << 14) + 4u * v, v == 1u ? QPAY : v == VPN_LIB ? QLIB : DATA_PFN0 + v);
      fill_422f(76, 85, 255); dst_init(&g_surf[0]); params_ycbcr(); stage_exec(p, REF_SRC, REF_DSTV, 1);   /* root 1: the YCbCr kernel is current */
      unsigned c0 = g_calls; d0 = C->dispatches;
      cmd_0x38(p, 1, ROOT2); params_int(); stage_exec(p, REF_SRC2, REF_DSTV2, 1);
      { unsigned w = 0, bad = int_check(&w);
        ASSERT(g_calls == c0 + 1 && g_lib[c0] == lib_i && C->dispatches == d0 + 1 && bad == 0 && w > 0, "TEST-002: after 0x38 to the second valid root the integer kernel was not selected (resolves +%u lib %016llx want %016llx, dispatches +%llu, bad %u written %u)", g_calls - c0, U(g_lib[c0]), U(lib_i), U(C->dispatches - d0), bad, w); }
      d0 = C->dispatches; stage_exec(p, REF_SRC2, REF_DSTV2, 1);
      ASSERT(g_calls == c0 + 1 && C->dispatches == d0 + 1, "TEST-002: an unchanged second root re-resolved (resolves +%u)", g_calls - c0);
      cmd_0x38(p, 1, ROOT_PFN); fill_422f(76, 85, 255); dst_init(&g_surf[0]); params_ycbcr(); d0 = C->dispatches; stage_exec(p, REF_SRC, REF_DSTV, 1);
      ASSERT(g_calls == c0 + 2 && g_lib[c0 + 1] == lib_y && C->dispatches == d0 + 1, "TEST-002: after 0x38 back to root 1 the YCbCr kernel was not selected (resolves +%u lib %016llx want %016llx)", g_calls - c0, U(g_lib[c0 + 1]), U(lib_y)); }
    /* M: task drop while the parking list cannot grow: the dropped kernel must not be selectable, and a re-created task with the same id and a DIFFERENT library gets its own kernel */
    { put_function(REF_FN, 0x300, VPN_LIB, ycbcr, la); params_ycbcr(); fill_422f(76, 85, 255); dst_init(&g_surf[0]); stage_exec(p, REF_SRC, REF_DSTV, 1);
      const unsigned c0 = g_calls; lagfx_a64_exec_cmp_test(p, 1000, NULL, NULL, false); cmd_0x20(p, 1u << 1); lagfx_a64_exec_cmp_test(p, 0, NULL, NULL, false);
      put_function(REF_FN, 0x300, VPN_LIB, intk, lb); params_int(); d0 = C->dispatches; stage_exec(p, REF_SRC2, REF_DSTV2, 1);
      unsigned w = 0, bad = int_check(&w);
      ASSERT(g_calls == c0 + 1 && g_lib[c0] == lib_i && C->dispatches == d0 + 1 && bad == 0 && w > 0, "M: after a task drop with a failing parking list the old kernel was selectable (resolves +%u lib %016llx want %016llx, bad %u)", g_calls - c0, U(g_lib[c0]), U(lib_i), bad);
      uint32_t pend = 0; uint64_t dest = 0; lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend, &dest, true); ASSERT(pend == 0, "M: parked pipelines left after the flush"); }
    /* K: the parking list cannot grow: the replacement is refused, the old kernel is NOT used, and the cache keeps owning its pipelines; later it works */
    put_function(REF_FN, 0x300, VPN_LIB, ycbcr2, la);
    { const uint64_t a0 = C->kc_retire_failed; d0 = C->dispatches; lagfx_a64_exec_cmp_test(p, 1000, NULL, NULL, false);
      stage_exec(p, REF_SRC, REF_DSTV, 1);
      ASSERT(C->dispatches == d0 && C->kc_retire_failed > a0, "K: with a failing parking list the replacement was not refused (dispatches +%llu, retire_failed %llu)", U(C->dispatches - d0), U(C->kc_retire_failed - a0));
      lagfx_a64_exec_cmp_test(p, 0, NULL, NULL, false);   /* injection off */
      d0 = C->dispatches; stage_exec(p, REF_SRC, REF_DSTV, 1);
      ASSERT(C->dispatches == d0 + 1, "K: after the injection ended the replacement did not work"); }

    /* N (GPU-009): the kernel is REPLACED while earlier work is REALLY recorded / in flight. No global busy switch: the busy state below is the manager's own (m->cur while a command buffer records, m->pending while a submitted
     * exec's fence has not been seen). lagfx_a64_test_force_busy stays 0 for the whole test; every stage asserts that lagfx_a64_res_busy / lagfx_a64_res_is_pending report the state it relies on.
     *   N1 recording : ONE exec records dispatch A (old kernel, its VkPipeline is bound in the still-open command buffer), dispatch B (a pipe ref resolved for the first time: its resolver rewrites A's library bytes, same address and size),
     *                  dispatch A again (stale -> the old kernel is retired INSIDE the recording). While recording the old pipeline must be parked (pending +1) and a flush must refuse (destroyed unchanged); once the exec has been
     *                  submitted and its fence waited, the flush destroys it. The submitted command buffer binds the old pipeline: destroying it early is a validation error (VUID-vkDestroyPipeline-pipeline-00765) at submit.
     *   N2 submitted : the exec is really submitted (vkQueueSubmit, real fence, real dispatch on lavapipe) but its fence is NOT observed: the existing lagfx_a64_test_hook 7 turns the bounded wait into a timeout (the hook only withholds the
     *                  observation; the work is real, so on lavapipe it may well have finished). m->pending is set (LAGFX_A64_EXEC_PENDING). Replacing the kernel's library now cannot run a dispatch: the compute drain HOLDS an exec command in the ring while one is in flight (channel_compute_dispatcher.c),
     *                  so the replacement exec neither resolves nor dispatches (asserted) and runs at the next drain after completion (+1 dispatch, asserted); the task drop (0x20) while pending parks the kernel's pipelines, the flush refuses; only after the fence is observed (hook 0, lagfx_a64_exec_poll) the pipelines are destroyed,
     *                  the in-flight exec's output is complete and the NEW kernel runs correctly.
     * What is simulated: only the observation of the fence in N2 (hook 7). Not reachable by design: a kernel replacement THROUGH A DISPATCH while an earlier exec is pending (the drain holds the next exec; lagfx_a64_res_begin would refuse it as well). In flight only the task drop (0x20) can retire a kernel; replacement-by-dispatch is covered by N1 (recording). */
    { extern int lagfx_a64_test_force_busy, lagfx_a64_test_hook; (void)lagfx_a64_test_hook;
      ASSERT(!lagfx_a64_test_force_busy, "N: the global busy switch is set");
      uint32_t pend0 = 0, pend1 = 0, pend2 = 0; uint64_t dest0 = 0, dest1 = 0, dest2 = 0;
      uint8_t *intk2 = malloc(lb); memcpy(intk2, intk, lb); intk2[136] ^= 0x01;
      put_function(REF_FN, 0x300, VPN_LIB, intk, lb); put_function(61, 0x1020, 9, intk, lb); put_tile_pipeline(41, 0x2040, 61);
      params_int(); stage_exec(p, REF_SRC2, REF_DSTV2, 1);   /* warm: REF_PIPE resolved + its VkPipeline created (the integer kernel) */
      lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend0, &dest0, true);
      /* N1 */
      { g_n1 = (n1_t){ p, g_calls, g_calls + 1, false, 0, 0, 0, 0, intk2, lb }; n1_t *const hp = &g_n1;
        g_hook = n1_hook;
        d0 = C->dispatches; const uint64_t st0 = C->kc_stale; const unsigned c0 = g_calls;
        seg_begin(); seg_pipe(REF_PIPE);
        { uint32_t d = 0; rec(219, &d, 4); }
        { uint8_t r[8 + 48]; w32(r, 0); w32(r + 4, 4); const uint32_t refs[4] = { REF_B0, REF_B1, REF_B2, REF_B3 }; for (int i = 0; i < 4; i++) w32(r + 8 + 12 * i, refs[i]), w64(r + 12 + 12 * i, 0); rec(203, r, sizeof r); }
        { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SAMP); rec(204, r, 12); }
        seg_tex2(REF_SRC2, REF_DSTV2); seg_dispatch(1, 1, 32, 32);   /* A#1: cached kernel, its pipeline is recorded */
        seg_pipe(41); seg_dispatch(1, 1, 32, 32);                    /* B: first resolve; the resolver rewrites A's library */
        seg_pipe(REF_PIPE); seg_dispatch(1, 1, 32, 32);              /* A#2: stale, re-resolved in the same slot while A#1's pipeline is in the open command buffer */
        { const uint32_t res[6][2] = { { REF_SRC2, 1 }, { REF_DSTV2, 1 | 2 | 4 }, { REF_B0, 1 }, { REF_B1, 1 }, { REF_B2, 1 }, { REF_B3, 1 } }; exec_compute(p, 1, res, 6); }
        g_hook = NULL;
        lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend1, &dest1, false);
        unsigned w = 0, bad = int_check(&w);
        ASSERT(g_calls == c0 + 2 && g_ok[c0] && g_ok[c0 + 1] && g_lib[c0 + 1] != lib_i && C->kc_stale == st0 + 1, "N1: resolves +%u (want +2: B, A re-resolved), stale +%llu, new lib %016llx vs old %016llx", g_calls - c0, U(C->kc_stale - st0), U(g_lib[c0 + 1]), U(lib_i));
        ASSERT(hp->busy_seen, "N1: the manager did not report recorded (not submitted) work while the kernel was replaced");
        ASSERT(hp->pend_a > pend0, "N1: the old pipeline was not parked inside the recording (pending %u -> %u)", pend0, hp->pend_a);
        ASSERT(hp->dest_a == dest0 && hp->dest_b == dest0 && hp->pend_b == hp->pend_a, "N1: a flush asked while the exec records destroyed a pipeline (pending %u -> %u, destroyed %llu -> %llu)", hp->pend_a, hp->pend_b, U(dest0), U(hp->dest_b));
        ASSERT(C->dispatches == d0 + 3 && bad == 0 && w > 0, "N1: dispatches +%llu (want 3), integer output differs in %u words (written %u)", U(C->dispatches - d0), bad, w);
        ASSERT(pend1 == 0 && dest1 > dest0, "N1: after the exec was submitted and its fence waited the parked pipeline was not destroyed (pending %u, destroyed %llu -> %llu)", pend1, U(dest0), U(dest1));
        ASSERT(!lagfx_a64_res_busy(p), "N1: still busy after the exec ended"); }
      /* N2 */
      { lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend0, &dest0, true);
        put_function(REF_FN, 0x300, VPN_LIB, intk, lb); params_int(); stage_exec(p, REF_SRC2, REF_DSTV2, 1);   /* A: the integer kernel again (re-resolved), finished */
        lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend0, &dest0, true);
        dst_init(&g_s3); d0 = C->dispatches; lagfx_a64_test_hook = 7;
        stage_exec(p, REF_SRC2, REF_DSTV2, 1);   /* submitted for real, fence not observed */
        lagfx_a64_test_hook = 10;
        ASSERT(lagfx_a64_res_is_pending(p) && lagfx_a64_res_busy(p) && C->dispatches == d0 + 1, "N2: no exec is in flight (pending %d busy %d dispatches +%llu)", lagfx_a64_res_is_pending(p), lagfx_a64_res_busy(p), U(C->dispatches - d0));
        /* the kernel is replaced while that exec is in flight */
        put_function(REF_FN, 0x300, VPN_LIB, ycbcr, la); params_ycbcr(); fill_422f(76, 85, 255); dst_init(&g_surf[0]);
        { const unsigned c0 = g_calls; const uint64_t d1 = C->dispatches; stage_exec(p, REF_SRC, REF_DSTV, 1);
          ASSERT(g_calls == c0 && C->dispatches == d1, "N2: a dispatch / resolve ran while an earlier exec was in flight (resolves +%u dispatches +%llu)", g_calls - c0, U(C->dispatches - d1)); }
        lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend1, &dest1, true);   /* nothing parked yet: the kernel is still cached */
        const uint64_t td = C->kc_task_dropped; cmd_0x20(p, 1u << 1);   /* the guest drops the task's caches (0x20) while the exec is in flight */
        ASSERT(C->kc_task_dropped > td, "N2: the task drop did not invalidate a kernel");
        lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend1, &dest1, true);   /* the executor's flush while in flight */
        ASSERT(pend1 > pend0 && dest1 == dest0, "N2: in flight the old pipeline was not parked (pending %u -> %u) or was destroyed (destroyed %llu -> %llu)", pend0, pend1, U(dest0), U(dest1));
        ASSERT(lagfx_a64_res_is_pending(p), "N2: the exec is not in flight any more before its fence was observed");
        lagfx_a64_test_hook = 0; lagfx_a64_exec_poll(p);   /* the fence is observed now; the poll finishes the exec and flushes */
        lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend2, &dest2, true);
        ASSERT(!lagfx_a64_res_is_pending(p) && !lagfx_a64_res_busy(p), "N2: still pending / busy after the fence was observed");
        ASSERT(pend2 == 0 && dest2 > dest1, "N2: after completion + flush the parked pipeline was not destroyed (pending %u, destroyed %llu -> %llu)", pend2, U(dest1), U(dest2));
        { unsigned w = 0, bad = int_check(&w); ASSERT(bad == 0 && w > 0, "N2: the in-flight exec's integer output differs in %u words (written %u)", bad, w); }
        /* the new kernel */
        { const unsigned c0 = g_calls; d0 = C->dispatches; fill_422f(76, 85, 255); dst_init(&g_surf[0]); params_ycbcr(); stage_exec(p, REF_SRC, REF_DSTV, 1);
          px_t pn = read_view(&g_surf[0]);
          ASSERT(g_calls == c0 + 1 && g_lib[c0] == lib_y && C->dispatches == d0 + 2, "N2: the new kernel did not run (resolves +%u lib %016llx want %016llx dispatches +%llu, want +2: the held replacement exec and this one)", g_calls - c0, U(g_lib[c0]), U(lib_y), U(C->dispatches - d0));
          ASSERT(pn.written == pa.written && pn.rgb[0] == pa.rgb[0] && pn.rgb[1] == pa.rgb[1] && pn.rgb[2] == pa.rgb[2], "N2: new kernel's output differs from A (%d,%d,%d vs %d,%d,%d)", pn.rgb[0], pn.rgb[1], pn.rgb[2], pa.rgb[0], pa.rgb[1], pa.rgb[2]); }
        ASSERT(!lagfx_a64_test_force_busy, "N: the global busy switch was set");
      }
      free(intk2);
      put_function(REF_FN, 0x300, VPN_LIB, ycbcr2, la); params_ycbcr(); fill_422f(76, 85, 255); dst_init(&g_surf[0]); }   /* back to the state K/L expect */

    /* L: all 8 slots used by 8 different pipeline refs (alternating YCbCr / integer libraries), a 9th refused, every slot flipped in turn, the others untouched, slots recovered by a task drop */
    cmd_0x20(p, 1u << 1);
    { unsigned base = g_calls; bool isint[9];   /* the libraries live in two pages (the address space has few): VPN 8 YCbCr, VPN 9 integer */
      for (int i = 0; i < 9; i++) { isint[i] = (i & 1); put_function(60u + i, 0x1000u + 0x20u * i, isint[i] ? 9u : 8u, isint[i] ? intk : ycbcr, isint[i] ? lb : la); put_tile_pipeline(40u + i, 0x2000u + 0x40u * i, 60u + i); }
      #define RUN_L(i) do { if (isint[i]) { params_int(); stage_pipe(p, 40u + (i), REF_SRC2, REF_DSTV2); } else { params_ycbcr(); fill_422f(76, 85, 255); dst_init(&g_surf[0]); stage_pipe(p, 40u + (i), REF_SRC, REF_DSTV); } } while (0)
      for (int i = 0; i < 8; i++) { d0 = C->dispatches; RUN_L(i); ASSERT(C->dispatches == d0 + 1, "L: pipe %d did not dispatch", i); if (isint[i]) { unsigned w = 0, bad = int_check(&w); ASSERT(bad == 0 && w > 0, "L: integer pipe %d output differs in %u words", i, bad); } }
      ASSERT(g_calls == base + 8, "L: 8 pipes resolved %u times", g_calls - base);
      { const uint64_t f0 = C->kc_full; d0 = C->dispatches; RUN_L(8); ASSERT(C->dispatches == d0 && C->kc_full == f0 + 1, "L: the 9th pipe was not refused (cache full)"); }
      { const unsigned c0 = g_calls; for (int i = 0; i < 8; i++) RUN_L(i); ASSERT(g_calls == c0, "L: unchanged cached kernels were re-resolved (%u)", g_calls - c0); }
      for (int k = 0; k < 8; k++) {   /* flip pipe k's function content: exactly that kernel is re-resolved, the other 7 stay */
          isint[k] = !isint[k]; put_function(60u + k, 0x1000u + 0x20u * k, isint[k] ? 9u : 8u, isint[k] ? intk : ycbcr, isint[k] ? lb : la);
          const unsigned c0 = g_calls; d0 = C->dispatches;
          for (int i = 0; i < 8; i++) RUN_L(i);
          ASSERT(g_calls == c0 + 1 && C->dispatches == d0 + 8, "L: flip %d: resolves +%u dispatches +%llu (want +1, +8)", k, g_calls - c0, U(C->dispatches - d0));
          if (isint[k]) { RUN_L(k); unsigned w = 0, bad = int_check(&w); ASSERT(bad == 0 && w > 0, "L: flipped integer pipe %d output differs in %u words", k, bad); }
      }
      { const uint64_t t0 = C->kc_task_dropped; cmd_0x20(p, 1u << 1); ASSERT(C->kc_task_dropped == t0 + 8, "L: the task drop recovered %llu slots, want 8", U(C->kc_task_dropped - t0)); }
      { d0 = C->dispatches; RUN_L(8); ASSERT(C->dispatches == d0 + 1, "L: after the drop the 9th pipe did not run (slots not recovered)"); }
      { uint32_t pend = 0; uint64_t dest = 0; lagfx_a64_exec_cmp_test(p, UINT32_MAX, &pend, &dest, true); ASSERT(pend == 0, "L: %u parked pipelines left after the flush", pend); }
    }
    ASSERT(lagfx_vk_validation_msg_count == v0, "validation messages: %llu", U(lagfx_vk_validation_msg_count - v0));
    printf("resolves %u; stale %llu unverifiable %llu reresolved %llu failed %llu retired %llu dropped %llu full %llu; lib YCbCr %016llx integer %016llx\n", g_calls,
           U(C->kc_stale), U(C->kc_unverifiable), U(C->kc_reresolved), U(C->kc_reresolve_failed), U(C->kc_retired_pipes), U(C->kc_task_dropped), U(C->kc_full), U(lib_y), U(lib_i));
    printf("%s\n", g_fail ? "FAILED" : "kernel cache follows ref reuse");
    lagfx_a64_exec_free(p); pfree(p); lagfx_device_free(g_dev); g_dev = NULL; free(g_mem);   /* full teardown, so LeakSanitizer sees only what the library itself leaves */
    free(ycbcr); free(ycbcr2); free(intk);
    return g_fail ? 1 : 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
