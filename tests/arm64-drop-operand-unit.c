/*
 * LAGFX_DROP_TASK_OPERAND (compute 0x20 drop-task-cache): A/B switch for the operand interpretation, on the REAL executor (harness: arm64-exec-run-unit.c, lavapipe).
 *   default / slot_shr1: task = operand >> 1 (unchanged);  task: task = operand. EXACTLY ONE task is dropped either way.
 * Checks: (1) operands 2,3,4,5,7 -> 1/2, 1/3, 2/4, 2/5, 3/7 in the two modes, every other task untouched; (2) the default (unset, "slot_shr1", an unknown value) is identical to the legacy
 * "slot >> 1" model; (3) a task that does not exist and an out-of-range id are ignored in both modes and told apart in the log; (4) tasks with the SAME refs have independent caches;
 * (5) a drop while the GPU still runs keeps the objects alive until the fence (deferred release); (6) default -> task -> default reproduces; (7) the diagnostic lines (g7-task-drop, drop_task_cache[...],
 * the 0x20 log line) name the task that was really dropped; (8) the REDEFINE scenario of the S26 log: 0x20 {2}, then the REDEFINE of task 2.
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

#define RUNC(p) ((p)->diag2.exec.run)
#define LOGF "/tmp/agentAI-drop-operand.log"
#define NT 6
static const uint32_t TASKS[NT] = { 1, 2, 3, 4, 5, 7 };

static char g_l[300][4300];
static int g_n;
static void sink(const char *l) { if (g_n < 300) snprintf(g_l[g_n++], sizeof g_l[0], "%s", l); }
static int findl(const char *needle) { for (int i = 0; i < g_n; i++) if (strstr(g_l[i], needle)) return i; return -1; }

typedef struct { lagfx_a64_task_census_t c[NT]; uint32_t live; uint64_t created, destroyed; } snap_t;
static void take(lagfx_protocol_t *p, snap_t *s) {
    memset(s, 0, sizeof *s);
    for (int i = 0; i < NT; i++) assert(lagfx_a64_exec_task_census(p, TASKS[i], &s->c[i]));
    lagfx_a64_exec_object_counts(p, &s->live, &s->created, &s->destroyed);
}
static bool same_task(const snap_t *a, const snap_t *b, int i) { return !memcmp(&a->c[i], &b->c[i], sizeof a->c[i]); }
static bool same_all(const snap_t *a, const snap_t *b) { return !memcmp(a, b, sizeof *a); }
static int idx(uint32_t task) { for (int i = 0; i < NT; i++) if (TASKS[i] == task) return i; return -1; }

static void set_mode(const char *v) { if (v) setenv("LAGFX_DROP_TASK_OPERAND", v, 1); else unsetenv("LAGFX_DROP_TASK_OPERAND"); }
static void render_exec(lagfx_protocol_t *p, uint32_t task) {
    static const double g[4] = { 0, 1, 0, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, task, cb_finish(), true);
}
/* a protocol whose mode is `mode`, tasks TASKS[] defined (same refs, same object table) and each executed once */
static lagfx_protocol_t *mkcase(const char *mode) {
    set_mode(mode);
    lagfx_robs_reset(); lagfx_robs_set_sink(sink); g_n = 0;
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    for (int i = 0; i < NT; i++) def_task(p, TASKS[i]);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    for (int i = 0; i < NT; i++) render_exec(p, TASKS[i]);
    return p;
}
static void cmd20(lagfx_protocol_t *p, uint32_t operand) { submit(p, 0x20, 0, &operand, 1); }
static void cmd38(lagfx_protocol_t *p, uint32_t task) { uint32_t w4[4] = { task << 1, 0, 0, ROOT_PFN }; submit(p, 0x38, 0, w4, 4); }

