/* SPDX-License-Identifier: MIT */
/*
 * Draw accounting ledger: one place that says, per pipeline key, what became of every draw that needed a pipeline.
 *
 * Why: `draws_skipped` (g7-pipe-async-stats) counts every draw that did not execute in the exec ATTEMPT that saw it. An exec whose pipeline is still compiling is thrown away at its
 * end and run again (arm64_exec_run.c), so the same draw is counted once as skipped (deferred) and then executes in the re-run: draws_skipped over-states the losses by those draws.
 * f28e3ab split that off into the global counter draws_deferred_pend, but a global counter cannot say WHICH pipeline the deferred draws belonged to, and cannot tell "deferred, then
 * re-run and drawn" from "deferred, then re-run and still dropped (build failed -13)". This ledger can.
 *
 * Model (all on the exec thread; NOT thread safe, no Vulkan, no locks):
 *   attempt_begin()                       an exec attempt starts
 *   note(key, outcome, reason)            every draw of the attempt reports ONE outcome:
 *                                            EXECUTED  the draw was recorded
 *                                            DEFERRED  needs a pipeline that is still compiling: the attempt will be thrown away and re-run
 *                                            DROPPED   the draw is lost for this attempt, with a reason (LAGFX_DA_WHY_*)
 *   attempt_end(committed)                committed = the attempt's work stays (its draws are final); !committed = thrown away (its draws will be seen again)
 * Final accounting (only COMMITTED attempts count as outcomes, so a draw is never counted twice):
 *   executed       draws that executed in a committed attempt
 *   lost[why]      draws that were dropped in a committed attempt, by reason
 *   deferred       draw instances that were deferred in a discarded attempt (each such draw WILL be seen again unless the exec is abandoned)
 *   rerun_ok       deferred draws whose key later executed (matched per key, in order): "deferred, then re-run successfully"
 *   rerun_lost     deferred draws whose key was later dropped in a committed attempt: "deferred, then finally lost" (counted ALSO in lost[why])
 *   unresolved     deferred draws not yet matched (still compiling / exec never re-run); = deferred - rerun_ok - rerun_lost at any time
 * Invariant (checked by the unit test): deferred == rerun_ok + rerun_lost + unresolved, per key and in total.
 * The per-key table is bounded (LAGFX_DA_KEYS); draws of further keys are added to the totals and to `overflow_draws`.
 */
#ifndef LIBAPPLEGFX_VULKAN_DRAW_ACCT_H
#define LIBAPPLEGFX_VULKAN_DRAW_ACCT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LAGFX_DA_KEYS 32u
#define LAGFX_DA_KEY_MAX 32u      /* bytes of the key that identify a pipeline in the table (longer keys are hashed down to this) */
#define LAGFX_DA_ATTEMPT_MAX 256u /* distinct (key, outcome) rows one attempt can hold; draws beyond it are folded into the last row of their outcome kind */

typedef enum { LAGFX_DA_EXECUTED = 0, LAGFX_DA_DEFERRED, LAGFX_DA_DROPPED } lagfx_da_outcome_t;

/* Reasons of a DROPPED draw. 0..3 are the same numbers as the exec counter no_pipeline_why[] (arm64_exec_run.c) so the two can be compared directly. */
typedef enum {
    LAGFX_DA_WHY_NONE_SET = 0,      /* no pipeline was set in this pass */
    LAGFX_DA_WHY_UNRESOLVED,        /* tag 116's pipeline did not resolve */
    LAGFX_DA_WHY_BUILD_FAILED,      /* vkCreateGraphicsPipelines failed (now or earlier; failures are cached): the -13 case */
    LAGFX_DA_WHY_BIND_FAILED,       /* recording the bind failed */
    LAGFX_DA_WHY_OTHER,             /* any other skip (descriptors, texture, viewport, capability ...) */
    LAGFX_DA_WHY_COUNT
} lagfx_da_why_t;

typedef struct {
    uint8_t  key[LAGFX_DA_KEY_MAX]; uint32_t klen;
    uint64_t executed, deferred, rerun_ok, rerun_lost, unresolved;
    uint64_t lost[LAGFX_DA_WHY_COUNT];
    int32_t  vk_result;   /* last VkResult noted for this key with LAGFX_DA_WHY_BUILD_FAILED (0 = none), e.g. -13 */
} lagfx_da_key_t;

typedef struct {
    uint64_t executed, deferred, rerun_ok, rerun_lost, unresolved, lost_total, overflow_draws, attempts_committed, attempts_discarded;
    uint64_t lost[LAGFX_DA_WHY_COUNT];
    uint32_t nkeys;
} lagfx_da_totals_t;

typedef struct lagfx_draw_acct lagfx_draw_acct_t;

lagfx_draw_acct_t *lagfx_draw_acct_new(void);
void lagfx_draw_acct_free(lagfx_draw_acct_t *a);
void lagfx_draw_acct_attempt_begin(lagfx_draw_acct_t *a);
/* One draw. `key`/`klen` = the pipeline key (any bytes; > LAGFX_DA_KEY_MAX are folded). `why` only for DROPPED. `vk_result` only for DROPPED + BUILD_FAILED (0 = unknown). */
void lagfx_draw_acct_note(lagfx_draw_acct_t *a, const void *key, size_t klen, lagfx_da_outcome_t outcome, lagfx_da_why_t why, int32_t vk_result);
void lagfx_draw_acct_attempt_end(lagfx_draw_acct_t *a, int committed);
void lagfx_draw_acct_totals(const lagfx_draw_acct_t *a, lagfx_da_totals_t *out);
/* Per-key row i (0 .. totals.nkeys-1); false past the end. */
int lagfx_draw_acct_key(const lagfx_draw_acct_t *a, uint32_t i, lagfx_da_key_t *out);
const char *lagfx_da_why_name(lagfx_da_why_t w);
/* "g7-draw-acct: executed=.. deferred=.. rerun_ok=.. rerun_lost=.. unresolved=.. lost=.. [none_set=.. unresolved=.. build_failed=.. bind_failed=.. other=..] keys=N top: <hex key> ..." into buf (always NUL-terminated); returns the length. */
size_t lagfx_draw_acct_format(const lagfx_draw_acct_t *a, char *buf, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
