/*
 * libapplegfx-vulkan — ARM64 exec: Metal compute segments (segment type 1; inner tags 0xc8..0xe6 = 200..230).
 * src/protocol/arm64_compute.h
 *
 * OFF unless LAGFX_ARM64_EXEC=1 AND LAGFX_ARM64_COMPUTE=1 (both read at every call). Without the second variable a type 1 segment is counted and censused exactly as
 * before (seg_unsupported + seg_census), nothing is executed. Reason for the gate: most of the layouts below are ASSUMED (see the table), so what this module writes into
 * guest buffers is a hypothesis, not a verified behaviour; nothing here has run on a device.
 *
 * Evidence per tag (the "who says so" column is the ONLY basis; where it is "assumed" the decoder is behind the lagfx_a64_cmp_rec_t::assumed flag and a unit test pins the
 * assumption, so a device capture that contradicts it turns into a failing / skipped decode instead of a wrong write):
 *
 *   tag  hex   command                       layout (payload = bytes after the 8-byte {tag,size} header)                      basis
 *   200  0xc8  dispatchThreadgroups          48 B = u64 groups[3], u64 threadsPerThreadgroup[3]                               ASSUMED: only "56 bytes total" is documented (docs/arm64-opcode-comparison.md);
 *                                                                                                                              field order and u64 width are a guess (MTLSize = 3 x NSUInteger)
 *   202  0xca  dispatchThreads               48 B = u64 threads[3],  u64 threadsPerThreadgroup[3]                             ASSUMED, same reason
 *   201  0xc9  dispatchThreadgroups indirect -                                                                                no layout known: counted unsupported
 *   230  0xe6  dispatchThreads indirect      -                                                                                no layout known: counted unsupported
 *   203  0xcb  set buffer(s)                 {u32 first, u32 count, count x {u32 buffer ref, u64 offset}}                     ASSUMED, but strongly consistent: the one device sample (28 B total, payload
 *                                                                                                                              u32 words 0,1,7,0,0) reads as first=0 count=1 ref=7 offset=0, and the render /
 *                                                                                                                              tile binds (0x7d, 0x9d) use exactly this shape
 *   208  0xd0  setComputePipelineState       {u32 pipeline ref}                                                               ASSUMED (the render tag 116 is {u32 ref}); the pipeline object is read as a
 *                                                                                                                              serialized descriptor naming a kernel function: also ASSUMED (tag unknown)
 *   211  0xd3  setThreadgroupMemoryLength    {u64 length, u32 index}  (20 B total)                                            documented (pvg-vulkan oracle + Henge, henge docs/research/oss-opcodes.md 2.4)
 *   219  0xdb  writeDescriptor               {u32 dispatchType 0 serial / 1 concurrent} (12 B total)                          documented (same); recorded, dispatches stay serial (a valid refinement of concurrent)
 *   212..215 0xd4..0xd7 fences / barriers, 0xe3 compressed texture flush: no-ops here; 0xd8 (216) setImageblockWidth:height: {u32 w, u32 h} is recorded in the state (documented: Apple's host, pvg_metal.m compute:) (every dispatch is bracketed by full barriers).
 *   204  0xcc  "table A"                     {u32 first, u32 count, count x u32 ref}  (20 B total for count 1)                       SHAPE ASSUMED from the device census (g7-seg-census: tag 204 = SAMPLER table per device evidence, 20 B, payload u32 0,1,2; present in
 *                                                                                                                              120 of 153 segments, 160 of 204 in the larger runs); WHAT it binds (textures? offsets?) is NOT known
 *   206  0xce  "table B"                     same shape                                                                         device census: tag 206, 20 B, payload u32 0,1,12; twice per segment (306 / 153)
 *                                              204 is APPLIED to runtime sampler arguments (the ref is read as a serialized tag-3 sampler object, arm64_sampler.h; nothing device-verified); 206 is the texture table. Both are recorded and do NOT taint: before this change they did, so EVERY real segment (which carries 204 / 206 next to 200 / 203 / 208 / 219)
 *                                              was skipped as skip_bad_rec and zero dispatches ran. Safety argument: a kernel with any texture / sampler binding is refused (pipe_failed, buffers
 *                                              only), so a table that names textures / samplers is never consumed. NOT covered: if one of the tables were really buffer offsets the dispatch would
 *                                              use the offset of tag 203 only. A shape that does not match (count / length) still taints.
 *   0xcd, 0xcf, 0xd1, 0xd2, 0xd9, 0xda (sampler LOD, buffer offset / stride variants, stage-in region): layout NOT known / not mapped. Such a record TAINTS the
 *   encoder state: dispatches after it are skipped (counted skip_bad_rec) rather than run with a binding the executor did not apply.
 *
 * Record framing {u32 tag, u32 total size}: assumed to be the Render body's (the device sample 203 / 28 B is consistent with it; seg_census.h).
 * Kernel: the pipeline object's descriptor is decoded like a tile pipeline (the function tokens name a library; its first kernel-stage function is translated by air2spv
 * COMPUTE). Buffer arguments only: a kernel with texture / sampler / storage-image bindings is refused (counted pipe_failed). dispatchThreads whose grid is not a multiple of
 * the threadgroup is refused (Metal runs exactly N threads, Vulkan whole groups; see compute_exec.h).
 */
