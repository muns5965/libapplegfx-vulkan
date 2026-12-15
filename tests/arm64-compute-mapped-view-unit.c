/* ARM64 compute storage write into a MAPPED (type 11) display surface whose Metal DESCRIPTION is smaller than the surface (docs/y700-0813-mapped-view-and-adreno13.md).
 * Y700 log: five ShaderWrite mappings, mtl_format 123 (RGBA32Uint, INFER) 960x2160 over a 3840x2160 BGRA surface (16-byte texel = 4 BGRA pixels). This library's image is always the
 * SURFACE's size and format, so a uint4 store at texel (x, y) cannot land where the guest means it, and the whole image would be written back to the guest surface.
 * Case A (control): description 80 (BGRA8), 8x8 = the surface: the dispatch runs, guest bytes equal an independent model (clamp(0.5 * texv) -> unorm8, +-1).
 * Case B: description 123, 2x8 (= 8 pixels / 4 per texel) over the same 8x8 surface: the dispatch is refused (skip_tex, skip_mapped_view), the guest surface keeps its sentinel bytes.
 * Kernel: tests/fixtures/cmp_tex_scale.air.bc (HAND-WRITTEN AIR, not Apple output). lavapipe. No Metal oracle: B asserts that nothing is written, not what Metal would write.
 * SPDX-License-Identifier: MIT */
#include "dispatchers/channel_compute_dispatcher.h"
#include "dispatchers/ring_common.h"
#include "protocol/state.h"
#include "protocol/arm64_exec_decode.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/arm64_objects.h"
#include "protocol/arm64_pipeline.h"
#include "protocol/arm64_compute.h"
#include "protocol/arm64_completion.h"
#include "protocol/diag.h"
#include "protocol/arm64_resources.h"
#include "air2spv/translate.h"
#include "air/bitcode_reader.h"
#include "device.h"
#include "common/le.h"
#include "libapplegfx-vulkan.h"
#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/instance.h"
#include <vulkan/vulkan.h>
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM_SIZE   (2u << 20)
#define SHARED_PFN 1u
#define TABLE_PFN  2u
#define RING_PFN0  4u
#define ROOT_PFN   16u
#define TOP_PFN    17u
#define LEAF_PFN   18u
#define DATA_PFN0  32u
#define NVPN       24u

static void pfree(lagfx_protocol_t *p) { lagfx_arm64_cq_shutdown(p, 1000); free(p); }
static uint8_t *g_mem;
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static void put32(uint64_t gpa, uint32_t v) { memcpy(g_mem + gpa, &v, 4); }
static uint32_t g_wp;
static lagfx_device_t *g_dev;

