/*
 * libapplegfx-vulkan — Vulkan command pool + empty-submit (Phase 1.B.2)
 * src/vulkan/command.c
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * === Scope =====================================================
 *
 * Layers on the VkInstance/VkDevice/VkQueue quartet created by
 * src/vulkan/instance.c. Adds:
 *
 *   lagfx_vk_command_pool_create / _destroy
 *       Own a single VkCommandPool on the graphics queue family,
 *       created with VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT
 *       so primary buffers can be reset and rerecorded (the pattern
 *       Phase 2 will use once per doorbell ring).
 *
 *   lagfx_vk_cmdbuf_alloc / _free
 *       Primary command buffer alloc + free against the pool. Thin
 *       wrappers around vkAllocateCommandBuffers / vkFreeCommandBuffers
 *       but centralise error-logging and the "pool exists?" check so
 *       upper layers stay tidy.
 *
 *   lagfx_vk_submit_empty
 *       Smoke-test path: alloc a primary buffer, begin (one-time
 *       submit), end, submit with a fresh VkFence, wait on the fence
 *       with a 1 second timeout, free. This is the "metal-no-op
 *       round-trip proved at the Vulkan level" — mirrors what the
 *       guest does via Metal (empty command buffer end-to-end) but
 *       inside our library. It's the exit gate for Phase 1.B.2.
 *
 * === Graceful degradation ======================================
 *
 * When built without Vulkan (LAGFX_HAVE_VULKAN unset) every function
 * here is a no-op that returns LAGFX_OK. The Darwin dev-host workflow
 * (no loadable ICD) keeps working: lagfx_device_new still succeeds,
 * tests that exercise non-rendering paths still pass, and the
 * submit-empty test recognises the stub path and emits SKIP.
 *
 * === Concurrency ===============================================
 *
 * Not yet thread-safe. VkCommandPool is externally synchronised per
 * Vulkan spec; once we grow multi-threaded recording we'll need one
 * pool per recording thread. Phase 1.B.2 keeps a single pool because
 * the dispatch layer is still single-threaded.
 */

#include "command.h"
#include "instance.h"
#include "common/log.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef LAGFX_HAVE_VULKAN

/* === Public entry points --------------------------------------- */

lagfx_status_t lagfx_vk_command_pool_create(struct lagfx_vk_state *vk) {
    if (!vk) {
        return LAGFX_ERR_INVALID_ARG;
    }
    if (!vk->initialized || vk->device == VK_NULL_HANDLE) {
        LAGFX_ERR("cmd_pool_create: Vulkan state not initialized");
        return LAGFX_ERR_VULKAN_INIT;
    }
    if (vk->cmd_pool != VK_NULL_HANDLE) {
        /* Already created — idempotent. */
        return LAGFX_OK;
    }

    VkCommandPoolCreateInfo ci = {
        .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        /* RESET_COMMAND_BUFFER_BIT: primary buffers allocated from
         * this pool can be reset individually via vkResetCommandBuffer
         * (vs. pool-wide reset). Matches the per-doorbell recording
         * pattern expected in Phase 2.
         *
         * We intentionally do NOT set TRANSIENT_BIT. Transient is a
         * hint for short-lived buffers that the driver may use to
         * skip some bookkeeping; we want stable, reusable buffers.
         */
        .flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = vk->graphics_queue_family,
    };

    VkResult vr = vkCreateCommandPool(vk->device, &ci, NULL, &vk->cmd_pool);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("cmd_pool_create: vkCreateCommandPool failed "
                  "(VkResult=%d)", (int)vr);
        vk->cmd_pool = VK_NULL_HANDLE;
        return LAGFX_ERR_VULKAN_INIT;
    }

    LAGFX_LOG("cmd_pool_create: pool=%p qf=%u", (void *)vk->cmd_pool,
              vk->graphics_queue_family);
    return LAGFX_OK;
}

