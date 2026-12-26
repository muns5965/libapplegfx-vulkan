/*
 * libapplegfx-vulkan — ARM64 pipeline-state resolver (guest serialized render pipeline -> shader modules + vertex layout + descriptor layout).
 * src/protocol/arm64_pipeline.h
 *
 * Reference: Apple's devices/pvg_metal.m makeSerialized (tag 0xe: {tag, size, ref, length, data}, data = Apple's private serialized
 * MTLRenderPipelineDescriptor, read by -newRenderPipelineDescriptorWithSerializedData:deserializationContext:) and makeFunction (a function
 * object, type 6: {u64 library VA, u32 length, u32 tag, u32 size}; the library is a metallib whose first function is used).
 *
 * What is NOT known: the descriptor body is read by a private Metal SPI, so its token layout is not documented by pvg_metal.m. This module reuses
 * what the x86 side learned of the same serialization (object_resolver.c: `04 <u32>` tokens; function refs are tokens whose value names a
 * function-typed object; vertex attributes `01 04 fmt 02 04 off 03 04 bufidx`; strides `04 <v> 02|01`), UNVERIFIED on real ARM64 guest data:
 * set LAGFX_ARM64_DUMP=1 (arm64_dump.c) to capture the real descriptors. Colour attachment formats, blend and depth/stencil are NOT decoded:
 * the pass's render-target format is used, and the rest are counted stubs (diag2.exec.pipe.stub_*). Depth/stencil and raster state are not pipeline
 * state in Metal: they are encoder state (arm64_depth_stencil.h, arm64_exec_run.c) and are applied as Vulkan dynamic state.
 */
#ifndef LAGFX_PROTOCOL_ARM64_PIPELINE_H
#define LAGFX_PROTOCOL_ARM64_PIPELINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "state.h"

#define LAGFX_A64_PIPE_MAX_BLOB   (256u << 10)   /* serialized descriptor bytes read */
#define LAGFX_A64_LIB_MAX         (4u << 20)     /* metallib bytes read per function object */
#define LAGFX_A64_PDESC_MAX_REFS  16u
#define LAGFX_A64_PDESC_MAX_ATTRS 8u
#include "arm64_limits.h"
#define LAGFX_A64_FRAG_BINDING_BASE 16u          /* the LEAST first binding of the fragment stage: fragment-stage SPIR-V bindings are offset by max(this, first binding after the vertex stage's, see lagfx_a64_frag_base) */

/* The offset the fragment module's bindings get: LAGFX_A64_FRAG_BINDING_BASE, or - when the vertex module declares more resources than that - the first binding after
 * the vertex module's (the stages' ranges never overlap). Pure. */
uint32_t lagfx_a64_frag_base(const uint8_t *vspv, size_t vsz);

/* The translator numbers an input attachment by position in the module's binding table (no fixed number): its colour attachment is its InputAttachmentIndex. */

/* Why a framebuffer-fetch (input attachment) binding cannot be built; LAGFX_A64_FBF_OK = it can. Pure: shared by the resolver and tools/dump-bindings. */
enum { LAGFX_A64_FBF_OK = 0, LAGFX_A64_FBF_VERTEX_STAGE, LAGFX_A64_FBF_NO_LOCAL_READ, LAGFX_A64_FBF_BINDING_RANGE, LAGFX_A64_FBF_TOO_MANY, LAGFX_A64_FBF_REASONS };
/* attachment = the variable's InputAttachmentIndex (LAGFX_SPV_NO_ROLE when the module has none: refused); n_bind = bindings taken so far. */
int lagfx_a64_fbfetch_check(int stage, bool have_local_read, uint32_t attachment, uint32_t n_bind);
const char *lagfx_a64_fbfetch_reason_name(int reason);

typedef struct { uint32_t fmt, off, bufidx; } lagfx_a64_vattr_t;