/* the fake shell's one surface: mapping 7, BGRA 8x8, row 32, one guest page; the descriptor layout is surface_writeback.c's (+0 page list, +4 fourcc, +0x18 alloc, +0x20 w, +0x28 h, +0x30 row, +0x60 first) */
#define SURF_ID 7u
#define SURF_LIST_PFN 60u
#define SURF_PG_PFN 61u
#define SURF_BGRA 0x42475241u
static bool get_desc(void *o, uint32_t id, uint8_t *out, size_t cap, size_t *len) {
    (void)o;
    if (id != SURF_ID || cap < 0x70) return false;
    uint8_t d[0x70]; memset(d, 0, sizeof d);
    uint32_t l = ((SURF_LIST_PFN << 14) >> 12) | 1u, fcc = SURF_BGRA, first = 0; uint64_t alloc = 8 * 32, w = 8, h = 8, row = 32;
    memcpy(d, &l, 4); memcpy(d + 4, &fcc, 4); memcpy(d + 0x18, &alloc, 8); memcpy(d + 0x20, &w, 8); memcpy(d + 0x28, &h, 8); memcpy(d + 0x30, &row, 8); memcpy(d + 0x60, &first, 4);
    memcpy(out, d, sizeof d); *len = sizeof d;
    return true;
}
static lagfx_device_t *make_device(void) {
    lagfx_device_descriptor_t d;
    memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xfeedu;
    d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map; d.shell.unmap_memory = cb_unmap;
    d.shell.read_memory = rd; d.shell.write_memory = wr; d.shell.raise_interrupt = irq;
    d.thread_count = 2;
    char *err = NULL;
    static lagfx_device_ext_t ext = LAGFX_DEVICE_EXT_INIT; ext.get_surface_desc = get_desc;
    return lagfx_device_new_v2(&d, &ext, &err);
}
static void submit(lagfx_protocol_t *p, uint16_t op, uint16_t arg8, const uint32_t *words, uint32_t nwords) {
    uint32_t len = 12u + nwords * 4u;
    uint64_t ring = (uint64_t)RING_PFN0 << 14;
    uint8_t cmd[2048]; memset(cmd, 0, sizeof cmd);
    memcpy(cmd, &op, 2); memcpy(cmd + 2, &arg8, 2); memcpy(cmd + 4, &len, 4);
    uint32_t stamp = g_wp + 1u; memcpy(cmd + 8, &stamp, 4);
    if (nwords) memcpy(cmd + 12, words, nwords * 4u);
    memcpy(g_mem + ring + (g_wp % 0x10000u), cmd, len);
    g_wp += len;
    put32(((uint64_t)SHARED_PFN << 14) + LAGFX_RING_FIFO_DESC_BASE_OFFSET + 0x00, g_wp);
    p->current_chan_id = 1;
    channel_compute_dispatcher_drain(p, 1);
}
static lagfx_protocol_t *mk(uint32_t mode) {
    memset(g_mem, 0, MEM_SIZE); g_wp = 0;
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = g_dev;
    p->ring_page_shift = 14; p->protocol_mode = mode;
    p->ring_shared_page_pfn = SHARED_PFN;
    uint64_t d = ((uint64_t)SHARED_PFN << 14) + LAGFX_RING_FIFO_DESC_BASE_OFFSET;
    put32(d + 0x0c, 1); put32(d + 0x10, TABLE_PFN);
    for (uint32_t i = 0; i < 4; i++) put32(((uint64_t)TABLE_PFN << 14) + 4u * i, RING_PFN0 + i);
    put32((uint64_t)ROOT_PFN << 14, TOP_PFN); put32(((uint64_t)ROOT_PFN << 14) + 4, 2);
    put32((uint64_t)TOP_PFN << 14, LEAF_PFN);
    for (uint32_t v = 0; v < NVPN; v++) put32(((uint64_t)LEAF_PFN << 14) + 4u * v, DATA_PFN0 + v);
    return p;
}
static void va_write(uint64_t va, const void *src, uint32_t n) {
    const uint8_t *s = src;
    while (n) {
        uint32_t vpn = (uint32_t)(va >> 14), in = (uint32_t)(va & 0x3fff), c = 0x4000 - in < n ? 0x4000 - in : n;
        assert(vpn < NVPN);
        memcpy(g_mem + ((uint64_t)(DATA_PFN0 + vpn) << 14) + in, s, c);
        va += c; s += c; n -= c;
    }
}
static lagfx_task_entry_t *def_task(lagfx_protocol_t *p, uint32_t task) {
    lagfx_task_entry_t *t = lagfx_protocol_alloc_task_slot(p);
    assert(t);
    t->id = task; t->live = true; t->root_page_pfn = ROOT_PFN;
    t->lists_set = true; t->objects_addr = 0x100; t->objects_len = 0;
    return t;
}

#ifndef LAGFX_TEST_FIXTURE_DIR
#define LAGFX_TEST_FIXTURE_DIR "tests/fixtures"
#endif
#define VA_PAY 0x4000u
#define VA_CMD 0x8000u
#define VPN_LIB 6u
#define VPN_SRC 8u
#define VPN_DST 9u
#define VPN_SCALE 10u
#define REF_SRC 1u
#define REF_DST 2u
#define REF_SCALE 3u
#define REF_FN 5u
#define REF_PIPE 6u
#define IMG 8u            /* 8 x 8 images, 2 x 2 groups of 4 x 4 */

