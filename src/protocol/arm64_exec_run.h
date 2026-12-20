/*
 * libapplegfx-vulkan — ARM64 GPU exec (0x43 / 0x45): execution of Render segments on Vulkan.
 * src/protocol/arm64_exec_run.h
 *
 * Reference: Apple's devices/pvg_metal.m exec (~1847-1984), beginPass (1109), render (1197), object:task:.
 *
 * OFF unless protocol_mode == LAGFX_PROTO_ARM64_VMAPPLE AND the environment variable LAGFX_ARM64_EXEC is "1". Called by
 * lagfx_arm64_exec_decode (arm64_exec_decode.c), which keeps decoding, counting and logging exactly as before; this module only adds the
 * Vulkan recording. It never completes a stamp or raises an interrupt (the drain loop does, as for every command), never aborts an exec
 * and never crashes on a malformed record: every tag it cannot execute is counted in p->diag2.exec.run (per tag) and skipped.
 *
 * What a pass does (one exec = one command buffer, submitted and waited for in lagfx_a64_exec_end):
 *   26 begin pass  -> vkCmdBeginRendering on colour attachment 0 (load action DontCare/Load/Clear, clear colour from the record)
 *   116 pipeline   -> a VkPipeline built (and cached per colour format) from what the pipeline resolver returns for the object
 *   125 vertex bufs / 126 vertex buffer offset -> vkCmdBindVertexBuffers at draw time (one stream, see lagfx_a64_pipeline_src_t)
 *   130 viewport / 117 scissor -> the draw region of lagfx_vk_cmd_set_region
 *   1 draw arrays, 7 draw indexed (point/line/line strip/triangle/triangle strip: one VkPipeline per (colour format, topology), built lazily at draw)
 *   110/111/114/112 fragment buffers/offset/textures/samplers -> bound through one descriptor set per draw when the pipeline's layout has resources
 *       (arm64_pipeline.c produces the layout); vertex textures/samplers (tags 129/127) are not executed
 *   30,34,35,36 pre-pass descriptors -> counted as partial; 32,33 and every other tag -> counted as unsupported.
 * Pipelines come from the (task, ref) table of arm64_objects.h; buffers and textures (render targets included) are the resource mirror objects of arm64_resources.h, shared with Blit.
 */
#ifndef LAGFX_PROTOCOL_ARM64_EXEC_RUN_H
#define LAGFX_PROTOCOL_ARM64_EXEC_RUN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "state.h"
#include "arm64_exec_decode.h"
#include "arm64_limits.h"
#include "../vulkan/pipeline_build.h"

/* True iff arm64 mode and LAGFX_ARM64_EXEC=1 (read at every call). */
bool lagfx_a64_exec_enabled(const lagfx_protocol_t *p);

/* What a pipeline resolver hands back for a pipeline object (guest object type 7, serialized render pipeline). The Apple serialized
 * descriptor is not decoded by this module: the resolver turns it into ready shader modules + layout. desc.color_format is overwritten
 * with the pass's format when the VkPipeline is built. */
enum { LAGFX_A64_BIND_IMAGE = 1, LAGFX_A64_BIND_SAMPLER = 2, LAGFX_A64_BIND_BUFFER = 3, LAGFX_A64_BIND_INPUT = 4, LAGFX_A64_BIND_STORAGE_IMAGE = 5,
       LAGFX_A64_BIND_VERTEX = 6 /* capture only (never a descriptor): vertex stream j >= 1 of a layout with several vertex buffers */ };   /* 1..5 = lagfx_spv_binding_kind_t */
