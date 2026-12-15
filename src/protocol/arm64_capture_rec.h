/*
 * libapplegfx-vulkan — render replay capture: recorder interface used by arm64_exec_run.c (Vulkan builds only). Format: arm64_capture.h.
 * All functions accept cap == NULL (capture off) and do nothing then. The recorder holds copies of everything it needs; nothing refers to executor memory after the call.
 */
#ifndef LAGFX_PROTOCOL_ARM64_CAPTURE_REC_H
#define LAGFX_PROTOCOL_ARM64_CAPTURE_REC_H

#include "arm64_capture.h"

/* ---- resource-history trace (LAGFX_RES_HISTORY, src/protocol/arm64_capture.c; available on every build, independent of the pixel capture) ----
 * lagfx_a64_reshist(): one line per event. ev = create upload download blit_src blit_dst att att_load compute_w sample bind write (else "other"); vkfmt / w / h = the object's (0 if unknown);
 * fmt = free-form " k=v" detail (may be NULL). The exec / pass id on the line come from lagfx_a64_reshist_ctx() (the capture sets them itself while LAGFX_ARM64_DUMP_DATA=1). */
bool lagfx_a64_reshist_on(void);
void lagfx_a64_reshist_ctx(uint32_t exec, uint32_t pass);
void lagfx_a64_reshist(const char *ev, uint32_t task, uint32_t ref, uint64_t gen, int vkfmt, uint32_t w, uint32_t h, const char *fmt, ...) __attribute__((format(printf, 8, 9)));
void lagfx_a64_reshist_flush(void);                       /* rh_sum lines for keys whose events exceeded their line budget */
int lagfx_a64_reshist_summary(char *buf, size_t n);       /* "reshist_lines=.. reshist_keys=.." or "reshist=off" */
void lagfx_a64_reshist_reset(void);

/* Frame-linked RAW FP16 margin probe (pure C, no Vulkan; a Henge-side caller holds the RGBA16F 'RGhA' surface BEFORE hv_half_row_to_bgra). Over the rect (x,y,w,h; NULL or w/h 0 = the whole frame):
 * a0 = A == 0 (+-0), r_gt0_a0 = R > 0 && A == 0 (R finite positive or +inf; NaN excluded), r_only_a0 = of those G == 0 && B == 0, bbox of the r_gt0_a0 pixels, and 8 raw pixels: the 4 rect corners
 * (TL, TR, BL, BR) then the 4 edge midpoints (top, bottom, left, right). v[] = the raw half bits R,G,B,A. false = no / too small data or a rect outside the frame. */
typedef struct { uint32_t w, h, rx, ry, rw, rh, a0, r_gt0_a0, r_only_a0, r_sat, r_gt1, r_dom, a_tiny, nan_c[4], inf_c[4], minx, miny, maxx, maxy; struct { uint32_t x, y; uint16_t v[4]; } px[8]; } lagfx_a64_margin_probe_t;
bool lagfx_a64_cap_margin_probe(uint32_t w, uint32_t h, const void *rgba16f, uint64_t row_bytes, uint64_t buf_bytes, const uint32_t rect[4], lagfx_a64_margin_probe_t *o);
int lagfx_a64_cap_margin_line(const lagfx_a64_margin_probe_t *m, uint64_t frame_id, uint64_t swap_id, uint64_t mapping_id, uint64_t page_hash, char *buf, size_t n);

/* Helpers for the compute dispatch capture (src/protocol/arm64_ccap.c; pure C, no Vulkan): they write into the SAME index.txt / directory as the render capture. sink_ready = LAGFX_ARM64_DUMP=1 with an open
 * LAGFX_ARM64_DUMP_DIR. run_check starts a fresh run after lagfx_a64_capture_end_run. header writes cap_header / cap_run / cap_window_cfg once per run (shared with the render writer). put_named writes
 * <prefix><fnv1a64>.bin (identical bytes once); the caller owns the budget. */
bool lagfx_a64_capture_xspv_on(void);   /* LAGFX_ARM64_DUMP_EXEC_SPV=1 or LAGFX_ARM64_DUMP_COMPUTE set (not 0): keep the executed fragment SPIR-V of each draw and store it as a blob (own budget LAGFX_ARM64_DUMP_EXEC_SPV_MAX, default 16 MiB) */
bool lagfx_a64_capture_sink_ready(void);
void lagfx_a64_capture_run_check(void);
void lagfx_a64_capture_header(void);
void lagfx_a64_capture_line(const char *line);
int lagfx_a64_capture_put_named(const char *prefix, const void *data, uint64_t bytes, char *name, size_t n, uint64_t *hash, bool *existed);

#ifdef LAGFX_HAVE_VULKAN
#include <vulkan/vulkan.h>
#include "arm64_resources.h"
#include "arm64_limits.h"

