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
 *   - APPENDED after drain_sub (old fields unchanged): slow_lines / slow_suppressed (cumulative: the g7-gpu-slow lines stop at 100, the counters above do NOT), then
 *       api(...)   outermost library entry points seen from the shell (mmio_w, mmio_r, poll, lock_wait) with `outside_drain` = the entry's time minus the drains nested in it;
 *       cap_hook(exclusive, sum=on_finish of the lock thread) / cap_worker(same phases on the capture worker thread);
 *       capq[...]  asynchronous-capture queue counters (LAGFX_CAPTURE_ASYNC).
 *   Every call of every phase is accumulated (n, total, max); the 20 ms threshold only decides which calls ALSO get a g7-gpu-slow line (capped at 100 lines).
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

/* ---- capture hook sub-phases (EXCLUSIVE, own ledger so lagfx_hold_phase_t / lagfx_sub_phase_t and the perf snapshot are untouched) --------------------------------
 * Time spent inside the capture finish hook (arm64_capture.c on_finish), which runs inside f_hook, under the exec lock. A phase that runs inside another one pauses it
 * (same stack rule as the drain sub-phases), so the phases never overlap: sum(all incl. self) = on_finish; f_hook - on_finish = the hook call glue in exec_finish.
 * Two roles: 0 = the thread that runs the hook (holds the exec lock; this is what stalls the VM), 1 = the capture worker (LAGFX_CAPTURE_ASYNC=1; does NOT hold it). */
typedef enum {
    LAGFX_CAPSUB_SELF = 0,   /* on_finish itself: control flow, counters, index bookkeeping not listed below */
    LAGFX_CAPSUB_COPY,       /* hand-off: immutable copy of the snapshots (bytes) and object fields; async only. In sync mode only the (tiny) object-field copy */
    LAGFX_CAPSUB_HASH,       /* content hash (FNV) + dedup lookup of a blob or PNG */
    LAGFX_CAPSUB_FOCUS,      /* focus_stat_emit: per-pixel FP16/BGRA8 statistics pass */
    LAGFX_CAPSUB_BLOB_IO,    /* openat + write + close of a blob / png file (bytes = written) */
    LAGFX_CAPSUB_PNG,        /* write_png conversion + stored-deflate + crc (its file write is BLOB_IO) */
    LAGFX_CAPSUB_INDEX,      /* index.txt line formatting + write */
    LAGFX_CAPSUB_LOG,        /* LAGFX_LOG / LAGFX_WARN lines emitted by the capture (cap-window, focus-stat, ...) */
    LAGFX_CAPSUB_FREE,       /* cap_free */
    LAGFX_CAPSUB_QUEUE,      /* async: admission check, fd dup, queue push + condvar signal */
    LAGFX_CAPSUB_COUNT
} lagfx_capsub_t;
const char *lagfx_capsub_name(lagfx_capsub_t s);
/* open/close bracket the hook on the calling thread; enter/leave nest inside it; no-ops while not open. role: 0 lock thread, 1 worker. */
void lagfx_capsub_open(int role);
void lagfx_capsub_close(void);
void lagfx_capsub_enter(lagfx_capsub_t s);
void lagfx_capsub_leave(void);
void lagfx_capsub_bytes(lagfx_capsub_t s, uint64_t bytes);   /* payload moved by the running phase (COPY, BLOB_IO) */
static inline void lagfx_capsub_guard_done_(int *u) { (void)u; lagfx_capsub_leave(); }
#define LAGFX_CAPSUB_GUARD(s) lagfx_capsub_enter(s); int lagfx_capsub_g_ __attribute__((cleanup(lagfx_capsub_guard_done_), unused)) = 0
#define LAGFX_CAPSUB_VOID(s, call) do { lagfx_capsub_enter(s); call; lagfx_capsub_leave(); } while (0)
void lagfx_capsub_open_at(int role, uint64_t now_ns);
void lagfx_capsub_close_at(uint64_t now_ns);
void lagfx_capsub_enter_at(lagfx_capsub_t s, uint64_t now_ns);
void lagfx_capsub_leave_at(uint64_t now_ns);