typedef struct {
    uint8_t binding, kind, stage; int16_t metal_index; uint8_t writable;
    uint8_t dim3;       /* BIND_IMAGE: the shader declares a Dim3D sampled image (texture3d): only a 3D mirror texture (a 3D view) can feed it; a 2D one cannot, and vice versa */
    uint8_t arr;        /* BIND_IMAGE: the shader declares a Dim2D ARRAYED sampled image (texture2d_array): fed by a 2D_ARRAY view of all layers; 0 = a plain 2D image (layer 0 of a layered texture) */
    uint8_t cxs;        /* BIND_SAMPLER: a constexpr sampler of the shader (no Metal slot): the host builds the VkSampler from cxs_raw */
    uint64_t cxs_raw;   /* the raw i64 sampler word of the AIR (air2spv/constexpr_sampler.h) */
    uint8_t img_class;  /* BIND_IMAGE / BIND_STORAGE_IMAGE: numeric class of the shader's OpTypeImage Sampled Type (0 float, 1 unsigned int, 2 signed int); 0 for every other kind */
    uint8_t ia_class;   /* BIND_INPUT: numeric class the shader reads the attachment as (lagfx_spv_binding_t::sampled_class: 0 float, 1 uint, 2 sint) */
} lagfx_a64_bind_t;   /* one set-0 binding of a resolved pipeline */
typedef struct lagfx_a64_pipeline_src {
    lagfx_pipeline_desc_t desc;
    /* Resources of set 0 (all zero = the pipeline has none: desc.layout is the empty layout). Each: the Vulkan binding, its kind, the stage whose Metal
     * table feeds it (0 vertex buffers table = tag 125, 1 fragment tables = tags 110/114/112) and the Metal index into that table. */
    VkDescriptorSetLayout dsl;
    uint64_t layout_key;            /* lagfx_ba_key of the pipeline's set-0 binding table (0 = none: no descriptors / a tile pipeline): part of the VkPipeline cache key */
    uint32_t n_bind;
    lagfx_a64_bind_t bind[LAGFX_A64_MAX_BINDINGS];   /* writable: a buffer the shader may write (air.write / air.read_write) */
    bool fs_primitive_id;           /* the fragment shader reads BuiltIn PrimitiveId (OpDecorate BuiltIn 7): a framebuffer-fetch draw split into one draw per primitive (fbf_split_plan) would restart it at 0, so such a draw is refused there */
    bool no_point_size;             /* the vertex shader does not write PointSize: a point-list draw is invalid in Vulkan (VUID-...-topology-08773) and is skipped */
    char vs_name[40], fs_name[40]; uint64_t vs_hash, fs_hash;   /* the vertex / fragment function's Metal name and the hash of its AIR bitcode (diagnostics only; empty / 0 for a tile pipeline) */
    uint64_t blob_hash;             /* hash of the serialized payload this was resolved from (0 = unknown): a changed payload under an unchanged entry replaces the pipeline */
    uint32_t vertex_buffer_index;   /* the Metal vertex buffer slot that feeds Vulkan binding 0 (lagfx_pipeline_build has one stream) */
    struct lagfx_a64_tile_pipe *tile;   /* non-NULL = a tile pipeline (descriptor tag 0x33, arm64_tile.c): none of the graphics fields above is used, draws are ignored while it is bound */
    void (*release)(void *user);    /* optional, called when the pipeline object dies (shader modules etc. belong to the resolver) */
    void *user;
    /* optional (NULL = the fragment function is not eligible): RUNTIME specialization of the fragment function for the 52-byte (cfg_len) config of fragment buffer 0 (air_spec.h, spec_rt.h).
     * The resolver keeps the fragment AIR for it. Returns 1 = a module exists (*rid = its identity; when spv != NULL, *spv = a malloc'ed SPIR-V with the same bindings as the original
     * fragment module, *sz its bytes), 0 = not applicable / nothing to fold, -1 = failed. Called only after the original pipeline could not be built. */
    int (*spec_fs)(const struct lagfx_a64_pipeline_src *src, lagfx_protocol_t *p, const uint8_t *cfg, uint32_t cfg_len, uint64_t *rid, uint8_t **spv, size_t *sz);
} lagfx_a64_pipeline_src_t;

typedef bool (*lagfx_a64_pipeline_resolver_t)(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref,
                                              const uint32_t entry[3], lagfx_a64_pipeline_src_t *out);

/* Installs the resolver (creates the exec state if needed). NULL = every pipeline is unresolved: draws are skipped and counted. */
void lagfx_a64_exec_set_pipeline_resolver(lagfx_protocol_t *p, lagfx_a64_pipeline_resolver_t fn, void *ctx);

/* Per-exec bracket, called by the decoder. ONE exec context and ONE command buffer per exec, owned by the resource mirror (arm64_resources.h):
 * begin: applies the resource-flag rules through the mirror (upload only for flag 0x01 / first use, never over a stale GPU result); returns false when nothing
 *   executes (and, if the GPU is still on the previous exec, marks the command's stamp failed).
 * segment: one buffer's segment: Render (type 0) and Blit (type 2) both record into that command buffer; the render target / textures / buffers are the
 *   mirror objects the blits use, with layout + memory barriers between a Render pass and a following Blit and back.
 * end: ends an open pass, submits ONCE, waits bounded. DONE -> flag-0x04 write-backs to the guest pages are done. PENDING -> the fence has not signalled:
 *   NOT failed, every object stays alive, and the command's stamp is queued behind it in the completion queue (arm64_completion.h) so it completes only
 *   after lagfx_a64_res_poll reported DONE. FAILED (before submit) -> the stamp completes as failed. */
bool lagfx_a64_exec_begin(lagfx_protocol_t *p, lagfx_task_entry_t *task, const uint8_t *res, uint32_t nres);
void lagfx_a64_exec_segment(lagfx_protocol_t *p, lagfx_task_entry_t *task, const uint8_t *buf, uint32_t avail, uint64_t len, const lagfx_exec_seg_t *seg);
typedef enum {
    LAGFX_A64_EXEC_NONE = 0,   /* nothing was recorded (no Render pass with a target) */
    LAGFX_A64_EXEC_DONE,       /* submitted and the fence signalled within LAGFX_GPU_WAIT_MS */
    LAGFX_A64_EXEC_PENDING,    /* submitted, fence NOT yet signalled: still running, not failed. Everything it uses stays alive until the fence signalled (lagfx_a64_exec_poll / the completion queue) */
    LAGFX_A64_EXEC_FAILED,     /* failed before the work reached the queue (record / submit error) */
    LAGFX_A64_EXEC_DEFERRED    /* a draw needs a pipeline that is still compiling: the recording was thrown away (nothing submitted, mirror flags restored); the caller keeps the command and re-runs it later */
} lagfx_a64_exec_status_t;
lagfx_a64_exec_status_t lagfx_a64_exec_end(lagfx_protocol_t *p);
/* Reaps pending submissions whose fence has signalled; returns how many are still outstanding. Never blocks. */
uint32_t lagfx_a64_exec_poll(lagfx_protocol_t *p);