typedef struct lagfx_a64_cap lagfx_a64_cap_t;

typedef struct { lagfx_a64_obj_t *o; uint32_t slot, load; float clear[4]; } lagfx_a64_cap_att_in_t;
typedef struct {
    uint32_t w, h; bool depth, stencil; uint32_t depth_ref, depth_vkfmt, depth_load, stencil_load, stencil_clear; float depth_clear;
} lagfx_a64_cap_pass_in_t;

typedef struct { uint32_t ref; uint64_t gen; VkSamplerCreateInfo ci; bool mip; float lod_lo, lod_hi; } lagfx_a64_cap_samp_in_t;
typedef struct {
    uint32_t binding, kind, stage, idx, writable;      /* kind = LAGFX_A64_BIND_*, stage 0 vertex / 1 fragment */
    lagfx_a64_obj_t *obj; uint64_t off, range;         /* buffer / texture object (NULL for samplers and unresolved) */
    bool has_samp; lagfx_a64_cap_samp_in_t samp;
} lagfx_a64_cap_bind_in_t;

typedef struct {
    uint32_t tag, prim, indexed; uint64_t count, instances, first_vertex, base_instance; int64_t base_vertex; uint32_t index_start, index_type; uint64_t index_off;
    lagfx_a64_obj_t *ib;
    uint32_t pipe_ref; uint64_t pipe_gen, pipe_hash;
    const uint32_t *vs, *fs; size_t vs_bytes, fs_bytes;
    /* the fragment module that was EXECUTED by this draw (fs_run=): src = "orig" (the original SPIR-V above), "rt" (runtime-specialized, id = its SPIR-V hash), "tbl:<name>" (pre-built table entry), "var" (unnormalized-sampler / msfetch / swizzle variant: id and bytes 0, not retained), "" = none (draw not executed). fs_run_spv (may be NULL) = the executed words, stored as a blob when LAGFX_ARM64_DUMP_EXEC_SPV=1 / LAGFX_ARM64_DUMP_COMPUTE is set. */
    uint64_t fs_run_id, fs_run_bytes; char fs_run_src[48]; const uint32_t *fs_run_spv;
    uint32_t vtx_slot; lagfx_a64_obj_t *vb; uint64_t vb_off; uint32_t vtx_stride;
    uint32_t vtx_step_func, vtx_step_rate;   /* MTLVertexStepFunction / step rate of stream 0 as the descriptor serialized them (perVertex / 1 when not serialized) */
    uint32_t n_stream; struct { uint32_t slot, stride, step_func, step_rate; } stream[4];   /* n_stream >= 2: every vertex stream (stream 0 = vtx_slot / vb); streams 1.. are also recorded as binds of kind LAGFX_A64_BIND_VERTEX */
    uint32_t attr_slot[8];   /* Metal buffer slot of each decoded attribute (attr_fmt / attr_off order) */
    uint32_t n_vtx_in, vtx_in_loc[8], vtx_in_comp[8], vtx_in_class[8]; uint64_t vtx_fmt_mask; uint32_t vtx_fmt_valid; uint32_t n_attr, attr_fmt[8], attr_off[8];
    float vp[6]; uint32_t sc[4]; uint32_t cull, winding; float bias[3];
    float vk_vp[6]; int32_t vk_sc[4]; uint32_t vk_status, rt_w, rt_h, mvp_set, msc_set; uint64_t swap_events;   /* what was passed to Vulkan (x,y,w,h,minDepth,maxDepth / x,y,w,h; y-flipped), its translation status, the target, the guest values' set flags, swaps completed so far */
    uint32_t blend_set, blend, blend_rgb[3], blend_a[3], write_mask, ncolor_fmts, color_fmts[4];
    uint32_t depth_test, depth_write, depth_cmp, stencil_test, sref[2];
    float blend_color[4]; uint32_t stencil_f[6], stencil_b[6];   /* encoder blend constant; stencil face {compare, fail op, depth-fail op, pass op, read mask, write mask} (Metal enums) */
    uint32_t nbind; lagfx_a64_cap_bind_in_t binds[LAGFX_A64_MAX_BINDINGS];
} lagfx_a64_cap_draw_in_t;

/* NULL unless capture is enabled and x is valid. Installs the finish hook: the capture owns itself from here and is written + freed when the exec's fence
 * signalled (or dropped if the exec dies). The caller must forget the pointer at exec end. */