static void entry(uint32_t ref, uint32_t type, uint32_t size, uint64_t addr) {
    uint32_t e[3] = { type | size << 8, (uint32_t)addr, (uint32_t)(addr >> 32) };
    va_write(0x100u + ref * 12u, e, 12);
}
static void put_buffer_object(uint32_t ref, uint32_t pay_off, uint64_t len, uint32_t vpage) {
    uint8_t h[16] = {0};
    memcpy(h, &len, 8); memcpy(h + 8, &vpage, 4);
    va_write(VA_PAY + pay_off, h, 16);
    entry(ref, LAGFX_A64_OBJ_BUFFER, 16, VA_PAY + pay_off);
}
/* a 2D texture object (same wire layout as the other ARM64 tests); pixel format = MTLPixelFormat, bytes per pixel bpp, guest pages at vpage */
static void put_texture(uint32_t ref, uint32_t pay_off, uint32_t w, uint32_t h, uint32_t mtl_fmt, uint32_t bpp, uint32_t vpage) {
    uint8_t t[200]; memset(t, 0, sizeof t);
    uint64_t tlen = (uint64_t)w * h * bpp; memcpy(t, &tlen, 8);
    memcpy(t + 8, &vpage, 4);
    t[12] = 1;
    { uint8_t *mp = t + 12 + 0x18; uint64_t row = (uint64_t)w * bpp; uint32_t md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &w, 4); memcpy(mp + 0x1c, &h, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec = 12 + 0x18 + 36, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 2; d[2] = (uint8_t)mtl_fmt;
    uint32_t one = 1;
    memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &one, 4);
    d[16] = 1; d[18] = 1;
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + pay_off, t, tsize);
    entry(ref, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + pay_off);
}
/* type 11 payload {u64 mapping, u32 tag 0x39, u32 size 0x38, u32 ref, v2 description (type +0, format u16 +1, usage u32 +3, width u32 +7, height u32 +11)} */
static void put_mapped(uint32_t ref, uint32_t pay_off, uint64_t mapping, uint32_t fmt, uint32_t usage, uint32_t dw, uint32_t dh) {
    uint8_t h[20 + 0x38]; memset(h, 0, sizeof h);
    uint32_t tag = 0x39, sz = 0x38; memcpy(h, &mapping, 8); memcpy(h + 8, &tag, 4); memcpy(h + 12, &sz, 4); memcpy(h + 16, &ref, 4);
    uint8_t *d = h + 20;
    d[0] = 2; d[1] = (uint8_t)fmt; d[2] = (uint8_t)(fmt >> 8);
    memcpy(d + 3, &usage, 4); memcpy(d + 7, &dw, 4); memcpy(d + 11, &dh, 4);
    va_write(VA_PAY + pay_off, h, sizeof h);
    entry(ref, 11, sizeof h, VA_PAY + pay_off);
}
static uint8_t *slurp(const char *name, size_t *n) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", LAGFX_TEST_FIXTURE_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n);
    if (!b || fread(b, 1, *n, f) != *n) { fclose(f); free(b); return NULL; }
    fclose(f);
    return b;
}
/* a one-function MTLB around real AIR bitcode (TYPE byte: 0 vertex, 1 fragment, 2 kernel) */
static uint8_t *synth_mtlb(const uint8_t *bc, size_t bclen, const char *name, uint8_t stage, size_t *out) {
    size_t cap = 0x200 + bclen + 16;
    uint8_t *b = calloc(1, cap);
    memcpy(b, "MTLB", 4);
    uint64_t fet = 0x60, base = 0x200;
    memcpy(b + 0x18, &fet, 8); memcpy(b + 0x48, &base, 8);
    memcpy(b + base, bc, bclen);
    size_t p = fet;
    uint32_t one = 1; memcpy(b + p, &one, 4); p += 4;
    size_t es = p; p += 4;
    uint16_t l;
    size_t nl = strlen(name) + 1;
    memcpy(b + p, "NAME", 4); l = (uint16_t)nl; memcpy(b + p + 4, &l, 2); memcpy(b + p + 6, name, nl); p += 6 + nl;
    memcpy(b + p, "TYPE", 4); l = 1; memcpy(b + p + 4, &l, 2); b[p + 6] = stage; p += 7;
    uint64_t z = 0;
    memcpy(b + p, "OFFT", 4); l = 24; memcpy(b + p + 4, &l, 2); memcpy(b + p + 6, &z, 8); memcpy(b + p + 14, &z, 8); memcpy(b + p + 22, &z, 8); p += 30;
    uint64_t sz = bclen;
    memcpy(b + p, "MDSZ", 4); l = 8; memcpy(b + p + 4, &l, 2); memcpy(b + p + 6, &sz, 8); p += 14;
    memcpy(b + p, "ENDT", 4); p += 4;
    uint32_t esz = (uint32_t)(p - es); memcpy(b + es, &esz, 4);
    *out = cap;
    return b;
}
static void put_function(uint32_t ref, uint32_t pay_off, uint32_t vpn, const uint8_t *lib, size_t len) {
    va_write((uint64_t)vpn << 14, lib, (uint32_t)len);
    uint8_t h[20] = {0};
    uint64_t va = (uint64_t)vpn << 14; uint32_t l = (uint32_t)len, tag = 1, sz = 20;
    memcpy(h, &va, 8); memcpy(h + 8, &l, 4); memcpy(h + 12, &tag, 4); memcpy(h + 16, &sz, 4);
    va_write(VA_PAY + pay_off, h, 20);
    entry(ref, LAGFX_A64_OBJ_FUNCTION, 20, VA_PAY + pay_off);
}
/* a serialized TILE pipeline: {0x33, size, ref, length, tokens}; the kernel is named by a `01 04 <function ref>` token (as in the device dump) */
static void put_tile_pipeline(uint32_t ref, uint32_t pay_off, uint32_t fn) {
    uint8_t b[64]; memset(b, 0, sizeof b);
    uint32_t o = 16;
    b[o++] = 0x03; b[o++] = 0x00; b[o++] = 0x04; uint32_t v = 0x13; memcpy(b + o, &v, 4); o += 4;   /* two properties the dump carries (meaning unknown, ignored) */
    b[o++] = 0x03; b[o++] = 0x04; v = 0x40; memcpy(b + o, &v, 4); o += 4;
    b[o++] = 0x01; b[o++] = 0x04; memcpy(b + o, &fn, 4); o += 4;
    uint32_t tag = 0x33, len = o - 16;
    memcpy(b, &tag, 4); memcpy(b + 4, &o, 4); memcpy(b + 8, &ref, 4); memcpy(b + 12, &len, 4);
    va_write(VA_PAY + pay_off, b, o);
    entry(ref, LAGFX_A64_OBJ_SERIALIZED, o, VA_PAY + pay_off);
}