void lagfx_vk_command_pool_destroy(struct lagfx_vk_state *vk) {
    if (!vk) {
        return;
    }
    if (vk->cmd_pool == VK_NULL_HANDLE || vk->device == VK_NULL_HANDLE) {
        return;
    }
    vkDestroyCommandPool(vk->device, vk->cmd_pool, NULL);
    vk->cmd_pool = VK_NULL_HANDLE;
}

lagfx_status_t lagfx_vk_cmdbuf_alloc(struct lagfx_vk_state *vk,
                                     VkCommandBuffer *out) {
    if (!vk || !out) {
        return LAGFX_ERR_INVALID_ARG;
    }
    *out = VK_NULL_HANDLE;
    if (!vk->initialized || vk->cmd_pool == VK_NULL_HANDLE) {
        LAGFX_ERR("cmdbuf_alloc: command pool not available");
        return LAGFX_ERR_VULKAN_INIT;
    }

    VkCommandBufferAllocateInfo ai = {
        .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool        = vk->cmd_pool,
        .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkResult vr = vkAllocateCommandBuffers(vk->device, &ai, out);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("cmdbuf_alloc: vkAllocateCommandBuffers failed "
                  "(VkResult=%d)", (int)vr);
        *out = VK_NULL_HANDLE;
        return LAGFX_ERR_VULKAN_INIT;
    }
    return LAGFX_OK;
}

void lagfx_vk_cmdbuf_free(struct lagfx_vk_state *vk, VkCommandBuffer cb) {
    if (!vk || cb == VK_NULL_HANDLE) {
        return;
    }
    if (vk->cmd_pool == VK_NULL_HANDLE || vk->device == VK_NULL_HANDLE) {
        return;
    }
    vkFreeCommandBuffers(vk->device, vk->cmd_pool, 1, &cb);
}

lagfx_status_t lagfx_vk_submit_empty(struct lagfx_vk_state *vk) {
    if (!vk) {
        return LAGFX_ERR_INVALID_ARG;
    }
    if (!vk->initialized || vk->device == VK_NULL_HANDLE
        || vk->graphics_queue == VK_NULL_HANDLE
        || vk->cmd_pool == VK_NULL_HANDLE) {
        LAGFX_ERR("submit_empty: Vulkan state not fully initialized");
        return LAGFX_ERR_VULKAN_INIT;
    }

    /* --- Allocate a primary command buffer -------------------- */
    VkCommandBuffer cb = VK_NULL_HANDLE;
    lagfx_status_t st = lagfx_vk_cmdbuf_alloc(vk, &cb);
    if (st != LAGFX_OK) {
        return st;
    }

    /* --- Begin recording (one-time submit) -------------------- */
    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VkResult vr = vkBeginCommandBuffer(cb, &bi);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("submit_empty: vkBeginCommandBuffer failed (VkResult=%d)",
                  (int)vr);
        lagfx_vk_cmdbuf_free(vk, cb);
        return LAGFX_ERR_VULKAN_INIT;
    }

    /* No rendering commands — this is the "Metal no-op" analogue. */

    vr = vkEndCommandBuffer(cb);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("submit_empty: vkEndCommandBuffer failed (VkResult=%d)",
                  (int)vr);
        lagfx_vk_cmdbuf_free(vk, cb);
        return LAGFX_ERR_VULKAN_INIT;
    }

    /* --- Create a fence --------------------------------------- */
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        /* Unsignaled by default — we want vkWaitForFences below to
         * actually block until submission completes. */
        .flags = 0,
    };
    vr = vkCreateFence(vk->device, &fci, NULL, &fence);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("submit_empty: vkCreateFence failed (VkResult=%d)",
                  (int)vr);
        lagfx_vk_cmdbuf_free(vk, cb);
        return LAGFX_ERR_VULKAN_INIT;
    }

    /* --- Submit ----------------------------------------------- */
    VkSubmitInfo si = {
        .sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount   = 1,
        .pCommandBuffers      = &cb,
    };
    vr = lagfx_vk_queue_submit(vk, &si, fence);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("submit_empty: vkQueueSubmit failed (VkResult=%d)",
                  (int)vr);
        vkDestroyFence(vk->device, fence, NULL);
        lagfx_vk_cmdbuf_free(vk, cb);
        return LAGFX_ERR_VULKAN_INIT;
    }

    /* --- Wait (1 second budget) ------------------------------- */
    /* 1 second in nanoseconds. Empty submit on lavapipe should be
     * sub-millisecond; the generous timeout is defensive against a
     * busy CI host. If it fires we want a clear failure, not a hang. */
    const uint64_t timeout_ns = 1ull * 1000ull * 1000ull * 1000ull;
    vr = lagfx_vk_wait_fences(vk, 1, &fence, VK_TRUE, timeout_ns);
    lagfx_status_t result = LAGFX_OK;
    if (vr == VK_TIMEOUT) {
        LAGFX_ERR("submit_empty: vkWaitForFences timed out after 1s");
        result = LAGFX_ERR_VULKAN_INIT;
    } else if (vr != VK_SUCCESS) {
        LAGFX_ERR("submit_empty: vkWaitForFences failed (VkResult=%d)",
                  (int)vr);
        result = LAGFX_ERR_VULKAN_INIT;
    }

    /* --- Cleanup ---------------------------------------------- */
    vkDestroyFence(vk->device, fence, NULL);
    lagfx_vk_cmdbuf_free(vk, cb);

    if (result == LAGFX_OK) {
        LAGFX_LOG("submit_empty: empty submit round-trip OK");
    }
    return result;
}

