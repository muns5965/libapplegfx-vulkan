/* Render-path caches after CmdDefineHostTask (0x38) re-defines an existing task: UT-A and UT-C of docs/research/redefine-render-cache-audit.md section 5. Mirror manager only (arm64_resources.c).
 * Harness: tests/arm64-root-redefine-tex-lavapipe.c (included, its main renamed): guest RAM with TWO address spaces (root A, root B), identical object tables / payloads, only the data page differs
 * (A = 0xAA, B = 0xBB); the real handlers 0x38 / 0x44; 0x20 replayed as channel_compute_dispatcher.c does. Usage: arm64-render-redefine-stale-unit {A|C}.
 *   A  lagfx_a64_res_lookup (the read-only lookup the render pass uses for texture bindings, arm64_exec_run.c / arm64_tile.c) after the task got a NEW root and the ref was NOT listed again:
 *      does it hand back the mirror object built under the OLD root?  Exit 1 + "FAIL UT-A..." = yes (defect); exit 2 = a control failed (the test itself is broken).
 *   C  characterization (no verdict on whether it matters on a real guest): 0x38 to the SAME pfn while the lower page tables of that address space are rearranged (the data page the texture and the
 *      buffer point at changes from A's to B's). Fixes the current behaviour: buffer bytes follow (re-read every exec), a texture without flag 0x01 keeps the old object and bytes, with flag 0x01 it is re-read.
 * lavapipe (CPU Vulkan) only. Host test: not device-verified. SPDX-License-Identifier: MIT */
#define main tex_harness_main
#include "arm64-root-redefine-tex-lavapipe.c"
#undef main