static uint16_t f2h(float f) {
    union { float f; uint32_t u; } v = { f };
    uint32_t s = (v.u >> 16) & 0x8000u; int e = (int)((v.u >> 23) & 0xff) - 127 + 15; uint32_t m = v.u & 0x7fffffu;
    if (f == 0.0f) return (uint16_t)s;
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}
static float texv(uint32_t x, uint32_t y, int ch) {   /* small integers: exact in half, exact after * 0.5 */
    switch (ch) { case 0: return (float)((x * 3 + y * 5) % 16); case 1: return (float)((x + y * 7) % 16); case 2: return (float)((x * y) % 16); default: return (float)((x + y) % 16); }
}

static uint8_t g_seg[1024]; static uint32_t g_segn;
static void w32(uint8_t *b, uint32_t v) { memcpy(b, &v, 4); }
static void w64(uint8_t *b, uint64_t v) { memcpy(b, &v, 8); }
static void rec(uint32_t tag, const void *pay, uint32_t n) { w32(g_seg + g_segn, tag); w32(g_seg + g_segn + 4, 8 + n); if (n) memcpy(g_seg + g_segn + 8, pay, n); g_segn += 8 + n; }
static void exec_compute(lagfx_protocol_t *p, uint32_t task, uint32_t len) {
    uint32_t w[3 + 3 * 2 + 4], n = 0;
    w[n++] = task; w[n++] = 3; w[n++] = 1;
    w[n++] = REF_SRC; w[n++] = 1; w[n++] = REF_DST; w[n++] = 2 | 4; w[n++] = REF_SCALE; w[n++] = 1;   /* the written texture goes back to the guest (flag 4) */
    uint64_t off = VA_CMD, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}