/* last "0x20 drop-task-cache" line of the library log */
typedef struct { bool found; uint32_t slot, task; int live; char operand[16], range[16]; } l20_t;
static l20_t last20(void) {
    l20_t r; memset(&r, 0, sizeof r);
    FILE *f = fopen(LOGF, "r"); if (!f) return r;
    static char line[4096], keep[4096]; keep[0] = 0;
    while (fgets(line, sizeof line, f)) if (strstr(line, "0x20 drop-task-cache ch=")) memcpy(keep, line, sizeof keep);
    fclose(f);
    const char *s = strstr(keep, "slot=");
    if (s && sscanf(s, "slot=%u task=%u live=%d operand=%15s range=%15s", &r.slot, &r.task, &r.live, r.operand, r.range) == 5) r.found = true;
    return r;
}
static int count_log(const char *needle) {
    int c = 0; FILE *f = fopen(LOGF, "r"); if (!f) return 0;
    static char line[4096]; while (fgets(line, sizeof line, f)) c += strstr(line, needle) != NULL;
    fclose(f); return c;
}

/* ---- (1)+(7): operand -> target, exactly one task dropped, the lines say so ---- */
static snap_t g_after[2][8];   /* [mode][operand] for the repeat check */
static void check_table(const char *mode, bool task_mode) {
    static const struct { uint32_t op, shr1, task; } T[] = { { 2, 1, 2 }, { 3, 1, 3 }, { 4, 2, 4 }, { 5, 2, 5 }, { 7, 3, 7 } };
    for (unsigned k = 0; k < sizeof T / sizeof T[0]; k++) {
        lagfx_protocol_t *p = mkcase(mode);
        snap_t b, a; take(p, &b);
        for (int i = 0; i < NT; i++) assert(b.c[i].mirror >= 1 && b.c[i].render >= 1);   /* every task built its own objects for the same refs */
        const uint32_t want = task_mode ? T[k].task : T[k].shr1;
        const int wi = idx(want); assert(wi >= 0);
        cmd20(p, T[k].op);
        take(p, &a);
        for (int i = 0; i < NT; i++) {
            if (i == wi) assert(a.c[i].mirror == 0 && a.c[i].render == 0 && a.c[i].compute == 0);                  /* the target: emptied */
            else assert(same_task(&b, &a, i));                                                                       /* ONE task only: every other task keeps its objects */
        }
        char exp[96]; snprintf(exp, sizeof exp, "g7-task-drop: slot=%u task=%u entry_live=1 ", T[k].op, want);
        assert(findl(exp) >= 0);
        l20_t l = last20();
        assert(l.found && l.slot == T[k].op && l.task == want && l.live == 1 && !strcmp(l.range, "ok") && !strcmp(l.operand, task_mode ? "task" : "slot_shr1"));
        printf("  mode=%-9s operand=%u -> task %u dropped (only it): %s\n", task_mode ? "task" : "slot_shr1", T[k].op, want, "ok");
        if (!task_mode || 1) g_after[task_mode][k] = a;
        lagfx_a64_exec_free(p); unmk(p);
    }
}

/* ---- (2): the default is bit-for-bit the legacy model; unset / slot_shr1 / unknown agree ---- */
static void check_default_identity(void) {
    const char *modes[] = { NULL, "slot_shr1", "bogus", "" };
    for (int m = 0; m < 4; m++) {
        for (unsigned k = 0; k < 5; k++) {
            static const uint32_t ops[] = { 2, 3, 4, 5, 7 };
            lagfx_protocol_t *p = mkcase(modes[m]);
            snap_t b, a, legacy; take(p, &b);
            cmd20(p, ops[k]); take(p, &a);
            /* the legacy model by hand: lagfx_a64_exec_drop_task(p, operand >> 1) on a twin protocol */
            lagfx_protocol_t *q = mkcase(NULL);
            lagfx_a64_exec_drop_task(q, ops[k] >> 1); take(q, &legacy);
            assert(same_all(&a, &legacy));
            assert(lagfx_drop_operand_mode(p) == LAGFX_DROP_OPERAND_SLOT_SHR1);
            lagfx_a64_exec_free(q); unmk(q); lagfx_a64_exec_free(p); unmk(p);
        }
    }
    puts("  default (unset / slot_shr1 / unknown / empty) == legacy slot>>1, all five operands: identical census and object counts");
}

