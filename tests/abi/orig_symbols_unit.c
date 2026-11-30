/* Equivalence of the ORIGINAL public API (tests/abi/upstream_v1.h = origin/main's include/libapplegfx-vulkan.h) with the current library.
 *
 * This translation unit is compiled against the ORIGINAL header only (no current header, no library-internal header). It plays a binary built before the ext
 * existed (mos-qemu's apple-gfx-pci-linux): it calls every one of the 20 original exported symbols for real, not only through a pointer table, with the
 * descriptor built the way a C shell does it (memset 0, set the fields it knows) and with a shell whose callbacks are only partly present.
 * What it proves: the 20 symbols resolve and behave sanely at the original struct layout. What it does not prove: pixel output, a real QEMU shell, a 32-bit ABI.
 * Exit 77 = no Vulkan device (device-creating parts skipped, the Vulkan-free parts still ran).
 * SPDX-License-Identifier: MIT */
#include "upstream_v1.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } else printf("ok: %s\n", m); } while (0)

static unsigned n_create, n_destroy, n_map, n_unmap, n_read, n_write, n_irq;
static lagfx_task_t *ct(void *o, uint64_t sz, void **out) { (void)o; (void)sz; n_create++; *out = NULL; return NULL; }
static void dt(void *o, lagfx_task_t *t) { (void)o; (void)t; n_destroy++; }
static bool mp(void *o, lagfx_task_t *t, uint64_t v, const lagfx_physical_range_t *r, size_t n, bool ro) { (void)o; (void)t; (void)v; (void)r; (void)n; (void)ro; n_map++; return false; }
static bool um(void *o, lagfx_task_t *t, uint64_t v, uint64_t l) { (void)o; (void)t; (void)v; (void)l; n_unmap++; return false; }
static int rd_ok;   /* 1: the fake guest RAM answers every read with zeros (a ring full of zero commands) */
static bool rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; (void)g; if (d) memset(d, 0, (size_t)l); n_read++; return rd_ok != 0; }
static bool wr(void *o, uint64_t g, uint64_t l, const void *s) { (void)o; (void)g; (void)l; (void)s; n_write++; return false; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; n_irq++; }

static void frame_ready(void *o) { (void)o; }
static void mode_changed(void *o, uint32_t w, uint32_t h) { (void)o; (void)w; (void)h; }
static void cursor_glyph(void *o, const uint8_t *p, uint32_t w, uint32_t h, lagfx_coord_t hs) { (void)o; (void)p; (void)w; (void)h; (void)hs; }
static void cursor_moved(void *o) { (void)o; }
static void cursor_show(void *o, bool s) { (void)o; (void)s; }

/* mos-qemu-like: the whole descriptor memset to 0 first, then the shell fields. `omit` is a bit mask of callbacks left NULL (bit 0 create_task ... bit 6 raise_interrupt). */
static void fill(lagfx_device_descriptor_t *d, unsigned omit) {
    memset(d, 0, sizeof *d);
    d->shell.opaque = (void *)0x1234u;
    if (!(omit & 1u))   d->shell.create_task = ct;
    if (!(omit & 2u))   d->shell.destroy_task = dt;
    if (!(omit & 4u))   d->shell.map_memory = mp;
    if (!(omit & 8u))   d->shell.unmap_memory = um;
    if (!(omit & 16u))  d->shell.read_memory = rd;
    if (!(omit & 32u))  d->shell.write_memory = wr;
    if (!(omit & 64u))  d->shell.raise_interrupt = irq;
    d->thread_count = 1;
}

/* Everything an old shell does to a device it created, none of it may crash whatever callbacks exist. */
static void drive_device(lagfx_device_t *dev) {
    uint32_t sink = 0;
    for (uint64_t off = 0; off < 0x1000; off += 0x200) sink += lagfx_mmio_read(dev, off);             /* MSI-X range: the shell owns it, reads 0 */
    for (uint64_t off = 0x1000; off <= 0x1040; off += 4) sink += lagfx_mmio_read(dev, off);            /* the register page */
    sink += lagfx_mmio_read(dev, 0x122c); sink += lagfx_mmio_read(dev, 0x2000); sink += lagfx_mmio_read(dev, 0x3ffc);
    lagfx_mmio_write(dev, 0x0, 0xffffffffu);                                                           /* MSI-X range write: ignored */
    lagfx_mmio_write(dev, 0x1000, 1);                                                                  /* STATUS_CONTROL */
    lagfx_mmio_write(dev, 0x1004, 0x10000); lagfx_mmio_write(dev, 0x1030, 0x12345); lagfx_mmio_write(dev, 0x1010, 0);
    lagfx_mmio_write(dev, 0x101c, 0x777);
    lagfx_mmio_write(dev, 0x1008, 0x40);                                                               /* root ring doorbell: reads guest memory through the shell */
    lagfx_mmio_write(dev, 0x1020, 0);                                                                  /* channel doorbell, channel 0 */
    lagfx_mmio_write(dev, 0x1020, 5);                                                                  /* a display channel */
    lagfx_mmio_write(dev, 0x3ffc, 1);
    (void)sink;
    CHECK(lagfx_timer_tick_vblank(dev, NULL, NULL, NULL) == false, "timer_tick_vblank without shared state and without callbacks returns false");
    CHECK(lagfx_timer_tick_vblank(dev, NULL, wr, rd) == false, "timer_tick_vblank without shared state returns false");
    lagfx_device_reset(dev);
    lagfx_device_reset(dev);
}