typedef struct { uint32_t dfmt, dusage, dw, dh; bool expect_run; const char *name; } run_t;
static float texv_model(uint32_t x, uint32_t y, int ch) { return texv(x, y, ch); }
static int run_case(const run_t *rc, const uint8_t *bc, size_t bn) {
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    size_t ln = 0; uint8_t *lib = synth_mtlb(bc, bn, "cmp_tex_scale", 2, &ln);
    assert(lib && ln < 0x4000u);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_texture(REF_SRC, 0x000, IMG, IMG, 115, 8, VPN_SRC);
    put_mapped(REF_DST, 0x100, SURF_ID, rc->dfmt, rc->dusage, rc->dw, rc->dh);   /* the written texture is a view of the display surface */
    put_buffer_object(REF_SCALE, 0x200, 0x4000, VPN_SCALE);
    /* the surface: one page, listed at SURF_LIST_PFN; sentinel 0x77 everywhere */
    ((uint32_t *)(g_mem + ((uint64_t)SURF_LIST_PFN << 14)))[0] = (SURF_PG_PFN << 2) | 1u;
    memset(g_mem + ((uint64_t)SURF_PG_PFN << 14), 0x77, 0x4000);
    uint16_t src[IMG * IMG * 4]; for (uint32_t y = 0; y < IMG; y++) for (uint32_t x = 0; x < IMG; x++) for (int c = 0; c < 4; c++) src[(y * IMG + x) * 4 + c] = f2h(texv(x, y, c));
    va_write((uint64_t)VPN_SRC << 14, src, sizeof src);
    float scale = 0.5f; va_write((uint64_t)VPN_SCALE << 14, &scale, 4);
    g_segn = 8;
    { uint32_t ref = REF_PIPE; rec(208, &ref, 4); }
    { uint8_t r[20]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SCALE); w64(r + 12, 0); rec(203, r, 20); }
    { uint8_t r[16]; w32(r, 0); w32(r + 4, 2); w32(r + 8, REF_SRC); w32(r + 12, REF_DST); rec(206, r, 16); }
    { uint8_t r[48] = {0}; w64(r, IMG / 4); w64(r + 8, IMG / 4); w64(r + 16, 1); w64(r + 24, 4); w64(r + 32, 4); w64(r + 40, 1); rec(200, r, 48); }
    { uint32_t info = 1; w32(g_seg, g_segn); w32(g_seg + 4, info); va_write(VA_CMD, g_seg, g_segn); }
    exec_compute(p, 1, g_segn);
    const uint8_t *out = g_mem + ((uint64_t)SURF_PG_PFN << 14);
    unsigned bad = 0;
    for (uint32_t y = 0; y < IMG; y++) for (uint32_t x = 0; x < IMG; x++) for (int c = 0; c < 4; c++) {
        /* guest bytes of a BGRA pixel: B G R A = channels 2 1 0 3 of the kernel's float4 */
        static const int src_ch[4] = { 2, 1, 0, 3 };
        uint8_t got = out[y * 32 + x * 4 + c];
        if (rc->expect_run) {
            float v = 0.5f * texv_model(x, y, src_ch[c]); v = v < 0.f ? 0.f : v > 1.f ? 1.f : v;
            int want = (int)(v * 255.0f + 0.5f);
            if (got + 1 < want || got > want + 1) { if (bad++ < 4) printf("  %s mismatch (%u,%u) byte %d got %u want %d\n", rc->name, x, y, c, got, want); }
        } else if (got != 0x77u) bad++;
    }
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    printf("%s: dispatches=%llu simg_binds=%llu skip_tex=%llu skip_mapped_view=%llu bad=%u\n", rc->name, (unsigned long long)C->dispatches, (unsigned long long)C->simg_binds,
           (unsigned long long)C->skip_tex, (unsigned long long)C->skip_mapped_view, bad);
    int rcode = 0;
    if (bad) rcode = 1;
    if (rc->expect_run && (C->dispatches != 1 || C->simg_binds != 1 || C->skip_tex)) rcode = 1;
    if (!rc->expect_run && (C->dispatches != 0 || C->skip_mapped_view != 1 || C->skip_tex != 1)) rcode = 1;
    if (!rc->expect_run && (C->skip_tex_why[LAGFX_A64_SKT_MV_REFUSED] != 1 || C->skip_tex_logged != 1)) { printf("  skip_tex_why[mv_refused]=%llu logged=%llu (want 1 / 1)\n", (unsigned long long)C->skip_tex_why[LAGFX_A64_SKT_MV_REFUSED], (unsigned long long)C->skip_tex_logged); rcode = 1; }
    if (rc->expect_run) for (int w = 0; w < LAGFX_A64_SKT_COUNT; w++) if (C->skip_tex_why[w]) rcode = 1;
    if (rcode) printf("FAIL %s\n", rc->name);
    free(lib); pfree(p);
    return rcode;
}

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    puts("SKIP: built without Vulkan"); return 77;
#else
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);   /* immediate write-back of a surface the exec names with flag 4 */
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t bn = 0; uint8_t *bc = slurp("cmp_tex_scale.air.bc", &bn);
    if (!bc) { puts("SKIP: fixture cmp_tex_scale.air.bc missing"); return 77; }
    int rc = 0;
    const run_t cases[] = {
        { .dfmt = 80, .dusage = 2, .dw = 8, .dh = 8, .expect_run = true, .name = "A control: description BGRA8 8x8 = surface 8x8, dispatch runs, guest bytes equal the model" },
        { .dfmt = 123, .dusage = 2, .dw = 2, .dh = 8, .expect_run = false, .name = "B description RGBA32Uint 2x8 over BGRA 8x8 surface: refused, guest bytes untouched" },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) rc |= run_case(&cases[i], bc, bn);
    free(bc);
    if (!rc) puts("PASS: mapped storage write refused when the description is smaller than the surface; control (equal description) unchanged");
    return rc;
#endif
}
