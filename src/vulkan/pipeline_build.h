/* SPDX-License-Identifier: MIT */
#ifndef LIBAPPLEGFX_VULKAN_PIPELINE_BUILD_H
#define LIBAPPLEGFX_VULKAN_PIPELINE_BUILD_H

#include "libapplegfx-vulkan.h"
#include "render_pass.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef LAGFX_HAVE_VULKAN
#include <vulkan/vulkan.h>
#else
/* Vulkan-disabled stub build: declare opaque handles so this header
 * still parses. Callers under LAGFX_HAVE_VULKAN see real Vulkan types. */
typedef void *VkDevice;
typedef void *VkShaderModule;
typedef void *VkPipeline;
typedef void *VkPipelineLayout;
typedef void *VkDescriptorSetLayout;
typedef int   VkFormat;
#endif

#define LAGFX_VTX_MAX_BINDINGS 4u   /* vertex streams (Vulkan bindings) one descriptor may use; Vulkan guarantees 16 */

struct lagfx_vk_state;
/* OPTIONAL failure-bundle inputs (src/vulkan/pipeline_bundle.c). Only read when vkCreateGraphicsPipelines fails AND the bundle option is on (LAGFX_PIPEFAIL_BUNDLE_DIR, or
 * LAGFX_ARM64_DUMP=1 with a dump dir); never changes what is built. All pointers stay owned by the caller and must outlive the lagfx_pipeline_build() call. */
typedef struct {
    const struct lagfx_vk_state *vk;     /* the device the pipeline was built on (properties, enabled extensions / features); NULL = recorded as unknown */
    const uint8_t *vs_bc, *fs_bc;        /* the AIR bitcode both SPIR-V modules were translated from (NULL = not available) */
    size_t         vs_bc_bytes, fs_bc_bytes;
    const char    *vs_fn, *fs_fn;        /* Metal function names */
    const char    *origin;               /* free text: where the pipeline came from (e.g. "arm64 pso task=2 ref=30") */
} lagfx_pipeline_diag_t;

/**
 * MVP pipeline descriptor — fields hardcoded to match triangle.metallib
 * for first-pixel work. Will be extended in Stage 70b+ as wire-opcode
 * handlers populate more fields.
 */
