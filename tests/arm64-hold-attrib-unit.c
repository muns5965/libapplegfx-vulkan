/* Hold ledger attribution (src/protocol/arm64_hold.[ch]): every call accumulated regardless of the slow threshold, capture-hook sub-phases are EXCLUSIVE (no double counting, sum == span),
 * the library entry points report time outside the drains nested in them, the summary line keeps its old fields and appends the new ones. Pure: explicit clock values, no log file needed.
 * Scope: host only (no device). Mutation checks: scripts in the agent notes (tests/arm64-hold-attrib-unit.c is built against a mutated copy of arm64_hold.c). */
#include "protocol/arm64_hold.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define MS 1000000ull
#define S  1000000000ull

static uint64_t capsum(const lagfx_hold_stats_t *s, int role) { uint64_t t = 0; for (int i = 0; i < LAGFX_CAPSUB_COUNT; i++) t += s->cap_ns[role][i]; return t; }

int main(void) {
    setenv("LAGFX_LOG_FILE", "/tmp/agentE4/hold-attrib.log", 1);
    setenv("LAGFX_SLOW_MS", "20", 1);
    lagfx_hold_reset();
    lagfx_hold_stats_t st;

    /* 1. EVERY call is accumulated, also those far below the 20 ms threshold (only the g7-gpu-slow line is thresholded) */
    for (int i = 0; i < 1000; i++) lagfx_hold_note_dur(LAGFX_HOLD_F_HOOK, 3 * MS, 0, 1 * S);   /* 1000 calls of 3 ms: none slow */
    lagfx_hold_note_dur(LAGFX_HOLD_F_HOOK, 4000 * MS, 0, 1 * S);                                /* one 4 s call */
    lagfx_hold_get(&st);
    assert(st.ph[LAGFX_HOLD_F_HOOK].n == 1001 && st.ph[LAGFX_HOLD_F_HOOK].total_ns == 1000 * 3 * MS + 4000 * MS && st.ph[LAGFX_HOLD_F_HOOK].max_ns == 4000 * MS);
    assert(st.ph[LAGFX_HOLD_F_HOOK].slow_n == 1);

    /* 2. the slow-line cap hides calls from the log but never from the counters; the summary says so */
    lagfx_hold_reset();
    setenv("LAGFX_SLOW_MS", "1", 1);
    lagfx_hold_reset();
    for (int i = 0; i < 130; i++) lagfx_hold_note_dur(LAGFX_HOLD_F_HOOK, 50 * MS, 0, 1 * S);
    lagfx_hold_get(&st);
    assert(st.ph[LAGFX_HOLD_F_HOOK].n == 130 && st.ph[LAGFX_HOLD_F_HOOK].total_ns == 130 * 50 * MS);   /* all calls counted */
    assert(st.slow_lines == 130 && st.slow_suppressed == 30);
    lagfx_hold_stats_t zero; memset(&zero, 0, sizeof zero);
    char line[4096];
    int len = lagfx_hold_format(line, sizeof line, &st, &zero, 10.0);
    assert(len > 0 && (size_t)len < sizeof line && strstr(line, "slow_lines=130 slow_suppressed=30"));
    setenv("LAGFX_SLOW_MS", "20", 1);
    lagfx_hold_reset();

    /* 3. capture hook sub-phases: exclusive. Timeline (ns offsets): open@0, enter HASH@10, enter BLOB_IO@20 (nested), leave@50, leave@60, enter FOCUS@70, leave@100, close@120.
     *    self = 0..10 + 60..70 + 100..120 = 40; hash = 10..20 + 50..60 = 20; blob_io = 20..50 = 30; focus = 70..100 = 30; sum = 120 = the span (nothing counted twice, nothing lost). */
    lagfx_capsub_open_at(0, 1000);
    lagfx_capsub_enter_at(LAGFX_CAPSUB_HASH, 1010);
    lagfx_capsub_enter_at(LAGFX_CAPSUB_BLOB_IO, 1020);
    lagfx_capsub_bytes(LAGFX_CAPSUB_BLOB_IO, 4096);
    lagfx_capsub_leave_at(1050);
    lagfx_capsub_leave_at(1060);
    lagfx_capsub_enter_at(LAGFX_CAPSUB_FOCUS, 1070);
    lagfx_capsub_leave_at(1100);
    lagfx_capsub_close_at(1120);
    lagfx_hold_get(&st);
    assert(st.cap_ns[0][LAGFX_CAPSUB_SELF] == 40 && st.cap_ns[0][LAGFX_CAPSUB_HASH] == 20 && st.cap_ns[0][LAGFX_CAPSUB_BLOB_IO] == 30 && st.cap_ns[0][LAGFX_CAPSUB_FOCUS] == 30);
    assert(capsum(&st, 0) == 120 && capsum(&st, 1) == 0);
    assert(st.cap_n[0][LAGFX_CAPSUB_HASH] == 1 && st.cap_n[0][LAGFX_CAPSUB_BLOB_IO] == 1 && st.cap_n[0][LAGFX_CAPSUB_SELF] == 1);
    assert(st.cap_bytes[0][LAGFX_CAPSUB_BLOB_IO] == 4096 && st.cap_bytes[0][LAGFX_CAPSUB_HASH] == 0);

    /* 4. outside an open bracket the probes do nothing; a leave without enter is ignored; a nested open is ignored; role 1 accumulates separately */
    lagfx_capsub_enter_at(LAGFX_CAPSUB_PNG, 2000); lagfx_capsub_leave_at(2100); lagfx_capsub_bytes(LAGFX_CAPSUB_BLOB_IO, 77);
    lagfx_hold_get(&st);
    assert(st.cap_ns[0][LAGFX_CAPSUB_PNG] == 0 && st.cap_n[0][LAGFX_CAPSUB_PNG] == 0 && st.cap_bytes[0][LAGFX_CAPSUB_BLOB_IO] == 4096);
    lagfx_capsub_open_at(1, 5000);
    lagfx_capsub_open_at(0, 5005);          /* nested: ignored, the outer role stays */
    lagfx_capsub_leave_at(5010);            /* leave without enter: ignored */
    lagfx_capsub_enter_at(LAGFX_CAPSUB_PNG, 5020);
    lagfx_capsub_leave_at(5070);
    lagfx_capsub_close_at(5100);
    lagfx_hold_get(&st);
    assert(st.cap_ns[1][LAGFX_CAPSUB_PNG] == 50 && st.cap_ns[1][LAGFX_CAPSUB_SELF] == 50 && capsum(&st, 1) == 100 && capsum(&st, 0) == 120);

    /* 5. library entry points: time minus the nested outermost drains is `outside_drain`; nested entries are ignored */
    lagfx_hold_reset();
    uint64_t t0 = lagfx_api_enter_at(10 * S);
    assert(t0 != 0);
    assert(lagfx_api_enter_at(10 * S + 5) == 0);                     /* a poll made inside the mmio write */
    lagfx_api_leave_at(LAGFX_API_POLL, 0, 10 * S + 6);               /* its leave (t0 == 0) records nothing */
    lagfx_hold_note_dur(LAGFX_HOLD_DRAIN, 30 * MS, 0, 10 * S + 40 * MS);   /* the outermost drain inside the call */
    lagfx_api_leave_at(LAGFX_API_MMIO_W, t0, 10 * S + 100 * MS);
    t0 = lagfx_api_enter_at(20 * S);                                  /* a call without any drain: everything is outside */
    lagfx_api_leave_at(LAGFX_API_MMIO_W, t0, 20 * S + 7 * MS);
    lagfx_hold_note_dur(LAGFX_HOLD_DRAIN, 9 * MS, 0, 30 * S);          /* a drain outside any entry point must not leak into the next one */
    t0 = lagfx_api_enter_at(40 * S);
    lagfx_api_leave_at(LAGFX_API_MMIO_R, t0, 40 * S + 2 * MS);
    lagfx_hold_get(&st);
    assert(st.api_n[LAGFX_API_MMIO_W] == 2 && st.api_ns[LAGFX_API_MMIO_W] == 107 * MS && st.api_max_ns[LAGFX_API_MMIO_W] == 100 * MS);
    assert(st.api_outside_ns[LAGFX_API_MMIO_W] == 70 * MS + 7 * MS);
    assert(st.api_n[LAGFX_API_MMIO_R] == 1 && st.api_outside_ns[LAGFX_API_MMIO_R] == 2 * MS && st.api_n[LAGFX_API_POLL] == 0);
    assert(st.ph[LAGFX_HOLD_DRAIN].n == 2);   /* the existing counters are untouched by the api ledger */

    /* 6. the summary: old fields first and unchanged, new fields appended after drain_sub; window deltas; truncation is safe */
    lagfx_hold_reset();
    lagfx_hold_stats_t a, b;
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
    a.ph[LAGFX_HOLD_DRAIN].n = 7, a.ph[LAGFX_HOLD_DRAIN].total_ns = 21 * MS, a.ph[LAGFX_HOLD_DRAIN].max_ns = 9 * MS;
    b.ph[LAGFX_HOLD_DRAIN].n = 2, b.ph[LAGFX_HOLD_DRAIN].total_ns = 6 * MS;
    a.api_wired = 1u << LAGFX_API_MMIO_W;   /* only mmio_w has a call site in this synthetic build */
    a.api_n[LAGFX_API_MMIO_W] = 5, a.api_ns[LAGFX_API_MMIO_W] = 50 * MS, a.api_max_ns[LAGFX_API_MMIO_W] = 20 * MS, a.api_outside_ns[LAGFX_API_MMIO_W] = 12 * MS;
    b.api_n[LAGFX_API_MMIO_W] = 1, b.api_ns[LAGFX_API_MMIO_W] = 10 * MS, b.api_outside_ns[LAGFX_API_MMIO_W] = 2 * MS;
    a.cap_ns[0][LAGFX_CAPSUB_HASH] = 8 * MS, a.cap_n[0][LAGFX_CAPSUB_HASH] = 4; a.cap_ns[1][LAGFX_CAPSUB_BLOB_IO] = 3 * MS, a.cap_n[1][LAGFX_CAPSUB_BLOB_IO] = 2, a.cap_bytes[1][LAGFX_CAPSUB_BLOB_IO] = 2u << 20;
    a.capq[LAGFX_CAPQ_DROP_JOBS] = 3, a.capq[LAGFX_CAPQ_BYTES_MAX] = 777, b.capq[LAGFX_CAPQ_DROP_JOBS] = 1, b.capq[LAGFX_CAPQ_BYTES_MAX] = 100;
    len = lagfx_hold_format(line, sizeof line, &a, &b, 10.0);
    assert(len > 0 && (size_t)len < sizeof line);
    const char *old = strstr(line, "drain[n=5 ms=15.0 max=9.0 slow=0]"), *sub = strstr(line, " drain_sub(exclusive, sum+other=drain)["), *oth = sub ? strstr(sub, " other=") : NULL;
    const char *api = strstr(line, " api("), *hook = strstr(line, " cap_hook("), *wk = strstr(line, " cap_worker("), *cq = strstr(line, " capq[");
    assert(old && sub && oth && api && hook && wk && cq);
    assert(old < sub && sub < oth && oth < api && api < hook && hook < wk && wk < cq);                                   /* old fields first, appended ones after */
    assert(strstr(api, "mmio_w[n=4 ms=40.0 max=20.0 outside_drain_ms=10.0]"));
    assert(strstr(api, "mmio_r[unwired]") && strstr(api, "poll[unwired]") && strstr(api, "lock_wait[unwired]"));   /* never a fake 0 */
    assert(!strstr(api, "mmio_r[n="));
    assert(strstr(hook, "hash=8.0(n=4)") && strstr(wk, "blob_io=3.0(n=2 mb=2.0)"));
    assert(strstr(cq, "drop_jobs=2") && strstr(cq, "bytes_max=777"));                                                    /* sums per window, *_max cumulative */
    char tiny[64];
    len = lagfx_hold_format(tiny, sizeof tiny, &a, &b, 10.0);
    assert(len > 0 && strlen(tiny) < sizeof tiny);

    /* 6b. wired flags come from lagfx_api_register; a registered kind prints numbers (also when idle: a real 0) */
    lagfx_hold_reset();
    lagfx_api_register(LAGFX_API_MMIO_R); lagfx_api_register(LAGFX_API_POLL);
    lagfx_hold_get(&st);
    assert(st.api_wired == ((1u << LAGFX_API_MMIO_R) | (1u << LAGFX_API_POLL)));
    len = lagfx_hold_format(line, sizeof line, &st, &zero, 10.0);
    assert(strstr(line, "mmio_r[n=0 ms=0.0") && strstr(line, "poll[n=0 ms=0.0") && strstr(line, "mmio_w[unwired]") && strstr(line, "lock_wait[unwired]"));

    /* 6c. exec_finish by origin: f_hook / x_finish totals are the SUM of the two origins (nothing counted twice) */
    lagfx_hold_reset();
    lagfx_hold_finish_origin(LAGFX_FIN_EXEC_END, 5 * MS, 7 * MS); lagfx_hold_finish_origin(LAGFX_FIN_EXEC_END, 5 * MS, 7 * MS); lagfx_hold_finish_origin(LAGFX_FIN_POLL, 100 * MS, 120 * MS); lagfx_hold_finish_origin(7, 1, 1);
    lagfx_hold_get(&st);
    assert(st.fin_n[0] == 2 && st.fin_hook_ns[0] == 10 * MS && st.fin_ns[0] == 14 * MS && st.fin_n[1] == 1 && st.fin_hook_ns[1] == 100 * MS && st.fin_ns[1] == 120 * MS);
    len = lagfx_hold_format(line, sizeof line, &st, &zero, 10.0);
    assert(strstr(line, "finish_by_origin(exec_end: inside exec_end; poll: not)[exec_end[n=2 f_hook_ms=10.0 finish_ms=14.0] poll[n=1 f_hook_ms=100.0 finish_ms=120.0]]"));

    /* 7. names */
    assert(!strcmp(lagfx_capsub_name(LAGFX_CAPSUB_BLOB_IO), "blob_io") && !strcmp(lagfx_api_name(LAGFX_API_LOCK_WAIT), "lock_wait") && !strcmp(lagfx_capq_name(LAGFX_CAPQ_DROP_BYTES), "drop_bytes"));
    assert(lagfx_capsub_name((lagfx_capsub_t)99)[0] == '?' && lagfx_api_name((lagfx_api_t)99)[0] == '?');

    puts("arm64-hold-attrib-unit: OK");
    return 0;
}
