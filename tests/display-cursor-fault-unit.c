/*
 * display.c frame preservation under injected GPU faults (host test, lavapipe or any ICD; SKIP without one)
 * tests/display-cursor-fault-unit.c
 *
 * The cursor mock (android-cursor-mock.c) covers src/vulkan/cursor.c only. This test drives the real lagfx_display_submit_clear_color and lagfx_display_overlay_cursor
 * with a visible cursor and injected submit results, and checks what the frame path does with them:
 *   1. baseline: clear + cursor submits, the render target is in COLOR_ATTACHMENT_OPTIMAL afterwards
 *   2. an injected submit failure (not device lost): an error is returned, the render target's tracked layout is the one it had BEFORE (nothing was submitted),
 *      the cursor latch is not set, and the next call after the injection is removed succeeds (the base frame path recovers)
 *   3. an injected submit DEVICE_LOST: an error, the cursor latch is set, later calls refuse without recording
 *   4. the same two for lagfx_display_overlay_cursor
 * Nothing here proves Adreno / Turnip behaviour, only how the library reacts to the VkResults a driver can return.
 * SPDX-License-Identifier: MIT
 */
#include "libapplegfx-vulkan.h"
#include "device.h"
#include "display.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *__lsan_default_options(void) { return "exitcode=0"; }
const char *__asan_default_options(void) { return "detect_leaks=0"; }

static int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL: %s\n", m); g_fail++; } else fprintf(stdout, "PASS: %s\n", m); } while (0)

static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static bool cb_read(void *a, uint64_t g, uint64_t l, void *d) { (void)a; (void)g; (void)l; (void)d; return true; }
static void cb_irq(void *a, uint32_t v) { (void)a; (void)v; }
static void cb_frame(void *o) { (void)o; }
static void cb_mode(void *o, uint32_t w, uint32_t h) { (void)o; (void)w; (void)h; }
static void cb_glyph(void *o, const uint8_t *p, uint32_t w, uint32_t h, lagfx_coord_t hs) { (void)o; (void)p; (void)w; (void)h; (void)hs; }
static void cb_moved(void *o) { (void)o; }
static void cb_show(void *o, bool s) { (void)o; (void)s; }

