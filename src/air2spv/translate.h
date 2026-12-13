/*
 * libapplegfx-vulkan — Phase 5 AIR-module → SPIR-V module translator (skeleton)
 * src/air2spv/translate.h
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * Phase 5 entry point. Walks a parsed AIR module (`lagfx_air_module_t *`)
 * and produces a Vulkan-compliant SPIR-V module.
 *
 * Initial MVP: uses Phase 3 metadata helpers to discover the entry
 * point's stage (vertex / fragment), then dispatches to a known-shape
 * reference emitter. Real per-instruction semantic translation lands
 * incrementally as the air2spv emitter library grows.
 *
 * Stage discovery:
 *   - air.vertex      named-metadata present -> vertex shader
 *   - air.fragment    named-metadata present -> fragment shader
 *   - neither         -> error (LAGFX_ERR_PROTOCOL)
 *
 * Output for the MVP:
 *   - Vertex stage  -> emit_position (constant Position output)
 *   - Fragment stage-> emit_render_target (constant red output)
 *
 * Future work:
 *   - Walk function body instructions and dispatch per-opcode.
 *   - Map air.* intrinsic calls to OpExtInst / OpImageSample* / etc.
 *   - Resolve metadata-id operand types from the strings pool.
 */

#ifndef LIBAPPLEGFX_AIR2SPV_TRANSLATE_H
#define LIBAPPLEGFX_AIR2SPV_TRANSLATE_H

#include "air/bitcode_reader.h"
#include "libapplegfx-vulkan.h"  /* lagfx_status_t */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Translate an AIR module into a SPIR-V module.
 *
 * On success: *out_blob is malloc'd with the SPIR-V bytes; caller
 * owns it and must free. *out_size_bytes gives the byte length.
 *
 * Returns:
 *   LAGFX_OK             — success
 *   LAGFX_ERR_INVALID_ARG— NULL inputs
 *   LAGFX_ERR_PROTOCOL   — no recognized entry-point stage in the
 *                          module's named metadata
 *   LAGFX_ERR_OUT_OF_MEMORY — emitter ran out of memory
 */
lagfx_status_t
lagfx_air2spv_translate_module(const lagfx_air_module_t *m,
                                uint8_t                 **out_blob,
                                size_t                   *out_size_bytes);

/* Stage-interface link keys (see translate_function.h). */
#include "translate_function.h"

/* Fills `out` with the entry point's keys: outputs=true → the vertex output
 * struct members (in member order), outputs=false → the function arguments.
 * Returns false when the module has no usable entry-point metadata. */
bool lagfx_air_stage_keys(const lagfx_air_module_t *m, bool outputs, lagfx_stage_keys_t *out);

/* Process-wide stage-linker counters (fragment modules translated with a typed vs_out). */
void lagfx_air2spv_link_totals(lagfx_stage_link_totals_t *out);

/* Index of the module's entry function (the first non-static-init function with a body; (uint32_t)-1 if none) and the per-argument metadata of the entry point
 * (kind: 1 buffer / 2 texture / 3 sampler / 0 other; loc: air.location_index, -1 if none). Used by the config-driven specializer (air_spec.h). */
uint32_t lagfx_air_entry_function(const lagfx_air_module_t *m);
bool lagfx_air_entry_arg_meta(const lagfx_air_module_t *m, uint32_t arg_idx, int *kind, int *loc);
/* While set (per thread), lagfx_air2spv_translate_module_ex never falls back to the reference stub (a flat colour): a failed translation is an error. For callers that
 * translate a SPECIALIZED module and must keep the original on failure. */
void lagfx_air2spv_set_no_stub_fallback(int on);

/* Like lagfx_air2spv_translate_module; for a FRAGMENT module `vs_out` (the
 * paired vertex module's output keys) drives the stage-in Locations. */
lagfx_status_t
lagfx_air2spv_translate_module_ex(const lagfx_air_module_t *m,
                                  const lagfx_stage_keys_t *vs_out,
                                  uint8_t                 **out_blob,
                                  size_t                   *out_size_bytes);

/* OpUndef usage of a translated module (the translator substitutes OpUndef for operands it cannot resolve; one that reaches control flow makes the result driver
 * dependent). MAY-reach taint over the finished SPIR-V, see spv_undef_report.c.
 *   undef_defs      OpUndef instructions in the module (incl. unused pre-warmed placeholders)
 *   undef_used      of those, consumed by at least one function-body instruction
 *   reach_branch    OpBranchConditional whose condition may derive from an OpUndef
 *   reach_switch    OpSwitch whose selector may derive from an OpUndef
 *   reach_select_cond OpSelect whose condition may derive from an OpUndef
 *   reach_store     OpStore / OpReturnValue / OpImageWrite of a value that may derive from an OpUndef */