static lagfx_protocol_t *new_proto(void) {
    build_spaces();
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = g_dev; p->ring_page_shift = 14; p->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE;
    for (uint32_t t = 1; t <= 3; t++) { cmd_0x38(p, t, PFN_ROOT(0)); cmd_0x44(p, t); }
    return p;   /* leaked on purpose, like the harness */
}
static void run_exec(lagfx_protocol_t *p, uint32_t task, const uint32_t (*res)[2], uint32_t n, lagfx_a64_obj_t **out, uint64_t *gen, uint8_t *map0, void (*mid)(lagfx_protocol_t *, void *), void *mctx) {
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, task, (const uint8_t *)res, n);
    if (!x) { puts("CONTROL-FAIL: res_begin refused"); exit(2); }
    for (uint32_t i = 0; i < n; i++) {
        lagfx_a64_obj_t *o = lagfx_a64_res_object(x, res[i][0]);
        if (out) out[i] = o; if (gen) gen[i] = o ? o->gen : 0; if (map0) map0[i] = (o && o->map) ? o->map[0] : 0xEE;
    }
    if (mid) mid(p, mctx);
    lagfx_a64_status_t st = lagfx_a64_res_end(x);
    while (st == LAGFX_A64_PENDING) st = lagfx_a64_res_poll(p, 100);
}
static int g_ctl_fail, g_defect;
#define CONTROL(c, ...) do { if (!(c)) { g_ctl_fail++; printf("CONTROL-FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* ---- UT-A ---- */
typedef struct { const lagfx_a64_obj_t *got; } mid_t;
static void mid_lookup(lagfx_protocol_t *p, void *c) { ((mid_t *)c)->got = lagfx_a64_res_lookup(p, 2, REF_T); }
static void report_lookup(const char *tag, const lagfx_a64_obj_t *got, uint64_t gen_old, uint32_t root_now) {
    if (!got) { printf("PASS UT-A %s: lookup(task 2, ref %u) = NULL after the re-define (no stale object returned)\n", tag, REF_T); return; }
    if (got->root_pfn == root_now) { printf("PASS UT-A %s: lookup returned an object built under the CURRENT root (gen #%llu)\n", tag, (unsigned long long)got->gen); return; }
    g_defect++;
    printf("FAIL UT-A %s: lagfx_a64_res_lookup(task 2, ref %u) returned the mirror texture object gen #%llu built under the OLD root_pfn 0x%llx (VkImage %p, guest-layout copy o->map[0]=0x%02x = address space A's data), "
           "although task 2's root_page_pfn is now 0x%x (address space B holds 0x%02x); nothing re-resolved it (gen was #%llu before the 0x38)\n",
           tag, REF_T, (unsigned long long)got->gen, (unsigned long long)got->root_pfn, (void *)got->img, got->map ? got->map[0] : 0xEE, root_now, BYTE_B, (unsigned long long)gen_old);
}
static int run_A(void) {
    const uint32_t both[1][2] = { { REF_T, 0 } }, other[1][2] = { { REF_R, 0 } };
    /* A0 control: no re-define, lookup returns the object the exec made */
    { lagfx_protocol_t *p = new_proto(); lagfx_a64_obj_t *o[1]; uint64_t g[1]; run_exec(p, 2, both, 1, o, g, NULL, NULL, NULL);
      const lagfx_a64_obj_t *l = lagfx_a64_res_lookup(p, 2, REF_T);
      CONTROL(l && l->gen == g[0] && l->root_pfn == PFN_ROOT(0), "A0: lookup after a plain exec did not return the object just built (got %p gen %llu want %llu)", (const void *)l, l ? (unsigned long long)l->gen : 0ull, (unsigned long long)g[0]); }
    /* A1: the task is re-defined to root B (+0x44), the ref is never listed again, lookup outside any exec */
    { lagfx_protocol_t *p = new_proto(); lagfx_a64_obj_t *o[1]; uint64_t g[1]; run_exec(p, 2, both, 1, o, g, NULL, NULL, NULL);
      cmd_0x38(p, 2, PFN_ROOT(1)); cmd_0x44(p, 2);
      report_lookup("A1 (re-define, no later exec lists the ref, lookup outside an exec)", lagfx_a64_res_lookup(p, 2, REF_T), g[0], PFN_ROOT(1)); }
    /* A2: same, but an exec of the new address space runs (it lists another ref only) and the lookup happens INSIDE it, as a draw binding a texture the resource list does not name */
    { lagfx_protocol_t *p = new_proto(); lagfx_a64_obj_t *o[1]; uint64_t g[1]; run_exec(p, 2, both, 1, o, g, NULL, NULL, NULL);
      cmd_0x38(p, 2, PFN_ROOT(1)); cmd_0x44(p, 2);
      mid_t m = { NULL }; run_exec(p, 2, other, 1, NULL, NULL, NULL, mid_lookup, &m);
      report_lookup("A2 (re-define, an exec lists only ref REF_R, lookup inside it)", m.got, g[0], PFN_ROOT(1)); }
    /* A3 control: the exec DOES list the ref -> obj_resolve rebuilds it under root B, lookup then returns the new object */
    { lagfx_protocol_t *p = new_proto(); lagfx_a64_obj_t *o[1]; uint64_t g[1]; run_exec(p, 2, both, 1, o, g, NULL, NULL, NULL);
      cmd_0x38(p, 2, PFN_ROOT(1)); cmd_0x44(p, 2);
      uint64_t g2[1]; run_exec(p, 2, both, 1, o, g2, NULL, NULL, NULL);
      const lagfx_a64_obj_t *l = lagfx_a64_res_lookup(p, 2, REF_T);
      CONTROL(l && l->gen != g[0] && l->root_pfn == PFN_ROOT(1) && g2[0] == l->gen, "A3: listing the ref after the re-define did not rebuild it under the new root (lookup %p root 0x%llx gen %llu old %llu)", (const void *)l, l ? (unsigned long long)l->root_pfn : 0ull, l ? (unsigned long long)l->gen : 0ull, (unsigned long long)g[0]); }
    if (g_ctl_fail) return 2;
    printf("UT-A: %s\n", g_defect ? "stale object returned by lagfx_a64_res_lookup REPRODUCED" : "not reproduced");
    return g_defect ? 1 : 0;
}

