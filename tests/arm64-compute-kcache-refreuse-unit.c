/* Kernel cache vs guest ref reuse (S26 20261217-025725-013: the same pipeline ref was a pipeline, then a texture, then a pipeline again; 204 dispatches all ran the
 * YCbCr kernel and none the integer kernel). The compute kernel cache is keyed by (task, ref) only. This test reproduces what the guest does on the SAME ref:
 *   A) pipeline ref R names function ref F; F holds the YCbCr VTMS library; dispatch.
 *   B) the guest rewrites the entry of F to the INTEGER library (pipeline entry and descriptor bytes unchanged); dispatch again.
 *   C) the guest rewrites the pipeline ref R itself (new descriptor address, same function ref); dispatch again.
 * A correct cache re-resolves in B and C (the resolver runs again and returns the integer kernel's library). With the current key it does not.
 * Result mode: LAGFX_KCACHE_EXPECT_FIX unset -> the defect is REPORTED (exit 0 either way, the observation counter must see it); =1 -> a stale kernel fails the test.
 * Host test, lavapipe, no Apple GPU. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define E2E_NO_MAIN 1
#include "arm64-compute-vtmts-541-e2e-unit.c"
#ifdef LAGFX_HAVE_VULKAN
static unsigned g_calls; static uint64_t g_lib[8];
static bool counting_resolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx; bool ok = lagfx_a64_cmp_resolve_default(NULL, p, task, ref, out);
    if (g_calls < 8) g_lib[g_calls] = ok ? out->lib_hash : 0;
    g_calls++; return ok;
}
int main(void) {
    g_mem = calloc(1, MEM_SIZE); g_422f_alloc_x2 = 1;
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    size_t la = 0, lb = 0; uint8_t *ycbcr = slurp("real_vtmts_compute_s23.metallib", &la), *intk = slurp("real_vtmts_intread_s26.metallib", &lb);
    if (!ycbcr || !intk) { puts("SKIP: fixtures missing"); return 77; }
    g_surf[0] = (surf_t){ MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 }; g_s3 = (surf_t){ MAP_DST2, 64, 16, 320, 40, 64, 65, 1, 0 };
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE); def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, ycbcr, la); put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_mapped(REF_SRC2, 0x600, MAP_DST1, 53, 1, 64, 16); put_mapped(REF_DSTV2, 0x680, MAP_DST2, 123, 2, 16, 16);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1); put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
    dst_init(&g_s3);
    lagfx_a64_exec_set_compute_resolver(p, counting_resolver, NULL);
    stage_exec(p, REF_SRC2, REF_DSTV2, 1);                                  /* A */
    const unsigned after_a = g_calls; const uint64_t lib_a = g_lib[0];
    put_function(REF_FN, 0x300, VPN_LIB, intk, lb);                         /* B: function ref F now holds the integer library; pipeline R untouched */
    stage_exec(p, REF_SRC2, REF_DSTV2, 1);
    const unsigned after_b = g_calls;
    put_tile_pipeline(REF_PIPE, 0x440, REF_FN);                             /* C: pipeline R rewritten (new descriptor address) */
    stage_exec(p, REF_SRC2, REF_DSTV2, 1);
    const unsigned after_c = g_calls;
    printf("resolver calls: after A %u, after B %u, after C %u; library of the first resolution %016llx\n", after_a, after_b, after_c, (unsigned long long)lib_a);
    const char *fix = getenv("LAGFX_KCACHE_EXPECT_FIX");
    int stale = (after_b == after_a) + (after_c == after_b);
    printf("%s: function-ref rewrite %s, pipeline-entry rewrite %s (cache key is (task, ref) only)\n", stale ? "STALE KERNEL REPRODUCED" : "cache re-resolves",
           after_b == after_a ? "returned the OLD kernel" : "re-resolved", after_c == after_b ? "returned the OLD kernel" : "re-resolved");
    free(ycbcr); free(intk);
    if (fix && fix[0] == '1' && stale) return 1;
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
