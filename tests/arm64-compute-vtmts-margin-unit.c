/* VTMTS margin through the mapped-surface path (docs/s26-vtmts-margin-and-skip-tex.md): the REAL guest kernel VTMTSComputeFunction (tests/fixtures/real_vtmts_compute_s23.metallib, Apple's output,
 * AIR re-read: the kernel stores ONLY inside the extents [left,right] x [top,bottom] and never reads dst.color / backgroundColor) executed on lavapipe through the ARM64 compute segment executor
 * with its destination a type-11 mapped BGRA8 surface seen through the RGBA32Uint 4:1 view (INFER, lagfx_a64_res_mapped_view: copy-in before, copy-out after the dispatch), the guest's row
 * padding / first offset, and - like the S26 segments - a runtime sampler table (tag 204) in some cases.
 * Expected values are an independent CPU model (the kernel's colour math of a UNIFORM source, one packed BGRA pixel per sample, four pixels per texel; bytes in memory order); there is NO Metal oracle.
 * Checked per case: every texel inside the extents holds four copies of the model pixel (+-3 per byte for the kernel's half-float math); EVERY other guest byte of the surface pages (texels outside the
 * extents = the margin, the row padding, bytes before the first row / after the last) is exactly what the guest had before the dispatch (zero = fresh IOSurface pages, or a sentinel pattern); the dispatch
 * ran (dispatches 1, mv_binds 1, copy_in 1, copy_out 1), no skip_tex; with a sampler table: table_binds 1; no validation message.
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

extern uint64_t lagfx_vk_validation_msg_count;

#ifndef MEM_SIZE   /* tests/arm64-compute-ccap-replay-unit.c needs a larger fake guest memory */
#define MEM_SIZE   (2u << 20)
#endif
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
typedef struct { uint32_t id, w, h, row, first, list_pfn, pg_pfn0, npages, fourcc; } surf_t;   /* fourcc 0 = BGRA (tests/arm64-compute-ccap-unit.c uses '422f') */
static surf_t g_surf[2];
static surf_t g_surf_x;          /* an optional third surface (arm64-compute-vtmts-541-e2e-unit.c); id 0 / w 0 = none */
static int g_422f_alloc_x2;      /* 1: a '422f' surface's allocation is Y + CbCr (2 * row * h), as a real one; default 0 keeps the long-standing row * h */
static bool get_desc(void *o, uint32_t id, uint8_t *out, size_t cap, size_t *len) {
    (void)o;
    const surf_t *s = id == g_surf[0].id ? &g_surf[0] : id == g_surf[1].id ? &g_surf[1] : (g_surf_x.w && id == g_surf_x.id) ? &g_surf_x : NULL;
    if (!s || !s->w || cap < 0x70) return false;
    uint8_t d[0x70]; memset(d, 0, sizeof d);
    uint32_t l = ((s->list_pfn << 14) >> 12) | 1u, fcc = s->fourcc ? s->fourcc : SURF_BGRA; uint64_t alloc = (uint64_t)s->row * s->h * (s->fourcc == 0x34323266u && g_422f_alloc_x2 ? 2u : 1u), w = s->w, h = s->h, row = s->row;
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


static uint8_t g_seg[1024]; static uint32_t g_segn;
static void w32(uint8_t *b, uint32_t v) { memcpy(b, &v, 4); }
static void w64(uint8_t *b, uint64_t v) { memcpy(b, &v, 8); }
static void rec(uint32_t tag, const void *pay, uint32_t n) { w32(g_seg + g_segn, tag); w32(g_seg + g_segn + 4, 8 + n); if (n) memcpy(g_seg + g_segn + 8, pay, n); g_segn += 8 + n; }
static void seg_begin(void) { g_segn = 8; }
static void seg_pipe(uint32_t pipe) { rec(208, &pipe, 4); }
static void seg_tex2(uint32_t ref0, uint32_t ref1) { uint8_t r[16]; w32(r, 0); w32(r + 4, 2); w32(r + 8, ref0); w32(r + 12, ref1); rec(206, r, 16); }
static void seg_dispatch(uint64_t gx, uint64_t gy, uint64_t tx, uint64_t ty) { uint8_t r[48] = {0}; w64(r, gx); w64(r + 8, gy); w64(r + 16, 1); w64(r + 24, tx); w64(r + 32, ty); w64(r + 40, 1); rec(200, r, 48); }
static void exec_compute(lagfx_protocol_t *p, uint32_t task, const uint32_t (*res)[2], uint32_t nres) {
    uint32_t info = 1; w32(g_seg, g_segn); w32(g_seg + 4, info); va_write(VA_CMD, g_seg, g_segn);
    uint32_t w[3 + 8 * 2 + 4], n = 0;
    w[n++] = task; w[n++] = nres; w[n++] = 1;
    for (uint32_t i = 0; i < nres; i++) w[n++] = res[i][0], w[n++] = res[i][1];
    uint64_t off = VA_CMD, l = g_segn; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}

#define VPN_LIB 6u
#define VPN_SRC 20u
#define VPN_B0 12u
#define VPN_B1 13u
#define VPN_B2 14u
#define VPN_B3 15u
#define REF_SRC 1u
#define REF_DSTV 2u
#define REF_B0 3u
#define REF_B1 4u
#define REF_B2 5u
#define REF_B3 7u
#define REF_FN 8u
#define REF_PIPE 9u
#define REF_SAMP 10u
#define SENT 0xEEu

static uint16_t f2h(float f) {
    union { float f; uint32_t u; } v = { f };
    uint32_t s = (v.u >> 16) & 0x8000u; int e = (int)((v.u >> 23) & 0xff) - 127 + 15; uint32_t m = v.u & 0x7fffffu;
    if (f == 0.0f) return (uint16_t)s;
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}
static void wf(uint8_t *b, float v) { memcpy(b, &v, 4); }
/* the kernel's colour math (the AIR uses half; compared with a tolerance): v = (g, b - .5, r - .5); bytes in memory order B G R A (air.pack.unorm4x8 of (x, y, z, 1) = c0 | c1 << 8 | c2 << 16 | 255 << 24) */
static uint32_t ref_pack(float r, float g, float b) {
    float v0 = g, v1 = b - 0.5f, v2 = r - 0.5f;
    float c[4] = { v0 + 1.7725f * v1, v0 - 0.3438f * v1 - 0.7139f * v2, v0 + 1.4023f * v2, 1.0f };
    uint32_t p = 0;
    for (int i = 0; i < 4; i++) { float s = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i]; p |= (uint32_t)(s * 255.0f + 0.5f) << (8 * i); }
    return p;
}

