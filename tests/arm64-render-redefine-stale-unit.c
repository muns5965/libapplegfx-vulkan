/* Render-path caches after CmdDefineHostTask (0x38) re-defines an existing task: UT-A and UT-C of docs/research/redefine-render-cache-audit.md section 5. Mirror manager only (arm64_resources.c).
 * Harness: tests/arm64-root-redefine-tex-lavapipe.c (included, its main renamed): guest RAM with TWO address spaces (root A, root B), identical object tables / payloads, only the data page differs
 * (A = 0xAA, B = 0xBB); the real handlers 0x38 / 0x44; 0x20 replayed as channel_compute_dispatcher.c does. Usage: arm64-render-redefine-stale-unit {A|C}.
 *   A  lagfx_a64_res_lookup (the read-only lookup the render pass uses for texture bindings, arm64_exec_run.c / arm64_tile.c) after the task got a NEW root and the ref was NOT listed again:
 *      does it hand back the mirror object built under the OLD root?  Exit 1 + "FAIL UT-A..." = yes (defect); exit 2 = a control failed (the test itself is broken).
 *      With the fix (LAGFX_RES_LOOKUP_VERIFY_ROOT, default on) the lookup refuses (NULL, counted lookup_root_refused), never destroys the stale object (no early destruction: live / destroyed unchanged,
 *      also while an exec is recording), and the object is re-interpreted by the next resolve (A3 / A4: A -> B -> A returns each time to an object built under the current root).
 *      The row "render re-define UT-A MUTATION" runs this with LAGFX_RES_LOOKUP_VERIFY_ROOT=0 and must reproduce the defect (exit 1 + the A1 / A2 FAIL lines).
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
typedef struct { const lagfx_a64_obj_t *probe_before, *l1, *l2; bool prepare, twice; } prep_t;
static void run_exec_x(lagfx_protocol_t *p, uint32_t task, const uint32_t (*res)[2], uint32_t n, void (*mid)(lagfx_protocol_t *, lagfx_a64_rexec_t *, void *), void *mctx) {
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, task, (const uint8_t *)res, n);
    if (!x) { puts("CONTROL-FAIL: res_begin refused"); exit(2); }
    if (mid) mid(p, x, mctx);
    lagfx_a64_status_t st = lagfx_a64_res_end(x);
    while (st == LAGFX_A64_PENDING) st = lagfx_a64_res_poll(p, 100);
}
static void mid_prepare(lagfx_protocol_t *p, lagfx_a64_rexec_t *x, void *c) {   /* prescan_pass_textures: probe, prepare; then the pass binds the ref (lookup), once or twice */
    prep_t *m = c;
    m->probe_before = lagfx_a64_res_lookup_probe(p, 2, REF_T);
    if (m->prepare) (void)lagfx_a64_res_prepare_sampled(x, REF_T);
    m->l1 = lagfx_a64_res_lookup(p, 2, REF_T);
    if (m->twice) m->l2 = lagfx_a64_res_lookup(p, 2, REF_T);
}
static int g_ctl_fail, g_defect;
#define CONTROL(c, ...) do { if (!(c)) { g_ctl_fail++; printf("CONTROL-FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