lagfx_status_t lagfx_vk_drain_pending(struct lagfx_vk_state *vk) {
    if (!vk || !vk->pending_fence_valid) {
        return LAGFX_OK;
    }

    VkResult vr = vkGetFenceStatus(vk->device, vk->pending_fence);

    if (vr == VK_NOT_READY) {
        return LAGFX_ERR_BACKEND;
    }

    if (vr != VK_SUCCESS) {
        LAGFX_ERR("drain_pending: vkGetFenceStatus failed (VkResult=%d)",
                  (int)vr);
    }

    if (vk->pending_cmdbuf != VK_NULL_HANDLE) {
        lagfx_vk_cmdbuf_free(vk, vk->pending_cmdbuf);
        vk->pending_cmdbuf = VK_NULL_HANDLE;
    }

    vkResetFences(vk->device, 1, &vk->pending_fence);
    vk->pending_fence_valid = false;
    return LAGFX_OK;
}

lagfx_status_t lagfx_vk_begin_frame(struct lagfx_vk_state *vk) {
    if (!vk || !vk->initialized) {
        return LAGFX_ERR_INVALID_ARG;
    }
    if (vk->frame_in_progress) {
        return LAGFX_OK;
    }
    if (vk->cmd_pool == VK_NULL_HANDLE) {
        LAGFX_ERR("begin_frame: command pool not available");
        return LAGFX_ERR_VULKAN_INIT;
    }

    lagfx_status_t drain = lagfx_vk_drain_pending(vk);
    if (drain != LAGFX_OK) {
        return LAGFX_ERR_BACKEND;
    }

    lagfx_status_t st = lagfx_vk_cmdbuf_alloc(vk, &vk->frame_cmdbuf);
    if (st != LAGFX_OK) {
        return st;
    }

    VkCommandBufferBeginInfo bi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VkResult vr = vkBeginCommandBuffer(vk->frame_cmdbuf, &bi);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("begin_frame: vkBeginCommandBuffer failed (VkResult=%d)",
                  (int)vr);
        lagfx_vk_cmdbuf_free(vk, vk->frame_cmdbuf);
        vk->frame_cmdbuf = VK_NULL_HANDLE;
        return LAGFX_ERR_VULKAN_INIT;
    }

    vk->frame_in_progress = true;
    LAGFX_LOG("begin_frame: cmdbuf=%p", (void *)vk->frame_cmdbuf);
    return LAGFX_OK;
}

