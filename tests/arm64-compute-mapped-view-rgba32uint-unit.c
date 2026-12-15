/* ARM64 compute: RGBA32Uint (mtl_format 123, INFER) ShaderWrite view of a BGRA8 type-11 mapped surface (docs/y700-0813-mapped-view-and-adreno13.md, section "RGBA32Uint view").
 * Y700 log: description 960x2160 fmt 123 over a 3840x2160 BGRA surface, row 16384 (1024 padding bytes per row): one 16-byte texel = four BGRA pixels = 16 consecutive bytes of one row.
 * Kernels (HAND-WRITTEN AIR, not Apple output): tests/fixtures/cmp_view_u4.air.bc (texture2d<uint, write> + a mode word: stores uint4(c0..c3) at the texels with (x + y) & 1 == mode),
 * cmp_view_u4x2.air.bc (two uint storage textures), cmp_tex_scale.air.bc (float sample of a texture, written to an RGBA8 texture; scale 1.0).
 * EXPECTED VALUES ARE INDEPENDENT CPU MODELS (arithmetic of the kernel + the little-endian byte order of a uint4 in memory); there is NO Metal oracle: they say "this library does what the
 * documented INFERENCE says", not "Metal does this". Checked: every byte of every guest page of the surface (texel bytes, the guest's row padding, bytes before the first offset and after the
 * last row, a page boundary inside a texel), texels the kernel did not write keep the guest's original BGRA bytes, a later fmt-80 ShaderRead of the same mapping sees the GPU's bytes, two views
 * of one mapping used one after the other, a redefined object (another mapping) and the refusals.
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

/* the fake shell's surfaces (mapping 7 and 8); the descriptor layout is surface_writeback.c's (+0 page list, +4 fourcc, +0x18 alloc, +0x20 w, +0x28 h, +0x30 row, +0x60 first) */
#define SURF_BGRA 0x42475241u
typedef struct { uint32_t id, w, h, row, first, list_pfn, pg_pfn0, npages; } surf_t;
static surf_t g_surf[2];
static bool get_desc(void *o, uint32_t id, uint8_t *out, size_t cap, size_t *len) {
    (void)o;
    const surf_t *s = id == g_surf[0].id ? &g_surf[0] : id == g_surf[1].id ? &g_surf[1] : NULL;
    if (!s || !s->w || cap < 0x70) return false;
    uint8_t d[0x70]; memset(d, 0, sizeof d);
    uint32_t l = ((s->list_pfn << 14) >> 12) | 1u, fcc = SURF_BGRA; uint64_t alloc = (uint64_t)s->row * s->h, w = s->w, h = s->h, row = s->row;
    memcpy(d, &l, 4); memcpy(d + 4, &fcc, 4); memcpy(d + 0x18, &alloc, 8); memcpy(d + 0x20, &w, 8); memcpy(d + 0x28, &h, 8); memcpy(d + 0x30, &row, 8); memcpy(d + 0x60, &s->first, 4);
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


#define VPN_LIB 6u
#define VPN_LIB2 7u
#define VPN_LIB3 8u
#define VPN_M0 10u
#define VPN_M1 11u
#define VPN_SC 12u
#define VPN_DST 13u
#define REF_V1 1u
#define REF_V2 2u
#define REF_M0 3u
#define REF_M1 4u
#define REF_FN 5u
#define REF_PIPE 6u
#define REF_FN2 7u
#define REF_PIPE2 8u
#define REF_S 9u
#define REF_D 10u
#define REF_SC 11u
#define REF_FN3 12u
#define REF_PIPE3 13u
#define SENT 0xEEu   /* every guest byte outside the pixels' valid bytes */

static uint8_t g_seg[1024]; static uint32_t g_segn;
static void w32(uint8_t *b, uint32_t v) { memcpy(b, &v, 4); }
static void w64(uint8_t *b, uint64_t v) { memcpy(b, &v, 8); }
static void rec(uint32_t tag, const void *pay, uint32_t n) { w32(g_seg + g_segn, tag); w32(g_seg + g_segn + 4, 8 + n); if (n) memcpy(g_seg + g_segn + 8, pay, n); g_segn += 8 + n; }
static void seg_begin(void) { g_segn = 8; }
static void seg_pipe(uint32_t pipe) { rec(208, &pipe, 4); }
static void seg_buf(uint32_t index, uint32_t ref) { uint8_t r[20]; w32(r, index); w32(r + 4, 1); w32(r + 8, ref); w64(r + 12, 0); rec(203, r, 20); }
static void seg_tex2(uint32_t ref0, uint32_t ref1) { uint8_t r[16]; w32(r, 0); w32(r + 4, 2); w32(r + 8, ref0); w32(r + 12, ref1); rec(206, r, 16); }
static void seg_tex1(uint32_t ref) { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, ref); rec(206, r, 12); }
static void seg_dispatch(uint64_t gx, uint64_t gy, uint64_t tx, uint64_t ty) { uint8_t r[48] = {0}; w64(r, gx); w64(r + 8, gy); w64(r + 16, 1); w64(r + 24, tx); w64(r + 32, ty); w64(r + 40, 1); rec(200, r, 48); }
static void seg_dispatch_view(const surf_t *s) { seg_dispatch((s->w / 4u) / 2u, s->h / 4u, 2, 4); }   /* groups of 2 x 4 texels over the DESCRIPTION's (w/4) x h */
static void exec_compute(lagfx_protocol_t *p, uint32_t task, const uint32_t (*res)[2], uint32_t nres) {
    uint32_t info = 1; w32(g_seg, g_segn); w32(g_seg + 4, info); va_write(VA_CMD, g_seg, g_segn);
    uint32_t w[3 + 8 * 2 + 4], n = 0;
    w[n++] = task; w[n++] = nres; w[n++] = 1;
    for (uint32_t i = 0; i < nres; i++) w[n++] = res[i][0], w[n++] = res[i][1];
    uint64_t off = VA_CMD, l = g_segn; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}

