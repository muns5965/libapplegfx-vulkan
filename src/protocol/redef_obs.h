/*
 * libapplegfx-vulkan — post-REDEFINE observation: (1) every guest command after the first CmdDefineHostTask REDEFINITION in one compact line, with a bounded total, plus a
 * ring of the last LAGFX_ROBS_RING commands that is dumped at gap start / gap end / end of run; (2) per-task object census lines. See redef_obs.c.
 *
 * Why: the sampled "diag cmd" lines (the first 64 per (source, op), then every 64th, root only 16) leave ~528 of ~4800 commands in a log, so the FIRST command after the
 * REDEFINE where two runs differ cannot be named, and nothing says how many objects of which task / class the host holds when the guest goes quiet or tears a task down.
 *
 *   g7-cmdfull-start:  once, when the first REDEFINE arms the full record.
 *   g7-cmdfull:        one line per command (the REDEFINE's own command first, then every later one). Bounded: LAGFX_CMD_FULL_MAX_LINES (default 6000) lines and
 *                      LAGFX_CMD_FULL_MAX_BYTES (default 786432 = 768 KiB) log bytes, whichever comes first.
 *   g7-cmdfull-stop:   once, the line after the last one, naming the limit that stopped the record. g7-cmdfull-final: once at the end of the run (lines, bytes, stop reason).
 *   g7-cmdring:        the last LAGFX_ROBS_RING (512; env LAGFX_ROBS_RING=<n> lowers it) commands, in lines of 64 entries ("chunk=i/k"). reason=pre-redefine (first REDEFINE, whole ring) and
 *                      reason=final (whole ring) are reserved: not counted against any cap. reason=gap-start / gap-end: at most LAGFX_ROBS_MAX_RING_DUMPS (40) dumps per run, the first 4
 *                      of them the whole ring, later ones only the last 64 entries (gap-end: 1 entry).
 *   g7-prestop-summary: at the first REDEFINE: commands since the last swap (src 1 ch 4 op 0x08), their composition per op and per task, the last cleanup burst and how long before the
 *                      REDEFINE it ended. 2nd..9th REDEFINE: a short line (short=1, no composition).
 *   g7-cleanup-burst:  >= 8 consecutive 0x25 remove-object / 0x22 unmap / 0x20 drop-task-cache commands (source 1), each <= 200 ms after the previous one. One line per burst (max 8 per run):
 *                      counts, per-op, per-task (0x25 by task, 0x20 by slot/task: kept apart), start / end / time since the last swap; with g7-task-census when=cleanup-burst-pre
 *                      (taken just before the first command of the candidate is dispatched) and when=cleanup-burst-post (after the last one; at the next other command, at a timer tick
 *                      > 200 ms later, or at the end of the run). Needs LAGFX_TASK_CENSUS and LAGFX_CMD_FULL_AFTER_REDEFINE both ON (it rides on the command hook).
 *   Log size ceiling for the lines added here (estimate from the unit test's worst case, 117 KB observed): ring dumps <= (8 + 8 reserved + 4 x 8 + 36) ~ 84 lines of <= ~5 KB, bursts
 *   8 x (2 census <= 4 KB + 1.4 KB), prestop <= 9 x 1.8 KB: below ~0.5 MiB in total, on top of the existing g7-cmdfull budget. Memory: ring 512 x sizeof(ent_t) + one 4 KB burst snapshot, static.
 *   g7-task-census:    per task: objects the host holds (mirror / render / compute) and cumulative created / removed / rebuilt counters; at REDEFINE, gap start / end, the end of a
 *                      0x25 remove-object train, and before / after every 0x20 drop-task-cache (g7-task-drop). At most LAGFX_ROBS_MAX_CENSUS lines per run.
 *
 * Switches: LAGFX_CMD_FULL_AFTER_REDEFINE (default ON; "0" = off) for the command record and the ring; LAGFX_TASK_CENSUS (default ON; "0" = off) for the census and its counters.
 * Both write only to the lagfx log file (LAGFX_LOG), never to stderr, so the runner's own 2 MiB run log is not touched. Nothing here changes behaviour: no command is
 * delayed, dropped, answered or reordered, no guest memory is read or written, no object is created or destroyed. The census takes the executor lock only with a TRY
 * (never waits); when it is busy the line says locked=0 and leaves the live counts out.
 * SPDX-License-Identifier: MIT
 */
#ifndef LAGFX_PROTOCOL_REDEF_OBS_H
#define LAGFX_PROTOCOL_REDEF_OBS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct lagfx_protocol lagfx_protocol_t;

#define LAGFX_ROBS_DEFAULT_MAX_LINES  6000u
#define LAGFX_ROBS_DEFAULT_MAX_BYTES  (768u * 1024u)
#define LAGFX_ROBS_RING               512u   /* ring entries (static, 56 B each = 28 KiB); LAGFX_ROBS_RING=<n> env lowers it (1..512) */
#define LAGFX_ROBS_DUMP_CHUNK         64u    /* entries per g7-cmdring line */
#define LAGFX_ROBS_MAX_RING_DUMPS     40u    /* gap-start / gap-end dumps per run; pre-redefine and final dumps are reserved and not counted */
#define LAGFX_ROBS_FULL_GAP_DUMPS     4u     /* of those, the first 4 dump the whole ring, later ones only the last chunk (64) */
#define LAGFX_ROBS_BURST_MIN_CMDS     8u     /* cleanup burst: >= 8 consecutive 0x25 / 0x22 / 0x20 (source 1) ... */
#define LAGFX_ROBS_BURST_MAX_GAP_MS   200u   /* ... each at most 200 ms after the previous one */
#define LAGFX_ROBS_MAX_BURSTS         8u     /* bursts logged per run */
#define LAGFX_ROBS_MAX_BURST_SNAPS    2048u  /* pre-burst census snapshots (candidates, incl. those that never became a burst) per run */
#define LAGFX_ROBS_MAX_REDEF_SUMMARIES 8u    /* short g7-prestop-summary lines for the 2nd.. REDEFINE */
#define LAGFX_ROBS_MAX_GAPS           16u
#define LAGFX_ROBS_MAX_CENSUS         64u
#define LAGFX_ROBS_MAX_TASK_ID        512u   /* = LAGFX_MAX_TASK_ID */