lagfx_status_t lagfx_vk_end_frame(struct lagfx_vk_state *vk) {
    if (!vk || !vk->frame_in_progress) {
        return LAGFX_OK;
    }

    if (vk->pending_fence_valid) {
        LAGFX_WARN("end_frame: previous submission still pending, draining first");
        lagfx_vk_drain_pending(vk);
    }

    VkResult vr = vkEndCommandBuffer(vk->frame_cmdbuf);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("end_frame: vkEndCommandBuffer failed (VkResult=%d)",
                  (int)vr);
        lagfx_vk_cmdbuf_free(vk, vk->frame_cmdbuf);
        vk->frame_cmdbuf = VK_NULL_HANDLE;
        vk->frame_in_progress = false;
        return LAGFX_ERR_VULKAN_INIT;
    }

    if (vk->frame_fence == VK_NULL_HANDLE) {
        VkFenceCreateInfo fci = {
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        };
        vr = vkCreateFence(vk->device, &fci, NULL, &vk->frame_fence);
        if (vr != VK_SUCCESS) {
            LAGFX_ERR("end_frame: vkCreateFence failed (VkResult=%d)",
                      (int)vr);
            lagfx_vk_cmdbuf_free(vk, vk->frame_cmdbuf);
            vk->frame_cmdbuf = VK_NULL_HANDLE;
            vk->frame_in_progress = false;
            return LAGFX_ERR_VULKAN_INIT;
        }
    } else {
        vkResetFences(vk->device, 1, &vk->frame_fence);
    }

    VkSubmitInfo si = {
        .sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers    = &vk->frame_cmdbuf,
    };
    vr = lagfx_vk_queue_submit(vk, &si, vk->frame_fence);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("end_frame: vkQueueSubmit failed (VkResult=%d)", (int)vr);
        lagfx_vk_cmdbuf_free(vk, vk->frame_cmdbuf);
        vk->frame_cmdbuf = VK_NULL_HANDLE;
        vk->frame_in_progress = false;
        return LAGFX_ERR_VULKAN_INIT;
    }

    vk->pending_fence = vk->frame_fence;
    vk->pending_fence_valid = true;
    vk->pending_cmdbuf = vk->frame_cmdbuf;
    vk->frame_cmdbuf = VK_NULL_HANDLE;
    vk->frame_in_progress = false;
    LAGFX_LOG("end_frame: submitted (non-blocking)");
    return LAGFX_OK;
}

VkCommandBuffer lagfx_vk_get_cmd_buf(const struct lagfx_vk_state *vk) {
    if (!vk || !vk->frame_in_progress) {
        return VK_NULL_HANDLE;
    }
    return vk->frame_cmdbuf;
}

#else  /* !LAGFX_HAVE_VULKAN -------------------------------------- */

/* No-vulkan stubs. Preserve the Darwin-no-ICD development path by
 * returning success; callers must treat the handles as opaque and
 * not dereference. */

lagfx_status_t lagfx_vk_command_pool_create(struct lagfx_vk_state *vk) {
    (void)vk;
    return LAGFX_OK;
}

void lagfx_vk_command_pool_destroy(struct lagfx_vk_state *vk) {
    (void)vk;
}

lagfx_status_t lagfx_vk_submit_empty(struct lagfx_vk_state *vk) {
    (void)vk;
    return LAGFX_OK;
}

lagfx_status_t lagfx_vk_drain_pending(struct lagfx_vk_state *vk) {
    (void)vk;
    return LAGFX_OK;
}

lagfx_status_t lagfx_vk_begin_frame(struct lagfx_vk_state *vk) {
    (void)vk;
    return LAGFX_OK;
}

lagfx_status_t lagfx_vk_end_frame(struct lagfx_vk_state *vk) {
    (void)vk;
    return LAGFX_OK;
}