/* ---- UT-C ---- */
static void remap_a_to_b(void) {   /* the SAME root pfn A keeps its root / top / leaf pages, but the leaf entry of VPN_BUF now points at address space B's data page */
    put32(((uint64_t)PFN_LEAF(0) << 14) + 4u * VPN_BUF, PFN_DATA(1) + VPN_BUF);
}
static int run_C(void) {
    const uint32_t res0[2][2] = { { REF_R, 0 }, { REF_T, 0 } }, res1[2][2] = { { REF_R, 0 }, { REF_T, 1 } };
    lagfx_protocol_t *p = new_proto(); uint64_t g0[2], g1[2], g2[2], g3[2]; uint8_t m0[2], m1[2], m2[2], m3[2];
    run_exec(p, 2, res0, 2, NULL, g0, m0, NULL, NULL);
    CONTROL(m0[0] == BYTE_A && m0[1] == BYTE_A, "C0: first exec: buffer map[0]=0x%02x texture map[0]=0x%02x (want 0xAA both)", m0[0], m0[1]);
    remap_a_to_b(); cmd_0x38(p, 2, PFN_ROOT(0)); cmd_0x44(p, 2);   /* same pfn, rearranged lower table */
    run_exec(p, 2, res0, 2, NULL, g1, m1, NULL, NULL);
    run_exec(p, 2, res1, 2, NULL, g2, m2, NULL, NULL);
    run_exec(p, 2, res0, 2, NULL, g3, m3, NULL, NULL);
    printf("UT-C buffer  ref %u: gen #%llu -> #%llu (no flag) -> #%llu (flag 0 again); map[0] 0x%02x -> 0x%02x\n", REF_R, (unsigned long long)g0[0], (unsigned long long)g1[0], (unsigned long long)g3[0], m0[0], m1[0]);
    printf("UT-C texture ref %u: gen #%llu -> #%llu (no flag) -> #%llu (flag 0x01) -> #%llu (flag 0); map[0] 0x%02x -> 0x%02x -> 0x%02x -> 0x%02x\n", REF_T, (unsigned long long)g0[1], (unsigned long long)g1[1], (unsigned long long)g2[1], (unsigned long long)g3[1], m0[1], m1[1], m2[1], m3[1]);
    CONTROL(g1[0] == g0[0] && g1[1] == g0[1], "C1: a re-define to the SAME pfn replaced an object (buffer #%llu->#%llu texture #%llu->#%llu): current behaviour is 'not noticed'", (unsigned long long)g0[0], (unsigned long long)g1[0], (unsigned long long)g0[1], (unsigned long long)g1[1]);
    CONTROL(m1[0] == BYTE_B, "C2: the listed buffer did not follow the remapped data page (map[0]=0x%02x, want 0xBB: buffers are re-read every exec)", m1[0]);
    CONTROL(m1[1] == BYTE_A, "C3: the texture without flag 0x01 changed bytes (map[0]=0x%02x, want 0xAA: kept)", m1[1]);
    CONTROL(m2[1] == BYTE_B && g2[1] == g1[1], "C4: the texture with flag 0x01 was not re-read in place (map[0]=0x%02x gen #%llu->#%llu, want 0xBB, same object)", m2[1], (unsigned long long)g1[1], (unsigned long long)g2[1]);
    if (g_ctl_fail) return 2;
    puts("UT-C: current behaviour as characterized (same-pfn re-define: not noticed; buffer bytes follow; texture bytes follow only flag 0x01)");
    return 0;
}

int main(int argc, char **argv) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    if (!g_dev) { puts("FATAL: no device"); return 2; }
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    const char *w = argc > 1 ? argv[1] : "A";
    int rc = *w == 'C' ? run_C() : run_A();
    lagfx_device_free(g_dev); free(g_mem);
    return rc;
}