/* Colour attachment 0 of the serialized descriptor (record `00 04 <idx 0>` followed by `kk 04 <u32>` tokens, keys in MTLRenderPipelineColorAttachmentDescriptor
 * declaration order: 1 pixelFormat, 2 blendingEnabled, 3 sourceRGB, 4 destinationRGB, 5 rgbOp, 6 sourceAlpha, 7 destinationAlpha, 8 alphaOp, 9 writeMask; a
 * property at its Metal default is not serialized). Evidence: all 43 descriptors of the device dump (pixelFormat values 70/80/115 are RGBA8Unorm/BGRA8Unorm/
 * RGBA16Float, the blend values are valid MTLBlendFactor values and the common 4=5,7=5 pair is the premultiplied source-over the compositor uses). Key 2 is blendingEnabled and an absent key means disabled
 * (13 descriptors carry factors without it): this matches an independent implementation of the same serialization that renders macOS screens (medfa12/
 * apple-silicon-anyos-project, GPL: only the token meanings were compared, no code taken). found = the record was recognised; otherwise every field is the Metal default and the caller keeps its fixed state. */
typedef struct { bool enabled_token, any_blend_token; uint8_t enabled_value, src_rgb, dst_rgb, op_rgb, src_a, dst_a, op_a; } lagfx_a64_att_blend_t;   /* one attachment's blend tokens (Metal defaults when absent) */
typedef struct { bool found; uint8_t mask, ntok; uint32_t pixfmt; lagfx_a64_att_blend_t b; } lagfx_a64_slot_t;   /* one decoded colour attachment record (Metal pixelFormat / blend tokens / writeMask) */
typedef struct {
    lagfx_a64_slot_t slot[4];                     /* every attachment record of the descriptor, by slot (found == false: absent or malformed) */
    uint8_t n_att;                                /* number of leading slots decoded */
    lagfx_a64_att_blend_t a1;                     /* attachment 1's blend tokens (keys 2..8 after its pixel format), valid when found1 */
    bool found, any_blend_token, enabled_token, found1;
    uint8_t enabled_value, mask1;                 /* key-2 value; attachment 1's writeMask (default 0xf) */
    uint32_t pixfmt, pixfmt1;                     /* attachment 1: `03 00 04 01 ...` record that follows attachment 0 (found1) */
    uint8_t src_rgb, dst_rgb, op_rgb, src_a, dst_a, op_a, mask;   /* MTLBlendFactor / MTLBlendOperation / MTLColorWriteMask values (defaults: 1,0,0,1,0,0,0xf) */
} lagfx_a64_blend_t;

/* Colour-attachment descriptor decode (offset-table grammar, 1..4 attachments); found == false when no well-formed record exists. Exposed for tests. */
void lagfx_a64_decode_color_att(const uint8_t *b, uint32_t limit, lagfx_a64_blend_t *o);
static inline bool lagfx_a64_blend_on(const lagfx_a64_blend_t *b) { return b->enabled_token && b->enabled_value != 0u; }
/* setBlendColor payload: four little-endian f32 (red, green, blue, alpha). A NaN component reads as 0 (Vulkan: undefined for NaN); values are passed as given (VkCmdSetBlendConstants takes any float; the clamp, if any, belongs to the blend equation). */
static inline void lagfx_a64_blend_color_decode(const uint8_t *rec, float out[4]) {
    for (int i = 0; i < 4; i++) {
        uint32_t u = (uint32_t)rec[4 * i] | ((uint32_t)rec[4 * i + 1] << 8) | ((uint32_t)rec[4 * i + 2] << 16) | ((uint32_t)rec[4 * i + 3] << 24);
        float f; memcpy(&f, &u, 4);
        out[i] = f == f ? f : 0.0f;
    }
}
/* MTLBlendFactor 11..14 (BlendColor, OneMinusBlendColor, BlendAlpha, OneMinusBlendAlpha) read the encoder's blend colour: the pipeline needs dynamic blend constants. */
static inline bool lagfx_a64_blend_uses_constant(uint32_t src_rgb, uint32_t dst_rgb, uint32_t src_a, uint32_t dst_a) {
    return (src_rgb >= 11u && src_rgb <= 14u) || (dst_rgb >= 11u && dst_rgb <= 14u) || (src_a >= 11u && src_a <= 14u) || (dst_a >= 11u && dst_a <= 14u);
}

