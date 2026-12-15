/*
 * libapplegfx-vulkan — compact structural summary of ONE SPIR-V module, for logging next to the VkResult of vkCreateGraphicsPipelines
 * src/vulkan/spv_feat.h
 *
 * Purely additive diagnostics (counting over the word stream, no module is changed, no decision reads it). It exists because the device logs
 * carry the SPIR-V of FAILED modules only (pipeline-build-fail-spv) and the structure statistics (g7-spv-stats) of modules >= 64 KB only, so a
 * property that separates failing from building modules cannot be read from one log (Adreno 730 -13, docs/adreno730-pipeline-13-analysis.md).
 *
 * "Location input" = an OpVariable in storage class Input decorated with Location (no BuiltIn). It counts as READ when its id is the pointer of an
 * OpLoad, the base of an access chain, the operand of an OpCopyObject or an argument of an OpFunctionCall inside a function body. An entry-point
 * interface listing alone is NOT a read (the unread vertex inputs of the Y700 vertex module vs 636d180b are listed and never loaded).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef LAGFX_VULKAN_SPV_FEAT_H
#define LAGFX_VULKAN_SPV_FEAT_H

#include <stddef.h>
#include <stdint.h>

#define LAGFX_SPV_FEAT_MAXCAP 16
#define LAGFX_SPV_FEAT_MAXLOC 12

struct lagfx_spv_feat {
    int      valid;                 /* header magic and a walkable word stream */
    uint32_t version;               /* header word 1 (0x00010400 = SPIR-V 1.4) */
    uint32_t bound;
    uint32_t words, instrs, functions, blocks, calls, func_params;
    uint32_t loops, switches, selection_merges, phis, selects, undefs;
    uint32_t access_chains, ptr_access_chains;   /* OpAccessChain/InBounds ; OpPtrAccessChain/InBoundsPtr */
    uint32_t fconvert, quantize_f16, ext_inst;
    uint32_t image_sample, image_fetch_gather, image_read_write, image_query;
    uint32_t entry_points, entry_iface;          /* interface ids listed by the (first) entry point */
    uint32_t in_loc_vars, in_loc_unread;         /* Location inputs ; of those never read (see above) */
    uint32_t n_in_loc, in_loc_no[LAGFX_SPV_FEAT_MAXLOC];             /* Location numbers of the Location inputs (first MAXLOC, ascending by SPIR-V id) */
    uint32_t n_unread_loc, unread_loc_no[LAGFX_SPV_FEAT_MAXLOC];     /* Location numbers of the never-read ones */
    uint32_t in_builtin_vars, out_vars;
    uint32_t ncap, cap_total, caps[LAGFX_SPV_FEAT_MAXCAP];   /* OpCapability values in declaration order */
    uint32_t extensions;
    uint32_t bad;                   /* instructions that did not fit (stream truncated there) */
};

void lagfx_spv_feat_scan(const void *spv, size_t bytes, struct lagfx_spv_feat *out);

/* One line of key=value text (no newline). Returns the length written (always NUL terminated when cap > 0). */
size_t lagfx_spv_feat_format(const struct lagfx_spv_feat *f, char *buf, size_t cap);

#endif
