/*
 * libapplegfx-vulkan -- write-back audit: per-resource / per-cause counters for the GPU -> guest copies (diagnosis only)
 * src/protocol/wb_audit.h
 *
 * WHY: device logs show 4-5 GB per 10 s of write-back (a whole 1920x1080 RGBA16F surface per exec). The global counters say HOW MUCH, not WHICH resource,
 * WHY (cause of the GPU write), nor whether the copy carried new content. This module keeps a bounded table of per-resource counters and, behind
 * LAGFX_WB_AUDIT=1, content hashes. It changes NO behaviour: the copies themselves are untouched.
 *
 * Always on (cheap relaxed counters, a fixed table, no allocation): copies / bytes per resource and per cause, execs, copies per exec, copies that
 * happened with no display swap since the previous copy of the same resource ("no_swap_between").
 * LAGFX_WB_AUDIT=1 only (CPU cost: one pass over the staging bytes per copy; a per-row hash array is allocated lazily for each audited resource, off the
 * default path): consecutive copies of the same resource with identical content, changed rows between two copies, and the periodic `g7-wb-audit:` log line.
 *
 * NOT observable (and therefore not counted): whether the guest READ the copied pages between two copies. The host has no read notification for guest RAM. The
 * observable proxy is `no_swap_between` (no display swap, i.e. nothing the shell scans out, happened between two copies of the resource).
 *
 * Threading: ONE writer (the exec thread, under the exec lock). Readers (lagfx_device_perf_snapshot) take no lock: cells are read with relaxed loads and a
 * table entry is read under a sequence check (odd = being rewritten: skipped). A snapshot may therefore be slightly behind or miss an entry that is being evicted.
 * SPDX-License-Identifier: MIT
 */
#ifndef LAGFX_WB_AUDIT_H
#define LAGFX_WB_AUDIT_H

#include "libapplegfx-vulkan.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LAGFX_WBA_SLOTS 32u   /* bounded table: when full, the entry with the fewest bytes is evicted (counted) */

/* causes: LAGFX_PERF_WBC_* of the public header (the same numbers) */
typedef struct {
    uint32_t seq;               /* odd while the entry is rewritten */
    uint32_t used;
    uint32_t kind, task, w, h, bpp, primary;   /* kind 0 = mapped display surface (id = mapping id), 1 = task object (id = ref): buffer / linear / texture download */
    uint64_t id, gen;
    uint64_t copies, bytes, full_bytes, last_bytes;
    uint64_t dirty_rows, full_fallbacks; uint32_t last_y0, last_y1;
    uint64_t hash_ns, hashed_bytes;
    uint32_t list_pages, list_runs, list_max_run, list_valid;
    uint64_t cause_copies[LAGFX_PERF_WB_CAUSES], cause_bytes[LAGFX_PERF_WB_CAUSES];
    uint64_t no_swap_copies, last_swap; uint32_t have_swap;
    /* audit only */
    uint64_t hashed, identical, identical_bytes, rows_total, rows_changed, run, max_run, last_hash;
    uint64_t *rowh; uint32_t rowh_n; uint32_t have_hash;
} lagfx_wba_entry_t;

typedef struct lagfx_wba {
    uint32_t inited, audit;       /* audit: LAGFX_WB_AUDIT=1, read once */
    uint64_t exec_n, exec_copy_n, copies_in_exec, copies_outside_exec, max_per_exec, cur_copies;
    uint64_t hist[8];             /* execs by number of copies (7 = 7 or more) */
    uint64_t cause_copies[LAGFX_PERF_WB_CAUSES], cause_bytes[LAGFX_PERF_WB_CAUSES];
    uint64_t hashed, identical, identical_bytes, rows_total, rows_changed, no_swap, evictions, fallbacks, hash_ns, hashed_bytes, book_ns;
    uint32_t in_exec_finish;      /* set by exec_finish around its write-back loop: copies made then belong to an exec */
    uint32_t last_slot;
    uint64_t log_t0_ns;           /* periodic line */
    struct { uint64_t exec_n, copies, bytes, hashed, identical, identical_bytes, rows_total, rows_changed, no_swap; } prev;
    lagfx_wba_entry_t e[LAGFX_WBA_SLOTS];
} lagfx_wba_t;

typedef struct {
    uint32_t kind, task, w, h, bpp, cause;      /* cause: LAGFX_PERF_WBC_* (primary) */
    uint32_t cause_mask;                        /* bit per LAGFX_PERF_WBC_* seen since the previous copy of this resource */
    uint64_t id, gen, bytes, full_bytes;        /* gen: creation generation of the resource. bytes actually moved by this copy / what a whole-surface copy moves */
    uint32_t dirty_y0, dirty_y1; bool fallback; /* rows the tracking knew to be written (the whole height when fallback = it could not tell) */
    uint64_t swap_seq;                          /* display swap counter now (monotonic) */
    uint32_t list_pages, list_runs, list_max_run, list_valid;   /* guest page-list layout (audit only; list_valid 0 = not computed for this copy) */
    const uint8_t *content; uint32_t nrows; size_t row_bytes;   /* the bytes the copy is made from (audit hash); NULL = skip */
} lagfx_wba_copy_t;

/* init on first use (reads LAGFX_WB_AUDIT once); idempotent */
void lagfx_wba_init(lagfx_wba_t *a);
bool lagfx_wba_audit(lagfx_wba_t *a);
/* one exec begins (execs per second = delta of exec_n; with audit on, also the periodic g7-wb-audit line, at most every period_ns, now_ns = CLOCK_MONOTONIC) */
void lagfx_wba_exec_begin(lagfx_wba_t *a);
/* one completed copy into guest memory */
void lagfx_wba_copy(lagfx_wba_t *a, const lagfx_wba_copy_t *c);
/* bounded summary of the counters into the public perf shape; top = the entries with the most bytes (descending) */
void lagfx_wba_fill_perf(const lagfx_wba_t *a, lagfx_perf_snapshot_t *s);
/* the periodic / final line (audit on only unless force). Returns the length written into line; delta since the previous line when !total */
size_t lagfx_wba_format_line(lagfx_wba_t *a, char *line, size_t cap, uint64_t now_ns, bool total);
/* audit on: print the periodic line when `period_ns` has elapsed since the last one (first call only starts the window) */
void lagfx_wba_tick(lagfx_wba_t *a, uint64_t now_ns, uint64_t period_ns);
void lagfx_wba_free(lagfx_wba_t *a);
/* the snapshot as JSON (see lagfx_device_wb_audit_json) */
size_t lagfx_wba_json(const lagfx_wba_t *a, char *buf, size_t cap);
const char *lagfx_wba_cause_name(unsigned c);
/* the content hash used (tests) */
uint64_t lagfx_wba_hash(const void *p, size_t n);
/* priority pick of the primary cause of a mask of LAGFX_PERF_WBC_* bits (none set: LAGFX_PERF_WBC_NO_WRITER) */
unsigned lagfx_wba_primary(uint32_t mask);

#endif
