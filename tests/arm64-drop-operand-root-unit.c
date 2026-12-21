/*
 * LAGFX_DROP_TASK_OPERAND x root change: compute 0x20 (drop-task-cache) followed by the 0x38 REDEFINE of task 2 onto ANOTHER root page table (the S26 log shape: old root -> new root),
 * on the REAL executor (harness: arm64-exec-run-unit.c, lavapipe). tests/arm64-drop-operand-unit.c REDEFINEs with the SAME root, which does not model that.
 * Two page tables (old root, new root) map the same guest addresses (same refs, same object table) to different bytes: the vertex page holds a big triangle under the old root and a small
 * one under the new root, so a task-2 object that is a stale (old-root) mirror buffer shows up as old-content pixels in task 2's render target.
 * Scenario per run: define tasks 1 and 2 on the old root; execute both; 0x20 {operand} (or the legacy direct drop, or no drop); 0x38 REDEFINE of task 2 with the new root; census; execute task 2 and task 1 again;
 * counters of the next exec (robs); readback of both render targets, compared with references rendered from scratch (a fresh protocol per root).
 * Matrix: {default slot>>1, task, direct legacy drop(operand>>1 resp. operand)} x operand {2, 5, no 0x20} x {checks ON (LAGFX_RES_LOOKUP_VERIFY_ROOT, LAGFX_RENDER_PIPE_VERIFY_DEP unset), both =0}.
 * Asserted (hold whatever the answer to "do the modes differ"): preconditions (old/new reference pixels differ; the pre-REDEFINE exec equals the old reference); exactly the expected task is dropped by the 0x20 and no other
 * (task mode with operand 5 names the undefined task 5: nothing dropped); default == the legacy direct drop of operand>>1, task == the direct drop of operand (census, rebuilt counters, pixels all identical);
 * with the checks ON no stale pixel output in either mode: task 2 after the REDEFINE is exactly the new-root reference, task 1 (not redefined) exactly the old-root reference.
 * The table printed on stdout is the measurement; the finding (MEASURED on lavapipe, not on a device) is:
 *   (a) The 0x20 drops the task the mode names: default operand 2 -> task 1, 5 -> task 2; task operand 2 -> task 2, 5 -> nothing (task 5 undefined). The REDEFINE itself removes nothing from the tables.
 *   (b) After the REDEFINE of task 2 onto the new root, task 2 is re-interpreted by its next exec in EVERY case: its objects are either rebuilt for the root change (mroot3 rroot1: they survived the 0x20)
 *   or created fresh (mk3 rk1: the 0x20 had dropped them); task 1 (still on the old root) is rebuilt only when the 0x20 dropped it (default operand 2). So the two modes differ in WHICH task pays the rebuild
 *   (census and counters differ), not in the rebuild of task 2 after a root change.
 *   (c) Pixels: task 2 after the REDEFINE equals the new-root reference and task 1 the old-root reference in all 12 runs, modes identical, also with LAGFX_RES_LOOKUP_VERIFY_ROOT=0 and
 *   LAGFX_RENDER_PIPE_VERIFY_DEP=0: in this scenario (render-target texture and vertex buffer named in the exec's resource list) the root-change rebuild in the exec path happens independently of those two
 *   checks, so no stale object reached the output with the checks ON or OFF. Not covered: a binding that is NOT in the resource list / pass prescan (the case the lookup check refuses).
 * SPDX-License-Identifier: MIT
 */
#undef NDEBUG
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main
#include "protocol/redef_obs.h"
#include "protocol/drop_task_operand.h"
#include "dispatchers/channel_0_dispatcher.h"
#include "vulkan/command.h"

#define LOGF "/tmp/agentAK-drop-operand-root.log"
#define ROOT2_PFN  70u
#define TOP2_PFN   71u
#define LEAF2_PFN  72u
#define DATA2_PFN0 80u
#define NPIX (RT_W * RT_H)

static void set_mode(const char *v) { if (v) setenv("LAGFX_DROP_TASK_OPERAND", v, 1); else unsetenv("LAGFX_DROP_TASK_OPERAND"); }
static void set_checks(bool on) {
    if (on) { unsetenv("LAGFX_RES_LOOKUP_VERIFY_ROOT"); unsetenv("LAGFX_RENDER_PIPE_VERIFY_DEP"); }
    else { setenv("LAGFX_RES_LOOKUP_VERIFY_ROOT", "0", 1); setenv("LAGFX_RENDER_PIPE_VERIFY_DEP", "0", 1); }
}
static void render_exec(lagfx_protocol_t *p, uint32_t task) {
    static const double g[4] = { 0, 1, 0, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, task, cb_finish(), true);
}
static void cmd20(lagfx_protocol_t *p, uint32_t operand) { submit(p, 0x20, 0, &operand, 1); }
static void cmd38(lagfx_protocol_t *p, uint32_t task, uint32_t root) { uint32_t w4[4] = { task << 1, 0, 0, root }; submit(p, 0x38, 0, w4, 4); }