typedef struct {
    VkShaderModule   vertex_shader;            /* required */
    VkShaderModule   fragment_shader;          /* required */
    VkPipelineLayout layout;                   /* required — Vulkan spec forbids VK_NULL_HANDLE */
    const char      *vertex_entry_point;       /* default: "main" if NULL */
    const char      *fragment_entry_point;     /* default: "main" if NULL */
    VkFormat         color_format;             /* default: VK_FORMAT_B8G8R8A8_UNORM */
    VkFormat         depth_format;             /* default: VK_FORMAT_UNDEFINED (no depth) */
    /* Vertex stage-in attributes (from lagfx_spv_reflect_vertex_inputs). When
     * n_vtx_inputs > 0, the pipeline gets a non-empty vertex-input state
     * (binding 0, tightly-packed R32..A32_SFLOAT) so the vertex shader's
     * stage-in reads come from the bound guest vertex buffer instead of an
     * unbound attribute (= 0 = degenerate positions = black). */
    uint8_t          vtx_in_loc[8];
    uint8_t          vtx_in_comp[8];            /* 1..4 components per attribute */
    uint8_t          vtx_in_class[8];           /* the shader input's declared scalar type: 0 unknown (no change), 1 float, 2 uint, 3 sint; a decoded integer format read by a float input is converted (UChar4 -> R8G8B8A8_USCALED) */
    uint8_t          n_vtx_inputs;
    /* Source of each reflected input in the vertex buffer, when the translator knew it (a driver-generated vertex fetch wrapper loads it from a constant offset; see
     * lagfx_spv_vertex_input_t). *_known[a] = 0 means unknown (offset 0 is valid, hence the flag; zero-initialised descriptors have no known source). */
    uint8_t          vtx_in_src_known[8];
    uint32_t         vtx_in_src_off[8];
    uint8_t          vtx_in_src_unfed[8];       /* 1 = the vertex fetch wrapper passes undef for this input (nothing is read from the buffer) */
    uint8_t          vtx_in_buf_known[8];
    uint32_t         vtx_in_buf[8];
    /* Real per-vertex stride decoded from the PSO's MTLVertexDescriptor
     * (lagfx_parse_pso_vertex_stride). 0 = unknown → fall back to round8(sum).
     * The round8 heuristic is wrong for the CoreAnimation composites (real 48,
     * heuristic 24) and smears the geometry into horizontal bands. */
    uint32_t         vtx_stride;
    /* Step function / step rate of the layout of the vertex buffer the attributes read (the MTLVertexBufferLayoutDescriptor of the serialized descriptor). The executor feeds ONE stream, so
     * they apply to the whole binding 0. vtx_step_func_plus1 = MTLVertexStepFunction + 1 (0 = default = perVertex, so every zero-initialised caller is unchanged; 1 constant, 2 perVertex,
     * 3 perInstance, 4 perPatch, 5 perPatchControlPoint); vtx_step_rate_plus1 = step rate + 1 (saturating), 0 = default = 1 (so a serialized rate of 0, which Metal does not define for these functions, stays distinguishable). Expressible: perVertex rate 1 (inputRate VERTEX); perInstance rate 1 (inputRate INSTANCE); perInstance
     * rate N >= 2 only with the instance-rate divisor (vtx_divisor_max below, VkVertexInputBindingDivisorDescription). Everything else (constant, patch kinds, perVertex with a rate other
     * than 1, a rate of 0 or above the device maximum) fails the pipeline (LAGFX_VIN_STEP_UNSUPPORTED), it is not read as per-vertex. Part of the descriptor identity (k_fields). */
    uint8_t          vtx_step_func_plus1;
    uint32_t         vtx_step_rate_plus1;
    /* The device's instance-rate divisor: maxVertexAttribDivisor when VK_KHR/EXT_vertex_attribute_divisor (or core 1.4) is ENABLED, 0 = not enabled (lagfx_vk_state::vtx_divisor_max). Copied by
     * the builders where vtx_fmt_valid is. Part of the descriptor identity: it decides whether a rate > 1 builds. */
    uint32_t         vtx_divisor_max;
    /* MORE THAN ONE vertex stream (arm64 serialized descriptors whose attributes name several Metal buffer slots). vtx_nbind 0 / 1 = the single stream described by vtx_stride / vtx_step_* above (Vulkan binding 0; every
     * existing caller, nothing below is read or hashed). 2..LAGFX_VTX_MAX_BINDINGS = Vulkan binding j reads Metal buffer slot vtx_b_slot[j] with stride vtx_b_stride[j] and the step function / rate vtx_b_step_*[j]
     * (same encoding as vtx_step_func_plus1 / vtx_step_rate_plus1; binding 0's values are the single-stream fields too). Needs pso_attr_buf_known: attribute k belongs to the binding whose slot is pso_attr_buf[k].
     * More distinct slots than LAGFX_VTX_MAX_BINDINGS are refused by the decoder (lagfx_a64_pdesc_to_vertex_desc), never merged or clamped. Part of the descriptor identity only when vtx_nbind >= 2 (k_fields_mb), so
     * single-stream pipelines keep the hash they had. */
    uint8_t          vtx_nbind;
    uint32_t         vtx_b_slot[LAGFX_VTX_MAX_BINDINGS];
    uint32_t         vtx_b_stride[LAGFX_VTX_MAX_BINDINGS];
    uint8_t          vtx_b_step_func_plus1[LAGFX_VTX_MAX_BINDINGS];
    uint32_t         vtx_b_step_rate_plus1[LAGFX_VTX_MAX_BINDINGS];
    /* GOAL-M2z: real per-attribute {MTLVertexFormat, offset} from the PSO
     * descriptor (sorted by offset; n_pso_attrs 0 = not decoded -> tight-pack
     * SFLOAT fallback). Fixes the rgba8 color attr read as SFLOAT NaN. */
    uint32_t         pso_attr_fmt[8];
    uint32_t         pso_attr_off[8];
    uint8_t          n_pso_attrs;
    /* Metal buffer index of each decoded attribute; valid when pso_attr_buf_known = 1 (arm64 PSO resolve). */
    uint32_t         pso_attr_buf[8];
    uint8_t          pso_attr_buf_known;
    /* 1 = the attributes come from a serialized MTLVertexDescriptor (arm64 PSO resolve): pso_attr_* are the only source of vertex layout for this pipeline, so a
     * reflected Location with no decoded attribute (n_pso_attrs < n_vtx_inputs, including 0) fails the pipeline (LAGFX_ERR_PROTOCOL, one warning with the counts)
     * instead of being float-packed from the reflection. 0 (every other caller, notably the x86 draw path, whose attribute list is parsed heuristically) keeps the
     * original rule: all decoded attributes when n_pso_attrs >= n_vtx_inputs, otherwise the reflected float tight-pack for all of them. */
    uint8_t          pso_attrs_serialized;
    /* Primitive topology as VkPrimitiveTopology + 1; 0 = default (TRIANGLE_LIST), so every existing caller is unchanged. */
    uint8_t          topology_plus1;
    /* OPTIONAL diagnostics (zero = unknown): the SPIR-V the two modules were made from and the enabled device-capability mask. Only read when vkCreateGraphicsPipelines
     * fails (failure log line, per-module vkCreateShaderModule check); never changes what is built. The caller keeps the words alive across the call. */
    const uint32_t  *vertex_spv;   size_t vertex_spv_bytes;
    const uint32_t  *fragment_spv; size_t fragment_spv_bytes;
    uint32_t         caps_enabled;
    /* Vertex-attribute formats of THE DEVICE this pipeline is built on (vtx_caps.h; lagfx_vk_state::vtx_fmt_mask / vtx_fmt_valid, set wherever caps_enabled is). vtx_fmt_valid = 0 (hand-built
     * descriptors, tests): every format the builder can produce is accepted. With it set, a format whose bit is clear is refused (LAGFX_VIN_FMT_UNSUPPORTED) - except R8G8B8A8_USCALED, for which the
     * attribute stays R8G8B8A8_UINT and the VERTEX SPIR-V is rewritten (float input -> uint input + OpConvertUToF, needs vertex_spv; without it the pipeline is refused). Part of the descriptor
     * identity (k_fields): the desc alone decides which vertex module is built. */
    uint32_t         vtx_fmt_mask;      /* low 32 bits of the per-device vertex format mask (lagfx_pdesc_vtxmask joins them) */
    uint32_t         vtx_fmt_mask_hi;   /* high bits */
    uint8_t          vtx_fmt_valid;
    uint32_t         air_vs_hash32, air_fs_hash32;   /* OPTIONAL diagnostics: high 32 bits of the guest shader bitcode hashes = the vs= / fs= of the g7-draw lines (0 = unknown); printed in the failure line only */
    /* Colour attachment 0 blend state. blend_set == 0 keeps the fixed premultiplied source-over below (every existing caller); blend_set == 1 uses these
     * Vulkan values (enable false = blending off, the factors/ops/mask are then ignored except the write mask). */
    uint8_t          blend_set, blend_enable;
    uint8_t          blend_const_dyn;   /* 1: a blend factor is CONSTANT_COLOR / ONE_MINUS_CONSTANT_COLOR / CONSTANT_ALPHA / ONE_MINUS_CONSTANT_ALPHA: VK_DYNAMIC_STATE_BLEND_CONSTANTS is enabled and the caller must
                                          * vkCmdSetBlendConstants before every draw (the static constants are not used) */
    uint32_t         blend_src_rgb, blend_dst_rgb, blend_op_rgb, blend_src_a, blend_dst_a, blend_op_a;   /* VkBlendFactor / VkBlendOp */
    uint32_t         color_write_mask;   /* VkColorComponentFlags */
    /* Several colour attachments: n_color 0/1 = the single attachment above (color_format, blend_*). n_color 2..4: attachment i has format color_formats[i]
     * (VK_FORMAT_UNDEFINED = an unused slot: nothing written) and the blend state above with write mask color_write_masks[i] (when independent_blend == 0 every
     * mask is forced to color_write_mask: without the device feature all attachments must be identical). */
    uint8_t          n_color, independent_blend;
    /* masks_valid: color_write_masks[] were decoded (an all-zero array is then a real "write nothing"); 0 = unknown, the builder uses 0xf for every slot.
     * slot_blend[i] (i >= 1): that attachment's own blend state when .set, used only with independent_blend; otherwise slot i copies attachment 0. */
    uint8_t          masks_valid;
    uint8_t          raster_samples;        /* VkSampleCountFlagBits value of the pipeline's rasterizationSamples (1, 2, 4, ...); 0 = 1. Must equal the sample count of every attachment it draws to (src/vulkan/msaa.h) */
    uint8_t          alpha_to_coverage;     /* VkPipelineMultisampleStateCreateInfo::alphaToCoverageEnable. NOT decoded from the guest pipeline descriptor [N]: set only by the injection hook lagfx_msaa_inject (src/vulkan/msaa_host.h) */
    uint8_t          sample_shading;        /* sampleShadingEnable (needs the sampleRateShading device feature: the caller checks lagfx_vk_state::have_sample_rate_shading); same provenance as above */
    uint32_t         min_sample_shading_permille;   /* minSampleShading * 1000 (0 = 1.0 when sample_shading is set) */
    uint8_t          raster_order_access;   /* set the colour-blend rasterization-order attachment access flag (framebuffer-fetch pipelines; needs the device feature) */
    struct { uint8_t set, enable; uint32_t src_rgb, dst_rgb, op_rgb, src_a, dst_a, op_a; } slot_blend[4];
    uint32_t         color_formats[4];
    uint32_t         color_write_masks[4];
    /* Encoder-state mode of the ARM64 executor (all zero = every existing caller unchanged). dyn_state != 0 makes cull mode, front face and depth bias dynamic
     * (Vulkan 1.3 core extended dynamic state; the caller checks the device) and, for the attachments named by ds_depth_format / ds_stencil_format (the
     * dynamic-rendering formats, VK_FORMAT_UNDEFINED = no such attachment; separate from the legacy depth_format above, which this builder ignores), depth test /
     * write / compare, stencil test / ops / masks / reference dynamic as well. no_color != 0: the pass has no colour attachment (one unused slot). */
    VkFormat         ds_depth_format, ds_stencil_format;
    uint8_t          dyn_state, no_color;
    /* With dyn_state: bit 0 = polygon mode dynamic (VK_DYNAMIC_STATE_POLYGON_MODE_EXT, triangle fill mode), bit 1 = depth clamp enable dynamic (VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT, depth clip mode). The
     * caller sets a bit only when the device enabled that feature (lagfx_vk_state::have_raster_poly_dyn / have_raster_clamp_dyn, opt-in LAGFX_RASTER_EXT=1); 0 = every existing caller unchanged. */
    uint8_t          dyn_raster;
    const lagfx_pipeline_diag_t *diag;   /* OPTIONAL, failure bundle only (see lagfx_pipeline_diag_t) */
    /* DIAGNOSTIC-ONLY hooks of the -13 matrix (src/vulkan/pipeline_matrix.c). Zero / NULL = nothing changes: no production caller sets them and a pipeline built with them zero is
     * exactly the one built before they existed.
     *   diag_gpci_pnext: structs appended to the pNext chain of the VkGraphicsPipelineCreateInfo after VkPipelineRenderingCreateInfo (VkRenderingAttachmentLocationInfo /
     *                    VkRenderingInputAttachmentIndexInfo).
     *   diag_render_pass (a VkRenderPass handle) != 0: build against that legacy render pass / subpass (no VkPipelineRenderingCreateInfo is chained). */
    const void      *diag_gpci_pnext;
    uint64_t         diag_render_pass;
    uint32_t         diag_subpass;
    /* PRODUCTION legacy-render-pass build (Vulkan 1.1 devices without dynamic rendering, or LAGFX_VK_FORCE_LEGACY_RENDERPASS): a VkRenderPass handle != 0 builds the pipeline
     * against that pass / subpass and chains NO VkPipelineRenderingCreateInfo. The pass must be COMPATIBLE with the attachments this desc names (lagfx_pipeline_render_desc()
     * -> lagfx_vk_render_pass_compat()). 0 = dynamic rendering, exactly as before. Takes precedence over diag_render_pass. */
    uint64_t         render_pass;
    uint32_t         subpass;
    /* diag_no_fragment != 0 (pipeline-reduce rows only): no fragment stage (fragment_shader may be VK_NULL_HANDLE) and rasterizerDiscardEnable = VK_TRUE (a vertex-only pipeline). */
    uint8_t          diag_no_fragment;
    uint32_t         diag_create_flags;   /* DIAGNOSTIC (pipeline-reduce): VkPipelineCreateFlags of the VkGraphicsPipelineCreateInfo; 0 in production */
    /* LOG ONLY (g7-pipe-spvfeat; no decision reads it, not part of any identity hash): the module in vertex_shader / fragment_shader is a VARIANT (pre-built table, runtime-specialized,
     * unnormalized-sampler rewrite) and NOT the one made from vertex_spv / fragment_spv. fragment_built_spv/_bytes = the variant's own SPIR-V when the caller still has it (pre-built table
     * entry), else NULL/0 (runtime-specialized: only its id, the hash of its SPIR-V, is kept). 0 everywhere = the modules are the ones made from the *_spv fields. */
    uint8_t          vertex_built_differs, fragment_built_differs;
    const void      *fragment_built_spv;
    size_t           fragment_built_bytes;
    uint64_t         fragment_built_id;
    /* IDENTITY ONLY (lagfx_pipeline_desc_hash, the learned quarantine key): the caller's hash of what selects this VkPipeline beyond the fields above and is only reachable
     * through handles here (descriptor binding-table key of `layout`, which rewritten shader variant the two modules are). Never read by the builder; 0 = nothing more. */
    uint64_t         ident_extra;
    /* LOG IDENTITY ONLY (g7-pipe-final in the builder): the guest pipeline object this build is for (ref, generation). Never read for any decision, never part of a hash or cache key; 0 = unknown. */
    uint32_t         log_ref;
    uint64_t         log_gen;
    /* Future fields (Stage 70b+):
     *   cull_mode, front_face, blend factor, depth-stencil state... */
} lagfx_pipeline_desc_t;

