/* LAGFX_DROP_TASK_OPERAND, compute kernel cache: two tasks resolve the SAME pipeline ref (the real VTMTS kernel); a 0x20 drops the kernel cache of exactly ONE task, the other task's cached
 * kernel and mirror objects for the same refs stay (no re-resolve, dispatch still runs). Operand 4: default -> task 2, "task" -> task 4. Harness: arm64-compute-vtmts-541-e2e-unit.c (lavapipe).
 * SPDX-License-Identifier: MIT */
#undef NDEBUG
#define E2E_NO_MAIN 1
#include "arm64-compute-vtmts-541-e2e-unit.c"
#include "protocol/drop_task_operand.h"
#ifdef LAGFX_HAVE_VULKAN
static unsigned g_calls;
static uint32_t g_call_task[64];
static bool counting_resolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx; if (g_calls < 64) g_call_task[g_calls] = task->id;
    g_calls++; return lagfx_a64_cmp_resolve_default(NULL, p, task, ref, out);
}
static unsigned calls_for(uint32_t task) { unsigned n = 0; for (unsigned i = 0; i < g_calls && i < 64; i++) n += g_call_task[i] == task; return n; }
static int g_fail;
#define ASSERT(c, ...) do { if (!(c)) { g_fail++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void run_mode(const char *mode, uint32_t operand, uint32_t dropped, uint32_t kept, uint8_t *lib, size_t ln) {
    if (mode) setenv("LAGFX_DROP_TASK_OPERAND", mode, 1); else unsetenv("LAGFX_DROP_TASK_OPERAND");
    g_calls = 0; memset(g_call_task, 0, sizeof g_call_task);
    g_surf[0] = (surf_t){ MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 }; g_surf[1] = (surf_t){ MAP_SRC541, 16, 16, 16, 0, 62, 63, 1, 0x34323266u };
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE); def_task(p, 2); def_task(p, 4);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln); put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_mapped(REF_SRC, 0x000, MAP_SRC541, 541, 1, 16, 16); put_mapped(REF_DSTV, 0x100, MAP_DST1, 123, 2, 16, 16);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1); put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f); va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
    { uint8_t b0[512] = {0}, b1[64] = {0}; w32(b0 + 0, 16); w32(b0 + 4, 16); wf(b0 + 32 + 0, 1.0f / 16.0f); wf(b0 + 32 + 12, 1.0f / 16.0f); wf(b0 + 32 + 16, 0.5f / 16.0f); wf(b0 + 32 + 20, 0.5f / 16.0f); wf(b1 + 24, g_ext_x1); wf(b1 + 28, g_ext_y1);
      va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); }
    fill_422f(76, 85, 255); dst_init(&g_surf[0]);
    lagfx_a64_exec_set_compute_resolver(p, counting_resolver, NULL);
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    stage_exec(p, REF_SRC, REF_DSTV, 2); stage_exec(p, REF_SRC, REF_DSTV, 4);
    ASSERT(calls_for(2) == 1 && calls_for(4) == 1, "each task resolved the kernel for the SAME ref once (calls t2=%u t4=%u)", calls_for(2), calls_for(4));
    lagfx_a64_task_census_t cd0, ck0, cd1, ck1;
    ASSERT(lagfx_a64_exec_task_census(p, dropped, &cd0) && lagfx_a64_exec_task_census(p, kept, &ck0) && cd0.compute == 1 && ck0.compute == 1 && cd0.mirror > 0 && ck0.mirror > 0, "both tasks hold a kernel and mirror objects");
    const uint64_t td0 = C->kc_task_dropped;
    submit(p, 0x20, 0, &operand, 1);
    ASSERT(lagfx_a64_exec_task_census(p, dropped, &cd1) && lagfx_a64_exec_task_census(p, kept, &ck1), "census");
    ASSERT(cd1.compute == 0 && cd1.mirror == 0, "mode %s operand %u: task %u kernel + objects dropped (compute %u mirror %u)", mode ? mode : "(unset)", operand, dropped, cd1.compute, cd1.mirror);
    ASSERT(ck1.compute == ck0.compute && ck1.mirror == ck0.mirror && ck1.compute_dead == 0, "mode %s operand %u: task %u (same refs) must keep its kernel and objects (compute %u->%u mirror %u->%u)", mode ? mode : "(unset)", operand, kept, ck0.compute, ck1.compute, ck0.mirror, ck1.mirror);
    ASSERT(C->kc_task_dropped == td0 + 1, "exactly one kernel invalidated (kc_task_dropped +%llu)", (unsigned long long)(C->kc_task_dropped - td0));
    /* the kept task dispatches without re-resolving; the dropped one resolves anew */
    const unsigned ck = calls_for(kept), cdr = calls_for(dropped); const uint64_t d0 = C->dispatches;
    stage_exec(p, REF_SRC, REF_DSTV, kept);
    ASSERT(calls_for(kept) == ck && C->dispatches == d0 + 1, "kept task %u: no re-resolve, dispatch ran", kept);
    stage_exec(p, REF_SRC, REF_DSTV, dropped);
    ASSERT(calls_for(dropped) == cdr + 1 && C->dispatches == d0 + 2, "dropped task %u: kernel resolved anew, dispatch ran", dropped);
    printf("  mode=%-9s operand=%u: task %u kernel cache + objects dropped, task %u (same pipeline ref) untouched, still dispatches\n", mode ? mode : "(unset)", operand, dropped, kept);
    pfree(p);
}
int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    g_mem = calloc(1, MEM_SIZE); g_422f_alloc_x2 = 1;
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1); setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    setenv("LAGFX_422F_RGB541", "raw", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t ln = 0; uint8_t *lib = slurp("real_vtmts_compute_s23.metallib", &ln);
    if (!lib) { puts("SKIP: fixture missing"); return 77; }
    run_mode(NULL, 4, 2, 4, lib, ln);          /* default: 4 >> 1 = task 2 */
    run_mode("slot_shr1", 4, 2, 4, lib, ln);
    run_mode("task", 4, 4, 2, lib, ln);        /* task: 4 = task 4 */
    run_mode(NULL, 4, 2, 4, lib, ln);          /* restored: same as the first */
    if (g_fail) { printf("FAILED: %d\n", g_fail); return 1; }
    puts("PASS: compute kernel cache: LAGFX_DROP_TASK_OPERAND drops exactly one task's kernel; another task with the same refs is unaffected");
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