#endif /* LAGFX_HAVE_VULKAN */


#ifdef LAGFX_HAVE_VULKAN
static atomic_ullong g_gpu_timeouts, g_gpu_failures, g_gpu_submit_failures;

uint64_t lagfx_vk_wait_default_ns(void) {
    uint64_t ns;
    {
        const char *e = getenv("LAGFX_VK_WAIT_MS");
        if (!e) e = getenv("LAGFX_GPU_WAIT_MS");   /* alias */
        unsigned long ms = e ? strtoul(e, NULL, 10) : 0;
        ns = (ms ? ms : 2000ul) * 1000000ull;
    }
    return ns;
}

void lagfx_vk_note_gpu_failure(bool timeout) {
    atomic_fetch_add(timeout ? &g_gpu_timeouts : &g_gpu_failures, 1);
}

static atomic_int g_inject = 0x7fffffff;   /* test seam: the VkResult the next fence wait/status reports (0x7fffffff = none, sticky until reset) */
void lagfx_vk_test_inject_fence_result(int vkresult) { atomic_store(&g_inject, vkresult); }

VkResult lagfx_vk_fence_status_raw(struct lagfx_vk_state *vk, VkFence fence, uint64_t timeout_ns) {
    int inj = atomic_load(&g_inject);
    if (inj != 0x7fffffff) return (VkResult)inj;
    return timeout_ns ? vkWaitForFences(vk->device, 1, &fence, VK_TRUE, timeout_ns) : vkGetFenceStatus(vk->device, fence);
}

lagfx_vk_wait_result_t lagfx_vk_wait_bounded(struct lagfx_vk_state *vk, VkFence fence, uint64_t timeout_ns) {
    if (!vk || vk->device == VK_NULL_HANDLE || fence == VK_NULL_HANDLE) return LAGFX_VK_WAIT_FAILED;
    VkResult r = lagfx_vk_fence_status_raw(vk, fence, timeout_ns ? timeout_ns : lagfx_vk_wait_default_ns());
    if (r == VK_SUCCESS) return LAGFX_VK_WAIT_OK;
    if (r == VK_TIMEOUT || r == VK_NOT_READY) { lagfx_vk_note_gpu_failure(true); LAGFX_WARN("vk wait: timeout (slow, not failed)"); return LAGFX_VK_WAIT_TIMEOUT; }
    lagfx_vk_note_gpu_failure(false);
    if (r == VK_ERROR_DEVICE_LOST) lagfx_vk_mark_device_lost(vk);
    LAGFX_ERR("vk wait: VkResult %d (device lost?)", (int)r);
    return LAGFX_VK_WAIT_FAILED;
}

static atomic_int g_inject_submit = 0x7fffffff;
void lagfx_vk_test_inject_submit_result(int vkresult) { atomic_store(&g_inject_submit, vkresult); }

bool lagfx_vk_device_lost(const struct lagfx_vk_state *vk) { return vk && __atomic_load_n(&vk->device_lost, __ATOMIC_ACQUIRE); }
void lagfx_vk_mark_device_lost(struct lagfx_vk_state *vk) {
    if (vk && !__atomic_exchange_n(&vk->device_lost, true, __ATOMIC_ACQ_REL)) LAGFX_ERR("vk: VK_ERROR_DEVICE_LOST seen; no new GPU work is submitted from now on (objects can still be destroyed)");
}

/* Teardown: wait, BOUNDED, until everything already submitted to the graphics queue has finished (an empty submit behind it on the same fence; the queue is serial, so the fence
 * signals after all earlier work). True: idle, or the device is lost / the submit was refused (nothing runs). False: still busy after wait_ms: the caller must NOT destroy the
 * command pool / device (leak them). Deliberately bypasses the sticky lost flag and the test injection seams: a device that a heuristic marked hung may still be running work. */
