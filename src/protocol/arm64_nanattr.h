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
typedef struct { uint64_t passes_seen, census, census_hits, skipped_irrelevant, skipped_budget, skipped_msaa, skipped_format, snaps, bytes; } lagfx_a64_nan_stats_t;
void lagfx_a64_nan_get(lagfx_a64_nan_stats_t *s, lagfx_a64_nan_first_t *f);   /* either may be NULL; f = the FIRST pass with NaN / Inf (valid=false: none) */
uint32_t lagfx_a64_nan_hits(lagfx_a64_nan_first_t *out, uint32_t max);          /* the first (up to 8) passes with NaN / Inf in order: the origin, then the passes it spread to */
void lagfx_a64_nan_reset(void);                                                /* new run: counters, first hit and the texture table */
#endif
#endif