#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); rcode = 1; } } while (0)
typedef struct { const char *name; bool table_204; uint8_t prefill; int L, T, R, B; bool alias_free; } kase_t;   /* prefill: guest byte of the texel area before the dispatch (0 = fresh pages) */

static int run_case(const kase_t *kc, const uint8_t *lib, size_t ln) {
    int rcode = 0;
    surf_t s = { 7, 64, 16, 320, 40, 60, 61, 1, 0 };   /* BGRA 64 x 16 = RGBA32Uint 16 x 16, row 320 (64 padding bytes), first row at byte 40 */
    g_surf[0] = s; g_surf[1].w = 0;
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_texture(REF_SRC, 0x000, 16, 16, 115 /* RGBA16Float */, 8, VPN_SRC);
    put_mapped(REF_DSTV, 0x100, 7, 123, 2, 16, 16);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    if (kc->table_204) {   /* serialized sampler object {u32 tag 3, u32 size 36, u32 ref, u32 state, u32 flags, f32 lod min, f32 lod max}: normalized, linear, clamp to edge (arm64_sampler.h) */
        uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
        va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500);
    }
    const float CR = 0.75f, CG = 0.625f, CB = 0.375f;   /* uniform source texel (r, g, b), a = 1 */
    { uint16_t px[4] = { f2h(CR), f2h(CG), f2h(CB), f2h(1.0f) }; uint8_t sb[16 * 16 * 8]; for (int i = 0; i < 16 * 16; i++) memcpy(sb + 8 * i, px, 8); va_write((uint64_t)VPN_SRC << 14, sb, sizeof sb); }
    /* guest surface pages: SENT everywhere (padding, bytes before the first row / after the last), the texel area = prefill */
    for (uint32_t i = 0; i < s.npages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)s.list_pfn << 14)))[i] = ((s.pg_pfn0 + i) << 2) | 1u;   /* the surface's page list (surface_writeback.c layout) */
    memset(g_mem + ((uint64_t)s.pg_pfn0 << 14), SENT, (size_t)s.npages << 14);
    for (uint32_t y = 0; y < s.h; y++) memset(g_mem + ((uint64_t)s.pg_pfn0 << 14) + s.first + (uint64_t)y * s.row, kc->prefill, s.w * 4u);
    uint8_t before[1 << 14]; memcpy(before, g_mem + ((uint64_t)s.pg_pfn0 << 14), sizeof before);
    uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
    w32(b0 + 0, 16); w32(b0 + 4, 16); w32(b0 + 8, 0); w32(b0 + 12, 0);
    wf(b0 + 32 + 0, 1.0f / 16.0f); wf(b0 + 32 + 4, 0); wf(b0 + 32 + 8, 0); wf(b0 + 32 + 12, 1.0f / 16.0f); wf(b0 + 32 + 16, 0.5f / 16.0f); wf(b0 + 32 + 20, 0.5f / 16.0f);
    wf(b1 + 16, (float)kc->L); wf(b1 + 20, (float)kc->T); wf(b1 + 24, (float)kc->R); wf(b1 + 28, (float)kc->B);   /* TextureExtents[1] in TEXELS of the view */
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);
    seg_begin();
    seg_pipe(REF_PIPE);
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t r[8 + 48]; w32(r, 0); w32(r + 4, 4); const uint32_t refs[4] = { REF_B0, REF_B1, REF_B2, REF_B3 }; for (int i = 0; i < 4; i++) w32(r + 8 + 12 * i, refs[i]), w64(r + 12 + 12 * i, 0); rec(203, r, sizeof r); }
    if (kc->table_204) { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SAMP); rec(204, r, 12); }
    seg_tex2(REF_SRC, REF_DSTV);
    seg_dispatch(1, 1, 32, 32);
    const uint32_t res[6][2] = { { REF_SRC, 1 }, { REF_DSTV, 1 | 2 | 4 }, { REF_B0, 1 }, { REF_B1, 1 }, { REF_B2, 1 }, { REF_B3, 1 } };
    lagfx_a64_cmp_sampler_stats_reset();
    uint64_t v0 = lagfx_vk_validation_msg_count;
    exec_compute(p, 1, res, 6);
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    const lagfx_a64_cmp_sampler_stats_t *S = lagfx_a64_cmp_sampler_stats();
    printf("%s: dispatches=%llu mv_binds=%llu copy_in=%llu copy_out=%llu skip_tex=%llu skip_unbound=%llu skip_desc=%llu table_binds=%u default_unset=%u\n", kc->name, (unsigned long long)C->dispatches, (unsigned long long)C->mv_binds,
           (unsigned long long)C->mv_copy_in, (unsigned long long)C->mv_copy_out, (unsigned long long)C->skip_tex, (unsigned long long)C->skip_unbound, (unsigned long long)C->skip_desc, S->table_binds, S->default_unset);
    CHECK(C->dispatches == 1 && C->mv_binds == 1 && C->mv_copy_in == 1 && C->mv_copy_out == 1 && !C->skip_tex, "%s: the dispatch did not run as a mapped-view dispatch", kc->name);
    CHECK(kc->table_204 ? (S->table_binds == 1u && S->default_unset == 1u) : (S->table_binds == 0u && S->default_unset == 2u), "%s: sampler path (table_binds %u default_unset %u; the kernel has TWO runtime sampler bindings, only inSmp0 is in the table)", kc->name, S->table_binds, S->default_unset);
    CHECK(lagfx_vk_validation_msg_count == v0, "%s: validation messages", kc->name);
    const uint32_t want = ref_pack(CR, CG, CB);
    const uint8_t *got = g_mem + ((uint64_t)s.pg_pfn0 << 14);
    unsigned in_ok = 0, in_bad = 0, out_bad = 0, in_total = 0, shown = 0;
    for (uint32_t y = 0; y < 16; y++) for (uint32_t x = 0; x < 16; x++) {
        const uint8_t *t = got + s.first + (size_t)y * s.row + 16u * x;
        const uint8_t *b = before + s.first + (size_t)y * s.row + 16u * x;
        bool inside = (int)x >= kc->L && (int)x <= kc->R && (int)y >= kc->T && (int)y <= kc->B;
        if (inside) {
            in_total++;
            bool ok = true;
            for (int px = 0; px < 4; px++) for (int c = 0; c < 4; c++) { int d = (int)t[4 * px + c] - (int)((want >> (8 * c)) & 0xff); if (d < -3 || d > 3) ok = false; }
            if (ok) in_ok++; else { in_bad++; if (shown++ < 3) printf("  texel (%u,%u) got %02x%02x%02x%02x ... want %08x per pixel\n", x, y, t[3], t[2], t[1], t[0], want); }
        } else if (memcmp(t, b, 16)) { out_bad++; if (shown++ < 3) printf("  MARGIN texel (%u,%u) changed: first byte 0x%02x was 0x%02x\n", x, y, t[0], b[0]); }
    }
    unsigned other_bad = 0;   /* every byte of the pages that is not a texel of the view: padding, before the first row, after the last row */
    for (size_t i = 0; i < sizeof before; i++) {
        bool texel = false;
        if (i >= s.first) { size_t o = i - s.first, y = o / s.row, c = o % s.row; texel = y < 16 && c < 64u * 4u; }
        if (!texel && got[i] != before[i]) other_bad++;
    }
    printf("  extents [%d..%d]x[%d..%d]: inside %u texels, matching %u, wrong %u; margin texels changed %u; other bytes (row padding / outside the rows) changed %u\n", kc->L, kc->R, kc->T, kc->B, in_total, in_ok, in_bad, out_bad, other_bad);
    CHECK(in_total && in_ok == in_total, "%s: %u of %u texels inside the extents differ from the model", kc->name, in_bad, in_total);
    CHECK(!out_bad, "%s: %u margin texel(s) outside the extents were modified (the kernel never stores there)", kc->name, out_bad);
    CHECK(!other_bad, "%s: %u byte(s) outside the view's texels changed", kc->name, other_bad);
    pfree(p);
    return rcode;
}

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    puts("SKIP: built without Vulkan"); return 77;
#else
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t ln = 0; uint8_t *lib = slurp("real_vtmts_compute_s23.metallib", &ln);
    if (!lib) { puts("SKIP: fixture real_vtmts_compute_s23.metallib missing"); return 77; }
    int rc = 0;
    const kase_t cases[] = {
        { "A zero margin (fresh IOSurface pages), default sampler", false, 0x00, 2, 3, 11, 12, false },
        { "B zero margin, sampler table (tag 204) as in the S26 segments", true, 0x00, 2, 3, 11, 12, false },
        { "C sentinel margin 0x5A, sampler table", true, 0x5A, 4, 1, 9, 14, false },
        { "D extents = the whole view (no margin at all)", true, 0x5A, 0, 0, 15, 15, false },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) rc |= run_case(&cases[i], lib, ln);
    if (!rc) puts("PASS: real VTMTSComputeFunction through the RGBA32Uint 4:1 view of a BGRA8 mapped surface: texels inside the extents = CPU model, margin / padding bytes untouched, with and without a sampler table");
    return rc;
#endif
}