/* the second address space: same layout, every data page copied (object table, payloads, command buffer), then the vertex page replaced by a small triangle */
static void build_root2(void) {
    put32((uint64_t)ROOT2_PFN << 14, TOP2_PFN); put32(((uint64_t)ROOT2_PFN << 14) + 4, 2);
    put32((uint64_t)TOP2_PFN << 14, LEAF2_PFN);
    for (uint32_t v = 0; v < NVPN; v++) {
        put32(((uint64_t)LEAF2_PFN << 14) + 4u * v, DATA2_PFN0 + v);
        memcpy(g_mem + ((uint64_t)(DATA2_PFN0 + v) << 14), g_mem + ((uint64_t)(DATA_PFN0 + v) << 14), 0x4000);
    }
    const float v[8] = { 0.1f, 0.1f, 0.9f, 0.1f, 0.5f, 0.9f, 0.0f, 0.0f };
    memcpy(g_mem + ((uint64_t)(DATA2_PFN0 + VPN_VB) << 14), v, sizeof v);
}
static lagfx_protocol_t *mkroots(void) {   /* protocol with the object table built and both roots present (tasks are defined by the caller) */
    lagfx_robs_reset();
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    return p;
}
static void read_rt(lagfx_protocol_t *p, uint32_t task, uint32_t *out) {
    uint32_t w, h; lagfx_task_entry_t *t = lagfx_protocol_find_task(p, task);
    assert(t && lagfx_a64_exec_readback_texture(p, t, REF_TEX, out, NPIX * 4u, &w, &h) && w == RT_W && h == RT_H);
}
/* reference: a fresh protocol whose task 2 lives on `root` from the start, rendered once */
static void reference(uint32_t root, uint32_t *out) {
    lagfx_protocol_t *p = mkroots();
    lagfx_task_entry_t *t = def_task(p, 2); t->root_page_pfn = root;
    build_objects(); build_root2();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    render_exec(p, 2);
    read_rt(p, 2, out);
    lagfx_a64_exec_free(p); unmk(p);
}

