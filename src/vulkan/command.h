/*
 * libapplegfx-vulkan — Vulkan command pool / buffer helpers (Phase 1.B.2)
 * src/vulkan/command.h
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * Internal header. Not installed.
 *
 * Phase 1.B.2 layers on top of the VkInstance/VkDevice/VkQueue quartet
 * created by src/vulkan/instance.c. This module owns:
 *
 *   - One VkCommandPool bound to the graphics queue family, created
 *     with VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT so primary
 *     buffers can be rerecorded in place (matches the per-doorbell
 *     recording pattern we expect in Phase 2).
 *   - Primary VkCommandBuffer allocation/free against that pool.
 *   - An "empty submit" smoke-test path that proves we can drive the
 *     queue end-to-end (alloc, begin, end, submit w/ fence, wait,
 *     free) without any rendering state.
 *
 * When built without Vulkan (LAGFX_HAVE_VULKAN unset) the functions
 * remain defined but become no-ops that return LAGFX_OK. This mirrors
 * the graceful-degradation policy used by instance.c so consumers on
 * a Darwin dev host (no loadable ICD) keep compiling and testing
 * the non-rendering paths.
 */

#ifndef LIBAPPLEGFX_VULKAN_COMMAND_H
#define LIBAPPLEGFX_VULKAN_COMMAND_H

#include "instance.h"

#include "libapplegfx-vulkan.h"

/* Create a VkCommandPool on the graphics queue family. Idempotent:
 * if the pool is already created returns LAGFX_OK. On no-vulkan
 * builds this is a no-op that returns LAGFX_OK. */
lagfx_status_t lagfx_vk_command_pool_create(struct lagfx_vk_state *vk);

/* Destroy the VkCommandPool (if any). Safe on NULL / on a state that
 * never had a pool created. */
void lagfx_vk_command_pool_destroy(struct lagfx_vk_state *vk);

/* Process-wide GPU failure counters (no-ops returning 0 without Vulkan). */
/* A caller that detected its own GPU failure (e.g. a forced completion) records it here. */
void lagfx_vk_note_gpu_failure(bool timeout);
void lagfx_vk_gpu_fail_stats(uint64_t *timeouts, uint64_t *failures, uint64_t *submit_failures);

#ifdef LAGFX_HAVE_VULKAN

/* Allocate one primary command buffer from the pool. On no-vulkan
 * builds these are gated out — callers must also be gated. */
lagfx_status_t lagfx_vk_cmdbuf_alloc(struct lagfx_vk_state *vk,
                                     VkCommandBuffer *out);

/* === Bounded GPU waits (use these on the vCPU / dispatcher path instead of vkWaitForFences(UINT64_MAX)) ===
 * A GPU hang must never freeze the VM: every wait is bounded (env LAGFX_VK_WAIT_MS (alias LAGFX_GPU_WAIT_MS), default 2000 ms; timeout_ns == 0 means that default) and every
 * VkResult is checked. Failures are counted process-wide (lagfx_vk_gpu_fail_stats, printed by the g7 diag as g7-gpu-sync) so the caller can mark the
 * work failed and STILL complete the guest's stamp. */
typedef enum {
    LAGFX_VK_WAIT_OK = 0,
    LAGFX_VK_WAIT_TIMEOUT,     /* not finished within the bound; the fence/work is still in flight: do not destroy what it uses */
    LAGFX_VK_WAIT_FAILED       /* VK_ERROR_DEVICE_LOST / out of memory / any other error */
} lagfx_vk_wait_result_t;

uint64_t lagfx_vk_wait_default_ns(void);   /* env LAGFX_VK_WAIT_MS (alias LAGFX_GPU_WAIT_MS), default 2000 (an initial test value, to be tuned) */
/* A TIMEOUT means "not finished yet", NOT "failed": the GPU may still be using the memory, so callers must not complete the guest's stamp or free
 * resources because of it (the arm64 completion queue keeps the stamp pending). Only LAGFX_VK_WAIT_FAILED (device lost...) means nothing can touch memory. */
VkResult lagfx_vk_fence_status_raw(struct lagfx_vk_state *vk, VkFence fence, uint64_t timeout_ns);  /* timeout_ns 0 = status poll; honours the test seam */
void lagfx_vk_test_inject_fence_result(int vkresult);   /* tests only: 0x7fffffff restores the real result */
lagfx_vk_wait_result_t lagfx_vk_wait_bounded(struct lagfx_vk_state *vk, VkFence fence, uint64_t timeout_ns);
/* vkQueueSubmit with the result checked and counted. LAGFX_OK or LAGFX_ERR_BACKEND (the fence is then NOT pending). */
lagfx_status_t lagfx_vk_submit_checked(struct lagfx_vk_state *vk, const VkSubmitInfo *si, VkFence fence);

/* === Device loss: the common submit / wait layer ===
 * Every vkQueueSubmit / vkWaitForFences of the library goes through these two, so that VK_ERROR_DEVICE_LOST is seen in ONE place: it sets the sticky vk->device_lost flag, and from then on
 * lagfx_vk_queue_submit() submits NOTHING (returns VK_ERROR_DEVICE_LOST, counted as a submit failure). Waiting stays allowed (it returns at once on a lost device) and destroying objects
 * stays allowed. The flag is read / written atomically. */