typedef enum { LAGFX_A64_ROOT_NA = 0, LAGFX_A64_ROOT_OK, LAGFX_A64_ROOT_MALFORMED, LAGFX_A64_ROOT_MISSING, LAGFX_A64_ROOT_SAME, LAGFX_A64_ROOT_BAD_TYPE, LAGFX_A64_ROOT_N } lagfx_a64_root_status_t;
const char *lagfx_a64_root_status_name(int st);

typedef struct {
    uint32_t tag, size, ref, length;             /* header words 0..3 */
    uint32_t nrefs, refs[LAGFX_A64_PDESC_MAX_REFS];   /* the functions the descriptor names: tag 0xe + root_status OK = { vertex (root tag 1), fragment (root tag 2) } exactly; tile (0x33) = { root tag 1 }; tag 0xe with a bad root = none; other shapes = the scanned tokens */
    uint32_t root_status, root_ref1, root_ref2;  /* lagfx_a64_root_status_t; root tags 1 / 2 as serialized (0 = absent) */
    uint32_t nscan, scan[LAGFX_A64_PDESC_MAX_REFS];   /* diagnostic: every `04 <u32>` token naming a function (first-seen order); NEVER used to pick a render pipeline's stages */
    uint32_t nattrs; lagfx_a64_vattr_t attrs[LAGFX_A64_PDESC_MAX_ATTRS];   /* sorted by offset */
    uint32_t stride;                             /* 0 = not found */
    uint32_t step_func, step_rate;               /* layout of the attributes' buffer: tag 1 / tag 2 as serialized (MTLVertexStepFunction: 0 constant, 1 perVertex, 2 perInstance, 3 perPatch, 4 perPatchControlPoint; INFER: Apple's public enum); a property that is
                                                  * not serialized is its default: perVertex (1) / rate 1. Also 1 / 1 whenever the structured layout was not decoded (legacy scan). */
    /* every vertex stream: the distinct Metal buffer slots the attributes name, in order of first appearance in attrs[] (stream[0] is the stream of stride / step_func / step_rate above). nstreams = 0 when the structured
     * layout was not decoded (legacy scan: one stride only, so a layout with attributes on several buffers cannot be told apart). A stream without a layout entry has stride 0, perVertex, rate 1. */
    uint32_t nstreams;
    struct { uint32_t buf, stride, step_func, step_rate; } stream[LAGFX_A64_PDESC_MAX_ATTRS];
    lagfx_a64_blend_t color0;
} lagfx_a64_pdesc_t;

/* Pure (no guest memory, no Vulkan): decodes the header and scans the body. is_fn(ctx, ref) says whether `ref` names a function object (NULL = every
 * nonzero value counts). False if shorter than the 16-byte header. */
bool lagfx_a64_pdesc_decode(const uint8_t *blob, uint32_t n, bool (*is_fn)(void *ctx, uint32_t ref), void *ctx, lagfx_a64_pdesc_t *out);

/* FNV-1a 64 of a byte range (object and payload identity in caches and logs). */
uint64_t lagfx_a64_hash64(const void *data, size_t n);
uint64_t lagfx_a64_hash64_fast(const void *data, size_t n);   /* capture blob dedup key only (see arm64_pipeline.c); NOT the shader / pipeline identity */

/* Reads the serialized payload an object entry points at (size = entry[0] >> 8, capped at LAGFX_A64_PIPE_MAX_BLOB). Returns a malloc'd buffer (caller
 * frees) and its length, or NULL. *full_size gets the uncapped size. */
uint8_t *lagfx_a64_read_payload(lagfx_protocol_t *p, const lagfx_task_entry_t *task, const uint32_t entry[3], uint32_t *len, uint32_t *full_size);

/* Function object (type 6): reads the library it names. malloc'd, caller frees; *lib_len / *lib_va set. NULL on any failure. */
uint8_t *lagfx_a64_read_function_lib(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint32_t *lib_len, uint64_t *lib_va);