/**
 * Build a VkGraphicsPipeline from the MVP descriptor. Mirrors the
 * exact pipeline-build sequence used by tests/triangle-lavapipe-e2e.c
 * but parameterised on the two shader modules and color/depth formats.
 *
 * Uses VK_KHR_dynamic_rendering when available (the e2e test does).
 *
 * @param device  VkDevice handle (must outlive the returned VkPipeline)
 * @param desc    populated descriptor; both shader modules required
 * @param out_pipeline  receives the new VkPipeline on success
 * @return LAGFX_OK on success; LAGFX_ERR_INVALID_ARG on NULL inputs;
 *         LAGFX_ERR_BACKEND on Vulkan failures;
 *         LAGFX_ERR_PROTOCOL when a decoded vertex attribute has an unsupported Metal vertex format.
 */
lagfx_status_t lagfx_pipeline_build(VkDevice device,
                                    const lagfx_pipeline_desc_t *desc,
                                    VkPipeline *out_pipeline);

/* The attachments a pipeline built from `desc` draws to, as a render description (formats, sample count, default attachment layouts; width/height/views are left for the
 * caller): n_color colour slots (1..4, formats as the builder reads them) and, when dyn_state is set, one depth/stencil attachment named by ds_depth_format / ds_stencil_format
 * (one format; if both are set they must be equal). Feed it to lagfx_vk_render_pass_compat() and put the handle in desc->render_pass. no_color (a depth-only pass) needs dyn_state and a depth/stencil format and then has NO colour attachment (set desc->render_pass: the builder gives the blend state 0 attachments). Returns false for a shape the legacy
 * render-pass backend does not express: no_color without a depth/stencil format, no colour slot with a format at all, or different depth and stencil formats. A gap (UNDEFINED slot among
 * defined ones) IS expressed: it stays an unused slot of the pass. The caller then refuses the draw
 * cleanly instead of building a pipeline for the wrong pass. Resolve and input attachments are not part of the description. */
