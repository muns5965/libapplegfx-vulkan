/* Heap texture size / alignment (information tags 451 / 469): descriptor decoders at Apple's byte offsets, the formula, and the device answer on lavapipe (memory requirements of a
 * temporary VkImage). SPDX-License-Identifier: MIT */
#include "protocol/heap_tex_size.h"
#include "device.h"
#include "vulkan/instance.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s (line %d)\n", m, __LINE__); g_fail++; } } while (0)
static bool rd(void *o, uint64_t a, uint64_t l, void *d) { (void)o; (void)a; (void)l; (void)d; return false; }
static bool wr(void *o, uint64_t a, uint64_t l, const void *s) { (void)o; (void)a; (void)l; (void)s; return false; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }

static lagfx_heap_tex_desc_t D(uint32_t type, uint32_t fmt, uint32_t w, uint32_t h, uint32_t d, uint32_t mips, uint32_t layers, uint32_t samples, uint32_t usage) {
    lagfx_heap_tex_desc_t x = { type, fmt, w, h, d, mips, samples, layers, usage }; return x;
}

int main(void) {
    /* decoders: every field at its own offset (distinct values so a wrong offset shows) */
    uint8_t v1[24] = {0}; v1[0] = 0xf2; v1[1] = 5; v1[2] = 70; v1[3] = 0; uint32_t a = 111, b = 222, c = 3; memcpy(v1 + 4, &a, 4); memcpy(v1 + 8, &b, 4); memcpy(v1 + 12, &c, 4);
    v1[16] = 7; v1[18] = 4; v1[20] = 9;
    lagfx_heap_tex_desc_t o;
    CHECK(lagfx_heap_tex_decode_v1(v1, 24, &o) && o.type == 2 && o.usage == 5 && o.mtl_format == 70 && o.width == 111 && o.height == 222 && o.depth == 3 && o.mips == 7 && o.samples == 4 && o.layers == 9, "v1 offsets");
    CHECK(!lagfx_heap_tex_decode_v1(v1, 23, &o), "v1 short");
    uint8_t v2[27] = {0}; v2[0] = 0x07; v2[1] = 0x46; v2[2] = 0x01; uint32_t us = 0x1234; memcpy(v2 + 3, &us, 4); memcpy(v2 + 7, &a, 4); memcpy(v2 + 11, &b, 4); memcpy(v2 + 15, &c, 4);
    v2[19] = 6; v2[21] = 2; v2[23] = 8;
    CHECK(lagfx_heap_tex_decode_v2(v2, 27, &o) && o.type == 7 && o.mtl_format == 0x146 && o.usage == 0x1234 && o.width == 111 && o.height == 222 && o.depth == 3 && o.mips == 6 && o.samples == 2 && o.layers == 8, "v2 offsets");
    CHECK(!lagfx_heap_tex_decode_v2(v2, 26, &o), "v2 short");

    /* formula (no device) */
    uint64_t sz, al; bool dev;
    lagfx_heap_tex_desc_t t = D(2, 70, 64, 64, 1, 1, 1, 1, 0);
    lagfx_heap_tex_size_align(&t, NULL, &sz, &al, &dev);
    CHECK(sz == 16384 && al == 4096 && !dev, "64x64 RGBA8 formula");
    t = D(2, 70, 1920, 1080, 1, 1, 1, 1, 0);
    lagfx_heap_tex_size_align(&t, NULL, &sz, &al, &dev);
    CHECK(sz >= 1920ull * 1080 * 4 && sz % 4096 == 0 && sz < 1920ull * 1080 * 4 + 4096, "1920x1080 is not a page");
    t = D(2, 70, 1024, 1024, 1, 0, 1, 1, 0);   /* mips 0 counts as 1 */
    uint64_t s0; lagfx_heap_tex_size_align(&t, NULL, &s0, &al, NULL);
    t.mips = 11; uint64_t s11; lagfx_heap_tex_size_align(&t, NULL, &s11, &al, NULL);
    CHECK(s0 == 4ull << 20 && s11 > s0 && s11 < s0 * 4 / 3 + 8192 && s11 > s0 * 4 / 3 - 4096 * 4, "mip chain ~4/3");
    t.mips = 99; uint64_t s99; lagfx_heap_tex_size_align(&t, NULL, &s99, &al, NULL);
    CHECK(s99 == s11, "mips clamp to the full chain");
    t = D(3, 70, 64, 64, 1, 1, 5, 1, 0); uint64_t sa; lagfx_heap_tex_size_align(&t, NULL, &sa, &al, NULL);
    CHECK(sa == 5 * 16384ull, "array layers multiply");
    t = D(5, 70, 64, 64, 1, 1, 1, 1, 0); uint64_t sc; lagfx_heap_tex_size_align(&t, NULL, &sc, &al, NULL);
    CHECK(sc == 6 * 16384ull, "cube = 6 faces");
    t = D(7, 70, 16, 16, 16, 1, 1, 1, 0); uint64_t s3; lagfx_heap_tex_size_align(&t, NULL, &s3, &al, NULL);
    CHECK(s3 == 16ull * 16 * 16 * 4, "3D uses depth");
    t = D(4, 70, 64, 64, 1, 1, 1, 4, 0); uint64_t sm; lagfx_heap_tex_size_align(&t, NULL, &sm, &al, NULL);
    CHECK(sm == 4 * 16384ull, "samples multiply (2DMS)");
    t = D(2, 0xffff, 64, 64, 1, 1, 1, 1, 0); lagfx_heap_tex_size_align(&t, NULL, &sz, &al, &dev);
    CHECK(sz == 4096 && al == 4096, "unknown format: one page, never 0");
    t = D(2, 70, 0, 0, 0, 0, 0, 0, 0); lagfx_heap_tex_size_align(&t, NULL, &sz, &al, &dev);
    CHECK(sz == 4096 && al == 4096, "zero extents count as 1");
    lagfx_heap_tex_size_align(NULL, NULL, &sz, &al, &dev);
    CHECK(sz == 4096 && al == 4096, "NULL description");

    /* device (lavapipe): the memory requirements of a real image */
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 1;
    lagfx_device_ext_t dext = LAGFX_DEVICE_EXT_INIT; dext.protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE; dext.ring_page_shift = 14;
    char *err = NULL;
    lagfx_device_t *dv = lagfx_device_new_v2(&dd, &dext, &err);
    if (!dv || !dv->vk || !dv->vk->initialized) { printf("SKIP device part: no Vulkan device (%s)\n", err ? err : "?"); printf("heap-tex-size-unit: %s\n", g_fail ? "FAILED" : "OK"); return g_fail ? 1 : 0; }
    t = D(2, 70, 1920, 1080, 1, 1, 1, 1, 0);
    lagfx_heap_tex_size_align(&t, dv->vk, &sz, &al, &dev);
    CHECK(dev, "device answered");
    CHECK(sz >= 1920ull * 1080 * 4 && al >= 4096 && sz % al == 0, "1920x1080 device size covers the pixels, size multiple of align");
    t = D(2, 70, 4, 4, 1, 1, 1, 1, 0); lagfx_heap_tex_size_align(&t, dv->vk, &sz, &al, &dev);
    CHECK(dev && sz >= 64 && sz % al == 0, "tiny texture");
    uint64_t sd0, sd1;
    t = D(2, 70, 512, 512, 1, 1, 1, 1, 0); lagfx_heap_tex_size_align(&t, dv->vk, &sd0, &al, NULL);
    t.mips = 10; lagfx_heap_tex_size_align(&t, dv->vk, &sd1, &al, NULL);
    CHECK(sd1 > sd0, "device: a mip chain is bigger than one level");
    t = D(3, 70, 64, 64, 1, 1, 8, 1, 0); uint64_t sl; lagfx_heap_tex_size_align(&t, dv->vk, &sl, &al, &dev);
    t.layers = 1; lagfx_heap_tex_size_align(&t, dv->vk, &sd0, &al, NULL);
    CHECK(dev && sl >= 8 * 64 * 64 * 4 && sl > sd0, "device: layers");
    t = D(2, 0xffff, 64, 64, 1, 1, 1, 1, 0); lagfx_heap_tex_size_align(&t, dv->vk, &sz, &al, &dev);
    CHECK(!dev && sz == 4096, "device present but unknown format: the formula");
    t = D(2, 70, 1u << 20, 1u << 20, 1, 1, 1, 1, 0); lagfx_heap_tex_size_align(&t, dv->vk, &sz, &al, &dev);
    CHECK(sz > 0 && al >= 4096 && sz % al == 0, "an image the device refuses falls back, still non-zero");
    lagfx_device_free(dv);
    printf("heap-tex-size-unit: %s\n", g_fail ? "FAILED" : "OK");
    return g_fail ? 1 : 0;
}
