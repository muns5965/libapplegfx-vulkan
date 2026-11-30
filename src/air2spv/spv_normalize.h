/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — semantics-preserving normalisation of a finished SPIR-V module (src/air2spv/spv_normalize.c).
 *
 * Removes constructs that spirv-val rejects and that lavapipe / Turnip tolerate but the Qualcomm stock driver answers with VK_ERROR_UNKNOWN (-13) for the whole pipeline
 * (proven for the first one: the 444 B attachment_clear bundle 0617546b, vertex stage alone, ledger 153 / task #2):
 *   N1  OpUConvert / OpSConvert whose operand already has the RESULT type            -> OpCopyObject  (a same-width integer "extension" is the identity)
 *   N2  OpUConvert / OpSConvert between two integer types of the SAME width (sign differs) -> OpBitcast (the bit pattern is kept; a zero / sign extension of zero bits is nothing)
 *   N3  OpFConvert whose operand already has the result type                          -> OpCopyObject
 * Scalars and vectors (equal component count); every rewrite keeps the instruction length (4 words) and the result id, so no id moves and no layout changes. A module that has
 * none of them is returned UNCHANGED (0). Idempotent. LAGFX_NO_SPV_NORMALIZE=1 makes it a no-op.
 * The translator itself no longer emits these for the known sites (translate_function.c emit_int_cast_op); this pass is the net under every other (or future) site.
 */
#ifndef LAGFX_SPV_NORMALIZE_H
#define LAGFX_SPV_NORMALIZE_H

#include <stddef.h>
#include <stdint.h>

typedef struct { uint32_t same_type_int, same_width_int, same_type_float; } lagfx_spv_normalize_stats_t;

/* In place on a malloc'd module (the buffer is edited, never reallocated): 1 = rewritten, 0 = nothing to do / not applicable (also malformed input: left untouched). `st` may be NULL. */
int lagfx_spv_normalize(uint8_t *spv, size_t bytes, lagfx_spv_normalize_stats_t *st);

#endif