bool lagfx_vk_wait_idle_bounded(struct lagfx_vk_state *vk, uint32_t wait_ms) {
    if (!vk || vk->device == VK_NULL_HANDLE || vk->graphics_queue == VK_NULL_HANDLE) return true;
    VkFence f = VK_NULL_HANDLE;
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(vk->device, &fci, NULL, &f) != VK_SUCCESS) return false;   /* cannot prove idle: do not destroy under possibly-running work */
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkResult r = vkQueueSubmit(vk->graphics_queue, 1, &si, f);
    if (r == VK_SUCCESS) r = vkWaitForFences(vk->device, 1, &f, VK_TRUE, (uint64_t)wait_ms * 1000000ull);
    if (r == VK_SUCCESS) { vkDestroyFence(vk->device, f, NULL); return true; }
    if (r == VK_ERROR_DEVICE_LOST) { vkDestroyFence(vk->device, f, NULL); return true; }   /* a lost device runs nothing */
    return false;   /* timeout / out of memory: the fence is leaked with the rest (destroying it while the queue may still signal it is invalid) */
}

VkResult lagfx_vk_queue_submit(struct lagfx_vk_state *vk, const VkSubmitInfo *si, VkFence fence) {
    if (!vk || !si || vk->graphics_queue == VK_NULL_HANDLE) return VK_ERROR_INITIALIZATION_FAILED;
    int inj = atomic_load(&g_inject_submit);
    VkResult r;
    if (lagfx_vk_device_lost(vk)) r = VK_ERROR_DEVICE_LOST;   /* nothing new goes to a lost device */
    else if (inj != 0x7fffffff) r = (VkResult)inj;            /* test seam: reported, not submitted */
    else r = vkQueueSubmit(vk->graphics_queue, 1, si, fence);
    if (r == VK_ERROR_DEVICE_LOST) lagfx_vk_mark_device_lost(vk);
    return r;
}

VkResult lagfx_vk_wait_fences(struct lagfx_vk_state *vk, uint32_t n, const VkFence *fences, VkBool32 wait_all, uint64_t timeout_ns) {
    VkResult r = vkWaitForFences(vk->device, n, fences, wait_all, timeout_ns);
    if (r == VK_ERROR_DEVICE_LOST) lagfx_vk_mark_device_lost(vk);
    return r;
}

/* Bounded, never-blocking-forever replacement for "vkWaitForFences timed out -> vkDeviceWaitIdle() -> free": one more bounded wait on the SAME fence.
 * vkDeviceWaitIdle has no timeout; on a driver whose fence never signals (observed class: Adreno stock drivers) it blocks the dispatcher forever. */
lagfx_vk_retire_t lagfx_vk_retire_fence(struct lagfx_vk_state *vk, VkFence fence, uint64_t grace_ns) {
    if (!vk || vk->device == VK_NULL_HANDLE || fence == VK_NULL_HANDLE) return LAGFX_VK_RETIRE_INFLIGHT;
    if (lagfx_vk_device_lost(vk)) return LAGFX_VK_RETIRE_LOST;
    VkResult r = lagfx_vk_fence_status_raw(vk, fence, grace_ns ? grace_ns : lagfx_vk_wait_default_ns());
    if (r == VK_SUCCESS) return LAGFX_VK_RETIRE_DONE;
    if (r == VK_ERROR_DEVICE_LOST) { lagfx_vk_mark_device_lost(vk); return LAGFX_VK_RETIRE_LOST; }
    /* timeout / unknown after two bounded waits: the queue is serial, so every later submission would wait behind this one (the observed Adreno stock-driver
     * behaviour: a fence that never signals, no DEVICE_LOST). Treat the device as lost from now on: no new work, every later caller answers at once with an error
     * instead of paying the bounded wait again. The work may still run: the caller must leak what it uses. */
    LAGFX_ERR("vk: fence unsignalled after the grace wait: device treated as hung/lost (sticky), no further GPU work");
    lagfx_vk_mark_device_lost(vk);
    return LAGFX_VK_RETIRE_INFLIGHT;
}

