/*
 * GPU synchronisation guards: bounded fence waits, device-lost handling, barrier recipes (host test, lavapipe or any ICD; SKIP without one)
 * tests/sync-guard-unit.c
 *
 * Covers (all on the host; NOTHING here proves Adreno / Turnip behaviour, only that the library reacts correctly to the VkResults a driver can return):
 *   1. lagfx_vk_wait_bounded: injected VK_TIMEOUT -> TIMEOUT within the bound (no UINT64_MAX), injected DEVICE_LOST -> FAILED + sticky lost flag.
 *   2. lagfx_vk_retire_fence: a REAL fence that is never submitted (never signals) -> INFLIGHT within the grace bound and the device is marked lost; a signalled one -> DONE.
 *   3. lagfx_vk_submit_wait: OK on lavapipe; injected never-signalling fence -> TIMEOUT (bounded, device marked lost); later submits are refused without reaching the driver;
 *      injected submit DEVICE_LOST -> LOST.
 *   4. blit copy texture->texture: the copy submits and completes on a real device (pixel content is NOT read back here), an injected never-signalling fence returns an ERROR (it used to ignore the result and wait UINT64_MAX), a lost device
 *      returns an error without submitting, the images' tracked layout only changes on success.
 *   5. barrier recipes (sync_barrier.h): the entry barrier names ALL_COMMANDS/MEMORY_WRITE as source, the leave barrier makes the result visible to ALL_COMMANDS, UNDEFINED needs no source access.
 * SPDX-License-Identifier: MIT
 */
#include "libapplegfx-vulkan.h"
#include "device.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"
#include "vulkan/iosurface.h"
#include "vulkan/sync_barrier.h"
#include "translate/blit_encoder.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>

/* the tests leak on purpose after an injected hang (the work 'may still run'): leak reports are not the point here (ASan/LSan builds) */
const char *__lsan_default_options(void) { return "exitcode=0"; }
const char *__asan_default_options(void) { return "detect_leaks=0"; }

static int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL: %s\n", m); g_fail++; } else fprintf(stdout, "PASS: %s\n", m); } while (0)

static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }

static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static bool cb_read(void *a, uint64_t g, uint64_t l, void *d) { (void)a; (void)g; (void)l; (void)d; return true; }
static void cb_irq(void *a, uint32_t v) { (void)a; (void)v; }

static lagfx_device_t *make_device(void) {
    lagfx_device_descriptor_t d; memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xcafeu; d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map;
    d.shell.unmap_memory = cb_unmap; d.shell.read_memory = cb_read; d.shell.raise_interrupt = cb_irq; d.thread_count = 2;
    char *err = NULL; lagfx_device_t *dev = lagfx_device_new(&d, &err); free(err); return dev;
}

#ifdef LAGFX_HAVE_VULKAN
#define NOINJ 0x7fffffff
static void vk_reset(struct lagfx_vk_state *vk) {
    lagfx_vk_test_inject_fence_result(NOINJ); lagfx_vk_test_inject_submit_result(NOINJ);
    __atomic_store_n(&vk->device_lost, false, __ATOMIC_RELEASE);
}

static VkCommandBuffer empty_cb(struct lagfx_vk_state *vk) {
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (lagfx_vk_cmdbuf_alloc(vk, &cb) != LAGFX_OK) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cb, &bi); vkEndCommandBuffer(cb);
    return cb;
}

static void test_wait_bounded(struct lagfx_vk_state *vk) {
    VkFence f; VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    vkCreateFence(vk->device, &fci, NULL, &f);   /* never submitted: it can never signal */
    uint64_t t0 = now_ms();
    lagfx_vk_wait_result_t r = lagfx_vk_wait_bounded(vk, f, 50ull * 1000000ull);
    uint64_t dt = now_ms() - t0;
    CHECK(r == LAGFX_VK_WAIT_TIMEOUT, "never-signalling real fence: wait_bounded -> TIMEOUT");
    CHECK(dt >= 40 && dt < 2000, "wait_bounded returned after ~the bound, not after UINT64_MAX");
    CHECK(!lagfx_vk_device_lost(vk), "a plain timeout alone does not mark the device lost (wait_bounded: 'slow, not failed')");
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);
    r = lagfx_vk_wait_bounded(vk, f, 50ull * 1000000ull);
    CHECK(r == LAGFX_VK_WAIT_FAILED && lagfx_vk_device_lost(vk), "injected DEVICE_LOST: FAILED + sticky lost flag");
    vk_reset(vk); vkDestroyFence(vk->device, f, NULL);
}