/* True iff `ref` is a function-typed entry of the task's list (the is_fn callback for lagfx_a64_pdesc_decode; ctx = lagfx_a64_fnctx_t). */
typedef struct { lagfx_protocol_t *p; const lagfx_task_entry_t *task; } lagfx_a64_fnctx_t;
bool lagfx_a64_is_function_ref(void *ctx, uint32_t ref);

/* Dependency stamp of the pipeline object (task, ref): address space (root page, object table address), the 12-byte entry, the payload, and for every function ref the descriptor
 * names its entry, payload and (unless LAGFX_KCACHE_VERIFY_LIB=0) library bytes, all byte-serial FNV-1a (lagfx_a64_hash64). Shared by the compute kernel cache and the render pipeline
 * object check. False = not computable (entry / payload / descriptor / a named function unreadable): never a match. */
bool lagfx_a64_pipeline_dep_stamp(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint64_t *out);   /* = _for(0, ...) */
bool lagfx_a64_pipeline_dep_stamp_for(int who, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint64_t *out);   /* who: whose cost it is (0 compute, 1 render), counters only */
uint64_t lagfx_a64_dep_cost_begin(uint64_t *h0);
void lagfx_a64_dep_cost_end(int who, uint64_t t0, uint64_t h0);   /* who 2: the render payload hash */
size_t lagfx_a64_dep_cost_line(char *buf, size_t cap);   /* "g7-dep-cost: ..." process totals; 0 = nothing counted yet */

/* Hash of the payload currently at the object entry's address (what the pipeline was resolved from); false if unreadable. */
bool lagfx_a64_payload_hash(lagfx_protocol_t *p, const lagfx_task_entry_t *task, const uint32_t entry[3], uint64_t *hash);


#include "arm64_exec_run.h"
#include "../air2spv/translate.h"

/* The vertex layout of a decoded descriptor -> pipeline desc (attribute formats / offsets / buffer slots, stride, step function and rate). Returns false when the attributes name more than one
 * more distinct buffers than LAGFX_VTX_MAX_BINDINGS, or on several buffers without a decoded layout (nothing is written; the caller counts rf_multi_stream), true otherwise (also with no attribute: nothing
 * is written). Up to LAGFX_VTX_MAX_BINDINGS buffers become that many Vulkan bindings (desc->vtx_nbind >= 2, see pipeline_build.h). *vertex_buffer_index = the Metal buffer slot of stream 0. Pure. */
bool lagfx_a64_pdesc_to_vertex_desc(const lagfx_a64_pdesc_t *d, lagfx_pipeline_desc_t *desc, uint32_t *vertex_buffer_index);
/* Binding map of one stage (pure, no Vulkan): reflects the SPIR-V (fragment modules already offset by LAGFX_A64_FRAG_BINDING_BASE) and appends one lagfx_a64_bind_t
 * per set-0 binding to bind[*n_bind], matching each to the n-th Metal argument of its kind in ab[] (see the definition). Returns LAGFX_A64_MAP_OK or why not;
 * *fbf_why = the LAGFX_A64_FBF_* reason for LAGFX_A64_MAP_FBFETCH. */
enum { LAGFX_A64_MAP_OK = 0, LAGFX_A64_MAP_FAIL, LAGFX_A64_MAP_VERTEX_RES, LAGFX_A64_MAP_FBFETCH };
int lagfx_a64_map_stage_bindings(const uint8_t *spv, size_t len, int stage, const lagfx_air_arg_binding_t *ab, size_t nab, bool have_local_read, bool have_storage_img_write,
                                 lagfx_a64_bind_t *bind, uint32_t *n_bind, int *fbf_why);
bool lagfx_a64_conform_spec_bindings(uint8_t *spv, size_t len, const lagfx_a64_bind_t *bind, uint32_t n_bind);   /* a runtime-specialized fragment module against the original's binding table (see the definition) */
/* Runtime specialization of a fragment function for a Buffer0 config (pure CPU, cached in spec_rt.h): 1 = module, 0 = nothing to fold, -1 = failed (see the definition). */
int lagfx_a64_spec_fs_build(const uint8_t *bc, size_t bc_len, const lagfx_stage_keys_t *vkeys, uint32_t fbase, uint64_t vs_hash, uint64_t fs_hash, bool demote, bool narrow,
                            const uint8_t *cfg, uint32_t len, uint64_t *rid, uint8_t **spv, size_t *sz);