/* Hook for src/handlers/compute/render_inner_ops.c (the existing inner-op table, same tag numbers): true iff the ARM64 executor is recording an
 * exec and has taken the op; false immediately in every other situation, so the x86 handlers are unchanged. */
bool lagfx_a64_exec_render_op(lagfx_protocol_t *p, uint32_t tag, const uint8_t *payload, size_t len);

/* Lifetime: task teardown (CmdDeleteTask), protocol reset / free. All safe when nothing was ever created. */
void lagfx_a64_exec_cmp_test(lagfx_protocol_t *p, uint32_t fail_retire_allocs, uint32_t *pending, uint64_t *destroyed, bool flush);   /* tests only */
void lagfx_a64_exec_drop_task(lagfx_protocol_t *p, uint32_t task_id);
void lagfx_a64_exec_free(lagfx_protocol_t *p);
/* Builds of this protocol still running or queued on the pipeline compile workers (0 when async compile is off). */
uint32_t lagfx_a64_exec_pipe_inflight(lagfx_protocol_t *p);
/* While set, an exec never defers for an async build: it builds synchronously (the bound on a deferred command's wait ran out). The drain sets it around ONE dispatch. */
void lagfx_a64_exec_force_sync(lagfx_protocol_t *p, bool on);
/* The display swap being dispatched left its write-back copy parked (the frame is not in the guest pages yet): the swap's stamp is held until that copy was paid (or the GPU FAULTed), like the stamp of a pending exec. No-op without a parked copy / completion queue. */
void lagfx_a64_exec_hold_swap_stamp(lagfx_protocol_t *p);

/* LAGFX_PIPE_CHAN_HOLD=1 (default OFF, only meaningful with LAGFX_PIPE_ASYNC=1): a channel whose command waits for a pipeline build holds ONLY itself (and execs of other channels that share a
 * resource of the same task with it and are younger); other channels keep executing. chan_wait_held: channel ch's deferred command still has to wait (its own build is queued / running,
 * or an older deferred command of another channel shares a resource). chan_wait_clear: the channel's command is gone (ring reset / dropped). */
bool lagfx_a64_exec_chan_hold_enabled(void);
bool lagfx_a64_exec_chan_wait_held(lagfx_protocol_t *p, uint32_t ch);
void lagfx_a64_exec_chan_wait_clear(lagfx_protocol_t *p, uint32_t ch);

/* Number of objects the table holds / has created / has destroyed (for tests and diagnostics). */
uint64_t lagfx_a64_exec_objects_recreated(const lagfx_protocol_t *p);   /* render object table rebuilds (entry changed or root changed), diagnostics only */
void lagfx_a64_exec_object_counts(const lagfx_protocol_t *p, uint32_t *live, uint64_t *created, uint64_t *destroyed);
/* Objects the host holds for ONE task, by class (diagnostics, redef_obs): mirror = buffers / textures, render = pipeline / sampler / depth-stencil nodes holding an object (render_empty: nodes without one),
 * compute = valid cached kernels (compute_dead: invalidated, parked). Read-only; the caller holds the exec lock (lagfx_a64_exec_trylock). false = no executor state at all (counts 0). */
typedef struct { uint32_t mirror, render, render_empty, compute, compute_dead; } lagfx_a64_task_census_t;
bool lagfx_a64_exec_task_census(lagfx_protocol_t *p, uint32_t task, lagfx_a64_task_census_t *out);

/* Number of objects / VkPipelines / descriptor sets parked for deferred release (test and diagnostics aid). */
uint32_t lagfx_a64_exec_deferred_count(const lagfx_protocol_t *p);

/* Reads a texture object's pixels back (linear, width*4 bytes per row for the 4-byte formats). Test and debug aid. */
bool lagfx_a64_exec_readback_texture(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, void *dst, size_t dst_size,
                                     uint32_t *width, uint32_t *height);
/* Test / debug aid: one aspect (1 depth, 2 stencil) of a single-sample depth / stencil texture (see lagfx_a64_res_readback_ds). */
bool lagfx_a64_exec_readback_ds(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint32_t aspect, void *dst, size_t dst_size, uint32_t *width, uint32_t *height);

extern uint32_t lagfx_a64_test_pipe_cache_cap;   /* unit-test hook: smaller per-pipeline VkPipeline cache (0 = default) */
#endif