static void test_retire(struct lagfx_vk_state *vk) {
    VkFence f; VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    vkCreateFence(vk->device, &fci, NULL, &f);
    uint64_t t0 = now_ms();
    lagfx_vk_retire_t r = lagfx_vk_retire_fence(vk, f, 30ull * 1000000ull);
    CHECK(r == LAGFX_VK_RETIRE_INFLIGHT && now_ms() - t0 < 2000, "retire: never-signalling fence -> INFLIGHT, bounded (no vkDeviceWaitIdle)");
    CHECK(lagfx_vk_device_lost(vk), "retire INFLIGHT marks the device hung/lost: later callers answer at once");
    CHECK(lagfx_vk_retire_fence(vk, f, 30ull * 1000000ull) == LAGFX_VK_RETIRE_LOST, "once marked, retire answers LOST immediately");
    vk_reset(vk);
    vkDestroyFence(vk->device, f, NULL);
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vkCreateFence(vk->device, &fci, NULL, &f);
    CHECK(lagfx_vk_retire_fence(vk, f, 30ull * 1000000ull) == LAGFX_VK_RETIRE_DONE, "retire: signalled fence -> DONE");
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);
    CHECK(lagfx_vk_retire_fence(vk, f, 30ull * 1000000ull) == LAGFX_VK_RETIRE_LOST && lagfx_vk_device_lost(vk), "retire: DEVICE_LOST -> LOST (safe to free)");
    vk_reset(vk); vkDestroyFence(vk->device, f, NULL);
}

static void test_submit_wait(struct lagfx_vk_state *vk) {
    VkCommandBuffer cb = empty_cb(vk);
    CHECK(cb != VK_NULL_HANDLE && lagfx_vk_submit_wait(vk, cb, 2000ull * 1000000ull) == LAGFX_VK_RUN_OK, "submit_wait: real empty submit -> OK");
    lagfx_vk_cmdbuf_free(vk, cb);

    /* the driver reports the fence as never completing (VK_TIMEOUT on every wait, as a fence that never signals would) */
    cb = empty_cb(vk);
    lagfx_vk_test_inject_fence_result(VK_TIMEOUT);
    uint64_t t0 = now_ms();
    lagfx_vk_run_t r = lagfx_vk_submit_wait(vk, cb, 40ull * 1000000ull);
    uint64_t dt = now_ms() - t0;
    CHECK(r == LAGFX_VK_RUN_TIMEOUT, "submit_wait: never-signalling fence -> TIMEOUT (error answer, not a hang)");
    CHECK(dt < 3000, "submit_wait returned within two bounded waits");
    CHECK(lagfx_vk_device_lost(vk), "after the unsignalled fence the device counts as hung/lost");
    lagfx_vk_test_inject_fence_result(NOINJ);   /* cb leaked on purpose (the work 'may still run'); the pool frees it at teardown */

    VkCommandBuffer cb2 = empty_cb(vk);
    t0 = now_ms();
    CHECK(lagfx_vk_submit_wait(vk, cb2, 2000ull * 1000000ull) == LAGFX_VK_RUN_LOST, "later submit_wait on a lost device -> LOST immediately, nothing reaches the driver");
    CHECK(now_ms() - t0 < 500, "...and without waiting");
    lagfx_vk_cmdbuf_free(vk, cb2);

    vk_reset(vk);
    cb = empty_cb(vk);
    lagfx_vk_test_inject_submit_result(VK_ERROR_DEVICE_LOST);
    CHECK(lagfx_vk_submit_wait(vk, cb, 40ull * 1000000ull) == LAGFX_VK_RUN_LOST && lagfx_vk_device_lost(vk), "submit DEVICE_LOST -> LOST + sticky flag");
    lagfx_vk_cmdbuf_free(vk, cb);
    vk_reset(vk);
    cb = empty_cb(vk);
    lagfx_vk_test_inject_submit_result(VK_ERROR_OUT_OF_HOST_MEMORY);
    CHECK(lagfx_vk_submit_wait(vk, cb, 40ull * 1000000ull) == LAGFX_VK_RUN_SUBMIT_FAILED && !lagfx_vk_device_lost(vk), "submit OOM -> SUBMIT_FAILED, device not lost");
    lagfx_vk_cmdbuf_free(vk, cb);
    {   /* the gate every exec submit (arm64_resources.c submit_fence) goes through: a lost device refuses at once, whatever the driver would answer */
        vk_reset(vk); cb = empty_cb(vk);
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
        lagfx_vk_mark_device_lost(vk);
        lagfx_vk_test_inject_submit_result(VK_SUCCESS);   /* a driver that would accept: must not be reached */
        CHECK(lagfx_vk_queue_submit(vk, &si, VK_NULL_HANDLE) == VK_ERROR_DEVICE_LOST, "queue_submit on a lost device -> DEVICE_LOST without reaching the driver");
        CHECK(lagfx_vk_queue_submit(vk, &si, VK_NULL_HANDLE) == VK_ERROR_DEVICE_LOST, "...every time (sticky)");
        lagfx_vk_cmdbuf_free(vk, cb);
    }
    vk_reset(vk);
}