/* Per-task cumulative events. The notes are counters only (relaxed atomics, no-ops with LAGFX_TASK_CENSUS=0). */
typedef enum {
    LAGFX_ROBS_MIRROR_CREATED = 0,      /* a mirror object (buffer / texture) was built for (task, ref) */
    LAGFX_ROBS_MIRROR_REBUILT_ROOT,     /* its object was retired because the task's root_page_pfn changed (REDEFINE); the next use builds a new one */
    LAGFX_ROBS_MIRROR_REPLACED,         /* retired because the guest wrote another table entry / length into the ref */
    LAGFX_ROBS_MIRROR_FORGOT_0X25,      /* released by a 0x25 remove-object (the mirror object really left the table) */
    LAGFX_ROBS_MIRROR_DROPPED_0X20,     /* released by a 0x20 drop-task-cache */
    LAGFX_ROBS_RENDER_CREATED,          /* a render object (pipeline / sampler / depth-stencil state ...) was built */
    LAGFX_ROBS_RENDER_REBUILT_ROOT,     /* stale because the task's root changed: released, built again at the next use */
    LAGFX_ROBS_RENDER_REBUILT_ENTRY,    /* stale because the guest wrote another entry into the slot */
    LAGFX_ROBS_RENDER_INVALIDATED,      /* explicitly invalidated by the executor */
    LAGFX_ROBS_RENDER_DROPPED_0X20,     /* released by a 0x20 drop-task-cache (nodes that held an object) */
    LAGFX_ROBS_RENDER_EMPTY_DROPPED_0X20,   /* ... nodes without an object (remembered failures / empty slots) */
    LAGFX_ROBS_COMPUTE_CREATED,         /* a compute kernel entered the kernel cache */
    LAGFX_ROBS_COMPUTE_REPLACED,        /* ... replacing a stale one of the same (task, pipeline ref) */
    LAGFX_ROBS_COMPUTE_DROPPED_0X20,    /* invalidated by a 0x20 drop-task-cache */
    LAGFX_ROBS_REQ_REMOVE_0X25,         /* 0x25 remove-object commands received for the task (requests) */
    LAGFX_ROBS_REQ_REMOVE_ACTIVE_HIT,   /* ... of which the ref was in the task's legacy active_objects set (the "removed=1" of the old remove-object line) */
    LAGFX_ROBS_REQ_DROP_0X20,           /* 0x20 drop-task-cache commands received for the task */
    LAGFX_ROBS_EV_COUNT
} lagfx_robs_ev_t;

bool lagfx_robs_cmd_enabled(void);      /* LAGFX_CMD_FULL_AFTER_REDEFINE != "0" (default ON) */
bool lagfx_robs_census_enabled(void);   /* LAGFX_TASK_CENSUS != "0" (default ON) */

void lagfx_robs_note(uint32_t task, lagfx_robs_ev_t ev, uint32_t n);
uint32_t lagfx_robs_counter(uint32_t task, lagfx_robs_ev_t ev);

/* One guest command (from lagfx_diag_cmd, before dispatch). `src` 0 root / 1 compute / 2 display. Always records into the ring; after the first REDEFINE also the full line. */
void lagfx_robs_cmd(lagfx_protocol_t *p, uint64_t now_ns, uint64_t t0_ns, int src, uint32_t chan, uint64_t seq, uint64_t op_n, const uint8_t *raw, uint32_t length);
/* Timer (lagfx_diag_tick): opens the gap-start dump + census while the guest is silent. */
void lagfx_robs_tick(lagfx_protocol_t *p, uint64_t now_ns);
/* CmdDefineHostTask on a live task with a root (before the handler changes anything): census; the first one arms the full record. */
void lagfx_robs_redefine(lagfx_protocol_t *p, uint32_t task, uint64_t old_root_pfn, uint64_t new_root_pfn);
/* 0x20 drop-task-cache around lagfx_a64_exec_drop_task: the census before and after, with the objects the call really released split by class. */
typedef struct { uint32_t task, slot; uint32_t c0[LAGFX_ROBS_EV_COUNT]; uint64_t res_deferred0, res_created0, res_destroyed0; uint32_t live_ok, mirror0, render0, render_empty0, compute0, compute_dead0; uint64_t t0_ns; } lagfx_robs_drop_t;
void lagfx_robs_drop_begin(lagfx_protocol_t *p, lagfx_robs_drop_t *d, uint32_t slot, uint32_t task);
void lagfx_robs_drop_end(lagfx_protocol_t *p, const lagfx_robs_drop_t *d, bool task_live);
/* End of run (lagfx_diag_final): ring dump reason=final, the open remove-train, g7-cmdfull-final. */
void lagfx_robs_final(lagfx_protocol_t *p, uint64_t now_ns);

/* Tests: capture lines instead of the log (NULL = LAGFX_LOG), forget every state and counter and re-read the environment. */
typedef void (*lagfx_robs_sink_t)(const char *line);
void lagfx_robs_set_sink(lagfx_robs_sink_t sink);
void lagfx_robs_reset(void);
uint64_t lagfx_robs_full_lines(void);
uint64_t lagfx_robs_full_bytes(void);

#endif