enum { K_DEFAULT = 0, K_TASK = 1, K_DIRECT = 2 };   /* DEFAULT/TASK: 0x20 command in that mode; DIRECT: lagfx_a64_exec_drop_task(task id) without the command (the legacy model) */
#define NO_DROP 0xffffffffu
typedef struct {
    lagfx_a64_task_census_t pre1, pre2;      /* before the 0x20 */
    lagfx_a64_task_census_t c1, c2;          /* after 0x20 + REDEFINE (survivors) */
    uint32_t reb[2][5];                      /* per task: mirror created, mirror rebuilt(root), render created, render rebuilt(root), render rebuilt(entry) during the next exec */
    uint32_t px[2][NPIX];                    /* render targets after the next exec: [0] task 1, [1] task 2 */
    uint32_t pre_px2[NPIX];                  /* task 2 before the 0x20 */
} run_t;
static void counters(uint32_t task, uint32_t *c) {
    c[0] = lagfx_robs_counter(task, LAGFX_ROBS_MIRROR_CREATED); c[1] = lagfx_robs_counter(task, LAGFX_ROBS_MIRROR_REBUILT_ROOT);
    c[2] = lagfx_robs_counter(task, LAGFX_ROBS_RENDER_CREATED); c[3] = lagfx_robs_counter(task, LAGFX_ROBS_RENDER_REBUILT_ROOT); c[4] = lagfx_robs_counter(task, LAGFX_ROBS_RENDER_REBUILT_ENTRY);
}
static void run(run_t *r, int kind, uint32_t operand, bool checks) {
    memset(r, 0, sizeof *r);
    set_checks(checks);
    set_mode(kind == K_TASK ? "task" : NULL);
    lagfx_protocol_t *p = mkroots();
    def_task(p, 1); def_task(p, 2);
    build_objects(); build_root2();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    render_exec(p, 1); render_exec(p, 2);
    read_rt(p, 2, r->pre_px2);
    assert(lagfx_a64_exec_task_census(p, 1, &r->pre1) && lagfx_a64_exec_task_census(p, 2, &r->pre2));
    assert(r->pre1.mirror >= 1 && r->pre1.render >= 1 && r->pre2.mirror >= 1 && r->pre2.render >= 1);
    if (operand != NO_DROP) { if (kind == K_DIRECT) lagfx_a64_exec_drop_task(p, operand); else cmd20(p, operand); }
    lagfx_a64_task_census_t d1, d2; assert(lagfx_a64_exec_task_census(p, 1, &d1) && lagfx_a64_exec_task_census(p, 2, &d2));
    cmd38(p, 2, ROOT2_PFN);
    assert(lagfx_protocol_find_task(p, 2)->root_page_pfn == ROOT2_PFN && lagfx_protocol_find_task(p, 1)->root_page_pfn == ROOT_PFN);
    assert(lagfx_a64_exec_task_census(p, 1, &r->c1) && lagfx_a64_exec_task_census(p, 2, &r->c2));
    assert(!memcmp(&d1, &r->c1, sizeof d1) && !memcmp(&d2, &r->c2, sizeof d2));   /* the REDEFINE itself drops nothing from the tables */
    uint32_t b[2][5]; counters(1, b[0]); counters(2, b[1]);
    render_exec(p, 2); render_exec(p, 1);
    uint32_t a[2][5]; counters(1, a[0]); counters(2, a[1]);
    for (int t = 0; t < 2; t++) for (int k = 0; k < 5; k++) r->reb[t][k] = a[t][k] - b[t][k];
    read_rt(p, 1, r->px[0]); read_rt(p, 2, r->px[1]);
    lagfx_a64_exec_free(p); unmk(p);
}
/* which tasks did the 0x20 change (census before vs. after the 0x20, before the REDEFINE: r->c* equal d*, see the assert in run()) */
static int dropped_mask(const run_t *r) { return (memcmp(&r->pre1, &r->c1, sizeof r->c1) ? 1 : 0) | (memcmp(&r->pre2, &r->c2, sizeof r->c2) ? 2 : 0); }
static bool same_run(const run_t *a, const run_t *b) { return !memcmp(a, b, sizeof *a); }

