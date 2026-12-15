/*
 * libapplegfx-vulkan — gap watch: OBSERVATION-ONLY host-state sampler for a silent guest (default OFF, LAGFX_GAPWATCH=1 turns it on). See gapwatch.c.
 *
 * Why: the ~30 s silence of every guest GPU command that follows the first CmdDefineHostTask REDEFINITION (docs/gap-after-redefine-2026-12.md) leaves the host looking
 * idle in the existing lines (g7-ring-state, g7-gpu-idle: rp == wp, nothing held, nothing pending). Those lines come every 10 s and say nothing about the last guest
 * access, the per-channel stamp the guest waits for vs the stamp cell the host published, or what the redefinition itself changed. This module adds, only while a gap is open:
 *
 *   g7-gapwatch:        every LAGFX_GAPWATCH_PERIOD_MS (default 2000) once the last guest command is >= LAGFX_GAPWATCH_MIN_MS (default 10000) old: per channel rp/wp/pending, the last
 *                       command's op/stamp/age and the stamp cell the host last published, the last guest MMIO (offset, direction, age) and the MMIO counters, held / pending masks,
 *                       completion counters, irq count. At most 40 lines per gap and 400 per run.
 *   g7-gapwatch-redef:  at every CmdDefineHostTask that re-defines a live task: "before" (state at entry) and "after" (state when the handler is done), the list of fields that
 *                       changed, and the age of the last 0x20 / 0x22 / 0x25 / 0x44 / 0x43 / swap commands.
 *
 * It never changes behaviour: it answers nothing, completes nothing, raises no interrupt, holds / drops / delays nothing, never writes guest memory. The only guest memory it
 * touches is a 4-byte READ of each channel's stamp cell, through the same shell callback the completion path already uses. OFF (the default): one relaxed load per call.
 * SPDX-License-Identifier: MIT
 */
#ifndef LAGFX_PROTOCOL_GAPWATCH_H
#define LAGFX_PROTOCOL_GAPWATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LAGFX_GAPWATCH_DEFAULT_MIN_MS    10000u
#define LAGFX_GAPWATCH_DEFAULT_PERIOD_MS 2000u
#define LAGFX_GAPWATCH_MAX_PER_GAP       40u
#define LAGFX_GAPWATCH_MAX_TOTAL         400u
#define LAGFX_GAPWATCH_CHANS             8u

bool lagfx_gapwatch_enabled(void);              /* LAGFX_GAPWATCH == "1" */
uint64_t lagfx_gapwatch_min_ms(void);
uint64_t lagfx_gapwatch_period_ms(void);

/* One guest command (called from lagfx_diag_cmd before dispatch). `src` 0 root / 1 compute / 2 display. */
void lagfx_gapwatch_note_cmd(uint64_t now_ns, int src, uint32_t chan, uint32_t op, uint32_t stamp);
/* One guest MMIO access (offset into the BAR, direction). */
void lagfx_gapwatch_note_mmio(uint64_t now_ns, uint32_t offset, bool is_write);

/* Host state of one sample, filled by the caller's collector (read-only accessors). */
typedef struct {
    uint64_t mmio_reads, mmio_writes, cmd_seq, irq_raised, total_completed, cq_ok, cq_failed_pre, cq_hard_timeouts, last_poll_age_ms;
    uint32_t last_completed_stamp, pending_stamps, pending_displays, held_chan_mask, pipe_wait_mask, pipe_inflight, deferred;
    bool res_pending, gpu_faulted;
    struct { bool ring_ok; uint32_t rp, wp; bool cell_ok; uint32_t cell; } ch[LAGFX_GAPWATCH_CHANS];   /* index = channel; the stamp slot of a channel is the channel number */
} lagfx_gapwatch_snap_t;
typedef void (*lagfx_gapwatch_fill_t)(void *ctx, lagfx_gapwatch_snap_t *snap);

/* Timer / MMIO tick. Samples iff the gap is open (last command >= min_ms old) and >= period_ms since the previous sample. `last_cmd_ns` 0 = no command yet = no sample.
 * Returns true when a line was produced. Lock free when nothing is due. */
bool lagfx_gapwatch_tick(uint64_t now_ns, uint64_t last_cmd_ns, lagfx_gapwatch_fill_t fill, void *ctx);

/* A task about to be / just re-defined (CmdDefineHostTask on a live task with a root). phase 0 = before, 1 = after (prints the diff against the stored "before"). */
typedef struct {
    uint32_t task, lists_set, lists_fallback, active_objects, objects_len, placement_len, pending_stamps, held_chan_mask;
    uint64_t root_pfn, new_root_pfn, objects_addr, placement_addr;
    uint32_t a64_live_objects;   /* objects the host holds (all tasks): not cleared by 0x38 */
} lagfx_gapwatch_redef_t;
void lagfx_gapwatch_redef(uint64_t now_ns, int phase, const lagfx_gapwatch_redef_t *r);

/* Tests: capture lines instead of the log (NULL = stderr + LAGFX_LOG), forget every state and re-read the environment. */
typedef void (*lagfx_gapwatch_sink_t)(const char *line);
void lagfx_gapwatch_set_sink(lagfx_gapwatch_sink_t sink);
void lagfx_gapwatch_reset(void);
uint64_t lagfx_gapwatch_lines(void);

#endif