bool lagfx_pipeline_render_desc(const lagfx_pipeline_desc_t *desc, lagfx_render_desc_t *out);
/* Same, and says why a shape is refused (LAGFX_LR_NO_COLOR / _DS_MIXED / _NO_DS); *why may be NULL. */
bool lagfx_pipeline_render_desc_why(const lagfx_pipeline_desc_t *desc, lagfx_render_desc_t *out, lagfx_legacy_refuse_t *why);

/* While on, THIS thread's failing lagfx_pipeline_build() calls log nothing, write no bundle and start no matrix (the matrix / repro rebuild failing pipelines on purpose). */
void lagfx_pipeline_build_quiet(int on);

/* lagfx_pipeline_build, and when it FAILS a retry with the value-preserving variants that exist (today: the capability declarations that nothing in either module uses are
 * removed, lagfx_spv_variant_strip_caps - the program is unchanged, only declarations nothing needs go). The retry needs desc->vertex_spv / fragment_spv. *variant: 0 = the
 * original built (or nothing else applied), 1 = the stripped modules built. The original failure is logged / bundled exactly as before; a variant that builds is logged once.
 * Stub stages, dropped features and changed formats are NOT variants of this function. */
lagfx_status_t lagfx_pipeline_build_fallback(VkDevice device, const lagfx_pipeline_desc_t *desc, VkPipeline *out, uint32_t *variant);
/* TEST HOOK (0 in production): while non-zero the unmodified build of lagfx_pipeline_build_fallback is reported as failed without calling Vulkan. */
/* Fragment-shader colour outputs: bit i of *mask = the module declares an Output variable at Location i. Only the Output variables in the interface of the named Fragment entry point (NULL = "main") count. Declaration based: it does not follow OpStore. Returns false (mask all ones: assume every output is written) when the entry is missing, an Output cannot be placed (no Location, array/struct/matrix type, Component decoration), a table limit is hit, or the module is not SPIR-V. A colour attachment whose bit is clear is never written by the shader: Metal leaves such an attachment unmodified,
 * Vulkan writes UNDEFINED values into it unless its colorWriteMask is 0 (Adreno 730: NaN/Inf in a blended RGBA16F attachment, pass 28 slot1). */