/* ---- independent models ---- */
static uint32_t kern_word(uint32_t x, uint32_t y, uint32_t m, int wd) {   /* the word wd (0..3) the cmp_view_u4 kernel stores at texel (x, y) in mode m */
    uint32_t c0 = x + y * 1000u + 1u, c1 = c0 * 16777619u, c2 = ~c1, c3 = ((y << 24) | (x << 8) | 0xABu) ^ (m * 0x0F0F0F0Fu);
    return wd == 0 ? c0 : wd == 1 ? c1 : wd == 2 ? c2 : c3;
}
static uint8_t orig_byte(uint32_t y, uint32_t b) { return (uint8_t)((y * 131u + b * 7u + 3u) & 0xffu); }   /* the guest's original valid byte b of row y */
/* model of ONE guest page set: bytes[] of the surface's pages after the dispatches in modes[] ran (bit m set: mode m was run) */
static uint8_t *g_exp;
static void model_surface(const surf_t *s, unsigned modes) {
    size_t total = (size_t)s->npages << 14;
    memset(g_exp, SENT, total);
    for (uint32_t y = 0; y < s->h; y++) for (uint32_t b = 0; b < s->w * 4u; b++) {
        uint32_t tx = b / 16u, wd = (b % 16u) / 4u, bp = b % 4u, m = (tx + y) & 1u;
        uint8_t v = orig_byte(y, b);
        if (modes & (1u << m)) v = (uint8_t)(kern_word(tx, y, m, (int)wd) >> (8u * bp));   /* little-endian uint4 in memory */
        g_exp[(size_t)s->first + (size_t)y * s->row + b] = v;
    }
}
static void init_surface(const surf_t *s) {
    ((uint32_t *)(void *)(g_mem + ((uint64_t)s->list_pfn << 14)))[0] = 0;
    for (uint32_t i = 0; i < s->npages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)s->list_pfn << 14)))[i] = ((s->pg_pfn0 + i) << 2) | 1u;
    memset(g_mem + ((uint64_t)s->pg_pfn0 << 14), SENT, (size_t)s->npages << 14);
    for (uint32_t y = 0; y < s->h; y++) for (uint32_t b = 0; b < s->w * 4u; b++) g_mem[((uint64_t)s->pg_pfn0 << 14) + s->first + (uint64_t)y * s->row + b] = orig_byte(y, b);
}
static unsigned diff_surface(const surf_t *s, const char *what) {
    const uint8_t *got = g_mem + ((uint64_t)s->pg_pfn0 << 14);
    unsigned bad = 0; size_t total = (size_t)s->npages << 14;
    for (size_t i = 0; i < total; i++) if (got[i] != g_exp[i]) { if (bad++ < 4) printf("  %s: byte %zu (row %zu col %zu) got 0x%02x want 0x%02x\n", what, i, i >= s->first ? (i - s->first) / s->row : 0, i >= s->first ? (i - s->first) % s->row : 0, got[i], g_exp[i]); }
    return bad;
}