#ifndef LAGFX_PROTOCOL_ARM64_COMPUTE_H
#define LAGFX_PROTOCOL_ARM64_COMPUTE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "state.h"
#ifdef LAGFX_HAVE_VULKAN
#include "../air2spv/translate.h"
#endif

enum {
    LAGFX_A64_CMP_TAG_DISPATCH_TG = 200, LAGFX_A64_CMP_TAG_DISPATCH_TG_IND = 201, LAGFX_A64_CMP_TAG_DISPATCH_THREADS = 202, LAGFX_A64_CMP_TAG_SET_BUFFERS = 203,
    LAGFX_A64_CMP_TAG_SET_BUFFER_OFFSET = 207,
    LAGFX_A64_CMP_TAG_AUX_A = 204, LAGFX_A64_CMP_TAG_AUX_B = 206, LAGFX_A64_CMP_TAG_SET_PIPELINE = 208, LAGFX_A64_CMP_TAG_TGMEM = 211, LAGFX_A64_CMP_TAG_DESCRIPTOR = 219, LAGFX_A64_CMP_TAG_DISPATCH_THREADS_IND = 230
};
#define LAGFX_A64_CMP_MAX_SLOTS 31u   /* Metal buffer / threadgroup-memory argument table size */

typedef enum {
    LAGFX_A64_CMP_REC_BAD = 0,        /* known tag, payload too short / inconsistent */
    LAGFX_A64_CMP_REC_SET_BUFFERS,
    LAGFX_A64_CMP_REC_SET_BUFFER_OFFSET,   /* tag 207 {u32 index, u64 offset} (Apple's host: setBufferOffset:atIndex:) */
    LAGFX_A64_CMP_REC_SET_PIPELINE,
    LAGFX_A64_CMP_REC_TGMEM,
    LAGFX_A64_CMP_REC_DESCRIPTOR,
    LAGFX_A64_CMP_REC_AUX_TABLE,      /* tags 204 / 206: {u32 first, u32 count, count x u32 ref} (ASSUMED shape, meaning unknown): recorded, does not taint */
    LAGFX_A64_CMP_REC_DISPATCH,       /* dispatchThreadgroups / dispatchThreads */
    LAGFX_A64_CMP_REC_IMAGEBLOCK,     /* tag 216 {u32 width, u32 height}, both 1..256 (Apple's host: setImageblockWidth:height:); recorded in the state only, see the table in docs/agx-tag-correspondence.md */
    LAGFX_A64_CMP_REC_IGNORED,        /* no-op by design (fences, barriers, compressed flush; an out-of-range imageblock size, which Apple's host also skips) */
    LAGFX_A64_CMP_REC_TAINT,          /* a state-changing record whose layout is not known: the encoder state can no longer be trusted */
    LAGFX_A64_CMP_REC_UNSUPPORTED     /* no layout / no executor (indirect dispatches, anything else) */
} lagfx_a64_cmp_kind_t;

typedef struct {
    lagfx_a64_cmp_kind_t kind;
    bool assumed;                     /* the layout is an assumption (see the table above) */
    uint32_t first, count;            /* SET_BUFFERS (the entries are read by lagfx_a64_cmp_buffers_entry) */
    const uint8_t *entries;           /* SET_BUFFERS: points into the record (AUX_TABLE: count x u32 ref) */
    uint32_t table;                   /* AUX_TABLE: 0 = tag 204, 1 = tag 206 */
    uint32_t ref;                     /* SET_PIPELINE */
    uint32_t index; uint64_t length;  /* TGMEM (SET_BUFFER_OFFSET: index, and the new offset in `offset`) */
    uint64_t offset;                  /* SET_BUFFER_OFFSET */
    uint32_t dispatch_type;           /* DESCRIPTOR */
    uint32_t ib_w, ib_h;              /* IMAGEBLOCK */
    bool threads;                     /* DISPATCH: dispatchThreads (n = thread grid) instead of dispatchThreadgroups (n = group grid) */
    uint64_t n[3], tg[3];             /* DISPATCH */
} lagfx_a64_cmp_rec_t;