bool lagfx_spv_fragment_output_mask(const uint32_t *spv, size_t words, const char *entry, uint32_t *mask);
/* counters: pipelines / attachments whose write was masked off; multi-attachment pipelines left alone because independentBlend is missing; scans that gave up (conservative: nothing masked) */
extern _Atomic uint64_t lagfx_pipeline_unwritten_masked_pipes, lagfx_pipeline_unwritten_masked_attachments, lagfx_pipeline_unwritten_skipped_no_indep_blend, lagfx_pipeline_unwritten_scan_gave_up;
extern int lagfx_pipeline_test_fail_original;
/* TEST SEAM (NULL in production): called with the module pair every fallback variant is about to build; a nonzero VkResult is reported as that variant's driver result without building it (how a host test makes the "driver" refuse a module that still has unread Location inputs). */
extern int32_t (*lagfx_pipeline_test_module_vr)(const uint32_t *vs, size_t vs_words, const uint32_t *fs, size_t fs_words);
#include <stdatomic.h>
extern _Atomic uint64_t lagfx_pipeline_fallback_tries;   /* rebuilds attempted by lagfx_pipeline_build_fallback (after a retryable failure with something to strip) */

/* OPT-IN -13 retry ladder (env LAGFX_PIPE_RETRY=1, default OFF; with it unset lagfx_pipeline_build_fallback behaves exactly as before). When the original build AND the variants above failed with VK_ERROR_UNKNOWN (-13)
 * the pipeline is rebuilt through an ordered, bounded list of the existing cause-isolation SPIR-V rewrites, cumulative, one driver call per rung that changes the module:
 *   S1-sink    fragment Input loads sunk to their use block                    SEMANTIC-PRESERVING (Input is read-only)
 *   S2-dce     unused globals / dead OpUndef / unread Inputs removed (both)    SEMANTIC-PRESERVING
 *   S3-idx32   64-bit dynamic vector indices -> 32-bit                         SEMANTIC-PRESERVING for in-range indices
 *   S4-spv13   SPIR-V 1.4 -> 1.3 (when nothing 1.4-only is used)               SEMANTIC-PRESERVING
 *   A1-undef0  composite OpUndef -> OpConstantNull                             APPROXIMATE (undefined -> zero)   } only with LAGFX_PIPE_RETRY_APPROX=1
 *   A2-nanmax  FMin/FMax/FClamp -> NMin/NMax/NClamp                            APPROXIMATE (NaN operands only)   }
 *   A3-fetch0  framebuffer-fetch reads -> (0,0,0,0), attachments + ROAA flag dropped  APPROXIMATE (exact only where the attachment reads 0) }
 * Each rung logs "g7-pipe-retry: rung=<id> ... vr=<VkResult>". Bounds: LAGFX_PIPE_RETRY_MAX (rungs that reach the driver, default 8, 1..16), LAGFX_PIPE_RETRY_BUDGET_MS (default 60000, checked BEFORE each rung: a driver call
 * in flight cannot be interrupted). The first success is cached per pipeline key (vs/fs hash + attachment / raster state): a later build of the same key goes straight to that rung (the failing original is not
 * compiled again); a key whose whole ladder failed is not walked again. VK_ERROR_DEVICE_LOST (or any VkResult other than -13) ends the ladder at once and is what lagfx_pipeline_build_last_result() keeps reporting, so the
 * callers' sticky device-lost latch still fires. *variant = 3 when a rung built. Whether any rung builds on an Adreno is NOT known. */