typedef struct { const char *name; surf_t s; uint32_t dw; unsigned modes; bool read_back; } kase_t;
static lagfx_protocol_t *new_proto(uint32_t task, const uint8_t *bc[3], const size_t bn[3]) {
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, task);
    static const char *names[3] = { "cmp_view_u4", "cmp_view_u4x2", "cmp_tex_scale" };
    static const uint32_t fnref[3] = { REF_FN, REF_FN2, REF_FN3 }, pref[3] = { REF_PIPE, REF_PIPE2, REF_PIPE3 }, vpn[3] = { VPN_LIB, VPN_LIB2, VPN_LIB3 };
    for (int i = 0; i < 3; i++) {
        size_t ln = 0; uint8_t *lib = synth_mtlb(bc[i], bn[i], names[i], 2, &ln);
        assert(lib && ln < 0x4000u);
        put_function(fnref[i], 0x300 + 0x40u * (uint32_t)i, vpn[i], lib, ln);
        put_tile_pipeline(pref[i], 0x400 + 0x80u * (uint32_t)i, fnref[i]);
        free(lib);
    }
    uint32_t m0 = 0, m1 = 1; float one = 1.0f;
    va_write((uint64_t)VPN_M0 << 14, &m0, 4); va_write((uint64_t)VPN_M1 << 14, &m1, 4); va_write((uint64_t)VPN_SC << 14, &one, 4);
    put_buffer_object(REF_M0, 0x200, 0x4000, VPN_M0); put_buffer_object(REF_M1, 0x220, 0x4000, VPN_M1); put_buffer_object(REF_SC, 0x240, 0x4000, VPN_SC);
    return p;
}
static __typeof__(((lagfx_protocol_t *)0)->diag2.exec.cmp) *cnt(lagfx_protocol_t *p) { return &p->diag2.exec.cmp; }
static void show(const char *n, lagfx_protocol_t *p) {
    __typeof__(*cnt(p)) *C = cnt(p);
    printf("  [segments=%llu records=%llu bad=%llu pipes=%llu pipe_failed=%llu skip no_pipe=%llu unbound=%llu desc=%llu bad_rec=%llu]\n", (unsigned long long)C->segments, (unsigned long long)C->records, (unsigned long long)C->rec_bad,
           (unsigned long long)C->pipes, (unsigned long long)C->pipe_failed, (unsigned long long)C->skip_no_pipe, (unsigned long long)C->skip_unbound, (unsigned long long)C->skip_desc, (unsigned long long)C->skip_bad_rec);
    printf("%s: dispatches=%llu simg_binds=%llu skip_tex=%llu skip_mapped_view=%llu mv[binds=%llu created=%llu in=%llu out=%llu refused class=%llu format=%llu geometry=%llu alias=%llu device=%llu]\n", n,
           (unsigned long long)C->dispatches, (unsigned long long)C->simg_binds, (unsigned long long)C->skip_tex, (unsigned long long)C->skip_mapped_view, (unsigned long long)C->mv_binds, (unsigned long long)C->mv_created,
           (unsigned long long)C->mv_copy_in, (unsigned long long)C->mv_copy_out, (unsigned long long)C->mv_refuse_class, (unsigned long long)C->mv_refuse_format, (unsigned long long)C->mv_refuse_geometry,
           (unsigned long long)C->mv_refuse_alias, (unsigned long long)C->mv_refuse_device);
}
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); rcode = 1; } } while (0)

