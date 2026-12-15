/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — DIAGNOSTIC SPIR-V rewrites for the pipeline repro's variant matrix (src/vulkan/pipeline_repro.c).
 * NEVER used by the normal pipeline path. Each rewrite works on a COPY and reports how many places it changed; 0 = the variant does not apply to this module.
 * Pure C, no Vulkan headers.
 */
#ifndef LIBAPPLEGFX_VULKAN_SPV_VARIANTS_H
#define LIBAPPLEGFX_VULKAN_SPV_VARIANTS_H

#include <stddef.h>
#include <stdint.h>

/* Every rewrite: in = SPIR-V words; *out = malloc'd result (caller frees; NULL when 0 changes or on error); returns the number of changes, or -1 on a malformed module / OOM.
 * `info` (may be NULL, cap bytes) receives a short human-readable note. */

/* (e) 64-bit OpVectorExtractDynamic / OpVectorInsertDynamic index -> OpUConvert to 32 bit first. Value-preserving for an in-range index (out-of-range is undefined in SPIR-V anyway). */
int lagfx_spv_variant_index32(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
/* (f) drops the Int8 / Int16 / Float16 / Int64 capability declarations (and the 8/16-bit storage capabilities that depend on them) that NOTHING in the module uses (no OpType of that
 * width). A capability that is in use is kept and named in `info`: it cannot be stripped without changing the program. */
int lagfx_spv_variant_strip_caps(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
/* (g) OpUndef of a composite type (vector / matrix / array / struct) -> OpConstantNull (hoisted to the module scope when it was inside a function). CHANGES MEANING: undefined -> zero. */
int lagfx_spv_variant_undef_composites(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);

/* (h) ONLY the struct- and pointer-typed OpUndef -> OpConstantNull (hoisted like (g)); vector / scalar OpUndef stay. CHANGES MEANING for a struct undef that is consumed (undefined -> zero). */
int lagfx_spv_variant_undef_struct_ptr(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
/* (i) drops every OpUndef that nothing references (value-preserving; isolates "an unused OpUndef of a type the driver may dislike" from everything else). */
int lagfx_spv_variant_drop_dead_undef(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);

/* (j) ONLY the struct-typed OpUndef -> OpConstantNull (no pointer): (h) minus the pointer-typed ones. CHANGES MEANING for a consumed struct undef. */
int lagfx_spv_variant_undef_struct(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);

/* (k) ONLY the OpReturnValue operands that are an OpUndef -> a fresh OpConstantNull (the OpUndef and its other uses stay). CHANGES MEANING for a returned undef (undefined -> zero). */
int lagfx_spv_variant_undef_returns(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
/* (n) D2 candidate: GLSL.std.450 FMin / FMax / FClamp -> NMin / NMax / NClamp (a NaN operand yields the other operand). CHANGES MEANING for NaN inputs only. The translator has the same switch at
 * the source (LAGFX_SPV_NANMAX=1, opt-in, default off); this rewrite applies it to an already translated module for the repro / reduce ladders. */
int lagfx_spv_variant_nanmax(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
/* (o) Input-variable OpLoads whose uses all sit in one OTHER block of the function are moved to just before their first use (shortens the live range of the varying value; value-preserving, Input is read-only). */
int lagfx_spv_variant_sink_input_loads(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
/* (M2) SPIR-V 1.4 -> 1.3 (version word, OpEntryPoint interface lists trimmed to Input / Output variables, scalar-condition OpSelect of a vector rewritten with a bool-vector condition) when the module uses no other 1.4-only feature (OpCopyLogical, OpPtrEqual/NotEqual/Diff, aggregate OpSelect, ...); 0 = refused / not 1.4 (reason in info),
 * otherwise 1 + the number of interface ids dropped. Value-preserving. */
int lagfx_spv_variant_downgrade13(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
/* (M3b / M4a) input-attachment renumbering read from the module (InputAttachmentIndex k marks an input attachment). mode 0: input attachments -> Binding k, every other descriptor variable
 * shifted up by `nia`; mode 1: input attachments -> DescriptorSet 1, Binding k. The pipeline layout must be renumbered the same way. Value-preserving then. */
int lagfx_spv_variant_ia_rebind(const uint32_t *in, size_t words, unsigned mode, uint32_t nia, uint32_t **out, size_t *out_words, char *info, size_t cap);


/* (M17..M20) shader-BODY variants, see spv_variants.c */
int lagfx_spv_variant_flatten_agg(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
int lagfx_spv_variant_half_roundtrip(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
int lagfx_spv_variant_dce_globals(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
int lagfx_spv_variant_splat_scalar(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);
int lagfx_spv_variant_drop_unused_inputs(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);

/* PRODUCTION (used by lagfx_pipeline_build, see vtx_caps.h): the 32-bit float Input variables at the Locations of loc_mask (bit L = Location L) are declared as 32-bit unsigned scalar / vector inputs and each
 * OpLoad of one is followed by OpConvertUToF into the original result id: the value a R8G8B8A8_USCALED fetch would give, for an R8G8B8A8_UINT attribute. Returns the number of inputs rewritten, 0 for an empty
 * mask, -1 (no output; reason in info) when it does not apply (absent / non-float / Component / any use other than OpLoad) - the caller must then refuse the pipeline. */
/* Signed generalisation: Locations of u_mask are fetched as 32-bit UNSIGNED (OpConvertUToF), Locations of s_mask as 32-bit SIGNED integers (OpConvertSToF); same applicability rules and return value. */
int lagfx_spv_variant_float_inputs_as_int(const uint32_t *in, size_t words, uint32_t u_mask, uint32_t s_mask, uint32_t **out, size_t *out_words, char *info, size_t cap);
int lagfx_spv_variant_float_inputs_as_uint(const uint32_t *in, size_t words, uint32_t loc_mask, uint32_t **out, size_t *out_words, char *info, size_t cap);


/* PRODUCTION (framebuffer-fetch split, docs/field-audit-fetch-split.md section 7): OpLoad of the InstanceIndex / BaseInstance / BaseVertex built-ins read a PushConstant block { uint inst_add, base_instance, base_vertex } instead:
 * InstanceIndex -> (load) + inst_add, BaseInstance -> base_instance, BaseVertex -> base_vertex. Returns the number of loads rewritten, 0 = none read (no output), -1 = does not apply (reason in info; no output). */
#define LAGFX_IBR_PC_BYTES 12u
int lagfx_spv_variant_instbase(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap);

/* Minimal valid stage stubs ("main"; vertex writes gl_Position = (0,0,0,1) and has no inputs / outputs; fragment writes nothing). */
extern const uint32_t lagfx_stub_vs_spv[67], lagfx_stub_fs_spv[32];

#endif