typedef struct {
    _Atomic uint64_t ladders;       /* ladders started (a -13 survived the other variants) */
    _Atomic uint64_t rungs_tried;   /* rungs that reached the driver */
    _Atomic uint64_t rungs_na;      /* rungs skipped: the rewrite changed nothing (same module as before) or did not apply */
    _Atomic uint64_t built;         /* ladders / cached rungs that produced a pipeline */
    _Atomic uint64_t exhausted;     /* ladders where every rung failed with -13 (or ran out of rungs) */
    _Atomic uint64_t cache_hits;    /* builds that went straight to the cached rung and built */
    _Atomic uint64_t cache_skips;   /* keys known to be exhausted: ladder not walked again */
    _Atomic uint64_t stop_lost;     /* ended by VK_ERROR_DEVICE_LOST */
    _Atomic uint64_t stop_other;    /* ended by another non -13 VkResult */
    _Atomic uint64_t stop_bound;    /* ended by LAGFX_PIPE_RETRY_MAX / LAGFX_PIPE_RETRY_BUDGET_MS */
} lagfx_pipe_retry_stats_t;
extern lagfx_pipe_retry_stats_t lagfx_pipe_retry_stats;
/* Forgets the success / exhausted cache and zeroes the counters (tests). */
void lagfx_pipe_retry_reset(void);
/* TEST HOOK (NULL in production): called before each rung's driver call with the rung id / index; a non-zero return is the VkResult that rung reports INSTEAD of calling the driver (an injected -13 / DEVICE_LOST). */
extern int32_t (*lagfx_pipe_retry_test_rung_vr)(const char *rung_id, unsigned rung_index);