/* one case: view write(s) in mode 0 (REF_V1) and / or mode 1 (REF_V2, the second description of the same mapping), optionally a later fmt-80 ShaderRead of the same mapping */
static int run_case(const kase_t *kc, const uint8_t *bc[3], const size_t bn[3]) {
    int rcode = 0;
    g_surf[0] = kc->s; g_surf[0].id = 7; g_surf[1].w = 0;
    lagfx_protocol_t *p = new_proto(1, bc, bn);
    put_mapped(REF_V1, 0x100, 7, 123, 2, kc->dw, kc->s.h);
    put_mapped(REF_V2, 0x140, 7, 123, 2, kc->dw, kc->s.h);
    if (kc->read_back) { put_mapped(REF_S, 0x180, 7, 80, 1, kc->s.w, kc->s.h); put_texture(REF_D, 0x600, 8, 8, 70, 4, VPN_DST); { uint8_t f[256]; memset(f, 0x55, sizeof f); va_write((uint64_t)VPN_DST << 14, f, sizeof f); } }
    init_surface(&g_surf[0]);
    uint32_t res[8][2]; uint32_t nr = 0;
    seg_begin();
    if (kc->modes & 1u) { seg_pipe(REF_PIPE); seg_buf(0, REF_M0); seg_tex1(REF_V1); seg_dispatch_view(&kc->s); res[nr][0] = REF_V1, res[nr][1] = 2 | 4, nr++; res[nr][0] = REF_M0, res[nr][1] = 1, nr++; }
    if (kc->modes & 2u) { seg_pipe(REF_PIPE); seg_buf(0, REF_M1); seg_tex1(REF_V2); seg_dispatch_view(&kc->s); res[nr][0] = REF_V2, res[nr][1] = 2 | 4, nr++; res[nr][0] = REF_M1, res[nr][1] = 1, nr++; }
    if (kc->read_back) { seg_pipe(REF_PIPE3); seg_buf(0, REF_SC); seg_tex2(REF_S, REF_D); seg_dispatch(2, 2, 4, 4); res[nr][0] = REF_S, res[nr][1] = 1, nr++; res[nr][0] = REF_D, res[nr][1] = 2 | 4, nr++; res[nr][0] = REF_SC, res[nr][1] = 1, nr++; }
    exec_compute(p, 1, (const uint32_t (*)[2])res, nr);
    model_surface(&kc->s, kc->modes);
    unsigned bad = diff_surface(&kc->s, kc->name);
    unsigned nd = (kc->modes & 1u ? 1u : 0u) + (kc->modes & 2u ? 1u : 0u);
    unsigned dbad = 0;
    if (kc->read_back) {   /* the sampled twin (fmt 80) of the same mapping reads the BGRA bytes the view wrote: RGBA8 byte order R G B A = surface bytes 2 1 0 3 */
        const uint8_t *d = g_mem + ((uint64_t)(DATA_PFN0 + VPN_DST) << 14);
        for (uint32_t y = 0; y < 8; y++) for (uint32_t x = 0; x < 8; x++) for (int c = 0; c < 4; c++) {
            static const int sb[4] = { 2, 1, 0, 3 };
            int want = g_exp[(size_t)kc->s.first + (size_t)y * kc->s.row + x * 4u + (uint32_t)sb[c]], got = d[(y * 8 + x) * 4 + (uint32_t)c];
            if (got + 1 < want || got > want + 1) { if (dbad++ < 4) printf("  %s: ShaderRead (%u,%u) ch %d got %d want %d\n", kc->name, x, y, c, got, want); }
        }
    }
    show(kc->name, p);
    CHECK(!bad, "%s: %u guest surface byte(s) differ from the model", kc->name, bad);
    CHECK(!dbad, "%s: %u byte(s) of the fmt-80 ShaderRead differ from the model", kc->name, dbad);
    CHECK(cnt(p)->dispatches == nd + (kc->read_back ? 1u : 0u), "%s: dispatches %llu", kc->name, (unsigned long long)cnt(p)->dispatches);
    CHECK(cnt(p)->mv_binds == nd && cnt(p)->mv_copy_in == nd && cnt(p)->mv_copy_out == nd, "%s: mv counters", kc->name);
    CHECK(cnt(p)->mv_created == 1u, "%s: one view image per mapping (created %llu)", kc->name, (unsigned long long)cnt(p)->mv_created);
    CHECK(!cnt(p)->skip_tex && !cnt(p)->skip_mapped_view, "%s: unexpected refusal", kc->name);
    if (rcode) printf("FAIL %s\n", kc->name);
    pfree(p);
    return rcode;
}

