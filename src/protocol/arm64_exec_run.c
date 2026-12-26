/*
 * libapplegfx-vulkan — ARM64 GPU exec (0x43 / 0x45): execution of Render segments on Vulkan. See arm64_exec_run.h.
 */
#include "../vulkan/draw_acct.h"
#include "../vulkan/spv_feat.h"
#include "protocol/color_load_op.h"
#include "spec_fs.h"
#include "spec_rt.h"
#include "arm64_exec_run.h"
#include "../air2spv/spv_reflect.h"
#include "../air2spv/spv_storage_swizzle.h"
#include "arm64_objects.h"
#include "arm64_pipeline.h"
#include "arm64_depth_stencil.h"
#include "arm64_exec_decode.h"
#include "arm64_draw_decode.h"
#include "arm64_sampler.h"
#include "arm64_resources.h"
#include "arm64_tile.h"
#include "arm64_compute.h"
#include "arm64_completion.h"
#include "arm64_hold.h"
#include "arm64_dump.h"
#include "seg_census.h"
#include "cfg_capture.h"
#include "draw_diag.h"
#include "gap_diag.h"
#include "../device.h"
#include "../common/le.h"
#include "../common/log.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LAGFX_HAVE_VULKAN

bool lagfx_a64_exec_enabled(const lagfx_protocol_t *p) { (void)p; return false; }
void lagfx_a64_exec_set_pipeline_resolver(lagfx_protocol_t *p, lagfx_a64_pipeline_resolver_t fn, void *ctx) { (void)p; (void)fn; (void)ctx; }
bool lagfx_a64_exec_begin(lagfx_protocol_t *p, lagfx_task_entry_t *task, const uint8_t *res, uint32_t nres) { (void)p; (void)task; (void)res; (void)nres; return false; }
void lagfx_a64_exec_segment(lagfx_protocol_t *p, lagfx_task_entry_t *task, const uint8_t *buf, uint32_t avail, uint64_t len, const lagfx_exec_seg_t *seg) {
    (void)p; (void)task; (void)buf; (void)avail; (void)len; (void)seg;
}
lagfx_a64_exec_status_t lagfx_a64_exec_end(lagfx_protocol_t *p) { (void)p; return LAGFX_A64_EXEC_NONE; }
uint32_t lagfx_a64_exec_poll(lagfx_protocol_t *p) { (void)p; return 0; }
bool lagfx_a64_exec_render_op(lagfx_protocol_t *p, uint32_t tag, const uint8_t *payload, size_t len) { (void)p; (void)tag; (void)payload; (void)len; return false; }
void lagfx_a64_exec_cmp_test(lagfx_protocol_t *p, uint32_t fail_retire_allocs, uint32_t *pending, uint64_t *destroyed, bool flush) { (void)p; (void)fail_retire_allocs; (void)flush; if (pending) *pending = 0; if (destroyed) *destroyed = 0; }
void lagfx_a64_exec_drop_task(lagfx_protocol_t *p, uint32_t task_id) { (void)p; (void)task_id; }
bool lagfx_a64_exec_task_census(lagfx_protocol_t *p, uint32_t task, lagfx_a64_task_census_t *out) { (void)p; (void)task; if (out) memset(out, 0, sizeof *out); return false; }
void lagfx_a64_exec_free(lagfx_protocol_t *p) { (void)p; }
uint32_t lagfx_a64_exec_deferred_count(const lagfx_protocol_t *p) { (void)p; return 0; }
uint64_t lagfx_a64_exec_objects_recreated(const lagfx_protocol_t *p) { (void)p; return 0; }
uint32_t lagfx_a64_exec_pipe_inflight(lagfx_protocol_t *p) { (void)p; return 0; }
void lagfx_a64_exec_force_sync(lagfx_protocol_t *p, bool on) { (void)p; (void)on; }
void lagfx_a64_exec_hold_swap_stamp(lagfx_protocol_t *p) { (void)p; }
bool lagfx_a64_exec_chan_hold_enabled(void) { return false; }
bool lagfx_a64_exec_chan_wait_held(lagfx_protocol_t *p, uint32_t ch) { (void)p; (void)ch; return false; }
void lagfx_a64_exec_chan_wait_clear(lagfx_protocol_t *p, uint32_t ch) { (void)p; (void)ch; }
void lagfx_a64_exec_object_counts(const lagfx_protocol_t *p, uint32_t *live, uint64_t *created, uint64_t *destroyed) {
    (void)p; if (live) *live = 0; if (created) *created = 0; if (destroyed) *destroyed = 0;
}
bool lagfx_a64_exec_readback_texture(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, void *dst, size_t dst_size, uint32_t *w, uint32_t *h) {
    (void)p; (void)task; (void)ref; (void)dst; (void)dst_size; (void)w; (void)h; return false;
}
bool lagfx_a64_exec_readback_ds(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint32_t aspect, void *dst, size_t dst_size, uint32_t *w, uint32_t *h) {
    (void)p; (void)task; (void)ref; (void)aspect; (void)dst; (void)dst_size; (void)w; (void)h; return false;
}

#else  /* LAGFX_HAVE_VULKAN */

#include "../vulkan/instance.h"
#include "../vulkan/pipeline_bundle.h"
#include "../vulkan/pipeline_async.h"
#include "../vulkan/quarantine.h"
#include "../vulkan/command.h"
#include "../vulkan/spv_variants.h"
#include "../vulkan/draw_record.h"
#include "../vulkan/format_caps.h"
#include "../vulkan/filter_cubic.h"
#include "../translate/render_encoder.h"
#include "../handlers/compute/render_inner_ops.h"
#include "../handlers/compute/info_replies.h"
#include "render_pass.h"
#include "vulkan/render_pass.h"
#include "arm64_capture_rec.h"
#include "arm64_nanattr.h"
#include "arm64_msaa.h"
#include "../vulkan/msaa_host.h"
#include <vulkan/vulkan.h>

#define A64_MAX_VB    31u
#define A64_MAX_FB    32u
#define A64_MAX_FSAMP 16u
#define A64_PIPE_CACHE 64u   /* was 8: one entry per (formats, topology | variant); the Y700 log has pipelines with 22 specialized fragment modules, which with 8 entries evicted each other (and the cached build failure of the original, which was then rebuilt and failed again) */
#define A64_SPEC_RT 255u   /* fv[].spec of a runtime-specialized fragment module (the pre-built table has far fewer entries) */
/* A64_FS_VARIANTS: the fragment-variant slots of ONE pipeline object (pre-built table modules, runtime-specialized modules, unnormalized-sampler / msfetch rewrites share them; each slot owns its VkShaderModule).
 * It is NOT the limit of the process-wide SPIR-V cache of runtime-specialized modules (spec_rt.h: LAGFX_SPECRT_MAX_ENTRIES = 24 entries / LAGFX_SPECRT_MAX_BYTES = 1 MiB, shared by every pipeline). The two are independent:
 * the cache evicting an entry never frees a slot (a config whose SPIR-V was evicted is translated again, its identity is found in its slot), and a full pipeline (49th distinct module identity) is counted
 * spec_variant_full and its draw is skipped, whatever the cache holds. Neither limit is raised by the other. */
#define A64_FS_VARIANTS 48u   /* variant index 1..48 lives in key bits 4..9 of the cache key (uint16_t topo; 6 bits hold up to 63). Was 15 (uint8_t key): one Y700 pipeline (PSO 38) needs 22 distinct specialized modules */
#define A64_GATHER_MAX (8ull << 20)
/* Gather limits per exec. A64_GATHER_CACHE bounds the number of private copies (each is one of the exec's MAX_TMP=64 scratch slots, which blit tail staging also
 * uses: 32 leaves 32 for those). A64_GATHER_BUDGET bounds their total bytes: 64 MiB = the worst case the old limits allowed (8 copies x A64_GATHER_MAX 8 MiB), so
 * host memory per exec does not grow; the copies are host-visible mirror-sized scratch, freed with the exec. Each copy is a range "to the end of the buffer"
 * (the shader's real extent is unknown), so copies are usually far smaller than A64_GATHER_MAX. */
#define A64_GATHER_CACHE 32u
#define A64_GATHER_BUDGET (64ull << 20)
#define A64_QV 64u
#define A64_TRANSIENT_RETRIES 3u   /* VK_ERROR_OUT_OF_HOST_MEMORY / _OUT_OF_DEVICE_MEMORY on a pipeline build: not cached for this many failures (the memory may come back); then permanent. Every other failure (UNKNOWN, ...) is cached at once, DEVICE_LOST is never cached */          /* learned quarantine: verdicts remembered per pipeline object (one per VkPipeline variant, like A64_PIPE_CACHE); more are asked again at every draw */
#define A64_QUAR_EXEC 32u   /* distinct pipelines (SPIR-V hash pair + descriptor hash) remembered per exec for the learned quarantine; more are counted (qx_dropped) and not recorded */

enum { K_PIPE = 3, K_SAMP = 4, K_DSS = 5 };
#define A64_KEY_IBR (1u << 10)   /* pipeline cache key bit (above the topology 0..15 and the 6-bit variant index in bits 4..9): the vertex module reads InstanceIndex / BaseInstance / BaseVertex from push constants */
#define A64_KEY_VARIANT(key) (((key) >> 4) & 63u)

/* gen: unique per creation (a replaced (task, ref) is a new object with a new gen); every cache key below includes it. Mirror buffers/textures carry their own gen. */
typedef struct { uint32_t kind; uint64_t gen; } objhdr_t;
#define A64_SAMP_VARIANTS 4u
/* A sampler plus the variants made for setFragmentSamplerState:lodMinClamp:lodMaxClamp: (tag 0x71): same state, other LOD clamps; owned by this object. */
typedef struct {
    objhdr_t h; VkSampler s;
    VkSamplerCreateInfo ci; bool mip;                                        /* what s was made from; mip = the descriptor is mip mapped (clamps apply) */
    struct { float lo, hi; VkSampler s; } var[A64_SAMP_VARIANTS]; uint32_t nvar;
    uint32_t cflags;                                                         /* LAGFX_A64_SAMP_CUBIC_MIN / _MAG: the guest's filter field was 2 (opt-in cubic path, filter_cubic.h) */
    struct { VkSampler base, s; } cub[A64_SAMP_VARIANTS + 1u]; uint32_t ncub;   /* cubic twins of s / var[i].s, made on first use (only with LAGFX_CUBIC=1 and the extension enabled); owned by this object */
} a64_samp_t;
typedef struct { objhdr_t h; lagfx_a64_dss_t d; } a64_dss_t;   /* a decoded depth/stencil state object (tag 4) */
typedef struct {
    objhdr_t h;
    lagfx_a64_pipeline_src_t src;
    struct { VkPipeline pl; VkFormat fmt[4]; VkFormat dfmt[2]; uint16_t topo; uint8_t samples, fmask, why; uint64_t lkey; uint64_t qd; } cache[A64_PIPE_CACHE];   /* qd: learned quarantine, lagfx_pipeline_desc_hash of the descriptor pl was built from (0 = the feature was off then) */   /* topo: topology | (1 + variant index) << 4 for an unnormalized-sampler shader variant */   /* one VkPipeline per (colour formats of slots 0..3, depth / stencil attachment formats, topology, descriptor binding table key), owned by THIS object only */
    uint32_t ncache;
    /* Shader variants for draws that bind an unnormalized-coordinates sampler (spv_unnorm.c): keyed by the set of unnormalized sampler slots of the vertex / fragment table. rc 0 = the shader never
     * samples through them (original shader), 1 = rewritten module(s), -1 = an unsupported use (draw skipped). Built lazily at the first such draw, owned by this object. */
    struct { uint32_t vmask, fmask, swmask; uint8_t ms; int rc; VkShaderModule vm, fm; uint8_t spec; uint64_t rid; uint32_t fbytes; uint32_t *fspv; } fv[A64_FS_VARIANTS];   /* spec: A64_SPEC_RT = a RUNTIME-specialized module (identity rid = its SPIR-V hash, spec_rt.h); otherwise 1 + index into lagfx_specfs_table (a pre-built specialized fragment module, spec_fs.h), 0 = an unnormalized-sampler / msfetch variant */   /* ms: the fragment module is the multisampled-fetch rewrite (spv_msfetch.c) */ uint32_t nfv;
    uint32_t ref;
    uint8_t tfail;   /* transient build failures (host / device memory) seen for this object: retried up to A64_TRANSIENT_RETRIES times, then cached like any other failure */
    uint8_t uber_skipped;   /* LAGFX_SKIP_UBER: this object was counted once in uber_skip_pipes */
    /* learned quarantine (LAGFX_QUARANTINE_FILE): q_key 0 = not hashed yet, 1 = q_vs / q_fs are the SPIR-V hashes, 2 = no SPIR-V (never matched / recorded). q_cur: descriptor hash of the
     * VkPipeline pipeline_for returned last (what the next draw runs with; 0 = none). qv: the policy's verdict per VkPipeline variant of this object (kh = hash of the variant's cache key,
     * v = lagfx_quar_verdict_t), asked once per variant; counted / logged once when it is stored. */
    uint8_t q_key; uint64_t q_vs, q_fs, q_cur;
    struct { uint64_t kh; uint8_t v; } qv[A64_QV]; uint8_t nqv;
    /* Vertex-shader variant of a framebuffer-fetch SPLIT draw that needs the draw's logical InstanceIndex / BaseInstance / BaseVertex (docs/field-audit-fetch-split.md section 7): the vertex module with those built-ins read from
     * a PushConstant block (lagfx_spv_variant_instbase) and the pipeline layout that carries it (the SAME descriptor set layout, one VERTEX push range). Made on the first such draw; rc 0 = not tried, 1 = ready, -1 = cannot be made
     * (the draw stays refused). Cache key bit A64_KEY_IBR; the unaffected variants are never touched. Owned by this object. */
    struct { int rc; uint32_t *spv; size_t words; VkShaderModule vm; VkPipelineLayout pl; uint64_t hash; } ibr;
    uint64_t dep, dep_exec; bool dep_ok, dep_pending;   /* lagfx_a64_pipeline_dep_stamp of what this object was resolved from (function ref entries / payloads / library bytes / root page); dep_exec = the exec that last verified it (verified at most once per exec). dep_ok false = no stamp (switch off at creation or not computable then): only the payload hash is checked */
    lagfx_pipeline_desc_t *built_desc;   /* the descriptor the MOST RECENTLY built VkPipeline of this object was made from (colour formats, n_color, raster-order flag, blend, samples as applied at build time); src.desc is only the base. Heap copy, owned; used by the exec-failure bundle so a replay builds the pipeline the exec really ran */
} a64_pipe_t;

typedef struct { int kind; void *obj; VkPipeline pipe; VkDescriptorSet ds; } deferred_t;   /* kind 0 = whole object, 1 = a VkPipeline, 2 = a descriptor set */

/* Buffers, textures and the exec's command buffer / fence / write-backs belong to the resource mirror (arm64_resources.c): ONE exec context and ONE
 * command buffer per exec. This module keeps only what is Render specific: the (task, ref) table of pipeline objects and the open pass. */
typedef struct { uint32_t ref; lagfx_a64_texdiag_t dg; } a64_texmiss_t;   /* an unresolved texture handle: ref + lagfx_a64_res_diagnose() result at the time the record named it */

#define A64_CW_REFS 64u
typedef struct {
    lagfx_a64_objects_t *objs;
    lagfx_protocol_t *p;
    struct lagfx_vk_state *vk;
    lagfx_a64_pipeline_resolver_t resolver; void *resolver_ctx;
    lagfx_a64_rexec_t *x;            /* the exec being recorded (mirror context), NULL outside an exec */
    lagfx_a64_nan_t *nan; bool nan_pass;   /* LAGFX_ARM64_NAN_ATTR (default off): first NaN / Inf attribution; owned by the mirror's second finish hook once the exec ended */
    lagfx_a64_cap_t *cap; bool cap_pass;   /* render replay capture (LAGFX_ARM64_DUMP_DATA=1): the exec's recorder (owned by the mirror's finish hook once the exec ended) and an open captured pass */
    uint32_t fsref[A64_MAX_FSAMP], vsref[A64_MAX_FSAMP];   /* object refs of the bound fragment / vertex samplers (capture only) */
    struct { uint8_t bkind, stage; int16_t slot; uint32_t vkb, ref; } ddm;   /* the binding that stopped the current draw (draw_diag.h); reset per draw, written on failure paths only */
    struct { uint32_t draws, fetch, pass, ref; uint32_t w, h; uint8_t samples; uint32_t nlog, nlog_dropped; uint32_t last_ref, last_pass; uint8_t last_fetch, have_last; struct { uint32_t ref, pass, draw, w, h; uint8_t fetch, samples; a64_pipe_t *pp; } log[24]; } xd;   /* what this exec recorded, for the hang diagnostic when its fence does not signal */
    uint32_t exec_draw;              /* draw records seen in this exec so far (log context of an unresolved texture) */
    bool pass_open;                  /* a tag 26 was seen and the segment chain has not ended it */
    bool last_fetch;                 /* the previous draw of this pass read input attachments (framebuffer fetch) */
    bool rendering;                  /* the render encoder has a vkCmdBeginRendering open (pass_open without it = a pass with no usable target) */
    lagfx_a64_obj_t *rt; uint32_t rt_w, rt_h;   /* the first mirror texture being drawn into (rts[first used slot]) */
    uint16_t rt_lv[4], rt_sl[4];                /* mip level / array slice the pass attached for rts[slot] (valid where rts[slot] is set): a tile dispatch resumes the pass on the same ones */
    lagfx_a64_obj_t *rts[4]; uint32_t nslots;   /* colour attachments by their ORIGINAL slot (fragment output location); a null entry = unused slot; nslots = highest used slot + 1 */
    uint32_t pipe_req_ref;   /* the ref tag 116 asked for, kept even when the resolver failed (r->pipe == NULL) so diagnostics / capture name the real PSO instead of pso 0 */
    a64_pipe_t *pipe; bool pipe_set, pipe_failed;   /* pipe_failed: tag 116 named a pipeline the resolver could not make */
    const lagfx_task_entry_t *task;  /* the exec's task */
    bool dispatching, consumed;      /* inside lagfx_render_inner_dispatch for a tag of this module */
    lagfx_translate_render_state_t rs;   /* the existing render encoder: begin / bind / draw / end of the open pass */
    struct { lagfx_a64_obj_t *b; uint64_t off; uint64_t stride; bool has_stride; } vb[A64_MAX_VB];   /* has_stride: bound by tag 165 / 166 (the guest's own attribute stride), cleared by 125 */
    struct { lagfx_a64_obj_t *b; uint64_t off; } fb[A64_MAX_FB];   /* fragment buffers (tags 110/111) */
    lagfx_a64_obj_t *ftex[A64_MAX_FB];                             /* fragment textures (114): mirror textures, GENERAL layout */
    a64_samp_t *fsamp[A64_MAX_FSAMP];                              /* fragment samplers (112) */
    lagfx_a64_obj_t *vtex[A64_MAX_FB];                             /* vertex textures (129) */
    struct { uint32_t ref, why, type; } vbmiss[A64_MAX_VB], fbmiss[A64_MAX_FB];   /* why vb / fb slot i holds no buffer (why 0 = never named since the encoder began, 1 ref did not resolve, 2 not a buffer; type = guest entry type) */
    a64_texmiss_t fmiss[A64_MAX_FB], vmiss[A64_MAX_FB];            /* why ftex / vtex slot i is NULL (0 = never named since the encoder began): split of desc_unbound_why[3] */
    a64_samp_t *vsamp[A64_MAX_FSAMP]; VkSampler vvar[A64_MAX_FSAMP];   /* vertex samplers (127) and the LOD-clamp variants of tag 128 */
    VkPipeline bound_vk;                                           /* the VkPipeline bound in the open pass */
    VkSampler defsamp; VkDescriptorPool dpool; VkDescriptorSet last_ds; uint64_t last_ds_key;   /* descriptor sets: one per draw, reused while the binding key is unchanged */
    uint64_t gen_ctr; VkDeviceSize min_sb_align;
    VkSampler fvar[A64_MAX_FSAMP];                                 /* fragment sampler slot overridden by a LOD-clamp bind (0x71): a variant owned by fsamp[i], else NULL */
    VkDeviceSize max_sb_range;
    struct { uint64_t gen, wgen, off, range; VkBuffer buf; } gc[A64_GATHER_CACHE]; uint32_t ngc; uint64_t gc_bytes, gc_budget; uint32_t gc_cap;   /* aligned copies made in this exec (gather_copy) */
    lagfx_draw_region_t region;
    /* depth / stencil attachment of the open pass (NULL / UNDEFINED = none) and the encoder state Metal keeps outside the pipeline; all of it is reset by a new pass
     * (a new Metal encoder starts from the defaults) and applied as Vulkan dynamic state before each draw */
    lagfx_a64_obj_t *dsobj; VkFormat ds_dfmt, ds_sfmt;
    struct { lagfx_a64_dss_t dss; uint32_t sref[2]; uint32_t cull, winding, fill, clip; float bias[3]; float blend_color[4]; bool dirty; } es;
    bool wrote_storage;              /* a draw of the open pass may write storage images: pass_end adds a shader-write barrier */
    deferred_t *def; uint32_t ndef, capdef;
    struct { uint64_t id, bytes; char src[48]; const uint32_t *spv; } fsrun;   /* the fragment module the LAST prepared draw executes (capture: cap_draw fs_run=); src "" = none */
    lagfx_a64_cmp_t *cmp;            /* compute segments (arm64_compute.c), created by the first type 1 segment with LAGFX_ARM64_COMPUTE=1 */
    lagfx_a64_tile_t *tile;          /* tile shader stage (arm64_tile.c), created by the first tile record */
    lagfx_a64_msaa_pass_t ms;        /* multisample state of the open pass (arm64_msaa.c): sample count, deferred store tags, resolve targets */
    struct { VkRenderingAttachmentInfo ca[4], dai, sai; bool has_d, has_s; VkImage img; } rsnap;   /* how the open pass began: a tile dispatch ends and resumes it (LOAD ops) */
    /* Asynchronous pipeline compile (LAGFX_PIPE_ASYNC=1, src/vulkan/pipeline_async.h). async_ok: THIS exec may be thrown away and re-run (inside a compute drain with the completion queue, no capture,
     * begun undoable). defer_exec: a draw met a pipeline that is still compiling. committed: something with an effect outside the mirror ran (an Info segment wrote the guest's reply, compute):
     * from then on a missing pipeline is built synchronously as before. defer_streak: consecutive deferrals (a cap makes the next run synchronous, so a command can never starve). */
    lagfx_pipe_async_t *pa; bool async_ok, defer_exec, committed, leak_pipes, force_sync; uint32_t defer_streak;
    lagfx_draw_acct_t *da;   /* g7-draw-acct: what became of every draw, per pipeline (see src/vulkan/draw_acct.h); created at the first exec */
    /* Pipeline objects whose release has to wait for a compile worker that is still inside the driver (the exec thread must not block on it with the exec lock held: a Turnip compile is 20-34 s). They are
     * out of the object table already; flush_deferred retries them, lagfx_a64_exec_free releases them after the workers were joined. */
    void **zomb; uint32_t nzomb, capzomb;
    bool announced;   /* the one-line effective-setting log was written */
    /* Per-channel hold (LAGFX_PIPE_CHAN_HOLD=1): what each deferred channel waits for. A deferred command keeps its own channel's ring position; other channels keep executing unless
     * their exec names a resource of an EARLIER deferred command of the same task (conflict -> they wait behind it, order kept). cw[ch].live: a command of channel ch is deferred; seq: its age (kept
     * across re-deferrals, so a re-run only waits for older ones: no cycle); refs / task: its resource list (overflow = names too many, conflicts with everything of the task);
     * key: the build it waits for (has_key), peeked with lagfx_pipe_async_peek. cand*: the running exec's own list; conflict / have_key: this run's outcome. */
    struct { bool live, overflow, has_key; uint64_t seq; uint32_t task, n, refs[A64_CW_REFS]; const void *owner; size_t klen; uint8_t key[LAGFX_PA_KEY_MAX]; } cw[32];
    uint64_t cw_seq;
    uint32_t cand_task, cand_n, cand_refs[A64_CW_REFS]; bool cand_overflow, conflict, have_key; const void *key_owner; size_t key_len; uint8_t key_buf[LAGFX_PA_KEY_MAX];
    /* Learned quarantine (src/vulkan/quarantine.h; everything below stays empty while LAGFX_QUARANTINE_FILE is unset). quar: the file object (its own mutex: a compile worker records through it).
     * qx: the distinct pipelines THIS exec drew with (SPIR-V hash pair + descriptor hash, not pointers: they outlive the objects); nqpend_total = how many distinct ones the pending exec had (dropped ones included). qpend: the same list of an exec whose fence did not signal within the bounded
     * wait; written to the file if the device is latched lost before that exec finishes, dropped if it finishes. */
    lagfx_quar_t *quar; bool quar_dev;
    struct a64_qkey { uint64_t vs, fs, desc; uint32_t ref; } qx[A64_QUAR_EXEC], qpend[A64_QUAR_EXEC]; uint32_t nqx, nqpend, nqpend_total, qx_dropped, quar_nlog, quar_nlog_pend;
    /* in-run pipeline quarantine (arm64_pipeline.h lagfx_psus_*): sx = pipelines this exec drew with, susp = suspects after an exec whose fence never signalled. device-lost summary. */
    lagfx_psus_set_t sx, susp; bool psus_on; uint64_t last_pso_ref;
    uint64_t lost_refused, lost_first_exec, lost_first_pso; bool lost_seen;
    uint8_t pf_refuse;   /* why the last pipeline_for returned no pipeline: 0 = the Vulkan build itself failed (or a cached build failure), else PF_* (a policy / device state that a replacement shader must not override) */
    bool ibr_on;   /* the draw being recorded is a fetch split draw that needs the instance / base scheme (firstInstance 0, instance-rate streams rebound base + n / rate elements further; draw_cmd_core sets it before the pipeline is chosen, clears it after the draw) */
    bool ibr_pc;   /* with ibr_on: the vertex shader also reads InstanceIndex / BaseInstance / BaseVertex, so the push-constant variant of the pipeline (and its layout) is used and the logical values are pushed */
    uint32_t leaked_pipes;   /* pipeline objects deliberately not freed at teardown (leak_pipes), for the one log line */
} a64_run_t;

#define RUN(p) ((a64_run_t *)(p)->a64_exec)
#define CNT(p) ((p)->diag2.exec.run)

#define RUN(p) ((a64_run_t *)(p)->a64_exec)
#define CNT(p) ((p)->diag2.exec.run)

bool lagfx_a64_exec_enabled(const lagfx_protocol_t *p) {
    if (!lagfx_proto_arm64(p)) return false;
    const char *e = getenv("LAGFX_ARM64_EXEC");
    return e && e[0] == '1' && e[1] == 0;
}

static struct lagfx_vk_state *get_vk(lagfx_protocol_t *p) {
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    struct lagfx_vk_state *vk = dev ? dev->vk : NULL;
    return (vk && vk->initialized && vk->device != VK_NULL_HANDLE) ? vk : NULL;
}

/* The depth / stencil and raster state is applied with dynamic-state commands (cull mode, front face, depth test / write / compare, stencil test / op): Vulkan 1.3 core, or
 * VK_EXT_extended_dynamic_state on an older device (instance.c resolves the entry points once: vk->eds). Without either the previous behaviour stays (state ignored, counted).
 * The name is kept from the 1.3-only version. */
static bool vk_core13(const struct lagfx_vk_state *vk) { return vk->have_eds; }

/* ---- learned pipeline quarantine (env LAGFX_QUARANTINE_FILE, read at every call; unset = every function below returns at once and nothing changes) ----
 * Evidence, not heuristics: a pipeline is recorded only when the device became lost (VK_ERROR_DEVICE_LOST, or a fence that never signalled) while an exec that DREW with it was in flight, or
 * while the driver was compiling it. Key = device + driver + library build, and the pipeline's FULL identity: lagfx_pipeline_spv_hash of the vertex / fragment SPIR-V and
 * lagfx_pipeline_desc_hash of the descriptor the VkPipeline was built from (so the same shader pair on another attachment format / sample count is another entry).
 * An exec usually draws with several pipelines and the driver does not say which one it died on: those are SUSPECTS (n = how many the exec had) and apply only per the policy of
 * quarantine.h (n = 1, or the same key in 2 runs); a compile that lost the device is STRONG. LAGFX_QUARANTINE_MODE: "apply" skips what the policy says (the no_pipeline path, exactly like
 * LAGFX_SKIP_UBER); anything else only records. The latch itself stays sticky: the run that records is still lost. */
static void quar_set_dev(a64_run_t *r) {
    if (r->quar_dev || !r->quar || !r->vk) return;
    const char *bi = lagfx_build_info();
    const lagfx_quar_dev_t d = { r->vk->phys_props.vendorID, r->vk->phys_props.deviceID, r->vk->phys_props.driverVersion, r->vk->driver_name[0] ? lagfx_pipeline_spv_hash(r->vk->driver_name, strlen(r->vk->driver_name)) : 0,
                                 lagfx_pipeline_spv_hash(bi, strlen(bi)) };
    lagfx_quar_set_device(r->quar, &d);
    r->quar_dev = true;
}
static bool quar_desc_key(const lagfx_pipeline_desc_t *d, lagfx_quar_key_t *k) {
    if (!d->vertex_spv || !d->fragment_spv || !d->vertex_spv_bytes || !d->fragment_spv_bytes) return false;   /* a resolver that keeps no SPIR-V: no identity, never quarantined */
    k->vs = lagfx_pipeline_spv_hash(d->vertex_spv, d->vertex_spv_bytes), k->fs = lagfx_pipeline_spv_hash(d->fragment_spv, d->fragment_spv_bytes), k->desc = lagfx_pipeline_desc_hash(d);
    return true;
}
static bool quar_key(a64_pipe_t *pp) {   /* the SPIR-V pair is hashed once per pipeline object */
    if (!pp->q_key) { lagfx_quar_key_t k; pp->q_key = quar_desc_key(&pp->src.desc, &k) ? 1 : 2; if (pp->q_key == 1) pp->q_vs = k.vs, pp->q_fs = k.fs; }
    return pp->q_key == 1;
}
static void quar_sync_counters(a64_run_t *r, lagfx_protocol_t *p) {
    lagfx_quar_stats_t st;
    const lagfx_quar_mode_t m = lagfx_quar_env_mode();
    if (!r->quar || !m) return;
    lagfx_quar_stats(r->quar, &st);
    CNT(p).quar_mode = (uint64_t)m, CNT(p).quar_recorded = st.recorded, CNT(p).quar_applicable = st.applicable, CNT(p).quar_bad_lines = st.bad_lines, CNT(p).quar_io_errors = st.io_errors;
    CNT(p).quar_file_strong = st.strong, CNT(p).quar_file_suspect_qualified = st.suspect_qualified, CNT(p).quar_file_suspect_pending = st.suspect_pending, CNT(p).quar_file_ignored = (uint64_t)st.other + st.old_lines;
}
/* pipeline_for, BEFORE the descriptor exists: this variant (kh = hash of its cache key) already has a verdict that applies and the mode is "apply" -> the draw is dropped and counted. */
static bool quar_skip_known(lagfx_protocol_t *p, a64_pipe_t *pp, lagfx_quar_mode_t mode, uint64_t kh) {
    if (mode != LAGFX_QUAR_APPLY) return false;
    for (uint32_t i = 0; i < pp->nqv; i++)
        if (pp->qv[i].kh == kh) { if (pp->qv[i].v != LAGFX_QUAR_STRONG && pp->qv[i].v != LAGFX_QUAR_SUSPECT_QUALIFIED) return false; CNT(p).quar_skip_draws++; return true; }
    return false;
}
/* pipeline_for, once the descriptor d of the VkPipeline is final: true = quarantined on this device + driver + library build AND the mode is "apply" (not built, the draw is dropped and counted).
 * *qd = the descriptor hash (0 = this pipeline has no identity). A suspect that does not qualify yet, and everything in mode "record", is built and drawn normally (counted, logged once). */
static bool quar_skip(a64_run_t *r, lagfx_protocol_t *p, a64_pipe_t *pp, const lagfx_pipeline_desc_t *d, lagfx_quar_mode_t mode, uint64_t kh, uint64_t *qd) {
    const char *path = lagfx_quar_env_path();
    *qd = 0;
    if (!mode || !path || !r->quar || !quar_key(pp)) return false;
    quar_set_dev(r);
    const lagfx_quar_key_t k = { pp->q_vs, pp->q_fs, lagfx_pipeline_desc_hash(d) };
    *qd = k.desc;
    lagfx_quar_verdict_t v = LAGFX_QUAR_CLEAN; bool fresh = true, stored = false;
    for (uint32_t i = 0; i < pp->nqv; i++) if (pp->qv[i].kh == kh) { v = (lagfx_quar_verdict_t)pp->qv[i].v; fresh = false; break; }
    if (fresh) {
        v = lagfx_quar_verdict(r->quar, path, &k);
        if (pp->nqv < A64_QV) pp->qv[pp->nqv].kh = kh, pp->qv[pp->nqv].v = (uint8_t)v, pp->nqv++, stored = true;
    }
    const bool applies = v == LAGFX_QUAR_STRONG || v == LAGFX_QUAR_SUSPECT_QUALIFIED;
    if (stored) {   /* once per variant: counters + one line (a variant that did not fit the table is only counted per draw) */
        const char *ev = v == LAGFX_QUAR_STRONG ? "strong (device lost while compiling it)" : "suspect, qualified (device lost under an exec that drew with it: its only pipeline, or seen in 2 runs)";
        if (applies && mode == LAGFX_QUAR_APPLY) {
            CNT(p).quar_skip_pipes++;
            if (r->quar_nlog < 32u) { r->quar_nlog++; LAGFX_WARN("g7-quarantine: skip pipe_ref=%u vs=%016llx fs=%016llx desc=%016llx evidence=%s; not built, its draws are skipped. A new driver version, a new library build or deleting %s gives it a fresh chance", pp->ref, (unsigned long long)k.vs, (unsigned long long)k.fs, (unsigned long long)k.desc, ev, path); }
        } else if (applies) {
            CNT(p).quar_would_skip_pipes++;
            if (r->quar_nlog < 32u) { r->quar_nlog++; LAGFX_WARN("g7-quarantine: mode=record: pipe_ref=%u vs=%016llx fs=%016llx desc=%016llx evidence=%s WOULD be skipped with LAGFX_QUARANTINE_MODE=apply; it is built and drawn", pp->ref, (unsigned long long)k.vs, (unsigned long long)k.fs, (unsigned long long)k.desc, ev); }
        } else if (v == LAGFX_QUAR_SUSPECT_PENDING) {
            CNT(p).quar_suspect_pending++;
            if (r->quar_nlog_pend < 32u) { r->quar_nlog_pend++; LAGFX_WARN("g7-quarantine: suspect (not applied) pipe_ref=%u vs=%016llx fs=%016llx desc=%016llx: recorded in ONE earlier run together with other pipelines of the same exec; it is built and drawn (it qualifies only if the device is lost under it in a second run)", pp->ref, (unsigned long long)k.vs, (unsigned long long)k.fs, (unsigned long long)k.desc); }
        }
        quar_sync_counters(r, p);
    }
    if (!applies || mode != LAGFX_QUAR_APPLY) return false;
    CNT(p).quar_skip_draws++;
    return true;
}
/* a draw was recorded with pp's current VkPipeline: remember its key for this exec (distinct keys only) */
static void quar_note_draw(a64_run_t *r, a64_pipe_t *pp) {
    if (!pp->q_cur || !lagfx_quar_env_path() || !r->quar || !quar_key(pp)) return;
    for (uint32_t i = 0; i < r->nqx; i++) if (r->qx[i].vs == pp->q_vs && r->qx[i].fs == pp->q_fs && r->qx[i].desc == pp->q_cur) return;
    if (r->nqx == A64_QUAR_EXEC) { r->qx_dropped++; return; }   /* (a repeat of a dropped key is counted again: n errs high, towards "suspect", never towards n=1) */
    r->qx[r->nqx].vs = pp->q_vs, r->qx[r->nqx].fs = pp->q_fs, r->qx[r->nqx].desc = pp->q_cur, r->qx[r->nqx].ref = pp->ref, r->nqx++;
}
/* total: the number of distinct pipelines of the event (the n= of the lines; >= n when the per-exec list overflowed). */
static void quar_record_set(a64_run_t *r, lagfx_protocol_t *p, const struct a64_qkey *k, uint32_t n, uint32_t total, const char *why) {
    const char *path = lagfx_quar_env_path();
    if (!path || !r->quar || !n) return;
    quar_set_dev(r);
    for (uint32_t i = 0; i < n; i++) {
        const lagfx_quar_key_t qk = { k[i].vs, k[i].fs, k[i].desc };
        const int w = lagfx_quar_record(r->quar, path, &qk, why, total);
        LAGFX_ERR("g7-quarantine: %s pipe_ref=%u vs=%016llx fs=%016llx desc=%016llx why=%s n=%u: the device was lost while %s. %s (file %s, mode %s)",
                  w ? "recorded" : "NOT written (nothing new for this key in this run, file full / ignored, or I/O error)", k[i].ref, (unsigned long long)k[i].vs, (unsigned long long)k[i].fs, (unsigned long long)k[i].desc, why, total,
                  why[0] == 'c' ? "the driver was compiling this pipeline" : "an exec that drew with this pipeline was in flight",
                  why[0] == 'c' ? "STRONG evidence: applies from the next run" : total > 1u ? "SUSPECT: the exec drew with several pipelines and the driver does not say which one; it applies only after a second run loses the device under it" : "SUSPECT, the exec's only pipeline: applies from the next run",
                  path, lagfx_quar_mode_name(lagfx_quar_env_mode()));
    }
    quar_sync_counters(r, p);
}
/* lagfx_pipe_async lost callback: WORKER thread, the async table's mutex held. Touches only the quarantine object (own mutex) and the descriptor it is given: no exec state, no counters. */
static void quar_async_lost(void *ctx, const lagfx_pipeline_desc_t *d) {
    lagfx_quar_t *q = ctx;
    const char *path = lagfx_quar_env_path();
    lagfx_quar_key_t k;
    if (!path || !q || !d || !quar_desc_key(d, &k)) return;
    const int w = lagfx_quar_record(q, path, &k, "compile", 1);
    LAGFX_ERR("g7-quarantine: %s vs=%016llx fs=%016llx desc=%016llx why=compile: the driver answered VK_ERROR_DEVICE_LOST while compiling this pipeline (worker thread); STRONG evidence: with LAGFX_QUARANTINE_MODE=apply it is not built on the next run with this device + driver version + library build (file %s)",
              w ? "recorded" : "NOT written (already known, file full / ignored, or I/O error)", (unsigned long long)k.vs, (unsigned long long)k.fs, (unsigned long long)k.desc, path);
}
/* An exec that was still running after the bounded wait (qpend): the device is latched lost now -> its pipelines are the evidence; it finished -> forget them. */
static void quar_settle(a64_run_t *r, lagfx_protocol_t *p) {
    if (!r || !r->nqpend) return;
    if (r->vk && lagfx_vk_device_lost(r->vk)) { quar_record_set(r, p, r->qpend, r->nqpend, r->nqpend_total, "pending"); r->nqpend = 0; }
    else if (!lagfx_a64_res_is_pending(p)) r->nqpend = 0;
}
/* lagfx_a64_exec_end, after the one submit + bounded wait. was_lost: the latch before the submit (an exec that starts on a lost device proves nothing about its pipelines). */
static void quar_after_submit(a64_run_t *r, lagfx_protocol_t *p, lagfx_a64_status_t st, bool was_lost) {
    if (!r->nqx || was_lost || st == LAGFX_A64_DONE) return;
    if (r->vk && lagfx_vk_device_lost(r->vk)) quar_record_set(r, p, r->qx, r->nqx, r->nqx + r->qx_dropped, st == LAGFX_A64_PENDING ? "pending" : "exec");
    else if (st == LAGFX_A64_PENDING) { memcpy(r->qpend, r->qx, sizeof r->qpend); r->nqpend = r->nqx, r->nqpend_total = r->nqx + r->qx_dropped; }   /* not known yet: lagfx_a64_res_poll / the retire path decides (quar_settle) */
}

/* ---- in-run pipeline quarantine + device-lost fast refusal (arm64_pipeline.h lagfx_psus_*) ---- */
static bool psus_env_on(void) { const char *e = getenv("LAGFX_PSO_QUARANTINE"); return !(e && e[0] == '0' && !e[1]); }
static void psus_note_draw(a64_run_t *r, a64_pipe_t *pp) {   /* a draw was recorded with pp: remember its SPIR-V pair for this exec (distinct) */
    r->last_pso_ref = pp->ref;
    if (!r->psus_on || !quar_key(pp)) return;
    (void)lagfx_psus_add(&r->sx, pp->q_vs, pp->q_fs, pp->ref);
}
/* after the submit + bounded wait: an exec whose fence is NOT signalled arms its pipelines as suspects for the rest of the run (cleared again by psus_settle if it finishes) */
static void psus_after_submit(a64_run_t *r, lagfx_a64_status_t st, bool was_lost) {
    const int code = st == LAGFX_A64_DONE ? 0 : st == LAGFX_A64_PENDING ? 1 : 2;
    if (!r->sx.n || !lagfx_psus_decide(code, r->psus_on, was_lost)) return;
    for (uint32_t i = 0; i < r->sx.n; i++) {
        (void)lagfx_psus_add(&r->susp, r->sx.k[i].vs, r->sx.k[i].fs, r->sx.k[i].ref);
        LAGFX_WARN("g7-pso-suspect: hash=%016llx/%016llx pipe_ref=%u reason=fence_unsignalled n=%u: the exec that drew with it did not finish after the bounded wait (a suspect, not proof: the driver does not name the pipeline). Nothing else runs while it is pending (the ring holds later commands), so this is a record, not a skip; the cross-run skip is LAGFX_QUARANTINE_FILE + LAGFX_QUARANTINE_MODE=apply. LAGFX_PSO_QUARANTINE=0 turns this line off",
                   (unsigned long long)r->sx.k[i].vs, (unsigned long long)r->sx.k[i].fs, r->sx.k[i].ref, r->sx.n);
    }
}
static void lost_summary(a64_run_t *r, lagfx_protocol_t *p, const char *when) {
    uint64_t imgf = 0; for (int i = 0; i < 5; i++) imgf += CNT(p).img_fail_stage[i];
    LAGFX_WARN("g7-device-lost: first_exec=%llu first_pso=%llu(suspect or last drawn) refused_execs=%llu img_fail=%llu img_fail_device_lost=%llu suspects=%u (pso_skip_draws=%llu: none, see g7-pso-suspect) (%s)",
               (unsigned long long)r->lost_first_exec, (unsigned long long)r->lost_first_pso, (unsigned long long)r->lost_refused, (unsigned long long)imgf,
               (unsigned long long)CNT(p).img_fail_lost, r->susp.n, 0ull, when);
}
/* exec_begin on a latched-lost device: no resource work (every image creation / upload would only fail again: 4,765 g7-img-fail lines in one run), the command completes FAILED, aggregated counters */
static void lost_refuse(a64_run_t *r, lagfx_protocol_t *p) {
    if (!r->lost_seen) { r->lost_seen = true, r->lost_first_exec = CNT(p).execs, r->lost_first_pso = r->susp.n ? r->susp.k[0].ref : r->last_pso_ref; lost_summary(r, p, "first refused exec"); }
    r->lost_refused++;
    if (((r->lost_refused - 1u) & 1023u) == 0 && r->lost_refused > 1u) lost_summary(r, p, "every 1024th refusal");
    CNT(p).submit_failed++;
    lagfx_arm64_submit_mark_failed(lagfx_arm64_submit_current(p));   /* the stamp completes as failed, in order: never a pretend success */
}

/* ---- destruction (parked while the GPU may still use the object: a command buffer being recorded or a submission in flight) ---- */

static void destroy_pipeline_vk(struct lagfx_vk_state *vk, VkPipeline pl) { if (vk && pl) vkDestroyPipeline(vk->device, pl, NULL); }
static bool zomb_park(a64_run_t *r, void *obj) {
    if (r->nzomb == r->capzomb) {
        uint32_t nc = r->capzomb ? r->capzomb * 2u : 16u;
        void **n = realloc(r->zomb, nc * sizeof *n);
        if (!n) return false;
        r->zomb = n, r->capzomb = nc;
    }
    r->zomb[r->nzomb++] = obj;
    return true;
}
static void destroy_obj_now(a64_run_t *r, void *obj);
/* Parked pipeline objects whose compile has returned are released now (never blocks). */
static void zomb_retry(a64_run_t *r) {
    for (uint32_t i = 0; i < r->nzomb; ) {
        void *z = r->zomb[i];
        if (r->pa && !lagfx_pipe_async_forget_owner(r->pa, z, 0u)) { i++; continue; }
        r->zomb[i] = r->zomb[--r->nzomb];
        CNT(r->p).pipe_destroy_retired++;
        destroy_obj_now(r, z);
    }
}
static void destroy_obj_now(a64_run_t *r, void *obj) {
    objhdr_t *h = obj;
    if (h->kind == K_PIPE) {
        a64_pipe_t *pp = obj;
        /* INTENTIONAL LEAK (teardown only). leak_pipes is set by lagfx_a64_exec_free when a compile worker was still inside vkCreateGraphicsPipelines after LAGFX_PIPE_JOIN_MS: the worker is
         * detached and its descriptor points INTO a pipeline object (shader modules, SPIR-V, entry-point names, layout), so freeing would be a use-after-free in the driver call. Which object the
         * running build belongs to is not asked for: all pipeline objects of this exec state are kept, with the async table and the VkDevice (vk->leak_device), which the same event already leaks.
         * Nothing frees them when the worker ends later, on purpose: the release would run on a worker thread after the protocol / resolver context (pp->src.release's user) and the exec lock
         * are gone, and would call into a driver that just spent > 40 s in one call. It cannot accumulate while a device runs: during a run a pipeline whose build is still running is PARKED
         * (zomb_park) and released by zomb_retry once the compile returned. Cost: this exec state's pipeline objects (about 3 KB each + their SPIR-V) once per protocol teardown that hits a
         * hung compile; counted (pipe_objs_leaked) and logged once by lagfx_a64_exec_free. */
        if (r->leak_pipes) { r->leaked_pipes++; return; }
        if (r->pa) {
            /* NEVER block here: this runs on the exec thread under the exec lock (guest released / rewrote a pipeline object while its build runs), and a blocked exec thread stalls every channel and every
             * vCPU that rings the doorbell for the whole compile (up to the 40 s join bound). Queued builds are cancelled and finished ones destroyed at once (wait 0); a RUNNING one parks the object. */
            if (!lagfx_pipe_async_forget_owner(r->pa, pp, 0u)) {
                if (zomb_park(r, pp)) { CNT(r->p).pipe_destroy_parked++; return; }
                LAGFX_WARN("pipeline-async: pipeline object %u still compiling and cannot be parked: leaked, not released", pp->ref);
                return;
            }
        }
        for (uint32_t i = 0; i < pp->ncache; i++) destroy_pipeline_vk(r->vk, pp->cache[i].pl);
        for (uint32_t i = 0; r->vk && i < pp->nfv; i++) { if (pp->fv[i].vm) vkDestroyShaderModule(r->vk->device, pp->fv[i].vm, NULL); if (pp->fv[i].fm) vkDestroyShaderModule(r->vk->device, pp->fv[i].fm, NULL); }
        for (uint32_t i = 0; i < pp->nfv; i++) { free(pp->fv[i].fspv); pp->fv[i].fspv = NULL; }
        if (r->vk && pp->ibr.vm) vkDestroyShaderModule(r->vk->device, pp->ibr.vm, NULL);
        if (r->vk && pp->ibr.pl) vkDestroyPipelineLayout(r->vk->device, pp->ibr.pl, NULL);
        free(pp->ibr.spv);
        if (pp->src.release) pp->src.release(pp->src.user);
        free(pp->built_desc);
        free(pp);
    } else if (h->kind == K_SAMP) {
        a64_samp_t *sm = obj;
        if (r->vk && sm->s) vkDestroySampler(r->vk->device, sm->s, NULL);
        for (uint32_t i = 0; r->vk && i < sm->nvar; i++) if (sm->var[i].s) vkDestroySampler(r->vk->device, sm->var[i].s, NULL);
        for (uint32_t i = 0; r->vk && i < sm->ncub; i++) if (sm->cub[i].s) vkDestroySampler(r->vk->device, sm->cub[i].s, NULL);
        free(sm);
    } else free(obj);
}
static void defer(a64_run_t *r, int kind, void *obj, VkPipeline pl) {
    if (r->ndef == r->capdef) {
        uint32_t nc = r->capdef ? r->capdef * 2u : 64u;
        deferred_t *n = realloc(r->def, nc * sizeof *n);
        if (!n) return;   /* cannot park it: leaking one object is the safe choice (freeing under a recording command buffer is not) */
        r->def = n, r->capdef = nc;
    }
    r->def[r->ndef++] = (deferred_t){ kind, obj, pl, VK_NULL_HANDLE };
}
static void obj_destroy_cb(void *ctx, void *obj) {
    a64_run_t *r = ctx;
    if (lagfx_a64_res_busy(r->p)) defer(r, 0, obj, VK_NULL_HANDLE); else destroy_obj_now(r, obj);   /* in use by recorded or still-running work */
}
/* Only once no exec records and none is in flight (its fence signalled). */
static void flush_deferred(a64_run_t *r) {
    zomb_retry(r);   /* a parked pipeline object does not depend on the GPU (it left the table before any new exec could name it) */
    if (lagfx_a64_res_busy(r->p)) return;
    lagfx_a64_cmp_flush(r->cmp);
    lagfx_a64_tile_flush(r->tile);   /* its descriptor sets are no longer referenced */
    for (uint32_t i = 0; i < r->ndef; i++) {
        if (r->def[i].kind == 2) { if (r->vk && r->dpool) vkFreeDescriptorSets(r->vk->device, r->dpool, 1, &r->def[i].ds); }
        else if (r->def[i].kind) destroy_pipeline_vk(r->vk, r->def[i].pipe);
        else destroy_obj_now(r, r->def[i].obj);
    }
    r->ndef = 0;
    r->last_ds = VK_NULL_HANDLE, r->last_ds_key = 0;
}

/* ---- object creation: only pipelines live in this table; buffers and textures are the mirror's (arm64_resources.c) ---- */

/* Serialized sampler (tag 3): decoded by arm64_sampler.c (layout and what is / is not mapped are documented there). */
static void *make_sampler(a64_run_t *r, lagfx_protocol_t *p, const lagfx_task_entry_t *t, const uint32_t e[3]) {
    uint8_t d[32];
    uint32_t size = e[0] >> 8;
    if (!r->vk || size < 20u || !lagfx_arm64_task_read(p, t, (uint64_t)e[2] << 32 | e[1], d, size < sizeof d ? size : sizeof d)) { CNT(p).obj_unsupported++; return NULL; }
    a64_samp_t *sm = calloc(1, sizeof *sm);
    if (!sm) return NULL;
    sm->h.kind = K_SAMP;
    uint32_t sf = lagfx_a64_sampler_decode_ex(d, size < sizeof d ? size : sizeof d, r->vk->have_sampler_anisotropy, r->vk->phys_props.limits.maxSamplerAnisotropy, r->vk->have_sampler_mirror_clamp, &sm->ci);
    sm->mip = (sf & LAGFX_A64_SAMP_MIPMAPPED) != 0;
    sm->cflags = sf & (LAGFX_A64_SAMP_CUBIC_MIN | LAGFX_A64_SAMP_CUBIC_MAG);
    if (sf & LAGFX_A64_SAMP_COMPARE_IGNORED) CNT(p).ext_samp_compare++;
    if (sf & LAGFX_A64_SAMP_UNNORM_APPLIED) CNT(p).ext_samp_unnorm++;
    if (sf & LAGFX_A64_SAMP_MIRROR_CLAMP_APPROX) CNT(p).ext_samp_mirror_clamp++;
    if (sf & LAGFX_A64_SAMP_FILTER_UNKNOWN) CNT(p).ext_samp_filter_unknown++;
    if (sf & (LAGFX_A64_SAMP_ADDR_UNKNOWN | LAGFX_A64_SAMP_MIP_UNKNOWN | LAGFX_A64_SAMP_FILTER_UNKNOWN)) {   /* enum values outside the public Metal range: counted + logged once per state word (sampler_cache.c) */
        if (sf & LAGFX_A64_SAMP_ADDR_UNKNOWN) CNT(p).ext_samp_addr_unknown++;
        if (sf & LAGFX_A64_SAMP_MIP_UNKNOWN) CNT(p).ext_samp_mip_unknown++;
        lagfx_sampler_diag_rt_count((sf & LAGFX_A64_SAMP_ADDR_UNKNOWN) != 0, (sf & LAGFX_A64_SAMP_MIP_UNKNOWN) != 0, (sf & LAGFX_A64_SAMP_FILTER_UNKNOWN) != 0, lagfx_le32(d + 12));
    }
    if (vkCreateSampler(r->vk->device, &sm->ci, NULL, &sm->s) != VK_SUCCESS) { free(sm); p->diag2.exec.pipe.sampler_failed++; return NULL; }
    p->diag2.exec.pipe.samplers++;
    return sm;
}

/* The sampler with other LOD clamps (setFragmentSamplerState:lodMinClamp:lodMaxClamp:). A non-mip-mapped descriptor keeps its single level whatever the clamps
 * say. Variants are cached on the sampler object (at most A64_SAMP_VARIANTS; further ones fall back to the plain sampler, counted). */
static VkSampler sampler_variant(a64_run_t *r, a64_samp_t *sm, float lo, float hi) {
    if (!sm->mip) return sm->s;
    if (!(lo >= 0.f)) lo = 0.f;
    if (!(hi >= lo)) return sm->s;
    if (hi > VK_LOD_CLAMP_NONE) hi = VK_LOD_CLAMP_NONE;
    for (uint32_t i = 0; i < sm->nvar; i++) if (sm->var[i].lo == lo && sm->var[i].hi == hi) return sm->var[i].s;
    VkSamplerCreateInfo ci = sm->ci;
    ci.minLod = lo, ci.maxLod = hi;
    if (sm->nvar == A64_SAMP_VARIANTS) { CNT(r->p).ext_samp_lod_dropped++; return sm->s; }   /* a recorded descriptor set may still use an old one: never replaced, the plain sampler is used */
    VkSampler v = VK_NULL_HANDLE;
    if (vkCreateSampler(r->vk->device, &ci, NULL, &v) != VK_SUCCESS) return sm->s;
    sm->var[sm->nvar].lo = lo, sm->var[sm->nvar].hi = hi, sm->var[sm->nvar].s = v, sm->nvar++;
    return v;
}

static void *make_dss(a64_run_t *r, lagfx_protocol_t *p, const lagfx_task_entry_t *t, const uint32_t e[3]) {
    uint8_t d[LAGFX_A64_DSS_SIZE];
    a64_dss_t *o;
    if ((e[0] >> 8) != LAGFX_A64_DSS_SIZE || !lagfx_arm64_task_read(p, t, (uint64_t)e[2] << 32 | e[1], d, sizeof d)) { CNT(p).dss_bad++; return NULL; }
    o = calloc(1, sizeof *o);
    if (!o) return NULL;
    if (!lagfx_a64_dss_decode(d, sizeof d, &o->d)) { CNT(p).dss_bad++; free(o); return NULL; }
    (void)r;
    o->h.kind = K_DSS;
    CNT(p).dss_decoded++;
    return o;
}

/* Render pipeline object dependency check, DEFAULT ON; LAGFX_RENDER_PIPE_VERIFY_DEP=0 turns it off (pipeline_current then looks at the payload hash only, as before). Independent of the mirror
 * lookup check (LAGFX_RES_LOOKUP_VERIFY_ROOT); the library bytes inside the stamp follow LAGFX_KCACHE_VERIFY_LIB like the compute kernel cache. Read at every call (tests switch it). */
static bool render_dep_verify_enabled(void) { const char *e = getenv("LAGFX_RENDER_PIPE_VERIFY_DEP"); return !(e && e[0] == '0'); }

static void *make_pipeline(a64_run_t *r, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3]) {
    LAGFX_SUB_GUARD(LAGFX_SUB_DESC);
    if (!r->resolver) { CNT(p).pipeline_unresolved++; return NULL; }
    a64_pipe_t *pp = calloc(1, sizeof *pp);
    if (!pp) return NULL;
    pp->h.kind = K_PIPE, pp->ref = ref;
    const uint64_t hold_t0 = lagfx_hold_now_ns();
    const bool resolved = r->resolver(r->resolver_ctx, p, t, ref, e, &pp->src);
    lagfx_hold_note(LAGFX_HOLD_RESOLVE, hold_t0, 0);
    if (!resolved) { CNT(p).pipeline_unresolved++; free(pp); return NULL; }
    if (render_dep_verify_enabled()) {   /* the same bytes the resolver just read: a later change of any of them is noticed by pipeline_current */
        pp->dep_ok = lagfx_a64_pipeline_dep_stamp_for(1, p, t, ref, &pp->dep), pp->dep_exec = CNT(p).execs;
        if (!pp->dep_ok) pp->dep_pending = true, p->diag2.exec.pipe.pipe_dep_unstamped++;   /* dep_pending: verification was on but there is no stamp: pipeline_current tries again (late stamp); with the switch off at creation it stays false = intentionally unstamped */
    }
    return pp;
}

static void *obj_create_inner(a64_run_t *r, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3]) {
    lagfx_a64_dump_touch_object(p, t, ref, e);   /* LAGFX_ARM64_DUMP=1: a pipeline / sampler first read here is captured even if no resource list named it */
    if ((e[0] & 0xffu) == LAGFX_A64_OBJ_SERIALIZED) {   /* by the payload's own tag: 3 = sampler, 4 = depth/stencil state; anything else goes to the pipeline resolver, which rejects what it cannot execute */
        uint8_t tg[4];
        bool have = (e[0] >> 8) >= 4u && lagfx_arm64_task_read(p, t, (uint64_t)e[2] << 32 | e[1], tg, 4);
        if (have && lagfx_le32(tg) == 3u) return make_sampler(r, p, t, e);
        if (have && lagfx_le32(tg) == LAGFX_A64_DSS_TAG) return make_dss(r, p, t, e);
        return make_pipeline(r, p, t, ref, e);
    }
    CNT(p).obj_unsupported++;
    return NULL;
}
static void *obj_create_cb(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3]) {
    a64_run_t *r = ctx;
    void *o = obj_create_inner(r, p, t, ref, e);
    if (o) ((objhdr_t *)o)->gen = ++r->gen_ctr;
    return o;
}

static a64_run_t *run_get(lagfx_protocol_t *p, bool create) {
    if (p->a64_exec || !create) return RUN(p);
    a64_run_t *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->p = p;
    lagfx_a64_obj_ops_t ops = { r, obj_create_cb, obj_destroy_cb };
    r->objs = lagfx_a64_objects_new(&ops);
    if (!r->objs) { free(r); return NULL; }
    r->quar = lagfx_quar_new();   /* inert until LAGFX_QUARANTINE_FILE is set (NULL on OOM: the feature is off) */
    r->resolver = lagfx_a64_pipeline_resolve;   /* the default resolver of ARM64 mode (arm64_pipeline.c); lagfx_a64_exec_set_pipeline_resolver overrides it */
    p->a64_exec = r;
    return r;
}

static void *get_kind(a64_run_t *r, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, uint32_t kind) {
    void *o = lagfx_a64_objects_get(r->objs, p, t, ref, NULL);
    return (o && ((objhdr_t *)o)->kind == kind) ? o : NULL;
}
static a64_pipe_t *get_pipe(a64_run_t *r, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref) { return get_kind(r, p, t, ref, K_PIPE); }

static void pass_end(a64_run_t *r);
static void reset_frag_tables(a64_run_t *r);

/* ---- API: configuration and lifetime ---- */

void lagfx_a64_exec_set_pipeline_resolver(lagfx_protocol_t *p, lagfx_a64_pipeline_resolver_t fn, void *ctx) {
    if (!p) return;
    a64_run_t *r = run_get(p, true);
    if (r) r->resolver = fn, r->resolver_ctx = ctx;
}

void lagfx_a64_exec_set_compute_resolver(lagfx_protocol_t *p, lagfx_a64_cmp_resolver_t fn, void *ctx) {
    a64_run_t *r = p ? run_get(p, true) : NULL;
    if (!r) return;
    if (!r->cmp) r->cmp = lagfx_a64_cmp_new(r->vk ? r->vk : get_vk(p));
    lagfx_a64_cmp_set_resolver(r->cmp, fn, ctx);
}

/* test hooks: the kernel cache's parking list (allocation-failure injection), its pending / destroyed pipeline counts, and a flush that honours the same busy rule as the executor. */
void lagfx_a64_exec_cmp_test(lagfx_protocol_t *p, uint32_t fail_retire_allocs, uint32_t *pending, uint64_t *destroyed, bool flush) {
    a64_run_t *r = p ? RUN(p) : NULL;
    if (!r || !r->cmp) { if (pending) *pending = 0; if (destroyed) *destroyed = 0; return; }
    if (fail_retire_allocs != UINT32_MAX) lagfx_a64_cmp_test_fail_retire(r->cmp, fail_retire_allocs);   /* UINT32_MAX = leave as is */
    if (flush) flush_deferred(r);
    lagfx_a64_cmp_test_counts(r->cmp, pending, destroyed);
}

void lagfx_a64_exec_drop_task(lagfx_protocol_t *p, uint32_t task_id) {
    a64_run_t *r = p ? RUN(p) : NULL;
    if (r) {
        r->vk = get_vk(p);
        lagfx_a64_objects_drop_task(r->objs, task_id);
        lagfx_a64_cmp_drop_task(r->cmp, p, task_id);   /* the compute kernels resolved for this task (their pipelines are destroyed at the next flush) */
    }
    lagfx_a64_res_drop_task(p, task_id);   /* mirror objects: freed after the fence of an exec that may use them */
}

void lagfx_a64_exec_free(lagfx_protocol_t *p) {
    if (!p) return;
    lagfx_a64_exec_lock(p);   /* no drain / poll while the exec state is torn down */
    a64_run_t *r = RUN(p);
    p->a64_pipe_wait_mask = 0, p->a64_pipe_force_sync_mask = 0;   /* the builds are cancelled below: nothing waits for them any more */
    if (r) {
        r->vk = get_vk(p);
        pass_end(r);                          /* an exec abandoned half-way (nothing submitted) */
        if (r->lost_seen) lost_summary(r, p, "final, at teardown");
        quar_settle(r, p);                    /* an exec still pending at shutdown on a device that was latched lost meanwhile: record it before the state goes away */
    }
    if (r && r->da) { char b[1024]; lagfx_draw_acct_format(r->da, b, sizeof b); LAGFX_WARN("%s", b); }
    if (r && r->pa) {   /* queued builds are cancelled, a running driver call is waited for (bounded): before anything it uses is destroyed */
        const char *e = getenv("LAGFX_PIPE_JOIN_MS");
        lagfx_pipe_async_t *pa = r->pa; r->pa = NULL;
        { lagfx_pa_stats_t st; lagfx_pipe_async_stats(pa, &st);
          LAGFX_WARN("g7-pipe-async-stats: requested=%llu dedup=%llu ok=%llu fail=%llu consumed=%llu dropped=%llu refused=%llu slow(>=1s)=%llu max_build_ms=%llu lost_builds=%llu skipped_lost=%llu destroy_parked=%llu destroy_retired=%llu deadline_failed=%llu draws_skipped=%llu of_which_deferred_for_rerun=%llu execs_deferred=%llu execs_conflict_deferred=%llu execs_redriven=%llu no_pipeline=%llu",
                     (unsigned long long)st.requested, (unsigned long long)st.dedup_hits, (unsigned long long)st.built_ok, (unsigned long long)st.built_fail, (unsigned long long)st.consumed, (unsigned long long)st.dropped,
                     (unsigned long long)st.refused, (unsigned long long)st.slow_builds, (unsigned long long)(st.max_build_ns / 1000000ull), (unsigned long long)st.lost_builds, (unsigned long long)st.skipped_lost,
                     (unsigned long long)CNT(p).pipe_destroy_parked, (unsigned long long)CNT(p).pipe_destroy_retired, (unsigned long long)CNT(p).pipe_deadline_failed,
                     (unsigned long long)CNT(p).draws_skipped, (unsigned long long)CNT(p).draws_deferred_pend, (unsigned long long)CNT(p).exec_deferred_pipe, (unsigned long long)CNT(p).exec_conflict_deferred, (unsigned long long)CNT(p).exec_redriven_pipe, (unsigned long long)CNT(p).no_pipeline); }
        lagfx_pipe_async_set_vk(pa, NULL);
        lagfx_pipe_async_set_lost_cb(pa, NULL, NULL);   /* r->quar is freed below; a worker that outlives the join must not reach it */
        if (!lagfx_pipe_async_free(pa, e && *e ? (uint32_t)strtoul(e, NULL, 10) : 40000u)) {   /* a driver call cannot be cancelled: the detached worker keeps using the VkDevice, so the device must outlive it */
            if (r->vk) r->vk->leak_device = true;
            r->leak_pipes = true, r->vk = NULL;
        }
    }
    bool gpu_busy = lagfx_a64_res_is_pending(p) && lagfx_a64_res_poll(p, 2000) == LAGFX_A64_PENDING;   /* one bounded wait; what is not done is leaked, never freed under the GPU */
    lagfx_a64_res_destroy(p);                 /* mirror: abandons an open exec, frees every object (needs the Vulkan device alive) */
    if (!r) { lagfx_a64_exec_unlock(p); return; }
    if (gpu_busy || r->leak_pipes) r->vk = NULL;               /* the Vulkan pipelines may still be in use: leak them */
    p->a64_exec = NULL;                       /* res busy state is gone: the table frees its objects at once */
    lagfx_a64_objects_free(r->objs);
    while (r->nzomb) destroy_obj_now(r, r->zomb[--r->nzomb]);   /* the workers were joined above (r->pa is NULL), or r->leak_pipes keeps them */
    free(r->zomb);
    for (uint32_t i = 0; i < r->ndef; i++) {
        if (r->def[i].kind == 2) { if (r->vk && r->dpool) vkFreeDescriptorSets(r->vk->device, r->dpool, 1, &r->def[i].ds); }
        else if (r->def[i].kind) destroy_pipeline_vk(r->vk, r->def[i].pipe);
        else destroy_obj_now(r, r->def[i].obj);
    }
    if (r->vk) {   /* gpu_busy leaves r->vk NULL: with work in flight these are leaked, never destroyed under the GPU */
        if (r->dpool) vkDestroyDescriptorPool(r->vk->device, r->dpool, NULL);
        if (r->defsamp) vkDestroySampler(r->vk->device, r->defsamp, NULL);
        lagfx_a64_tile_free(r->tile);
        lagfx_a64_cmp_free(r->cmp);
    }
    free(r->def);
    if (r->leaked_pipes) {   /* see destroy_obj_now: deliberate, teardown only */
        CNT(p).pipe_objs_leaked += r->leaked_pipes;
        LAGFX_WARN("g7-pipe-leak: %u pipeline object(s) deliberately NOT freed at teardown: a compile worker was still inside the driver after LAGFX_PIPE_JOIN_MS and reads them (freeing = use-after-free). Once per teardown, with the VkDevice; nothing accumulates while the device runs", r->leaked_pipes);
    }
    lagfx_quar_free(r->quar);
    lagfx_draw_acct_free(r->da);
    free(r);
    lagfx_a64_exec_unlock(p);
}

void lagfx_a64_exec_object_counts(const lagfx_protocol_t *p, uint32_t *live, uint64_t *created, uint64_t *destroyed) {
    lagfx_a64_obj_stats_t st;
    a64_run_t *r = p ? RUN(p) : NULL;
    lagfx_a64_objects_stats(r ? r->objs : NULL, &st);
    uint32_t ml; uint64_t mc, md;
    lagfx_a64_res_counts((lagfx_protocol_t *)p, &ml, &mc, &md);
    if (live) *live = st.live + ml;
    if (created) *created = st.created + mc;
    if (destroyed) *destroyed = st.destroyed + md;
}

bool lagfx_a64_exec_task_census(lagfx_protocol_t *p, uint32_t task, lagfx_a64_task_census_t *out) {
    if (!out) return false;
    memset(out, 0, sizeof *out);
    a64_run_t *r = p ? RUN(p) : NULL;
    out->mirror = lagfx_a64_res_task_live(p, task);
    if (!r) return p && p->a64_res != NULL;
    lagfx_a64_objects_task_live(r->objs, task, &out->render, &out->render_empty);
    lagfx_a64_cmp_task_live(r->cmp, task, &out->compute, &out->compute_dead);
    return true;
}

/* Render object table (pipelines / samplers / depth-stencil states) nodes rebuilt because the guest wrote another entry into the slot or the task's root_page_pfn changed (diagnostics only). */
uint64_t lagfx_a64_exec_objects_recreated(const lagfx_protocol_t *p) {
    lagfx_a64_obj_stats_t st; a64_run_t *r = p ? RUN(p) : NULL;
    lagfx_a64_objects_stats(r ? r->objs : NULL, &st);
    return st.recreated;
}

uint32_t lagfx_a64_exec_pipe_inflight(lagfx_protocol_t *p) { a64_run_t *r = p ? RUN(p) : NULL; return r && r->pa ? lagfx_pipe_async_inflight(r->pa) : 0; }

bool lagfx_a64_exec_chan_hold_enabled(void) { const char *e = getenv("LAGFX_PIPE_CHAN_HOLD"); return e && e[0] == '1' && e[1] == 0; }
static bool cw_overlap(const a64_run_t *r, uint32_t a, uint32_t b) {
    if (r->cw[a].task != r->cw[b].task) return false;
    if (r->cw[a].overflow || r->cw[b].overflow) return true;
    for (uint32_t i = 0; i < r->cw[a].n; i++) for (uint32_t k = 0; k < r->cw[b].n; k++) if (r->cw[a].refs[i] == r->cw[b].refs[k]) return true;
    return false;
}
/* True while channel ch's deferred command must still wait: its own build is queued / running, or an OLDER deferred command of another channel shares a resource with it. */
bool lagfx_a64_exec_chan_wait_held(lagfx_protocol_t *p, uint32_t ch) {
    a64_run_t *r = p ? RUN(p) : NULL; ch &= 31u;
    if (!r || !r->cw[ch].live) return false;
    if (r->cw[ch].has_key && r->pa && lagfx_pipe_async_peek(r->pa, r->cw[ch].owner, r->cw[ch].key, r->cw[ch].klen) == LAGFX_PA_PENDING) return true;
    for (uint32_t c = 0; c < 32u; c++)
        if (c != ch && (p->a64_pipe_wait_mask & (1u << c)) && r->cw[c].live && r->cw[c].seq < r->cw[ch].seq && cw_overlap(r, c, ch)) return true;
    return false;
}
void lagfx_a64_exec_chan_wait_clear(lagfx_protocol_t *p, uint32_t ch) { a64_run_t *r = p ? RUN(p) : NULL; if (r) r->cw[ch & 31u].live = false; }
void lagfx_a64_exec_force_sync(lagfx_protocol_t *p, bool on) { a64_run_t *r = p ? RUN(p) : NULL; if (r) r->force_sync = on; }
uint32_t lagfx_a64_exec_deferred_count(const lagfx_protocol_t *p) { a64_run_t *r = p ? RUN(p) : NULL; return r ? r->ndef : 0; }

bool lagfx_a64_exec_readback_texture(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, void *dst, size_t dst_size, uint32_t *width, uint32_t *height) {
    return p && task && lagfx_a64_res_readback(p, task->id, ref, dst, dst_size, width, height);
}
bool lagfx_a64_exec_readback_ds(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint32_t aspect, void *dst, size_t dst_size, uint32_t *width, uint32_t *height) {
    return p && task && lagfx_a64_res_readback_ds(p, task->id, ref, aspect, dst, dst_size, width, height);
}


/* ---- the exec ---- */

static void tag_done(lagfx_protocol_t *p, uint32_t tag) { if (tag < 512u) CNT(p).tag_done[tag]++; else CNT(p).tag_over++; }
static void tag_partial(lagfx_protocol_t *p, uint32_t tag) { if (tag < 512u) CNT(p).tag_partial[tag]++; else CNT(p).tag_over++; }
static void tag_unsup(lagfx_protocol_t *p, uint32_t tag) { if (tag < 512u) CNT(p).tag_unsup[tag]++; else CNT(p).tag_over++; }

/* ONE line per run: which pipeline-compile mode is really in effect (read from the environment the same way the code reads it), so a log answers "was async / chan-hold on" without guessing. */
static void announce_pipe_settings(lagfx_protocol_t *p, a64_run_t *r) {
    r->announced = true;
    const char *w = getenv("LAGFX_PIPE_WORKERS"), *dm = getenv("LAGFX_PIPE_DEFER_MS"), *jm = getenv("LAGFX_PIPE_JOIN_MS");
    const bool async = lagfx_pipe_async_enabled();
    LAGFX_WARN("g7-pipe-mode: pipe_async=%d chan_hold=%d%s workers=%s defer_ms=%s join_ms=%s (compile on the exec thread under the exec lock: %s)", (int)async, (int)(async && lagfx_a64_exec_chan_hold_enabled()),
               !async && lagfx_a64_exec_chan_hold_enabled() ? " (requested, ignored without pipe_async)" : "", async ? (w && *w ? w : "2") : "-", async ? (dm && *dm ? dm : "120000") : "-", async ? (jm && *jm ? jm : "40000") : "-",
               async ? "only when the command cannot be deferred (Info/compute already ran, capture, direct caller, 8 deferrals in a row, deferral bound)" : "EVERY missing pipeline");
    (void)p;
}

bool lagfx_a64_exec_begin(lagfx_protocol_t *p, lagfx_task_entry_t *task, const uint8_t *res, uint32_t nres) {
    if (!p || !lagfx_a64_exec_enabled(p)) return false;
    LAGFX_SUB_GUARD(LAGFX_SUB_SYNC);   /* resource mirror begin (flag uploads, object creation); guest reads inside are charged to gmem, pipeline resolve to desc */
    a64_run_t *r = run_get(p, true);
    if (!r) return false;
    CNT(p).execs++;
    r->vk = get_vk(p);
    if (!r->announced) announce_pipe_settings(p, r);
    r->x = NULL, r->cap = NULL, r->cap_pass = false, r->nan = NULL, r->nan_pass = false;
    r->pass_open = r->rendering = r->wrote_storage = false, r->rt = NULL, r->pipe = NULL, r->pipe_req_ref = 0, r->pipe_set = false, r->pipe_failed = false;
    memset(r->rts, 0, sizeof r->rts), r->nslots = 0;
    r->async_ok = r->defer_exec = r->committed = false;
    r->conflict = r->have_key = false;
    if (!r->vk) { CNT(p).no_vulkan++; return false; }
    quar_settle(r, p);
    r->psus_on = psus_env_on(), r->sx.n = 0, r->sx.dropped = 0;
    if (lagfx_vk_device_lost(r->vk)) { lost_refuse(r, p); return false; }
    flush_deferred(r);   /* an earlier submission may have finished */
    r->task = task;
    memset(r->vb, 0, sizeof r->vb);
    memset(&r->region, 0, sizeof r->region);
    reset_frag_tables(r);
    r->last_ds = VK_NULL_HANDLE, r->bound_vk = VK_NULL_HANDLE;
    r->ngc = 0, r->gc_bytes = 0, r->gc_budget = A64_GATHER_BUDGET, r->gc_cap = A64_GATHER_CACHE;
    { const char *e = getenv("LAGFX_A64_GATHER_BUDGET"); if (e && *e) { char *end; unsigned long long v = strtoull(e, &end, 10); if (!*end && v <= A64_GATHER_BUDGET) r->gc_budget = v; } }   /* test / tuning hook: may only LOWER the budget */
    { const char *e = getenv("LAGFX_A64_GATHER_CACHE"); if (e && *e) { char *end; unsigned long v = strtoul(e, &end, 10); if (!*end && v <= A64_GATHER_CACHE) r->gc_cap = (uint32_t)v; } }   /* same, for the copy count */
    r->exec_draw = 0; memset(&r->xd, 0, sizeof r->xd); r->nqx = 0, r->qx_dropped = 0;
    if (!r->da) r->da = lagfx_draw_acct_new();
    lagfx_draw_acct_attempt_begin(r->da);
    if (!task || (nres && !res)) return false;
    /* ONE exec context + ONE command buffer for Render and Blit segments; the resource-flag rules (0x01 / 0x02 uploads, stale guard) are applied inside */
    if (lagfx_pipe_async_enabled() && p->a64cq && p->a64_drain_depth > 0 && r->defer_streak < 8u && !r->force_sync) {   /* only where the command stays in the ring if it is deferred */
        if (!r->pa) { r->pa = lagfx_pipe_async_new(r->vk->device, 0); if (r->pa) { lagfx_pipe_async_set_vk(r->pa, r->vk); quar_set_dev(r); lagfx_pipe_async_set_lost_cb(r->pa, quar_async_lost, r->quar); } }
        r->async_ok = r->pa != NULL;
    } else if (r->defer_streak >= 8u && lagfx_pipe_async_enabled()) CNT(p).pipe_defer_sync_fallback++;
    r->x = r->async_ok ? lagfx_a64_res_begin_undoable(p, task->id, res, nres) : lagfx_a64_res_begin(p, task->id, res, nres);
    if (!r->x) {
        if (lagfx_a64_res_is_pending(p)) {   /* NOT reachable through the compute drain (it holds exec commands in the ring while one is in flight, see
                                              * channel_compute_dispatcher.c); only a direct caller or a FAULTed GPU gets here: this exec is not executed, so it must not claim success */
            CNT(p).busy_skipped++;
            lagfx_arm64_submit_mark_failed(lagfx_arm64_submit_current(p));
        } else CNT(p).no_vulkan++;
        return false;
    }
    r->cap = lagfx_a64_cap_begin(p, r->x, task->id, 0);   /* NULL unless LAGFX_ARM64_DUMP_DATA=1 (+ dump dir) */
    if (r->cap) r->async_ok = false;                       /* a capture cannot be taken back */
    r->nan = lagfx_a64_nan_begin(p, r->x);                 /* NULL unless LAGFX_ARM64_NAN_ATTR=1 (observation only: its copies are recorded in this exec's command buffer, its hook discards them if the exec is taken back) */
    if (r->async_ok && lagfx_a64_exec_chan_hold_enabled()) {   /* per-channel hold: this exec runs unless it shares a resource with an older deferred command of another channel */
        const uint32_t ch = p->current_chan_id & 31u;
        r->cand_task = task->id, r->cand_n = nres < A64_CW_REFS ? nres : A64_CW_REFS, r->cand_overflow = nres > A64_CW_REFS;
        for (uint32_t i = 0; i < r->cand_n; i++) r->cand_refs[i] = lagfx_le32(res + 8u * i);
        for (uint32_t c = 0; c < 32u && !r->conflict; c++) {
            if (c == ch || !(p->a64_pipe_wait_mask & (1u << c)) || !r->cw[c].live || (r->cw[ch].live && r->cw[c].seq >= r->cw[ch].seq)) continue;
            if (r->cw[c].task != r->cand_task) continue;
            bool hit = r->cw[c].overflow || r->cand_overflow;
            for (uint32_t i = 0; i < r->cand_n && !hit; i++) for (uint32_t k = 0; k < r->cw[c].n && !hit; k++) hit = r->cand_refs[i] == r->cw[c].refs[k];
            if (hit) r->conflict = true;
        }
        if (r->conflict) { r->defer_exec = true; CNT(p).exec_conflict_deferred++; }
    }
    /* the resource list's pipeline / sampler objects (serialized, type 7) are resolved here, as before: the mirror only owns buffers and textures */
    for (uint32_t i = 0; i < nres; i++) {
        uint32_t ref = lagfx_le32(res + 8u * i), e[3];
        if (lagfx_a64_objects_read_entry(p, task, ref, e) && (e[0] & 0xffu) == LAGFX_A64_OBJ_SERIALIZED) (void)lagfx_a64_objects_get(r->objs, p, task, ref, NULL);
    }
    return true;
}

/* ---- pipeline / descriptor support (draw time) ---- */

static void reset_frag_tables(a64_run_t *r) {
    memset(r->fb, 0, sizeof r->fb), memset(r->ftex, 0, sizeof r->ftex), memset(r->fsamp, 0, sizeof r->fsamp), memset(r->fvar, 0, sizeof r->fvar);
    memset(r->vtex, 0, sizeof r->vtex), memset(r->vsamp, 0, sizeof r->vsamp), memset(r->vvar, 0, sizeof r->vvar);
    memset(r->fmiss, 0, sizeof r->fmiss), memset(r->vmiss, 0, sizeof r->vmiss), memset(r->fbmiss, 0, sizeof r->fbmiss), memset(r->vbmiss, 0, sizeof r->vbmiss);   /* TEXWHY_SLOT_UNBOUND = 0 */
    lagfx_a64_tile_reset(r->tile);
}

/* The guest rewrote the serialized payload under an unchanged object entry, or what the payload POINTS AT changed (function ref entry, function payload, library bytes, address space): the
 * pipeline built from the old bytes is stale. The (task, ref) object is replaced (a new generation); the old one and its VkPipelines are released through the existing retire path
 * (obj_destroy_cb: deferred while an exec records / is in flight, parked while a compile runs; never under a recording or still-running command buffer). If the guest's current objects
 * no longer resolve, get_pipe returns NULL and the draw is refused: the old pipeline is NOT used. The dependency stamp is verified at most once per exec per object. */
static a64_pipe_t *pipeline_current(a64_run_t *r, lagfx_protocol_t *p, uint32_t ref) {
    a64_pipe_t *pp = get_pipe(r, p, r->task, ref);
    uint32_t e[3];
    uint64_t h;
    bool replaced = false;
    if (pp && pp->src.blob_hash) {
        uint64_t h0; const uint64_t t0 = lagfx_a64_dep_cost_begin(&h0);
        replaced = lagfx_a64_objects_read_entry(p, r->task, ref, e) && lagfx_a64_payload_hash(p, r->task, e, &h) && h != pp->src.blob_hash;
        lagfx_a64_dep_cost_end(2, t0, h0);
    }
    if (replaced) {
        lagfx_a64_objects_invalidate(r->objs, r->task->id, ref);
        p->diag2.exec.pipe.pipe_replaced++;
        return get_pipe(r, p, r->task, ref);
    }
    if (pp && !pp->dep_ok && pp->dep_pending && pp->dep_exec != CNT(p).execs && render_dep_verify_enabled()) {
        /* Built while the stamp could not be computed (the guest's memory changed between the resolver's reads and the stamp, or something the stamp reads was not readable yet). Nothing proves what
         * the object was built from, so the check cannot simply start from the current bytes. Once per exec the stamp is tried again: while it stays unknowable nothing is replaced (no churn, the payload hash
         * check above still applies); as soon as it can be computed the object is replaced ONCE by one that the resolver builds from the guest's current objects and that is stamped from the same bytes. */
        uint64_t now = 0; const bool known = lagfx_a64_pipeline_dep_stamp_for(1, p, r->task, ref, &now);
        pp->dep_exec = CNT(p).execs;
        if (known) {
            static _Atomic uint32_t lines;
            if (atomic_fetch_add(&lines, 1u) < 8u)
                LAGFX_LOG("g7-gpu-render-pipe-late-stamp: task=%u pipe_ref=%u built(vs=%016llx fs=%016llx blob=%016llx) without a dependency stamp, computable now (dep_now=%016llx): the pipeline object is dropped and re-resolved once (first 8 logged)",
                          r->task->id, ref, (unsigned long long)pp->src.vs_hash, (unsigned long long)pp->src.fs_hash, (unsigned long long)pp->src.blob_hash, (unsigned long long)now);
            p->diag2.exec.pipe.pipe_dep_late_replaced++;
            lagfx_a64_objects_invalidate(r->objs, r->task->id, ref);
            return get_pipe(r, p, r->task, ref);
        }
        return pp;
    }
    if (pp && pp->dep_ok && pp->dep_exec != CNT(p).execs && render_dep_verify_enabled()) {
        uint64_t now = 0; const bool known = lagfx_a64_pipeline_dep_stamp_for(1, p, r->task, ref, &now);
        pp->dep_exec = CNT(p).execs;
        if (known && now == pp->dep) return pp;
        static _Atomic uint32_t lines;
        if (atomic_fetch_add(&lines, 1u) < 8u)
            LAGFX_LOG("g7-gpu-render-pipe-%s: task=%u pipe_ref=%u built(vs=%016llx fs=%016llx blob=%016llx) dep_then=%016llx dep_now=%016llx: the pipeline object is dropped and re-resolved (first 8 logged)",
                      known ? "stale" : "unverifiable", r->task->id, ref, (unsigned long long)pp->src.vs_hash, (unsigned long long)pp->src.fs_hash, (unsigned long long)pp->src.blob_hash, (unsigned long long)pp->dep, (unsigned long long)now);
        if (known) p->diag2.exec.pipe.pipe_dep_replaced++; else p->diag2.exec.pipe.pipe_dep_unverifiable++;
        lagfx_a64_objects_invalidate(r->objs, r->task->id, ref);
        return get_pipe(r, p, r->task, ref);
    }
    return pp;
}

/* Legacy backend: the colour slots that are framebuffer-fetch slots in the CURRENT pass (1x target carrying INPUT_ATTACHMENT usage). Part of the pipeline cache key, because a legacy
 * pipeline is built against a render pass with exactly this input-attachment set. 0 on the dynamic backend (no render pass object). */
static uint32_t run_fetch_mask(const a64_run_t *r) {
    uint32_t m = 0;
    if (lagfx_vk_render_backend(r->vk) != LAGFX_RENDER_LEGACY) return 0;
    for (uint32_t i = 0; i < 4u; i++) if (r->rts[i] && lagfx_a64_res_target_fetch(r->x, r->rts[i])) m |= 1u << i;
    return m;
}

/* TEMPORARY COMPATIBILITY OPTION (not a fix): LAGFX_SKIP_UBER=1 never builds the Uber pair (AIR vertex VfxXgh + fragment A2Xghfc; AIR hashes b3ff20df / a08c83bf) so the draws that use it are
 * skipped through the existing no_pipeline path (counted draws_skipped), exactly as on the Qualcomm driver where its build fails with -13. Default OFF. On Turnip A8xx the pair builds in
 * 17-54 s and the exec using it never signals its fence / the device is lost. Skipped draws leave the pass, fence and write-backs untouched (a draw that is not recorded). Counted in the
 * g7-uber-skip line (draws = draws dropped, pipes = pipeline objects). Read at every call (tests switch it). */
static bool is_uber_pair(const a64_pipe_t *pp) {
    const lagfx_pipeline_diag_t *dg = pp->src.desc.diag;
    if (dg && dg->vs_fn && dg->fs_fn && !strcmp(dg->vs_fn, "VfxXgh") && !strcmp(dg->fs_fn, "A2Xghfc")) return true;
    return pp->src.desc.air_vs_hash32 == 0xb3ff20dfu && pp->src.desc.air_fs_hash32 == 0xa08c83bfu;
}
static bool skip_uber_on(void) { const char *e = getenv("LAGFX_SKIP_UBER"); return e && e[0] == '1' && !e[1]; }

/* pl == VK_NULL_HANDLE records a failed build (looked up like a hit, returns NULL). */
enum { PF_NONE = 0, PF_UBER_SKIP, PF_QUARANTINE, PF_DEVICE_LOST, PF_SHAPE, PF_DEADLINE };   /* a_run_t.pf_refuse: only PF_NONE (a real vkCreateGraphicsPipelines failure) may be answered with a specialized module */
uint32_t lagfx_a64_test_pipe_cache_cap;   /* unit-test hook: a smaller VkPipeline cache per pipeline object (0 = A64_PIPE_CACHE) */
static void cache_put(a64_pipe_t *pp, const VkFormat fmts[4], const VkFormat dfm[2], uint32_t topo, VkPipeline pl, a64_run_t *r) {
    const uint32_t cap = lagfx_a64_test_pipe_cache_cap && lagfx_a64_test_pipe_cache_cap < A64_PIPE_CACHE ? lagfx_a64_test_pipe_cache_cap : A64_PIPE_CACHE;
    if (pp->ncache >= cap) {   /* full: drop the oldest BUILT pipeline; a cached build failure (pl == 0) is kept (dropping it makes the next draw rebuild and fail again, which is the expensive case) unless every entry is one */
        uint32_t v = 0; for (uint32_t i = 0; i < pp->ncache; i++) if (pp->cache[i].pl) { v = i; break; }
        defer(r, 1, NULL, pp->cache[v].pl); memmove(&pp->cache[v], &pp->cache[v + 1u], (pp->ncache - 1u - v) * sizeof pp->cache[0]); pp->ncache--; }
    pp->cache[pp->ncache].pl = pl, memcpy(pp->cache[pp->ncache].fmt, fmts, 4 * sizeof(VkFormat)), memcpy(pp->cache[pp->ncache].dfmt, dfm, 2 * sizeof(VkFormat)), pp->cache[pp->ncache].topo = (uint16_t)topo, pp->cache[pp->ncache].samples = (uint8_t)(r->ms.samples > 1u ? r->ms.samples : 1u), pp->cache[pp->ncache].fmask = (uint8_t)run_fetch_mask(r), pp->cache[pp->ncache].lkey = pp->src.layout_key, pp->cache[pp->ncache].qd = 0, pp->cache[pp->ncache].why = r->pf_refuse;
    pp->ncache++;
}

/* Blending needs the attachment format's COLOR_ATTACHMENT_BLEND feature (VUID-vkCmdDraw-blendEnable-04727: blendEnable must be VK_FALSE otherwise). The decoded / default
 * blend state is switched OFF for a slot whose format cannot blend and the pipeline is built with that: counted (fmt.blend_off_format, one per slot per built pipeline), never
 * built as an invalid draw. Without independentBlend every attachment must share one state (VUID 00605), so ONE unblendable attachment switches blending off for all. */
static void blend_for_formats(a64_run_t *r, lagfx_protocol_t *p, lagfx_pipeline_desc_t *d, const VkFormat fmts[4], uint32_t nslots) {
    lagfx_fmtcap_backend_t be_store;
    const lagfx_fmtcap_backend_t *be = lagfx_fmtcap_active(r->vk->phys_device, &be_store);
    struct { bool en; uint32_t sr, dr, orr, sa, da, oa; } eff[4];
    const uint32_t n = nslots ? (nslots > 4u ? 4u : nslots) : 1u;
    const bool s0_default = !d->blend_set;   /* blend_set == 0: the builder's fixed premultiplied source-over, enabled */
    for (uint32_t i = 0; i < n; i++) {
        bool own = i >= 1u && d->slot_blend[i].set && d->independent_blend;
        if (own) eff[i].en = d->slot_blend[i].enable, eff[i].sr = d->slot_blend[i].src_rgb, eff[i].dr = d->slot_blend[i].dst_rgb, eff[i].orr = d->slot_blend[i].op_rgb,
                 eff[i].sa = d->slot_blend[i].src_a, eff[i].da = d->slot_blend[i].dst_a, eff[i].oa = d->slot_blend[i].op_a;
        else if (s0_default) eff[i].en = true, eff[i].sr = VK_BLEND_FACTOR_ONE, eff[i].dr = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, eff[i].orr = VK_BLEND_OP_ADD, eff[i].sa = VK_BLEND_FACTOR_ONE,
                 eff[i].da = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, eff[i].oa = VK_BLEND_OP_ADD;
        else eff[i].en = d->blend_enable != 0, eff[i].sr = d->blend_src_rgb, eff[i].dr = d->blend_dst_rgb, eff[i].orr = d->blend_op_rgb, eff[i].sa = d->blend_src_a, eff[i].da = d->blend_dst_a, eff[i].oa = d->blend_op_a;
    }
    bool ok[4], bad = false, any_bad_blend = false;
    for (uint32_t i = 0; i < n; i++) {
        VkFormat f = (nslots <= 1u) ? (d->no_color ? VK_FORMAT_UNDEFINED : d->color_format) : fmts[i];
        ok[i] = f == VK_FORMAT_UNDEFINED || lagfx_fmtcap_blend_ok(be, f);
        if (!ok[i]) { bad = true; if (eff[i].en) any_bad_blend = true; }
    }
    if (!bad || !any_bad_blend) return;
    if (n <= 1u || !d->independent_blend) {   /* one shared state (or one attachment): off */
        for (uint32_t i = 0; i < n; i++) if (!ok[i] && eff[i].en) p->diag2.exec.fmt.blend_off_format++;
        d->blend_set = 1, d->blend_enable = 0, d->blend_src_rgb = d->blend_src_a = VK_BLEND_FACTOR_ONE, d->blend_dst_rgb = d->blend_dst_a = VK_BLEND_FACTOR_ZERO, d->blend_op_rgb = d->blend_op_a = VK_BLEND_OP_ADD;
        if (s0_default) d->color_write_mask = 0xfu;   /* the fixed state wrote every channel; a decoded mask (0 = write nothing) stays as it is */
        for (uint32_t i = 1; i < 4u; i++) d->slot_blend[i].set = 0;
        return;
    }
    /* independent blend: slot 0 through the descriptor's fixed fields, the others through slot_blend[] (materialised for every attachment so a slot that copied attachment 0 keeps its own state) */
    for (uint32_t i = 0; i < n; i++) {
        const bool en = eff[i].en && ok[i];
        if (eff[i].en && !ok[i]) p->diag2.exec.fmt.blend_off_format++;
        if (i == 0u) {
            if (s0_default) d->color_write_mask = 0xfu;
            d->blend_set = 1, d->blend_enable = en, d->blend_src_rgb = eff[0].sr, d->blend_dst_rgb = eff[0].dr, d->blend_op_rgb = eff[0].orr, d->blend_src_a = eff[0].sa, d->blend_dst_a = eff[0].da, d->blend_op_a = eff[0].oa;
        } else {
            d->slot_blend[i].set = 1, d->slot_blend[i].enable = en, d->slot_blend[i].src_rgb = eff[i].sr, d->slot_blend[i].dst_rgb = eff[i].dr, d->slot_blend[i].op_rgb = eff[i].orr,
            d->slot_blend[i].src_a = eff[i].sa, d->slot_blend[i].dst_a = eff[i].da, d->slot_blend[i].op_a = eff[i].oa;
        }
    }
}

/* The VkPipeline for (pass colour format, topology): built lazily, cached on the pipeline object (which is per generation). */
static VkPipeline pipeline_for(a64_run_t *r, lagfx_protocol_t *p, a64_pipe_t *pp, const VkFormat fmts[4], uint32_t nslots, uint32_t topo, bool *pending) {
    const VkFormat dfm[2] = { r->ds_dfmt, r->ds_sfmt };
    r->pf_refuse = PF_NONE;
    if (skip_uber_on() && is_uber_pair(pp)) {
        r->pf_refuse = PF_UBER_SKIP;
        CNT(p).uber_skip_draws++;
        if (!pp->uber_skipped) { pp->uber_skipped = 1; CNT(p).uber_skip_pipes++; LAGFX_WARN("g7-uber-skip: LAGFX_SKIP_UBER=1 (TEMPORARY compatibility option, not a fix): pipe_ref=%u (Uber pair VfxXgh/A2Xghfc) is not built; its draws are skipped", pp->ref); }
        return VK_NULL_HANDLE;
    }
    if (lagfx_specfs_test_fail_original && !A64_KEY_VARIANT(topo)) return VK_NULL_HANDLE;   /* unit-test hook: the original build is unavailable */
    const uint32_t key = topo; topo &= 15u;   /* bits 4..6 of the key: 1 + index of the unnormalized-sampler shader variant of the pipeline (0 = the shaders as resolved) */
    for (uint32_t i = 0; i < pp->ncache; i++)
        if (!memcmp(pp->cache[i].fmt, fmts, 4 * sizeof(VkFormat)) && !memcmp(pp->cache[i].dfmt, dfm, sizeof dfm) && pp->cache[i].topo == key && pp->cache[i].samples == (r->ms.samples > 1u ? r->ms.samples : 1u) && pp->cache[i].fmask == run_fetch_mask(r) && pp->cache[i].lkey == pp->src.layout_key) { pp->q_cur = pp->cache[i].qd; r->pf_refuse = pp->cache[i].why; return pp->cache[i].pl; }
    pp->q_cur = 0;
    /* The identity of this VkPipeline variant inside the object: the cache key above (also the async table's key). */
    struct { uint32_t ref; VkFormat fmts[4], dfm[2]; uint32_t key, samples, fmask; uint64_t lkey; } k;
    memset(&k, 0, sizeof k);
    k.ref = pp->ref, memcpy(k.fmts, fmts, sizeof k.fmts), memcpy(k.dfm, dfm, sizeof k.dfm), k.key = key, k.samples = r->ms.samples > 1u ? r->ms.samples : 1u, k.fmask = run_fetch_mask(r), k.lkey = pp->src.layout_key;
    const lagfx_quar_mode_t qmode = r->quar ? lagfx_quar_env_mode() : LAGFX_QUAR_OFF;   /* learned quarantine (LAGFX_QUARANTINE_FILE; OFF = nothing below runs) */
    const uint64_t qkh = qmode ? lagfx_pipeline_spv_hash(&k, sizeof k) : 0;
    if (qmode) { CNT(p).quar_mode = (uint64_t)qmode; if (quar_skip_known(p, pp, qmode, qkh)) { r->pf_refuse = PF_QUARANTINE; return VK_NULL_HANDLE; } }   /* the same no_pipeline path as the Uber skip above */
    lagfx_pipeline_desc_t d = pp->src.desc;
    d.log_ref = pp->ref, d.log_gen = pp->h.gen;   /* log identity only */
    if (A64_KEY_VARIANT(key)) {
        const uint32_t vi = A64_KEY_VARIANT(key) - 1u;
        if (vi < pp->nfv) {
            if (pp->fv[vi].vm) d.vertex_shader = pp->fv[vi].vm, d.vertex_built_differs = 1u;
            if (pp->fv[vi].fm) {
                d.fragment_shader = pp->fv[vi].fm, d.fragment_built_differs = 1u;   /* log attribution only: g7-pipe-spvfeat must not describe the ORIGINAL SPIR-V as the built module */
                if (pp->fv[vi].spec == A64_SPEC_RT) d.fragment_built_id = pp->fv[vi].rid;
                else if (pp->fv[vi].spec) { const lagfx_specfs_t *bse = lagfx_specfs_entry(pp->fv[vi].spec); if (bse) d.fragment_built_spv = bse->spv, d.fragment_built_bytes = bse->spv_bytes, d.fragment_built_id = lagfx_pipeline_spv_hash(bse->spv, bse->spv_bytes); }
            }
            if (pp->fv[vi].ms) d.sample_shading = 1u, d.min_sample_shading_permille = 1000u;   /* the fetch reads SampleId: one invocation per sample */
        }
    }
    if (key & A64_KEY_IBR) {   /* the vertex module that reads the push constants, its SPIR-V (the build fallbacks rewrite from it) and the layout with the push range; the caller checked that the variant exists */
        d.vertex_shader = pp->ibr.vm, d.vertex_spv = pp->ibr.spv, d.vertex_spv_bytes = pp->ibr.words * 4u, d.layout = pp->ibr.pl;
    }
    d.color_format = fmts[0] != VK_FORMAT_UNDEFINED ? fmts[0] : VK_FORMAT_B8G8R8A8_UNORM;
    if (nslots == 1u && fmts[0] == VK_FORMAT_UNDEFINED) d.no_color = 1;   /* a depth/stencil-only pass: the one colour slot is unused */
    if (vk_core13(r->vk)) {   /* cull / front face / depth bias and the depth / stencil state are encoder state, set dynamically before each draw (see apply_encoder_state) */
        d.dyn_state = 1, d.ds_depth_format = dfm[0], d.ds_stencil_format = dfm[1];
        d.dyn_raster = (uint8_t)((r->vk->have_raster_poly_dyn ? 1u : 0u) | (r->vk->have_raster_clamp_dyn ? 2u : 0u));   /* opt-in LAGFX_RASTER_EXT=1 and the device has it: tags 124 / 109 are applied */
    }
    if (nslots > 1u) {   /* several colour attachments (or a gap before the first): one format per slot, write mask per slot from the descriptor */
        d.n_color = (uint8_t)nslots;
        d.independent_blend = r->vk->have_independent_blend;
        for (uint32_t i = 0; i < 4u; i++) d.color_formats[i] = (uint32_t)fmts[i];
        if (!r->vk->have_independent_blend) {   /* the device cannot give attachments different blend/mask: say so instead of silently forcing attachment 0's state */
            bool diff = false;
            for (uint32_t i = 1; i < nslots && i < 4u; i++) {
                if (fmts[i] == VK_FORMAT_UNDEFINED) continue;
                if (d.masks_valid && d.color_write_masks[i] != d.color_write_masks[0]) diff = true;
                if (d.slot_blend[i].set && (d.slot_blend[i].enable != d.blend_enable || (d.slot_blend[i].enable && (d.slot_blend[i].src_rgb != d.blend_src_rgb || d.slot_blend[i].dst_rgb != d.blend_dst_rgb || d.slot_blend[i].op_rgb != d.blend_op_rgb || d.slot_blend[i].src_a != d.blend_src_a || d.slot_blend[i].dst_a != d.blend_dst_a || d.slot_blend[i].op_a != d.blend_op_a)))) diff = true;
            }
            if (diff) p->diag2.exec.run.blend_indep_mismatch++;
        }
    }
    blend_for_formats(r, p, &d, fmts, nslots);
    {   /* the FINAL state this pipeline is built with, after the device constraints of blend_for_formats (bounded: the first 96 pipelines of the process). MAPPED (descriptor level) is not the same as effective. */
        static _Atomic uint32_t eff_logged;
        if (atomic_fetch_add(&eff_logged, 1u) < 96u) {
            char sl[320]; size_t o = 0; sl[0] = 0;
            const uint32_t ne = nslots > 1u ? (nslots > 4u ? 4u : nslots) : 1u;
            for (uint32_t i = 0; i < ne && o + 64u < sizeof sl; i++) {
                const bool own = i >= 1u && d.slot_blend[i].set && d.independent_blend;
                const bool en = i == 0u ? (d.blend_set ? d.blend_enable != 0 : true) : (own ? d.slot_blend[i].enable != 0 : (d.blend_set ? d.blend_enable != 0 : true));
                o += (size_t)snprintf(sl + o, sizeof sl - o, " s%u{fmt=%d blend=%d %s mask=0x%x}", i, (int)(ne > 1u ? fmts[i] : d.color_format), en, own ? "own" : (i ? "copy0" : "att0"), (unsigned)(d.masks_valid ? d.color_write_masks[i] : (i == 0u ? (d.blend_set ? d.color_write_mask : 0xfu) : 0xfu)));
            }
            LAGFX_WARN("g7-pipe-desc-mid: (descriptor after blend_for_formats, BEFORE ROAA/samples/independentBlend copy/unwritten-output mask: see g7-pipe-final for what Vulkan got) pipe_ref=%u n=%u indep=%u masks_valid=%u blend_set=%u%s", pp->ref, (unsigned)ne, (unsigned)d.independent_blend, (unsigned)d.masks_valid, (unsigned)d.blend_set, sl);
        }
    }
    if (lagfx_vk_raster_order(r->vk)) for (uint32_t i = 0; i < pp->src.n_bind; i++) if (pp->src.bind[i].kind == LAGFX_A64_BIND_INPUT) d.raster_order_access = 1;
    d.topology_plus1 = (uint8_t)(topo + 1u);
    d.raster_samples = (uint8_t)(r->ms.samples > 1u ? r->ms.samples : 1u);   /* must equal the attachments' count; the pipeline descriptor's own count field is not decoded [N]: taken from the pass (Metal requires them equal) */
    if (lagfx_msaa_inject) {   /* UNWIRED test / injection hook (msaa_host.h): the pipeline descriptor's alpha-to-coverage and sample-shading bits are not decoded [N] */
        d.alpha_to_coverage = lagfx_msaa_inject->alpha_to_coverage ? 1u : 0u;
        if (lagfx_msaa_inject->sample_shading) {
            if (!r->vk->have_sample_rate_shading) {   /* exact: refused and cached as a failed build, never built without per-sample shading */
                p->diag2.exec.msaa.sample_shading_refused++;
                r->pf_refuse = PF_SHAPE;
                cache_put(pp, fmts, dfm, key, VK_NULL_HANDLE, r);
                return VK_NULL_HANDLE;
            }
            d.sample_shading = 1u, d.min_sample_shading_permille = lagfx_msaa_inject->min_sample_shading_permille;
        }
    }
    if (lagfx_vk_device_lost(r->vk)) {   /* the device is latched lost: a new compile can only cost another 20-34 s (Turnip) and its pipeline could never run. Not cached (nothing was learnt about this pipeline); the exec ends FAILED at submit */
        CNT(p).pipe_lost_skipped++;
        r->pf_refuse = PF_DEVICE_LOST;
        return VK_NULL_HANDLE;
    }
    if (lagfx_vk_render_backend(r->vk) == LAGFX_RENDER_LEGACY) {   /* a VkRenderPass device: the pipeline is built against the pass render_begin will start (render_encoder.c begin_legacy), or not at all */
        lagfx_render_desc_t rd; VkRenderPass lrp = VK_NULL_HANDLE; lagfx_legacy_refuse_t why = LAGFX_LR_NONE;
        if (lagfx_pipeline_render_desc_why(&d, &rd, &why)) { rd.fetch_mask = lagfx_legacy_fetch_mask(&rd) & run_fetch_mask(r);
            { uint32_t need = 0; for (uint32_t bi = 0; bi < pp->src.n_bind; bi++) if (pp->src.bind[bi].kind == LAGFX_A64_BIND_INPUT && pp->src.bind[bi].metal_index >= 0 && pp->src.bind[bi].metal_index < 4) need |= 1u << pp->src.bind[bi].metal_index;
              if (need & ~rd.fetch_mask) {   /* the shader reads an input attachment of a slot that is not a fetch slot of this pass (no INPUT_ATTACHMENT usage / MSAA): the pipeline would be invalid against that render pass (VUID-VkGraphicsPipelineCreateInfo-renderPass-06038) */
                  p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[1]++; r->pf_refuse = PF_SHAPE; cache_put(pp, fmts, dfm, key, VK_NULL_HANDLE, r); return VK_NULL_HANDLE; } } lrp = lagfx_vk_render_pass_compat(r->vk, &rd); if (lrp == VK_NULL_HANDLE) why = LAGFX_LR_PASS; }
        if (lrp == VK_NULL_HANDLE) { p->diag2.exec.pipe.legacy_shape_refused++, p->diag2.exec.pipe.legacy_pipe_why[why]++; r->pf_refuse = PF_SHAPE; cache_put(pp, fmts, dfm, key, VK_NULL_HANDLE, r); return VK_NULL_HANDLE; }
        d.render_pass = (uint64_t)(uintptr_t)lrp;
    }
    uint64_t qd = 0;
    if (qmode) {   /* d is final: its hash + the SPIR-V pair is the pipeline's identity. ident_extra carries what d only holds as handles (binding-table key, which rewritten shader variant) */
        struct { uint64_t lkey; uint32_t has_var, vmask, fmask, swmask, ms; } ix;
        memset(&ix, 0, sizeof ix);
        ix.lkey = pp->src.layout_key;
        if (A64_KEY_VARIANT(key) && A64_KEY_VARIANT(key) - 1u < pp->nfv) { const uint32_t vi = A64_KEY_VARIANT(key) - 1u; ix.has_var = 1u, ix.vmask = pp->fv[vi].vmask, ix.fmask = pp->fv[vi].fmask, ix.swmask = pp->fv[vi].swmask, ix.ms = pp->fv[vi].ms; }
        d.ident_extra = lagfx_pipeline_spv_hash(&ix, sizeof ix);
        if (A64_KEY_VARIANT(key) && A64_KEY_VARIANT(key) - 1u < pp->nfv && pp->fv[A64_KEY_VARIANT(key) - 1u].spec) {   /* a pre-built specialized module: its identity is its table entry and its SPIR-V content, not the (all-zero) unnormalized-sampler masks; ident_extra of every other variant is unchanged */
            const bool rt = pp->fv[A64_KEY_VARIANT(key) - 1u].spec == A64_SPEC_RT;   /* runtime-specialized: its identity is the hash of its SPIR-V (rid) */
            const lagfx_specfs_t *se = rt ? NULL : lagfx_specfs_entry(pp->fv[A64_KEY_VARIANT(key) - 1u].spec);
            struct { uint64_t base, spv; uint32_t spec, bytes; } sx2 = { d.ident_extra, rt ? pp->fv[A64_KEY_VARIANT(key) - 1u].rid : se ? lagfx_pipeline_spv_hash(se->spv, se->spv_bytes) : 0, pp->fv[A64_KEY_VARIANT(key) - 1u].spec, se ? (uint32_t)se->spv_bytes : 0 };
            d.ident_extra = lagfx_pipeline_spv_hash(&sx2, sizeof sx2);
        }
        if (key & A64_KEY_IBR) {   /* identity of the rewritten vertex module + the push-constant layout: another pipeline than the same pair without it (the line above is untouched for every other key) */
            struct { uint64_t base, spv; uint32_t tag, bytes; } ibx = { d.ident_extra, pp->ibr.hash, 0x49425231u /* IBR1 */, (uint32_t)(pp->ibr.words * 4u) };
            d.ident_extra = lagfx_pipeline_spv_hash(&ibx, sizeof ibx);
        }
        if (quar_skip(r, p, pp, &d, qmode, qkh, &qd)) { r->pf_refuse = PF_QUARANTINE; return VK_NULL_HANDLE; }
    }
    VkPipeline pl = VK_NULL_HANDLE;
    const uint64_t hold_t0 = lagfx_hold_now_ns();
    uint32_t pvar = 0;
    bool built = false; bool have_result = false; uint64_t async_ns = 0;
    bool orphan_running = false, res_lost = false; int32_t fail_vr = 0;
    if (r->force_sync && r->pa) {   /* the deferral bound (LAGFX_PIPE_DEFER_MS) ran out. A result that is ready is used; otherwise NO synchronous build is started: a compile that has not returned in that time would only stall the exec lock again (and could never be bounded).
                                     * The command FAILS at once (counted as a failed pipeline build, never as a normal completion), the worker's late result is destroyed by the worker, and the failure is cached so the same pipeline is not asked for again */
        lagfx_pa_info_t info = { 0, 0 };
        bool deadline = false;
        switch (lagfx_pipe_async_take_finished(r->pa, pp, &k, sizeof k, &pl, &info)) {
        case LAGFX_PA_READY: built = true, have_result = true, pvar = info.variant, async_ns = info.build_ns; p->diag2.exec.run.pipe_async_ok++; break;
        case LAGFX_PA_FAILED: built = false, have_result = true, pvar = 0, async_ns = info.build_ns, res_lost |= info.device_lost, fail_vr = info.vr; p->diag2.exec.run.pipe_async_fail++; break;
        case LAGFX_PA_PENDING: orphan_running = true; deadline = true; break;
        case LAGFX_PA_REFUSED: deadline = true; break;
        }
        if (deadline) {
            if (orphan_running) lagfx_pipe_async_abandon(r->pa, pp, &k, sizeof k);
            CNT(p).pipe_deadline_failed++;
            p->diag2.exec.pipe.pipe_build_failed++;
            LAGFX_ERR("g7-pipe-deadline: pipeline_ref=%u has no finished build after the deferral bound: the command FAILS (no synchronous compile, nothing blocks); the failure is cached for this pipeline", pp->ref);
            r->pf_refuse = PF_DEADLINE;
            cache_put(pp, fmts, dfm, key, VK_NULL_HANDLE, r);
            return VK_NULL_HANDLE;
        }
    }
    if (r->conflict) { if (pending) *pending = true; return VK_NULL_HANDLE; }   /* this exec is thrown away behind an older deferred command: no build is started for it */
    if (r->async_ok && !r->committed && r->pa) {   /* the build runs on a worker: ask, and either take the result or defer this exec (see lagfx_a64_exec_end) */
        lagfx_pa_info_t info = { 0, 0 };
        switch (lagfx_pipe_async_request(r->pa, pp, &k, sizeof k, &d, &pl, &info)) {
        case LAGFX_PA_PENDING:
            r->defer_exec = true;
            if (!r->have_key) r->have_key = true, r->key_owner = pp, r->key_len = sizeof k, memcpy(r->key_buf, &k, sizeof k);   /* the first build this command waits for */
            if (pending) *pending = true;
            return VK_NULL_HANDLE;   /* not cached, not a failure */
        case LAGFX_PA_READY: built = true, have_result = true, pvar = info.variant, async_ns = info.build_ns; p->diag2.exec.run.pipe_async_ok++; break;
        case LAGFX_PA_FAILED: built = false, have_result = true, pvar = 0, async_ns = info.build_ns, res_lost |= info.device_lost, fail_vr = info.vr; p->diag2.exec.run.pipe_async_fail++; break;
        case LAGFX_PA_REFUSED: break;
        }
    }
    if (!have_result) {
        built = (lagfx_pipe_test_sync_builder ? lagfx_pipe_test_sync_builder : lagfx_pipeline_build_fallback)(r->vk->device, &d, &pl, &pvar) == LAGFX_OK;   /* the original, else the value-preserving variants (pipeline_build.h); the hook is a test seam */
        if (!built) fail_vr = lagfx_pipe_build_vr();
        if (!built && fail_vr == VK_ERROR_DEVICE_LOST) {
            res_lost = true;
            if (qd) { const struct a64_qkey qk = { pp->q_vs, pp->q_fs, qd, pp->ref }; quar_record_set(r, p, &qk, 1, 1, "compile"); }   /* synchronous compile; an async one is recorded by its worker (quar_async_lost) */
        }
        lagfx_pipe_async_test_vr = 0;
    }
    if (res_lost && !lagfx_vk_device_lost(r->vk)) {   /* the driver itself reported the loss, during (or right after) the compile: latch it HERE, before the next draw / exec starts another compile on a dead device */
        LAGFX_ERR("g7-gpu-lost: the driver reported VK_ERROR_DEVICE_LOST while compiling pipeline_ref=%u (async=%d): no GPU work is submitted from now on, pipeline builds are skipped, guest commands that need the GPU complete as failed, the guest keeps running without it", pp->ref, (int)have_result);
        lagfx_vk_mark_device_lost(r->vk);
    } else if (res_lost) lagfx_vk_mark_device_lost(r->vk);
    if (orphan_running) lagfx_pipe_async_abandon(r->pa, pp, &k, sizeof k);   /* the worker's late result is destroyed by the worker: one pipeline in the cache, none dangling in the table */
    const uint64_t build_ns = have_result ? async_ns : lagfx_hold_now_ns() - hold_t0;
    if (built && pvar) p->diag2.exec.pipe.pipe_fallback_built++;
    lagfx_hold_note(built ? LAGFX_HOLD_PIPE_BUILD : LAGFX_HOLD_PIPE_FAIL, hold_t0, 0);
    if (built) {   /* one line per pipeline the library builds: its vertex-input shape, to be read next to a "using dummy_vb placeholder" draw (a 256-byte stand-in buffer is only harmless when the pipeline reads nothing from it) */
        bool fbf = false; for (uint32_t bi = 0; bi < pp->src.n_bind; bi++) fbf |= pp->src.bind[bi].kind == LAGFX_A64_BIND_INPUT;
        {   /* observation only: the stride of the Vulkan binding(s) the build used, next to the descriptor's decoded stride (vtx_stride above is the descriptor value, not the binding's; a mismatch is the stroke defect of S26 13:19) */
            VkVertexInputBindingDescription vb_[LAGFX_VTX_MAX_BINDINGS]; VkVertexInputAttributeDescription va_[8]; uint32_t nb_ = 0u, na_ = 0u, bad_ = 0u; int why_ = 0;
            if (pp->src.desc.n_vtx_inputs > 0u && lagfx_pipeline_vertex_input_mb(&pp->src.desc, vb_, &nb_, va_, &na_, &bad_, &why_) && nb_ > 0u)
                LAGFX_WARN("g7-pipe-vbind: pipe_ref=%u nbind=%u b0_stride=%u desc_stride=%u%s", pp->ref, nb_, (unsigned)vb_[0].stride, (unsigned)pp->src.desc.vtx_stride,
                           (pp->src.desc.vtx_stride && nb_ == 1u && vb_[0].stride != pp->src.desc.vtx_stride) ? " MISMATCH(binding stride differs from the descriptor's decoded stride)" : "");
        }
        LAGFX_WARN("g7-pipe-built: pipe_ref=%u vtx_inputs=%u pso_attrs=%u vtx_stride=%u vertex_reads_buffer=%d framebuffer_fetch=%d n_bind=%u build_ms=%llu async=%d variant=%u n_color=%u formats=%u,%u,%u,%u masks=%x,%x,%x,%x raster_order=%d", pp->ref, (unsigned)pp->src.desc.n_vtx_inputs, (unsigned)pp->src.desc.n_pso_attrs, (unsigned)pp->src.desc.vtx_stride,
                   (int)(pp->src.desc.n_vtx_inputs > 0u), (int)fbf, pp->src.n_bind, (unsigned long long)(build_ns / 1000000ull), (int)have_result,
                   pvar, (unsigned)pp->src.desc.n_color, (unsigned)pp->src.desc.color_formats[0], (unsigned)pp->src.desc.color_formats[1], (unsigned)pp->src.desc.color_formats[2], (unsigned)pp->src.desc.color_formats[3],
                   (unsigned)(pp->src.desc.masks_valid ? pp->src.desc.color_write_masks[0] : 0xfu), (unsigned)(pp->src.desc.masks_valid ? pp->src.desc.color_write_masks[1] : 0xfu),
                   (unsigned)(pp->src.desc.masks_valid ? pp->src.desc.color_write_masks[2] : 0xfu), (unsigned)(pp->src.desc.masks_valid ? pp->src.desc.color_write_masks[3] : 0xfu), (int)pp->src.desc.raster_order_access);
        /* colour-path census (a separate line, the first 512 pipelines): the vertex attribute formats the PSO declared as fmt@offset (9 = UChar4Normalized, built as B8G8R8A8 unless LAGFX_VERTEX_FMT9=rgba), and the decoded
         * blend / write mask of attachment 0 (Vulkan enum values). Tells whether any ARM64 pipeline uses format 9 at all, and which ones blend. */
        static _Atomic uint32_t n_pc; const uint32_t q = atomic_fetch_add_explicit(&n_pc, 1u, memory_order_relaxed);
        if (q < 512u) {
            const lagfx_pipeline_desc_t *cd = &pp->src.desc; char af[96]; size_t ao = 0; int has9 = 0; af[0] = 0;
            for (uint32_t i = 0; i < cd->n_pso_attrs && i < 8u && ao + 12u < sizeof af; i++) { has9 |= cd->pso_attr_fmt[i] == 9u || cd->pso_attr_fmt[i] == 42u; ao += (size_t)snprintf(af + ao, sizeof af - ao, "%s%u@%u", i ? "," : "", (unsigned)cd->pso_attr_fmt[i], (unsigned)cd->pso_attr_off[i]); }
            LAGFX_WARN("g7-pipe-color: pipe_ref=%u attr_fmts=[%s] fmt9_or_42=%d blend_set=%d blend=%d rgb=%d/%d/%d a=%d/%d/%d mask0=%x", pp->ref, af, has9, (int)cd->blend_set, (int)cd->blend_enable,
                       (int)cd->blend_src_rgb, (int)cd->blend_dst_rgb, (int)cd->blend_op_rgb, (int)cd->blend_src_a, (int)cd->blend_dst_a, (int)cd->blend_op_a, (unsigned)(cd->masks_valid ? cd->color_write_masks[0] : 0xfu));
        }
    }
    {   /* a driver compile of seconds (seen: 26 s on Adreno 840 / 34 s on Adreno 730, each right before an exec whose fence never signalled): say WHICH pipeline it was */
        const uint64_t dt_ms = build_ns / 1000000ull;
        if (dt_ms >= 1000ull) {
            bool fb = false; for (uint32_t bi = 0; bi < pp->src.n_bind; bi++) fb |= pp->src.bind[bi].kind == LAGFX_A64_BIND_INPUT;
            LAGFX_WARN("g7-pipe-slow: build took %llu ms (built=%d variant=%u) pipe_ref=%u framebuffer_fetch=%d n_bind=%u color_slots=%u vs_spirv=%zu fs_spirv=%zu async=%d%s", (unsigned long long)dt_ms, (int)built, pvar, pp->ref,
                       (int)fb, pp->src.n_bind, (unsigned)r->nslots, (size_t)d.vertex_spv_bytes, (size_t)d.fragment_spv_bytes, (int)have_result,
                       (!have_result && d.fragment_spv_bytes >= (131072u)) ? " BIG_SYNC (a stage >= 128 KiB was compiled synchronously under the exec lock: see LAGFX_PIPE_ASYNC)" : "");
        }
    }
    if (!built) {
        p->diag2.exec.pipe.pipe_build_failed++;
        if (!lagfx_pdesc_step_supported(&d)) CNT(p).vtx_step_unsupported_pipes++;   /* the layout's step function / rate has no Vulkan form here: the build was refused for it (explicit, never read per vertex) */
        lagfx_a64_dump_spirv(p, d.vertex_spv, d.vertex_spv_bytes, d.fragment_spv, d.fragment_spv_bytes);   /* LAGFX_ARM64_DUMP=1 + dir: the failing modules, for offline spirv-val */
        if ((fail_vr == VK_ERROR_OUT_OF_HOST_MEMORY || fail_vr == VK_ERROR_OUT_OF_DEVICE_MEMORY) && !lagfx_vk_device_lost(r->vk)) {   /* a resource shortage is not a verdict on the pipeline: retry (bounded) */
            if (pp->tfail < A64_TRANSIENT_RETRIES) {
                pp->tfail++; p->diag2.exec.pipe.pipe_build_transient++;
                LAGFX_WARN("g7-pipe-transient: pipeline_ref=%u build failed with VkResult %d (%s); NOT cached, retry %u of %u", pp->ref, (int)fail_vr, fail_vr == VK_ERROR_OUT_OF_HOST_MEMORY ? "OUT_OF_HOST_MEMORY" : "OUT_OF_DEVICE_MEMORY", (unsigned)pp->tfail, (unsigned)A64_TRANSIENT_RETRIES);
                return VK_NULL_HANDLE;
            }
            p->diag2.exec.pipe.pipe_build_transient_gaveup++;
        }
        cache_put(pp, fmts, dfm, key, VK_NULL_HANDLE, r);   /* failure cache: the same (pipeline, formats, topology) is not rebuilt (and re-logged) on every draw */
        return VK_NULL_HANDLE;
    }
    p->diag2.exec.pipe.pipes_built++;
    if (!pp->built_desc) pp->built_desc = malloc(sizeof *pp->built_desc);
    if (pp->built_desc) *pp->built_desc = d;   /* a failed malloc only leaves the bundle on the base descriptor */
    if (r->ms.samples > 1u) p->diag2.exec.msaa.pipes_ms++;
    if (d.alpha_to_coverage) p->diag2.exec.msaa.a2c_pipes++;
    if (d.sample_shading) p->diag2.exec.msaa.sample_shading_pipes++;
    if (topo < 8u) p->diag2.exec.pipe.topo[topo]++;
    cache_put(pp, fmts, dfm, key, pl, r);
    pp->cache[pp->ncache - 1u].qd = qd, pp->q_cur = qd;
    return pl;
}

static VkSampler default_sampler(a64_run_t *r) {
    if (!r->defsamp) {
        VkSamplerCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE };
        if (vkCreateSampler(r->vk->device, &ci, NULL, &r->defsamp) != VK_SUCCESS) r->defsamp = VK_NULL_HANDLE;
    }
    return r->defsamp;
}

/* The VkSampler of a constexpr sampler (its raw AIR word, named in the shader). Always a normalized sampler: the translator divides the coordinates of a pixel
 * sampler by the image size in the shader. VK_NULL_HANDLE (counted by the caller as an unbound sampler) when the cache is full or creation failed. */
static lagfx_cubic_why_t cubic_stage_why(a64_run_t *r, const a64_pipe_t *pp, uint32_t st, bool combo_ok);
static void cubic_count(a64_run_t *r, lagfx_cubic_why_t w);
static VkSampler cxs_sampler(a64_run_t *r, const a64_pipe_t *pp, uint32_t stage, uint64_t raw) {
    lagfx_constexpr_sampler_t cs;
    if (!lagfx_constexpr_sampler_decode(raw, &cs)) return VK_NULL_HANDLE;   /* the translator only names decodable words: a corrupt module */
    if (r->vk->sampler_cache.device == VK_NULL_HANDLE) lagfx_sampler_cache_init_caps(&r->vk->sampler_cache, r->vk->device, r->vk->have_sampler_anisotropy, r->vk->phys_props.limits.maxSamplerAnisotropy, r->vk->have_sampler_mirror_clamp);
    lagfx_sampler_state_t st = lagfx_sampler_state_from_constexpr_norm(&cs);
    if (pp && lagfx_cubic_optin() && (cs.mag_filter == 2u || cs.min_filter == 2u)) {   /* the would-be bicubic code: the opt-in path (the default stays LINEAR, counted by the cache) */
        lagfx_cubic_why_t w = cubic_stage_why(r, pp, stage, st.max_anisotropy <= 1.0f && !st.unnormalized);
        cubic_count(r, w);
        if (w == LAGFX_CUBIC_USE) {
            if (cs.mag_filter == 2u) st.mag_filter = LAGFX_FILTER_CUBIC;
            if (cs.min_filter == 2u) st.min_filter = LAGFX_FILTER_CUBIC;
        }
    }
    return lagfx_sampler_cache_get(&r->vk->sampler_cache, &st);
}

/* ---- opt-in cubic filtering (LAGFX_CUBIC=1, filter_cubic.h) ---- */

/* The decision for one stage: every sampled texture of the stage must be cubic-capable (the pairing of image and sampler is the shader's business). `combo_ok` = the sampler is
 * normalized and has no anisotropy. The first failing reason is returned; LAGFX_CUBIC_USE when the stage has no sampled texture at all. */
static lagfx_cubic_why_t cubic_stage_why(a64_run_t *r, const a64_pipe_t *pp, uint32_t st, bool combo_ok) {
    lagfx_cubic_ctx_t cx = { .optin = lagfx_cubic_optin(), .ext_enabled = r->vk->have_filter_cubic };
    lagfx_fmtcap_backend_t store;
    const lagfx_fmtcap_backend_t *be = lagfx_fmtcap_active(r->vk->phys_device, &store);
    lagfx_cubic_why_t w = lagfx_cubic_decide(&cx, LAGFX_FMT_FEATURE_FILTER_CUBIC, true, combo_ok);   /* the stage-independent part first */
    if (w != LAGFX_CUBIC_USE) return w;
    for (uint32_t i = 0; i < pp->src.n_bind; i++) {
        const lagfx_a64_bind_t *b = &pp->src.bind[i];
        if (b->stage != st || b->kind != LAGFX_A64_BIND_IMAGE || b->metal_index < 0 || (uint32_t)b->metal_index >= A64_MAX_FB) continue;
        const lagfx_a64_obj_t *t = st ? r->ftex[b->metal_index] : r->vtex[b->metal_index];
        if (!t) continue;   /* an unbound texture fails the draw on its own */
        w = lagfx_cubic_decide(&cx, lagfx_fmtcap_features(be, t->format), !b->dim3, combo_ok);
        if (w != LAGFX_CUBIC_USE) return w;
    }
    return LAGFX_CUBIC_USE;
}

/* The cubic twin of `vs` (sm->s or one of its LOD variants): same state, VK_FILTER_CUBIC_EXT for the filter(s) whose guest field was 2. NULL = not possible (variant table full / unknown base). */
static VkSampler cubic_twin(a64_run_t *r, a64_samp_t *sm, VkSampler vs) {
    for (uint32_t i = 0; i < sm->ncub; i++) if (sm->cub[i].base == vs) return sm->cub[i].s;
    if (sm->ncub >= A64_SAMP_VARIANTS + 1u) return VK_NULL_HANDLE;
    VkSamplerCreateInfo ci = sm->ci;
    if (vs != sm->s) {
        uint32_t k = 0;
        while (k < sm->nvar && sm->var[k].s != vs) k++;
        if (k == sm->nvar) return VK_NULL_HANDLE;
        ci.minLod = sm->var[k].lo, ci.maxLod = sm->var[k].hi;
    }
    lagfx_cubic_apply(&ci, (sm->cflags & LAGFX_A64_SAMP_CUBIC_MIN) != 0, (sm->cflags & LAGFX_A64_SAMP_CUBIC_MAG) != 0);
    VkSampler c = VK_NULL_HANDLE;
    if (vkCreateSampler(r->vk->device, &ci, NULL, &c) != VK_SUCCESS) return VK_NULL_HANDLE;
    sm->cub[sm->ncub].base = vs, sm->cub[sm->ncub].s = c, sm->ncub++;
    return c;
}

static void cubic_count(a64_run_t *r, lagfx_cubic_why_t w) {
    CNT(r->p).ext_cubic_requested++;
    if (w == LAGFX_CUBIC_USE) CNT(r->p).ext_cubic_used++; else CNT(r->p).ext_cubic_fallback[w]++;
}

static bool descriptor_pool(a64_run_t *r) {
    if (r->dpool) return true;
    VkDescriptorPoolSize sz[5] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4096 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2048 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 2048 }, { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1024 },
                                   { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1024 } };
    VkDescriptorPoolCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, .maxSets = 512, .poolSizeCount = 5, .pPoolSizes = sz };
    if (vkCreateDescriptorPool(r->vk->device, &ci, NULL, &r->dpool) != VK_SUCCESS) { r->dpool = VK_NULL_HANDLE; return false; }
    VkPhysicalDeviceProperties pr;
    vkGetPhysicalDeviceProperties(r->vk->phys_device, &pr);
    r->min_sb_align = pr.limits.minStorageBufferOffsetAlignment ? pr.limits.minStorageBufferOffsetAlignment : 1;
    r->max_sb_range = pr.limits.maxStorageBufferRange;
    return true;
}

static void tile_suspend(void *c);
static bool tile_resume(void *c);
static void tile_suspend(void *c);
/* A storage-buffer range that starts at an offset the device cannot bind (not a multiple of minStorageBufferOffsetAlignment): the bytes [off, off + range) of the
 * mirror buffer are copied (host side, at record time) into an exec-owned scratch buffer and that is bound at offset 0. Reference: the independent pvg-vulkan
 * runtime does the same ("gather") for guest binds that are not zero-copyable. Limits: the copy is a snapshot taken at this draw: GPU writes recorded earlier in the
 * same exec (blit, texture copy, shader / tile writes) are included (the copy is then made by the GPU), writes by the draw's own shaders are not written back, and ranges above A64_GATHER_MAX are refused.
 * One copy per (buffer generation, write generation wgen, offset) and exec: a write the mirror recorded since the copy (wgen moved) makes the copy stale, so it is not reused; a later bind whose range lies inside an earlier copy at an alignment-multiple distance reuses it (*doff). NULL = not possible (the draw is skipped, counted as desc_unaligned). */
/* Records the copy of b[off, off + len) into dst on the GPU, after every GPU write recorded so far in this exec. A copy cannot be recorded inside a dynamic-rendering instance:
 * the open pass is ended and begun again (LOAD ops, the way a tile dispatch does it). 1 = done, 0 = not possible here (multisampled pass; nothing recorded), -1 = recorded but the pass
 * could not be resumed (the draw must be skipped). */
static int gather_gpu(a64_run_t *r, lagfx_protocol_t *p, lagfx_a64_obj_t *b, uint64_t off, uint64_t len, VkBuffer dst) {
    const bool was = r->rendering;
    if (was && r->ms.samples > 1u) return 0;
    if (was) tile_suspend(r);
    bool ok = lagfx_a64_res_gather_record(r->x, b, off, len, dst);
    if (was && !tile_resume(r)) { CNT(p).ext_gather_gpu_lost++; return -1; }
    return ok ? 1 : 0;
}

static VkBuffer gather_copy(a64_run_t *r, lagfx_protocol_t *p, lagfx_a64_obj_t *b, uint64_t off, uint64_t range, VkDeviceSize *doff) {
    *doff = 0;
    if (!b->map) { CNT(p).ext_gather_failed++, CNT(p).ext_gather_why[0]++; return VK_NULL_HANDLE; }
    if (range > A64_GATHER_MAX) { CNT(p).ext_gather_failed++, CNT(p).ext_gather_why[1]++; return VK_NULL_HANDLE; }   /* range = the whole rest of the buffer, not what the shader reads */
    /* A GPU write to b recorded earlier in this exec has not run yet: the host mapping does not hold it, so the bytes are taken by a GPU copy ordered after it. */
    const bool pend = lagfx_a64_res_gpu_pending(r->x, b);
    /* An existing copy of the same buffer generation that starts at c->off <= off and covers [off, off + range) serves this bind too when the distance is a multiple of
     * the device alignment: bind it at that offset (the same bytes, the same snapshot, the same descriptor range). Equal (off, range) is the distance 0 case. A copy older than the
     * buffer's last write (wgen) is refreshed in place by the GPU while that write is still pending (the earlier draws that read it run before the refresh), otherwise not reused. */
    for (uint32_t i = 0; i < r->ngc; i++) {
        __typeof__(r->gc[0]) *c = &r->gc[i];
        if (c->gen != b->gen || c->off > off || off + range > c->off + c->range || (off - c->off) % r->min_sb_align) continue;
        if (c->wgen != b->wgen) {
            if (!pend) continue;
            int g = gather_gpu(r, p, b, c->off, c->range, c->buf);
            if (g < 0) { CNT(p).ext_gather_failed++; return VK_NULL_HANDLE; }
            if (!g) continue;
            c->wgen = b->wgen;
            CNT(p).ext_gather_gpu_refreshed++;
        }
        *doff = off - c->off;
        if (*doff) CNT(p).ext_gather_reused++;
        return c->buf;
    }
    VkBuffer sb; uint8_t *mp;
    if (r->ngc >= r->gc_cap) { CNT(p).ext_gather_failed++, CNT(p).ext_gather_why[2]++; return VK_NULL_HANDLE; }   /* A64_GATHER_CACHE distinct copies per exec */
    if (range > r->gc_budget - r->gc_bytes) { CNT(p).ext_gather_failed++, CNT(p).ext_gather_why[4]++; return VK_NULL_HANDLE; }   /* total bytes of this exec's copies would exceed A64_GATHER_BUDGET */
    if (!lagfx_a64_res_scratch_xfer(r->x, range, &sb, &mp)) { CNT(p).ext_gather_failed++, CNT(p).ext_gather_why[3]++; return VK_NULL_HANDLE; }   /* scratch slots (64 per exec) used up or the allocation failed */
    int g = pend ? gather_gpu(r, p, b, off, range, sb) : 0;
    if (g < 0) { CNT(p).ext_gather_failed++; return VK_NULL_HANDLE; }   /* the slot stays allocated (freed with the exec) */
    r->gc_bytes += range;
    if (g) CNT(p).ext_gather_gpu++;
    else {
        memcpy(mp, b->map + off, (size_t)range);
        if (pend) {   /* a write is pending but the GPU copy was not possible (multisampled pass): these host bytes may be older than the buffer. They serve THIS draw only; registering them
                       * under the current wgen would let a later draw (e.g. in a 1x pass, where the GPU copy works) take them as fresh. */
            CNT(p).ext_gather_host_stale++, CNT(p).ext_gathered++, CNT(p).ext_gather_bytes += range;
            return sb;
        }
    }
    r->gc[r->ngc].gen = b->gen, r->gc[r->ngc].wgen = b->wgen, r->gc[r->ngc].off = off, r->gc[r->ngc].range = range, r->gc[r->ngc].buf = sb, r->ngc++;
    CNT(p).ext_gathered++, CNT(p).ext_gather_bytes += range;
    return sb;
}

/* A sampled texture slot is empty at a draw: count it by reason (desc_tex_why) and log the first 8 distinct textures of each reason, so a device log names them.
 * Distinct = (task, ref, entry type, format, extent). The reason was fixed when the texture record named the slot (a64_texmiss_t), or is slot_unbound / slot_range. */
static void tex_miss(a64_run_t *r, lagfx_protocol_t *p, const a64_pipe_t *pp, uint32_t bind_i, uint32_t stage, int16_t mi_s) {
    a64_texmiss_t none; memset(&none, 0, sizeof none);
    const a64_texmiss_t *mm = &none;
    if (mi_s < 0 || (uint32_t)mi_s >= A64_MAX_FB) none.dg.why = TEXWHY_SLOT_RANGE;
    else mm = &(stage ? r->fmiss : r->vmiss)[mi_s];
    unsigned why = (unsigned)mm->dg.why < LAGFX_A64_TEXWHY_COUNT ? (unsigned)mm->dg.why : 0u;
    r->ddm.bkind = 1, r->ddm.stage = (uint8_t)stage, r->ddm.slot = mi_s, r->ddm.vkb = pp->src.bind[bind_i].binding, r->ddm.ref = mm->ref;
    __typeof__(p->diag2.exec.pipe) *Q = &p->diag2.exec.pipe;
    Q->desc_tex_why[why]++;
    for (unsigned k = 0; k < Q->desc_tex_nseen[why]; k++) {
        __typeof__(Q->desc_tex_seen[0][0]) *e = &Q->desc_tex_seen[why][k];
        if (e->task == r->task->id && e->ref == mm->ref && e->type == mm->dg.type && e->mtl_format == mm->dg.mtl_format && e->w == mm->dg.width && e->h == mm->dg.height) return;
    }
    if (Q->desc_tex_nseen[why] >= 8u) return;
    __typeof__(Q->desc_tex_seen[0][0]) *e = &Q->desc_tex_seen[why][Q->desc_tex_nseen[why]++];
    e->task = r->task->id, e->ref = mm->ref, e->type = mm->dg.type, e->mtl_format = mm->dg.mtl_format, e->w = mm->dg.width, e->h = mm->dg.height, e->mapping = mm->dg.mapping;
    static const char *const kind[] = { "?", "buffer", "texture", "?", "?", "?", "function", "serialized", "linear_texture", "linear_texture", "?", "mapped_texture" };
    /* draw context (facts at the failure, no interpretation): the exec's draw index, pass number, the pipeline object and its shader pair, which Vulkan binding / Metal slot,
     * and colour attachment 0. Whether the shader really samples the slot is not known here: the binding exists because the translated SPIR-V declares the texture. */
    char rt[96] = "none";
    if (r->rts[0]) snprintf(rt, sizeof rt, "ref=%u mapping=%u mtl_format=%u size=%ux%u", (unsigned)r->rts[0]->ref, (unsigned)(r->rts[0]->ms ? r->rts[0]->mapping : 0u), (unsigned)r->rts[0]->mtl_format,
                            (unsigned)r->rts[0]->width, (unsigned)r->rts[0]->height);
    char l[640];
    snprintf(l, sizeof l, "g7-gpu-tex-unbound: why=%s task=%u ref=%u stage=%s slot=%d entry_type=%u kind=%s mtl_format=%u size=%ux%u mapping=%u (distinct %u/8) | draw=%u pass=%llu pipeline_ref=%u vs=%s/%016llx fs=%s/%016llx vk_binding=%u declared_in_shader=yes sampled=unknown rt0[%s]",
             lagfx_a64_texwhy_name(why), (unsigned)r->task->id,
             (unsigned)mm->ref, stage ? "fragment" : "vertex", (int)mi_s, (unsigned)mm->dg.type, mm->dg.type < sizeof kind / sizeof *kind ? kind[mm->dg.type] : "?", (unsigned)mm->dg.mtl_format,
             (unsigned)mm->dg.width, (unsigned)mm->dg.height, (unsigned)mm->dg.mapping, (unsigned)Q->desc_tex_nseen[why], (unsigned)r->exec_draw, (unsigned long long)CNT(p).passes, (unsigned)pp->ref,
             pp->src.vs_name[0] ? pp->src.vs_name : "?", (unsigned long long)pp->src.vs_hash, pp->src.fs_name[0] ? pp->src.fs_name : "?", (unsigned long long)pp->src.fs_hash, (unsigned)pp->src.bind[bind_i].binding, rt);
    fprintf(stderr, "%s\n", l);
    LAGFX_LOG("%s", l);
}

/* A buffer slot of a draw holds no usable buffer: count it by reason (desc_buf_why) and log the first 8 distinct (stage, slot, ref, reason). Facts at the failure only. */
static void buf_miss(a64_run_t *r, lagfx_protocol_t *p, const a64_pipe_t *pp, uint32_t bind_i, const lagfx_a64_obj_t *b, uint64_t off) {
    const lagfx_a64_pipeline_src_t *s = &pp->src;
    int16_t mi_s = s->bind[bind_i].metal_index; uint32_t st = s->bind[bind_i].stage, mi = (uint32_t)mi_s;
    uint32_t why, ref = 0, type = 0;
    if (mi_s < 0) why = 0;                                                   /* the shader's binding has no Metal slot */
    else if (mi >= (st ? A64_MAX_FB : A64_MAX_VB)) why = 1;                  /* slot beyond the table */
    else {
        const __typeof__(r->vbmiss[0]) *m = st ? &r->fbmiss[mi] : &r->vbmiss[mi];
        ref = m->ref, type = m->type;
        why = b ? 6u : m->why == 0 ? 2u : m->why == 1 ? 3u : 4u;             /* 6: bound, but the offset is past the buffer's end */
        if (why == 6u) type = LAGFX_A64_OBJ_BUFFER;
    }
    r->ddm.bkind = 2, r->ddm.stage = (uint8_t)st, r->ddm.slot = mi_s, r->ddm.vkb = s->bind[bind_i].binding, r->ddm.ref = ref;
    __typeof__(p->diag2.exec.pipe) *Q = &p->diag2.exec.pipe;
    Q->desc_buf_why[why]++;
    for (unsigned k = 0; k < Q->desc_buf_nseen[why]; k++) if (Q->desc_buf_seen[why][k].ref == ref && Q->desc_buf_seen[why][k].slot == mi && Q->desc_buf_seen[why][k].stage == st) return;
    if (Q->desc_buf_nseen[why] >= 8u) return;
    __typeof__(Q->desc_buf_seen[0][0]) *e = &Q->desc_buf_seen[why][Q->desc_buf_nseen[why]++];
    e->ref = ref, e->slot = mi, e->stage = st;
    static const char *const nm[] = { "no_metal_slot", "slot_range", "slot_never_bound", "ref_unresolved", "not_a_buffer", "?", "offset_past_end" };
    char l[420];
    snprintf(l, sizeof l, "g7-gpu-buf-unbound: why=%s task=%u stage=%s slot=%d ref=%u entry_type=%u offset=%llu length=%llu | draw=%u pass=%llu pipeline_ref=%u vs=%s fs=%s vk_binding=%u writable=%d",
             nm[why], (unsigned)r->task->id, st ? "fragment" : "vertex", (int)mi_s, (unsigned)ref, (unsigned)type, (unsigned long long)off, (unsigned long long)(b ? b->length : 0),
             (unsigned)r->exec_draw, (unsigned long long)CNT(p).passes, (unsigned)pp->ref, s->vs_name[0] ? s->vs_name : "?", s->fs_name[0] ? s->fs_name : "?", (unsigned)s->bind[bind_i].binding, (int)s->bind[bind_i].writable);
    fprintf(stderr, "%s\n", l);
    LAGFX_LOG("%s", l);
}

/* Fills and binds the set-0 descriptor set of the pipeline from the Metal tables recorded by tags 125/126/110/111/114/112. Anything unbound / misaligned /
 * a feedback loop skips the draw (counted): Metal leaves those undefined. The key (pipeline gen, then per binding the object gen and offset) lets consecutive
 * draws share one set; a replaced object has a new gen, so a stale set is never reused. Mirror textures stay in GENERAL layout (valid for sampling), so no
 * layout change is recorded inside the pass. A set is parked in the deferred list and freed only once no recorded / running work can use it. */
static uint32_t unnorm_mask(const a64_run_t *r, const a64_pipe_t *pp, uint32_t stage);
static bool bind_descriptors(a64_run_t *r, lagfx_protocol_t *p, a64_pipe_t *pp) {
    const lagfx_a64_pipeline_src_t *s = &pp->src;
    if (!s->n_bind) return true;
    if (!descriptor_pool(r)) { p->diag2.exec.pipe.desc_failed++; return false; }
    VkDescriptorBufferInfo bi[LAGFX_A64_MAX_BINDINGS];
    VkDescriptorImageInfo ii[LAGFX_A64_MAX_BINDINGS];
    VkWriteDescriptorSet w[LAGFX_A64_MAX_BINDINGS];
    lagfx_a64_obj_t *wl[LAGFX_A64_MAX_BINDINGS]; uint32_t nwl = 0;   /* shader-writable buffers of this draw: marked written only when the draw is going to be recorded */
    uint64_t key = 1469598103934665603ull ^ pp->h.gen;
    /* A draw with an unnormalized-coordinates sampler in a stage: Vulkan only lets such a sampler read a view of ONE level and ONE layer, and which image a sampler is paired with is the
     * shader's business (known only to the SPIR-V rewrite), so every plain 2D sampled texture of that stage gets its level 0 / layer 0 view (a texture with more is counted as dropped). */
    const bool unn[2] = { unnorm_mask(r, pp, 0) != 0, unnorm_mask(r, pp, 1) != 0 };
#define DDM(k) (r->ddm.bkind = (k), r->ddm.stage = (uint8_t)st, r->ddm.slot = mi_s, r->ddm.vkb = s->bind[i].binding, r->ddm.ref = 0)
#define MIX(v) key = (key ^ (uint64_t)(v)) * 1099511628211ull
    for (uint32_t i = 0; i < s->n_bind; i++) {
        int16_t mi_s = s->bind[i].metal_index;
        uint32_t mi = (uint32_t)mi_s, st = s->bind[i].stage;
        memset(&w[i], 0, sizeof w[i]);
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, w[i].dstBinding = s->bind[i].binding, w[i].descriptorCount = 1;
        MIX(s->bind[i].binding);
        if (s->bind[i].kind == LAGFX_A64_BIND_BUFFER) {
            lagfx_a64_obj_t *b = mi_s < 0 ? NULL : st ? (mi < A64_MAX_FB ? r->fb[mi].b : NULL) : (mi < A64_MAX_VB ? r->vb[mi].b : NULL);
            uint64_t off = st ? (mi < A64_MAX_FB ? r->fb[mi].off : 0) : (mi < A64_MAX_VB ? r->vb[mi].off : 0);
            if (!b || off >= b->length) { p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[0]++; buf_miss(r, p, pp, i, b, off); return false; }
            VkBuffer dbuf = b->buf; VkDeviceSize doff = off, range = b->length - off;
            if (s->bind[i].writable) wl[nwl++] = b;   /* the shader may write it: a linear texture over it is stale from here on, and a gather of it needs the GPU (marked below) */
            if (r->max_sb_range && range > r->max_sb_range) range = r->max_sb_range, CNT(p).ext_range_clamped++;   /* the descriptor range may not exceed maxStorageBufferRange */
            if (off % r->min_sb_align && s->bind[i].writable) { CNT(p).ext_wsb_skipped++; p->diag2.exec.pipe.desc_unaligned++; return false; }   /* a gathered copy would swallow the shader's writes (and the copy is a snapshot): skip, counted, rather than diverge */
            if (off % r->min_sb_align) {   /* Metal allows any 4-aligned offset, Vulkan only multiples of minStorageBufferOffsetAlignment: bind an aligned copy of the range */
                dbuf = gather_copy(r, p, b, off, range, &doff);
                if (!dbuf) { p->diag2.exec.pipe.desc_unaligned++; return false; }
            }
            bi[i] = (VkDescriptorBufferInfo){ dbuf, doff, range };
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, w[i].pBufferInfo = &bi[i];
            MIX(b->gen), MIX(off), MIX((uint64_t)(uintptr_t)dbuf), MIX(doff);
        } else if (s->bind[i].kind == LAGFX_A64_BIND_INPUT) {   /* framebuffer fetch: colour attachment mi of the open pass */
            lagfx_a64_obj_t *t = mi < 4u ? r->rts[mi] : NULL;
            if (!t || !t->view || !r->rendering) { p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[1]++; DDM(3); return false; }
            if (!(t->usage & VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)) { if (t->samples_req > 1u) p->diag2.exec.msaa.fbfetch_ms_refused++; p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[1]++; DDM(3); return false; }   /* the view's usage must include it (a descriptor of an image without it is invalid) */
            ii[i] = (VkDescriptorImageInfo){ VK_NULL_HANDLE, t->view, lagfx_vk_fetch_layout(r->vk) /* RENDERING_LOCAL_READ (dynamic) / GENERAL (legacy) */ };
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, w[i].pImageInfo = &ii[i];
            MIX(t->gen), MIX(0x1f0u);
        } else if (s->bind[i].kind == LAGFX_A64_BIND_STORAGE_IMAGE) {   /* texture2d<T, access::write>: the mirror texture itself, GENERAL layout */
            lagfx_a64_obj_t *t = mi_s >= 0 && mi < A64_MAX_FB ? r->ftex[mi] : NULL;
            if (!t) { p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[2]++; DDM(3); return false; }
            bool fb = false;
            for (uint32_t k = 0; k < r->nslots && k < 4u; k++) fb |= t == r->rts[k];
            if (fb) { p->diag2.exec.pipe.desc_feedback++; return false; }   /* writing an attachment being rendered */
            VkImageView v = t->linear ? VK_NULL_HANDLE : lagfx_a64_res_storage_view(r->x, t);   /* linear (buffer backed) and non-storage formats cannot be written */
            if (!v) {
                CNT(p).ext_storage_img_unsupported++;
                /* cause: 0 linear (buffer backed); 1 STORAGE usage missing and the device's format features lack STORAGE_IMAGE (physical, create_image dropped it); 2 usage missing although the
                 * format supports it (not requested / given up with another usage in the combined mask); 3 usage present, view creation failed */
                const bool lin = t->linear, nousage = !(t->usage & VK_IMAGE_USAGE_STORAGE_BIT);
                lagfx_fmtcap_backend_t be_store; const lagfx_fmtcap_backend_t *be = lagfx_fmtcap_active(r->vk->phys_device, &be_store);
                const bool fmt_ok = (lagfx_fmtcap_features(be, t->format) & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
                const uint32_t why = lin ? 0u : nousage ? (fmt_ok ? 2u : 1u) : 3u;
                CNT(p).ext_storage_img_why[why]++;
                static uint64_t seen[16]; static uint32_t nseen;   /* first sight of each (cause, format): one log line; the rest are counted */
                uint64_t key = ((uint64_t)why << 32) | (uint32_t)t->format;
                uint32_t q = 0; while (q < nseen && seen[q] != key) q++;
                if (q == nseen) {
                    if (nseen < 16u) { seen[nseen++] = key; LAGFX_LOG("g7-storage-img: unsupported cause=%s VkFormat=%d %ux%u usage=0x%x format_has_storage_feature=%d", why == 0 ? "linear" : why == 1 ? "usage_missing_format_unsupported" : why == 2 ? "usage_missing_format_supported" : "view_failed", (int)t->format, t->width, t->height, (unsigned)t->usage, (int)fmt_ok); }
                    else CNT(p).ext_storage_img_log_overflow++;
                }
                return false;
            }
            ii[i] = (VkDescriptorImageInfo){ VK_NULL_HANDLE, v, VK_IMAGE_LAYOUT_GENERAL };
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, w[i].pImageInfo = &ii[i];
            MIX(t->gen), MIX(0x57u);
            r->wrote_storage = true;
        } else if (s->bind[i].kind == LAGFX_A64_BIND_IMAGE) {
            lagfx_a64_obj_t *t = mi_s >= 0 && mi < A64_MAX_FB ? (st ? r->ftex[mi] : r->vtex[mi]) : NULL;
            if (!t) { p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[3]++; tex_miss(r, p, pp, i, st, mi_s); return false; }
            bool fb = false;
            for (uint32_t k = 0; k < r->nslots && k < 4u; k++) fb |= t == r->rts[k];
            if (fb) { p->diag2.exec.pipe.desc_feedback++; return false; }   /* sampling an attachment being rendered */
            if (t->samples_req > 1u) { p->diag2.exec.msaa.sampled_ms_refused++; p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[4]++; DDM(1); return false; }   /* a multisampled texture read needs texture2d_ms in the translator (spelling unverified): the draw is skipped, counted */
            /* A linear texture (a buffer's bytes seen as an image): the mirror image is a copy that begin_pass (outside the pass) re-pulls whenever the backing buffer changed.
             * A change after that, inside the open pass (a shader-writable bind, a tile kernel, ...) leaves the image stale: skip rather than draw with old bytes. */
            if (t->linear && !lagfx_a64_res_linear_fresh(r->x, t)) { p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[4]++, p->diag2.exec.pipe.desc_linear_stale++; DDM(1); return false; }
            /* The shader's image dimensionality must be the texture's: a Dim3D descriptor needs a 3D view of a 3D image, a Dim2D one a 2D view (anything else is invalid Vulkan). */
            uint32_t svf = 0;
            VkImageView v = lagfx_a64_res_sample_view_for_class(r->x, t, s->bind[i].dim3 != 0, s->bind[i].arr != 0, !s->bind[i].dim3 && !s->bind[i].arr && unn[st], s->bind[i].img_class, &svf, LAGFX_F53_SITE_DRAW);
            if (!v && lagfx_a64_res_is_3d(t) != (s->bind[i].dim3 != 0)) { CNT(p).ext_tex_dim_mismatch++; p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[4]++; DDM(1); return false; }
            if (v && s->bind[i].dim3) CNT(p).ext_tex3d_binds++;
            /* The view covers the texture's whole mip chain (and, for a texture2d_array shader, every layer). What it still leaves out is counted per bound descriptor per draw: levels
             * the whole-chain view could not be made for (fallback to level 0), and array layers a non-array (texture2d) shader cannot address (layer 0). */
            if (v && (svf & LAGFX_A64_SV_MIPS_DROPPED)) CNT(p).ext_tex_mips_base_only++;
            if (v && (svf & LAGFX_A64_SV_LAYERS_DROPPED)) CNT(p).ext_tex_layers_base_only++;
            if (v && (svf & LAGFX_A64_SV_MIP_VIEW)) CNT(p).ext_tex_mip_views++;
            if (v && (svf & LAGFX_A64_SV_ARRAY_VIEW)) CNT(p).ext_tex_array_views++;
            if (!v) { p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[4]++; DDM(1); return false; }
            ii[i] = (VkDescriptorImageInfo){ VK_NULL_HANDLE, v, VK_IMAGE_LAYOUT_GENERAL };
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, w[i].pImageInfo = &ii[i];
            MIX(t->gen);
        } else {
            a64_samp_t *sm = mi_s >= 0 && mi < A64_MAX_FSAMP ? (st ? r->fsamp[mi] : r->vsamp[mi]) : NULL;
            VkSampler *vvt = st ? r->fvar : r->vvar;
            VkSampler vs = sm ? (vvt[mi] ? vvt[mi] : sm->s) : (mi_s < 0 ? default_sampler(r) : VK_NULL_HANDLE);   /* -1: an inline sampler of the shader: the default one; fvar: LOD clamps of tag 0x71 */
            if (sm && !s->bind[i].cxs && sm->cflags && lagfx_cubic_optin()) {   /* a runtime sampler whose filter field was 2: cubic only when every condition holds, else LINEAR (as without the opt-in) + a counted reason */
                lagfx_cubic_why_t cw = cubic_stage_why(r, pp, st, !sm->ci.unnormalizedCoordinates && !sm->ci.anisotropyEnable);
                VkSampler cv = cw == LAGFX_CUBIC_USE ? cubic_twin(r, sm, vs) : VK_NULL_HANDLE;
                if (cw == LAGFX_CUBIC_USE && !cv) cw = LAGFX_CUBIC_NO_COMBO;
                cubic_count(r, cw);
                if (cv) vs = cv;
            }
            if (s->bind[i].cxs) { vs = cxs_sampler(r, pp, st, s->bind[i].cxs_raw); if (vs) CNT(p).ext_cxs_binds++; }   /* a constexpr sampler: its own state, not the default */
            if (!vs) { p->diag2.exec.pipe.desc_unbound++, p->diag2.exec.pipe.desc_unbound_why[5]++; DDM(3); return false; }
            ii[i] = (VkDescriptorImageInfo){ vs, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED };
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, w[i].pImageInfo = &ii[i];
            MIX(sm ? sm->h.gen : 0xd5u), MIX((uint64_t)(uintptr_t)vs);
        }
    }
#undef MIX
#undef DDM
    VkDescriptorSet ds = r->last_ds_key == key ? r->last_ds : VK_NULL_HANDLE;
    if (!ds) {
        VkDescriptorSetAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = r->dpool, .descriptorSetCount = 1, .pSetLayouts = &s->dsl };
        if (vkAllocateDescriptorSets(r->vk->device, &ai, &ds) != VK_SUCCESS) { p->diag2.exec.pipe.desc_failed++; return false; }
        for (uint32_t i = 0; i < s->n_bind; i++) w[i].dstSet = ds;
        vkUpdateDescriptorSets(r->vk->device, s->n_bind, w, 0, NULL);
        if (r->ndef == r->capdef) {
            uint32_t nc = r->capdef ? r->capdef * 2u : 64u;
            deferred_t *d2 = realloc(r->def, nc * sizeof *d2);
            if (!d2) { vkFreeDescriptorSets(r->vk->device, r->dpool, 1, &ds); p->diag2.exec.pipe.desc_failed++; return false; }
            r->def = d2, r->capdef = nc;
        }
        r->def[r->ndef++] = (deferred_t){ 2, NULL, VK_NULL_HANDLE, ds };   /* freed once nothing recorded or running can use it */
        r->last_ds = ds, r->last_ds_key = key;
        p->diag2.exec.pipe.desc_sets++;
    }
    vkCmdBindDescriptorSets(lagfx_a64_res_cmdbuf(r->x), VK_PIPELINE_BIND_POINT_GRAPHICS, r->ibr_pc ? pp->ibr.pl : s->desc.layout, 0, 1, &ds, 0, NULL);   /* the layout of the pipeline that runs (the push-constant variant has its own, compatible only with itself) */
    for (uint32_t k = 0; k < nwl; k++) lagfx_a64_res_buf_written(r->x, wl[k]);   /* every descriptor is valid and bound: the draw follows */
    return true;
}

/* Same-pixel dependency inside a dynamic render pass (VK_KHR_dynamic_rendering_local_read): framebuffer-space stages only, VK_DEPENDENCY_BY_REGION_BIT, a global memory
 * barrier (no image / buffer barriers: those would need the RENDERING_LOCAL_READ layout rules of VUID-vkCmdPipelineBarrier-image-09555). Colour writes -> input attachment
 * read / colour read / colour write. */
static void fetch_barrier(a64_run_t *r) {
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT };
    vkCmdPipelineBarrier(lagfx_a64_res_cmdbuf(r->x), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1, &mb, 0, NULL, 0, NULL);
}

/* The slots of one stage's sampler table (0 vertex, 1 fragment) that this draw feeds with an unnormalized-coordinates sampler, restricted to the sampler bindings the pipeline declares. */
static uint32_t unnorm_mask(const a64_run_t *r, const a64_pipe_t *pp, uint32_t stage) {
    uint32_t m = 0;
    for (uint32_t i = 0; i < pp->src.n_bind; i++) {
        const lagfx_a64_bind_t *b = &pp->src.bind[i];
        if (b->stage != stage || b->kind != LAGFX_A64_BIND_SAMPLER || b->cxs || b->metal_index < 0 || (uint32_t)b->metal_index >= A64_MAX_FSAMP) continue;
        const a64_samp_t *sm = stage ? r->fsamp[b->metal_index] : r->vsamp[b->metal_index];
        if (sm && sm->ci.unnormalizedCoordinates) m |= 1u << b->metal_index;
    }
    return m;
}

/* Bit i = pipeline binding i is a fragment storage image whose bound texture is a BGRA8-as-RGBA8 surrogate (lagfx_a64_obj_t.st_surr): its shader must swap red / blue (spv_storage_swizzle.c).
 * *vertex_bad is set when such a texture is bound to a VERTEX-stage storage binding (not rewritten: the draw is skipped, counted). */
static uint32_t storage_swizzle_mask(const a64_run_t *r, const a64_pipe_t *pp, bool *vertex_bad) {
    uint32_t m = 0;
    for (uint32_t i = 0; i < pp->src.n_bind && i < 32u; i++) {
        const lagfx_a64_bind_t *b = &pp->src.bind[i];
        if (b->kind != LAGFX_A64_BIND_STORAGE_IMAGE || b->metal_index < 0 || (uint32_t)b->metal_index >= A64_MAX_FB) continue;
        const lagfx_a64_obj_t *t = r->ftex[b->metal_index];
        if (!t || !t->st_surr) continue;
        if (b->stage == 1u) m |= 1u << i; else *vertex_bad = true;
    }
    return m;
}

/* The shader variant for a draw whose samplers at vmask / fmask are unnormalized. Returns 0 = the shaders as resolved (they never sample through those samplers: NOT a reason to skip),
 * 1 + index = a variant of the pipeline (rewritten per use by lagfx_spv_unnorm_rewrite), -1 = skip the draw (an unsupported use, no SPIR-V to analyse, or the module could not be made; counted). */
static int unnorm_variant(a64_run_t *r, lagfx_protocol_t *p, a64_pipe_t *pp, uint32_t vmask, uint32_t fmask, bool msfetch, uint32_t swmask) {
    for (uint32_t i = 0; i < pp->nfv; i++)
        if (!pp->fv[i].spec && pp->fv[i].vmask == vmask && pp->fv[i].fmask == fmask && pp->fv[i].swmask == swmask && pp->fv[i].ms == (uint8_t)msfetch) return pp->fv[i].rc < 0 ? -1 : pp->fv[i].rc == 0 ? 0 : (int)i + 1;
    if (pp->nfv == A64_FS_VARIANTS) { CNT(p).ext_unnorm_unsup[4]++; return -1; }   /* more distinct sampler situations than the table holds (not seen in any capture) */
    const uint32_t slot = pp->nfv++;
    pp->fv[slot].vmask = vmask, pp->fv[slot].fmask = fmask, pp->fv[slot].swmask = swmask, pp->fv[slot].ms = (uint8_t)msfetch, pp->fv[slot].spec = 0, pp->fv[slot].rc = 0, pp->fv[slot].vm = pp->fv[slot].fm = VK_NULL_HANDLE;
    int rc_all = 0;
    for (uint32_t st = 0; st < 2u; st++) {
        const uint32_t mask = st ? fmask : vmask;
        if (!mask && !(st && (msfetch || swmask))) continue;
        uint32_t bn[A64_MAX_FSAMP], nb = 0;
        for (uint32_t i = 0; i < pp->src.n_bind && nb < A64_MAX_FSAMP; i++) {
            const lagfx_a64_bind_t *b = &pp->src.bind[i];
            if (b->stage == st && b->kind == LAGFX_A64_BIND_SAMPLER && !b->cxs && b->metal_index >= 0 && (uint32_t)b->metal_index < A64_MAX_FSAMP && (mask >> b->metal_index & 1u)) bn[nb++] = b->binding;
        }
        const uint8_t *spv = (const uint8_t *)(st ? pp->src.desc.fragment_spv : pp->src.desc.vertex_spv);
        const size_t sz = st ? pp->src.desc.fragment_spv_bytes : pp->src.desc.vertex_spv_bytes;
        uint8_t *o = NULL; size_t osz = 0; lagfx_spv_unnorm_report_t rep;
        memset(&rep, 0, sizeof rep);
        int rc = !mask ? 0 : spv ? lagfx_spv_unnorm_rewrite(spv, sz, bn, nb, 1, &o, &osz, &rep) : -2;
        if (rc == -2) { CNT(p).ext_unnorm_unsup[4]++; rc_all = -1; continue; }   /* the resolver gave no SPIR-V: the uses cannot be judged */
        CNT(p).ext_unnorm_use_implicit0 += rep.implicit_to_lod0, CNT(p).ext_unnorm_use_bias_dropped += rep.bias_dropped, CNT(p).ext_unnorm_use_offset_folded += rep.offset_folded;
        CNT(p).ext_unnorm_use_explicit_kept += rep.explicit_kept, CNT(p).ext_unnorm_use_grad_kept += rep.grad_kept, CNT(p).ext_unnorm_use_gather_kept += rep.gather_kept, CNT(p).ext_unnorm_use_unresolved += rep.uses_unresolved;
        if (rc >= 0 && st && msfetch) {   /* framebuffer fetch in a multisampled pass: the (possibly already unnorm-rewritten) fragment module reads the invocation's sample */
            uint8_t *o2 = NULL; size_t o2sz = 0; uint32_t nr = 0;
            const int r2 = lagfx_spv_msfetch_rewrite(rc == 1 ? o : spv, rc == 1 ? osz : sz, &o2, &o2sz, &nr);
            if (r2 < 0) { p->diag2.exec.msaa.fbfetch_ms_refused++; rc = -3; }
            else if (r2 == 1) { free(o); o = o2, osz = o2sz, rc = 1; p->diag2.exec.msaa.fbfetch_ms_variants++, p->diag2.exec.msaa.fbfetch_ms_reads += nr; }
        }
        if (rc >= 0 && st && swmask) {   /* BGRA8 storage surrogate: the fragment module swaps red / blue on the surrogate bindings (after any other rewrite) */
            uint32_t pr[32][2], np = 0;
            for (uint32_t i = 0; i < pp->src.n_bind && i < 32u; i++) if (swmask >> i & 1u) pr[np][0] = 0u, pr[np][1] = pp->src.bind[i].binding, np++;
            uint8_t *o3 = NULL; size_t o3sz = 0; char why[96];
            const int r3 = lagfx_spv_swizzle_storage_rb(rc == 1 ? o : spv, rc == 1 ? osz : sz, pr, np, &o3, &o3sz, why, sizeof why);
            if (r3 < 0) { CNT(p).ext_storage_img_why[4]++; LAGFX_WARN("arm64 pipeline %u: storage image surrogate cannot be used by this fragment shader: %s", pp->ref, why); rc = -3; }
            else if (r3 == 1) { free(o); o = o3, osz = o3sz, rc = 1; CNT(p).ext_storage_swizzled++; }
        }
        if (rc == -3) rc_all = -1;
        else if (rc < 0) {
            CNT(p).ext_unnorm_unsup[0] += rep.unsup_dref, CNT(p).ext_unnorm_unsup[1] += rep.unsup_proj, CNT(p).ext_unnorm_unsup[2] += rep.unsup_sparse, CNT(p).ext_unnorm_unsup[3] += rep.unsup_image_dim, CNT(p).ext_unnorm_unsup[4] += rep.unsup_other;
            LAGFX_WARN("arm64 pipeline %u: %s shader samples through an unnormalized-coordinates sampler in a way Vulkan forbids (dref %u proj %u sparse %u image_dim %u other %u): draws with this sampler are skipped (counted)",
                       pp->ref, st ? "fragment" : "vertex", rep.unsup_dref, rep.unsup_proj, rep.unsup_sparse, rep.unsup_image_dim, rep.unsup_other);
            rc_all = -1;
        } else if (rc == 1) {
            VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = osz, .pCode = (const uint32_t *)(const void *)o };
            VkShaderModule m = VK_NULL_HANDLE;
            if (vkCreateShaderModule(r->vk->device, &ci, NULL, &m) != VK_SUCCESS) { CNT(p).ext_unnorm_variant_fail++; rc_all = -1; }
            else { if (st) pp->fv[slot].fm = m; else pp->fv[slot].vm = m; CNT(p).ext_unnorm_variants++; if (rc_all == 0) rc_all = 1; }
        }
        free(o);
    }
    if (rc_all < 0) { if (pp->fv[slot].vm) vkDestroyShaderModule(r->vk->device, pp->fv[slot].vm, NULL); if (pp->fv[slot].fm) vkDestroyShaderModule(r->vk->device, pp->fv[slot].fm, NULL); pp->fv[slot].vm = pp->fv[slot].fm = VK_NULL_HANDLE; }
    pp->fv[slot].rc = rc_all;
    return rc_all < 0 ? -1 : rc_all == 0 ? 0 : (int)slot + 1;
}


/* ---- fallback to a pre-built AIR-specialized fragment module (spec_fs.h) ---------------------------------------------------------------------------------------------------
 * Only reached when the draw's ORIGINAL VkPipeline could not be built. The specialized module is one more fragment-shader variant of the pipeline object (same slot table and
 * cache key bits as the unnormalized-sampler variants), so the original's cached failure does not hide it, and a failure of the variant is cached on its own key.
 * Returns 1 + slot, 0 = not applicable (counted by cause). Buffer0 is taken ONLY from the host mirror that the descriptor binds (host_valid, not GPU dirty): no guest-page fallback. */
/* One line per DISTINCT (pipeline, 52-byte config) of a draw the specialized path was asked about (independent of the g7-draw-cfg capture budgets, which a repeating matched config can use up):
 * result=matched / nomatch. These are exactly the configs a new table entry would have to cover. Process-wide, bounded (128 distinct), overflow counted. */
static void spec_cfg_note(const a64_pipe_t *pp, const uint8_t cfg[LAGFX_SPECFS_CFG_BYTES], bool matched) {
    static struct { uint32_t pso; uint8_t cfg[LAGFX_SPECFS_CFG_BYTES]; uint64_t draws; } seen[128]; static unsigned n, over;
    for (unsigned i = 0; i < n; i++) if (seen[i].pso == pp->ref && !memcmp(seen[i].cfg, cfg, LAGFX_SPECFS_CFG_BYTES)) {
        const uint64_t d = ++seen[i].draws;   /* per-config draw count: logged at every power of two (2, 4, 8, ...), so the frequency of an unmatched config is readable from the log */
        if ((d & (d - 1u)) == 0u) {
            char hx[2u * LAGFX_SPECFS_CFG_BYTES + 1u];
            for (unsigned k = 0; k < LAGFX_SPECFS_CFG_BYTES; k++) snprintf(hx + 2u * k, 3, "%02x", cfg[k]);
            LAGFX_WARN("g7-spec-cfg: pso=%u cfg=%s result=%s draws>=%llu", pp->ref, hx, matched ? "matched" : "nomatch", (unsigned long long)d);
        }
        return;
    }
    if (n == 128u) { if (!over++) LAGFX_WARN("g7-spec-cfg: more than 128 distinct (pipeline, config) pairs; further ones are not listed"); return; }
    seen[n].pso = pp->ref, memcpy(seen[n].cfg, cfg, LAGFX_SPECFS_CFG_BYTES), seen[n].draws = 1, n++;
    char hex[2u * LAGFX_SPECFS_CFG_BYTES + 1u];
    for (unsigned i = 0; i < LAGFX_SPECFS_CFG_BYTES; i++) snprintf(hex + 2u * i, 3, "%02x", cfg[i]);
    LAGFX_WARN("g7-spec-cfg: pso=%u cfg=%s result=%s", pp->ref, hex, matched ? "matched" : "nomatch");
}

/* RUNTIME specialization (air_spec.h): for a config the pre-built table does not cover (or a pipeline pair it was not built for). One more variant slot of the pipeline, identified by the
 * hash of its SPIR-V; the SPIR-V itself comes from the process-wide bounded cache (spec_rt.h), so the slot, not the cache, owns the VkShaderModule. 0 = not applicable (counted). */
static uint32_t spec_rt_variant(a64_run_t *r, lagfx_protocol_t *p, a64_pipe_t *pp, const uint8_t cfg[LAGFX_SPECFS_CFG_BYTES]) {
    uint64_t rid = 0;
    const int rc = pp->src.spec_fs(&pp->src, p, cfg, LAGFX_SPECFS_CFG_BYTES, &rid, NULL, NULL);
    if (rc == 0) { CNT(p).spec_rt_declined++; return 0; }
    if (rc < 0) { CNT(p).spec_rt_failed++; return 0; }
    for (uint32_t i = 0; i < pp->nfv; i++) if (pp->fv[i].spec == A64_SPEC_RT && pp->fv[i].rid == rid) { if (pp->fv[i].rc < 0) return 0u; CNT(p).spec_rt_hit++; return i + 1u; }
    if (pp->nfv >= A64_FS_VARIANTS) { CNT(p).spec_variant_full++; return 0; }
    uint8_t *spv = NULL; size_t sz = 0;
    if (pp->src.spec_fs(&pp->src, p, cfg, LAGFX_SPECFS_CFG_BYTES, &rid, &spv, &sz) != 1 || !spv) { CNT(p).spec_rt_failed++; free(spv); return 0; }
    /* the slot is taken BEFORE the module is checked: every refusal below leaves it as a failed slot (rc -1, no module), so the next draw with this module identity finds it in the loop above and neither
     * fetches the SPIR-V, re-checks it nor logs again (a refused module used to be fetched, checked and warned about on every draw) */
    const uint32_t slot = pp->nfv++;
    pp->fv[slot].vmask = pp->fv[slot].fmask = pp->fv[slot].swmask = 0, pp->fv[slot].ms = 0, pp->fv[slot].spec = A64_SPEC_RT, pp->fv[slot].rid = rid, pp->fv[slot].rc = -1, pp->fv[slot].vm = pp->fv[slot].fm = VK_NULL_HANDLE;
    if (!lagfx_a64_conform_spec_bindings(spv, sz, pp->src.bind, pp->src.n_bind)) { CNT(p).spec_rt_failed++; LAGFX_WARN("g7-spec-rt: pipeline_ref=%u: the specialized module's resources differ from the original's: not used", pp->ref); free(spv); return 0; }
    uint32_t caps = 0; const bool okc = lagfx_spv_required_caps_ex(spv, sz, &caps);
    if (!okc || (caps & ~r->vk->caps_enabled)) { CNT(p).spec_cap_rejected++; LAGFX_WARN("g7-spec-rt: pipeline_ref=%u: the specialized module needs a device capability that is not enabled (caps 0x%x): not used", pp->ref, caps); free(spv); return 0; }
    char rt_feat[768]; { struct lagfx_spv_feat sf; lagfx_spv_feat_scan(spv, sz, &sf); lagfx_spv_feat_format(&sf, rt_feat, sizeof rt_feat); }   /* before free: logged once the module is built */
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sz, .pCode = (const uint32_t *)(const void *)spv };
    VkShaderModule mod = VK_NULL_HANDLE;
    const VkResult vr = vkCreateShaderModule(r->vk->device, &ci, NULL, &mod);
    pp->fv[slot].fbytes = (uint32_t)sz;
    if (lagfx_a64_capture_xspv_on() && (pp->fv[slot].fspv = malloc(sz))) memcpy(pp->fv[slot].fspv, spv, sz);   /* the executed module, for the capture only (default: not kept) */
    free(spv);
    if (vr != VK_SUCCESS) { CNT(p).spec_rt_failed++; CNT(p).spec_module_failed++; return 0; }
    pp->fv[slot].fm = mod, pp->fv[slot].rc = 1;
    CNT(p).spec_rt_built++;
    LAGFX_WARN("g7-spec-rt-feat: pipeline_ref=%u id=%016llx %zu B %s", pp->ref, (unsigned long long)rid, sz, rt_feat);   /* the structure of the module that was really built (logging only) */
    LAGFX_WARN("g7-spec-rt: pipeline_ref=%u uses a runtime-specialized fragment module (%zu bytes, id %016llx) for a config the pre-built table does not cover, because the original pipeline could not be built", pp->ref, sz, (unsigned long long)rid);
    return slot + 1u;
}

static uint32_t spec_variant(a64_run_t *r, lagfx_protocol_t *p, a64_pipe_t *pp) {
    const bool tab_on = lagfx_specfs_enabled() && lagfx_specfs_n();
    const bool rt_on = pp->src.spec_fs && lagfx_specrt_enabled();
    if (!tab_on && !rt_on) return 0;
    const bool tab = tab_on && lagfx_specfs_pair_known(pp->src.vs_hash, pp->src.fs_hash);
    if (tab_on && !tab && pp->src.fs_name[0] && strstr(pp->src.fs_name, "A2Xghfc")) CNT(p).spec_pair_miss++;   /* counted only for the uber fragment function itself (another VS / another build of it) */
    if (!tab && !rt_on) return 0;
    /* the resource contract the module was verified against: fragment buffer 0 = SPIR-V binding 16 (see tools/spec-config, ledger 348) */
    bool c0 = false;
    for (uint32_t i = 0; i < pp->src.n_bind; i++) { const lagfx_a64_bind_t *b = &pp->src.bind[i]; if (b->kind == LAGFX_A64_BIND_BUFFER && b->stage == 1u && (tab ? b->binding == 16u : 1) && b->metal_index == 0) c0 = true; }
    const lagfx_a64_obj_t *o = A64_MAX_FB > 0 ? r->fb[0].b : NULL; const uint64_t off = r->fb[0].off;
    uint8_t cfg[LAGFX_SPECFS_CFG_BYTES];
    if (!c0 || !o || off > o->length || LAGFX_SPECFS_CFG_BYTES > o->length - off) { CNT(p).spec_cfg_unread++; return 0; }
    if (!o->map || !o->host_valid || o->gpu_dirty) { CNT(p).spec_cfg_dirty++; return 0; }   /* not the bytes the GPU will read, or the GPU wrote the buffer: never specialize on a guess */
    memcpy(cfg, o->map + off, sizeof cfg);
    const unsigned me = tab ? lagfx_specfs_match(cfg) : 0;
    if (tab) spec_cfg_note(pp, cfg, me != 0);
    if (!me) {
        if (tab) CNT(p).spec_cfg_nomatch++;
        return rt_on ? spec_rt_variant(r, p, pp, cfg) : 0;   /* no pre-built key: specialize at run time */
    }
    const unsigned m = lagfx_specfs_entry(me)->canon;   /* the slot is keyed by the module (entries with identical SPIR-V share it) */
    for (uint32_t i = 0; i < pp->nfv; i++) if (pp->fv[i].spec == m) { if (pp->fv[i].rc < 0) return 0u; CNT(p).spec_variant_hit++; return i + 1u; }
    if (pp->nfv >= A64_FS_VARIANTS) { CNT(p).spec_variant_full++; return 0; }   /* the pipeline key holds a 6-bit variant index (1..48 = slot + 1): counted apart from a real build failure */
    const lagfx_specfs_t *e = lagfx_specfs_entry(m);
    const uint32_t slot = pp->nfv++;
    pp->fv[slot].vmask = pp->fv[slot].fmask = pp->fv[slot].swmask = 0, pp->fv[slot].ms = 0, pp->fv[slot].spec = (uint8_t)m, pp->fv[slot].rid = 0, pp->fv[slot].rc = -1, pp->fv[slot].vm = pp->fv[slot].fm = VK_NULL_HANDLE;
    uint32_t caps = 0; const bool okc = lagfx_spv_required_caps_ex(e->spv, e->spv_bytes, &caps);
    if (!okc || (caps & ~r->vk->caps_enabled)) { CNT(p).spec_cap_rejected++; LAGFX_WARN("g7-spec-fs: module %s needs a device capability that is not enabled (caps 0x%x): not used", e->name, caps); return 0; }
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = e->spv_bytes, .pCode = e->spv };
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(r->vk->device, &ci, NULL, &mod) != VK_SUCCESS) { CNT(p).spec_module_failed++; return 0; }
    pp->fv[slot].fm = mod, pp->fv[slot].rc = 1;
    CNT(p).spec_built++;
    LAGFX_WARN("g7-spec-fs: pipeline_ref=%u uses the pre-built specialized fragment module %s (its masked config bytes matched) because the original pipeline could not be built", pp->ref, e->name);
    return slot + 1u;
}

/* The instance / base push-constant variant of a pipeline object (see a64_pipe_t::ibr): true = ready. Everything that can go wrong (no vertex SPIR-V, the rewrite does not apply, a capability the device lacks, no descriptor set layout
 * to rebuild the pipeline layout from, vkCreate* failing) is cached as "cannot" and the draw stays refused (counted fbf_ibr_refused). */
static bool ibr_variant(a64_run_t *r, lagfx_protocol_t *p, a64_pipe_t *pp) {
    if (pp->ibr.rc) return pp->ibr.rc > 0;
    pp->ibr.rc = -1;
    const lagfx_pipeline_desc_t *sd = &pp->src.desc;
    if (!sd->vertex_spv || sd->vertex_spv_bytes < 20u || (sd->vertex_spv_bytes & 3u)) { LAGFX_WARN("g7-fbf-ibr: pipe_ref=%u has no vertex SPIR-V: the push-constant variant cannot be made", pp->ref); return false; }
    if (r->vk->phys_props.limits.maxPushConstantsSize < LAGFX_IBR_PC_BYTES) return false;
    if (sd->layout != r->vk->empty_layout && !pp->src.dsl) { LAGFX_WARN("g7-fbf-ibr: pipe_ref=%u has a pipeline layout but no descriptor set layout to rebuild it from", pp->ref); return false; }
    uint32_t *o = NULL; size_t on = 0; char info[200];
    const int rr = lagfx_spv_variant_instbase(sd->vertex_spv, sd->vertex_spv_bytes / 4u, &o, &on, info, sizeof info);
    if (rr <= 0 || !o) { LAGFX_WARN("g7-fbf-ibr: pipe_ref=%u: %s", pp->ref, info); free(o); return false; }
    uint32_t caps = 0;
    if (!lagfx_spv_required_caps_ex(o, on * 4u, &caps) || (caps & ~r->vk->caps_enabled)) { LAGFX_WARN("g7-fbf-ibr: pipe_ref=%u: the rewritten module needs a device capability that is not enabled (0x%x)", pp->ref, caps); free(o); return false; }
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = on * 4u, .pCode = o };
    VkShaderModule vm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(r->vk->device, &ci, NULL, &vm) != VK_SUCCESS) { free(o); return false; }
    const VkPushConstantRange pcr = { .stageFlags = VK_SHADER_STAGE_VERTEX_BIT, .offset = 0, .size = LAGFX_IBR_PC_BYTES };
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = pp->src.dsl ? 1u : 0u, .pSetLayouts = pp->src.dsl ? &pp->src.dsl : NULL, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    VkPipelineLayout pl = VK_NULL_HANDLE;
    if (vkCreatePipelineLayout(r->vk->device, &pli, NULL, &pl) != VK_SUCCESS) { vkDestroyShaderModule(r->vk->device, vm, NULL); free(o); return false; }
    pp->ibr.spv = o, pp->ibr.words = on, pp->ibr.vm = vm, pp->ibr.pl = pl, pp->ibr.hash = lagfx_pipeline_spv_hash(o, on * 4u), pp->ibr.rc = 1;
    p->diag2.exec.fmt.fbf_ibr_variants++;
    LAGFX_LOG("g7-fbf-ibr: pipe_ref=%u vertex module rewritten for split draws (%s)", pp->ref, info);
    return true;
}

/* Everything a draw needs besides the vertex buffer: the VkPipeline of this primitive type (Metal 0 point, 1 line, 2 line strip, 3 triangle, 4 triangle strip =
 * the VkPrimitiveTopology values) bound in the open pass, and the descriptor set. False = draw skipped (counted). */
static bool prepare_pipeline(a64_run_t *r, lagfx_protocol_t *p, uint32_t prim) {
    LAGFX_SUB_GUARD(LAGFX_SUB_DESC);
    memset(&r->fsrun, 0, sizeof r->fsrun);
    if (prim > 4u) { CNT(p).prim_unsupported++; CNT(p).draws_skipped++; return false; }
    if (prim == 0u && r->pipe->src.no_point_size) { p->diag2.exec.pipe.point_no_size++; CNT(p).draws_skipped++; return false; }   /* Metal needs [[point_size]] too */
    bool msfetch = false;   /* framebuffer fetch of multisampled attachments: the shader needs a multisampled SubpassData type and a per-sample read (spv_msfetch.c) */
    if (r->ms.samples > 1u)
        for (uint32_t i = 0; i < r->pipe->src.n_bind; i++)
            if (r->pipe->src.bind[i].kind == LAGFX_A64_BIND_INPUT) msfetch = true;
    if (msfetch && !r->vk->have_sample_rate_shading) { p->diag2.exec.msaa.fbfetch_ms_refused++; p->diag2.exec.msaa.sample_shading_refused++; CNT(p).draws_skipped++; return false; }   /* no per-sample shading on this device: refused, counted */
    if (msfetch && !lagfx_vk_fetch_ms_capable(r->vk)) { p->diag2.exec.msaa.fbfetch_ms_refused++; p->diag2.exec.msaa.fbfetch_ms_no_local_read_ms++; CNT(p).draws_skipped++; return false; }   /* the device does not offer local reads of multisampled attachments (Vulkan 1.4 property): refused, counted */
    if (!lagfx_vk_fetch_capable(r->vk))   /* a pipeline that reads the attachments cannot run without the device feature */
        for (uint32_t i = 0; i < r->pipe->src.n_bind; i++)
            if (r->pipe->src.bind[i].kind == LAGFX_A64_BIND_INPUT) { p->diag2.exec.pipe.stub_fbfetch++, p->diag2.exec.pipe.stub_fbfetch_why[LAGFX_A64_FBF_NO_LOCAL_READ]++; CNT(p).draws_skipped++; return false; }
    VkFormat fmts[4] = { VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED };
    for (uint32_t i = 0; i < r->nslots && i < 4u; i++) if (r->rts[i]) fmts[i] = r->rts[i]->format;
    for (uint32_t i = 0; i < r->pipe->src.n_bind; i++) {   /* VUID-vkCmdDraw-format-07753: the numeric type of the attachment's format and the Sampled Type of the shader's input attachment must match */
        const lagfx_a64_bind_t *b = &r->pipe->src.bind[i];
        if (b->kind != LAGFX_A64_BIND_INPUT || b->metal_index < 0 || b->metal_index > 3 || !r->rts[b->metal_index]) continue;
        if ((int)b->ia_class != lagfx_fmtcap_class(r->rts[b->metal_index]->format)) { p->diag2.exec.fmt.fbf_class_mismatch++, CNT(p).draws_skipped++; return false; }
    }
    uint32_t alt = 0;   /* unnormalized-coordinates samplers in this draw: the shader USES that sample through them are rewritten (per OpSampledImage, spv_unnorm.c); a shader that never samples through them runs unchanged */
    {
        const uint32_t vmask = unnorm_mask(r, r->pipe, 0), fmask = unnorm_mask(r, r->pipe, 1);
        bool vbad = false; const uint32_t swmask = storage_swizzle_mask(r, r->pipe, &vbad);
        if (vbad) { CNT(p).ext_storage_img_why[4]++; CNT(p).draws_skipped++; return false; }   /* a surrogate bound to a vertex-stage storage binding: not rewritten */
        if (vmask | fmask | swmask | (uint32_t)msfetch) {
            int v = unnorm_variant(r, p, r->pipe, vmask, fmask, msfetch, swmask);
            if (v < 0) { if (!msfetch) CNT(p).ext_unnorm_skipped++; CNT(p).draws_skipped++; return false; }
            if (v == 0) { if (vmask | fmask) CNT(p).ext_unnorm_unused++; }
            else alt = (uint32_t)v << 4, (vmask | fmask) ? (void)CNT(p).ext_unnorm_lod0++ : (void)0;
        }
    }
    if (r->ibr_on && r->ibr_pc) {   /* the split of this draw needs the logical InstanceIndex / BaseInstance / BaseVertex: the vertex module that reads them from push constants (a vertex module already replaced by an unnormalized-sampler rewrite is not rebuilt: refused) */
        if (alt && r->pipe->fv[(alt >> 4) - 1u].vm) { p->diag2.exec.fmt.fbf_ibr_refused++, p->diag2.exec.fmt.fbf_split_unsupported++, CNT(p).draws_skipped++; return false; }
        if (!ibr_variant(r, p, r->pipe)) { p->diag2.exec.fmt.fbf_ibr_refused++, p->diag2.exec.fmt.fbf_split_unsupported++, CNT(p).draws_skipped++; return false; }
        alt |= A64_KEY_IBR;
    }
    bool pend = false;
    VkPipeline vp = pipeline_for(r, p, r->pipe, fmts, r->nslots, prim | alt, &pend);
    if (!vp && pend) { CNT(p).draws_skipped++; CNT(p).draws_deferred_pend++; return false; }   /* draws_deferred_pend: the part of draws_skipped that is NOT a loss (the exec is re-run) */   /* still compiling: this exec is thrown away at its end and re-run (counted there) */
    uint32_t run_sv = 0;   /* the pre-built / runtime specialized variant that supplied vp (0 = not that path) */
    if (!vp && !pend && alt == 0u && r->pf_refuse == PF_NONE) {   /* the original pipeline's Vulkan build failed (or a cached build failure; NOT uber-skip / quarantine / device lost / shape refusal / deadline): try the pre-built specialized fragment module for this draw's exact config */
        const uint32_t sv = spec_variant(r, p, r->pipe);
        if (sv) {
            bool spend = false;
            vp = pipeline_for(r, p, r->pipe, fmts, r->nslots, prim | (sv << 4), &spend);
            if (!vp && spend) { CNT(p).draws_skipped++; CNT(p).draws_deferred_pend++; return false; }
            if (vp) CNT(p).spec_draws++, run_sv = sv; else if (r->pipe->fv[sv - 1u].rc > 0) CNT(p).spec_build_failed++;
        }
    }
    if (!vp) { CNT(p).no_pipeline++, CNT(p).no_pipeline_why[2]++; CNT(p).draws_skipped++; if (!lagfx_pdesc_step_supported(&r->pipe->src.desc)) CNT(p).vtx_step_unsupported_draws++; if (lagfx_vk_render_backend(r->vk) == LAGFX_RENDER_LEGACY) p->diag2.exec.pipe.legacy_draws_dropped_pipe++; return false; }   /* 2: vkCreateGraphicsPipelines failed (now or earlier: failures are cached) */
    {   /* observation only: which fragment module this draw executes (capture fs_run=) */
        const a64_pipe_t *pp0 = r->pipe; const lagfx_pipeline_desc_t *pd0 = &pp0->src.desc;
        const uint32_t vi1 = run_sv ? run_sv : (alt ? alt >> 4 & 63u : 0u);   /* 1-based variant slot, 0 = the original module */
        if (vi1 && vi1 - 1u < pp0->nfv) {
            const uint8_t sp = pp0->fv[vi1 - 1u].spec;
            if (sp == A64_SPEC_RT) { r->fsrun.id = pp0->fv[vi1 - 1u].rid, r->fsrun.bytes = pp0->fv[vi1 - 1u].fbytes, r->fsrun.spv = pp0->fv[vi1 - 1u].fspv; snprintf(r->fsrun.src, sizeof r->fsrun.src, "rt"); }
            else if (sp) { const lagfx_specfs_t *se = lagfx_specfs_entry(sp); if (se) r->fsrun.id = lagfx_pipeline_spv_hash(se->spv, se->spv_bytes), r->fsrun.bytes = se->spv_bytes, r->fsrun.spv = se->spv; snprintf(r->fsrun.src, sizeof r->fsrun.src, "tbl:%s", se ? se->name : "?"); }
            else snprintf(r->fsrun.src, sizeof r->fsrun.src, "var");   /* unnormalized-sampler / msfetch / swizzle variant: the module is not retained */
        } else if (pd0->fragment_spv && pd0->fragment_spv_bytes) {
            r->fsrun.id = lagfx_pipeline_spv_hash(pd0->fragment_spv, pd0->fragment_spv_bytes), r->fsrun.bytes = pd0->fragment_spv_bytes, r->fsrun.spv = pd0->fragment_spv; snprintf(r->fsrun.src, sizeof r->fsrun.src, "orig");
        }
    }
    if (r->bound_vk != vp) {
        if (lagfx_translate_render_bind_vk_pipeline(&r->rs, vp, r->ibr_pc ? r->pipe->ibr.pl : r->pipe->src.desc.layout) != LAGFX_OK) { CNT(p).no_pipeline++, CNT(p).no_pipeline_why[3]++; CNT(p).draws_skipped++; return false; }   /* 3: recording the bind failed */
        r->bound_vk = vp;
    }
    if (!bind_descriptors(r, p, r->pipe)) { CNT(p).draws_skipped++; return false; }
    bool fetch = false;
    for (uint32_t i = 0; i < r->pipe->src.n_bind; i++) fetch |= r->pipe->src.bind[i].kind == LAGFX_A64_BIND_INPUT;
    if (fetch || r->last_fetch) {   /* same-pixel dependency inside the pass: earlier colour writes -> this draw's input-attachment read, and (after a reading draw) its read -> later writes */
        fetch_barrier(r);
        if (fetch) p->diag2.exec.pipe.fbfetch_draws++;
    }
    r->xd.draws++; r->xd.ref = r->pipe->ref; if (fetch) r->xd.fetch++;
    quar_note_draw(r, r->pipe);
    psus_note_draw(r, r->pipe);
    /* compared against the last OBSERVED state (not the last stored entry), so a full table does not over-count repeats of one pipeline */
    const int xd_changed = !r->xd.have_last || r->xd.last_ref != r->pipe->ref || r->xd.last_pass != r->xd.pass || r->xd.last_fetch != (uint8_t)fetch;
    r->xd.have_last = 1, r->xd.last_ref = r->pipe->ref, r->xd.last_pass = r->xd.pass, r->xd.last_fetch = (uint8_t)fetch;
    if (xd_changed && r->xd.nlog >= 24u) r->xd.nlog_dropped++;   /* the table is full: count the changes that could not be listed */
    if (xd_changed && r->xd.nlog < 24u) {   /* one entry per change of (pipeline, pass, fetch) in draw order */
        r->xd.log[r->xd.nlog].ref = r->pipe->ref, r->xd.log[r->xd.nlog].pass = r->xd.pass, r->xd.log[r->xd.nlog].draw = r->xd.draws, r->xd.log[r->xd.nlog].fetch = (uint8_t)fetch, r->xd.log[r->xd.nlog].pp = r->pipe;
        r->xd.log[r->xd.nlog].w = r->rt_w, r->xd.log[r->xd.nlog].h = r->rt_h, r->xd.log[r->xd.nlog].samples = r->rt ? r->rt->samples : 0; r->xd.nlog++;
    }
    if (r->rt) { r->xd.w = r->rt_w; r->xd.h = r->rt_h; r->xd.samples = r->rt->samples; }
    r->last_fetch = fetch;
    return true;
}

static void pass_end(a64_run_t *r) {
    if (r->rendering) {
        lagfx_translate_render_end(&r->rs);
        if (r->wrote_storage) {   /* fragment storage-image writes are not covered by the colour attachment barrier of target_end */
            VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
            vkCmdPipelineBarrier(lagfx_a64_res_cmdbuf(r->x), VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        }
        r->wrote_storage = false;
        for (uint32_t i = 0; i < r->nslots && i < 4u; i++) if (r->rts[i]) lagfx_a64_res_target_end(r->x, r->rts[i]);   /* COLOR_ATTACHMENT_OPTIMAL -> GENERAL + barrier: a following blit / pass sees the result */
        lagfx_a64_msaa_pass_end(r->p, r->x, &r->ms);   /* resolve targets back to GENERAL; the copy of a 1x-fallback attachment */
        if (r->dsobj) lagfx_a64_res_ds_end(r->x, r->dsobj);
        if (r->nan_pass) lagfx_a64_nan_pass_close(r->nan);   /* NaN attribution: the copy of the float colour targets, recorded at the same place as the capture's post copies */
        if (r->cap_pass) lagfx_a64_cap_pass_close(r->cap);   /* capture: post copies + bound resources, recorded after the attachments are back in GENERAL */
    }
    r->cap_pass = false, r->nan_pass = false;
    r->dsobj = NULL, r->ds_dfmt = r->ds_sfmt = VK_FORMAT_UNDEFINED;
    r->pass_open = r->rendering = false, r->last_fetch = false;
    memset(r->rts, 0, sizeof r->rts), r->nslots = 0;
    r->rt = NULL, r->pipe = NULL, r->pipe_req_ref = 0, r->pipe_set = r->pipe_failed = false, r->bound_vk = VK_NULL_HANDLE;
}

#define R32(o) lagfx_le32(rec + (o))
#define R16(o) ((uint32_t)rec[(o)] | (uint32_t)rec[(o) + 1] << 8)
static double rd_f64(const uint8_t *b) { uint64_t u = lagfx_le64(b); double d; memcpy(&d, &u, 8); return d; }


static bool dup_of_color(const a64_run_t *r, const lagfx_a64_obj_t *o) {
    for (uint32_t q = 0; q < 4u; q++) if (r->rts[q] == o) return true;
    return false;
}

/* EXACT-mode whole-pass rejection (arm64_msaa.h): undoes whatever begin_pass has begun so far (attachment layouts back to GENERAL, resolve targets, depth / stencil), records NO
 * rendering for the pass (no load / clear op is ever executed), counts ms_pass_refused with the reason. The following records of the pass find no target and draw nothing. */
static void reject_pass(a64_run_t *r, lagfx_protocol_t *p, lagfx_a64_obj_t *ds_begun, const char *what, int idx, const char *why, uint32_t ref) {
    lagfx_a64_msaa_veto_t v; memset(&v, 0, sizeof v);
    if (idx >= 0) snprintf(v.what, sizeof v.what, "%s%d", what, idx); else snprintf(v.what, sizeof v.what, "%s", what);
    v.why = why, v.ref = ref;
    for (uint32_t q = 0; q < 4u; q++) if (r->rts[q]) lagfx_a64_res_target_end(r->x, r->rts[q]);
    lagfx_a64_msaa_pass_abort(r->x, &r->ms);
    if (ds_begun) lagfx_a64_res_ds_end(r->x, ds_begun);
    memset(r->rts, 0, sizeof r->rts), r->nslots = 0, r->ms.samples = 0;
    lagfx_a64_msaa_reject(p, &v);
    CNT(p).no_target++, CNT(p).no_target_pass++; tag_partial(p, 26);
}

/* tag 26 (inner opcode 0x1a): the 584-byte pass descriptor, parsed by the existing lagfx_parse_render_pass_descriptor (render_pass.c). Up to four colour
 * attachments (by original slot) and one depth / stencil texture are rendered to; begin/end of the dynamic rendering go through the existing render encoder
 * (translate/render_encoder.c). */
static void begin_pass(a64_run_t *r, lagfx_protocol_t *p, const uint8_t *rec, uint32_t n) {
    pass_end(r);
    LAGFX_SUB_VOID(LAGFX_SUB_SYNC, lagfx_a64_res_sync_linear(r->x));   /* linear textures whose buffer changed since the last pull: copied now, outside any pass */
    CNT(p).passes++;
    r->xd.pass++;
    r->pass_open = true;                        /* even without a usable target: the following tags belong to this pass */
    memset(r->vb, 0, sizeof r->vb);
    memset(&r->region, 0, sizeof r->region);
    reset_frag_tables(r);
    r->ms.samples = 0;
    lagfx_render_pass_full_desc_t d;
    if (n < LAGFX_RENDER_PASS_WIRE_SIZE || lagfx_parse_render_pass_descriptor(rec, n, &d) != 0) { CNT(p).bad_rec++; tag_unsup(p, 26); return; }
    {   /* a new encoder: Metal's defaults for everything the depth / stencil / raster records set */
        memset(&r->es, 0, sizeof r->es);
        lagfx_a64_dss_default(&r->es.dss);
        r->es.dirty = true;
    }
    bool strict = false;   /* EXACT mode and a multisampled attachment named: all-or-nothing pass (arm64_msaa.h) */
    lagfx_a64_msaa_look_t look;   /* the objects the descriptor names, looked up once */
    {
        lagfx_a64_msaa_veto_t veto;
        if (!lagfx_a64_msaa_pass_gate(p, r->x, &r->ms, &d, vk_core13(r->vk), &look, &strict, &veto)) { lagfx_a64_msaa_reject(p, &veto); CNT(p).no_target++, CNT(p).no_target_pass++; tag_partial(p, 26); return; }
    }
    /* colour attachments by their ORIGINAL slot (the fragment output location); up to 4. The SAME mirror object a blit / sync / write-back of this exec
     * resolves for the ref. A slot whose target cannot be built is left unused (and counted), the others still render. */
    VkRenderingAttachmentInfo ca[4];
    memset(ca, 0, sizeof ca);
    for (int k = 0; k < 4; k++) ca[k] = (VkRenderingAttachmentInfo){ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = VK_NULL_HANDLE,
        .imageLayout = lagfx_vk_fetch_layout(r->vk), .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE };
    lagfx_a64_obj_t *first = NULL;
    uint32_t fw = 0, fh = 0, nslots = 0;
    uint32_t cap_load[4] = {0}; double cap_clear[4][4]; memset(cap_clear, 0, sizeof cap_clear);
    uint32_t cap_refs[LAGFX_RENDER_PASS_MAX_COLOR_ATTACHMENTS + 1u], ncap_refs = 0;
    if (r->cap) { for (uint32_t k = 0; k < d.color_attachment_count && k < LAGFX_RENDER_PASS_MAX_COLOR_ATTACHMENTS; k++) cap_refs[ncap_refs++] = d.colors[k].texture_ref; cap_refs[ncap_refs++] = d.depth_texture_ref; }
    const bool capw = r->cap && lagfx_a64_cap_pass_wanted_focus(r->cap, cap_refs, ncap_refs, d.color_attachment_count && look.c[0] ? look.c[0]->width : 0u, d.color_attachment_count && look.c[0] ? look.c[0]->height : 0u);
    lagfx_a64_exec_trace("pass", "colour_attachments=%u first_ref=%u depth_ref=%u captured=%d", d.color_attachment_count, d.color_attachment_count ? d.colors[0].texture_ref : 0u, d.depth_texture_ref, capw ? 1 : 0);
    if (capw) {   /* capture: contents BEFORE the pass, copied while the attachments are still in GENERAL (nothing is recorded otherwise) */
        for (uint32_t k = 0; k < d.color_attachment_count && k < LAGFX_RENDER_PASS_MAX_COLOR_ATTACHMENTS; k++)
            if (d.colors[k].slot < 4u) lagfx_a64_cap_pre(r->cap, look.c[k]);
    }
    if (r->nan) {   /* NaN attribution: a float target that is loaded without any earlier write is copied BEFORE the pass (the attachment is still in GENERAL here) */
        for (uint32_t k = 0; k < d.color_attachment_count && k < LAGFX_RENDER_PASS_MAX_COLOR_ATTACHMENTS; k++)
            if (d.colors[k].slot < 4u && look.c[k]) lagfx_a64_nan_pre(r->nan, look.c[k], d.colors[k].load_action);
    }
    for (uint32_t k = 0; k < d.color_attachment_count && k < LAGFX_RENDER_PASS_MAX_COLOR_ATTACHMENTS; k++) {
        uint32_t slot = d.colors[k].slot;
        if (slot >= 4u) { if (strict) { reject_pass(r, p, NULL, "colour", (int)slot, "slot_out_of_range", d.colors[k].texture_ref); return; } CNT(p).extra_attach_ignored++; continue; }
        lagfx_a64_obj_t *t = look.c[k];
        if (look.lin[k]) CNT(p).obj_unsupported_linear++;      /* a type 8/9 render target the mirror could not build */
        if (strict && (!t || t->kind != LAGFX_A64_TEXTURE)) { reject_pass(r, p, NULL, "colour", (int)slot, "texture_missing", d.colors[k].texture_ref); return; }
        if (!t || t->kind != LAGFX_A64_TEXTURE) { CNT(p).no_target++, CNT(p).no_target_pass++; if (!t) lagfx_a64_msaa_note_missing(p, r->x, d.colors[k].texture_ref); continue; }
        if (strict && !lagfx_a64_msaa_attach_ok(p, t)) { reject_pass(r, p, NULL, "colour", (int)slot, "host_sample_count_differs", d.colors[k].texture_ref); return; }
        if (!lagfx_a64_msaa_attach_ok(p, t)) { CNT(p).no_target++, CNT(p).no_target_pass++; continue; }   /* exact mode: never render into an image whose host sample count is not the guest's */
        if (strict && first && lagfx_a64_msaa_obj_samples(t) != r->ms.samples) { reject_pass(r, p, NULL, "colour", (int)slot, "mixed_sample_counts", d.colors[k].texture_ref); return; }
        if (first && lagfx_a64_msaa_obj_samples(t) != r->ms.samples) { CNT(p).extra_attach_ignored++; p->diag2.exec.msaa.attach_mixed_ignored++; continue; }   /* one sample count per pass (Vulkan: every attachment equals rasterizationSamples) */
        uint32_t load = d.colors[k].load_action;   /* MTLLoadAction: 0 DontCare, 1 Load, 2 Clear */
        const int dcm = lagfx_color_dontcare_mode();
        VkAttachmentLoadOp lop = lagfx_color_load_op(load, dcm);   /* DontCare stays DONT_CARE unless LAGFX_COLOR_DONTCARE_LOAD=1 (LOAD) / 2 (CLEAR 0); color_load_op.h */
        VkClearValue cv;
        memset(&cv, 0, sizeof cv);
        if (lop == VK_ATTACHMENT_LOAD_OP_CLEAR && load == 2u) lagfx_fmtcap_clear_color(t->format, d.colors[k].clear_color, &cv.color);   /* the union member follows the format's numeric class (S04); a DontCare turned CLEAR (mode 2) keeps the zero value */
        if (dcm && load == 0u) { static _Atomic uint32_t once; if (atomic_exchange(&once, 1u) == 0u) LAGFX_WARN("color-load: DontCare attachments are mapped to %s (LAGFX_COLOR_DONTCARE_LOAD=%d); first: slot %u ref %u", dcm == 1 ? "LOAD" : "CLEAR(0)", dcm, (unsigned)slot, (unsigned)d.colors[k].texture_ref); }
        VkImageView view; uint32_t w, h;
        if (!(t->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) p->diag2.exec.fmt.target_not_attachable++;   /* the device cannot render to this format (counted: not a silent no_target) */
        lagfx_a64_res_target_mode(r->x, lop == VK_ATTACHMENT_LOAD_OP_LOAD ? 1 : 2);   /* dirty-row write-back: a Load attachment is written only where the draws' scissors reach; Clear / DontCare write the whole render area */
        const bool tb_ok = LAGFX_SUB_CALL(LAGFX_SUB_SYNC, lagfx_a64_res_target_begin(r->x, t, &view, &w, &h));
        lagfx_a64_res_target_mode(r->x, 0);
        if (!tb_ok) { if (strict) { reject_pass(r, p, NULL, "colour", (int)slot, "target_begin_failed", d.colors[k].texture_ref); return; } CNT(p).no_target++, CNT(p).no_target_pass++; continue; }   /* layout GENERAL -> COLOR_ATTACHMENT_OPTIMAL */
        if (!lagfx_a64_res_target_level(r->x, t, d.colors[k].level, d.colors[k].slice, &view, &w, &h)) {   /* the pass names a mip level / array slice: that is the attachment (and its extent), not level 0 of the image */
            lagfx_a64_res_target_end(r->x, t); if (strict) { reject_pass(r, p, NULL, "colour", (int)slot, "level_slice_unsupported", d.colors[k].texture_ref); return; } CNT(p).no_target++, CNT(p).no_target_pass++; continue; }
        if (first && (w != fw || h != fh)) { lagfx_a64_res_target_end(r->x, t); if (strict) { reject_pass(r, p, NULL, "colour", (int)slot, "extent_mismatch", d.colors[k].texture_ref); return; } CNT(p).extra_attach_ignored++; continue; }   /* one render area for all attachments */
        bool dup = false;
        for (uint32_t q = 0; q < 4u; q++) dup |= r->rts[q] == t;
        if (dup) { lagfx_a64_res_target_end(r->x, t); if (strict) { reject_pass(r, p, NULL, "colour", (int)slot, "duplicate_attachment", d.colors[k].texture_ref); return; } CNT(p).extra_attach_ignored++; continue; }   /* the same image twice is not a valid attachment set */
        if (!first) first = t, fw = w, fh = h, r->ms.samples = lagfx_a64_msaa_obj_samples(t);
        r->rts[slot] = t, r->rt_lv[slot] = d.colors[k].level, r->rt_sl[slot] = d.colors[k].slice;
        cap_load[slot] = load; for (int c = 0; c < 4; c++) cap_clear[slot][c] = d.colors[k].clear_color[c];
        ca[slot].imageView = view, ca[slot].imageLayout = lagfx_a64_res_target_layout(r->x, t), ca[slot].loadOp = lop, ca[slot].storeOp = VK_ATTACHMENT_STORE_OP_STORE, ca[slot].clearValue = cv;
        {   /* multisampled texture: store action / resolve texture (arm64_msaa.c); a plain texture keeps STORE (a resolve action on it is counted) */
            const lagfx_a64_obj_t *att[4] = { r->rts[0], r->rts[1], r->rts[2], r->rts[3] };
            lagfx_a64_msaa_color(p, r->x, &r->ms, slot, slot, t, d.colors[k].store_action, d.colors[k].resolve_texture_ref, d.colors[k].resolve_level || d.colors[k].resolve_slice, att, &ca[slot]);
            if (strict && r->ms.fail) { reject_pass(r, p, NULL, "resolve", (int)slot, r->ms.fail, d.colors[k].resolve_texture_ref); return; }   /* a resolve the store action requires could not be set up */
        }
        if (slot + 1u > nslots) nslots = slot + 1u;
        if (slot > 0u) CNT(p).multi_attach++;
    }
    /* depth / stencil attachment: one mirror texture of a depth, stencil or combined format. A combined texture is attached with both aspects whichever the pass
     * names (an aspect the pass does not name is loaded and stored, i.e. left alone). Store actions are not honoured (set later by tags 105 / 120): the attachment
     * is always stored, which only ever keeps more than Metal would. Anything else is counted and the pass runs without depth / stencil. */
    VkRenderingAttachmentInfo dai = {0}, sai = {0};
    lagfx_a64_obj_t *dso = NULL;
    VkImageView dview = VK_NULL_HANDLE; uint32_t dw = 0, dh = 0;
    if (d.has_depth || d.has_stencil) {
        uint32_t dref = d.has_depth ? d.depth_texture_ref : 0u, sref = d.has_stencil ? d.stencil_texture_ref : 0u;
        lagfx_a64_obj_t *o = NULL;
        if (strict && !vk_core13(r->vk)) { reject_pass(r, p, NULL, "depth", -1, "no_depth_stencil_support", dref ? dref : sref); return; }
        if (!vk_core13(r->vk)) { CNT(p).ds_no_device_support++; p->diag2.exec.pipe.stub_depth_stencil++; }
        else {
            o = look.ds;
            if (!o) lagfx_a64_msaa_note_missing(p, r->x, dref ? dref : sref);
            else if (!lagfx_a64_msaa_attach_ok(p, o)) o = NULL;   /* counted below as ds_attach_unsupported */
            if (strict && (!o || o->kind != LAGFX_A64_TEXTURE || !o->ds_aspects || (dref && !(o->ds_aspects & 1u)) || (!dref && !(o->ds_aspects & 2u)) || (dref && sref && sref != dref) || (dref && d.depth_level))) { reject_pass(r, p, NULL, dref ? "depth" : "stencil", -1, "depth_stencil_texture_unusable", dref ? dref : sref); return; }
            if (!o || o->kind != LAGFX_A64_TEXTURE || !o->ds_aspects || (dref && !(o->ds_aspects & 1u)) || (!dref && !(o->ds_aspects & 2u))) { CNT(p).ds_attach_unsupported++; o = NULL; }
            else if (dref && sref && sref != dref) { CNT(p).ds_split_ignored++; }   /* the stencil lives in another texture: only the depth one is attached */
            else if (dref && d.depth_level) { CNT(p).ds_attach_unsupported++; o = NULL; }
        }
        if (o && LAGFX_SUB_CALL(LAGFX_SUB_SYNC, lagfx_a64_res_ds_begin(r->x, o, &dview, &dw, &dh))) {
            if (strict && ((first && (dw < fw || dh < fh)) || dup_of_color(r, o))) { reject_pass(r, p, o, dref ? "depth" : "stencil", -1, "extent_or_duplicate", dref ? dref : sref); return; }
            if (strict && first && lagfx_a64_msaa_obj_samples(o) != r->ms.samples) { reject_pass(r, p, o, dref ? "depth" : "stencil", -1, "mixed_sample_counts", dref ? dref : sref); return; }
            if ((first && (dw < fw || dh < fh)) || dup_of_color(r, o)) { CNT(p).ds_attach_unsupported++; CNT(p).extra_attach_ignored++; }   /* attachments must cover the render area */
            else if (first && lagfx_a64_msaa_obj_samples(o) != r->ms.samples) { CNT(p).ds_attach_unsupported++; p->diag2.exec.msaa.ds_mismatch_ignored++; }   /* depth / stencil and colour of one pass share one sample count */
            else {
                dso = o;
                if (!first) r->ms.samples = lagfx_a64_msaa_obj_samples(o);   /* a depth-only multisampled pass */
            }
        } else if (o) { if (strict) { reject_pass(r, p, NULL, dref ? "depth" : "stencil", -1, "ds_begin_failed", dref ? dref : sref); return; } CNT(p).ds_attach_unsupported++; }
    }
    if (!first && !dso) { CNT(p).no_target++, CNT(p).no_target_pass++; tag_partial(p, 26); return; }
    if (dso) {
        const bool want_d = d.has_depth && d.depth_texture_ref && (dso->ds_aspects & 1u), want_s = d.has_stencil && d.stencil_texture_ref == (want_d ? d.depth_texture_ref : d.stencil_texture_ref) && (dso->ds_aspects & 2u);
        dai = (VkRenderingAttachmentInfo){ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dview, .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
        sai = dai;
        if (want_d) {
            double cd = d.depth_clear_value;
            dai.loadOp = d.depth_load_action == 2u ? VK_ATTACHMENT_LOAD_OP_CLEAR : d.depth_load_action == 1u ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            dai.clearValue.depthStencil.depth = cd >= 1.0 ? 1.0f : cd > 0.0 ? (float)cd : 0.0f;   /* Metal clamps the clear depth to [0, 1] (also maps NaN to 0) */
        }
        if (want_s) {
            sai.loadOp = d.stencil_load_action == 2u ? VK_ATTACHMENT_LOAD_OP_CLEAR : d.stencil_load_action == 1u ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            sai.clearValue.depthStencil.stencil = d.stencil_clear_value;
        }
        if (!first) { fw = dw, fh = dh; }
        if (r->ms.samples > 1u && !lagfx_a64_msaa_ds_resolve(p, r->x, &r->ms, &d, dso, &dai, &sai) && strict && r->ms.fail) {   /* depth / stencil resolve the store action asks for (the gate already vetted it in exact mode) */
            lagfx_a64_res_ds_end(r->x, dso);
            reject_pass(r, p, dso, "depth", -1, r->ms.fail, d.depth_texture_ref ? d.depth_texture_ref : d.stencil_texture_ref); return;
        }
    }
    if (!first) {   /* depth / stencil only: one unused colour slot keeps the pipeline and rendering-info counts consistent */
        nslots = 1u;
        CNT(p).ds_depth_only_passes++;
    }
    r->nslots = nslots;
    VkFormat cfmt[4] = { VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED };   /* the legacy backend (VkRenderPass) needs the formats the infos do not carry */
    for (uint32_t q = 0; q < 4u; q++) if (r->rts[q]) cfmt[q] = r->rts[q]->format;
    r->rs.legacy_refuse = 0;
    if (LAGFX_SUB_CALL(LAGFX_SUB_FB, lagfx_translate_render_begin_fmt(r->vk, &r->rs, lagfx_a64_res_cmdbuf(r->x), first ? first->img : dso->img, fw, fh, ca, nslots,
                                         dso && (dso->ds_aspects & 1u) ? &dai : NULL, dso && (dso->ds_aspects & 2u) ? &sai : NULL,
                                         cfmt, dso ? dso->format : VK_FORMAT_UNDEFINED, r->ms.samples > 1u ? r->ms.samples : 1u)) != LAGFX_OK) {
        for (uint32_t q = 0; q < 4u; q++) if (r->rts[q]) lagfx_a64_res_note_pass_refused(r->x, r->rts[q]), lagfx_a64_res_target_end(r->x, r->rts[q]);
        lagfx_a64_msaa_pass_abort(r->x, &r->ms);
        if (dso) lagfx_a64_res_ds_end(r->x, dso);
        memset(r->rts, 0, sizeof r->rts), r->nslots = 0;
        if (r->rs.legacy_refuse && r->rs.legacy_refuse < LAGFX_LR__COUNT) p->diag2.exec.pipe.legacy_begin_why[r->rs.legacy_refuse]++;   /* per cause: which shape the VkRenderPass backend could not begin */
        if (strict) { lagfx_a64_msaa_veto_t v; memset(&v, 0, sizeof v); snprintf(v.what, sizeof v.what, "pass"), v.why = "render_begin_failed"; lagfx_a64_msaa_reject(p, &v); }
        CNT(p).no_target++, CNT(p).no_target_pass++; tag_partial(p, 26); return;
    }
    if (dso) {
        r->dsobj = dso;
        r->ds_dfmt = (dso->ds_aspects & 1u) ? dso->format : VK_FORMAT_UNDEFINED, r->ds_sfmt = (dso->ds_aspects & 2u) ? dso->format : VK_FORMAT_UNDEFINED;
        CNT(p).ds_passes++;
    }
    r->rendering = true, r->rt = first, r->rt_w = fw, r->rt_h = fh;
    {   /* LOG ONLY: the pass descriptor's own render-target size / array length (+0x238 / +0x240 / +0x230) next to the attachment actually used (ledger 537/538: these fields are ignored; no Apple oracle says that is right). One line per distinct combination, at most 24; no decision uses them. */
        static struct { uint64_t w, h, a; uint32_t fw, fh, lv, sl, ncol; } seen[24]; static unsigned ns, dropped; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
        const uint32_t lv0 = d.colors[0].level, sl0 = d.colors[0].slice;
        int fresh = 0;
        pthread_mutex_lock(&mu);
        { unsigned i = 0; for (; i < ns; i++) if (seen[i].w == d.render_target_width && seen[i].h == d.render_target_height && seen[i].a == d.render_target_array_length && seen[i].fw == fw && seen[i].fh == fh && seen[i].lv == lv0 && seen[i].sl == sl0 && seen[i].ncol == nslots) break;
          if (i == ns && ns < 24u) { seen[ns].w = d.render_target_width, seen[ns].h = d.render_target_height, seen[ns].a = d.render_target_array_length, seen[ns].fw = fw, seen[ns].fh = fh, seen[ns].lv = lv0, seen[ns].sl = sl0, seen[ns].ncol = nslots; ns++; fresh = 1; } else if (i == ns) { dropped++; if (dropped == 1u || (dropped & (dropped - 1u)) == 0u) LAGFX_LOG("g7-pass-rtfields: table full (24 combinations), %u new combination(s) NOT recorded so far", dropped); } }
        pthread_mutex_unlock(&mu);
        if (fresh) LAGFX_LOG("g7-pass-rtfields: task=%u pass=%llu swap_events=%llu colour0 ref=%u mapping=%u | descriptor render_target %llux%llu array %llu | attachment used %ux%u (colour0 level %u slice %u, slots %u) | %s", (unsigned)r->task->id, (unsigned long long)CNT(p).passes, (unsigned long long)p->diag2.exec.run.swap_events, (unsigned)d.colors[0].texture_ref, (unsigned)(r->rts[0] && r->rts[0]->ms ? r->rts[0]->mapping : 0u),
                             (unsigned long long)d.render_target_width, (unsigned long long)d.render_target_height, (unsigned long long)d.render_target_array_length, fw, fh, lv0, sl0, nslots,
                             (d.render_target_width == fw && d.render_target_height == fh) ? "same size as the attachment" : (!d.render_target_width && !d.render_target_height) ? "descriptor size is zero (not set)" : "DIFFERENT from the attachment");
    }
    if (first && lagfx_vk_render_backend(r->vk) == LAGFX_RENDER_LEGACY)
        for (uint32_t q = 0; q < nslots && q < 4u; q++) if (!r->rts[q]) { p->diag2.exec.pipe.legacy_gap_passes++; break; }   /* an unused colour slot, kept in place */
    for (uint32_t k = 0; k < d.color_attachment_count && k < LAGFX_RENDER_PASS_MAX_COLOR_ATTACHMENTS && k < 2u; k++)   /* idle-gap diagnostics: logged only in the window after a gap, one relaxed load otherwise */
        lagfx_gap_note_pass(d.colors[k].texture_ref, d.colors[k].slot, d.colors[k].load_action, d.colors[k].store_action, d.colors[k].clear_color, fw, fh, d.color_attachment_count);
    if (r->ms.samples > 1u) p->diag2.exec.msaa.ms_passes++;
    if (r->cap) {
        lagfx_a64_cap_att_in_t ai[4]; uint32_t na = 0;
        for (uint32_t k = 0; k < 4u; k++) if (r->rts[k]) { memset(&ai[na], 0, sizeof ai[na]); ai[na].o = r->rts[k], ai[na].slot = k, ai[na].load = cap_load[k]; for (int c = 0; c < 4; c++) ai[na].clear[c] = (float)cap_clear[k][c]; na++; }
        lagfx_a64_cap_pass_in_t pi = { .w = fw, .h = fh, .depth = dso && (dso->ds_aspects & 1u), .stencil = dso && (dso->ds_aspects & 2u), .depth_ref = d.depth_texture_ref, .depth_vkfmt = dso ? (uint32_t)dso->format : 0u,
            .depth_load = d.depth_load_action, .stencil_load = d.stencil_load_action, .stencil_clear = d.stencil_clear_value, .depth_clear = (float)d.depth_clear_value };
        if (capw) lagfx_a64_cap_pass_open(r->cap, &pi, ai, na), r->cap_pass = true;
    }
    if (r->nan) {
        lagfx_a64_cap_att_in_t ni[4]; uint32_t nn = 0;
        for (uint32_t k = 0; k < 4u; k++) if (r->rts[k]) { memset(&ni[nn], 0, sizeof ni[nn]); ni[nn].o = r->rts[k], ni[nn].slot = k, ni[nn].load = cap_load[k]; for (int c = 0; c < 4; c++) ni[nn].clear[c] = (float)cap_clear[k][c]; nn++; }
        lagfx_a64_nan_pass_open(r->nan, (uint64_t)CNT(p).passes, ni, nn), r->nan_pass = true;
    }
    memcpy(r->rsnap.ca, ca, sizeof ca), r->rsnap.dai = dai, r->rsnap.sai = sai, r->rsnap.img = first ? first->img : dso->img;
    r->rsnap.has_d = dso && (dso->ds_aspects & 1u), r->rsnap.has_s = dso && (dso->ds_aspects & 2u);
    tag_done(p, 26);
}

static void set_pipeline(a64_run_t *r, lagfx_protocol_t *p, const uint8_t *rec, uint32_t n) {
    if (n < 4u) { CNT(p).bad_rec++; tag_unsup(p, 116); return; }
    a64_pipe_t *pp = pipeline_current(r, p, R32(0));
    r->pipe_set = r->pipe_failed = false, r->pipe = NULL, r->pipe_req_ref = R32(0);     /* Apple: Metal crashes on a missing pipeline, and on drawing without one */
    if (!pp) { r->pipe_failed = true; tag_partial(p, 116); return; }
    r->pipe = pp, r->pipe_set = true;        /* the VkPipeline is built and bound at the draw (it depends on the primitive type) */
    tag_done(p, 116);
}

static bool draw_ready(a64_run_t *r, lagfx_protocol_t *p) {
    if (!r->pipe_set || !r->pipe) { CNT(p).no_pipeline++, CNT(p).no_pipeline_why[r->pipe_failed ? 1 : 0]++; CNT(p).draws_skipped++; return false; }   /* Apple: no pipeline, no draw (why: 0 none set in this pass, 1 tag 116's pipeline did not resolve) */
    if (r->pipe->src.tile) { p->diag2.exec.tile.draws_ignored++; CNT(p).draws_skipped++; return false; }   /* a tile pipeline draws nothing */
    if (!r->rendering) { CNT(p).no_target++, CNT(p).no_target_draw++; CNT(p).draws_skipped++; return false; }
    return true;
}

/* Metal MTLCompareFunction / MTLStencilOperation and the Vulkan enums share one numbering (0..7), but the mapping is spelled out so a change on either side
 * cannot slip through unnoticed. */
static VkCompareOp vk_cmp(uint32_t m) {
    switch (m) {
    case LAGFX_MTL_CMP_NEVER: return VK_COMPARE_OP_NEVER;
    case LAGFX_MTL_CMP_LESS: return VK_COMPARE_OP_LESS;
    case LAGFX_MTL_CMP_EQUAL: return VK_COMPARE_OP_EQUAL;
    case LAGFX_MTL_CMP_LESS_EQUAL: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case LAGFX_MTL_CMP_GREATER: return VK_COMPARE_OP_GREATER;
    case LAGFX_MTL_CMP_NOT_EQUAL: return VK_COMPARE_OP_NOT_EQUAL;
    case LAGFX_MTL_CMP_GREATER_EQUAL: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    default: return VK_COMPARE_OP_ALWAYS;
    }
}
static VkStencilOp vk_sop(uint32_t m) {
    switch (m) {
    case LAGFX_MTL_STENCIL_ZERO: return VK_STENCIL_OP_ZERO;
    case LAGFX_MTL_STENCIL_REPLACE: return VK_STENCIL_OP_REPLACE;
    case LAGFX_MTL_STENCIL_INC_CLAMP: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
    case LAGFX_MTL_STENCIL_DEC_CLAMP: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
    case LAGFX_MTL_STENCIL_INVERT: return VK_STENCIL_OP_INVERT;
    case LAGFX_MTL_STENCIL_INC_WRAP: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
    case LAGFX_MTL_STENCIL_DEC_WRAP: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
    default: return VK_STENCIL_OP_KEEP;
    }
}

/* Records the encoder state a draw depends on that is not in the VkPipeline (all of it dynamic): cull mode, winding, depth bias, and, with a depth / stencil
 * attachment in the pass, the depth test / write / compare and the stencil test, operations, masks and reference of both faces. Only when something changed
 * since the last draw of the pass. Winding: the viewport is flipped (negative height) to give Metal's y-up clip space, and Vulkan decides the facing from the
 * final window coordinates, so on-screen clockwise (Metal's default, 0) is VK_FRONT_FACE_CLOCKWISE. */
static void apply_encoder_state(a64_run_t *r, lagfx_protocol_t *p) {
    if (!r->es.dirty || !vk_core13(r->vk)) return;
    VkCommandBuffer cb = lagfx_a64_res_cmdbuf(r->x);
    r->vk->eds.cull(cb, r->es.cull == 1u ? VK_CULL_MODE_FRONT_BIT : r->es.cull == 2u ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
    r->vk->eds.front_face(cb, r->es.winding == 1u ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE);
    float clamp = r->es.bias[2];
    if (clamp != 0.0f && !r->vk->have_depth_bias_clamp) { clamp = 0.0f; CNT(p).bias_clamp_dropped++; }
    vkCmdSetDepthBias(cb, r->es.bias[0], clamp, r->es.bias[1]);
    if (r->vk->have_raster_poly_dyn) r->vk->set_polygon_mode(cb, r->es.fill == 1u ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL);   /* tag 124: Metal Fill 0 / Lines 1 */
    if (r->vk->have_raster_clamp_dyn) r->vk->set_depth_clamp(cb, r->es.clip == 1u ? VK_TRUE : VK_FALSE);   /* tag 109: Metal Clip 0 / Clamp 1 (no depth clipping, depth clamped to the viewport range) */
    if (r->dsobj) {
        const lagfx_a64_dss_t *d = &r->es.dss;
        r->vk->eds.depth_test(cb, lagfx_a64_dss_depth_test(d) ? VK_TRUE : VK_FALSE);
        r->vk->eds.depth_write(cb, d->depth_write ? VK_TRUE : VK_FALSE);
        r->vk->eds.depth_compare(cb, vk_cmp(d->depth_compare));
        r->vk->eds.stencil_test(cb, lagfx_a64_dss_stencil_test(d) ? VK_TRUE : VK_FALSE);
        const VkStencilFaceFlags fc[2] = { VK_STENCIL_FACE_FRONT_BIT, VK_STENCIL_FACE_BACK_BIT };
        const lagfx_a64_ds_face_t *f[2] = { &d->front, &d->back };
        for (int i = 0; i < 2; i++) {
            r->vk->eds.stencil_op(cb, fc[i], vk_sop(f[i]->fail_op), vk_sop(f[i]->pass_op), vk_sop(f[i]->depth_fail_op), vk_cmp(f[i]->compare));
            vkCmdSetStencilCompareMask(cb, fc[i], f[i]->read_mask);
            vkCmdSetStencilWriteMask(cb, fc[i], f[i]->write_mask);
            vkCmdSetStencilReference(cb, fc[i], r->es.sref[i]);
        }
    }
    r->es.dirty = false;
}

/* Diagnostic (the draw is NOT skipped): does the vertex range of this draw lie inside the bound vertex buffer? Last vertex = first_vertex + count - 1 (non-indexed) or
 * base_vertex + the largest index read (indexed; the index buffer is scanned when it is host-mapped, at most 1M indices); a vertex needs stride bytes in general and at least
 * (largest known attribute offset + 1) at the end. Per-instance attributes are not modelled. Overflow-checked. Counts into *n_short; logs the first 8. */
static bool vb_last_vertex(const lagfx_a64_draw_t *d, uint64_t index_start, const lagfx_a64_obj_t *ib, uint32_t isz, uint64_t *out) {
    if (!d->indexed) { *out = d->first_vertex + d->count - 1u; return true; }
    if (!ib || !ib->map) return false;
    uint64_t n = d->count < 1048576ull ? d->count : 1048576ull, mx = 0;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t off = d->index_offset + (index_start + i) * isz, v;
        if (off + isz > ib->length) return false;
        v = isz == 4u ? lagfx_le32(ib->map + off) : (uint64_t)(ib->map[off] | (ib->map[off + 1] << 8));
        if (v > mx) mx = v;
    }
    int64_t last = (int64_t)mx + d->base_vertex;
    if (last < 0) return false;
    *out = (uint64_t)last;
    return true;
}
static void vb_range_diag(a64_run_t *r, const lagfx_a64_draw_t *d, uint64_t index_start, const lagfx_a64_obj_t *ib, uint32_t isz) {
    if (r->pipe && r->pipe->src.desc.vtx_nbind >= 2u) return;   /* several vertex streams: the checks below model one per-vertex stream (guest stride compare, last vertex x stride); not applied, not counted */
    if (r->pipe && r->pipe->src.desc.n_vtx_inputs) {   /* tags 165 / 166: does the guest's own stride for the vertex slot agree with the stride the pipeline was built with? (counted only; the draw is not changed) */
        const uint32_t s0 = r->pipe->src.vertex_buffer_index;
        if (s0 < A64_MAX_VB && r->vb[s0].has_stride) {
            if (!r->pipe->src.desc.vtx_stride) CNT(r->p).vbs_draws_unknown++;
            else if (r->vb[s0].stride == (uint64_t)r->pipe->src.desc.vtx_stride) CNT(r->p).vbs_draws_equal++;
            else {
                static unsigned n_dyn; CNT(r->p).vbs_draws_diff++;
                if (n_dyn++ < 4u) LAGFX_WARN("g7-vb-stride: guest stride %llu differs from the pipeline stride %u (pipe_ref=%u slot=%u); the pipeline's stride is used", (unsigned long long)r->vb[s0].stride, (unsigned)r->pipe->src.desc.vtx_stride, r->pipe->ref, s0);
            }
        }
    }
    if (!r->pipe || !r->pipe->src.desc.n_vtx_inputs || !r->pipe->src.desc.vtx_stride) return;
    const lagfx_pipeline_desc_t *pd = &r->pipe->src.desc;
    const uint32_t vs = r->pipe->src.vertex_buffer_index;
    const uint64_t avail = vs < A64_MAX_VB && r->vb[vs].b && r->vb[vs].off < r->vb[vs].b->length ? r->vb[vs].b->length - r->vb[vs].off : 0;
    uint64_t lastv = 0, bytes = 0, tail = 0;
    if (!vb_last_vertex(d, index_start, ib, isz, &lastv)) return;
    for (uint32_t a = 0; a < pd->n_vtx_inputs && a < 8u; a++) if (pd->vtx_in_src_known[a] && pd->vtx_in_src_off[a] > tail) tail = pd->vtx_in_src_off[a];
    uint64_t need;
    if (__builtin_mul_overflow(lastv, (uint64_t)pd->vtx_stride, &bytes) || __builtin_add_overflow(bytes, tail + 1u, &need)) need = UINT64_MAX;
    static unsigned n_short;
    if (need > avail && n_short++ < 8u)
        LAGFX_WARN("g7-vb-range: draw reads past the bound vertex buffer: pipe_ref=%u slot=%u %s last_vertex=%llu stride=%u max_attr_offset=%llu needs=%llu buffer_avail=%llu (diagnostic: the draw is NOT skipped; per-instance attributes not modelled)",
                   r->pipe->ref, vs, d->indexed ? "indexed" : "non-indexed", (unsigned long long)lastv, (unsigned)pd->vtx_stride, (unsigned long long)tail, (unsigned long long)need, (unsigned long long)avail);
}

static bool bind_for_draw(a64_run_t *r, lagfx_protocol_t *p, uint32_t prim) {
    if (!prepare_pipeline(r, p, prim)) return false;
    apply_encoder_state(r, p);
    if (r->pipe->src.desc.blend_const_dyn) {   /* set before EVERY draw of such a pipeline: binding another pipeline may leave the dynamic value undefined */
        vkCmdSetBlendConstants(lagfx_a64_res_cmdbuf(r->x), r->es.blend_color);
        CNT(p).blend_const_draws++;
    }
    if (r->dsobj && (lagfx_a64_dss_depth_test(&r->es.dss) || lagfx_a64_dss_stencil_test(&r->es.dss))) CNT(p).ds_draws++;
    lagfx_gap_note_draw(prim, r->region.vp_x, r->region.vp_y, r->region.vp_w, r->region.vp_h, r->region.vp_z_set ? r->region.vp_znear : 0.0f, r->region.vp_z_set ? r->region.vp_zfar : 1.0f, r->region.sc_x, r->region.sc_y, r->region.sc_w, r->region.sc_h, r->rt_w, r->rt_h);   /* idle-gap diagnostics: window only */
    lagfx_vk_render_target_t ext = { .width = r->rt_w, .height = r->rt_h };   /* set_region only needs the extent */
    r->region.metal = true, r->region.lim_dim = (float)(r->vk->phys_props.limits.maxViewportDimensions[0] < r->vk->phys_props.limits.maxViewportDimensions[1] ? r->vk->phys_props.limits.maxViewportDimensions[0] : r->vk->phys_props.limits.maxViewportDimensions[1]),
        r->region.lim_lo = r->vk->phys_props.limits.viewportBoundsRange[0], r->region.lim_hi = r->vk->phys_props.limits.viewportBoundsRange[1];
    {   /* one line per DISTINCT (target size, guest viewport, guest scissor) combination, first draw only, at most 32 lines per run: shows which effective regions the guest really drew with
         * (a half-size region in the upper-left of a full-size target is visible here), without a per-draw log. Read-only; nothing is changed. */
        static struct { uint32_t tw, th, vs, ss, lvsl; float vp[4]; uint32_t sc[4]; } seen[32]; static unsigned nseen;
        const uint32_t k_lvsl = r->rts[0] ? ((uint32_t)r->rt_lv[0] << 16 | r->rt_sl[0]) : 0u;   /* colour 0's level / slice (0 = the common case: no extra text, one more integer compared) */
        uint32_t k_sc[4]; for (int i = 0; i < 4; i++) k_sc[i] = r->region.m_sc_set ? (uint32_t)(r->region.m_sc[i] > 0xffffffffull ? 0xffffffffull : r->region.m_sc[i]) : 0u;
        unsigned f = 0; for (; f < nseen; f++) {
            if (seen[f].tw == r->rt_w && seen[f].th == r->rt_h && seen[f].lvsl == k_lvsl && seen[f].vs == (r->region.m_vp_set ? 1u : 0u) && seen[f].ss == (r->region.m_sc_set ? 1u : 0u)
                && (!r->region.m_vp_set || (seen[f].vp[0] == (float)r->region.m_vp[0] && seen[f].vp[1] == (float)r->region.m_vp[1] && seen[f].vp[2] == (float)r->region.m_vp[2] && seen[f].vp[3] == (float)r->region.m_vp[3]))
                && (!r->region.m_sc_set || !memcmp(seen[f].sc, k_sc, sizeof k_sc))) break;
        }
        if (f == nseen && nseen < 32u) {
            seen[nseen].tw = r->rt_w, seen[nseen].th = r->rt_h, seen[nseen].lvsl = k_lvsl, seen[nseen].vs = r->region.m_vp_set ? 1u : 0u, seen[nseen].ss = r->region.m_sc_set ? 1u : 0u;
            for (int i = 0; i < 4; i++) seen[nseen].vp[i] = r->region.m_vp_set ? (float)r->region.m_vp[i] : 0.0f, seen[nseen].sc[i] = k_sc[i];
            nseen++;
            char lvs[40]; lvs[0] = 0; if (k_lvsl) snprintf(lvs, sizeof lvs, " color0_level=%u slice=%u", (unsigned)(k_lvsl >> 16), (unsigned)(k_lvsl & 0xffffu));   /* only a pass aimed at a level / slice other than 0 / 0 */
            LAGFX_LOG("g7-draw-region: #%u first draw with target=%ux%u%s guest_vp_set=%u vp=(%g,%g,%gx%g) guest_sc_set=%u sc=(%u,%u,%ux%u) pass=%llu swap_events=%llu pipe=%u (unset = the whole target is used)", nseen, r->rt_w, r->rt_h, lvs,
                      r->region.m_vp_set ? 1u : 0u, r->region.m_vp_set ? r->region.m_vp[0] : 0.0, r->region.m_vp_set ? r->region.m_vp[1] : 0.0, r->region.m_vp_set ? r->region.m_vp[2] : 0.0, r->region.m_vp_set ? r->region.m_vp[3] : 0.0,
                      r->region.m_sc_set ? 1u : 0u, k_sc[0], k_sc[1], k_sc[2], k_sc[3], (unsigned long long)CNT(p).passes, (unsigned long long)p->diag2.exec.run.swap_events, r->pipe ? r->pipe->ref : r->pipe_req_ref);
        }
    }
    {   /* Metal viewport / scissor as recorded (fractional, partly outside the target allowed); a viewport that draws nothing in Metal either (viewport_empty_metal) or one Vulkan cannot express (viewport_inexpressible) draws nothing here (S05) */
        const lagfx_vp_status_t vps = lagfx_vk_cmd_set_region(lagfx_a64_res_cmdbuf(r->x), &ext, &r->region);
        {   /* dirty-row write-back: the scissor bounds every fragment of this draw (the rows below are the ones lagfx_vk_cmd_set_region just recorded); anything but a drawable viewport marks every row */
            VkViewport tvp; VkRect2D tsc;
            const lagfx_vp_status_t tst = lagfx_vk_region_to_vk(&r->region, r->rt_w, r->rt_h, true, &tvp, &tsc);
            for (uint32_t q = 0; q < 4u; q++) {
                if (!r->rts[q]) continue;
                if (tst != LAGFX_VP_OK) lagfx_a64_res_mark_written(r->x, r->rts[q], LAGFX_A64_WBW_VIEWPORT);
                else if (tsc.extent.width && tsc.extent.height) lagfx_a64_res_rows_note(r->x, r->rts[q], (uint32_t)tsc.offset.y, (uint32_t)tsc.offset.y + tsc.extent.height);
            }
        }
        if (vps != LAGFX_VP_OK) {
            CNT(p).viewport_degenerate++;
            const uint64_t n = vps == LAGFX_VP_EMPTY_METAL ? ++CNT(p).viewport_empty_metal : ++CNT(p).viewport_inexpressible;
            if ((n & (n - 1u)) == 0u)   /* 1, 2, 4, 8 ...: the split is not part of the periodic g7-gpu-ds line (diag.c prints the sum as viewport_degenerate) */
                LAGFX_LOG("g7-gpu-vp: %s draws skipped=%llu (viewport x=%g y=%g w=%g h=%g, target %ux%u; limits dim=%g bounds=[%g,%g])", vps == LAGFX_VP_EMPTY_METAL ? "viewport_empty_metal" : "viewport_inexpressible", (unsigned long long)n,
                          r->region.m_vp[0], r->region.m_vp[1], r->region.m_vp[2], r->region.m_vp[3], r->rt_w, r->rt_h, (double)r->region.lim_dim, (double)r->region.lim_lo, (double)r->region.lim_hi);
        }
    }
    if (r->pipe->src.desc.n_vtx_inputs) {
        const lagfx_pipeline_desc_t *vd = &r->pipe->src.desc;
        const uint32_t nb = vd->vtx_nbind >= 2u ? vd->vtx_nbind : 1u;   /* Vulkan binding j = Metal buffer slot vtx_b_slot[j] (one stream: the resolver's vertex_buffer_index) */
        for (uint32_t j = 0; j < nb && j < LAGFX_VTX_MAX_BINDINGS; j++) {
            const uint32_t s = vd->vtx_nbind >= 2u ? vd->vtx_b_slot[j] : r->pipe->src.vertex_buffer_index;
            if (s >= A64_MAX_VB || !r->vb[s].b || r->vb[s].off >= r->vb[s].b->length) { CNT(p).no_vertex_buf++; CNT(p).draws_skipped++; return false; }   /* a stream whose buffer is not bound: the draw is refused, not run with fewer streams */
            lagfx_translate_render_bind_vertex_buffer_at(&r->rs, j, r->vb[s].b->buf, r->vb[s].off);
        }
    }
    return true;
}

/* Framebuffer fetch WITHOUT rasterization-order attachment access (the device lacks VK_EXT/ARM_rasterization_order_attachment_access, or LAGFX_VK_NO_RASTER_ORDER=1).
 * Metal's fetch is ordered: a fragment reads what the previous fragment of the same pixel wrote, also inside ONE draw (primitives overlap, instances overlap). Vulkan only gives
 * that with the extension ("from one fragment to the next, in rasterization order, without explicit synchronization"); without it a read of a pixel another primitive of the same
 * draw writes is a data race, and a barrier is only possible BETWEEN draws. So the draw is recorded one primitive at a time (instance-major, then primitive order = the Vulkan
 * primitive order of the Primitive Order section) with the by-region barrier between consecutive sub-draws. Capped (A64_FBF_SPLIT_MAX sub-draws); over the cap, or with a topology /
 * primitives, the draw is REFUSED (counted fbf_split_capped, draws_skipped): recording it whole would make overlapping fragments race, i.e. silently wrong. On a device below Vulkan 1.3 a strip is split
 * WITHOUT the front-face flip: that path never culls (static cull NONE) and has no stencil / FrontFacing use, so facing cannot change coverage (fbf_split_unsupported is no longer counted). Triangle strips: triangle i is {v_i, v_i+1+(i%2),
 * v_i+2-(i%2)}; a 3-vertex strip draw from v_i is that triangle with the opposite winding for odd i, so the front face is flipped for those sub-draws (provoking vertex v_i is the
 * same). CONSTRAINT: every sub-draw is its own draw, so gl_PrimitiveID restarts at 0 in each (and gl_VertexIndex / InstanceIndex are re-based by the offsets below). The translator now emits
 * BuiltIn PrimitiveId for [[primitive_id]] (air2spv): such a pipeline (src.fs_primitive_id) is REFUSED here, carrying the original id (e.g. through a push constant) is not implemented. Applies to every device that lacks rasterization order.
 * Instance built-ins: the translator emits InstanceIndex for [[instance_id]] (kept: firstInstance = base_instance + n), BaseInstance for [[base_instance]] and BaseVertex for [[base_vertex]]. A sub-draw cannot keep the draw's logical BaseInstance / BaseVertex / divided element in its own firstInstance / firstVertex: fbf_split_plan keeps them by moving the vertex DATA (fbf_shift_t) where that is expressible; the combinations that is not enough for (InstanceIndex with BaseInstance or with a step rate >= 2, a step rate >= 2 with a base instance on a device without supportsNonZeroFirstInstance, BaseVertex with VertexIndex of a non-indexed draw) use the push-constant variant of the vertex shader (fbf_ibr_wanted, docs/field-audit-fetch-split.md section 7); what even that cannot do is refused (counted). */
#define A64_FBF_SPLIT_MAX 16384ull
#define A64_PRE13_APPLIES_RASTER_STATE 0   /* set to 1 when apply_encoder_state starts applying cull / front face / stencil without core 1.3 */
/* True when the module decorates a variable BuiltIn <builtin> (OpDecorate <id> BuiltIn n). NULL / short module: false. */
static bool spv_decorates_builtin(const uint32_t *w, size_t bytes, uint32_t builtin) {
    if (!w || bytes < 20u || (bytes & 3u)) return false;
    const size_t n = bytes / 4u;
    for (size_t i = 5; i < n;) {
        const uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        if (!wc || i + wc > n) break;
        if (op == 71u && wc >= 4u && w[i + 2] == 11u && w[i + 3] == builtin) return true;
        i += wc;
    }
    return false;
}
/* How a split draw keeps the LOGICAL Metal values (see docs/field-audit-fetch-split.md). Vulkan reads vertex data of an instance-rate binding at element firstInstance (instanceCount 1: floor(0 / divisor) + firstInstance)
 * and of a vertex-rate binding at firstVertex + i; the shader built-ins InstanceIndex / BaseInstance / VertexIndex / BaseVertex show the same firstInstance / firstVertex. Where the logical value of a built-in
 * is the DRAW's (BaseInstance = base, non-indexed BaseVertex = first) the sub-draw keeps it in firstInstance / firstVertex and moves the DATA instead, by rebinding the vertex buffer of each affected binding at a
 * larger offset (always non-negative: element base + n / rate = firstInstance base, offset + (n / rate) * stride). No shader change, no push constant. What this cannot express is refused (see fbf_split_plan). */
typedef struct {
    bool pc;              /* ibr and the shader reads the built-ins: push constants are written per instance */
    bool ibr;             /* instance / base push-constant mode (section 7 of docs/field-audit-fetch-split.md): firstInstance = 0 for every sub-draw, the shader gets InstanceIndex = base + n, BaseInstance = base, BaseVertex = (indexed ? base vertex : first vertex) from push constants, and the instance-rate bindings are rebound (base + n / rate) elements further */
    uint64_t inst_base;   /* elements added to every instance-rate binding's shift (ibr: the draw's base instance, else 0) */
    bool inst_shift;      /* firstInstance = base_instance for every sub-draw; instance-rate bindings are shifted by (n / rate) elements (rate 1: n) */
    bool vtx_shift;       /* non-indexed: firstVertex = first_vertex for every sub-draw; vertex-rate bindings are shifted by k * step elements */
    uint32_t nb;          /* bindings, valid when inst_shift || vtx_shift */
    uint32_t slot[LAGFX_VTX_MAX_BINDINGS], rate[LAGFX_VTX_MAX_BINDINGS];   /* Metal buffer slot; step rate of a perInstance binding, 0 = perVertex */
    uint64_t stride[LAGFX_VTX_MAX_BINDINGS];
} fbf_shift_t;
static void fbf_geom(const lagfx_a64_draw_t *d, uint64_t *nprim, uint32_t *nv, uint32_t *step) {
    const uint64_t n = d->count;
    switch (d->prim) {
    case 0: *nprim = n, *nv = 1, *step = 1; break;
    case 1: *nprim = n / 2u, *nv = 2, *step = 2; break;
    case 2: *nprim = n >= 2u ? n - 1u : 0u, *nv = 2, *step = 1; break;
    case 3: *nprim = n / 3u, *nv = 3, *step = 3; break;
    default: *nprim = n >= 3u ? n - 2u : 0u, *nv = 3, *step = 1; break;
    }
}
/* Does this draw have to be split AND show the shader values a sub-draw cannot get from firstInstance / firstVertex / data movement (section 7)? Exactly the combinations the data-movement scheme above refuses:
 *  - InstanceIndex AND BaseInstance read, more than one instance;  - InstanceIndex read with a per-instance step rate >= 2, more than one instance;  - a step rate >= 2 with a base instance on a device without supportsNonZeroFirstInstance;
 *  - BaseVertex AND VertexIndex read by a non-indexed draw with more than one primitive.
 * Evaluated BEFORE the pipeline is chosen (the variant is a different VkPipeline). False for every draw that does not need it: those keep the exact pipeline, layout and sub-draws they had. LAGFX_FBF_NO_INSTBASE=1 switches it off
 * (the draws are then refused as before this change; for A/B comparison). Draws it says yes to are never refused by the checks below for the reasons it covers; the cap / PrimitiveId / strip checks still apply and are mirrored here. */
static bool fbf_ibr_wanted(a64_run_t *r, const lagfx_a64_draw_t *d, bool *pc) {
    *pc = false;
    if (!r->pipe || lagfx_vk_raster_order(r->vk)) return false;
    bool fetch = false;
    for (uint32_t i = 0; i < r->pipe->src.n_bind; i++) fetch |= r->pipe->src.bind[i].kind == LAGFX_A64_BIND_INPUT;
    if (!fetch) return false;
    uint64_t nprim; uint32_t nv, step;
    fbf_geom(d, &nprim, &nv, &step);
    if (nprim * d->instances <= 1u || nprim * d->instances > A64_FBF_SPLIT_MAX) return false;
    if (r->pipe->src.fs_primitive_id) return false;
    if (d->prim == 4u && nprim > 1u && !vk_core13(r->vk) && (r->dsobj || A64_PRE13_APPLIES_RASTER_STATE)) return false;
    const char *off = getenv("LAGFX_FBF_NO_INSTBASE");
    if (off && off[0] == '1' && !off[1]) return false;
    const lagfx_pipeline_desc_t *sd = &r->pipe->src.desc;
    if (!sd->vertex_spv || sd->vertex_spv_bytes < 20u) return false;
    const bool uses_ii = spv_decorates_builtin(sd->vertex_spv, sd->vertex_spv_bytes, 43u), uses_bi = spv_decorates_builtin(sd->vertex_spv, sd->vertex_spv_bytes, 4425u);
    const bool uses_bv = spv_decorates_builtin(sd->vertex_spv, sd->vertex_spv_bytes, 4424u), uses_vi = spv_decorates_builtin(sd->vertex_spv, sd->vertex_spv_bytes, 42u);
    const uint32_t rate = sd->n_vtx_inputs ? lagfx_pdesc_max_instance_rate(sd) : 1u;
    const bool want = (d->instances > 1u && uses_ii && uses_bi) || (d->instances > 1u && rate > 1u && uses_ii) || (rate > 1u && d->base_instance && !r->vk->vtx_divisor_nzfi) || (!d->indexed && nprim > 1u && uses_bv && uses_vi);
    *pc = want && (uses_ii || uses_bi || uses_bv);   /* a shader that reads none of them needs no variant: only firstInstance 0 and the moved data */
    return want;
}
/* 0 = no split needed, 1 = split, -1 = needs a split that is over the cap: refuse the draw. */
static int fbf_split_plan(a64_run_t *r, lagfx_protocol_t *p, const lagfx_a64_draw_t *d, uint64_t *nprim, uint32_t *nv, uint32_t *step, fbf_shift_t *sh) {
    memset(sh, 0, sizeof *sh);
    if (lagfx_vk_raster_order(r->vk)) return 0;   /* the legacy backend never has it: overlapping primitives of a fetch draw are split */
    bool fetch = false;
    for (uint32_t i = 0; i < r->pipe->src.n_bind; i++) fetch |= r->pipe->src.bind[i].kind == LAGFX_A64_BIND_INPUT;
    if (!fetch) return 0;
    fbf_geom(d, nprim, nv, step);
    if (*nprim * d->instances <= 1u) return 0;   /* one primitive: nothing can overlap inside the draw */
    /* Every sub-draw restarts PrimitiveId at 0 (and carrying the original id would need a push constant the pipeline layouts do not have): a fragment shader that reads PrimitiveId would
     * silently compute with the wrong id. Refused and counted, never run with a wrong id (fbf_split_unsupported). */
    if (r->pipe->src.fs_primitive_id) { p->diag2.exec.fmt.fbf_split_unsupported++; return -1; }
    /* Below Vulkan 1.3 the front-face flip of odd strip triangles is not available, and not needed ONLY while that path applies no culling and no stencil (apply_encoder_state returns early:
     * pipelines keep the static cull NONE, depth / stencil attachments are refused). Checked, not assumed: a pass that does carry a depth / stencil attachment, or a future change that applies
     * cull / stencil state without core 1.3, must not silently take this branch - the strip is refused (fbf_split_unsupported) until a front-face pipeline variant exists. */
    if (d->prim == 4u && *nprim > 1u && !vk_core13(r->vk) && (r->dsobj || A64_PRE13_APPLIES_RASTER_STATE)) { p->diag2.exec.fmt.fbf_split_unsupported++; return -1; }
    /* Values a sub-draw cannot keep as they are (field-audit-vertex-step.md, field-audit-fetch-split.md): every sub-draw is its own draw with instanceCount 1.
     *  - a per-instance divisor >= 2 reads element firstInstance, Metal reads base + n / rate;  - BuiltIn BaseInstance of a sub-draw is its firstInstance, Metal's is the draw's base instance;
     *  - BaseVertex of a NON-indexed sub-draw is its firstVertex (first + k * step), Metal's (INFER) is the draw's. The vertex SPIR-V the pipeline carries says which built-ins the shader reads.
     * Expressed by moving the DATA instead of the id (fbf_shift_t): firstInstance = base and the instance-rate bindings are rebound n / rate elements further; firstVertex = first and the vertex-rate bindings are
     * rebound k * step elements further. Refused (counted) here only when the push-constant path (fbf_ibr_wanted, section 7) is off (LAGFX_FBF_NO_INSTBASE=1) or could not be set up: InstanceIndex AND BaseInstance both read (they differ by n in Metal, equal in Vulkan), InstanceIndex read together with
     * a rate >= 2 stream (firstInstance = base + n would need a NEGATIVE binding offset and supportsNonZeroFirstInstance), BaseVertex read together with VertexIndex of a non-indexed draw; always: a pipeline without SPIR-V
     * where that is needed, and a shifted offset that would leave its buffer. With one instance / one sub-draw the values are the draw's, so those draws are not touched. */
    {
        const lagfx_pipeline_desc_t *sd = &r->pipe->src.desc;
        const bool spv = sd->vertex_spv && sd->vertex_spv_bytes >= 20u;
        const bool uses_ii = spv && spv_decorates_builtin(sd->vertex_spv, sd->vertex_spv_bytes, 43u /* InstanceIndex */), uses_bi = spv && spv_decorates_builtin(sd->vertex_spv, sd->vertex_spv_bytes, 4425u /* BaseInstance */);
        const bool uses_bv = spv && spv_decorates_builtin(sd->vertex_spv, sd->vertex_spv_bytes, 4424u /* BaseVertex */), uses_vi = spv && spv_decorates_builtin(sd->vertex_spv, sd->vertex_spv_bytes, 42u /* VertexIndex */);
        if (r->ibr_on) {   /* the draw was chosen for the push-constant variant: the values the shader reads come from the push constants, every instance-rate stream is rebound (base + n / rate) elements further */
            sh->ibr = true, sh->pc = r->ibr_pc, sh->inst_shift = true, sh->inst_base = d->base_instance;
        } else if (sd->n_vtx_inputs && d->instances > 1u && lagfx_pdesc_max_instance_rate(sd) > 1u) {
            if (!spv || uses_ii) {   /* the shader's InstanceIndex (base + n) and the element (base + n / rate) cannot both come from one firstInstance without a negative offset */
                static unsigned n_ss; if (n_ss++ < 4u) LAGFX_WARN("g7-vtx-step: framebuffer-fetch split draw refused: per-instance step rate %u with %llu instances and %s", (unsigned)lagfx_pdesc_max_instance_rate(sd), (unsigned long long)d->instances, spv ? "a vertex shader that reads InstanceIndex" : "no vertex SPIR-V to check InstanceIndex against");
                p->diag2.exec.run.vtx_step_split_skipped++; return -1;
            }
            sh->inst_shift = true;
        }
        if (!sh->ibr && d->instances > 1u && uses_bi) {
            if (uses_ii) { p->diag2.exec.fmt.fbf_split_unsupported++; return -1; }
            sh->inst_shift = true;
        }
        if (!sh->ibr && !d->indexed && *nprim > 1u && uses_bv) {
            if (uses_vi) { p->diag2.exec.fmt.fbf_split_unsupported++; return -1; }
            sh->vtx_shift = true;
        }
        if ((sh->inst_shift || sh->vtx_shift) && sd->n_vtx_inputs) {
            VkVertexInputBindingDescription vb[LAGFX_VTX_MAX_BINDINGS]; VkVertexInputAttributeDescription va[8]; uint32_t nb = 0, nvi = 0;
            (void)lagfx_pipeline_vertex_input_mb(sd, vb, &nb, va, &nvi, NULL, NULL);   /* only the strides are read (the pipeline was built from the same function; a refusal there does not change them) */
            const uint32_t want = sd->vtx_nbind >= 2u ? sd->vtx_nbind : 1u;
            if (nb != want || nb > LAGFX_VTX_MAX_BINDINGS) { p->diag2.exec.fmt.fbf_split_unsupported++; return -1; }
            sh->nb = nb;
            for (uint32_t j = 0; j < nb; j++) {
                const uint32_t sf = lagfx_pdesc_step_func_plus1(sd, j), sr = lagfx_pdesc_step_rate_plus1(sd, j);
                sh->slot[j] = sd->vtx_nbind >= 2u ? sd->vtx_b_slot[j] : r->pipe->src.vertex_buffer_index;
                sh->rate[j] = sf == 3u ? (sr ? sr - 1u : 1u) : 0u;
                sh->stride[j] = vb[j].stride;
                const uint64_t last = sh->rate[j] ? (sh->inst_shift ? sh->inst_base + (d->instances - 1u) / sh->rate[j] : 0u) : (sh->vtx_shift ? (*nprim - 1u) * *step : 0u);   /* furthest shift in elements */
                if (!last) continue;
                if (!sh->stride[j] || sh->slot[j] >= A64_MAX_VB || !r->vb[sh->slot[j]].b || last > (UINT64_MAX / 2u) / sh->stride[j] || r->vb[sh->slot[j]].off + last * sh->stride[j] >= r->vb[sh->slot[j]].b->length) { p->diag2.exec.fmt.fbf_split_unsupported++; return -1; }
            }
        }
    }
    if (*nprim * d->instances > A64_FBF_SPLIT_MAX) { p->diag2.exec.fmt.fbf_split_capped++; return -1; }
    return 1;
}

/* The restart index of an indexed strip is the largest value of the index type (Metal; the pipelines enable primitiveRestart for strips). Reads the index at element `pos` of the draw. */
static bool fbf_index_is_restart(const lagfx_a64_draw_t *d, const lagfx_a64_obj_t *ib, uint32_t index_start, uint64_t pos) {
    const uint32_t isz = d->index_type == 1u ? 4u : 2u;
    const uint8_t *q = ib->map + d->index_offset + ((uint64_t)index_start + pos) * isz;
    return isz == 4u ? (q[0] & q[1] & q[2] & q[3]) == 0xffu : (q[0] & q[1]) == 0xffu;
}

static lagfx_status_t fbf_draw_split(a64_run_t *r, lagfx_protocol_t *p, const lagfx_a64_draw_t *d, const lagfx_a64_obj_t *ib, uint32_t index_start, uint64_t nprim, uint32_t nv, uint32_t step, const fbf_shift_t *sh) {
    VkCommandBuffer cb = lagfx_a64_res_cmdbuf(r->x);
    const VkFrontFace base = r->es.winding == 1u ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    bool flipped = false, first = true;
    uint64_t pushed_inst = UINT64_MAX;   /* the instance whose push constants are current (ibr) */
    uint64_t bound_shift[LAGFX_VTX_MAX_BINDINGS] = { 0 };   /* shift (elements) each binding is currently bound with; bind_for_draw bound them all at 0 */
    lagfx_status_t st = LAGFX_OK;
    p->diag2.exec.fmt.fbf_split_draws++;
    if (sh->ibr) p->diag2.exec.fmt.fbf_ibr_draws++;
    const bool restarts = d->indexed && d->prim == 4u && ib && ib->map;   /* an indexed strip may be cut by restart indices: the odd / even facing counts from the last cut */
    for (uint64_t inst = 0; inst < d->instances && st == LAGFX_OK; inst++) {
        uint64_t strip_start = 0, scanned = 0;   /* element where the current strip began / elements 0..scanned-1 already looked at */
        for (uint64_t k = 0; k < nprim && st == LAGFX_OK; k++) {
            if (restarts) {
                for (; scanned < k + 3u && scanned < d->count; scanned++) if (fbf_index_is_restart(d, ib, index_start, scanned)) strip_start = scanned + 1u;
                if (strip_start > k) continue;   /* the window contains a restart index: no triangle (as Metal), nothing to draw */
            }
            if (!first) fetch_barrier(r);
            first = false;
            const bool odd = d->prim == 4u && ((k - strip_start) & 1u);
            if (odd != flipped && vk_core13(r->vk)) r->vk->eds.front_face(cb, odd ? (base == VK_FRONT_FACE_CLOCKWISE ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE) : base), flipped = odd;
            const uint32_t off = (uint32_t)(k * step), fi = sh->ibr ? 0u : (uint32_t)d->base_instance + (sh->inst_shift ? 0u : (uint32_t)inst), fv = (uint32_t)d->first_vertex + (sh->vtx_shift ? 0u : off);
            for (uint32_t j = 0; (sh->inst_shift || sh->vtx_shift) && j < sh->nb; j++) {   /* the data moves, the ids stay the draw's */
                const uint64_t want = sh->rate[j] ? (sh->inst_shift ? sh->inst_base + inst / sh->rate[j] : 0u) : (sh->vtx_shift ? k * step : 0u);
                if (want == bound_shift[j]) continue;
                const VkDeviceSize o = r->vb[sh->slot[j]].off + want * sh->stride[j];   /* range checked in fbf_split_plan */
                vkCmdBindVertexBuffers(cb, j, 1, &r->vb[sh->slot[j]].b->buf, &o);
                bound_shift[j] = want;
            }
            if (sh->pc && pushed_inst != inst) {   /* the logical values of this instance: InstanceIndex = base + n, BaseInstance = base, BaseVertex = base vertex (indexed) / first vertex (non-indexed) */
                const uint32_t pc[3] = { (uint32_t)(d->base_instance + inst), (uint32_t)d->base_instance, d->indexed ? (uint32_t)(int32_t)d->base_vertex : (uint32_t)d->first_vertex };
                vkCmdPushConstants(cb, r->pipe->ibr.pl, VK_SHADER_STAGE_VERTEX_BIT, 0, LAGFX_IBR_PC_BYTES, pc);
                pushed_inst = inst;
            }
            if (p->diag2.exec.fmt.fbf_split_subdraws++ == 0u || k + inst == 0u) {   /* the first sub-draw of the draw goes through the encoder (dummy vertex buffer / log); the rest record directly: no per-sub-draw log line */
                st = d->indexed ? lagfx_translate_render_draw_indexed(&r->rs, nv, 1u, index_start + off, (int32_t)d->base_vertex, fi)
                                : lagfx_translate_render_draw(&r->rs, nv, 1u, fv, fi);
            } else if (d->indexed) vkCmdDrawIndexed(cb, nv, 1u, index_start + off, (int32_t)d->base_vertex, fi);
            else vkCmdDraw(cb, nv, 1u, fv, fi);
        }
    }
    if (flipped) r->vk->eds.front_face(cb, base);
    return st;
}

/* Every draw record (tags 0..11 direct, 0x10 / 0x11 indirect; layouts in arm64_draw_decode.h). Indirect draws read their argument block from the mirror of
 * the argument buffer at record time (a snapshot, as the independent reference does: it does not see GPU writes of the same exec). A draw with zero vertices /
 * indices or zero instances draws nothing and is done, not skipped. */
typedef struct { bool have; lagfx_a64_draw_t d; uint32_t index_start; lagfx_a64_obj_t *ib; } cap_dinfo_t;   /* what draw_cmd_inner resolved (indirect arguments included) */

static void draw_cmd_core(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n, cap_dinfo_t *di);
/* The ledger sees what the draw did to the exec counters (executed / deferred for re-run / skipped and why), so no skip site has to be touched. */
static void draw_cmd_inner(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n, cap_dinfo_t *di) {
    const uint64_t ex0 = CNT(p).draws, sk0 = CNT(p).draws_skipped, df0 = CNT(p).draws_deferred_pend, nw0[4] = { CNT(p).no_pipeline_why[0], CNT(p).no_pipeline_why[1], CNT(p).no_pipeline_why[2], CNT(p).no_pipeline_why[3] };
    draw_cmd_core(r, p, tag, rec, n, di);
    r->ibr_on = r->ibr_pc = false;
    if (!r->da) return;
    uint32_t key[2] = { r->pipe ? r->pipe->ref : r->pipe_req_ref, 0 };
    uint64_t dex = CNT(p).draws - ex0, dsk = CNT(p).draws_skipped - sk0, ddf = CNT(p).draws_deferred_pend - df0;
    if (dex > 64u) dex = 64u;
    if (dsk > 64u) dsk = 64u;
    for (uint64_t i = 0; i < dex; i++) lagfx_draw_acct_note(r->da, key, sizeof key, LAGFX_DA_EXECUTED, LAGFX_DA_WHY_NONE_SET, 0);
    for (uint64_t i = 0; i < dsk; i++) {
        if (i < ddf) { lagfx_draw_acct_note(r->da, key, sizeof key, LAGFX_DA_DEFERRED, LAGFX_DA_WHY_NONE_SET, 0); continue; }
        lagfx_da_why_t w = LAGFX_DA_WHY_OTHER;
        if (CNT(p).no_pipeline_why[0] != nw0[0]) w = LAGFX_DA_WHY_NONE_SET;
        else if (CNT(p).no_pipeline_why[1] != nw0[1]) w = LAGFX_DA_WHY_UNRESOLVED;
        else if (CNT(p).no_pipeline_why[2] != nw0[2]) w = LAGFX_DA_WHY_BUILD_FAILED;
        else if (CNT(p).no_pipeline_why[3] != nw0[3]) w = LAGFX_DA_WHY_BIND_FAILED;
        lagfx_draw_acct_note(r->da, key, sizeof key, LAGFX_DA_DROPPED, w, 0);   /* the VkResult is not kept per draw here (unknown = 0); the build failure itself is logged by the pipeline cache */
    }
}
static void draw_cmd_core(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n, cap_dinfo_t *di) {
    lagfx_a64_draw_t d;
    r->exec_draw++;   /* 1-based index of this draw record in the exec (diagnostics) */
    if (lagfx_a64_draw_decode(tag, rec, n, &d) != LAGFX_A64_DRAW_OK) { CNT(p).bad_rec++; tag_unsup(p, tag); return; }
    if (!draw_ready(r, p)) { tag_partial(p, tag); return; }
    uint32_t index_start = 0;
    if (d.indirect) {
        lagfx_a64_obj_t *ab = lagfx_a64_res_object(r->x, d.indirect_ref);
        uint32_t alen = d.indexed ? LAGFX_A64_DRAW_INDEXED_ARGS_LEN : LAGFX_A64_DRAW_UNINDEXED_ARGS_LEN;
        if (!ab || ab->kind != LAGFX_A64_BUFFER || !ab->map || d.indirect_offset > ab->length || ab->length - d.indirect_offset < alen ||
            !lagfx_a64_draw_apply_indirect(&d, ab->map + d.indirect_offset, alen, &index_start)) {
            CNT(p).ext_draw_indirect_bad++, CNT(p).draws_skipped++; tag_partial(p, tag); return;
        }
        CNT(p).ext_draw_indirect++;
    }
    if (d.prim > 4u) { CNT(p).prim_unsupported++; CNT(p).draws_skipped++; tag_partial(p, tag); return; }
    if (!d.count || !d.instances) { CNT(p).ext_draw_zero++; tag_done(p, tag); return; }   /* Metal draws nothing */
    if (d.count > 0xffffffffull || d.instances > 0xffffffffull || d.first_vertex > 0xffffffffull || d.base_instance > 0xffffffffull ||
        d.base_vertex > 0x7fffffffll || d.base_vertex < -0x7fffffffll - 1) { CNT(p).prim_unsupported++; CNT(p).draws_skipped++; tag_partial(p, tag); return; }
    if (d.instances > 1u) CNT(p).ext_draw_instanced++;
    if (d.base_instance || d.base_vertex) CNT(p).ext_draw_base++;
    if ((tag < 12u && !(tag & 1u)) || tag == 28u) CNT(p).ext_draw_wide++;
    lagfx_a64_obj_t *ib = NULL;
    uint32_t isz = d.index_type == 1u ? 4u : 2u;
    if (d.indexed) {
        ib = lagfx_a64_res_object(r->x, d.index_ref);
        uint64_t base = d.index_offset;   /* bytes; the indirect form adds its index start (in elements) on top, as the first index of the draw */
        if (d.index_type > 1u || !ib || ib->kind != LAGFX_A64_BUFFER || base % isz || base > ib->length || ((uint64_t)index_start + d.count) * isz > ib->length - base) {
            CNT(p).no_index_buf++, CNT(p).draws_skipped++; tag_partial(p, tag); return;
        }
    }
    if (di) di->have = true, di->d = d, di->index_start = index_start, di->ib = ib;
    r->ibr_on = fbf_ibr_wanted(r, &d, &r->ibr_pc);   /* decided before the pipeline is chosen (the variant is another VkPipeline); cleared by draw_cmd_inner */
    if (!bind_for_draw(r, p, d.prim)) { tag_partial(p, tag); return; }
    vb_range_diag(r, &d, index_start, ib, isz);
    {   /* a step rate above 1 is a vertex-attribute divisor: with firstInstance != 0 Vulkan allows it only when the device reports supportsNonZeroFirstInstance (VUID of vkCmdDraw*) */
        const lagfx_pipeline_desc_t *sd = &r->pipe->src.desc;
        if (!r->ibr_on && d.base_instance && sd->n_vtx_inputs && lagfx_pdesc_max_instance_rate(sd) > 1u && !r->vk->vtx_divisor_nzfi) {
            static unsigned n_bi; if (n_bi++ < 4u) LAGFX_WARN("g7-vtx-step: draw refused: per-instance step rate %u with base instance %llu, the device does not report supportsNonZeroFirstInstance", (unsigned)lagfx_pdesc_max_instance_rate(sd), (unsigned long long)d.base_instance);
            CNT(p).vtx_step_base_instance_skipped++, CNT(p).draws_skipped++; tag_partial(p, tag); return;
        }
    }
    lagfx_status_t st;
    uint64_t sp_n = 0; uint32_t sp_nv = 0, sp_step = 0;
    fbf_shift_t sp_sh;
    const int plan = fbf_split_plan(r, p, &d, &sp_n, &sp_nv, &sp_step, &sp_sh);
    if (plan < 0 || (r->ibr_on && plan != 1)) { if (plan >= 0) p->diag2.exec.fmt.fbf_split_unsupported++; CNT(p).draws_skipped++; tag_partial(p, tag); return; }   /* (an ibr pipeline is only run with its push constants, which only the split writes) */   /* over the split cap: refused and counted, never run unordered */
    const bool split = plan > 0;
    if (d.indexed) lagfx_translate_render_bind_index_buffer(&r->rs, ib->buf, d.index_offset, d.index_type == 1u ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
    if (split) st = fbf_draw_split(r, p, &d, ib, index_start, sp_n, sp_nv, sp_step, &sp_sh);
    else if (d.indexed) st = lagfx_translate_render_draw_indexed(&r->rs, (uint32_t)d.count, (uint32_t)d.instances, index_start, (int32_t)d.base_vertex, (uint32_t)d.base_instance);
    else st = lagfx_translate_render_draw(&r->rs, (uint32_t)d.count, (uint32_t)d.instances, (uint32_t)d.first_vertex, (uint32_t)d.base_instance);
    if (st != LAGFX_OK) { CNT(p).draws_skipped++; tag_partial(p, tag); return; }
    CNT(p).draws++;
    if (r->ms.samples > 1u) p->diag2.exec.msaa.draws_ms++;
    tag_done(p, tag);
}


/* ---- render replay capture of one draw (arm64_capture.c; nothing below runs unless r->cap) ---- */

static const char *cap_skip_reason(const a64_run_t *r, lagfx_protocol_t *p, const uint64_t *before) {
    static const char *const nm[] = { "no_pipeline", "no_target", "no_vertex_buf", "no_index_buf", "prim_unsupported", "indirect_bad", "desc_unbound", "desc_unaligned", "desc_feedback", "desc_failed", "point_no_size", "stub_fbfetch", "unnorm_skipped" };
    uint64_t now[13] = { CNT(p).no_pipeline, CNT(p).no_target, CNT(p).no_vertex_buf, CNT(p).no_index_buf, CNT(p).prim_unsupported, CNT(p).ext_draw_indirect_bad, p->diag2.exec.pipe.desc_unbound,
                         p->diag2.exec.pipe.desc_unaligned, p->diag2.exec.pipe.desc_feedback, p->diag2.exec.pipe.desc_failed, p->diag2.exec.pipe.point_no_size, p->diag2.exec.pipe.stub_fbfetch, CNT(p).ext_unnorm_skipped };
    (void)r;
    for (unsigned i = 0; i < 13; i++) if (now[i] != before[i]) return nm[i];
    return "other";
}

static void cap_counters(lagfx_protocol_t *p, uint64_t *v) {
    v[0] = CNT(p).no_pipeline, v[1] = CNT(p).no_target, v[2] = CNT(p).no_vertex_buf, v[3] = CNT(p).no_index_buf, v[4] = CNT(p).prim_unsupported, v[5] = CNT(p).ext_draw_indirect_bad, v[6] = p->diag2.exec.pipe.desc_unbound,
    v[7] = p->diag2.exec.pipe.desc_unaligned, v[8] = p->diag2.exec.pipe.desc_feedback, v[9] = p->diag2.exec.pipe.desc_failed, v[10] = p->diag2.exec.pipe.point_no_size, v[11] = p->diag2.exec.pipe.stub_fbfetch, v[12] = CNT(p).ext_unnorm_skipped;
}

/* the coordinate-lite record of the draw that was just handled (selected for data capture or not): the same translation lagfx_vk_cmd_set_region used, next to the guest's values */
static void cap_lite(a64_run_t *r) {
    lagfx_a64_cap_lite_in_t g;
    memset(&g, 0, sizeof g);
    for (int i = 0; i < 4; i++) g.vp[i] = r->region.m_vp_set ? (float)r->region.m_vp[i] : 0.0f, g.sc[i] = r->region.m_sc_set ? (uint32_t)(r->region.m_sc[i] > 0xffffffffull ? 0xffffffffull : r->region.m_sc[i]) : 0u;
    VkViewport tvp; VkRect2D tsc;
    const lagfx_vp_status_t st = lagfx_vk_region_to_vk(&r->region, r->rt_w, r->rt_h, true, &tvp, &tsc);
    g.vk_status = (uint32_t)st, g.rt_w = r->rt_w, g.rt_h = r->rt_h, g.mvp_set = r->region.m_vp_set ? 1u : 0u, g.msc_set = r->region.m_sc_set ? 1u : 0u, g.swap_events = r->p->diag2.exec.run.swap_events;
    g.pass_n = (uint64_t)CNT(r->p).passes, g.rt_ref = r->rts[0] ? (uint32_t)r->rts[0]->ref : 0u, g.pipe_ref = r->pipe ? r->pipe->ref : r->pipe_req_ref;
    if (st == LAGFX_VP_OK) { g.vk_vp[0] = tvp.x, g.vk_vp[1] = tvp.y, g.vk_vp[2] = tvp.width, g.vk_vp[3] = tvp.height; g.vk_sc[0] = tsc.offset.x, g.vk_sc[1] = tsc.offset.y, g.vk_sc[2] = (int32_t)tsc.extent.width, g.vk_sc[3] = (int32_t)tsc.extent.height; }
    lagfx_a64_cap_coord_lite(r->cap, &g);
}
static void cap_fill(a64_run_t *r, const cap_dinfo_t *di, lagfx_a64_cap_draw_in_t *o) {
    memset(o, 0, sizeof *o);
    const lagfx_a64_draw_t *d = &di->d;
    o->tag = 0, o->prim = d->prim, o->indexed = d->indexed, o->count = d->count, o->instances = d->instances, o->first_vertex = d->first_vertex, o->base_instance = d->base_instance, o->base_vertex = d->base_vertex;
    o->index_start = di->index_start, o->index_type = d->index_type, o->index_off = d->index_offset, o->ib = di->ib;
    for (int i = 0; i < 4; i++) o->vp[i] = r->region.m_vp_set ? (float)r->region.m_vp[i] : 0.0f, o->sc[i] = r->region.m_sc_set ? (uint32_t)(r->region.m_sc[i] > 0xffffffffull ? 0xffffffffull : r->region.m_sc[i]) : 0u;
    o->vp[4] = r->region.vp_znear, o->vp[5] = r->region.vp_zfar;
    {   /* the values handed to Vulkan for this draw (same translation lagfx_vk_cmd_set_region used), next to the guest's own */
        VkViewport tvp; VkRect2D tsc;
        const lagfx_vp_status_t st = lagfx_vk_region_to_vk(&r->region, r->rt_w, r->rt_h, true, &tvp, &tsc);
        o->vk_status = (uint32_t)st, o->rt_w = r->rt_w, o->rt_h = r->rt_h, o->mvp_set = r->region.m_vp_set ? 1u : 0u, o->msc_set = r->region.m_sc_set ? 1u : 0u;
        o->swap_events = r->p->diag2.exec.run.swap_events;
        if (st == LAGFX_VP_OK) { o->vk_vp[0] = tvp.x, o->vk_vp[1] = tvp.y, o->vk_vp[2] = tvp.width, o->vk_vp[3] = tvp.height, o->vk_vp[4] = tvp.minDepth, o->vk_vp[5] = tvp.maxDepth;
            o->vk_sc[0] = tsc.offset.x, o->vk_sc[1] = tsc.offset.y, o->vk_sc[2] = (int32_t)tsc.extent.width, o->vk_sc[3] = (int32_t)tsc.extent.height; }
    }
    o->cull = r->es.cull, o->winding = r->es.winding, memcpy(o->bias, r->es.bias, sizeof o->bias);
    o->depth_test = lagfx_a64_dss_depth_test(&r->es.dss), o->depth_write = r->es.dss.depth_write, o->depth_cmp = r->es.dss.depth_compare, o->stencil_test = lagfx_a64_dss_stencil_test(&r->es.dss);
    o->sref[0] = r->es.sref[0], o->sref[1] = r->es.sref[1];
    memcpy(o->blend_color, r->es.blend_color, sizeof o->blend_color);
    { const lagfx_a64_ds_face_t *fc[2] = { &r->es.dss.front, &r->es.dss.back }; uint32_t *dst[2] = { o->stencil_f, o->stencil_b };
      for (int i = 0; i < 2; i++) dst[i][0] = fc[i]->compare, dst[i][1] = fc[i]->fail_op, dst[i][2] = fc[i]->depth_fail_op, dst[i][3] = fc[i]->pass_op, dst[i][4] = fc[i]->read_mask, dst[i][5] = fc[i]->write_mask; }
    for (uint32_t i = 0; i < 4u && i < r->nslots; i++) if (r->rts[i]) o->color_fmts[i] = (uint32_t)r->rts[i]->format;
    o->ncolor_fmts = r->nslots;
    a64_pipe_t *pp = r->pipe;
    if (!pp) return;
    const lagfx_pipeline_desc_t *pd = &pp->src.desc;
    o->pipe_ref = pp->ref, o->pipe_gen = pp->h.gen, o->pipe_hash = pp->src.blob_hash;
    o->vs = pd->vertex_spv, o->vs_bytes = pd->vertex_spv_bytes, o->fs = pd->fragment_spv, o->fs_bytes = pd->fragment_spv_bytes;
    o->fs_run_id = r->fsrun.id, o->fs_run_bytes = r->fsrun.bytes, o->fs_run_spv = r->fsrun.spv, snprintf(o->fs_run_src, sizeof o->fs_run_src, "%s", r->fsrun.src);
    o->vtx_slot = pp->src.vertex_buffer_index, o->vtx_stride = pd->vtx_stride;
    if (pd->vtx_nbind >= 2u) o->vtx_slot = pd->vtx_b_slot[0];
    if (pd->n_vtx_inputs && o->vtx_slot < A64_MAX_VB) o->vb = r->vb[o->vtx_slot].b, o->vb_off = r->vb[o->vtx_slot].off;
    {   /* the step function / rate of every stream, in the descriptor's own (Metal) numbering: plus1 = 0 is the default perVertex / 1 */
        const uint32_t ns = pd->vtx_nbind >= 2u ? (pd->vtx_nbind < 4u ? pd->vtx_nbind : 4u) : 1u;
        for (uint32_t j = 0; j < ns; j++) {
            const uint32_t sf = lagfx_pdesc_step_func_plus1(pd, j), sr = lagfx_pdesc_step_rate_plus1(pd, j);
            o->stream[j].slot = ns >= 2u ? pd->vtx_b_slot[j] : o->vtx_slot, o->stream[j].stride = ns >= 2u ? pd->vtx_b_stride[j] : pd->vtx_stride;
            o->stream[j].step_func = sf ? sf - 1u : 1u, o->stream[j].step_rate = sr ? sr - 1u : 1u;
        }
        o->vtx_step_func = o->stream[0].step_func, o->vtx_step_rate = o->stream[0].step_rate;
        o->n_stream = ns >= 2u ? ns : 0u;
    }
    o->n_vtx_in = pd->n_vtx_inputs < 8u ? pd->n_vtx_inputs : 8u;
    for (uint32_t i = 0; i < o->n_vtx_in; i++) o->vtx_in_loc[i] = pd->vtx_in_loc[i], o->vtx_in_comp[i] = pd->vtx_in_comp[i], o->vtx_in_class[i] = pd->vtx_in_class[i];
    o->vtx_fmt_mask = lagfx_pdesc_vtxmask(pd), o->vtx_fmt_valid = pd->vtx_fmt_valid;
    o->n_attr = pd->n_pso_attrs < 8u ? pd->n_pso_attrs : 8u;
    for (uint32_t i = 0; i < o->n_attr; i++) o->attr_fmt[i] = pd->pso_attr_fmt[i], o->attr_off[i] = pd->pso_attr_off[i], o->attr_slot[i] = pd->pso_attr_buf_known ? pd->pso_attr_buf[i] : o->vtx_slot;
    o->blend_set = pd->blend_set, o->blend = pd->blend_enable, o->blend_rgb[0] = pd->blend_src_rgb, o->blend_rgb[1] = pd->blend_dst_rgb, o->blend_rgb[2] = pd->blend_op_rgb;
    o->blend_a[0] = pd->blend_src_a, o->blend_a[1] = pd->blend_dst_a, o->blend_a[2] = pd->blend_op_a, o->write_mask = pd->color_write_mask;
    for (uint32_t i = 0; i < pp->src.n_bind && i < LAGFX_A64_MAX_BINDINGS; i++) {
        lagfx_a64_cap_bind_in_t *b = &o->binds[o->nbind++];
        int16_t mis = pp->src.bind[i].metal_index;
        uint32_t mi = (uint32_t)mis, st = pp->src.bind[i].stage;
        b->binding = pp->src.bind[i].binding, b->kind = pp->src.bind[i].kind, b->stage = st, b->idx = mi, b->writable = pp->src.bind[i].writable;
        if (mis < 0) continue;
        if (b->kind == LAGFX_A64_BIND_BUFFER) {
            if (st ? mi < A64_MAX_FB : mi < A64_MAX_VB) {
                b->obj = st ? r->fb[mi].b : r->vb[mi].b, b->off = st ? r->fb[mi].off : r->vb[mi].off;
                if (b->obj) b->range = b->off < b->obj->length ? b->obj->length - b->off : 0;
            }
        } else if (b->kind == LAGFX_A64_BIND_IMAGE) {
            if (mi < A64_MAX_FB) b->obj = st ? r->ftex[mi] : r->vtex[mi];
        } else if (b->kind == LAGFX_A64_BIND_SAMPLER) {
            if (mi >= A64_MAX_FSAMP) continue;
            a64_samp_t *sm = st ? r->fsamp[mi] : r->vsamp[mi];
            VkSampler ov = (st ? r->fvar : r->vvar)[mi];
            if (!sm) continue;
            b->has_samp = true, b->samp.ref = (st ? r->fsref : r->vsref)[mi], b->samp.gen = sm->h.gen, b->samp.ci = sm->ci, b->samp.mip = sm->mip, b->samp.lod_lo = sm->ci.minLod, b->samp.lod_hi = sm->ci.maxLod;
            for (uint32_t k = 0; ov && k < sm->nvar; k++) if (sm->var[k].s == ov) { b->samp.lod_lo = sm->var[k].lo, b->samp.lod_hi = sm->var[k].hi; break; }
        }
    }
    for (uint32_t j = 1; j < o->n_stream && o->nbind < LAGFX_A64_MAX_BINDINGS; j++) {   /* vertex streams 1.. of a layout with several vertex buffers: their buffers are snapshotted like any bound buffer (kind=vertex, binding = stream, idx = Metal slot); a full table leaves the stream out, and the replay then refuses (the draw declares vtx_nstream) */
        lagfx_a64_cap_bind_in_t *b = &o->binds[o->nbind++];
        const uint32_t sl = o->stream[j].slot;
        b->binding = j, b->kind = LAGFX_A64_BIND_VERTEX, b->stage = 0, b->idx = sl, b->writable = 0;
        if (sl < A64_MAX_VB && r->vb[sl].b) { b->obj = r->vb[sl].b, b->off = r->vb[sl].off, b->range = b->off < b->obj->length ? b->obj->length - b->off : 0; }
    }
}

/* Per-draw diagnostics (draw_diag.h): counters before / after one draw classify its outcome; the event goes into the bounded table, nothing is formatted here. */
enum { DD_C_DRAWS, DD_C_SKIPPED, DD_C_NOPIPE, DD_C_UB_BUF, DD_C_UB_IN, DD_C_UB_SI, DD_C_UB_TEX, DD_C_UB_VIEW, DD_C_UB_SAMP, DD_C_NOTGT, DD_C_NOVB, DD_C_NOIB, DD_C_PRIM, DD_C_INDBAD, DD_C_UNAL, DD_C_FB, DD_C_DFAIL,
       DD_C_NOSIZE, DD_C_FBF, DD_C_UNNORM, DD_C_ZERO, DD_C_BADREC, DD_C_TILE, DD_C_N };
_Static_assert(LAGFX_LR__COUNT <= 12, "state.h legacy_pipe_why[] / legacy_begin_why[] hold LAGFX_LR__COUNT entries");
_Static_assert(DD_C_N == LAGFX_DD_NCTR, "draw_diag.c ctr_name[] must match the DD_C_* enum");
static void dd_counters(lagfx_protocol_t *p, uint64_t *v) {
    const __typeof__(p->diag2.exec.pipe) *Q = &p->diag2.exec.pipe;
    v[DD_C_DRAWS] = CNT(p).draws, v[DD_C_SKIPPED] = CNT(p).draws_skipped, v[DD_C_NOPIPE] = CNT(p).no_pipeline, v[DD_C_UB_BUF] = Q->desc_unbound_why[0], v[DD_C_UB_IN] = Q->desc_unbound_why[1],
    v[DD_C_UB_SI] = Q->desc_unbound_why[2], v[DD_C_UB_TEX] = Q->desc_unbound_why[3], v[DD_C_UB_VIEW] = Q->desc_unbound_why[4], v[DD_C_UB_SAMP] = Q->desc_unbound_why[5], v[DD_C_NOTGT] = CNT(p).no_target,
    v[DD_C_NOVB] = CNT(p).no_vertex_buf, v[DD_C_NOIB] = CNT(p).no_index_buf, v[DD_C_PRIM] = CNT(p).prim_unsupported, v[DD_C_INDBAD] = CNT(p).ext_draw_indirect_bad, v[DD_C_UNAL] = Q->desc_unaligned,
    v[DD_C_FB] = Q->desc_feedback, v[DD_C_DFAIL] = Q->desc_failed, v[DD_C_NOSIZE] = Q->point_no_size, v[DD_C_FBF] = Q->stub_fbfetch, v[DD_C_UNNORM] = CNT(p).ext_unnorm_skipped, v[DD_C_ZERO] = CNT(p).ext_draw_zero,
    v[DD_C_BADREC] = CNT(p).bad_rec, v[DD_C_TILE] = p->diag2.exec.tile.draws_ignored;
}
/* Bounded capture of the fragment config buffers (Buffer0 52 B, Buffer1 224 B, Buffer4 16 B colorP) for the uber-shader red-border analysis. Policy (budgets, dedup)
 * is in cfg_capture.c. Target = fragment function name contains LAGFX_CFG_FS (default A2Xghfc), known also when the Vulkan build failed (r->pipe is the guest pipeline).
 * Bytes: the host mirror when it is current and not GPU-dirty (src=mirror), else a read-only read of the guest pages (src=guest; guest copy = what the app wrote, NOT
 * GPU output; gpu_dirty is printed). No GPU readback, no state change. Process-wide state: one VM per process is the production case. */
static void dd_cfg_capture(a64_run_t *r, lagfx_protocol_t *p, const lagfx_draw_ev_t *ev) {
    static lagfx_cfgcap_t cap;
    static const unsigned slot[3] = { 0, 1, 4 }, want[3] = { 52, 224, 16 };
    const char *fsn = r->pipe ? r->pipe->src.fs_name : "";
    bool target = fsn[0] && strstr(fsn, lagfx_cfg_target()) != NULL, bad = ev->reason != LAGFX_DD_OK;
    if (!lagfx_cfgcap_want(&cap, target, bad)) return;
    uint8_t bytes[3][224]; const char *st[3], *src[3]; bool ok[3]; uint64_t key = 1469598103934665603ull;
    uint32_t id[4] = { ev->task, ev->fs, ev->pso, ev->rt_ref }; key = lagfx_cfgcap_key(key, id, sizeof id), key = lagfx_cfgcap_key(key, &bad, 1);
    for (unsigned i = 0; i < 3; i++) {
        const lagfx_a64_obj_t *o = slot[i] < A64_MAX_FB ? r->fb[slot[i]].b : NULL; uint64_t off = slot[i] < A64_MAX_FB ? r->fb[slot[i]].off : 0;
        ok[i] = false, st[i] = "unbound", src[i] = "-";
        if (!o) continue;
        if (off > o->length || want[i] > o->length - off) { st[i] = "range"; continue; }   /* overflow-safe: a guest-chosen offset near 2^64 must not wrap */
        if (o->map && o->host_valid && !o->gpu_dirty) { memcpy(bytes[i], o->map + off, want[i]), ok[i] = true, st[i] = "ok", src[i] = "mirror"; }
        else if (o->has_pages && r->task && lagfx_arm64_task_read(p, r->task, (o->vpage << 14) + off, bytes[i], want[i])) ok[i] = true, st[i] = "ok", src[i] = "guest";
        else st[i] = "unreadable";
        if (ok[i]) key = lagfx_cfgcap_key(key, bytes[i], want[i]);
        key = lagfx_cfgcap_key(key, st[i], 3);
    }
    int d = lagfx_cfgcap_decide(&cap, target, bad, ok[0] && ok[1], key);
    if (d == LAGFX_CFGCAP_SKIP) return;
    char hx[3][2 * 224 + 1];
    for (unsigned i = 0; i < 3; i++) { hx[i][0] = 0; if (ok[i]) for (unsigned k = 0; k < want[i]; k++) snprintf(hx[i] + 2 * k, 3, "%02x", bytes[i][k]); }
    char meta[3][96];
    for (unsigned i = 0; i < 3; i++) { const lagfx_a64_obj_t *o = slot[i] < A64_MAX_FB ? r->fb[slot[i]].b : NULL;
        snprintf(meta[i], sizeof meta[i], "ref=%u off=%llu len=%u hv=%d dirty=%d", o ? o->ref : 0u, (unsigned long long)(slot[i] < A64_MAX_FB ? r->fb[slot[i]].off : 0), want[i], o ? (int)o->host_valid : -1, o ? (int)o->gpu_dirty : -1); }
    LAGFX_WARN("g7-draw-cfg%s: %s %s task=%u pass=%u draw=%u pso=%u fs=%08x fsn=%s rt0_ref=%u rt0=%ux%u fmt=%u reason=%d | b0[%s %s %s]=%s | b1[%s %s %s]=%s | b4[%s %s %s]=%s",
        d == LAGFX_CFGCAP_EMIT_MISS ? "-miss" : "", target ? "TARGET" : "other", bad ? "NOT_DRAWN" : "drawn", ev->task, ev->pass, ev->draw, ev->pso, ev->fs, fsn[0] ? fsn : "?", ev->rt_ref, ev->rt_w, ev->rt_h, ev->rt_fmt, (int)ev->reason,
        st[0], src[0], meta[0], hx[0], st[1], src[1], meta[1], hx[1], st[2], src[2], meta[2], hx[2]);
}

static void dd_report(a64_run_t *r, lagfx_protocol_t *p, struct lagfx_draw_diag *dd, const uint64_t *b) {
    uint64_t a[DD_C_N]; dd_counters(p, a);
    lagfx_draw_ev_t ev; memset(&ev, 0, sizeof ev);
    ev.task = r->task ? r->task->id : 0, ev.draw = r->exec_draw, ev.pass = CNT(p).passes, ev.slot = -1;
    ev.pso = r->pipe_req_ref;   /* the requested ref, also when the resolver failed (no r->pipe): was pso 0 */
    if (r->pipe) ev.pso = r->pipe->ref, ev.vs = (uint32_t)(r->pipe->src.vs_hash >> 32), ev.fs = (uint32_t)(r->pipe->src.fs_hash >> 32);
    if (r->rts[0]) ev.rt_w = r->rts[0]->width, ev.rt_h = r->rts[0]->height, ev.rt_fmt = (uint32_t)r->rts[0]->format;
    if (r->rts[0]) ev.rt_ref = (uint32_t)r->rts[0]->ref, ev.rt_map = (uint32_t)(r->rts[0]->ms ? r->rts[0]->mapping : 0u);
    if (r->rts[1]) ev.rt1_ref = (uint32_t)r->rts[1]->ref, ev.rt1_map = (uint32_t)(r->rts[1]->ms ? r->rts[1]->mapping : 0u), ev.rt1_w = r->rts[1]->width, ev.rt1_h = r->rts[1]->height;
#define CH(i) (a[i] != b[i])
    if (CH(DD_C_DRAWS)) ev.reason = LAGFX_DD_OK;
    else if (CH(DD_C_NOPIPE)) ev.reason = LAGFX_DD_NO_PIPELINE, ev.why = r->pipe_failed ? "unresolved" : !r->pipe_set ? "none_set" : "vk_build_or_bind";   /* set_pipeline leaves pipe_set false when tag 116's pipeline did not resolve: pipe_failed has to be asked first or every unresolved pipeline reads as "none_set" */
    else if (CH(DD_C_UB_BUF) || CH(DD_C_UB_TEX) || CH(DD_C_UB_VIEW) || CH(DD_C_UB_IN) || CH(DD_C_UB_SI) || CH(DD_C_UB_SAMP)) {
        ev.reason = CH(DD_C_UB_BUF) ? LAGFX_DD_UNBOUND_BUF : (CH(DD_C_UB_SAMP) && !CH(DD_C_UB_TEX) && !CH(DD_C_UB_VIEW)) ? LAGFX_DD_OTHER : LAGFX_DD_UNBOUND_TEX;
        if (ev.reason == LAGFX_DD_OTHER) ev.why = "unbound_sampler";
        ev.bkind = r->ddm.bkind, ev.stage = r->ddm.stage, ev.slot = r->ddm.slot, ev.vkb = r->ddm.vkb, ev.bref = r->ddm.ref;
    } else {
        static const struct { int c; const char *n; } nm[] = { { DD_C_NOTGT, "no_target" }, { DD_C_NOVB, "no_vertex_buf" }, { DD_C_NOIB, "no_index_buf" }, { DD_C_PRIM, "prim_unsupported" }, { DD_C_INDBAD, "indirect_bad" },
            { DD_C_UNAL, "desc_unaligned" }, { DD_C_FB, "desc_feedback" }, { DD_C_DFAIL, "desc_failed" }, { DD_C_NOSIZE, "point_no_size" }, { DD_C_FBF, "stub_fbfetch" }, { DD_C_UNNORM, "unnorm_skipped" },
            { DD_C_ZERO, "zero_draw" }, { DD_C_BADREC, "bad_rec" }, { DD_C_TILE, "tile_pipeline" } };
        ev.reason = LAGFX_DD_OTHER, ev.why = "unclassified";
        for (unsigned i = 0; i < sizeof nm / sizeof *nm; i++) if (CH(nm[i].c)) { ev.why = nm[i].n; break; }
    }
    for (unsigned i = 2; i < DD_C_N; i++) if (CH(i)) ev.chg |= 1u << i;   /* every skip counter that moved (draws / skipped excluded) */
#undef CH
    dd_cfg_capture(r, p, &ev);
    lagfx_draw_diag_record(dd, &ev);
}

static void draw_cmd_dd(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n);
static void draw_cmd_plain(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n);
static void draw_cmd(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n) {
    if (lagfx_draw_diag_get(p)) { draw_cmd_dd(r, p, tag, rec, n); return; }   /* disabled (G7_DRAW_DIAG=0): this one load and branch is all that runs */
    draw_cmd_plain(r, p, tag, rec, n);
}
/* LAGFX_ARM64_NAN_ATTR: one executed draw of the open pass, for a draw capture did not select (or with capture off) */
static void nan_note_draw(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const cap_dinfo_t *di) {
    lagfx_a64_cap_draw_in_t *in = malloc(sizeof *in);
    if (!in) return;
    cap_fill(r, di, in);
    in->tag = tag;
    lagfx_a64_nan_draw(r->nan, (uint64_t)CNT(p).draws, in, r->pipe ? r->pipe->src.fs_name : NULL);
    free(in);
}
static void draw_cmd_plain(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n) {
    if (r->nan_pass && r->rendering && lagfx_a64_nan_split_wanted(r->nan, r->ms.samples)) {   /* LAGFX_ARM64_NAN_ATTR_DRAWS (default off): copy the float attachments between two draws (suspend / resume as a tile dispatch does; a multisampled pass is refused and counted) */
        tile_suspend(r); lagfx_a64_nan_mid(r->nan);
        if (!tile_resume(r)) lagfx_a64_nan_split_result(r->nan, false, true);
    }
    lagfx_a64_exec_trace("draw", "tag=%u pipe=%u executed_so_far=%llu skipped_so_far=%llu swaps=%llu", tag, r->pipe ? r->pipe->ref : r->pipe_req_ref, (unsigned long long)CNT(p).draws, (unsigned long long)CNT(p).draws_skipped, (unsigned long long)CNT(p).swap_events);
    if (!r->cap && !r->nan_pass) { draw_cmd_inner(r, p, tag, rec, n, NULL); return; }
    if (!r->cap) {   /* NaN attribution only: what the executed draw used (pipeline, blend, sampled textures), nothing else */
        const uint64_t dn0 = CNT(p).draws; cap_dinfo_t dn; memset(&dn, 0, sizeof dn);
        draw_cmd_inner(r, p, tag, rec, n, &dn);
        if (dn.have && CNT(p).draws != dn0) nan_note_draw(r, p, tag, &dn);
        return;
    }
    bool sel = false;
    uint32_t dn = lagfx_a64_cap_draw_enter(r->cap, r->pipe ? r->pipe->ref : r->pipe_req_ref, &sel);
    if (!sel) {   /* not selected for data capture: still one coordinate-lite record (no blob, no budget) */
        if (!lagfx_a64_cap_coord_lite_on() && !r->nan_pass) { draw_cmd_inner(r, p, tag, rec, n, NULL); return; }
        const uint64_t dn0 = CNT(p).draws; cap_dinfo_t dl; memset(&dl, 0, sizeof dl);
        draw_cmd_inner(r, p, tag, rec, n, &dl);
        if (dl.have && lagfx_a64_cap_coord_lite_on()) cap_lite(r);
        if (dl.have && r->nan_pass && CNT(p).draws != dn0) nan_note_draw(r, p, tag, &dl);
        return;
    }
    uint64_t c0[13], d0 = CNT(p).draws, s0 = CNT(p).draws_skipped;
    cap_counters(p, c0);
    cap_dinfo_t di;
    memset(&di, 0, sizeof di);
    memset(&r->fsrun, 0, sizeof r->fsrun);
    draw_cmd_inner(r, p, tag, rec, n, &di);
    if (!di.have) return;   /* not decodable / zero-sized: no record */
    cap_lite(r);
    lagfx_a64_cap_draw_in_t *in = malloc(sizeof *in);
    if (!in) return;
    cap_fill(r, &di, in);
    in->tag = tag;
    if (CNT(p).draws != d0) lagfx_a64_cap_draw(r->cap, dn, NULL, in);
    else if (CNT(p).draws_skipped != s0) { in->fs_run_src[0] = 0, in->fs_run_spv = NULL; lagfx_a64_cap_draw(r->cap, dn, cap_skip_reason(r, p, c0), in); }
    if (r->nan_pass && CNT(p).draws != d0) lagfx_a64_nan_draw(r->nan, (uint64_t)CNT(p).draws, in, r->pipe ? r->pipe->src.fs_name : NULL);
    free(in);
}

static void draw_cmd_dd(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n) {
    uint64_t b[DD_C_N]; dd_counters(p, b);
    memset(&r->ddm, 0, sizeof r->ddm), r->ddm.slot = -1;
    draw_cmd_plain(r, p, tag, rec, n);
    dd_report(r, p, lagfx_draw_diag_get(p), b);
}

/* Tile records (arm64_tile.c). A dispatch cannot run inside a dynamic-rendering instance: tile_suspend ends it (attachments -> GENERAL), the compute dispatch is
 * recorded by arm64_tile.c, tile_resume begins the same instance again with the original attachments but LOAD ops, so their contents are preserved. */
static void tile_suspend(void *c) {
    a64_run_t *r = c;
    lagfx_translate_render_end(&r->rs);
    for (uint32_t i = 0; i < r->nslots && i < 4u; i++) if (r->rts[i]) lagfx_a64_res_target_end(r->x, r->rts[i]);
    if (r->dsobj) lagfx_a64_res_ds_end(r->x, r->dsobj);
    r->rendering = false;
}
static bool tile_resume(void *c) {
    a64_run_t *r = c;
    VkRenderingAttachmentInfo ca[4], dai = r->rsnap.dai, sai = r->rsnap.sai;
    memcpy(ca, r->rsnap.ca, sizeof ca);
    uint32_t begun = 0;
    bool ok = true;
    for (uint32_t i = 0; ok && i < 4u; i++) {
        if (!ca[i].imageView || !r->rts[i]) continue;
        VkImageView v; uint32_t w, h;
        if (!LAGFX_SUB_CALL(LAGFX_SUB_SYNC, lagfx_a64_res_target_begin(r->x, r->rts[i], &v, &w, &h))) { ok = false; break; }
        begun |= 1u << i;   /* target_begin took the image into the attachment layout: undone below on any failure */
        if ((r->rt_lv[i] || r->rt_sl[i]) && (!lagfx_a64_res_target_level(r->x, r->rts[i], r->rt_lv[i], r->rt_sl[i], &v, &w, &h) || w != r->rt_w || h != r->rt_h)) { ok = false; break; }   /* the level / slice the pass began on, not level 0 */
        ca[i].imageView = v, ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    }
    bool dbegun = false;
    if (ok && r->dsobj) {
        VkImageView v; uint32_t w, h;
        if (LAGFX_SUB_CALL(LAGFX_SUB_SYNC, lagfx_a64_res_ds_begin(r->x, r->dsobj, &v, &w, &h))) { dbegun = true, dai.imageView = sai.imageView = v, dai.loadOp = sai.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; }
        else ok = false;
    }
    VkFormat cfmt[4] = { VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED };
    for (uint32_t q = 0; q < 4u; q++) if (r->rts[q]) cfmt[q] = r->rts[q]->format;
    r->rs.legacy_refuse = 0;
    if (ok && LAGFX_SUB_CALL(LAGFX_SUB_FB, lagfx_translate_render_begin_fmt(r->vk, &r->rs, lagfx_a64_res_cmdbuf(r->x), r->rsnap.img, r->rt_w, r->rt_h, ca, r->nslots,
                                               r->rsnap.has_d ? &dai : NULL, r->rsnap.has_s ? &sai : NULL,
                                               cfmt, r->dsobj ? r->dsobj->format : VK_FORMAT_UNDEFINED, r->ms.samples > 1u ? r->ms.samples : 1u)) == LAGFX_OK) {
        r->rendering = true, r->bound_vk = VK_NULL_HANDLE, r->last_fetch = false, r->es.dirty = true;
        return true;
    }
    if (r->rs.legacy_refuse && r->rs.legacy_refuse < LAGFX_LR__COUNT) r->p->diag2.exec.pipe.legacy_begin_why[r->rs.legacy_refuse]++;
    for (uint32_t i = 0; i < 4u; i++) if (begun & (1u << i)) lagfx_a64_res_target_end(r->x, r->rts[i]);
    if (dbegun) lagfx_a64_res_ds_end(r->x, r->dsobj);
    return false;   /* the pass goes on without rendering: its draws are counted as no_target */
}
static void tile_tag(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n) {
    if (r->ms.samples > 1u) { p->diag2.exec.msaa.tile_ms_refused++; tag_partial(p, tag); return; }   /* a tile dispatch suspends and resumes the pass: not modelled with a resolve / multisampled attachments */
    if (!r->tile) r->tile = lagfx_a64_tile_new(r->vk);
    if (!r->tile) { tag_unsup(p, tag); return; }
    if (tag == LAGFX_A64_TAG_TILE_DISPATCH || tag == LAGFX_A64_TAG_TILE_REGION || tag == LAGFX_A64_TAG_TILE_REGION_RT) {
        lagfx_a64_tile_disp_t d;
        if (!lagfx_a64_tile_decode_dispatch(tag, rec, n, &d)) { CNT(p).bad_rec++; p->diag2.exec.tile.skip_bad_rec++; tag_unsup(p, tag); return; }
        if (!r->rendering) { p->diag2.exec.tile.skip_no_pass++; tag_partial(p, tag); return; }
        if (!r->pipe_set || !r->pipe || !r->pipe->src.tile) { p->diag2.exec.tile.skip_no_pipe++; tag_partial(p, tag); return; }
        lagfx_a64_tile_env_t e = { .p = p, .x = r->x, .nslots = r->nslots, .tgt_w = r->rt_w, .tgt_h = r->rt_h, .rt_lv = r->rt_lv, .rt_sl = r->rt_sl, .ctx = r, .suspend = tile_suspend, .resume = tile_resume };
        memcpy(e.rts, r->rts, sizeof e.rts);
        if (lagfx_a64_tile_dispatch(r->tile, r->pipe->src.tile, &e, &d)) tag_done(p, tag); else tag_partial(p, tag);
        return;
    }
    int rc = lagfx_a64_tile_bind_tag(r->tile, p, r->x, r->task->id, tag, rec, n);
    if (rc == 0) tag_done(p, tag); else if (rc == 1) tag_partial(p, tag); else { CNT(p).bad_rec++; tag_unsup(p, tag); }
}

/* One supported tag, already inside an open pass. Reached from the existing render_inner_ops.c handlers through lagfx_a64_exec_render_op. */
static void render_tag(a64_run_t *r, lagfx_protocol_t *p, uint32_t tag, const uint8_t *rec, uint32_t n) {
    LAGFX_SUB_GUARD(LAGFX_SUB_RECORD);
    switch (tag) {
    case 26: begin_pass(r, p, rec, n); break;
    case 116: set_pipeline(r, p, rec, n); break;
    case 125: case 110: {                    /* {index, count}, {ref, offset u64}... */
        if (n < 8u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        uint32_t index = R32(0), count = R32(4);
        if (count > A64_MAX_VB || (uint64_t)n < 8u + 12ull * count) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        for (uint32_t i = 0; i < count && index + i < A64_MAX_VB; i++) {
            uint32_t bref = R32(8 + i * 12);
            lagfx_a64_obj_t *b = lagfx_a64_res_object(r->x, bref);
            uint32_t bwhy = b ? (b->kind != LAGFX_A64_BUFFER ? 2u : 3u) : 1u, e3[3] = { 0, 0, 0 };
            if (b && b->kind != LAGFX_A64_BUFFER) b = NULL;
            if (!b) (void)lagfx_a64_objects_read_entry(p, r->task, bref, e3);
            if (tag == 125 && index + i < A64_MAX_VB) r->vbmiss[index + i].ref = bref, r->vbmiss[index + i].why = b ? 3u : bwhy, r->vbmiss[index + i].type = e3[0] & 0xffu;
            else if (tag == 110 && index + i < A64_MAX_FB) r->fbmiss[index + i].ref = bref, r->fbmiss[index + i].why = b ? 3u : bwhy, r->fbmiss[index + i].type = e3[0] & 0xffu;
            uint64_t off = lagfx_le64(rec + 12 + i * 12);
            if (tag == 125) r->vb[index + i].b = b, r->vb[index + i].off = off, r->vb[index + i].has_stride = false, r->vb[index + i].stride = 0;
            else if (index + i < A64_MAX_FB) r->fb[index + i].b = b, r->fb[index + i].off = off;
        }
        tag_done(p, tag);
        break;
    }
    case 126: case 111:                      /* {index, offset u64} */
        if (n < 12u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        {
            uint32_t idx = R32(0);
            if (tag == 126 && idx < A64_MAX_VB) r->vb[idx].off = lagfx_le64(rec + 4);
            if (tag == 111 && idx < A64_MAX_FB) r->fb[idx].off = lagfx_le64(rec + 4);
            tag_done(p, tag);
        }
        break;
    case 165: {                              /* setVertexBuffers:offsets:attributeStrides:withRange: {index u32, count u32}, then count x {ref u32, offset u64, stride u64} (20 bytes each, packed; Apple's host pvg_metal.m: count <= 31, size >= 8 + 20 * count) */
        if (n < 8u) { CNT(p).bad_rec++; CNT(p).vbs_bad++; tag_unsup(p, tag); break; }
        uint32_t index = R32(0), count = R32(4);
        if (count > 31u || (uint64_t)n < 8u + 20ull * count) { CNT(p).bad_rec++; CNT(p).vbs_bad++; tag_unsup(p, tag); break; }
        for (uint32_t i = 0; i < count && index + i < A64_MAX_VB; i++) {
            uint32_t bref = R32(8 + i * 20);
            lagfx_a64_obj_t *b = lagfx_a64_res_object(r->x, bref);
            uint32_t bwhy = b ? (b->kind != LAGFX_A64_BUFFER ? 2u : 3u) : 1u, e3[3] = { 0, 0, 0 };
            if (b && b->kind != LAGFX_A64_BUFFER) b = NULL;
            if (!b) (void)lagfx_a64_objects_read_entry(p, r->task, bref, e3);
            r->vbmiss[index + i].ref = bref, r->vbmiss[index + i].why = b ? 3u : bwhy, r->vbmiss[index + i].type = e3[0] & 0xffu;
            r->vb[index + i].b = b, r->vb[index + i].off = lagfx_le64(rec + 12 + i * 20);
            r->vb[index + i].stride = lagfx_le64(rec + 20 + i * 20), r->vb[index + i].has_stride = true;
            CNT(p).vbs_slots++;
        }
        CNT(p).vbs_tags++;
        tag_partial(p, tag);                 /* the buffer and offset are applied exactly; the stride is only compared with the pipeline's (vbs_draws_*), it does not change the vertex fetch */
        break;
    }
    case 166:                                /* setVertexBufferOffset:attributeStride:atIndex: {index u32, offset u64, stride u64} */
        if (n < 20u) { CNT(p).bad_rec++; CNT(p).vbs_bad++; tag_unsup(p, tag); break; }
        {
            uint32_t idx = R32(0);
            if (idx < A64_MAX_VB) r->vb[idx].off = lagfx_le64(rec + 4), r->vb[idx].stride = lagfx_le64(rec + 12), r->vb[idx].has_stride = true, CNT(p).vbs_slots++;
            CNT(p).vbs_tags++;
            tag_partial(p, tag);
        }
        break;
    case 114: case 112: case 129: case 127: {   /* {index, count}, refs: fragment (114 / 112) and vertex (129 / 127) textures / samplers */
        if (n < 8u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        const bool vs = tag == 129u || tag == 127u, tex = tag == 114u || tag == 129u;
        lagfx_a64_obj_t **tt = vs ? r->vtex : r->ftex; a64_samp_t **ss = vs ? r->vsamp : r->fsamp; VkSampler *vv = vs ? r->vvar : r->fvar;
        uint32_t index = R32(0), count = R32(4), lim = tex ? A64_MAX_FB : A64_MAX_FSAMP;
        if (count > lim || (uint64_t)n < 8u + 4ull * count) {
            if (tex) for (uint32_t i = 0; i < count && index + i < lim; i++) { a64_texmiss_t *mm = &(vs ? r->vmiss : r->fmiss)[index + i]; memset(mm, 0, sizeof *mm), mm->dg.why = TEXWHY_RECORD_BAD; }
            CNT(p).bad_rec++; tag_unsup(p, tag); break;
        }
        for (uint32_t i = 0; i < count && index + i < lim; i++) {
            if (tex) {   /* only textures the mirror already holds (the exec's resource list): creating + uploading one now would record copies inside the pass */
                uint32_t tref = R32(8 + i * 4);
                lagfx_a64_obj_t *t = lagfx_a64_res_lookup(p, r->task->id, tref);
                tt[index + i] = t && t->kind == LAGFX_A64_TEXTURE ? t : NULL;
                a64_texmiss_t *mm = &(vs ? r->vmiss : r->fmiss)[index + i];
                memset(mm, 0, sizeof *mm);
                if (!tt[index + i]) mm->ref = tref, (void)lagfx_a64_res_diagnose(p, r->task->id, tref, &mm->dg);   /* why not: counted per reason when a draw needs it */
            } else ss[index + i] = get_kind(r, p, r->task, R32(8 + i * 4), K_SAMP), vv[index + i] = VK_NULL_HANDLE, (vs ? r->vsref : r->fsref)[index + i] = R32(8 + i * 4);
        }
        if (vs) CNT(p).ext_vs_tex_binds++;
        tag_done(p, tag);
        break;
    }
    case 104: {                              /* setDepthStencilState {ref u32}: ref 0 = the default state (no depth test, no write, stencil off) */
        if (n < 4u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        uint32_t ref = R32(0);
        a64_dss_t *o = ref ? (a64_dss_t *)get_kind(r, p, r->task, ref, K_DSS) : NULL;
        lagfx_a64_dss_default(&r->es.dss);
        r->es.dirty = true;
        if (o) { r->es.dss = o->d; CNT(p).dss_bound++; tag_done(p, tag); }
        else if (!ref) tag_done(p, tag);
        else { CNT(p).dss_unresolved++; tag_partial(p, tag); }   /* not a decodable depth/stencil object: the default (no depth test) stays, as when no state is bound */
        break;
    }
    case 119:                                /* setStencilReferenceValue / setStencilFront:back: {front u32, back u32} (the one-value selector writes it twice) */
        if (n < 8u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        r->es.sref[0] = R32(0), r->es.sref[1] = R32(4), r->es.dirty = true;
        CNT(p).stencil_ref_set++;
        tag_done(p, tag);
        break;
    case 101: {                              /* setBlendColor {red f32, green f32, blue f32, alpha f32} (render_inner_ops.c 0x65 SetBlendColor, 16 bytes): the constant of the blend factors 11..14; read by the next draw of a pipeline with dynamic blend constants */
        if (n < 16u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        lagfx_a64_blend_color_decode(rec, r->es.blend_color);
        CNT(p).blend_color_set++;
        tag_done(p, tag);
        break;
    }
    case 107: case 115: {                    /* setCullMode (0 none, 1 front, 2 back) / setFrontFacingWinding (0 clockwise, 1 counter-clockwise): {mode u64} */
        if (n < 8u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        uint64_t m = lagfx_le64(rec);
        if (m > (tag == 107 ? 2u : 1u)) { tag_unsup(p, tag); break; }
        if (tag == 107) r->es.cull = (uint32_t)m, CNT(p).cull_set++; else r->es.winding = (uint32_t)m, CNT(p).winding_set++;
        r->es.dirty = true;
        tag_done(p, tag);
        break;
    }
    case 108: {                              /* setDepthBias:slopeScale:clamp: {bias f32, slope f32, clamp f32} */
        if (n < 12u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        for (int i = 0; i < 3; i++) { uint32_t u = R32(4 * i); float f; memcpy(&f, &u, 4); r->es.bias[i] = f == f ? f : 0.0f; }
        r->es.dirty = true;
        CNT(p).bias_set++;
        tag_done(p, tag);
        break;
    }
    case 117:                                /* MTLScissorRect: x, y, width, height as u64 */
        if (n < 32u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        for (int i = 0; i < 4; i++) r->region.m_sc[i] = lagfx_le64(rec + 8 * i);   /* kept whole: the clamp to the target happens at record time (lagfx_vk_region_to_vk) */
        r->region.m_sc_set = true;
        tag_done(p, tag);
        break;
    case 118: {                              /* setScissorRects: a header, then n MTLScissorRect (32 bytes each): Apple's host takes head = size % 32 and n = (size - head) / 32. Rect 0 is the rectangle every
                                              * draw uses unless the vertex shader writes a viewport index; one rect is exactly tag 117. More than one: rect 0 only (partial, counted) */
        const uint32_t head = n % 32u, cnt = (n - head) / 32u;
        if (!cnt) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        for (int i = 0; i < 4; i++) r->region.m_sc[i] = lagfx_le64(rec + head + 8 * i);
        r->region.m_sc_set = true;
        if (cnt == 1u) tag_done(p, tag); else CNT(p).scissor_multi++, tag_partial(p, tag);
        break;
    }
    case 131: {                              /* setViewports: a header, then n MTLViewport (48 bytes each), head = size % 48; as 118: one viewport is exactly tag 130, several apply viewport 0 only (partial, counted) */
        const uint32_t head = n % 48u, cnt = (n - head) / 48u;
        if (!cnt) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        const uint8_t *v0 = rec + head;
        double x = rd_f64(v0), y = rd_f64(v0 + 8), w = rd_f64(v0 + 16), h = rd_f64(v0 + 24);
        r->region.m_vp[0] = x, r->region.m_vp[1] = y, r->region.m_vp[2] = w, r->region.m_vp[3] = h, r->region.m_vp_set = true;
        {
            double zn = rd_f64(v0 + 32), zf = rd_f64(v0 + 40);
            r->region.vp_znear = zn >= 1.0 ? 1.0f : zn > 0.0 ? (float)zn : 0.0f, r->region.vp_zfar = zf >= 1.0 ? 1.0f : zf > 0.0 ? (float)zf : (zf == zf ? 0.0f : 1.0f);
            r->region.vp_z_set = true;
            CNT(p).viewport_depth_set++;
        }
        if (cnt == 1u) tag_done(p, tag); else CNT(p).viewport_multi++, tag_partial(p, tag);
        break;
    }
    case 124: case 109: {                    /* setTriangleFillMode (0 fill, 1 lines) / setDepthClipMode (0 clip, 1 clamp): {mode u32, ...}. The default (0) is what every pipeline already does; a non-default mode needs the
                                              * dynamic polygon mode / depth clamp of the device (opt-in LAGFX_RASTER_EXT=1, vk_init): without it the tag is unsupported and the draws keep fill / clip, counted */
        if (n < 4u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        uint32_t m = R32(0);
        if (m > 1u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        const bool fill = tag == 124;
        const bool have = fill ? r->vk->have_raster_poly_dyn : r->vk->have_raster_clamp_dyn;
        if (!have && m) { CNT(p).raster_ext_unsup++; tag_unsup(p, tag); break; }   /* not applied: the state stays at the default */
        if (fill) r->es.fill = m, CNT(p).raster_fill_set += have ? 1u : 0u; else r->es.clip = m, CNT(p).raster_clip_set += have ? 1u : 0u;
        r->es.dirty = true;
        if (!have) CNT(p).raster_default_noop++;   /* mode 0 without the device feature: the default is what every pipeline does, so the draw state is exactly what was asked */
        tag_done(p, tag);
        break;
    }
    case 130: {                              /* MTLViewport: originX, originY, width, height, znear, zfar as doubles */
        if (n < 48u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        double x = rd_f64(rec), y = rd_f64(rec + 8), w = rd_f64(rec + 16), h = rd_f64(rec + 24);
        r->region.m_vp[0] = x, r->region.m_vp[1] = y, r->region.m_vp[2] = w, r->region.m_vp[3] = h, r->region.m_vp_set = true;   /* as recorded: no truncation, no clamp, no rescale (S05) */
        {   /* znear / zfar: the depth range the clip-space z is mapped to (Vulkan only takes [0, 1]; a value outside it is clamped, a NaN reads as the default) */
            double zn = rd_f64(rec + 32), zf = rd_f64(rec + 40);
            r->region.vp_znear = zn >= 1.0 ? 1.0f : zn > 0.0 ? (float)zn : 0.0f, r->region.vp_zfar = zf >= 1.0 ? 1.0f : zf > 0.0 ? (float)zf : (zf == zf ? 0.0f : 1.0f);
            r->region.vp_z_set = true;
            CNT(p).viewport_depth_set++;
        }
        tag_done(p, tag);
        break;
    }
    case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11: case 16: case 17: case 28: case 29:
        draw_cmd(r, p, tag, rec, n);
        break;
    case 113: case 128:                      /* {index, count}, {ref, lod min f32, lod max f32}...: fragment / vertex sampler with LOD clamps */
        if (n < 8u) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
        {
            uint32_t index = R32(0), count = R32(4);
            if (count > A64_MAX_FSAMP || (uint64_t)n < 8u + 12ull * count) { CNT(p).bad_rec++; tag_unsup(p, tag); break; }
            a64_samp_t **ss = tag == 128 ? r->vsamp : r->fsamp; VkSampler *vv = tag == 128 ? r->vvar : r->fvar;
            for (uint32_t i = 0; i < count && index + i < A64_MAX_FSAMP; i++) {
                a64_samp_t *sm = get_kind(r, p, r->task, R32(8 + i * 12), K_SAMP);
                ss[index + i] = sm, vv[index + i] = VK_NULL_HANDLE, (tag == 128 ? r->vsref : r->fsref)[index + i] = R32(8 + i * 12);
                if (!sm) continue;
                uint32_t lo = R32(12 + i * 12), hi = R32(16 + i * 12);
                float flo, fhi;
                memcpy(&flo, &lo, 4), memcpy(&fhi, &hi, 4);
                VkSampler v = sampler_variant(r, sm, flo, fhi);
                if (v != sm->s) vv[index + i] = v;
            }
            CNT(p).ext_samp_lod_binds++;
            tag_done(p, tag);
        }
        break;
    case 155: case 156: case 157: case 158: case 159: case 160: case 161: case 162: case 163: case 164:   /* tile shader binds / dispatches (arm64_tile.c) */
        tile_tag(r, p, tag, rec, n);
        break;
    case 137: case 27: case 134: case 135:   /* useResource / useHeap / useHeaps / useResources: residency hints, nothing to do (every mirror object is resident) */
        CNT(p).ext_noop_hint++;
        tag_done(p, tag);
        break;
    case 24: case 25:                        /* updateFence / waitForFence: the whole exec is one in-order command buffer; ordering between encoders is already given */
        CNT(p).ext_noop_fence++;
        tag_done(p, tag);
        break;
    case 22: case 23: case 133:              /* memoryBarrier(resources / scope), textureBarrier: not recorded (partial) */
        CNT(p).ext_barrier++;
        tag_partial(p, tag);
        break;
    default: tag_unsup(p, tag); break;
    }
}

/* Hook for the existing render_inner_ops.c handlers (same tag numbers as the x86 inner opcodes): returns true when the ARM64 executor is
 * recording an exec and took the op. In every other situation (x86, exec off, no exec running) it returns false at once and the handler
 * behaves exactly as before. */
bool lagfx_a64_exec_render_op(lagfx_protocol_t *p, uint32_t tag, const uint8_t *payload, size_t len) {
    a64_run_t *r = p ? RUN(p) : NULL;
    if (!r || !r->dispatching || !payload) return false;
    r->consumed = true;
    render_tag(r, p, tag, payload, (uint32_t)len);
    return true;
}

/* Textures a pass binds for sampling (tags 114 / 129 up to the next pass descriptor) that the exec's resource list did not name are created and made current NOW,
 * before the pass opens: creating one inside the pass would record copies into it. Whether the real guest lists the linear textures it samples is not known from the
 * device log (117 draws had type 8 textures with no mirror object and no creation failure, i.e. creation was never attempted); this makes the mirror independent of it.
 * Only records of the segment in hand are seen: a pass that continues into a later segment binds its textures there, after the pass opened (those stay as before). */
static void prescan_pass_textures(a64_run_t *r, lagfx_protocol_t *p, const uint8_t *recs, uint64_t lim) {
    LAGFX_SUB_GUARD(LAGFX_SUB_SYNC);
    uint64_t q = 0; uint32_t guard = 0;
    while (q + 8u <= lim && guard++ < LAGFX_EXEC_MAX_INNER) {
        uint32_t tag = lagfx_le32(recs + q), sz = lagfx_le32(recs + q + 4);
        if (sz < 8u || q + sz > lim) break;
        if (tag == 26u) break;
        if (tag == 114u || tag == 129u) {
            const uint8_t *rec = recs + q + 8u; uint32_t n = sz - 8u;
            uint32_t count = n >= 8u ? lagfx_le32(rec + 4) : 0u;
            if (count > A64_MAX_FB || (uint64_t)n < 8ull + 4ull * count) { q += sz; continue; }
            for (uint32_t i = 0; i < count; i++) {
                uint32_t ref = lagfx_le32(rec + 8 + 4 * i);
                if (ref && !lagfx_a64_res_lookup_probe(p, r->task->id, ref)) CNT(p).ext_tex_prepared++;
                if (ref) (void)lagfx_a64_res_prepare_sampled(r->x, ref);
            }
        }
        q += sz;
    }
}

static bool supported_tag(uint32_t tag) {
    switch (tag) { case 26: case 116: case 125: case 110: case 126: case 111: case 114: case 112: case 117: case 130: case 7: case 1: case 104: case 107: case 108: case 115: case 119: return true; default: return false; }
}
/* Tags this module executes itself (no handler of the x86-shaped table in render_inner_ops.c exists for them): draw variants, LOD sampler binds, hints, fences, barriers. */
static bool hint_tag(uint32_t tag) { return tag == 137u || tag == 27u || tag == 134u || tag == 135u || tag == 24u || tag == 25u; }
static bool direct_tag(uint32_t tag) {
    switch (tag) {
    case 0: case 2: case 3: case 4: case 5: case 6: case 8: case 9: case 10: case 11: case 16: case 17: case 28: case 29: case 113: case 128: case 127: case 129: case 101:
    case 137: case 27: case 134: case 135: case 24: case 25: case 22: case 23: case 133: case 109: case 124: case 118: case 131: return true;
    case 155: case 156: case 157: case 158: case 159: case 160: case 161: case 162: case 163: case 164: case 165: case 166: return true;
    default: return false;
    }
}

void lagfx_a64_exec_segment(lagfx_protocol_t *p, lagfx_task_entry_t *task, const uint8_t *buf, uint32_t avail, uint64_t len, const lagfx_exec_seg_t *s) {
    a64_run_t *r = p ? RUN(p) : NULL;
    if (!r || !r->x || !buf || !s) return;
    (void)len;
    r->task = task;
    if (!s->cont || s->type != 0u) pass_end(r);                 /* Apple: a segment that does not continue (or a blit encoder) closes the render encoder */
    if (s->type == 2u) {                                        /* Blit: recorded into the SAME command buffer, after the render pass above was ended and its target
                                                                 * transitioned back to GENERAL; objects are the same mirror objects the Render tags use */
        uint32_t hl = s->prot_skipped ? 24u : 8u, have_b = avail > hl ? avail - hl : 0;
        CNT(p).seg_blit++;
        LAGFX_SUB_VOID(LAGFX_SUB_SYNC, lagfx_a64_res_blit_segment(r->x, buf + hl, s->body_len < have_b ? s->body_len : have_b));
        return;
    }
    if (s->type == 4u && r->defer_exec) return;                  /* this exec is thrown away: its replies are written by the re-run */
    if (s->type == 4u || (s->type == 1u && lagfx_a64_cmp_enabled())) r->committed = true;   /* effects outside the mirror: from here no deferral */
    if (s->type == 4u) {                                        /* Information: the InfoDecoder records (tags 450..469 = 0x1c2..0x1d5; 465 is outside Apple's host and gets no reply) get their replies written into the guest's buffer */
        uint32_t hl = s->prot_skipped ? 24u : 8u, have_i = avail > hl ? avail - hl : 0;
        uint64_t lim = s->body_len < have_i ? s->body_len : have_i, q = 0; uint32_t guard = 0;
        CNT(p).seg_info++;
        while (q + 8u <= lim && guard++ < LAGFX_EXEC_MAX_INNER) {
            uint32_t tag = lagfx_le32(buf + hl + q), sz = lagfx_le32(buf + hl + q + 4);
            if (sz < 8u || q + sz > lim) break;
            if (tag >= 0x1c2u && tag <= 0x1d5u) {
                int rc = lagfx_info_dispatch_a64(p, task, tag, buf + hl + q + 8u, sz - 8u);
                if (rc > 0) CNT(p).info_replied++; else if (rc == 0) CNT(p).info_noreply++; else CNT(p).info_failed++;
            } else {
                CNT(p).info_unknown++;                          /* a tag outside the documented range: counted, not guessed at */
            }
            q += sz;
        }
        return;
    }
    if (s->type == 1u && lagfx_a64_cmp_enabled()) {             /* Compute (ASSUMED layouts, arm64_compute.h): opt-in */
        uint32_t hl = s->prot_skipped ? 24u : 8u, have_c = avail > hl ? avail - hl : 0;
        if (!r->cmp) r->cmp = lagfx_a64_cmp_new(r->vk ? r->vk : get_vk(p));
        lagfx_seg_census_note(s->type, s->prot_skipped, s->body_len, s->cont, buf, avail, getenv("LAGFX_AIR_CAPTURE_DIR"));
        if (r->cmp) { lagfx_a64_cmp_segment(r->cmp, p, r->x, task, buf + hl, s->body_len < have_c ? s->body_len : have_c); return; }
    }
    if (s->type == 1u) {   /* compute not executed: still say what kernels the guest asks for (log only, src/protocol/arm64_compute.c) */
        uint32_t hl = s->prot_skipped ? 24u : 8u, have_c = avail > hl ? avail - hl : 0;
        lagfx_a64_cmp_probe_segment(p, task, buf + hl, s->body_len < have_c ? s->body_len : have_c);
    }
    if (s->type != 0u) {   /* compute (1) and the rest: counted, not executed */
        CNT(p).seg_unsupported++; CNT(p).seg_unsup_type[s->type < 7u ? s->type : 7u]++;   /* 7 = type 7 and above */
        lagfx_seg_census_note(s->type, s->prot_skipped, s->body_len, s->cont, buf, avail, getenv("LAGFX_AIR_CAPTURE_DIR"));
        return;
    }
    CNT(p).seg_render++;
    uint64_t pos = s->prot_skipped ? 24u : 8u;
    uint64_t have = avail > pos ? avail - pos : 0, lim = s->body_len < have ? s->body_len : have, q = 0;
    uint32_t n_inner = 0;
    while (q + 8u <= lim && n_inner++ < LAGFX_EXEC_MAX_INNER) {
        uint32_t tag = lagfx_le32(buf + pos + q), sz = lagfx_le32(buf + pos + q + 4);
        if (sz < 8u || q + sz > lim) break;
        const uint8_t *rec = buf + pos + q + 8u;
        uint32_t n = sz - 8u;
        if (tag == 26u) { pass_end(r); prescan_pass_textures(r, p, buf + pos + q + sz, lim - q - sz); lagfx_a64_msaa_prescan(p, &r->ms, buf + pos + q + sz, lim - q - sz); }   /* outside any pass: the textures this pass samples; deferred store actions / resolve textures (tags 0x66 / 0x96) */
        if (tag >= 30u && tag <= 36u) {                         /* these describe the pass that follows */
            if (tag == 32u || tag == 33u) tag_unsup(p, tag); else tag_partial(p, tag);
        } else if ((tag == 102u || tag == 150u) && r->pass_open && r->ms.samples > 1u) {   /* read ahead by lagfx_a64_msaa_prescan at the pass's start */
            tag_done(p, tag);
        } else if (!supported_tag(tag) && !direct_tag(tag)) {
            tag_unsup(p, tag);
        } else if (tag != 26u && !r->pass_open && !hint_tag(tag)) {
            CNT(p).no_pass++;
            tag_unsup(p, tag);
        } else if (direct_tag(tag)) {
            r->consumed = true;
            render_tag(r, p, tag, rec, n);
        } else {
            /* through the existing table (render_inner_ops.c), whose handlers call lagfx_a64_exec_render_op */
            r->dispatching = true, r->consumed = false;
            LAGFX_SUB_VOID(LAGFX_SUB_RECORD, lagfx_render_inner_dispatch(p, tag, rec, n));
            r->dispatching = false;
            if (!r->consumed) tag_unsup(p, tag);
        }
        q += sz;
    }
    if (!s->more) pass_end(r);
}


/* ---- submission: ONE submit per exec, bounded wait; "not finished yet" is PENDING, not failed ---- */

static void flush_if_idle(lagfx_protocol_t *p) {
    a64_run_t *r = p ? RUN(p) : NULL;
    if (r) { r->vk = get_vk(p); flush_deferred(r); }
}

uint32_t lagfx_a64_exec_poll(lagfx_protocol_t *p) {
    if (!p || !p->a64_res) return 0;
    if (lagfx_a64_res_is_pending(p)) lagfx_a64_res_poll(p, 0);
    quar_settle(RUN(p), p);
    flush_if_idle(p);
    return lagfx_a64_res_is_pending(p) ? 1u : 0u;
}

/* The completion queue's view of an exec that was still running when the bounded wait ended: finished (write-backs done) or not. */
static bool pending_wait(void *opaque, uint64_t timeout_ns, bool *failed) {
    lagfx_protocol_t *p = opaque;
    if (!lagfx_a64_res_is_pending(p)) { quar_settle(RUN(p), p); return true; }
    lagfx_a64_status_t st = lagfx_a64_res_poll(p, (uint32_t)(timeout_ns / 1000000ull));
    quar_settle(RUN(p), p);
    if (st == LAGFX_A64_PENDING) return false;
    if (st == LAGFX_A64_FAILED && failed) *failed = true;
    flush_if_idle(p);
    return true;
}
static void pending_release(void *opaque) { (void)opaque; }   /* nothing to free: teardown (lagfx_a64_exec_free) owns the exec */
/* The completion queue's view of a display-swap write-back copy that was still running when the swap was dispatched: paid (the frame is in the guest pages) or not. */
static bool swap_copy_wait(void *opaque, uint64_t timeout_ns, bool *failed) {
    lagfx_protocol_t *p = opaque;
    if (!lagfx_a64_res_swap_parked(p)) return true;
    lagfx_a64_status_t st = lagfx_a64_res_poll(p, (uint32_t)(timeout_ns / 1000000ull));
    if (st == LAGFX_A64_FAILED) { if (failed) *failed = true; return true; }   /* faulted copy: the stamp completes as failed, in order */
    return !lagfx_a64_res_swap_parked(p);
}
void lagfx_a64_exec_hold_swap_stamp(lagfx_protocol_t *p) {
    if (!lagfx_a64_res_swap_parked(p)) return;
    lagfx_arm64_gpu_work_t w = { p, swap_copy_wait, pending_release };
    (void)lagfx_arm64_submit_add_work(lagfx_arm64_submit_current(p), &w);   /* no queue: the caller owns the stamp (as for a pending exec) */
}


/* The per-exec pipeline sequence (every change of pipeline / pass / fetch in draw order), printed when an exec did not complete: fence never signalled
 * (PENDING) or the wait failed (DEVICE_LOST etc.). `why` names the path. nlog_dropped = changes beyond the 24-entry table. */
static void xd_dump(const a64_run_t *r, const char *why) {
    for (uint32_t i = 0; i < r->xd.nlog; i++)   /* GPU execution failure: a bundle of every pipeline THIS exec drew with (no-op unless AIR capture / bundle dir is on) */
        if (r->xd.log[i].pp) {
            const lagfx_bundle_exec_ctx_t cx = { .pipe_ref = r->xd.log[i].ref, .first_draw = r->xd.log[i].draw, .pass = r->xd.log[i].pass, .w = r->xd.log[i].w, .h = r->xd.log[i].h, .samples = r->xd.log[i].samples, .fetch = r->xd.log[i].fetch != 0 };
            (void)lagfx_pipeline_bundle_write_exec_ctx(r->xd.log[i].pp->built_desc ? r->xd.log[i].pp->built_desc : &r->xd.log[i].pp->src.desc, why, &cx, NULL, 0);
        }
    LAGFX_WARN("g7-gpu-pending: %s: draws=%u fetch_draws=%u last_pipe_ref=%u target=%ux%u samples=%u listed=%u dropped=%u", why, r->xd.draws, r->xd.fetch, r->xd.ref, r->xd.w, r->xd.h, (unsigned)r->xd.samples, r->xd.nlog, r->xd.nlog_dropped);
    for (uint32_t i = 0; i < r->xd.nlog; i++)   /* the LAST entry is not necessarily the one that hung */
        LAGFX_WARN("g7-gpu-pending: seq=%u first_draw=%u pass=%u pipe_ref=%u framebuffer_fetch=%u target=%ux%u samples=%u", i, r->xd.log[i].draw, r->xd.log[i].pass, r->xd.log[i].ref, (unsigned)r->xd.log[i].fetch, r->xd.log[i].w, r->xd.log[i].h, (unsigned)r->xd.log[i].samples);
}

lagfx_a64_exec_status_t lagfx_a64_exec_end(lagfx_protocol_t *p) {
    a64_run_t *r = p ? RUN(p) : NULL;
    if (!r || !r->x) return LAGFX_A64_EXEC_NONE;
    LAGFX_SUB_GUARD(LAGFX_SUB_EXEC_END);
    pass_end(r);
    if (r->defer_exec) {   /* a pipeline this exec needs is still compiling: nothing was submitted; the command (still in the ring) runs again when the builds are done */
        lagfx_a64_rexec_t *dx = r->x;
        r->x = NULL, r->cap = NULL, r->nan = NULL, r->defer_exec = false, r->async_ok = false;
        r->defer_streak++;
        if (lagfx_a64_exec_chan_hold_enabled()) {   /* record what this channel waits for (see a64_run_t::cw) */
            const uint32_t ch = p->current_chan_id & 31u;
            if (!r->cw[ch].live) r->cw[ch].seq = ++r->cw_seq;
            r->cw[ch].live = true, r->cw[ch].task = r->cand_task, r->cw[ch].n = r->cand_n, r->cw[ch].overflow = r->cand_overflow;
            memcpy(r->cw[ch].refs, r->cand_refs, sizeof r->cw[ch].refs);
            r->cw[ch].has_key = r->have_key && !r->conflict;
            if (r->cw[ch].has_key) r->cw[ch].owner = r->key_owner, r->cw[ch].klen = r->key_len, memcpy(r->cw[ch].key, r->key_buf, sizeof r->cw[ch].key);
            r->conflict = r->have_key = false;
        }
        lagfx_draw_acct_attempt_end(r->da, 0);   /* thrown away: its draws will be seen again */
        lagfx_a64_res_abort(dx);
        CNT(p).exec_deferred_pipe++;
        return LAGFX_A64_EXEC_DEFERRED;
    }
    if (r->defer_streak) CNT(p).exec_redriven_pipe++;
    r->defer_streak = 0;
    r->cw[p->current_chan_id & 31u].live = false;   /* the command this channel had deferred has run */
    lagfx_draw_acct_attempt_end(r->da, 1);   /* submitted: its draws are final */
    lagfx_a64_rexec_t *x = r->x;
    r->x = NULL, r->cap = NULL, r->nan = NULL;   /* the capture now belongs to the mirror's finish hook (written once the fence signalled) */
    const uint64_t hold_t0 = lagfx_hold_now_ns(), hold_down0 = CNT(p).mapped_bytes_down;
    const bool q_was_lost = lagfx_vk_device_lost(r->vk);
    lagfx_a64_status_t st = lagfx_a64_res_end(x);   /* submits once, bounded wait (lagfx_vk_wait_bounded), then the flag-0x04 write-backs if DONE */
    quar_after_submit(r, p, st, q_was_lost);
    psus_after_submit(r, st, q_was_lost);
    lagfx_hold_note(LAGFX_HOLD_EXEC_END, hold_t0, CNT(p).mapped_bytes_down - hold_down0);
    lagfx_arm64_submit_ctx_t *ctx = lagfx_arm64_submit_current(p);
    switch (st) {
    case LAGFX_A64_DONE:
        CNT(p).submits++;
        flush_deferred(r);
        return LAGFX_A64_EXEC_DONE;
    case LAGFX_A64_PENDING: {
        CNT(p).submits++;
        CNT(p).submit_pending++;
        lagfx_arm64_gpu_work_t w = { p, pending_wait, pending_release };
        /* the stamp of this command must not complete until lagfx_a64_res_poll reports DONE (write-backs included): the queue polls pending_wait */
        if (!lagfx_arm64_submit_add_work(ctx, &w)) CNT(p).pending_unqueued++;   /* no queue (decode used without the drain): the caller owns the stamp */
        xd_dump(r, "exec not finished after the bounded wait (fence NOT signalled; this is not a slow guest)");
        LAGFX_LOG("arm64 exec: not finished after the bounded wait: kept pending, stamp deferred");
        return LAGFX_A64_EXEC_PENDING;
    }
    default:
        CNT(p).submit_failed++;
        if (r->xd.draws) xd_dump(r, "exec FAILED (submit or fence wait error, e.g. VK_ERROR_DEVICE_LOST)");
        lagfx_arm64_submit_mark_failed(ctx);   /* failed before / during submit: the stamp completes as failed, in order */
        flush_deferred(r);
        return LAGFX_A64_EXEC_FAILED;
    }
}

#endif /* LAGFX_HAVE_VULKAN */