/* VkResult of the calling thread's last vkCreateGraphicsPipelines inside lagfx_pipeline_build() (lagfx_pipeline_build itself only returns LAGFX_ERR_BACKEND). */
int32_t lagfx_pipeline_build_last_result(void);
int64_t lagfx_pipeline_build_last_vk_us(void);   /* wall time of this thread's last vkCreateGraphicsPipelines inside lagfx_pipeline_build(), microseconds; -1 = none reached (reset it to -1 before a call) */

/* FNV-1a 64 (historical offset basis 1469598103934665603, see pipeline_build.c) of a byte range = the "hash=" of the "pipeline-build-fail:" device log line (compare it with examples/dump-pairhash on a dump). */
uint64_t lagfx_pipeline_spv_hash(const void *data, size_t n);

VkFormat lagfx_pso_vertex_format_to_vk(uint32_t mtl_vertex_format);   /* VK_FORMAT_UNDEFINED = not handled */

#ifdef LAGFX_HAVE_VULKAN
/* Vertex-input state of desc (n_vtx_inputs > 0): binding 0 into *vbind, up to 8 attributes into vattr, their count into *out_n. Returns false (and the index of the first
 * attribute in *bad_attr) when a decoded PSO attribute has a Metal vertex format that is not in the table; that attribute's format is VK_FORMAT_UNDEFINED, the others
 * are filled normally. lagfx_pipeline_build() fails the pipeline with LAGFX_ERR_PROTOCOL in that case. */
/* Why lagfx_pipeline_vertex_input failed (reported through lagfx_pipeline_vertex_input_ex). */
enum { LAGFX_VIN_OK = 0, LAGFX_VIN_UNKNOWN_FMT, LAGFX_VIN_NO_ATTR, LAGFX_VIN_NO_ATTR_AT_OFFSET, LAGFX_VIN_AMBIGUOUS_OFFSET, LAGFX_VIN_INCOMPATIBLE, LAGFX_VIN_UNKNOWN_SRC, LAGFX_VIN_FMT_UNSUPPORTED /* the device lacks VERTEX_BUFFER_BIT for the chosen VkFormat (vtx_caps.h) */, LAGFX_VIN_STEP_UNSUPPORTED /* the layout's step function / rate has no Vulkan equivalent on this device (see vtx_step_func_plus1) */, LAGFX_VIN_MULTI_BINDING /* vtx_nbind >= 2 through an entry point that returns ONE binding (lagfx_pipeline_vertex_input*): use lagfx_pipeline_vertex_input_mb */, LAGFX_VIN_NO_BINDING /* vtx_nbind >= 2 and the chosen attribute's Metal buffer slot is not one of vtx_b_slot */ };
VkFormat lagfx_vin_adapt_class(VkFormat f, uint8_t cls);   /* Metal converts a fetched attribute to the shader-declared type: an unsigned integer format read by a float input becomes the SCALED format */
bool lagfx_pipeline_vertex_input_ex(const lagfx_pipeline_desc_t *desc, VkVertexInputBindingDescription *vbind,
                                    VkVertexInputAttributeDescription vattr[8], uint32_t *out_n, uint32_t *bad_attr, int *why);
bool lagfx_pipeline_vertex_input(const lagfx_pipeline_desc_t *desc, VkVertexInputBindingDescription *vbind,
                                 VkVertexInputAttributeDescription vattr[8], uint32_t *out_n, uint32_t *bad_attr);
/* The same for every stream: vbind[0 .. *out_nbind) (LAGFX_VTX_MAX_BINDINGS entries of room; 1 for a single-stream descriptor, vtx_nbind otherwise), and vattr[a].binding names the stream of attribute a. */
bool lagfx_pipeline_vertex_input_mb(const lagfx_pipeline_desc_t *desc, VkVertexInputBindingDescription vbind[LAGFX_VTX_MAX_BINDINGS], uint32_t *out_nbind,
                                    VkVertexInputAttributeDescription vattr[8], uint32_t *out_n, uint32_t *bad_attr, int *why);
