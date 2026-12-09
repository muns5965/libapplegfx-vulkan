/* SPDX-License-Identifier: MIT */
/*
 * Asynchronous graphics-pipeline compile (compile worker + in-flight table).
 *
 * Why: vkCreateGraphicsPipelines of a fragment shader takes 20-32 s on some mobile drivers (Adreno Turnip). The ARM64 exec ran it synchronously inside the
 * doorbell -> drain path, so the whole device stalled. The builds now run on worker threads; the exec thread only asks (lagfx_pipe_async_request) and either gets
 * the finished VkPipeline / failure, or PENDING and defers the command (arm64_exec_run.c holds it in the ring and re-runs it once the build finished).
 *
 * Threading: ONE mutex guards the table. The exec thread (the only caller of request / forget_owner / free) never calls into Vulkan or the builder while holding
 * it; the workers call the builder without it. Nothing here touches guest memory, the shell, the protocol or any other library lock.
 *
 * Identity: an entry is (owner, key bytes). owner is the pipeline object that the descriptor points into (shader modules, layout, entry-point names, diag): it must
 * outlive every entry that names it, so the owner calls lagfx_pipe_async_forget_owner before it releases those. The same (owner, key) is never built twice at the
 * same time: a second request finds the queued / running entry (counted as dedup_hits).
 */
#ifndef LIBAPPLEGFX_VULKAN_PIPELINE_ASYNC_H
#define LIBAPPLEGFX_VULKAN_PIPELINE_ASYNC_H

#include "pipeline_build.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef LAGFX_HAVE_VULKAN

typedef struct lagfx_pipe_async lagfx_pipe_async_t;

/* The builder a worker runs. Default: lagfx_pipeline_build_fallback. *variant as there. */
typedef lagfx_status_t (*lagfx_pipe_async_build_fn)(VkDevice device, const lagfx_pipeline_desc_t *desc, VkPipeline *out, uint32_t *variant);
/* TEST HOOK (NULL in production): replaces the builder of every job started after it is set (a fake slow / failing builder). */
extern lagfx_pipe_async_build_fn lagfx_pipe_async_test_builder;
/* TEST HOOKS (NULL / 0 in production). _sync_builder: replaces lagfx_pipeline_build_fallback in the SYNCHRONOUS build of arm64_exec_run.c (a fake slow compile on the exec thread).
 * _test_vr (thread-local, set by a fake builder on the thread that runs it): the VkResult lagfx_pipe_build_vr() reports instead of lagfx_pipeline_build_last_result() (0 = not set). */
extern lagfx_pipe_async_build_fn lagfx_pipe_test_sync_builder;
extern _Thread_local int32_t lagfx_pipe_async_test_vr;
/* VkResult of the vkCreateGraphicsPipelines call this thread just made (lagfx_pipeline_build_last_result), or the test override. VK_ERROR_DEVICE_LOST = the driver lost the device. */
int32_t lagfx_pipe_build_vr(void);

typedef enum {
    LAGFX_PA_PENDING = 0,   /* queued or running: ask again later (the exec is deferred) */
    LAGFX_PA_READY,         /* built: *out is the pipeline, now owned by the caller (the entry is gone) */
    LAGFX_PA_FAILED,        /* the build failed (entry consumed): cache it as a failure */
    LAGFX_PA_REFUSED        /* no worker / table full: the caller builds synchronously as before */
} lagfx_pa_result_t;

typedef struct { uint64_t build_ns; uint32_t variant; bool device_lost; int32_t vr; } lagfx_pa_info_t;   /* wall time of the builder call, builder's *variant, FAILED only: the driver answered VK_ERROR_DEVICE_LOST (or the build was skipped because the device was already latched lost) */

typedef struct {
    uint64_t requested;      /* distinct builds started */
    uint64_t dedup_hits;     /* requests that found an entry already queued / running (no second build) */
    uint64_t built_ok, built_fail;
    uint64_t consumed;       /* results handed to the caller */
    uint64_t dropped;        /* queued entries cancelled (owner gone / shutdown) */
    uint64_t refused;
    uint64_t max_build_ns;   /* longest single builder call seen */
    uint64_t slow_builds;    /* builder calls of >= 1 s (the Turnip Uber builds: 20-34 s) */
    uint64_t lost_builds;    /* builder calls that ended with VK_ERROR_DEVICE_LOST */
    uint64_t skipped_lost;   /* queued builds NOT started because the device was latched lost (completed as FAILED at once, the driver is not called) */
} lagfx_pa_stats_t;

#define LAGFX_PA_KEY_MAX 160u

