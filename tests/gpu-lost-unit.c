/*
 * Public "GPU lost" query: lagfx_device_gpu_lost()
 * tests/gpu-lost-unit.c
 *
 *   NULL -> 0; a fresh device -> 0; after the sticky latch (lagfx_vk_mark_device_lost, what VK_ERROR_DEVICE_LOST / a never-signalling fence set) -> 1 and it stays 1;
 *   a second thread polling the query while the latch is set sees 0 then 1, never anything else.
 * Host only (lavapipe or any ICD; SKIP without one). SPDX-License-Identifier: MIT
 */
#include "libapplegfx-vulkan.h"
#include "device.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fail;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL: %s\n", m); g_fail++; } else printf("PASS: %s\n", m); } while (0)

static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static bool cb_read(void *a, uint64_t g, uint64_t l, void *d) { (void)a; (void)g; (void)l; (void)d; return true; }
static void cb_irq(void *a, uint32_t v) { (void)a; (void)v; }

#ifdef LAGFX_HAVE_VULKAN
static lagfx_device_t *g_dev;
static atomic_int g_stop, g_bad, g_seen1;
static void *poller(void *a) {
    (void)a;
    int last = 0;
    while (!atomic_load(&g_stop)) {
        int v = lagfx_device_gpu_lost(g_dev);
        if ((v != 0 && v != 1) || v < last) atomic_store(&g_bad, 1);   /* only 0 or 1, and never back to 0 */
        if (v == 1) atomic_store(&g_seen1, 1);
        last = v;
    }
    return NULL;
}
#endif

int main(void) {
    CHECK(lagfx_device_gpu_lost(NULL) == 0, "NULL device -> 0");
    lagfx_device_descriptor_t d; memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xcafeu; d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map;
    d.shell.unmap_memory = cb_unmap; d.shell.read_memory = cb_read; d.shell.raise_interrupt = cb_irq; d.thread_count = 2;
    char *err = NULL; lagfx_device_t *dev = lagfx_device_new(&d, &err); free(err);
    if (!dev) { fprintf(stderr, "FAIL: no device\n"); return 1; }
    CHECK(lagfx_device_gpu_lost(dev) == 0, "fresh device -> 0");
#ifdef LAGFX_HAVE_VULKAN
    if (!(dev->vk && dev->vk->initialized)) { puts("SKIP: no Vulkan device (the query answered 0 for NULL and for a device without Vulkan)"); lagfx_device_free(dev); return g_fail ? 1 : 77; }
    g_dev = dev;
    pthread_t th; pthread_create(&th, NULL, poller, NULL);
    usleep(20000);
    CHECK(lagfx_device_gpu_lost(dev) == 0 && !atomic_load(&g_seen1), "still 0 before the latch (second thread agrees)");
    lagfx_vk_mark_device_lost(dev->vk);
    CHECK(lagfx_device_gpu_lost(dev) == 1, "after lagfx_vk_mark_device_lost -> 1");
    usleep(20000);
    CHECK(lagfx_device_gpu_lost(dev) == 1, "sticky: still 1");
    atomic_store(&g_stop, 1); pthread_join(th, NULL);
    CHECK(atomic_load(&g_seen1) && !atomic_load(&g_bad), "a polling thread saw 0 then 1, never another value and never back to 0");
    __atomic_store_n(&dev->vk->device_lost, false, __ATOMIC_RELEASE);   /* test teardown only: free the device through the normal path */
    lagfx_device_free(dev);
#else
    lagfx_device_free(dev);
    puts("SKIP: built without Vulkan (the query answers 0)");
    return g_fail ? 1 : 77;
#endif
    if (g_fail) { fprintf(stderr, "gpu-lost-unit: %d FAILED\n", g_fail); return 1; }
    puts("gpu-lost-unit: all passed");
    return 0;
}
