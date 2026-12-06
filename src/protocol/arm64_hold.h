/*
 * libapplegfx-vulkan — time spent inside the library per call site ("hold ledger")
 * src/protocol/arm64_hold.h
 *
 * Why: the shell calls the library with its own device lock held (include/libapplegfx-vulkan.h: "under the BQL"). Every microsecond a call spends here
 * is a microsecond a guest CPU that touches the same device waits (Henge log: "wd: dev_lock ... wmax_ms", "device lock N/s P%"). The shell can see the
 * wait but not WHO held the lock; this ledger names the library phases (measured with CLOCK_MONOTONIC around the call, so it includes any wait inside
 * it: fence waits, driver pipeline compilation, guest-memory copies, logging).
 *
 * Phases are NESTED, not disjoint: DRAIN contains EXEC_END, RESOLVE, PIPE_BUILD, PIPE_FAIL; do not add them up.
 *
 * Output (no behaviour change, no new env var needed):
 *   - "g7-gpu-slow: phase=<name> ms=<x> ..." (WARN, at most 100 lines) when ONE call of a phase takes >= LAGFX_SLOW_MS (default 20; 0 = off);
 *   - "g7-gpu-hold: win=<s> drain[n= ms= max=] ..." (INFO) at most once per 10 s, only if something was recorded in that window, so it lines up with
 *     the shell's 10 s watchdog windows. Idle = no lines.
 *   - the same line ends with drain_sub(exclusive, sum+other=drain)[decode sync record desc fb gmem log exec_end other] in ms: EXCLUSIVE self time of the work inside the
 *     outermost drain (see lagfx_sub_phase_t); other = drain - sum. The nested counters above (exec_end, resolve, ...) keep their meaning.
 * Thread-safety: relaxed atomics; counters may be read while being updated (monotonic, each field individually consistent).
 * SPDX-License-Identifier: MIT
 */
#ifndef LIBAPPLEGFX_PROTOCOL_ARM64_HOLD_H
#define LIBAPPLEGFX_PROTOCOL_ARM64_HOLD_H

#include <stdint.h>
#include <stddef.h>

typedef enum {
    LAGFX_HOLD_DRAIN = 0,    /* outermost channel_compute_dispatcher_drain (everything one doorbell makes the library do on the compute rings) */
    LAGFX_HOLD_POLL,         /* lagfx_arm64_poll_completions (doorbell reads and the shell's timer) */
    LAGFX_HOLD_EXEC_END,     /* lagfx_a64_exec_end: submit + bounded fence wait + flag-4 / write-back copies into guest memory (bytes = written back) */
    LAGFX_HOLD_RESOLVE,      /* pipeline object creation: guest reads + AIR->SPIR-V for both stages + module creation */
    LAGFX_HOLD_PIPE_BUILD,   /* lagfx_pipeline_build that succeeded (driver compile) */
    LAGFX_HOLD_PIPE_FAIL,    /* lagfx_pipeline_build that failed (driver compile + failure diagnostics: bundle, matrix, reduce when enabled) */
    LAGFX_HOLD_X_SUBMIT,     /* inside exec_end: vkEndCommandBuffer + fence create + vkQueueSubmit (a queue mutex / driver stall shows here) */
    LAGFX_HOLD_X_WAIT,       /* inside exec_end: the bounded fence wait (GPU execution time the lock is held across) */
    LAGFX_HOLD_X_FINISH,     /* inside exec_end: after the fence: write-backs into guest memory, capture hooks, object retirement (bytes = written back) */
    LAGFX_HOLD_F_WB,         /* inside x_finish: the write-back loop into guest memory (surface xfer + linear/texture downloads; bytes = written back) */
    LAGFX_HOLD_F_HOOK,       /* inside x_finish: capture hook (snapshots readable) */
    LAGFX_HOLD_F_FREE,       /* inside x_finish: exec_free + dead_flush (object retirement) */
    LAGFX_HOLD_COUNT
} lagfx_hold_phase_t;

/* Drain sub-phases: EXCLUSIVE ("self") time of the work one outermost drain does, so they never overlap each other and their sum is <= the drain total.
 * While a sub-phase runs inside another one (guest read inside decode, framebuffer inside record ...) the outer one is paused, so every nanosecond of a drain
 * belongs to exactly one sub-phase or to "other" (= drain - sum, computed by the formatter; ring bookkeeping, logging, completion polls, barrier handling).
 * Only the thread that is inside an outermost drain accumulates (the probes are no-ops elsewhere, e.g. the poll path). Cost: one clock read per enter/leave, no locks. */