/* Worker count from env LAGFX_PIPE_WORKERS (default 2, 1..4). Async is on only with env LAGFX_PIPE_ASYNC=1 (read at every call). */
bool lagfx_pipe_async_enabled(void);

/* Threads are started lazily by the first request. workers 0 = lagfx_pipe_async default. */
lagfx_pipe_async_t *lagfx_pipe_async_new(VkDevice device, uint32_t workers);
/* The Vulkan state whose sticky 'device lost' latch (lagfx_vk_device_lost / lagfx_vk_mark_device_lost) the workers use; must outlive pa (NULL = none). (1) A build that ends with VK_ERROR_DEVICE_LOST
 * latches the device from the worker thread at once. (2) While the latch is set a queued build is not handed to the driver: it completes as FAILED (info.device_lost) immediately, so a lost device never
 * costs another 20-34 s compile per queued pipeline and the channels that wait for those builds are released. */
struct lagfx_vk_state;
void lagfx_pipe_async_set_vk(lagfx_pipe_async_t *pa, struct lagfx_vk_state *vk);

/* Called on the WORKER thread, with the table mutex held, each time a build handed to the driver ended with VK_ERROR_DEVICE_LOST (not for builds skipped because the latch was already set):
 * desc is the descriptor that was compiled (its pointers are the owner's and valid during the call). The callback must not call back into pa. NULL = none (default). Set to NULL
 * before the context it uses goes away: after this function returns no worker is inside or will enter the old callback. */
typedef void (*lagfx_pipe_async_lost_fn)(void *ctx, const lagfx_pipeline_desc_t *desc);
void lagfx_pipe_async_set_lost_cb(lagfx_pipe_async_t *pa, lagfx_pipe_async_lost_fn fn, void *ctx);

lagfx_pa_result_t lagfx_pipe_async_request(lagfx_pipe_async_t *pa, const void *owner, const void *key, size_t klen, const lagfx_pipeline_desc_t *desc,
                                           VkPipeline *out, lagfx_pa_info_t *info);

/* Forced synchronous build (the deferral bound ran out, arm64_exec_run.c): take the result of this (owner, key) when the worker has FINISHED in the meantime (READY / FAILED, as
 * request does), PENDING when it is queued / running, REFUSED when there is no entry. Never queues anything. */
lagfx_pa_result_t lagfx_pipe_async_take_finished(lagfx_pipe_async_t *pa, const void *owner, const void *key, size_t klen, VkPipeline *out, lagfx_pa_info_t *info);
/* Non-consuming look at (owner, key): PENDING while queued / running, READY / FAILED once finished (the entry stays; nothing is handed out), REFUSED when there is no (or an orphaned) entry.
 * A channel that waits for ITS build asks this instead of 'is anything compiling' (a build of another pipeline does not keep it waiting). */
lagfx_pa_result_t lagfx_pipe_async_peek(lagfx_pipe_async_t *pa, const void *owner, const void *key, size_t klen);
/* The caller built this (owner, key) itself: a queued entry is cancelled, a finished one destroyed, a RUNNING one is marked so its worker destroys the result and frees the entry
 * when the driver call returns (the entry stays linked until then: forget_owner / free still wait for it). A later request for the same key is REFUSED while it runs. */
void lagfx_pipe_async_abandon(lagfx_pipe_async_t *pa, const void *owner, const void *key, size_t klen);

/* queued + running builds (results not yet consumed are NOT in flight). */
uint32_t lagfx_pipe_async_inflight(lagfx_pipe_async_t *pa);
/* Waits until nothing is in flight, at most ms. True when idle. */
bool lagfx_pipe_async_wait_idle(lagfx_pipe_async_t *pa, uint32_t ms);
/* The owner is going away: queued entries are cancelled, a running one is waited for (at most wait_ms), finished results are destroyed. False = a build of this
 * owner is still running after wait_ms: the caller must NOT release what the owner's descriptors point to (leak it). */
bool lagfx_pipe_async_forget_owner(lagfx_pipe_async_t *pa, const void *owner, uint32_t wait_ms);
void lagfx_pipe_async_stats(lagfx_pipe_async_t *pa, lagfx_pa_stats_t *out);

/* Shutdown: queued builds are cancelled at once, running ones (an uninterruptible driver call) are waited for at most join_ms, threads are joined, unconsumed
 * results are destroyed. Returns true when everything was joined and freed. False: a build is still running; the workers are detached and `pa` (and the device
 * objects it needs) are leaked; the caller must not destroy the VkDevice. Bounded: never waits longer than join_ms. */
bool lagfx_pipe_async_free(lagfx_pipe_async_t *pa, uint32_t join_ms);

#endif /* LAGFX_HAVE_VULKAN */

#ifdef __cplusplus
}
#endif
#endif