/* Pure: classifies and decodes one inner record. rec / n = the payload after the 8-byte header. Never reads outside rec[0..n). */
bool lagfx_a64_cmp_decode(uint32_t tag, const uint8_t *rec, uint32_t n, lagfx_a64_cmp_rec_t *out);
/* SET_BUFFERS entry i (< count): buffer ref and offset. */
static inline void lagfx_a64_cmp_buffers_entry(const lagfx_a64_cmp_rec_t *r, uint32_t i, uint32_t *ref, uint64_t *off) {
    const uint8_t *e = r->entries + 12u * i;
    *ref = (uint32_t)e[0] | (uint32_t)e[1] << 8 | (uint32_t)e[2] << 16 | (uint32_t)e[3] << 24;
    *off = 0; for (int k = 7; k >= 0; k--) *off = *off << 8 | e[4 + k];
}

/* The Metal compute encoder state one segment builds (a segment is one encoder; the state starts empty). */
typedef struct {
    bool have_pipe; uint32_t pipe_ref;
    struct { bool bound; uint32_t ref; uint64_t off; } buf[LAGFX_A64_CMP_MAX_SLOTS];
    struct { bool set; uint64_t len; } tg[LAGFX_A64_CMP_MAX_SLOTS];
    struct { bool set; uint32_t ref; } aux[2][LAGFX_A64_CMP_MAX_SLOTS];   /* [0] = tag 204 = SAMPLER table (applied to runtime sampler arguments: arm64_compute.c table_sampler; default sampler when absent), [1] = tag 206 = TEXTURE table (bound by Metal texture index; device evidence in arm64_compute.c) */
    uint32_t dispatch_type;
    uint32_t imageblock_w, imageblock_h;   /* tag 216, 0 = never set. RECORDED ONLY: the translator has no compute imageblock memory (pipeline info 0x1cb answers length 0), so no dispatch consumes it; a kernel with an air.imageblock argument is refused (cmp.pipe_imageblock) and the log line names this size */
    bool tainted;
} lagfx_a64_cmp_state_t;

/* Called for every well-formed dispatch record, after the state was updated by the records before it. Returns true when the dispatch was recorded. */
typedef bool (*lagfx_a64_cmp_dispatch_fn)(void *ctx, const lagfx_a64_cmp_state_t *st, const lagfx_a64_cmp_rec_t *d);

/* Pure walk of one segment body (records {tag, size, payload}); no Vulkan. p may be NULL (no counters). Returns the number of dispatches the callback accepted. Stops at the
 * first record with size < 8 or running past len (counted rec_bad). A dispatch while st->tainted, without a pipeline, or with a bad record is NOT passed to the callback. */
uint32_t lagfx_a64_cmp_walk(lagfx_protocol_t *p, const uint8_t *body, uint64_t len, lagfx_a64_cmp_state_t *st, lagfx_a64_cmp_dispatch_fn fn, void *ctx);

/* LAGFX_ARM64_COMPUTE=1 (read at every call). */
/* skip_tex by reason (observation only; every skip_tex is exactly one of these): see SKT() in arm64_compute.c. LAGFX_A64_SKT_LOG = how many skips of a run log the binding that fired. */
enum { LAGFX_A64_SKT_TEX_DISABLED = 0, LAGFX_A64_SKT_SAMPLER_TABLE, LAGFX_A64_SKT_SAMPLER_DEFAULT, LAGFX_A64_SKT_PREPARE, LAGFX_A64_SKT_OBJ, LAGFX_A64_SKT_MV_REFUSED, LAGFX_A64_SKT_MV_ALIAS_BIND, LAGFX_A64_SKT_MV_DEVICE,
       LAGFX_A64_SKT_LINEAR_SURR, LAGFX_A64_SKT_VIEW_NULL, LAGFX_A64_SKT_RW_SAME, LAGFX_A64_SKT_MV_ALIAS_SAMPLED, LAGFX_A64_SKT_MV_ALIAS_STORED, LAGFX_A64_SKT_KERNEL_DIAG, LAGFX_A64_SKT_F53_TYPE, LAGFX_A64_SKT_COUNT };   /* KERNEL_DIAG: LAGFX_ARM64_COMPUTE_SKIP_KERNEL=<substring> named this kernel (diagnostic switch, default unset): the dispatch is skipped ON PURPOSE */