/* ---- UT-A ---- */
static bool lagfx_a64_res_lookup_verify_on(void) { const char *e = getenv("LAGFX_RES_LOOKUP_VERIFY_ROOT"); return !(e && e[0] == '0'); }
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
    /* A4 observation: the refusal is counted, the stale object is NOT destroyed by it (a submitted GPU job may still sample it), and lookup refuses it also while an exec of the new space records */
    if (lagfx_a64_res_lookup_verify_on()) {
        lagfx_protocol_t *p = new_proto(); lagfx_a64_obj_t *o[1]; uint64_t g[1]; run_exec(p, 2, both, 1, o, g, NULL, NULL, NULL);
        uint32_t live0; uint64_t cr0, de0; lagfx_a64_res_counts(p, &live0, &cr0, &de0);
        cmd_0x38(p, 2, PFN_ROOT(1)); cmd_0x44(p, 2);
        const uint64_t r0 = lagfx_a64_res_stats(p)->lookup_root_refused;
        const lagfx_a64_obj_t *l1 = lagfx_a64_res_lookup(p, 2, REF_T);
        mid_t m = { NULL }; run_exec(p, 2, other, 1, NULL, NULL, NULL, mid_lookup, &m);
        uint32_t live1; uint64_t cr1, de1; lagfx_a64_res_counts(p, &live1, &cr1, &de1);
        CONTROL(!l1 && !m.got, "A4: lookup of the old-root object after the re-define did not refuse (outside %p, inside an exec %p)", (const void *)l1, (const void *)m.got);
        CONTROL(lagfx_a64_res_stats(p)->lookup_root_refused == r0 + 2u, "A4: lookup_root_refused %llu -> %llu, want +2", (unsigned long long)r0, (unsigned long long)lagfx_a64_res_stats(p)->lookup_root_refused);
        CONTROL(de1 == de0 && cr1 == cr0 + 1u, "A4: the refusing lookup destroyed or created a mirror object (destroyed %llu -> %llu, created %llu -> %llu; +1 created is the exec's REF_R)", (unsigned long long)de0, (unsigned long long)de1, (unsigned long long)cr0, (unsigned long long)cr1);
        CONTROL(live1 == live0 + 1u, "A4: live objects %u -> %u (the old-root object must stay until the ref is resolved again; +1 is REF_R)", live0, live1);
    }
    /* A5 control: A -> B -> A. After each re-define the ref is listed again (obj_resolve rebuilds under the current root), lookup then answers with exactly that object; back in space A the object of space B is not
     * returned by a later lookup either */
    {
        lagfx_protocol_t *p = new_proto(); lagfx_a64_obj_t *o[1]; uint64_t g1[1], g2[1], g3[1]; uint8_t m1[1], m2[1], m3[1];
        run_exec(p, 2, both, 1, o, g1, m1, NULL, NULL);
        cmd_0x38(p, 2, PFN_ROOT(1)); cmd_0x44(p, 2);
        run_exec(p, 2, both, 1, o, g2, m2, NULL, NULL);
        const lagfx_a64_obj_t *lb = lagfx_a64_res_lookup(p, 2, REF_T);
        CONTROL(lb && lb->gen == g2[0] && lb->root_pfn == PFN_ROOT(1) && m1[0] == BYTE_A && m2[0] == BYTE_B, "A5: space B: lookup %p gen %llu (want %llu) root 0x%llx, bytes A 0x%02x B 0x%02x", (const void *)lb, lb ? (unsigned long long)lb->gen : 0ull, (unsigned long long)g2[0], lb ? (unsigned long long)lb->root_pfn : 0ull, m1[0], m2[0]);
        cmd_0x38(p, 2, PFN_ROOT(0)); cmd_0x44(p, 2);
        const lagfx_a64_obj_t *la = lagfx_a64_res_lookup(p, 2, REF_T);
        if (lagfx_a64_res_lookup_verify_on()) CONTROL(!la, "A5: back in space A the object built under B was returned by lookup (gen %llu root 0x%llx)", la ? (unsigned long long)la->gen : 0ull, la ? (unsigned long long)la->root_pfn : 0ull);
        run_exec(p, 2, both, 1, o, g3, m3, NULL, NULL);
        const lagfx_a64_obj_t *la2 = lagfx_a64_res_lookup(p, 2, REF_T);
        CONTROL(la2 && la2->root_pfn == PFN_ROOT(0) && g3[0] != g2[0] && g3[0] != g1[0] && m3[0] == BYTE_A, "A5: space A again: lookup %p root 0x%llx gen %llu (B %llu, first A %llu) bytes 0x%02x (want a NEW object with A's 0xAA)", (const void *)la2, la2 ? (unsigned long long)la2->root_pfn : 0ull, la2 ? (unsigned long long)la2->gen : 0ull, (unsigned long long)g2[0], (unsigned long long)g1[0], m3[0]);
    }
    /* A6 (review point b): the pass-start prescan prepares the ref (lagfx_a64_res_prepare_sampled, what prescan_pass_textures calls) after the re-define although the exec's list does not name it: every later lookup of the pass
     * (the same ref bound again, a following draw) returns that object, nothing is refused. The prescan's own probe (lagfx_a64_res_lookup_probe) refuses the old-root object but does not count it. */
    {
        lagfx_protocol_t *p = new_proto(); lagfx_a64_obj_t *o[1]; uint64_t g[1]; run_exec(p, 2, both, 1, o, g, NULL, NULL, NULL);
        cmd_0x38(p, 2, PFN_ROOT(1)); cmd_0x44(p, 2);
        const uint64_t r0 = lagfx_a64_res_stats(p)->lookup_root_refused;
        prep_t m = { NULL, NULL, NULL, true, true };
        run_exec_x(p, 2, other, 1, mid_prepare, &m);
        CONTROL((m.probe_before == NULL || !lagfx_a64_res_lookup_verify_on()) && m.l1 && m.l1 == m.l2 && m.l1->root_pfn == PFN_ROOT(1) && m.l1->gen != g[0], "A6: prepared ref: probe before %p, lookups %p / %p (root 0x%llx gen %llu, old gen %llu)", (const void *)m.probe_before, (const void *)m.l1, (const void *)m.l2, m.l1 ? (unsigned long long)m.l1->root_pfn : 0ull, m.l1 ? (unsigned long long)m.l1->gen : 0ull, (unsigned long long)g[0]);
        CONTROL(lagfx_a64_res_stats(p)->lookup_root_refused == r0 || !lagfx_a64_res_lookup_verify_on(), "A6: lookup_root_refused %llu -> %llu: the prescan probe or a valid binding was counted as a refusal", (unsigned long long)r0, (unsigned long long)lagfx_a64_res_stats(p)->lookup_root_refused);
    }
    /* A7: a ref no exec of the new space lists or prepares stays refused (counted per refused binding, not per probe); the next exec that prepares it heals it, and the heal stays for later execs that do not mention it */
    if (lagfx_a64_res_lookup_verify_on()) {
        lagfx_protocol_t *p = new_proto(); lagfx_a64_obj_t *o[1]; uint64_t g[1]; run_exec(p, 2, both, 1, o, g, NULL, NULL, NULL);
        cmd_0x38(p, 2, PFN_ROOT(1)); cmd_0x44(p, 2);
        const uint64_t r0 = lagfx_a64_res_stats(p)->lookup_root_refused;
        (void)lagfx_a64_res_lookup_probe(p, 2, REF_T);
        CONTROL(lagfx_a64_res_stats(p)->lookup_root_refused == r0, "A7: the probe was counted as a refusal");
        const lagfx_a64_obj_t *l1 = lagfx_a64_res_lookup(p, 2, REF_T), *l2 = lagfx_a64_res_lookup(p, 2, REF_T);
        CONTROL(!l1 && !l2 && lagfx_a64_res_stats(p)->lookup_root_refused == r0 + 2u, "A7: two bindings of an unprepared ref: %p / %p refused %llu (want NULL NULL +2)", (const void *)l1, (const void *)l2, (unsigned long long)(lagfx_a64_res_stats(p)->lookup_root_refused - r0));
        prep_t m = { NULL, NULL, NULL, true, false };
        run_exec_x(p, 2, other, 1, mid_prepare, &m);   /* the heal: a later exec's pass start prepares the ref */
        const lagfx_a64_obj_t *h = lagfx_a64_res_lookup(p, 2, REF_T);
        run_exec(p, 2, other, 1, NULL, NULL, NULL, NULL, NULL);   /* an exec that does not mention the ref */
        const lagfx_a64_obj_t *h2 = lagfx_a64_res_lookup(p, 2, REF_T);
        CONTROL(h && h == m.l1 && h == h2 && h->root_pfn == PFN_ROOT(1) && lagfx_a64_res_stats(p)->lookup_root_refused == r0 + 2u, "A7: after the heal lookup %p / %p (prepared %p), refused %llu (want +2 only)", (const void *)h, (const void *)h2, (const void *)m.l1, (unsigned long long)(lagfx_a64_res_stats(p)->lookup_root_refused - r0));
    }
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
