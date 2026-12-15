/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan - controlled-variable rewrites of the VERTEX INPUT interface of one vertex module (DIAGNOSTIC only, used by the pipeline-repro --vsx rows; never by the normal build path).
 *
 * Purpose: the Adreno 730 -13 "class S" data says a vertex shader with exactly two declared-but-never-read Location inputs fails vkCreateGraphicsPipelines and one with a single unread input
 * builds (docs/adreno730-pipeline-13-analysis.md, docs/y700-0813-mapped-view-and-adreno13.md section 2.3). The rewrites below change ONE property of that interface at a time (how many inputs are
 * declared, which Locations, their scalar type / width) and leave every instruction of the function body alone. They are pure SPIR-V word rewrites (no spirv-opt), each result is meant to be checked
 * with spirv-val; they do not change what any VALUE the shader computes (an unread input is not read; a dropped / added / retyped input is never referenced by the body).
 */
#ifndef LAGFX_VULKAN_SPV_VSX_H
#define LAGFX_VULKAN_SPV_VSX_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint32_t id;        /* the OpVariable id */
    uint32_t loc;       /* Location decoration */
    uint32_t kind;      /* scalar type: 1 float32, 2 uint32, 3 int32, 0 other (half, 64-bit, struct ...) */
    uint32_t ncomp;     /* 1 scalar, 2..4 vector */
    bool read;          /* some instruction of a function body names the variable (OpLoad / OpAccessChain ...) */
} lagfx_vsx_in_t;

/* Input variables that carry a Location, in declaration order (BuiltIn inputs are skipped). Returns the count (<= max), -1 on a malformed module. Only the first `max` are stored. */
int lagfx_vsx_inputs(const uint32_t *w, size_t nw, lagfx_vsx_in_t *out, uint32_t max);

enum { LAGFX_VSX_DROP = 1, LAGFX_VSX_RELOC, LAGFX_VSX_RETYPE, LAGFX_VSX_ADD };
typedef struct {
    int op;
    uint32_t loc;        /* DROP / RETYPE: the variable at this Location; RELOC: the old Location; ADD: the new variable's Location */
    uint32_t to_loc;     /* RELOC: the new Location (every RELOC of one call is applied simultaneously, so Locations can be swapped / permuted) */
    uint32_t kind, ncomp;/* RETYPE / ADD: new scalar type (1 float 2 uint 3 int) and width 1..4 */
} lagfx_vsx_op_t;

/* Applies the ops to a COPY. DROP and RETYPE refuse a variable the body reads; ADD refuses a Location already declared. Returns 1 (out = malloc'd words, *out_words), -1 on error with the reason
 * in info (nothing allocated). info also receives a one-line summary on success. */
int lagfx_vsx_apply(const uint32_t *w, size_t nw, const lagfx_vsx_op_t *ops, uint32_t nops, uint32_t **out, size_t *out_words, char *info, size_t cap);

#endif