#define LAGFX_A64_SKT_LOG 24u
const char *lagfx_a64_cmp_skip_tex_name(int why);
bool lagfx_a64_cmp_enabled(void);
/* LAGFX_ARM64_COMPUTE_TEX=1 (read at every call; default OFF, only meaningful with LAGFX_ARM64_COMPUTE=1): kernels with sampled textures, samplers and written textures (storage images)
 * are accepted next to buffers. Assumptions (nothing device-verified): textures come from tag 206 (indexed by the Metal texture index), a runtime sampler argument gets the sampler of its tag-204 table entry (default sampler when absent), a written texture reaches the guest only through the exec's resource list flag 0x04 (as a render target does). */
bool lagfx_a64_cmp_tex_enabled(void);

#ifdef LAGFX_HAVE_VULKAN
#include "arm64_resources.h"
#include "arm64_exec_run.h"

typedef struct lagfx_a64_cmp lagfx_a64_cmp_t;

/* What a compute pipeline resolver hands back. spv is malloc'd (ownership moves to the cache); every binding must be kind LAGFX_A64_BIND_BUFFER (images / samplers / storage images too with LAGFX_ARM64_COMPUTE_TEX=1). */
typedef struct {
    uint8_t *spv; size_t spv_len; char entry[48];
    uint32_t n_bind; lagfx_a64_bind_t bind[LAGFX_A64_MAX_BINDINGS];
    uint64_t blob_hash;   /* identity of what it was resolved from (0 = never replaced) */
    uint64_t gen;   /* set by the cache: unique per resolution, so a re-resolved kernel in the same slot is never mistaken for the old one (pipeline cache key) */
    char fn_name[64]; uint64_t spv_hash, lib_hash;   /* metallib function name / hash of the translated SPIR-V / hash of the metallib it came from (observation: capture + LAGFX_ARM64_COMPUTE_SKIP_KERNEL; fn_name / lib_hash stay empty for a custom resolver) */
} lagfx_a64_cmp_kernel_t;
typedef bool (*lagfx_a64_cmp_resolver_t)(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out);

struct lagfx_vk_state;
/* spv (malloc'd; ownership moves into *out on success only) + arg metadata -> kernel record (binding map, entry). false = refused (a resource without a Metal argument, e.g. a tile kernel's
 * imageblock image; a storage image without LAGFX_ARM64_COMPUTE_TEX=1 or the device feature). Shared by the default resolver and tests. */
/* True when a kernel's argument keys (lagfx_air_stage_keys) contain `air.imageblock`: it needs Metal imageblock memory (sized by tag 216), which the compute path does not have. The default resolver flags such a kernel and the dispatcher refuses it (counter cmp.pipe_imageblock, one g7-gpu-compute-reject line). Pure. */
bool lagfx_a64_cmp_kernel_keys_imageblock(const lagfx_stage_keys_t *k);
/* A resolver calls this (on the thread that called it) when the kernel it resolves needs imageblock memory: the dispatcher then refuses the kernel, even when it returned true. */
void lagfx_a64_cmp_resolver_note_imageblock(void);
bool lagfx_a64_cmp_kernel_finish(struct lagfx_vk_state *vk, uint8_t *spv, size_t spv_n, const lagfx_air_arg_binding_t *ab, size_t nab, lagfx_a64_cmp_kernel_t *out);

/* The default resolver (ASSUMED: a compute pipeline object is a serialized descriptor naming a kernel function; see the header). */
bool lagfx_a64_cmp_resolve_default(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out);

