/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — CAUSE-ISOLATION SPIR-V rewrites for the pipeline-reduce ladder (groups v and w, src/vulkan/pipeline_reduce.c). DIAGNOSTIC ONLY: none of these is ever applied
 * by the normal pipeline path and none is a candidate fix; each one answers "does the driver's rejection / slow compile / DEVICE_LOST follow THIS part of the module". Pure C, no
 * Vulkan headers. Every function works on a COPY, returns 1 = changed (*out malloc'd, caller frees), 0 = not applicable (info says why, *out NULL), -1 = malformed / out of memory.
 * Results are meant to pass spirv-val (vulkan1.2); tests/spv-cause-unit.c checks that on the uber_a2xghfc fixture and on the real framebuffer-fetch pair translation.
 */
#ifndef LIBAPPLEGFX_VULKAN_SPV_CAUSE_H
#define LIBAPPLEGFX_VULKAN_SPV_CAUSE_H

#include <stddef.h>
#include <stdint.h>

/* ---- (a) control-flow reduction -------------------------------------------------------------------------------------------------------------------------------------
 * Ordinals count in module order: switch j = the j-th OpSwitch, loop j = the j-th OpLoopMerge that is directly followed by an OpBranchConditional (a loop with a header test).
 *   sw_collapse_mask  bit j: switch j (and the OpSelectionMerge before it) -> OpBranch to its default target; the case blocks become unreachable
 *   sw_max_cases      > 0: every switch NOT collapsed keeps only its first N (literal,target) pairs (the other case blocks become unreachable); 0 = leave them
 *   loop_skip_mask    bit j: loop j's header branch -> OpBranch to the loop's merge block (the loop body is never entered; body + continue blocks become unreachable)
 * The unreachable blocks are NOT deleted here (the caller runs the meaning-preserving prune passes of spv_reduce.c on the result). */
typedef struct { uint32_t sw_collapse_mask, sw_max_cases, loop_skip_mask; } lagfx_cause_cf_t;
typedef struct { uint32_t nswitch, nloop, sw_collapsed, sw_truncated, loops_skipped, cases_dropped; } lagfx_cause_cf_stats_t;
int lagfx_cause_cf(const uint32_t *in, size_t words, const lagfx_cause_cf_t *o, uint32_t **out, size_t *out_words, lagfx_cause_cf_stats_t *st, char *info, size_t cap);

/* ---- (b) framebuffer-fetch removal -----------------------------------------------------------------------------------------------------------------------------------
 * A "fetch read" is an OpImageRead whose image has Dim SubpassData (the input attachment the translator emits for Metal [[color(n)]]); read k = the k-th one in module order.
 *   LAGFX_CAUSE_FETCH_CONST       the reads selected by read_mask (0 = all) -> OpCopyObject of the constant (0.5, 0.5, 0.5, 1.0) (integers: 0, 0, 0, 1); variables / types / decorations stay
 *   LAGFX_CAUSE_FETCH_CONST_DROP  every read -> that constant AND the input attachments vanish: variables, their loads, their decorations / names, the entry-point interface entries,
 *                                 the SubpassData image + pointer types and OpCapability InputAttachment (read_mask must be 0)
 *   LAGFX_CAUSE_FETCH_SAMPLED     the SubpassData image types become plain 2D sampled images (Sampled=1), InputAttachmentIndex decorations and the capability are dropped, every read
 *                                 becomes OpImageFetch (same coordinate, Lod 0): the same shader reads a sampled-image descriptor instead (the pipeline layout row must say SAMPLED_IMAGE) */
/*   LAGFX_CAUSE_FETCH_ZERO_DROP   CONST_DROP with the constant (0, 0, 0, 0) (integers 0) instead of (0.5, 0.5, 0.5, 1.0): the value an input attachment that was cleared to transparent black reads. Used by the
 *                                 default-OFF production retry lagfx_pipeline_build_fallback (LAGFX_PIPE_FALLBACK_FETCH_STRIP=1); equivalent to the original ONLY while the attachment holds 0 at every read. */
enum { LAGFX_CAUSE_FETCH_CONST = 1, LAGFX_CAUSE_FETCH_CONST_DROP = 2, LAGFX_CAUSE_FETCH_SAMPLED = 3, LAGFX_CAUSE_FETCH_ZERO_DROP = 4 };
int lagfx_cause_fetch(const uint32_t *in, size_t words, int mode, uint32_t read_mask, uint32_t **out, size_t *out_words, uint32_t *nreads, char *info, size_t cap);

/* counts for the ladder (0 = not a module this code can parse) */
int lagfx_cause_count(const uint32_t *in, size_t words, uint32_t *nswitch, uint32_t *nloop, uint32_t *nreads);

#endif