static void test_barrier_recipes(void) {
    VkImageMemoryBarrier b; VkPipelineStageFlags ss, ds;
    CHECK(lagfx_sync_image_barrier(LAGFX_SYNC_ENTER_TRANSFER_SRC, (VkImage)(uintptr_t)1, 0, 0, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, &b, &ss, &ds), "recipe: enter src");
    CHECK(ss == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT && (b.srcAccessMask & VK_ACCESS_MEMORY_WRITE_BIT), "enter src: waits for ALL foreign work, makes its writes available (render / compute / write-back)");
    CHECK(ds == VK_PIPELINE_STAGE_TRANSFER_BIT && b.dstAccessMask == VK_ACCESS_TRANSFER_READ_BIT && b.oldLayout == VK_IMAGE_LAYOUT_GENERAL && b.newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, "enter src: dst = transfer read, layouts carried");
    lagfx_sync_image_barrier(LAGFX_SYNC_ENTER_TRANSFER_DST, (VkImage)(uintptr_t)1, 2, 3, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &b, &ss, &ds);
    CHECK((b.srcAccessMask & VK_ACCESS_MEMORY_READ_BIT) && (b.srcAccessMask & VK_ACCESS_MEMORY_WRITE_BIT) && ss == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, "enter dst: WAR + WAW against foreign readers / writers");
    CHECK(b.subresourceRange.baseMipLevel == 2 && b.subresourceRange.baseArrayLayer == 3 && b.subresourceRange.levelCount == 1, "recipe: subresource carried");
    lagfx_sync_image_barrier(LAGFX_SYNC_ENTER_TRANSFER_DST, (VkImage)(uintptr_t)1, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &b, &ss, &ds);
    CHECK(b.srcAccessMask == 0, "UNDEFINED old layout: no source access (nothing to preserve)");
    lagfx_sync_image_barrier(LAGFX_SYNC_LEAVE_TRANSFER_DST, (VkImage)(uintptr_t)1, 0, 0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, &b, &ss, &ds);
    CHECK(ss == VK_PIPELINE_STAGE_TRANSFER_BIT && (b.srcAccessMask & VK_ACCESS_TRANSFER_WRITE_BIT) && ds == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT && (b.dstAccessMask & VK_ACCESS_MEMORY_READ_BIT),
          "leave dst: transfer write visible to every later stage (not only FRAGMENT_SHADER)");
    lagfx_sync_image_barrier(LAGFX_SYNC_LEAVE_TRANSFER_SRC, (VkImage)(uintptr_t)1, 0, 0, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, &b, &ss, &ds);
    CHECK(ss == VK_PIPELINE_STAGE_TRANSFER_BIT && ds == VK_PIPELINE_STAGE_ALL_COMMANDS_BIT && b.srcAccessMask == 0, "leave src: execution order + visibility, no (read-only) source access");
    CHECK(!lagfx_sync_image_barrier(LAGFX_SYNC_ENTER_TRANSFER_SRC, 0, 0, 0, 0, 0, NULL, &ss, &ds), "recipe: NULL out refused");
}