lagfx_vk_run_t lagfx_vk_submit_wait(struct lagfx_vk_state *vk, VkCommandBuffer cb, uint64_t timeout_ns) {
    if (!vk || vk->device == VK_NULL_HANDLE || cb == VK_NULL_HANDLE) return LAGFX_VK_RUN_SUBMIT_FAILED;
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(vk->device, &fci, NULL, &fence) != VK_SUCCESS) return LAGFX_VK_RUN_SUBMIT_FAILED;
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    VkResult r = lagfx_vk_queue_submit(vk, &si, fence);
    if (r != VK_SUCCESS) {
        atomic_fetch_add(&g_gpu_submit_failures, 1);
        vkDestroyFence(vk->device, fence, NULL);
        return r == VK_ERROR_DEVICE_LOST ? LAGFX_VK_RUN_LOST : LAGFX_VK_RUN_SUBMIT_FAILED;
    }
    uint64_t t = timeout_ns ? timeout_ns : lagfx_vk_wait_default_ns();
    r = lagfx_vk_fence_status_raw(vk, fence, t);
    if (r == VK_SUCCESS) { vkDestroyFence(vk->device, fence, NULL); return LAGFX_VK_RUN_OK; }
    if (r == VK_TIMEOUT || r == VK_NOT_READY) {
        lagfx_vk_note_gpu_failure(true);
        lagfx_vk_retire_t g = lagfx_vk_retire_fence(vk, fence, t);
        if (g == LAGFX_VK_RETIRE_DONE) { vkDestroyFence(vk->device, fence, NULL); return LAGFX_VK_RUN_OK; }   /* only slow */
        if (g == LAGFX_VK_RETIRE_LOST) { vkDestroyFence(vk->device, fence, NULL); return LAGFX_VK_RUN_LOST; }
        LAGFX_ERR("vk submit_wait: fence not signalled after 2 bounded waits (%llu ms each): work treated as in flight, fence + command buffer leaked, caller answers with an error",
                  (unsigned long long)(t / 1000000ull));
        return LAGFX_VK_RUN_TIMEOUT;   /* fence intentionally NOT destroyed */
    }
    lagfx_vk_note_gpu_failure(false);
    if (r == VK_ERROR_DEVICE_LOST) lagfx_vk_mark_device_lost(vk);
    vkDestroyFence(vk->device, fence, NULL);   /* a lost device runs nothing */
    return r == VK_ERROR_DEVICE_LOST ? LAGFX_VK_RUN_LOST : LAGFX_VK_RUN_SUBMIT_FAILED;
}

lagfx_status_t lagfx_vk_submit_checked(struct lagfx_vk_state *vk, const VkSubmitInfo *si, VkFence fence) {
    if (!vk || !si || vk->graphics_queue == VK_NULL_HANDLE) return LAGFX_ERR_INVALID_ARG;
    VkResult r = lagfx_vk_queue_submit(vk, si, fence);
    if (r == VK_SUCCESS) return LAGFX_OK;
    atomic_fetch_add(&g_gpu_submit_failures, 1);
    LAGFX_ERR("vkQueueSubmit failed: VkResult %d", (int)r);
    return LAGFX_ERR_BACKEND;
}

void lagfx_vk_gpu_fail_stats(uint64_t *timeouts, uint64_t *failures, uint64_t *submit_failures) {
    if (timeouts) *timeouts = atomic_load(&g_gpu_timeouts);
    if (failures) *failures = atomic_load(&g_gpu_failures);
    if (submit_failures) *submit_failures = atomic_load(&g_gpu_submit_failures);
}
#else
void lagfx_vk_note_gpu_failure(bool timeout) { (void)timeout; }
void lagfx_vk_gpu_fail_stats(uint64_t *t, uint64_t *f, uint64_t *s) { if (t) *t = 0; if (f) *f = 0; if (s) *s = 0; }
#endif