#ifdef LAGFX_HAVE_VULKAN
#define NOINJ 0x7fffffff
static void reset_inj(struct lagfx_vk_state *vk) {
    lagfx_vk_test_inject_fence_result(NOINJ); lagfx_vk_test_inject_submit_result(NOINJ);
    __atomic_store_n(&vk->device_lost, false, __ATOMIC_RELEASE);
    vk->cursor_sync_failed = false;
}
#endif

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    printf("SKIP: built without Vulkan\n"); return 77;
#else
    lagfx_device_descriptor_t d; memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xcafeu; d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map;
    d.shell.unmap_memory = cb_unmap; d.shell.read_memory = cb_read; d.shell.raise_interrupt = cb_irq; d.thread_count = 2;
    char *err = NULL; lagfx_device_t *dev = lagfx_device_new(&d, &err); free(err);
    if (!dev || !dev->vk || !dev->vk->initialized) { printf("SKIP: no Vulkan device\n"); return 77; }

    lagfx_display_mode_t modes[] = { { 64, 64, 60 } };
    lagfx_display_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.name = "cursor-fault"; dd.size_mm_width = 100; dd.size_mm_height = 100; dd.modes = modes; dd.mode_count = 1;
    dd.callbacks.opaque = (void *)0x1; dd.callbacks.frame_ready = cb_frame; dd.callbacks.mode_changed = cb_mode; dd.callbacks.cursor_glyph = cb_glyph;
    dd.callbacks.cursor_moved = cb_moved; dd.callbacks.cursor_show = cb_show;
    char *derr = NULL; lagfx_display_t *disp = lagfx_display_new(dev, &dd, 0, 1, &derr); free(derr);
    if (!disp || !disp->rt_ready) { printf("SKIP: no display render target\n"); return 77; }
    struct lagfx_vk_state *vk = dev->vk;

    /* a visible 4x4 cursor with a captured glyph */
    dev->cursor_show.valid = true; dev->cursor_show.visible = 1; dev->cursor_show.x = 8; dev->cursor_show.y = 8;
    dev->cursor_glyph.valid = true; dev->cursor_glyph.width = 4; dev->cursor_glyph.height = 4; dev->cursor_glyph.bytes_per_row = 16;
    dev->cursor_glyph.captured_len = 64; memset(dev->cursor_glyph.bytes, 0xff, 64);

    const float rgba[4] = { 0.f, 0.f, 0.f, 1.f };
    reset_inj(vk);

    /* 1. baseline */
    lagfx_status_t st = lagfx_display_submit_clear_color(disp, rgba, 0, 0);
    CHECK(st == LAGFX_OK, "baseline: clear + cursor frame submits");
    CHECK(disp->rt.layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, "baseline: render target is in COLOR_ATTACHMENT_OPTIMAL");

    /* 2. submit failure (not device lost) on the clear path */
    disp->rt.layout = VK_IMAGE_LAYOUT_UNDEFINED;   /* a layout that differs from the success layout, so 'unchanged' is visible */
    lagfx_vk_test_inject_submit_result(VK_ERROR_OUT_OF_HOST_MEMORY);
    st = lagfx_display_submit_clear_color(disp, rgba, 0, 0);
    CHECK(st != LAGFX_OK, "clear: injected submit failure is returned");
    CHECK(disp->rt.layout == VK_IMAGE_LAYOUT_UNDEFINED, "clear: nothing submitted -> the tracked layout is the one before");
    CHECK(!vk->cursor_sync_failed, "clear: a plain submit failure does not latch the cursor");
    lagfx_vk_test_inject_submit_result(NOINJ);
    st = lagfx_display_submit_clear_color(disp, rgba, 0, 0);
    CHECK(st == LAGFX_OK && disp->rt.layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, "clear: the next frame after the fault succeeds and commits the layout");

    /* 3. submit DEVICE_LOST on the clear path */
    disp->rt.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    lagfx_vk_test_inject_submit_result(VK_ERROR_DEVICE_LOST);
    st = lagfx_display_submit_clear_color(disp, rgba, 0, 0);
    CHECK(st != LAGFX_OK, "clear: injected DEVICE_LOST is returned");
    CHECK(vk->cursor_sync_failed && lagfx_vk_device_lost(vk), "clear: DEVICE_LOST latches the cursor and the device");
    CHECK(disp->rt.layout == VK_IMAGE_LAYOUT_UNDEFINED, "clear: DEVICE_LOST keeps the tracked layout");
    lagfx_vk_test_inject_submit_result(NOINJ);
    st = lagfx_display_submit_clear_color(disp, rgba, 0, 0);
    CHECK(st != LAGFX_OK, "clear: a latched device refuses later frames");
    reset_inj(vk);

    /* 4. overlay path */
    disp->rt.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    st = lagfx_display_overlay_cursor(disp);
    CHECK(st == LAGFX_OK, "overlay: baseline cursor overlay submits");
    disp->rt.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    lagfx_vk_test_inject_submit_result(VK_ERROR_OUT_OF_HOST_MEMORY);
    st = lagfx_display_overlay_cursor(disp);
    CHECK(st != LAGFX_OK && disp->rt.layout == VK_IMAGE_LAYOUT_UNDEFINED && !vk->cursor_sync_failed, "overlay: a submit failure keeps the tracked layout and does not latch");
    lagfx_vk_test_inject_submit_result(VK_ERROR_DEVICE_LOST);
    st = lagfx_display_overlay_cursor(disp);
    CHECK(st != LAGFX_OK && vk->cursor_sync_failed, "overlay: DEVICE_LOST latches");
    reset_inj(vk);

    lagfx_display_free(disp); lagfx_device_free(dev);
    printf("display-cursor-fault-unit: %d failure(s)\n", g_fail);
    return g_fail ? 1 : 0;
#endif
}