/* refusals: the guest surface must keep every byte, nothing is dispatched */
typedef enum { R_ALIAS, R_GEOM, R_FLOAT } refuse_t;
static int run_refusal(const char *name, refuse_t how, const uint8_t *bc[3], const size_t bn[3]) {
    int rcode = 0;
    surf_t s = { 7, 8, 8, 32, 0, 60, 61, 1 };
    g_surf[0] = s; g_surf[1].w = 0;
    lagfx_protocol_t *p = new_proto(1, bc, bn);
    put_mapped(REF_V1, 0x100, 7, 123, 2, how == R_GEOM ? 3u : 2u, 8);
    put_mapped(REF_V2, 0x140, 7, 123, 2, 2, 8);
    put_mapped(REF_S, 0x180, 7, 80, 1, 8, 8);
    put_texture(REF_D, 0x600, 8, 8, 70, 4, VPN_DST);
    init_surface(&s);
    uint32_t res[8][2]; uint32_t nr = 0;
    seg_begin();
    if (how == R_ALIAS) { seg_pipe(REF_PIPE2); seg_tex2(REF_V1, REF_V2); seg_dispatch(1, 2, 2, 4); res[nr][0] = REF_V1, res[nr][1] = 2 | 4, nr++; res[nr][0] = REF_V2, res[nr][1] = 2 | 4, nr++; }
    else if (how == R_GEOM) { seg_pipe(REF_PIPE); seg_buf(0, REF_M0); seg_tex1(REF_V1); seg_dispatch(1, 2, 2, 4); res[nr][0] = REF_V1, res[nr][1] = 2 | 4, nr++; res[nr][0] = REF_M0, res[nr][1] = 1, nr++; }
    else { seg_pipe(REF_PIPE3); seg_buf(0, REF_SC); seg_tex2(REF_S, REF_V1); seg_dispatch(2, 2, 4, 4); res[nr][0] = REF_S, res[nr][1] = 1, nr++; res[nr][0] = REF_V1, res[nr][1] = 2 | 4, nr++; res[nr][0] = REF_SC, res[nr][1] = 1, nr++; }   /* float kernel writes the 2x8 uint view */
    exec_compute(p, 1, (const uint32_t (*)[2])res, nr);
    model_surface(&s, 0);
    unsigned bad = diff_surface(&s, name);
    show(name, p);
    CHECK(!bad, "%s: the guest surface changed (%u bytes) although the dispatch must be refused", name, bad);
    CHECK(cnt(p)->dispatches == 0 && cnt(p)->mv_binds == 0 && cnt(p)->skip_mapped_view == 1u && cnt(p)->skip_tex == 1u, "%s: refusal counters", name);
    {   /* per-reason skip_tex accounting (observation only): exactly the one reason that fired, and the reasons sum to skip_tex */
        uint64_t sum = 0; for (int w = 0; w < LAGFX_A64_SKT_COUNT; w++) sum += cnt(p)->skip_tex_why[w];
        const int want = how == R_ALIAS ? LAGFX_A64_SKT_MV_ALIAS_BIND : LAGFX_A64_SKT_MV_REFUSED;
        CHECK(sum == cnt(p)->skip_tex && cnt(p)->skip_tex_why[want] == 1u, "%s: skip_tex_why[%s]=%llu sum=%llu skip_tex=%llu", name, lagfx_a64_cmp_skip_tex_name(want), (unsigned long long)cnt(p)->skip_tex_why[want], (unsigned long long)sum, (unsigned long long)cnt(p)->skip_tex);
        CHECK(cnt(p)->skip_tex_logged == 1u, "%s: first-skip log count %llu", name, (unsigned long long)cnt(p)->skip_tex_logged);
    }
    CHECK(how != R_ALIAS || cnt(p)->mv_refuse_alias == 1u, "%s: alias reason", name);
    CHECK(how != R_GEOM || cnt(p)->mv_refuse_geometry == 1u, "%s: geometry reason", name);
    CHECK(how != R_FLOAT || cnt(p)->mv_refuse_class == 1u, "%s: class reason", name);
    if (rcode) printf("FAIL %s\n", name);
    pfree(p);
    return rcode;
}