/* ---- (3): non-existent task and out-of-range ids, both modes ---- */
static void check_missing_and_range(const char *mode, bool task_mode) {
    lagfx_protocol_t *p = mkcase(mode);
    snap_t b, a; take(p, &b);
    const uint32_t absent_op = task_mode ? 9u : 18u;      /* task 9: never defined (task 1..5, 7 are) */
    cmd20(p, absent_op); take(p, &a);
    assert(same_all(&b, &a));
    { l20_t l = last20(); assert(l.found && l.task == 9 && l.live == 0 && !strcmp(l.range, "ok")); }
    assert(findl("g7-task-drop: slot=") >= 0);
    /* in range for the default (operand 600 -> task 300) but out of range as a task id; 100000 is out of range in both */
    cmd20(p, 600); take(p, &a); assert(same_all(&b, &a));
    { l20_t l = last20(); assert(l.found && l.live == 0 && !strcmp(l.range, task_mode ? "out_of_range" : "ok") && l.task == (task_mode ? 600u : 300u)); }
    cmd20(p, 100000); take(p, &a); assert(same_all(&b, &a));
    { l20_t l = last20(); assert(l.found && l.live == 0 && !strcmp(l.range, "out_of_range") && l.task == (task_mode ? 100000u : 50000u)); }
    cmd20(p, 0xffffffffu); take(p, &a); assert(same_all(&b, &a));
    { l20_t l = last20(); assert(l.found && !strcmp(l.range, "out_of_range")); }
    /* the protocol still works: a real drop afterwards */
    cmd20(p, task_mode ? 7u : 14u); take(p, &a);
    assert(a.c[idx(7)].mirror == 0 && a.c[idx(7)].render == 0 && same_task(&b, &a, idx(1)) && same_task(&b, &a, idx(2)));
    printf("  mode=%-9s: absent task / out-of-range ids ignored (nothing changed), log tells live=0 and range=ok|out_of_range\n", task_mode ? "task" : "slot_shr1");
    lagfx_a64_exec_free(p); unmk(p);
}

/* ---- (5): a drop while the GPU is still busy parks the objects behind the fence (existing deferred path) ---- */
static void check_deferred(const char *mode, uint32_t operand, uint32_t target) {
    lagfx_protocol_t *p = mkcase(mode);
    snap_t b; take(p, &b);
    lagfx_vk_test_inject_fence_result(VK_TIMEOUT);
    render_exec(p, target);                       /* submitted, fence not signalled (the injected timeout stays until the 0x20 and the checks are done: nothing can complete the exec in between) */
    assert(RUNC(p).submit_pending == 1);
    cmd20(p, operand);
    assert(lagfx_a64_exec_deferred_count(p) >= 1);                       /* objects wait for the fence: not destroyed under the GPU */
    { char exp[64]; snprintf(exp, sizeof exp, "g7-task-drop: slot=%u task=%u ", operand, target); int i = findl(exp); assert(i >= 0 && !strstr(g_l[i], "mirror_frees_parked_until_fence=0 ") && strstr(g_l[i], "mirror_frees_done_now=0")); }   /* the mirror frees were parked, none done under the GPU */
    { lagfx_a64_task_census_t c; assert(lagfx_a64_exec_task_census(p, target, &c) && c.mirror == 0 && c.render == 0); }   /* gone from the tables ... */
    lagfx_vk_test_inject_fence_result(0x7fffffff);
    struct timespec ts = { 0, 2 * 1000000 };
    for (int i = 0; i < 2000 && lagfx_a64_exec_poll(p); i++) nanosleep(&ts, NULL);
    assert(lagfx_a64_exec_poll(p) == 0 && lagfx_a64_exec_deferred_count(p) == 0);   /* ... freed once the fence signalled */
    snap_t a; take(p, &a);
    for (int i = 0; i < NT; i++) if (TASKS[i] != target) assert(same_task(&b, &a, i));
    printf("  mode=%-9s operand=%u: task %u dropped while its exec was pending -> parked behind the fence (deferred_count>=1), released after the fence, other tasks untouched\n", mode ? mode : "(unset)", operand, target);
    lagfx_a64_exec_free(p); unmk(p);
}

