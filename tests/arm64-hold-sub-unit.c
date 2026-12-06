/* Drain sub-phases of the hold ledger (src/protocol/arm64_hold.[ch]): exclusive (self) time, nesting is not double counted, sum <= drain, other = drain - sum,
 * probes outside a drain are no-ops, unbalanced enter/leave is harmless, depth overflow, scope guard on early returns, the summary line. CPU only. SPDX-License-Identifier: MIT */
#include "protocol/arm64_hold.h"
#include "common/log.h"
#include <stdlib.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define MS 1000000ull

static uint64_t sub_sum(const lagfx_hold_stats_t *s) { uint64_t t = 0; for (int i = 0; i < LAGFX_SUB_COUNT; i++) t += s->sub_ns[i]; return t; }

static int early_return_probe(int bail) {
    LAGFX_SUB_GUARD(LAGFX_SUB_RECORD);
    if (bail) return 1;   /* the guard must close the sub-phase here too */
    usleep(2000);
    return 0;
}

int main(void) {
    lagfx_hold_stats_t st;
    char line[2048];

    /* 1. nesting with the explicit-clock seam: decode 10..60 with gmem 20..30 and desc 35..55 (fb 40..50 inside desc) */
    lagfx_hold_reset();
    lagfx_sub_drain_begin_at(0);
    lagfx_sub_enter_at(LAGFX_SUB_DECODE, 10 * MS);
    lagfx_sub_enter_at(LAGFX_SUB_GMEM, 20 * MS);
    lagfx_sub_leave_at(30 * MS);
    lagfx_sub_enter_at(LAGFX_SUB_DESC, 35 * MS);
    lagfx_sub_enter_at(LAGFX_SUB_FB, 40 * MS);
    lagfx_sub_leave_at(50 * MS);
    lagfx_sub_leave_at(55 * MS);
    lagfx_sub_leave_at(60 * MS);
    lagfx_sub_drain_end_at(100 * MS);
    lagfx_hold_note_dur(LAGFX_HOLD_DRAIN, 100 * MS, 0, 1000 * MS);
    lagfx_hold_get(&st);
    assert(st.sub_ns[LAGFX_SUB_DECODE] == 20 * MS);   /* 10..20, 30..35, 55..60: self time only */
    assert(st.sub_ns[LAGFX_SUB_GMEM] == 10 * MS);
    assert(st.sub_ns[LAGFX_SUB_DESC] == 10 * MS);     /* 35..40 and 50..55: the fb part is not in here */
    assert(st.sub_ns[LAGFX_SUB_FB] == 10 * MS);
    assert(st.sub_ns[LAGFX_SUB_RECORD] == 0 && st.sub_ns[LAGFX_SUB_LOG] == 0 && st.sub_ns[LAGFX_SUB_SYNC] == 0 && st.sub_ns[LAGFX_SUB_EXEC_END] == 0);
    assert(sub_sum(&st) == 50 * MS);                  /* = the wall span 10..60 exactly: no double counting */
    assert(sub_sum(&st) <= st.ph[LAGFX_HOLD_DRAIN].total_ns);
    assert(st.sub_n[LAGFX_SUB_GMEM] == 1 && st.sub_n[LAGFX_SUB_DECODE] == 1);

    /* 2. the summary line: sub-phases + other = drain - sum (50 ms) */
    lagfx_hold_stats_t zero; memset(&zero, 0, sizeof zero);
    int n = lagfx_hold_format(line, sizeof line, &st, &zero, 10.0);
    assert(n > 0 && (size_t)n < sizeof line);
    assert(strstr(line, "drain_sub(exclusive") && strstr(line, "decode=20.0(n=1)") && strstr(line, "gmem=10.0(n=1)") && strstr(line, "desc=10.0(n=1)") && strstr(line, "fb=10.0(n=1)"));
    assert(strstr(line, "other=50.0]"));

    /* 3. outside a drain the probes do nothing (poll path, tests of other code) */
    lagfx_hold_reset();
    lagfx_sub_enter_at(LAGFX_SUB_SYNC, 1 * MS);
    lagfx_sub_leave_at(9 * MS);
    lagfx_sub_enter(LAGFX_SUB_SYNC); lagfx_sub_leave();
    lagfx_hold_get(&st);
    assert(sub_sum(&st) == 0 && st.sub_n[LAGFX_SUB_SYNC] == 0);

    /* 4. an unbalanced leave is ignored; an enter left open when the drain ends is charged up to the end, never beyond it */
    lagfx_hold_reset();
    lagfx_sub_drain_begin_at(0);
    lagfx_sub_leave_at(5 * MS);                        /* nothing open */
    lagfx_sub_enter_at(LAGFX_SUB_RECORD, 10 * MS);
    lagfx_sub_drain_end_at(30 * MS);                   /* RECORD never left */
    lagfx_sub_enter_at(LAGFX_SUB_RECORD, 40 * MS);     /* drain over: ignored */
    lagfx_sub_leave_at(90 * MS);
    lagfx_hold_get(&st);
    assert(st.sub_ns[LAGFX_SUB_RECORD] == 20 * MS && sub_sum(&st) == 20 * MS);

    /* 5. depth overflow (32 nested) stays balanced: time stays with the deepest recorded phase, sum still exact */
    lagfx_hold_reset();
    lagfx_sub_drain_begin_at(0);
    for (int i = 0; i < 32; i++) lagfx_sub_enter_at(LAGFX_SUB_DECODE, (uint64_t)(i + 1) * MS);
    for (int i = 0; i < 32; i++) lagfx_sub_leave_at((uint64_t)(100 + i) * MS);
    lagfx_sub_drain_end_at(200 * MS);
    lagfx_hold_get(&st);
    assert(sub_sum(&st) == (131 - 1) * MS);            /* 1..131 ms */
    assert(st.sub_n[LAGFX_SUB_DECODE] == 16);          /* only 16 levels are tracked */

    /* 6. real clock: nested sleeps; the sum never exceeds the drain wall time measured around them, and the scope guard closes on an early return */
    lagfx_hold_reset();
    uint64_t t0 = lagfx_hold_now_ns();
    lagfx_sub_drain_begin();
    lagfx_sub_enter(LAGFX_SUB_DECODE);
    usleep(3000);
    lagfx_sub_enter(LAGFX_SUB_GMEM); usleep(3000); lagfx_sub_leave();
    assert(early_return_probe(1) == 1);
    assert(early_return_probe(0) == 0);
    int v = LAGFX_SUB_CALL(LAGFX_SUB_SYNC, (usleep(2000), 7));
    assert(v == 7);
    LAGFX_SUB_VOID(LAGFX_SUB_FB, usleep(1000));
    usleep(1000);                                      /* decode again (the guard / call forms returned to it) */
    lagfx_sub_leave();
    usleep(2000);                                      /* in the drain, in no sub-phase: "other" */
    lagfx_sub_drain_end();
    lagfx_hold_note(LAGFX_HOLD_DRAIN, t0, 0);
    lagfx_hold_get(&st);
    assert(st.sub_ns[LAGFX_SUB_GMEM] >= 3 * MS && st.sub_ns[LAGFX_SUB_DECODE] >= 4 * MS && st.sub_ns[LAGFX_SUB_RECORD] >= 2 * MS && st.sub_ns[LAGFX_SUB_SYNC] >= 2 * MS && st.sub_ns[LAGFX_SUB_FB] >= 1 * MS);
    assert(sub_sum(&st) <= st.ph[LAGFX_HOLD_DRAIN].total_ns);
    assert(st.ph[LAGFX_HOLD_DRAIN].total_ns - sub_sum(&st) >= 2 * MS);   /* other >= the 2 ms slept outside any sub-phase */
    assert(st.sub_n[LAGFX_SUB_RECORD] == 2);

    /* 7. overhead of one enter/leave pair stays small (clock read each) */
    lagfx_hold_reset();
    lagfx_sub_drain_begin();
    uint64_t a = lagfx_hold_now_ns();
    for (int i = 0; i < 100000; i++) { lagfx_sub_enter(LAGFX_SUB_GMEM); lagfx_sub_leave(); }
    uint64_t b = lagfx_hold_now_ns();
    lagfx_sub_drain_end();
    printf("sub enter+leave: %.0f ns per pair\n", (double)(b - a) / 100000.0);
    assert((b - a) / 100000ull < 5000ull);

    /* 8. a log line written inside a drain is charged to the "log" sub-phase (device.c wraps the write + fflush) */
    {
        char lf[128]; snprintf(lf, sizeof lf, "/tmp/arm64-hold-sub-unit-%d.log", (int)getpid());
        remove(lf); setenv("LAGFX_LOG_FILE", lf, 1); setenv("LAGFX_LOG_LEVEL", "info", 1);
        lagfx_hold_reset();
        lagfx_sub_drain_begin();
        lagfx_sub_enter(LAGFX_SUB_DECODE);
        for (int i = 0; i < 20; i++) LAGFX_LOG("sub-unit log line %d", i);
        lagfx_sub_leave();
        lagfx_sub_drain_end();
        lagfx_hold_get(&st);
        assert(st.sub_n[LAGFX_SUB_LOG] == 20 && st.sub_ns[LAGFX_SUB_LOG] > 0);
        remove(lf);
    }

    printf("arm64-hold-sub-unit: ok\n");
    return 0;
}