lagfx_a64_cap_t *lagfx_a64_cap_begin(lagfx_protocol_t *p, lagfx_a64_rexec_t *x, uint32_t task, uint32_t exec_seq);
/* A pass is about to begin (call before the attachments leave GENERAL): false = no draw of it can be selected (draw range already exceeded / draw cap reached). */
bool lagfx_a64_cap_pass_wanted(lagfx_a64_cap_t *cap);
/* As lagfx_a64_cap_pass_wanted plus the selective-capture filters (LAGFX_ARM64_DUMP_DATA_SWAPS / _PASSES / _REFS); refs = the pass's colour / depth attachment texture refs. */
bool lagfx_a64_cap_pass_wanted_sel(lagfx_a64_cap_t *cap, const uint32_t *refs, uint32_t nrefs);
/* + focus render target (LAGFX_ARM64_DUMP_FOCUS, default 800x600): a pass whose first colour attachment is w0 x h0 is taken from its own budget. */
bool lagfx_a64_cap_pass_wanted_focus(lagfx_a64_cap_t *cap, const uint32_t *refs, uint32_t nrefs, uint32_t w0, uint32_t h0);
void lagfx_a64_cap_pre(lagfx_a64_cap_t *cap, lagfx_a64_obj_t *o);                           /* snapshot (tight) of a candidate colour attachment BEFORE the pass */
void lagfx_a64_cap_pass_open(lagfx_a64_cap_t *cap, const lagfx_a64_cap_pass_in_t *pi, const lagfx_a64_cap_att_in_t *atts, uint32_t natt);
void lagfx_a64_cap_pass_close(lagfx_a64_cap_t *cap);                                       /* after the pass ended and its attachments are back in GENERAL */
/* One draw reaches the executor (executed or skipped): assigns its process-wide number; *selected = the filters want its data. */
uint32_t lagfx_a64_cap_draw_enter(lagfx_a64_cap_t *cap, uint32_t pipe_ref, bool *selected);
/* skip == NULL: the draw executed; else the skip reason (recorded only with LAGFX_ARM64_DUMP_DATA_FAIL). Records state + binds at draw time. */
void lagfx_a64_cap_draw(lagfx_a64_cap_t *cap, uint32_t n, const char *skip, const lagfx_a64_cap_draw_in_t *d);
/* COORDINATE-LITE: one small record per draw that reaches the executor, selected for data capture or not, written to index.txt as "cap_coord_lite" (default ON while capture is on; LAGFX_ARM64_DUMP_COORD=0 = off).
 * It holds only the guest viewport / scissor, what Vulkan got, the target size, the swap count and the CLOCK_MONOTONIC ms of the draw: no blob, so it does not depend on any byte / exec / draw budget of the data capture.
 * Records that repeat the previous draw's geometry AND swap, pass, render target and pipeline are merged (repeat=N). The FIRST LAGFX_ARM64_DUMP_COORD_MAX (default 8000) merged records are kept, so the earliest draws of a run are never the ones lost. */
typedef struct {
    uint64_t swap_events, pass_n;                 /* pass_n = process-wide pass number (CNT.passes) */
    uint32_t rt_w, rt_h, vk_status, mvp_set, msc_set;
    uint32_t rt_ref, pipe_ref, pad_;              /* colour target 0 ref, requested PSO ref; pad_ stays 0 so the whole-struct compare has no padding */
    float vp[4]; uint32_t sc[4];
    float vk_vp[4]; int32_t vk_sc[4];
} lagfx_a64_cap_lite_in_t;
bool lagfx_a64_cap_coord_lite_on(void);
void lagfx_a64_cap_coord_lite(lagfx_a64_cap_t *cap, const lagfx_a64_cap_lite_in_t *d);
/* test hooks: the composite dependency match (a draw's sampled textures vs the recorded dependency targets) */
uint32_t lagfx_a64_cap_test_comp_match(uint32_t task, const lagfx_a64_cap_bind_in_t *binds, uint32_t nbind, uint32_t *gen_ok_mask);
void lagfx_a64_cap_test_comp_dep_set(uint32_t task, uint32_t ref, uint64_t gen, uint32_t prod_pass_n);

/* Per-image colour statistics of one captured colour image (BGRA8 vk 44 / RGBA16F vk 97); false = unsupported format or too few bytes.
 * rsat = R>=0.98 && 0<=G<0.02 && 0<=B<0.02 (G,B must not be negative); bbox covers the rsat pixels only. */
typedef struct {
    uint32_t rsat, rsat_a0, a0, nonfinite, minx, miny, maxx, maxy;
    uint32_t r_high, r_high_a0, r_over1, neg_rgb, neg_a, a_gt1, nan_n, inf_r, inf_g, inf_b, inf_a, red_dom;
    uint32_t nfin;                           /* pixels with all four channels finite (the maxima are valid only when nfin > 0) */
    float maxr, maxg, maxb, maxa;            /* finite maxima (the true maximum, negative values included) */
} lagfx_a64_cap_rstat_t;
bool lagfx_a64_cap_rstat(int vkfmt, uint32_t w, uint32_t h, const uint8_t *d, uint64_t bytes, lagfx_a64_cap_rstat_t *o);
#endif
#endif
