/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — semantics-preserving dead-code elimination for a finished SPIR-V module
 * src/air2spv/spv_dce.h
 *
 * Motivation (Henge docs/research reduce-round2.md, fbfetch-vs-minus13.md H2): the Adreno 840 compiler returns -13 for the 346 KB UberShader fragment module, which carries
 * 3135 Function variables (the translator allocates one per AIR alloca / SSA temp), most of them WRITE-ONLY, and thousands of stores into them. spirv-opt ADCE does nothing
 * on that module (variables are only dead through memory, which ADCE does not model without the local passes that inline everything). This pass removes:
 *   A  blocks unreachable from the function's entry block (a merge / continue target that a reachable construct names stays as a one-instruction stub);
 *   B  Function-storage variables that are never read (no load, no copy-source, not passed on, not selected/phi'd), with their stores and access chains;
 *   C  pure instructions whose result is unused (loads, access chains, arithmetic, conversions, composites, GLSL ExtInst, image sampling/queries);
 *   D  functions nobody calls (not the entry point);
 *   E  unused types / constants / OpUndef in the global section;
 * and the OpName / decorations of everything removed. Resource variables (Uniform*, StorageBuffer, Input/Output) are NEVER removed or renumbered: the descriptor layout is
 * derived from the SPIR-V and must not move. Ids are not renumbered (the bound is unchanged).
 * Fail-safe: if any kept instruction would use a removed id, or the module does not parse, the input is returned unchanged.
 */
#ifndef LAGFX_SPV_DCE_H
#define LAGFX_SPV_DCE_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t blocks, block_stubs, vars, stores, chains, pure, funcs, globals;   /* removed counts */
    uint32_t in_words, out_words;
} lagfx_spv_dce_stats_t;

/* In place on a malloc'd module: 1 = rewritten (*spv / *bytes replaced, the old buffer freed), 0 = nothing to do or not applicable (unchanged), -1 = out of memory (unchanged).
 * LAGFX_NO_SPV_DCE=1 makes it return 0 without looking. `st` may be NULL. */
int lagfx_spv_dce(uint8_t **spv, size_t *bytes, lagfx_spv_dce_stats_t *st);

#endif