/* ---- asynchronous capture queue counters (written by arm64_capture.c) ---- */
typedef enum {
    LAGFX_CAPQ_SUBMITTED = 0,  /* jobs accepted into the queue */
    LAGFX_CAPQ_DONE,           /* jobs the worker finished (ok or not) */
    LAGFX_CAPQ_DROP_BYTES,     /* execs whose capture was dropped: queued bytes would exceed the memory cap */
    LAGFX_CAPQ_DROP_JOBS,      /* dropped: too many jobs queued */
    LAGFX_CAPQ_DROP_OTHER,     /* dropped: worker not running / stopping / allocation failed */
    LAGFX_CAPQ_FAIL,           /* jobs whose file writes failed (VM unaffected) */
    LAGFX_CAPQ_BYTES_MAX,      /* high-water mark of queued payload bytes (max, not a sum) */
    LAGFX_CAPQ_JOBS_MAX,       /* high-water mark of queued jobs (max) */
    LAGFX_CAPQ_DROP_EXEC,      /* dropped: this ONE exec alone is larger than the per-exec cap (LAGFX_CAPTURE_ASYNC_MAX_EXEC_MB) */
    LAGFX_CAPQ_COPIED,         /* bytes the hand-off really copied (sum; <= what admission reserved) */
    LAGFX_CAPQ_ORPHAN_SKIPPED, /* snapshots (and bytes in ORPHAN_BYTES) not copied because no pass / draw refers to them */
    LAGFX_CAPQ_ORPHAN_BYTES,
    LAGFX_CAPQ_PRIO_ADMITTED,  /* important execs (named / composite pass, failed draw) admitted from the priority reserve after the ordinary admission refused them */
    LAGFX_CAPQ_PRIO_DROPPED,   /* important execs dropped even with the reserve (reserve exhausted) */
    LAGFX_CAPQ_COUNT
} lagfx_capq_ctr_t;
const char *lagfx_capq_name(lagfx_capq_ctr_t c);
void lagfx_capq_add(lagfx_capq_ctr_t c, uint64_t v);
void lagfx_capq_max(lagfx_capq_ctr_t c, uint64_t v);

/* ---- library entry points as the shell sees them (its device lock is held around each) ---------------------------------------------------------------------------
 * api_enter/api_leave bracket ONE outermost public call (lagfx_mmio_write / lagfx_mmio_read / lagfx_device_poll_completions[_ex]) and lock_wait brackets the spin in
 * lagfx_a64_exec_lock. Nested entries (a poll made inside an mmio write) are ignored. leave records total time and `outside_drain` = total minus the outermost drains that ran
 * inside it (drains are charged to the drain phase; whatever is left is ring walking, channel 0 / display dispatchers, lock waits, logging, ...). */
typedef enum { LAGFX_API_MMIO_W = 0, LAGFX_API_MMIO_R, LAGFX_API_POLL, LAGFX_API_LOCK_WAIT, LAGFX_API_COUNT } lagfx_api_t;
const char *lagfx_api_name(lagfx_api_t a);
uint64_t lagfx_api_enter(void);                       /* returns the start time; 0 = nested (ignored) */
void lagfx_api_leave(lagfx_api_t a, uint64_t t0_ns);
uint64_t lagfx_api_enter_at(uint64_t now_ns);
void lagfx_api_leave_at(lagfx_api_t a, uint64_t t0_ns, uint64_t now_ns);
/* A kind is WIRED when its call site exists in this build (registered at device creation). The summary prints name[unwired] for a kind that is not, so a missing hook can never be read as a measured 0. */
void lagfx_api_register(lagfx_api_t a);
void lagfx_api_lock_wait_note(uint64_t t0_ns);        /* time spent waiting for the exec lock (any depth): recorded in LOCK_WAIT, NOT subtracted anywhere */

/* exec_finish runs from two places: right after the fence wait inside exec_end (origin EXEC_END: its time is inside the exec_end / drain phases) and from the pending-exec poll path
 * (origin POLL: NOT inside exec_end; inside the poll phase / drain only when a drain polls). f_hook / x_finish / f_wb / f_free count both; this splits them so nothing is added twice. */
enum { LAGFX_FIN_EXEC_END = 0, LAGFX_FIN_POLL = 1 };
void lagfx_hold_finish_origin(int origin, uint64_t hook_ns, uint64_t total_ns);

typedef struct { uint64_t n, total_ns, max_ns, slow_n, bytes; } lagfx_hold_cell_t;
typedef struct {
    lagfx_hold_cell_t ph[LAGFX_HOLD_COUNT]; uint64_t sub_n[LAGFX_SUB_COUNT], sub_ns[LAGFX_SUB_COUNT]; uint64_t slow_lines, slow_suppressed, summaries;
    /* appended (see the header comment): */
    uint64_t cap_n[2][LAGFX_CAPSUB_COUNT], cap_ns[2][LAGFX_CAPSUB_COUNT], cap_bytes[2][LAGFX_CAPSUB_COUNT];   /* [role][phase] */
    uint64_t capq[LAGFX_CAPQ_COUNT];
    uint64_t api_n[LAGFX_API_COUNT], api_ns[LAGFX_API_COUNT], api_max_ns[LAGFX_API_COUNT], api_outside_ns[LAGFX_API_COUNT];
    uint64_t api_wired;                                      /* bit per lagfx_api_t */
    uint64_t fin_n[2], fin_hook_ns[2], fin_ns[2];            /* exec_finish by origin (LAGFX_FIN_*): calls, f_hook time inside them, whole exec_finish time */
} lagfx_hold_stats_t;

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