static void test_blit_copy(struct lagfx_vk_state *vk) {
    lagfx_vk_iosurface_t *a = NULL, *b = NULL;
    if (lagfx_vk_iosurface_create(vk, 8, 8, 70, &a) != LAGFX_OK || lagfx_vk_iosurface_create(vk, 8, 8, 70, &b) != LAGFX_OK) { fprintf(stdout, "SKIP: iosurface_create failed\n"); return; }
    const uint8_t px[4] = { 11, 22, 33, 255 };
    uint8_t *buf = malloc(8 * 8 * 4); for (int i = 0; i < 64; i++) memcpy(buf + 4 * i, px, 4);
    CHECK(lagfx_vk_iosurface_upload_pixels(vk, a, buf, 256) == LAGFX_OK, "upload source pixels");
    MTLOrigin o = { 0, 0, 0 }; MTLSize sz = { 8, 8, 1 };
    lagfx_status_t st = lagfx_translate_blit_copy_texture_to_texture(vk, a, b, &o, &sz, 0, 0);
    CHECK(st == LAGFX_OK, "blit copy tex->tex succeeds on a real device");
    CHECK(a->layout == VK_IMAGE_LAYOUT_GENERAL && b->layout == VK_IMAGE_LAYOUT_GENERAL, "tracked layout is GENERAL after success (matches the real restore barrier)");

    VkImageLayout la = a->layout, lb = b->layout;
    lagfx_vk_test_inject_fence_result(VK_TIMEOUT);
    setenv("LAGFX_VK_WAIT_MS", "40", 1);
    uint64_t t0 = now_ms();
    st = lagfx_translate_blit_copy_texture_to_texture(vk, a, b, &o, &sz, 0, 0);
    CHECK(st != LAGFX_OK, "never-signalling fence: the blit reports an ERROR (used to wait UINT64_MAX and answer OK)");
    CHECK(now_ms() - t0 < 3000, "...within two bounded waits");
    CHECK(a->layout == la && b->layout == lb, "tracked layouts unchanged on failure");
    CHECK(lagfx_vk_device_lost(vk), "...and the device is now treated as lost");
    lagfx_vk_test_inject_fence_result(NOINJ);
    t0 = now_ms();
    st = lagfx_translate_blit_copy_texture_to_texture(vk, a, b, &o, &sz, 0, 0);
    CHECK(st != LAGFX_OK && now_ms() - t0 < 500, "lost device: blit refuses at once with an error, nothing submitted");
    unsetenv("LAGFX_VK_WAIT_MS");
    vk_reset(vk);
    free(buf);
    /* a and b are leaked on purpose after the timeout test: the 'in-flight' command buffer references them */
}