/* The pipeline resolver the executor installs by default (ARM64 mode, LAGFX_ARM64_EXEC=1): decodes the guest's serialized pipeline, loads its function
 * libraries from guest memory, translates AIR -> SPIR-V (air2spv, the translator the x86 draw path uses; no external tools), reflects vertex inputs and
 * descriptor bindings (+ Metal indices from Apple's arg metadata), builds the shader modules and the set-0 layout. False = unresolved (counted by
 * cause in p->diag2.exec.pipe). Without Vulkan it always returns false. */
bool lagfx_a64_pipeline_resolve(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, const uint32_t entry[3],
                                lagfx_a64_pipeline_src_t *out);


/* ---- in-run pipeline quarantine (pure helpers; arm64_exec_run.c owns the policy hooks) ----
 * An exec whose fence is NOT signalled after the bounded wait leaves its pipelines (SPIR-V hash pair) as SUSPECTS for the rest of THIS run, before the device is even lost:
 * are LOGGED (g7-pso-suspect) with their hash pair. Evidence, not proof: the driver does not say which pipeline of the exec hung. NOT a skip: while an exec is pending the compute drain
 * holds every later command in the ring, so no draw can be made in that window; the skip across runs is the file quarantine (LAGFX_QUARANTINE_FILE + MODE=apply). */
#define LAGFX_PSUS_MAX 16u
typedef struct { uint64_t vs, fs; uint32_t ref; } lagfx_psus_key_t;
typedef struct { lagfx_psus_key_t k[LAGFX_PSUS_MAX]; uint32_t n, dropped; } lagfx_psus_set_t;
static inline void lagfx_psus_clear(lagfx_psus_set_t *s) { s->n = 0, s->dropped = 0; }
/* true when (vs, fs) is in the set or was added; false when the set is full (counted in s->dropped) */
static inline bool lagfx_psus_add(lagfx_psus_set_t *s, uint64_t vs, uint64_t fs, uint32_t ref) {
    for (uint32_t i = 0; i < s->n; i++) if (s->k[i].vs == vs && s->k[i].fs == fs) return true;
    if (s->n >= LAGFX_PSUS_MAX) { s->dropped++; return false; }
    s->k[s->n].vs = vs, s->k[s->n].fs = fs, s->k[s->n].ref = ref, s->n++;
    return true;
}
static inline bool lagfx_psus_has(const lagfx_psus_set_t *s, uint64_t vs, uint64_t fs) {
    for (uint32_t i = 0; i < s->n; i++) if (s->k[i].vs == vs && s->k[i].fs == fs) return true;
    return false;
}
/* The decision after an exec's submit + bounded wait. st: 0 = DONE, 1 = PENDING (fence not signalled), 2 = FAILED. 1 = the exec's pipelines become suspects (PENDING), 0 = nothing.
 * A FAILED exec on a lost device is the file quarantine's business (and every draw is refused by the latch anyway). */
static inline int lagfx_psus_decide(int st, bool enabled, bool was_lost) { return enabled && !was_lost && st == 1; }

/* Decoded attachment state -> pipeline desc (blend of attachment 0, write masks and blend of attachments 0..3). false = not decoded/unmappable, desc untouched. */
enum { LAGFX_A64_SLOT_ABSENT = 0, LAGFX_A64_SLOT_MAPPED = 1, LAGFX_A64_SLOT_APPROX = 2 };
typedef struct { uint8_t s[4]; } lagfx_a64_slot_status_t;   /* per attachment: ABSENT / MAPPED (exact) / APPROX (blend ON with an unmappable factor or operation) */
bool lagfx_a64_blend_to_desc_ex(const lagfx_a64_blend_t *b, lagfx_pipeline_desc_t *desc, lagfx_a64_slot_status_t *st);
bool lagfx_a64_blend_to_desc(const lagfx_a64_blend_t *b, lagfx_pipeline_desc_t *desc);
#endif /* LAGFX_PROTOCOL_ARM64_PIPELINE_H */