#endif

#ifdef __cplusplus
}
#endif

static inline uint64_t lagfx_pdesc_vtxmask(const lagfx_pipeline_desc_t *d) { return (uint64_t)d->vtx_fmt_mask | ((uint64_t)d->vtx_fmt_mask_hi << 32); }
static inline void lagfx_pdesc_set_vtxmask(lagfx_pipeline_desc_t *d, uint64_t m) { d->vtx_fmt_mask = (uint32_t)m; d->vtx_fmt_mask_hi = (uint32_t)(m >> 32); }

/* Pure (no Vulkan). The step function / rate of vertex stream j of desc (j = 0 for a single-stream descriptor), in the vtx_step_*_plus1 encoding. */
static inline uint32_t lagfx_pdesc_step_func_plus1(const lagfx_pipeline_desc_t *d, uint32_t j) { return d->vtx_nbind >= 2u && j < LAGFX_VTX_MAX_BINDINGS ? d->vtx_b_step_func_plus1[j] : d->vtx_step_func_plus1; }
static inline uint32_t lagfx_pdesc_step_rate_plus1(const lagfx_pipeline_desc_t *d, uint32_t j) { return d->vtx_nbind >= 2u && j < LAGFX_VTX_MAX_BINDINGS ? d->vtx_b_step_rate_plus1[j] : d->vtx_step_rate_plus1; }
/* Pure. Every stream's step function / rate has a Vulkan form on a device whose instance-rate divisor maximum is desc->vtx_divisor_max (the rule lagfx_pipeline_build applies; false = the pipeline
 * fails with LAGFX_VIN_STEP_UNSUPPORTED). A descriptor with no vertex input is trivially true. */
static inline bool lagfx_pdesc_step_supported(const lagfx_pipeline_desc_t *d) {
    if (!d->n_vtx_inputs) return true;
    for (uint32_t j = 0; j < (d->vtx_nbind >= 2u ? d->vtx_nbind : 1u) && j < LAGFX_VTX_MAX_BINDINGS; j++) {
        const uint32_t sf = lagfx_pdesc_step_func_plus1(d, j), sr = lagfx_pdesc_step_rate_plus1(d, j) ? lagfx_pdesc_step_rate_plus1(d, j) - 1u : 1u;
        if (sf == 0u || sf == 2u) { if (sr != 1u) return false; }                                   /* perVertex: one fetch per vertex */
        else if (sf == 3u) { if (!(sr == 1u || (sr >= 2u && sr <= d->vtx_divisor_max))) return false; }   /* perInstance: divisor = rate */
        else return false;                                                                           /* constant, perPatch, perPatchControlPoint */
    }
    return true;
}
/* Pure. The largest step rate of a perInstance stream (1 = none above 1): a rate above 1 with a base instance needs supportsNonZeroFirstInstance. */
static inline uint32_t lagfx_pdesc_max_instance_rate(const lagfx_pipeline_desc_t *d) {
    uint32_t m = 1u;
    if (!d->n_vtx_inputs) return m;
    for (uint32_t j = 0; j < (d->vtx_nbind >= 2u ? d->vtx_nbind : 1u) && j < LAGFX_VTX_MAX_BINDINGS; j++)
        if (lagfx_pdesc_step_func_plus1(d, j) == 3u && lagfx_pdesc_step_rate_plus1(d, j) > 2u && lagfx_pdesc_step_rate_plus1(d, j) - 1u > m) m = lagfx_pdesc_step_rate_plus1(d, j) - 1u;
    return m;
}


struct lagfx_vk_state;
/* Replay of a captured descriptor: its vtx_fmt_mask / vtx_fmt_valid / vtx_in_class describe the device that CAPTURED it, which is not necessarily this one.
 * Default (LAGFX_REPLAY_VTXFMT unset or "device"): the descriptor adopts THIS device's probed vertex-format mask, so the build takes the path this device needs (native SCALED fetch or the
 * shader-side conversion). LAGFX_REPLAY_VTXFMT=original keeps the captured mask (reproduces the capturing device's translation path; a format this device cannot fetch is then refused or
 * built unprobed exactly as the capture did). Returns 1 when the descriptor was changed. */
int lagfx_vk_adopt_vtxcaps(const struct lagfx_vk_state *vk, lagfx_pipeline_desc_t *d);

#endif /* LIBAPPLEGFX_VULKAN_PIPELINE_BUILD_H */