typedef struct {
    uint32_t undef_defs, undef_used, reach_branch, reach_switch, reach_select_cond, reach_store;
} lagfx_spv_undef_report_t;
void lagfx_spv_undef_analyze(const void *spv, size_t bytes, lagfx_spv_undef_report_t *out);

/* Process-wide totals of the report over every module lagfx_air2spv_translate_module_ex() produced (diagnostic counters; `modules` = translated modules,
 * `modules_ctl` = modules with reach_branch + reach_switch + reach_select_cond > 0). */
typedef struct { uint64_t modules, modules_ctl, undef_used, reach_ctl, reach_store, rejected; } lagfx_undef_totals_t;   /* rejected = modules refused because of modules_ctl (fail closed; LAGFX_ALLOW_UNDEF_CONTROL=1 disables) */
void lagfx_air2spv_undef_totals(lagfx_undef_totals_t *out);

/* One resource argument of the module's entry point, in FUNCTION-ARG ORDER
 * (the same order the translator assigns sequential SPIR-V bindings), with
 * its Metal resource index from Apple's own arg metadata.
 *
 * kind: 1 = buffer ([[buffer(n)]]), 2 = texture, 3 = sampler.
 * metal_index: the `air.location_index` of the arg — i.e. the Metal binding
 * slot the guest's SetVertexBuffers/SetFragmentBuffers/... index refers to.
 * -1 if the index could not be resolved.
 *
 * This is THE authoritative binding map: the Metal buffer index VARIES per
 * shader (UberCompositeVertex: mvp_matrix=[[buffer(1)]]; ViewportToNDC:
 * buffers 0/1/2; CA lock-screen composites: matrix at 2) — no fixed
 * convention exists, so slot-guessing heuristics (skip-one, MTXSCAN content
 * signatures) cannot be correct in general. */
typedef struct {
    uint8_t kind;
    int16_t metal_index;
    uint8_t written;    /* arg metadata carries air.write / air.read_write: a texture is a storage image, a buffer may be written by the shader */
} lagfx_air_arg_binding_t;

/* True when function arg `arg_idx` is a texture whose per-arg metadata carries
 * "air.write" or "air.read_write" (texture2d<T, access::write/read_write>). */
bool lagfx_air_arg_is_written_texture(const lagfx_air_module_t *m, uint32_t arg_idx);

/* True when entry-point argument `arg_idx` is a texture3d<...> (argument metadata air.arg_type_name). */
int lagfx_air_arg_scalar_class(const lagfx_air_module_t *m, uint32_t arg_idx);   /* fragment arg air.arg_type_name "uint4"/"int4"/...: 0 float/unknown, 1 unsigned, 2 signed */
int lagfx_air_arg_texture_texel_class(const lagfx_air_module_t *m, uint32_t arg_idx);   /* written texture arg: 0 float/unknown, 1 uint, 2 sint */
bool lagfx_air_arg_is_texture3d(const lagfx_air_module_t *m, uint32_t arg_idx);
bool lagfx_air_arg_is_buffer(const lagfx_air_module_t *m, uint32_t arg_idx);   /* entry-point argument metadata carries "air.buffer" (the route for opaque-pointer modules) */
bool lagfx_air_arg_is_texture1d_array(const lagfx_air_module_t *m, uint32_t arg_idx);   /* a sampled `texture1d_array<...>` entry-point argument (INFER) */
bool lagfx_air_arg_is_texture_array(const lagfx_air_module_t *m, uint32_t arg_idx);   /* a sampled `texture2d_array<...>` entry-point argument (INFER, see translate.c) */

/* Walk the entry point's air.vertex / air.fragment per-arg metadata and
 * return the resource args (buffers/textures/samplers) in arg order.
 * Returns the number of entries written (0 on any parse failure — callers
 * MUST treat 0 as "no mapping available" and fall back). */
size_t
lagfx_air_arg_bindings(const lagfx_air_module_t *m,
                        lagfx_air_arg_binding_t  *out,
                        size_t                    max);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* LIBAPPLEGFX_AIR2SPV_TRANSLATE_H */