/* teardown guard: lagfx_vk_wait_idle_bounded is bounded while the queue is blocked (a command buffer waiting on a host event that is set only later), and true once it drains */
static void test_wait_idle_bounded(struct lagfx_vk_state *vk) {
    VkEvent ev; VkEventCreateInfo eci = { .sType = VK_STRUCTURE_TYPE_EVENT_CREATE_INFO };
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (vkCreateEvent(vk->device, &eci, NULL, &ev) != VK_SUCCESS || lagfx_vk_cmdbuf_alloc(vk, &cb) != LAGFX_OK) { fprintf(stdout, "SKIP: event / cmdbuf unavailable\n"); return; }
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cb, &bi);
    vkCmdWaitEvents(cb, 1, &ev, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, NULL, 0, NULL, 0, NULL);
    vkEndCommandBuffer(cb);
    VkFence f; VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    vkCreateFence(vk->device, &fci, NULL, &f);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    CHECK(vkQueueSubmit(vk->graphics_queue, 1, &si, f) == VK_SUCCESS, "blocking submit (waits for a host event)");
    uint64_t t0 = now_ms();
    bool idle = lagfx_vk_wait_idle_bounded(vk, 150);
    uint64_t dt = now_ms() - t0;
    CHECK(!idle && dt >= 100 && dt < 3000, "wait_idle_bounded: queue blocked -> false after ~the bound (no hang)");
    vkSetEvent(vk->device, ev);
    CHECK(lagfx_vk_wait_idle_bounded(vk, 5000), "wait_idle_bounded: true once the queue drained");
    CHECK(vkGetFenceStatus(vk->device, f) == VK_SUCCESS, "the earlier work really finished");
    vkDestroyFence(vk->device, f, NULL); lagfx_vk_cmdbuf_free(vk, cb); vkDestroyEvent(vk->device, ev, NULL);
    lagfx_vk_mark_device_lost(vk);   /* a sticky 'lost' flag (set by a heuristic) must not make the wait skip real work: idle is still established */
    CHECK(lagfx_vk_wait_idle_bounded(vk, 1000), "wait_idle_bounded ignores the sticky lost flag and still returns true on an idle queue");
    vk_reset(vk);
}

/* Shutdown paths, each in a CHILD process (a hung shutdown or a crash must fail this test, not take it down):
 *   mode 0: queue blocked for good (a command buffer waits on a host event nobody sets = a fence that never signals, no DEVICE_LOST) -> lagfx_device_free returns within the bound
 *           (LAGFX_VK_SHUTDOWN_IDLE_MS) and leaks the Vulkan objects instead of destroying them under running work
 *   mode 1: device marked lost (sticky flag, queue itself idle) -> free destroys normally, no crash
 *   mode 2: blocked, but released just before the free -> free succeeds normally (the bounded wait does not give up early)
 *   mode 3: plain free, nothing in flight
 *   mode 4: vk->leak_device (a pipeline compile worker was left running in the driver by lagfx_pipe_async_free): the device is NOT destroyed; the handle still works afterwards */
