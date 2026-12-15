/*
 * libapplegfx-vulkan — LAGFX_ARM64_NAN_ATTR: first-occurrence attribution of NaN / Inf in float colour targets (Vulkan builds only). SPDX-License-Identifier: MIT
 *
 * Default OFF (switch unset: nothing is recorded, copied or counted). It only OBSERVES: after the pass a copy of the colour target is recorded into the exec's own command
 * buffer (the same snapshot path the replay capture uses), read after the fence and counted with the half-float census (half_census.h). Nothing is clamped, replaced or
 * re-ordered: rendering is identical with the switch on. See docs/final-composite-buffer-dump-design.md (section "NaN first-occurrence attribution").
 */
#ifndef LAGFX_PROTOCOL_ARM64_NANATTR_H
#define LAGFX_PROTOCOL_ARM64_NANATTR_H

#include "arm64_capture_rec.h"

#ifdef LAGFX_HAVE_VULKAN
typedef struct lagfx_a64_nan lagfx_a64_nan_t;

/* LAGFX_ARM64_NAN_ATTR=1, read at every call. */
bool lagfx_a64_nan_enabled(void);
/* NULL unless enabled and x valid. Installs its own finish hook on x (the object belongs to the hook from here; the caller forgets the pointer at exec end). */
lagfx_a64_nan_t *lagfx_a64_nan_begin(lagfx_protocol_t *p, lagfx_a64_rexec_t *x);
/* A pass is about to begin (attachment still in GENERAL): lets the module take a "before" copy of a float target that is loaded (load 0 DontCare / 1 Load) without any earlier recorded write. */
void lagfx_a64_nan_pre(lagfx_a64_nan_t *n, lagfx_a64_obj_t *o, uint32_t load);
/* The pass began: pass_no = process-wide pass number (CNT.passes); atts = its colour attachments (load action: 0 DontCare, 1 Load, 2 Clear). */
void lagfx_a64_nan_pass_open(lagfx_a64_nan_t *n, uint64_t pass_no, const lagfx_a64_cap_att_in_t *atts, uint32_t natt);
/* An EXECUTED draw of the open pass (draw_no = process-wide draw number CNT.draws after it); fs_name = the pipeline's fragment function name (may be NULL). */
void lagfx_a64_nan_draw(lagfx_a64_nan_t *n, uint64_t draw_no, const lagfx_a64_cap_draw_in_t *in, const char *fs_name);
/* The pass ended and its attachments are back in GENERAL: records the copies. */
void lagfx_a64_nan_pass_close(lagfx_a64_nan_t *n);

/* LAGFX_ARM64_NAN_ATTR_DRAWS=1 (default OFF; needs LAGFX_ARM64_NAN_ATTR=1): per-draw STATE census inside one pass. A Vulkan copy cannot be recorded inside a render pass, so before a draw that
 * follows an executed, not yet copied draw the executor ends the open pass (the tile-dispatch suspend), the module records one copy of every float colour attachment (the state AFTER that
 * draw), and the executor resumes the pass with LOAD ops (tile_resume). The draws and their pixels are the same; the render-pass structure and the number of copies differ (that is the cost). The last
 * state is the usual end-of-pass copy, so a pass with one draw is never split. Observation only: nothing is clamped, replaced or hidden.
 * LAGFX_ARM64_NAN_ATTR_DRAWS_MAX (default 4, 1..8) = how many draws of a pass are told apart (later draws share the last state). */
bool lagfx_a64_nan_draws_enabled(void);
/* Asked before each draw of the open pass: true = the executor should suspend, call lagfx_a64_nan_mid(), resume. false when the mode is off, the pass is not a float pass, nothing new to copy or the draw limit is reached. */
bool lagfx_a64_nan_split_wanted(lagfx_a64_nan_t *n, uint32_t samples);   /* samples = the pass's sample count: a multisampled pass is never split (counted once per pass in split_refused) */
/* The pass is suspended (attachments in GENERAL): records the copies of the state after the executed draws so far. */
void lagfx_a64_nan_mid(lagfx_a64_nan_t *n);
/* The executor could not resume after the split: counted (split_resume_failed; the rest of that pass is not rendered, as after a failed tile resume). */
void lagfx_a64_nan_split_result(lagfx_a64_nan_t *n, bool refused, bool resume_failed);   /* refused is used internally */