typedef enum {
    LAGFX_SUB_DECODE = 0,    /* command parsing / inner-record walking: the base of every dispatched command, minus whatever runs nested below */
    LAGFX_SUB_SYNC,          /* resource mirror: exec begin (flag 0x01/0x02 uploads, mirror object creation), sampled-texture prepare, linear sync, target begin/end, blit segments */
    LAGFX_SUB_RECORD,        /* Metal-shape -> Vulkan command recording (render_tag / inner dispatch), minus nested descriptor / fb / sync / guest-read work */
    LAGFX_SUB_DESC,          /* pipeline resolution / build + descriptor set building and binding (prepare_pipeline, bind_descriptors) */
    LAGFX_SUB_FB,            /* render pass + framebuffer begin (lagfx_translate_render_begin_fmt: render-pass cache, vkCreateFramebuffer) */
    LAGFX_SUB_GMEM,          /* guest memory reads: ring descriptor / header / body, task page-table walks and task reads */
    LAGFX_SUB_LOG,           /* log lines: formatting + the write + the fflush each line gets (device.c); large when LAGFX_LOG_LEVEL=trace/info writes to a file */
    LAGFX_SUB_EXEC_END,      /* lagfx_a64_exec_end: submit + bounded fence wait + write-back + retirement (same span as the nested exec_end counter, less any nested sub-phase) */
    LAGFX_SUB_COUNT
} lagfx_sub_phase_t;

typedef struct { uint64_t n, total_ns, max_ns, slow_n, bytes; } lagfx_hold_cell_t;
typedef struct { lagfx_hold_cell_t ph[LAGFX_HOLD_COUNT]; uint64_t sub_n[LAGFX_SUB_COUNT], sub_ns[LAGFX_SUB_COUNT]; uint64_t slow_lines, slow_suppressed, summaries; } lagfx_hold_stats_t;

const char *lagfx_sub_name(lagfx_sub_phase_t s);
/* The outermost drain brackets its work with begin/end (begin right after the drain's own t0, end right before its lagfx_hold_note). */
void lagfx_sub_drain_begin(void);
void lagfx_sub_drain_end(void);
void lagfx_sub_enter(lagfx_sub_phase_t s);   /* push: the running sub-phase (if any) is paused */
void lagfx_sub_leave(void);                  /* pop: resumes the paused one; a leave without an enter is ignored */
/* Scope guard (GCC/Clang cleanup attribute): the sub-phase lasts until the end of the enclosing block, on every return path. */
static inline void lagfx_sub_guard_done_(int *u) { (void)u; lagfx_sub_leave(); }
#define LAGFX_SUB_GUARD(s) lagfx_sub_enter(s); int lagfx_sub_g_ __attribute__((cleanup(lagfx_sub_guard_done_), unused)) = 0
/* Expression forms: value of `call`, timed as sub-phase s. */
#define LAGFX_SUB_CALL(s, call) ({ lagfx_sub_enter(s); __typeof__(call) lagfx_sub_r_ = (call); lagfx_sub_leave(); lagfx_sub_r_; })
#define LAGFX_SUB_VOID(s, call) do { lagfx_sub_enter(s); call; lagfx_sub_leave(); } while (0)
/* Test seam: same as enter/leave with explicit clock values (no clock reads). */
void lagfx_sub_drain_begin_at(uint64_t now_ns);
void lagfx_sub_drain_end_at(uint64_t now_ns);
void lagfx_sub_enter_at(lagfx_sub_phase_t s, uint64_t now_ns);
void lagfx_sub_leave_at(uint64_t now_ns);

const char *lagfx_hold_name(lagfx_hold_phase_t ph);
uint64_t lagfx_hold_now_ns(void);   /* CLOCK_MONOTONIC */

/* Records one call of `ph` that started at t0_ns (from lagfx_hold_now_ns). bytes: payload moved (0 if n/a). */
void lagfx_hold_note(lagfx_hold_phase_t ph, uint64_t t0_ns, uint64_t bytes);
/* Same with an explicit duration and "now" (tests, no clock reads). */
void lagfx_hold_note_dur(lagfx_hold_phase_t ph, uint64_t dur_ns, uint64_t bytes, uint64_t now_ns);

void lagfx_hold_get(lagfx_hold_stats_t *out);
void lagfx_hold_reset(void);   /* tests: zero the counters, the window and the log rate limits; re-reads LAGFX_SLOW_MS */

/* The summary line for the counters accumulated since `since` (a lagfx_hold_get snapshot) over win_s seconds; returns snprintf's length. Pure. */
int lagfx_hold_format(char *buf, size_t cap, const lagfx_hold_stats_t *now, const lagfx_hold_stats_t *since, double win_s);

#endif