/* the object is REDEFINED to another mapping between two execs (same ref, new payload): the second exec writes surface B through a view of its own, surface A keeps what the first exec wrote */
static int run_redefine(const uint8_t *bc[3], const size_t bn[3]) {
    int rcode = 0;
    const char *name = "redefine";
    surf_t a = { 7, 8, 8, 48, 0, 60, 61, 1 }, b = { 8, 16, 8, 80, 16384 - 200, 70, 71, 2 };
    g_surf[0] = a; g_surf[1] = b;
    lagfx_protocol_t *p = new_proto(1, bc, bn);
    put_mapped(REF_V1, 0x100, 7, 123, 2, 2, 8);
    init_surface(&a); init_surface(&b);
    uint32_t res[8][2]; uint32_t nr = 0;
    seg_begin(); seg_pipe(REF_PIPE); seg_buf(0, REF_M0); seg_tex1(REF_V1); seg_dispatch_view(&a);
    res[nr][0] = REF_V1, res[nr][1] = 2 | 4, nr++; res[nr][0] = REF_M0, res[nr][1] = 1, nr++;
    exec_compute(p, 1, (const uint32_t (*)[2])res, nr);
    model_surface(&a, 1u);
    unsigned bad = diff_surface(&a, "redefine exec 1 surface A");
    uint8_t *a_after = malloc((size_t)a.npages << 14); memcpy(a_after, g_mem + ((uint64_t)a.pg_pfn0 << 14), (size_t)a.npages << 14);
    put_mapped(REF_V1, 0x500, 8, 123, 2, 4, 8);   /* a new payload at a new address; now mapping 8: 16x8 pixels, description 4x8, row 80, first offset 16184 (the page boundary lies inside row 2) */
    seg_begin(); seg_pipe(REF_PIPE); seg_buf(0, REF_M1); seg_tex1(REF_V1); seg_dispatch_view(&b);
    nr = 0; res[nr][0] = REF_V1, res[nr][1] = 2 | 4, nr++; res[nr][0] = REF_M1, res[nr][1] = 1, nr++;
    exec_compute(p, 1, (const uint32_t (*)[2])res, nr);
    model_surface(&b, 2u);
    bad += diff_surface(&b, "redefine exec 2 surface B");
    CHECK(!memcmp(a_after, g_mem + ((uint64_t)a.pg_pfn0 << 14), (size_t)a.npages << 14), "%s: surface A changed by the exec that names mapping 8", name);
    free(a_after);
    show(name, p);
    CHECK(!bad, "%s: %u guest byte(s) differ from the model", name, bad);
    CHECK(cnt(p)->dispatches == 2 && cnt(p)->mv_binds == 2 && cnt(p)->mv_created == 2u && !cnt(p)->skip_tex, "%s: counters (two mappings = two view images)", name);
    if (rcode) printf("FAIL %s\n", name);
    pfree(p);
    return rcode;
}

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    puts("SKIP: built without Vulkan"); return 77;
#else
    g_mem = calloc(1, MEM_SIZE);
    g_exp = malloc(4u << 14);
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);   /* immediate write-back of a surface the exec names with flag 4 */
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    const char *fx[3] = { "cmp_view_u4.air.bc", "cmp_view_u4x2.air.bc", "cmp_tex_scale.air.bc" };
    const uint8_t *bc[3]; size_t bn[3];
    for (int i = 0; i < 3; i++) { bc[i] = slurp(fx[i], &bn[i]); if (!bc[i]) { printf("SKIP: fixture %s missing\n", fx[i]); return 77; } }
    int rc = 0;
    const kase_t cases[] = {
        { "A 8x8 row 32 (no padding), description 2x8, mode 0 only (half the texels written, the rest keep the guest's BGRA bytes)", { 7, 8, 8, 32, 0, 60, 61, 1 }, 2, 1u, false },
        { "B 16x8 row 80 (16 padding bytes), description 4x8, modes 0 then 1 through two descriptions of one mapping", { 7, 16, 8, 80, 0, 60, 61, 1 }, 4, 3u, false },
        { "C 8x8 row 48 first offset 16284 (page boundary inside texel 0 of row 2), modes 0 + 1, then an fmt-80 ShaderRead of the same mapping", { 7, 8, 8, 48, 16384 - 100, 60, 61, 2 }, 2, 3u, true },
        { "D 64x4 row 16384 (the Y700 stride: 16128 padding bytes per row), description 16x4, mode 1, first offset 40", { 7, 64, 4, 16384, 40, 60, 61, 4 }, 16, 2u, false },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) rc |= run_case(&cases[i], bc, bn);
    rc |= run_refusal("E two descriptions of one mapping in ONE dispatch: refused (alias)", R_ALIAS, bc, bn);
    rc |= run_refusal("F description 3x8 over an 8x8 surface (not 4:1): refused (geometry)", R_GEOM, bc, bn);
    rc |= run_refusal("G float kernel on a 123 view: refused (class)", R_FLOAT, bc, bn);
    rc |= run_redefine(bc, bn);
    if (!rc) puts("PASS: RGBA32Uint view of a BGRA8 mapped surface (16-byte texels, row stride / padding / first offset / page boundary, partial writes, two views, later ShaderRead, redefinition, refusals)");
    return rc;
#endif
}