/* What the first NaN / Inf was. */
enum {
    LAGFX_NAN_NONE = 0,
    LAGFX_NAN_CREATED,        /* created in this pass: neither the target before the pass nor a sampled input carried it */
    LAGFX_NAN_PROPAGATED,     /* a sampled input (produced by an earlier pass) already had NaN / Inf */
    LAGFX_NAN_UNINIT,         /* present in the target BEFORE the pass: load action DontCare / Load and no earlier recorded write of that texture */
    LAGFX_NAN_UNVERIFIED,     /* load DontCare / Load without an earlier write, but no "before" copy could be taken: uninitialised vs created cannot be told */
    LAGFX_NAN_CREATED_CLEAR,  /* load action Clear whose clear colour itself is NaN */
    LAGFX_NAN_CARRIED         /* load action Load of a target a previous pass left with NaN */
};
typedef struct {
    bool valid; int kind;
    uint64_t pass_n; uint32_t exec, task, ref; uint64_t gen; uint32_t w, h; int vkfmt; bool mapped, feeds_display;
    uint32_t pipe_ref; uint64_t pipe_gen, pipe_hash, fs_hash; char fs_name[64];
    uint64_t draw_lo, draw_hi, ndraw; uint32_t load, blend_set, blend, write_mask; bool written_before, pre_checked;
    uint32_t n_inputs, n_inputs_nan, n_inputs_unknown; uint64_t producer_pass;
    uint64_t nan_px, inf_ch; uint32_t first_x, first_y;
} lagfx_a64_nan_first_t;
typedef struct { uint64_t passes_seen, census, census_hits, skipped_irrelevant, skipped_budget, skipped_msaa, skipped_format, snaps, bytes;
                 uint64_t splits, split_refused, split_resume_failed, steps; } lagfx_a64_nan_stats_t;   /* the last four: LAGFX_ARM64_NAN_ATTR_DRAWS only */

/* One step = the draw(s) between two copies of ONE attachment: state BEFORE (copy / the clear colour / unknown) and state AFTER. kinds, per step, pixel-wise (new = NaN after, not before): */
enum {
    LAGFX_NANS_NONE = 0,        /* no NaN pixel before or after */
    LAGFX_NANS_CREATED,         /* new NaN pixels; every sampled input of the step's draws was checked and clean (or there is none): the draw's own arithmetic made them (from the attachment value in case of framebuffer fetch) */
    LAGFX_NANS_CREATED_UNCHK,   /* new NaN pixels, but a sampled input was not checked (inputs_unchecked > 0): created OR carried by an unread texture */
    LAGFX_NANS_FROM_INPUT,      /* new NaN pixels and a sampled input of the step is known to hold NaN */
    LAGFX_NANS_CARRIED,         /* NaN pixels before, none new (they may be fewer): present before the draw(s), not made by them */
    LAGFX_NANS_CLEARED,         /* NaN pixels before, none after: the draw(s) overwrote them (counts only) */
    LAGFX_NANS_UNKNOWN_BEFORE   /* NaN after, the state before is unknown (no copy: DontCare / Load without a copy): created and carried cannot be told */
};
enum { LAGFX_NANS_BEFORE_UNKNOWN = 0, LAGFX_NANS_BEFORE_COPY = 1, LAGFX_NANS_BEFORE_CLEAR = 2, LAGFX_NANS_BEFORE_PREV = 3 /* the previous step's after copy */ };
typedef struct {
    bool valid; int kind, before_src; bool diff_ok, after_ok, fetch;
    uint64_t pass_n; uint32_t exec, task, ref; uint64_t gen; uint32_t w, h, load, step, nsteps;
    uint64_t draw_lo, draw_hi, ndraw;
    uint64_t before_nan_px, after_nan_px, new_px, kept_px, lost_px; uint32_t first_new_x, first_new_y; uint8_t first_new_raw[8];
    uint32_t pipe_ref; uint64_t pipe_gen, fs_hash; char fs_name[48]; uint32_t blend_set, blend, write_mask;
    uint32_t n_inputs, n_inputs_nan, n_inputs_unknown; uint64_t producer_pass;
} lagfx_a64_nan_step_t;
uint32_t lagfx_a64_nan_steps(lagfx_a64_nan_step_t *out, uint32_t max);   /* the first (up to 64) steps logged, in order (only attachments that had a NaN pixel in some state) */

void lagfx_a64_nan_get(lagfx_a64_nan_stats_t *s, lagfx_a64_nan_first_t *f);   /* either may be NULL; f = the FIRST pass with NaN / Inf (valid=false: none) */
uint32_t lagfx_a64_nan_hits(lagfx_a64_nan_first_t *out, uint32_t max);          /* the first (up to 8) passes with NaN / Inf in order: the origin, then the passes it spread to */
void lagfx_a64_nan_reset(void);                                                /* new run: counters, first hit and the texture table */
#endif
#endif