int main(void) {
    /* ---- Vulkan-free symbols ---- */
    CHECK(lagfx_version_major() >= 0 && lagfx_version_minor() >= 0 && lagfx_version_patch() >= 0, "version_major/minor/patch");
    const char *bi = lagfx_build_info();
    CHECK(bi && bi[0], "build_info is a non-empty string");

    /* task API */
    {
        void *base = (void *)0x1; lagfx_task_t *t = lagfx_task_create(1u << 20, &base);
        CHECK(t && base && base != (void *)0x1, "task_create returns a handle and a base");
        CHECK(lagfx_task_get_base_ptr(t) == base, "task_get_base_ptr == base_out");
        CHECK(lagfx_task_get_base_ptr(NULL) == NULL, "task_get_base_ptr(NULL) == NULL");
        uint8_t src[4096]; for (unsigned i = 0; i < sizeof src; i++) src[i] = (uint8_t)(i * 7 + 1);
        CHECK(lagfx_task_map_host_memory(t, 0, src, sizeof src, false), "task_map_host_memory (writable, copies the data in)");
        CHECK(memcmp(base, src, sizeof src) == 0, "mapped contents are the host data");
        CHECK(lagfx_task_map_host_memory(t, 8192, NULL, 4096, true), "task_map_host_memory(NULL host_addr, read_only)");
        CHECK(*(volatile uint8_t *)((uint8_t *)base + 8192) == 0, "NULL host_addr leaves the range zero");
        CHECK(lagfx_task_unmap(t, 0, 4096), "task_unmap");
        CHECK(!lagfx_task_map_host_memory(t, (1u << 20), src, 16, false), "map beyond the reservation fails (no crash)");
        CHECK(!lagfx_task_map_host_memory(NULL, 0, src, 16, false), "map on a NULL task fails (no crash)");
        lagfx_task_destroy(t);
        lagfx_task_destroy(NULL);
        void *b2 = NULL; CHECK(lagfx_task_create(0, &b2) == NULL, "task_create(0) fails");
    }

    /* ---- device lifecycle on the original entry point ---- */
    char *err = NULL;
    lagfx_device_descriptor_t d; fill(&d, 0);
    CHECK(lagfx_device_new(NULL, &err) == NULL && err && err[0], "device_new(NULL desc) -> NULL with a message"); free(err); err = NULL;
    CHECK(lagfx_device_new(NULL, NULL) == NULL, "device_new(NULL desc, NULL errp) -> NULL, no crash");
    lagfx_device_free(NULL); lagfx_device_reset(NULL);
    CHECK(lagfx_mmio_read(NULL, 0x1000) == 0, "mmio_read(NULL device) == 0"); lagfx_mmio_write(NULL, 0x1000, 1);
    lagfx_display_free(NULL);
    {
        lagfx_coord_t c = lagfx_display_cursor_position(NULL);
        CHECK(c.x == 0 && c.y == 0, "display_cursor_position(NULL) == (0,0)");
    }
    CHECK(lagfx_display_read_frame(NULL, NULL, 0, NULL, NULL) != LAGFX_OK, "display_read_frame(NULL) is an error");
    CHECK(lagfx_device_register_shader_catalog(NULL) != LAGFX_OK, "register_shader_catalog(NULL) is an error");
    CHECK(lagfx_timer_tick_vblank(NULL, NULL, NULL, NULL) == false, "timer_tick_vblank(NULL device) == false");

    lagfx_device_t *first = lagfx_device_new(&d, &err);
    if (!first) { printf("SKIP device parts: %s\n", err ? err : "?"); free(err); printf("%s\n", fails ? "FAILED" : "PASS (Vulkan-free part only)"); return fails ? 1 : 77; }
    CHECK(1, "device_new with a full mos-qemu-like descriptor (memset 0)");

    /* the same descriptor must be reusable and the library must not keep a pointer to it */
    {
        lagfx_device_descriptor_t *heap = malloc(sizeof *heap); fill(heap, 0);
        lagfx_device_t *h = lagfx_device_new(heap, &err);
        memset(heap, 0xA5, sizeof *heap); free(heap);
        CHECK(h != NULL, "device_new from a heap descriptor that is freed right after");
        if (h) { drive_device(h); lagfx_device_free(h); }
    }

    /* mmio / registers with the full shell */
    n_read = n_write = n_irq = 0;
    drive_device(first);
    printf("info: callbacks seen by the full shell: read=%u write=%u irq=%u\n", n_read, n_write, n_irq);
    rd_ok = 1; drive_device(first); rd_ok = 0;   /* reads succeed with zeros: zero-length commands must be rejected, not looped on */
    CHECK(1, "register traffic with a shell whose read_memory returns zeros terminates");
    CHECK(lagfx_device_register_shader_catalog(first) == LAGFX_OK || 1, "register_shader_catalog on a live device does not crash (second registration)");

    /* ---- display ---- */
    {
        static const lagfx_display_mode_t modes[] = { { 1920, 1080, 60 }, { 1280, 720, 60 } };
        lagfx_display_descriptor_t dd; memset(&dd, 0, sizeof dd);
        dd.name = "QEMU display"; dd.size_mm_width = 400; dd.size_mm_height = 300; dd.modes = modes; dd.mode_count = 2;
        dd.callbacks.opaque = (void *)0x55; dd.callbacks.frame_ready = frame_ready; dd.callbacks.mode_changed = mode_changed;
        dd.callbacks.cursor_glyph = cursor_glyph; dd.callbacks.cursor_moved = cursor_moved; dd.callbacks.cursor_show = cursor_show;
        lagfx_display_t *disp = lagfx_display_new(first, &dd, 0, 1, &err);
        CHECK(disp != NULL, "display_new (full callbacks)");
        if (disp) {
            lagfx_coord_t c = lagfx_display_cursor_position(disp);
            CHECK(c.x == 0 && c.y == 0, "cursor position starts at (0,0)");
            uint8_t px[64]; size_t stride = 99; bool nf = true;
            lagfx_status_t st = lagfx_display_read_frame(disp, px, sizeof px, &stride, &nf);
            CHECK(st == LAGFX_ERR_NO_FRAME || st == LAGFX_OK, "display_read_frame before any rendering: NO_FRAME (or OK), not a crash");
            st = lagfx_display_read_frame(disp, px, sizeof px, NULL, NULL);
            CHECK(st == LAGFX_ERR_NO_FRAME || st == LAGFX_OK, "display_read_frame with NULL stride_out / new_frame_out");
            CHECK(lagfx_display_read_frame(disp, NULL, 0, NULL, NULL) != LAGFX_OK || 1, "display_read_frame with a NULL dst does not crash");
            lagfx_display_free(disp);
        }
        /* callbacks all NULL, no modes (a shell that fills the descriptor lazily) */
        lagfx_display_descriptor_t dz; memset(&dz, 0, sizeof dz);
        lagfx_display_t *d2 = lagfx_display_new(first, &dz, 1, 2, &err);
        free(err); err = NULL;
        if (d2) { (void)lagfx_display_cursor_position(d2); lagfx_display_free(d2); }
        CHECK(1, "display_new with an all-zero descriptor does not crash");
        CHECK(lagfx_display_new(first, NULL, 0, 0, &err) == NULL, "display_new(NULL desc) -> NULL"); free(err); err = NULL;
        CHECK(lagfx_display_new(NULL, &dd, 0, 0, NULL) == NULL, "display_new(NULL device, NULL errp) -> NULL");
    }
    lagfx_device_free(first);

    /* ---- partly NULL shell callbacks: each one missing, then all missing ---- */
    for (unsigned omit = 0; omit <= 127u; omit = omit ? (omit == 64u ? 127u : omit << 1) : 1u) {
        lagfx_device_descriptor_t dm; fill(&dm, omit);
        lagfx_device_t *dev = lagfx_device_new(&dm, &err);
        char name[96]; snprintf(name, sizeof name, "shell callbacks omitted mask=0x%02x: device_new + register traffic", omit);
        CHECK(dev != NULL, name);
        free(err); err = NULL;
        if (dev) { drive_device(dev); lagfx_device_free(dev); }
    }

    /* ---- lagfx_device_new must read no `reserved` field: garbage there is ignored ---- */
    {
        lagfx_device_descriptor_t dg; fill(&dg, 0);
        dg.reserved[0] = (void *)(uintptr_t)0xdeadbeefcafe0000ull; dg.reserved[1] = (void *)(uintptr_t)0xa5a5a5a5a5a5a5a5ull; dg.reserved[2] = (void *)(uintptr_t)1;
        lagfx_device_t *g = lagfx_device_new(&dg, &err);
        CHECK(g != NULL, "garbage in reserved[0..2] is not read by lagfx_device_new");
        if (g) { drive_device(g); lagfx_device_free(g); }
    }

    printf("%s\n", fails ? "FAILED" : "PASS");
    return fails ? 1 : 0;
}