lagfx_a64_cmp_t *lagfx_a64_cmp_new(struct lagfx_vk_state *vk);
void lagfx_a64_cmp_free(lagfx_a64_cmp_t *c);                /* the device must be idle / alive */
/* The task is torn down (0x20 drop-task-cache): its cached kernels are invalidated and their VkPipelines parked until lagfx_a64_cmp_flush (nothing recorded or in flight). */
void lagfx_a64_cmp_drop_task(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, uint32_t task_id);
/* Cached kernels of one task: valid / invalidated-but-parked. Read-only, diagnostics only (redef_obs). */
void lagfx_a64_cmp_task_live(const lagfx_a64_cmp_t *c, uint32_t task_id, uint32_t *live, uint32_t *dead);
void lagfx_a64_cmp_test_fail_retire(lagfx_a64_cmp_t *c, uint32_t n);   /* tests: the next n growths of the parking list fail */
void lagfx_a64_cmp_test_counts(const lagfx_a64_cmp_t *c, uint32_t *pending, uint64_t *destroyed);
void lagfx_a64_cmp_flush(lagfx_a64_cmp_t *c);               /* nothing recorded or in flight uses the descriptor sets any more */
void lagfx_a64_cmp_set_resolver(lagfx_a64_cmp_t *c, lagfx_a64_cmp_resolver_t fn, void *ctx);   /* NULL = the default */

/* One compute segment: body = bytes after the segment header(s). Records into lagfx_a64_res_cmdbuf(x); the caller has ended any open render pass. */
void lagfx_a64_cmp_segment(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, lagfx_a64_rexec_t *x, const lagfx_task_entry_t *task, const uint8_t *body, uint64_t len);

/* Compute pipeline info (Information tag 0x1c2) for a resolved pipeline: false = not resolvable here (the caller keeps its fixed reply). */
bool lagfx_a64_cmp_pipeline_info(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint32_t *max_threads, uint32_t *static_tg_bytes);

/* Compute kernel probe (default ON, log only; see arm64_compute.c): what binding kinds do the real compute kernels have, i.e. would the buffers-only executor accept them. */
typedef struct { uint32_t buffers, textures, textures_written, samplers, other; } lagfx_a64_cmp_probe_counts_t;
/* Pure. Verdict: "buffers_only" | "needs_texture_or_sampler" | "needs_storage_image" | "unknown_kind" | "no_arg_metadata". */
const char *lagfx_a64_cmp_probe_classify(const lagfx_air_arg_binding_t *ab, size_t n, lagfx_a64_cmp_probe_counts_t *counts);
/* Pure. Distinct tag-208 pipeline refs of one segment body (records {tag, size, payload}), in order, up to cap. */
uint32_t lagfx_a64_cmp_probe_refs(const uint8_t *body, uint64_t len, uint32_t *refs, uint32_t cap);
void lagfx_a64_cmp_probe_segment(lagfx_protocol_t *p, const lagfx_task_entry_t *task, const uint8_t *body, uint64_t len);   /* once per distinct (task, ref), at most 16 */
typedef struct { uint32_t pipelines, kernels, buffers_only, no_kernel; } lagfx_a64_cmp_probe_stats_t;   /* pipelines probed / KERNEL-stage functions found / of those buffers_only / pipelines with none */
const lagfx_a64_cmp_probe_stats_t *lagfx_a64_cmp_probe_stats(void);
void lagfx_a64_cmp_probe_reset(void);   /* tests */

/* Runtime sampler table (tag 204) bookkeeping, process-wide (tests / diagnostics). The layout of the table and of the sampler object is ASSUMED (see arm64_compute.c table_sampler). */
typedef struct {
    uint32_t table_binds;          /* runtime sampler arguments bound to a sampler decoded from the table */
    uint32_t samplers_created;     /* distinct VkSamplers created from table entries */
    uint32_t unnormalized;         /* of those, with unnormalized (texel) coordinates (Vulkan restrictions applied, see arm64_sampler.h) */
    uint32_t default_unset;        /* runtime sampler arguments with no entry in the table: the default sampler was used */
    uint32_t default_unreadable;   /* entry present but the object is missing / not serialized / not a tag-3 payload: the default sampler was used */
    uint32_t cache_full;           /* more than 16 distinct sampler states: the default sampler was used */
} lagfx_a64_cmp_sampler_stats_t;
const lagfx_a64_cmp_sampler_stats_t *lagfx_a64_cmp_sampler_stats(void);
void lagfx_a64_cmp_sampler_stats_reset(void);

/* Installs a resolver on the protocol's executor (creates it if needed); tests. */
void lagfx_a64_exec_set_compute_resolver(lagfx_protocol_t *p, lagfx_a64_cmp_resolver_t fn, void *ctx);
#endif /* LAGFX_HAVE_VULKAN */

#endif