static int shutdown_child(int mode) {
    setenv("LAGFX_VK_SHUTDOWN_IDLE_MS", mode == 2 ? "5000" : "300", 1);
    lagfx_device_t *dev = make_device();
    if (!dev || !dev->vk || !dev->vk->initialized) return 77;   /* no ICD */
    struct lagfx_vk_state *vk = dev->vk;
    VkEvent ev = VK_NULL_HANDLE; VkCommandBuffer cb = VK_NULL_HANDLE;
    if (mode == 0 || mode == 2) {
        VkEventCreateInfo eci = { .sType = VK_STRUCTURE_TYPE_EVENT_CREATE_INFO };
        if (vkCreateEvent(vk->device, &eci, NULL, &ev) != VK_SUCCESS || lagfx_vk_cmdbuf_alloc(vk, &cb) != LAGFX_OK) return 78;
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        vkBeginCommandBuffer(cb, &bi);
        vkCmdWaitEvents(cb, 1, &ev, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, NULL, 0, NULL, 0, NULL);
        vkEndCommandBuffer(cb);
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
        if (vkQueueSubmit(vk->graphics_queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) return 79;
    }
    if (mode == 1) lagfx_vk_mark_device_lost(vk);
    VkDevice dev_handle = vk->device;
    if (mode == 4) vk->leak_device = true;
    struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
    if (mode == 2) {
        /* release first, then free: proves the free path with in-flight-then-finished work; the queue drains within the bound */
        vkSetEvent(vk->device, ev);
    }
    const uint32_t leaks0 = lagfx_vk_test_shutdown_leaks();
    lagfx_device_free(dev);
    if (mode == 4 && lagfx_vk_test_shutdown_leaks() != leaks0 + 1u) return 85;   /* shutdown took the leak path (a destroyed device cannot be told from its dead handle) */
    clock_gettime(CLOCK_MONOTONIC, &b);
    long ms = (long)((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000);
    fprintf(stdout, "shutdown mode %d: lagfx_device_free took %ld ms\n", mode, ms);
    if (mode == 4) {   /* a destroyed device would be use-after-free here; the leaked one answers */
        VkEventCreateInfo eci = { .sType = VK_STRUCTURE_TYPE_EVENT_CREATE_INFO }; VkEvent e2 = VK_NULL_HANDLE;
        if (vkDeviceWaitIdle(dev_handle) != VK_SUCCESS || vkCreateEvent(dev_handle, &eci, NULL, &e2) != VK_SUCCESS) return 83;
        vkDestroyEvent(dev_handle, e2, NULL);
    }
    if (mode == 0 && (ms < 250 || ms > 5000)) return 80;   /* must wait about the bound, then give up */
    if (ms > 5000) return 81;
    return 0;
}

static void test_shutdown_paths(void) {
    static const char *name[5] = { "blocked queue (fence never signals): bounded, leaks, no hang", "device marked lost: normal destroy", "blocked then released: normal destroy", "plain free", "leak_device (compile worker left in the driver): device kept alive" };
    for (int mode = 0; mode < 5; mode++) {
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {   /* re-exec instead of running on in the forked image: TSan refuses to start threads after a multi-threaded fork */
            char mv[8]; snprintf(mv, sizeof mv, "%d", mode); setenv("LAGFX_SG_CHILD", mv, 1); alarm(60);
            execl("/proc/self/exe", "sync-guard-unit", (char *)NULL); _exit(82);
        }
        int st = 0; pid_t w = waitpid(pid, &st, 0);
        char m[160];
        if (w == pid && WIFEXITED(st) && WEXITSTATUS(st) == 77) { fprintf(stdout, "SKIP: shutdown mode %d: no ICD\n", mode); continue; }
        snprintf(m, sizeof m, "shutdown: %s (child exit %d, signal %d)", name[mode], WIFEXITED(st) ? WEXITSTATUS(st) : -1, WIFSIGNALED(st) ? WTERMSIG(st) : 0);
        CHECK(w == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0, m);
    }
}
#endif

int main(void) {
#ifdef LAGFX_HAVE_VULKAN
    { const char *cm = getenv("LAGFX_SG_CHILD"); if (cm && *cm) { setvbuf(stdout, NULL, _IONBF, 0); int rc = shutdown_child(atoi(cm)); return rc; } }
#endif
    setvbuf(stdout, NULL, _IONBF, 0);   /* unbuffered: a crash (ledger #24, SIGSEGV under load) shows the last test position */
    fprintf(stdout, "=== sync guard unit ===\n");
#ifdef LAGFX_HAVE_VULKAN
    test_barrier_recipes();   /* pure, no GPU */
    lagfx_device_t *dev = make_device();
    if (!dev || !dev->vk || !dev->vk->initialized) { fprintf(stdout, "SKIP: no loadable Vulkan ICD (GPU-less checks passed above)\n"); return g_fail ? 1 : 0; }
    test_wait_bounded(dev->vk);
    test_retire(dev->vk);
    test_submit_wait(dev->vk);
    test_blit_copy(dev->vk);
    test_wait_idle_bounded(dev->vk);
    if (!getenv("LAGFX_SG_SKIP_SHUTDOWN")) test_shutdown_paths();   /* (skipped to reproduce the original teardown only) */
    fprintf(stdout, "teardown: lagfx_device_free with work left in flight by the tests above\n");
    lagfx_device_free(dev);
#else
    fprintf(stdout, "SKIP: built without Vulkan\n");
#endif
    fprintf(stdout, "=== %s ===\n", g_fail ? "FAILURES" : "ALL GOOD");
    return g_fail ? 1 : 0;
}