/* ---- (8): the REDEFINE scenario: 0x20 {2}, then 0x38 REDEFINE of task 2, then both tasks run again ---- */
typedef struct { uint32_t t1_live_mirror, t1_live_render, t2_live_mirror, t2_live_render; uint32_t t1_rebuilt_mirror, t1_rebuilt_render, t2_rebuilt_mirror, t2_rebuilt_render; } redef_t;
static redef_t scenario_redef(const char *mode, bool task_mode) {
    lagfx_protocol_t *p = mkcase(mode);
    cmd20(p, 2);
    cmd38(p, 2);                                    /* the REDEFINE of task 2 (CmdDefineHostTask on an existing task: objects are not touched by it) */
    lagfx_a64_task_census_t c1, c2; assert(lagfx_a64_exec_task_census(p, 1, &c1) && lagfx_a64_exec_task_census(p, 2, &c2));
    redef_t r; memset(&r, 0, sizeof r);
    r.t1_live_mirror = c1.mirror; r.t1_live_render = c1.render; r.t2_live_mirror = c2.mirror; r.t2_live_render = c2.render;
    /* the census line of the REDEFINE reports the same survivors (and the command ring names the dropped task) */
    { char exp[64]; snprintf(exp, sizeof exp, "g7-task-drop: slot=2 task=%u ", task_mode ? 2u : 1u); assert(findl(exp) >= 0); }
    { int i = findl("g7-prestop-summary:"); assert(i >= 0);   /* its by_task[] counts the 0x20 under the task the handler dropped (and the 0x38 under task 2) */
      assert(strstr(g_l[i], task_mode ? "by_task[task2=2 " : "by_task[task1=1 task2=1 ")); }
    { int i = findl("g7-task-census: when=redefine"); assert(i >= 0); char exp[96]; snprintf(exp, sizeof exp, "task=2[entry=1"); assert(strstr(g_l[i], exp)); snprintf(exp, sizeof exp, "live_mirror=%u live_render=%u", c2.mirror, c2.render); assert(strstr(g_l[i], exp)); }
    uint32_t m1 = lagfx_robs_counter(1, LAGFX_ROBS_MIRROR_CREATED), r1 = lagfx_robs_counter(1, LAGFX_ROBS_RENDER_CREATED), m2 = lagfx_robs_counter(2, LAGFX_ROBS_MIRROR_CREATED), r2 = lagfx_robs_counter(2, LAGFX_ROBS_RENDER_CREATED);
    render_exec(p, 1); render_exec(p, 2);
    r.t1_rebuilt_mirror = lagfx_robs_counter(1, LAGFX_ROBS_MIRROR_CREATED) - m1; r.t1_rebuilt_render = lagfx_robs_counter(1, LAGFX_ROBS_RENDER_CREATED) - r1;
    r.t2_rebuilt_mirror = lagfx_robs_counter(2, LAGFX_ROBS_MIRROR_CREATED) - m2; r.t2_rebuilt_render = lagfx_robs_counter(2, LAGFX_ROBS_RENDER_CREATED) - r2;
    lagfx_a64_exec_free(p); unmk(p);
    return r;
}
static void print_redef(const char *name, const redef_t *r) {
    printf("  %-9s: survivors at REDEFINE of task 2: task1 mirror=%u render=%u, task2 mirror=%u render=%u | rebuilt by the next exec: task1 mirror=%u render=%u, task2 mirror=%u render=%u\n",
           name, r->t1_live_mirror, r->t1_live_render, r->t2_live_mirror, r->t2_live_render, r->t1_rebuilt_mirror, r->t1_rebuilt_render, r->t2_rebuilt_mirror, r->t2_rebuilt_render);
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

    puts("(1)/(7) operand -> target task, one task only, lines agree");
    check_table(NULL, false);
    check_table("slot_shr1", false);
    check_table("task", true);
    /* the same operand picks a different task in the two modes: 2 -> 1 / 2 (the S26 case) */
    { snap_t *d = &g_after[0][0], *t = &g_after[1][0]; assert(!same_all(d, t)); }

    puts("(2) default identity");
    check_default_identity();

    puts("(3) absent task / range");
    check_missing_and_range(NULL, false);
    check_missing_and_range("task", true);

    puts("(4) tasks with the same refs have independent caches: covered by (1) for render + mirror objects (every other task keeps its census with the same refs) and by arm64-drop-operand-compute-unit for the compute kernel cache");

    puts("(5) deferred release");
    check_deferred(NULL, 2, 1);          /* default: operand 2 -> task 1 */
    check_deferred("task", 1, 1);        /* task:    operand 1 -> task 1 */

    puts("(6) restore: default -> task -> default");
    {
        redef_t d1 = scenario_redef(NULL, false);
        redef_t t1 = scenario_redef("task", true);
        redef_t d2 = scenario_redef(NULL, false);
        redef_t d3 = scenario_redef("slot_shr1", false);
        assert(!memcmp(&d1, &d2, sizeof d1) && !memcmp(&d1, &d3, sizeof d1) && memcmp(&d1, &t1, sizeof d1));
        puts("(8) REDEFINE scenario (0x20 {2}, then REDEFINE of task 2, then both tasks execute):");
        print_redef("default", &d1); print_redef("task", &t1);
        /* default: task 1's cache emptied, task 2's objects SURVIVE the REDEFINE and are reused (nothing rebuilt); task: the reverse */
        assert(d1.t1_live_mirror == 0 && d1.t1_live_render == 0 && d1.t2_live_mirror > 0 && d1.t2_live_render > 0);
        assert(d1.t2_rebuilt_mirror == 0 && d1.t2_rebuilt_render == 0 && d1.t1_rebuilt_mirror > 0 && d1.t1_rebuilt_render > 0);
        assert(t1.t2_live_mirror == 0 && t1.t2_live_render == 0 && t1.t1_live_mirror > 0 && t1.t1_live_render > 0);
        assert(t1.t2_rebuilt_mirror > 0 && t1.t2_rebuilt_render > 0 && t1.t1_rebuilt_mirror == 0 && t1.t1_rebuilt_render == 0);
    }

    /* library log: one interpretation line per protocol, one warning for the unknown value (a protocol made with "bogus" and two 0x20) */
    {
        const int w0 = count_log("LAGFX_DROP_TASK_OPERAND=\"bogus\" is not slot_shr1|task");
        lagfx_protocol_t *p = mkcase("bogus"); cmd20(p, 2); cmd20(p, 4);
        assert(count_log("LAGFX_DROP_TASK_OPERAND=\"bogus\" is not slot_shr1|task") == w0 + 1);
        l20_t l = last20(); assert(l.found && l.task == 2 && !strcmp(l.operand, "slot_shr1"));
        assert(count_log("operand interpretation: operand=task") >= 1 && count_log("operand interpretation: operand=slot_shr1") >= 1);
        lagfx_a64_exec_free(p); unmk(p);
        puts("(1) unknown value: default behaviour, exactly one warning");
    }
    remove(LOGF);
    puts("PASS: LAGFX_DROP_TASK_OPERAND: default unchanged, task mode drops exactly the named task, lines agree, deferred release kept, REDEFINE scenario differs as modelled");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