bool     lagfx_vk_device_lost(const struct lagfx_vk_state *vk);
void     lagfx_vk_mark_device_lost(struct lagfx_vk_state *vk);
/* Teardown: bounded wait for all submitted graphics-queue work (see command.c). False = still busy after wait_ms: leak the pool / device, do not destroy them. */
bool     lagfx_vk_wait_idle_bounded(struct lagfx_vk_state *vk, uint32_t wait_ms);
VkResult lagfx_vk_queue_submit(struct lagfx_vk_state *vk, const VkSubmitInfo *si, VkFence fence);   /* one submit on the graphics queue */
VkResult lagfx_vk_wait_fences(struct lagfx_vk_state *vk, uint32_t n, const VkFence *fences, VkBool32 wait_all, uint64_t timeout_ns);
/* Test seam: make the next lagfx_vk_queue_submit return this VkResult WITHOUT submitting (0x7fffffff = off); VK_ERROR_DEVICE_LOST also sets the sticky flag. */
void     lagfx_vk_test_inject_submit_result(int vkresult);

/* After a bounded wait timed out: one more bounded wait on the same fence (NEVER vkDeviceWaitIdle, which has no timeout).
 * DONE: finished, safe to free. LOST: device lost (sticky flag set), nothing runs, safe to free. INFLIGHT: still unsignalled -> the caller must LEAK the fence, command buffer and
 * everything the work touches, and answer its own caller (the guest) with an error instead of waiting. grace_ns 0 = lagfx_vk_wait_default_ns(). */
typedef enum { LAGFX_VK_RETIRE_DONE = 0, LAGFX_VK_RETIRE_LOST, LAGFX_VK_RETIRE_INFLIGHT } lagfx_vk_retire_t;
lagfx_vk_retire_t lagfx_vk_retire_fence(struct lagfx_vk_state *vk, VkFence fence, uint64_t grace_ns);

/* Drop-in for the old "vkDeviceWaitIdle(); treat anything but SUCCESS / DEVICE_LOST as 'completion not established'" idiom: VK_SUCCESS when the fence finished or the device is lost
 * (nothing runs), VK_TIMEOUT when it is still unsignalled after the grace wait (then the caller keeps / leaks what the work uses and reports an error). Never blocks unboundedly. */
static inline VkResult lagfx_vk_idle_after_timeout(struct lagfx_vk_state *vk, const VkFence *fence) {
    return lagfx_vk_retire_fence(vk, *fence, 0) == LAGFX_VK_RETIRE_INFLIGHT ? VK_TIMEOUT : VK_SUCCESS;
}

/* Submit one command buffer on a fresh fence and wait, bounded (timeout_ns 0 = default; at most 2 waits). The ONE helper for "record, submit, wait" one-shots.
 * OK: finished. SUBMIT_FAILED: nothing in flight. LOST: device lost, nothing in flight. All three: fence already destroyed, the command buffer may be freed.
 * TIMEOUT: the fence never signalled; fence and command buffer are leaked ON PURPOSE (the work may still run): the caller must not free the command buffer or
 * anything it uses, and must report an error (never wait again). */
typedef enum { LAGFX_VK_RUN_OK = 0, LAGFX_VK_RUN_SUBMIT_FAILED, LAGFX_VK_RUN_LOST, LAGFX_VK_RUN_TIMEOUT } lagfx_vk_run_t;
lagfx_vk_run_t lagfx_vk_submit_wait(struct lagfx_vk_state *vk, VkCommandBuffer cb, uint64_t timeout_ns);

/* Free a previously-allocated primary command buffer. */
void lagfx_vk_cmdbuf_free(struct lagfx_vk_state *vk, VkCommandBuffer cb);

#endif /* LAGFX_HAVE_VULKAN */

/* Smoke-test the whole queue path: allocate a primary command buffer,
 * begin (one-time-submit), end, submit with a fresh VkFence, wait on
 * the fence with a 1-second timeout, free. Returns LAGFX_OK if the
 * fence signalled within the timeout, LAGFX_ERR_VULKAN_INIT otherwise.
 *
 * On no-vulkan builds this is a no-op that returns LAGFX_OK (so tests
 * can assert "the API exists and doesn't crash" in a uniform way). */
lagfx_status_t lagfx_vk_submit_empty(struct lagfx_vk_state *vk);

/* === Frame-level command buffer management ======================
 *
 * begin_frame: allocate a primary command buffer from the pool and
 * begin recording (one-time-submit). Stores the handle on
 * vk->frame_cmdbuf. Idempotent if a frame is already in progress.
 *
 * end_frame: end recording, submit to the graphics queue with a
 * fence, wait up to 1 second, free the command buffer. Clears
 * vk->frame_cmdbuf and vk->frame_in_progress.
 *
 * get_cmd_buf: return vk->frame_cmdbuf (VK_NULL_HANDLE if no frame
 * is in progress).
 *
 * On no-vulkan builds these are no-ops that return LAGFX_OK or
 * VK_NULL_HANDLE respectively. */
lagfx_status_t lagfx_vk_drain_pending(struct lagfx_vk_state *vk);
lagfx_status_t lagfx_vk_begin_frame(struct lagfx_vk_state *vk);
lagfx_status_t lagfx_vk_end_frame(struct lagfx_vk_state *vk);

#ifdef LAGFX_HAVE_VULKAN
VkCommandBuffer lagfx_vk_get_cmd_buf(const struct lagfx_vk_state *vk);
#else
static inline void *lagfx_vk_get_cmd_buf(const void *vk) {
    (void)vk;
    return NULL;
}
#endif

#endif /* LIBAPPLEGFX_VULKAN_COMMAND_H */