static uint32_t g_ref_old[NPIX], g_ref_new[NPIX];
/* task 1 stays on the old root (old picture is correct), task 2 moved to the new root (a new picture is correct, the old one would be stale) */
static const char *verdict(const uint32_t *px, int task) {
    const bool is_new = !memcmp(px, g_ref_new, sizeof g_ref_new), is_old = !memcmp(px, g_ref_old, sizeof g_ref_old);
    if (task == 1) return is_old ? "old-root(ok)" : is_new ? "NEW(wrong)" : "other";
    return is_new ? "new-root(ok)" : is_old ? "OLD(STALE)" : "other";
}
static void row(const char *mode, uint32_t op, bool checks, const run_t *r) {
    char opn[16]; if (op == NO_DROP) snprintf(opn, sizeof opn, "-"); else snprintf(opn, sizeof opn, "%u", op);
    printf("  %-8s op=%-2s checks=%-3s | dropped=%s | survive@REDEF t1 m%u/r%u/c%u t2 m%u/r%u/c%u | next exec t1 [mk%u mroot%u rk%u rroot%u rent%u] t2 [mk%u mroot%u rk%u rroot%u rent%u] | pixels t1=%s t2=%s\n",
           mode, opn, checks ? "ON" : "OFF", dropped_mask(r) == 0 ? "none" : dropped_mask(r) == 1 ? "t1" : dropped_mask(r) == 2 ? "t2" : "both",
           r->c1.mirror, r->c1.render, r->c1.compute, r->c2.mirror, r->c2.render, r->c2.compute,
           r->reb[0][0], r->reb[0][1], r->reb[0][2], r->reb[0][3], r->reb[0][4], r->reb[1][0], r->reb[1][1], r->reb[1][2], r->reb[1][3], r->reb[1][4],
           verdict(r->px[0], 1), verdict(r->px[1], 2));
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    remove(LOGF);
    setenv("LAGFX_LOG_FILE", LOGF, 1); setenv("LAGFX_LOG_LEVEL", "info", 1);
    unsetenv("LAGFX_CMD_FULL_AFTER_REDEFINE"); unsetenv("LAGFX_TASK_CENSUS");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
#ifdef LAGFX_HAVE_VULKAN
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);

    set_checks(true); set_mode(NULL);
    reference(ROOT_PFN, g_ref_old); reference(ROOT2_PFN, g_ref_new);
    assert(memcmp(g_ref_old, g_ref_new, sizeof g_ref_old) != 0);   /* the two address spaces really produce different pixels */
    puts("reference: old-root and new-root renders differ (big vs small triangle)");

    static run_t R[3][3][2];   /* [kind][operand index][checks ON=0 / OFF=1] */
    static const uint32_t OPS[3] = { 2, 5, NO_DROP };
    static const char *KN[3] = { "default", "task", "direct" };
    for (int c = 0; c < 2; c++) for (int o = 0; o < 3; o++) for (int k = 0; k < 3; k++) {
        const uint32_t op = OPS[o];
        /* DIRECT is the legacy model: the task id the default mode derives (operand >> 1) */
        run(&R[k][o][c], k, k == K_DIRECT && op != NO_DROP ? op >> 1 : op, c == 0);
    }

    puts("table: 0x20 {operand}, then 0x38 REDEFINE of task 2 onto the new root, then exec task 2 and task 1 (m/r/c = mirror/render/compute objects alive; mk/rk = created, mroot/rroot = rebuilt for a root change, rent = rebuilt for an entry change)");
    for (int c = 0; c < 2; c++) for (int o = 0; o < 3; o++) for (int k = 0; k < 2; k++) row(KN[k], OPS[o], c == 0, &R[k][o][c]);
    puts("  (default op=N is the direct legacy drop of task N>>1; task op=N is the direct drop of task N: compared below)");

    for (int c = 0; c < 2; c++) for (int o = 0; o < 3; o++) {
        const uint32_t op = OPS[o];
        for (int k = 0; k < 3; k++) {
            const run_t *r = &R[k][o][c];
            /* baseline: before anything, task 2 rendered the old-root picture */
            assert(!memcmp(r->pre_px2, g_ref_old, sizeof g_ref_old));
            /* exactly the expected task dropped by the 0x20, nothing else */
            int want = 0;
            if (op != NO_DROP) {
                uint32_t tid = k == K_TASK ? op : op >> 1;
                if (k == K_DIRECT) tid = op >> 1;   /* the R[K_DIRECT] runs were issued with op>>1 as the id */
                want = tid == 1 ? 1 : tid == 2 ? 2 : 0;
            }
            assert(dropped_mask(r) == want);
            if (op == 5 && k == K_TASK) assert(dropped_mask(r) == 0);   /* task 5 is not defined: ignored, no other task touched */
            /* checks ON: no stale pixel output in any mode */
            if (c == 0) { assert(!memcmp(r->px[1], g_ref_new, sizeof g_ref_new)); assert(!memcmp(r->px[0], g_ref_old, sizeof g_ref_old)); }
        }
        /* default == legacy direct drop of operand>>1 ; task == direct drop of operand (whole record: census, counters, pixels) */
        if (op != NO_DROP) {
            run_t tmp;
            run(&tmp, K_DIRECT, op >> 1, c == 0); assert(same_run(&R[K_DEFAULT][o][c], &tmp));
            run(&tmp, K_DIRECT, op, c == 0);      assert(same_run(&R[K_TASK][o][c], &tmp));
        } else assert(same_run(&R[K_DEFAULT][o][c], &R[K_TASK][o][c]));
    }
    puts("invariants hold: expected task only dropped; default == legacy direct drop(operand>>1); task == direct drop(operand); checks ON: task 2 == new-root reference, task 1 == old-root reference (no stale output)");

    /* do the two modes differ, measured: print per case */
    for (int c = 0; c < 2; c++) for (int o = 0; o < 3; o++)
        printf("  modes %s for op=%s checks=%s: census/counters %s, pixels %s\n", same_run(&R[K_DEFAULT][o][c], &R[K_TASK][o][c]) ? "IDENTICAL" : "DIFFER",
               OPS[o] == NO_DROP ? "-" : (OPS[o] == 2 ? "2" : "5"), c == 0 ? "ON" : "OFF",
               !memcmp(&R[K_DEFAULT][o][c], &R[K_TASK][o][c], offsetof(run_t, px)) ? "same" : "different",
               !memcmp(R[K_DEFAULT][o][c].px, R[K_TASK][o][c].px, sizeof R[0][0][0].px) ? "same" : "different");
    remove(LOGF);
    puts("PASS: drop operand x root change");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
