/* The REAL Apple Blit*_A8 compute kernels (tests/fixtures/default.metallib: BlitInRGB_2P_XR10_A8, BlitOutRGB_2P_XR10_A8; Apple AIR air64_v28, macOS 26.3 SDK) executed through the product's real
 * guest -> executor -> pipeline-resolver -> AIR translation -> lavapipe path (a synthetic guest issues set pipeline 208 / texture table 206 / dispatch 200, as arm64-compute-real-kernel-sampler-unit.c),
 * and EVERY output texel compared with a C model derived from the kernel's text AIR (llvm-dis-18 of the function bitcode; docs/blit-a8-pixel-verification-feasibility-2026-12.md section 2):
 *   BlitIn : thread (x,y) = gid.xy ; c = srcColor.read(gid) (half4) ; a = srcAlpha.read(gid) (half4) ; dst.write(gid, half4(c.x, c.y, c.z, a.x))
 *   BlitOut: thread (x,y) = gid.xy ; s = src.read(gid) (half4) ; dstColor.write(gid, half4(s.x, s.y, s.z, 0)) ; dstAlpha.write(gid, half4(s.w, s.w, s.w, s.w))
 * There is NO colour-space / matrix / range / XR10-decode arithmetic in the AIR: the kernels are pure channel shuffles; the "XR10" decode and the "A8" meaning live in the texture formats, which the AIR
 * does not name (texture2d<half, read|write>). The test therefore uses RGBA16Float colour planes (exact half values incl. negative / > 1 "extended range" values), an R8Unorm alpha plane, and, as a
 * separately labelled row, an A8Unorm plane (Metal reads A8 as (0,0,0,a), documented and measured by Apple's stage3 read-a8unorm.bin, so In writes alpha 0).
 * CLASS: model-derived (the model is read from the SAME AIR the translator consumes). It checks translator + resolver + executor fidelity of these channel shuffles on lavapipe. It is NOT an Apple GPU
 * measurement and says nothing about XR10 decoding, the real pixel formats of a guest, or Apple's half rounding. The first-listed kernel of a library is the one the resolver translates, so for BlitOut
 * the first function's TYPE byte (stage) in the guest copy of the library is changed from kernel to vertex (container metadata only; the AIR bytes are untouched).
 * Tolerance: colour channels EXACT (half bit pattern, 0 ulp); alpha derived from an unorm8 decode (R8 -> float -> half) at most 1 half ulp; alpha stored to R8Unorm exact (0 codes).
 * SPDX-License-Identifier: MIT */
#include "dispatchers/channel_compute_dispatcher.h"
#include "dispatchers/ring_common.h"
#include "protocol/state.h"
#include <math.h>
#include "protocol/arm64_exec_decode.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/arm64_objects.h"
#include "protocol/arm64_pipeline.h"
#include "protocol/arm64_compute.h"
#include "protocol/arm64_completion.h"
#include "protocol/diag.h"
#include "air2spv/translate.h"
#include "air2spirv/metallib_extract.h"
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

#define MEM_SIZE   (2u << 20)
#define SHARED_PFN 1u
#define TABLE_PFN  2u
#define RING_PFN0  4u
#define ROOT_PFN   16u
#define TOP_PFN    17u
#define LEAF_PFN   18u
#define DATA_PFN0  32u
#define NVPN       48u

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

static lagfx_device_t *make_device(void) {
    lagfx_device_descriptor_t d;
    memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xfeedu;
    d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map; d.shell.unmap_memory = cb_unmap;
    d.shell.read_memory = rd; d.shell.write_memory = wr; d.shell.raise_interrupt = irq;
    d.thread_count = 2;
    char *err = NULL;
    return lagfx_device_new(&d, &err);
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
static void put_texture(uint32_t ref, uint32_t pay_off, uint32_t w, uint32_t h, uint32_t mtl_fmt, uint32_t bpp, uint32_t pitch, uint32_t vpage) {
    uint8_t t[200]; memset(t, 0, sizeof t);
    uint64_t tlen = (uint64_t)pitch * h; memcpy(t, &tlen, 8);
    memcpy(t + 8, &vpage, 4);
    t[12] = 1;
    { uint8_t *mp = t + 12 + 0x18; uint64_t row = pitch; uint32_t md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &w, 4); memcpy(mp + 0x1c, &h, 4); memcpy(mp + 0x20, &md, 4); }
    (void)bpp;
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
static void put_function(uint32_t ref, uint32_t pay_off, uint32_t vpn, const uint8_t *lib, size_t len) {
    va_write((uint64_t)vpn << 14, lib, (uint32_t)len);
    uint8_t h[20] = {0};
    uint64_t va = (uint64_t)vpn << 14; uint32_t l = (uint32_t)len, tag = 1, sz = 20;
    memcpy(h, &va, 8); memcpy(h + 8, &l, 4); memcpy(h + 12, &tag, 4); memcpy(h + 16, &sz, 4);
    va_write(VA_PAY + pay_off, h, 20);
    entry(ref, LAGFX_A64_OBJ_FUNCTION, 20, VA_PAY + pay_off);
}
#define VPN_LIB 6u
#define VPN_SRC 20u     /* up to 16 pages */
#define VPN_DST 40u     /* up to 8 pages */
#define VPN_B0 12u
#define VPN_B1 13u
#define VPN_B2 14u
#define VPN_B3 15u
#define REF_SRC 1u
#define REF_DST 2u
#define REF_B0 3u
#define REF_B1 4u
#define REF_B2 5u
#define REF_B3 7u
#define REF_FN 8u
#define REF_PIPE 9u
#define REF_SAMP 10u

static void put_pipeline(uint32_t ref, uint32_t pay_off, uint32_t fn) {
    uint8_t b[64]; memset(b, 0, sizeof b);
    uint32_t o = 16;
    b[o++] = 0x03; b[o++] = 0x00; b[o++] = 0x04; uint32_t v = 0x13; memcpy(b + o, &v, 4); o += 4;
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
static void wf(uint8_t *b, float v) { memcpy(b, &v, 4); }
static void rec(uint32_t tag, const void *pay, uint32_t n) { w32(g_seg + g_segn, tag); w32(g_seg + g_segn + 4, 8 + n); if (n) memcpy(g_seg + g_segn + 8, pay, n); g_segn += 8 + n; }

/* ---- half helpers (round to nearest even) ---- */
static uint16_t f2h_rne(float f) {
    uint32_t u; memcpy(&u, &f, 4);
    uint32_t s = (u >> 16) & 0x8000u, a = u & 0x7fffffffu;
    if (a >= 0x7f800000u) return (uint16_t)(s | 0x7c00u | (a > 0x7f800000u ? 0x200u : 0));
    if (a >= 0x477ff000u) return (uint16_t)(s | 0x7c00u);                       /* overflow -> inf (65520 and up) */
    if (a < 0x38800000u) {                                                      /* subnormal half or zero */
        if (a < 0x33000000u) return (uint16_t)s;
        uint32_t m = (a & 0x7fffffu) | 0x800000u; int sh = 126 - (int)(a >> 23);  /* 14..24 */
        uint32_t r = m >> sh, rem = m & ((1u << sh) - 1u), half = 1u << (sh - 1);
        if (rem > half || (rem == half && (r & 1u))) r++;
        return (uint16_t)(s | r);
    }
    uint32_t e = (a >> 23) - 112u, m = a & 0x7fffffu, r = (e << 10) | (m >> 13), rem = m & 0x1fffu;
    if (rem > 0x1000u || (rem == 0x1000u && (r & 1u))) r++;
    return (uint16_t)(s | r);
}
static float h2f(uint16_t h) {
    uint32_t s = (uint32_t)(h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 1023u; float f;
    if (!e) { f = (float)m / 1024.0f / 16384.0f; return (h & 0x8000u) ? -f : f; }
    uint32_t u = e == 31 ? s | 0x7f800000u | (m << 13) : s | ((e + 112u) << 23) | (m << 13);
    memcpy(&f, &u, 4); return f;
}
static uint16_t f2h_rtz(float f) { uint16_t h = f2h_rne(f); return fabsf(h2f(h)) > fabsf(f) ? (uint16_t)(h - 1u) : h; }   /* round toward zero, for finite non-negative f */
static int ulp_diff(uint16_t a, uint16_t b) {   /* distance in the ordered half number line; sign-magnitude -> monotone */
    int ia = (a & 0x8000) ? -(int)(a & 0x7fff) : (int)a, ib = (b & 0x8000) ? -(int)(b & 0x7fff) : (int)b;
    return abs(ia - ib);
}

#define TW 16
#define TH 8
/* guest pages: each plane is one page (16 x 8 x 8 B = 1 KiB) */
#define VPN_T0 20u
#define VPN_T1 22u
#define VPN_T2 24u
#define REF_T0 1u
#define REF_T1 2u
#define REF_T2 3u

/* test pattern: colour planes in half (exactly representable): r = (1 + x + 16 y) / 256 ; g = (400 - 3 (x + 16 y)) / 512 (1.5 .. 0.0) ; b = (x - 8)(y - 4) / 32 (negative and > 1 = extended range) ; a = 0.75 - y / 64 (must be dropped / replaced) */
static void colour(int x, int y, float c[4]) {
    c[0] = (float)(1 + x + 16 * y) / 256.0f; c[1] = (float)(400 - 3 * (x + 16 * y)) / 512.0f; c[2] = (float)((x - 8) * (y - 4)) / 32.0f; c[3] = 0.75f - (float)y / 64.0f;
}
static uint8_t acode(int x, int y) { return (uint8_t)((x * 17 + y * 3) & 255); }   /* covers 0 (x = 0, y = 0) and 255 (x = 15, y = 0) */
/* BlitOut source alpha floats: unorm-exact codes plus out-of-range values (1.5 and -0.25 clamp to 255 / 0 on an R8Unorm store) */
static float out_alpha(int x, int y) { if (x == 3 && y == 2) return 1.5f; if (x == 4 && y == 2) return -0.25f; return (float)acode(x, y) / 255.0f; }
static uint8_t out_alpha_code(int x, int y) { if (x == 3 && y == 2) return 255; if (x == 4 && y == 2) return 0; return acode(x, y); }

typedef enum { K_IN, K_OUT } kern_t;
typedef struct { const char *name; kern_t k; uint32_t aplane_fmt; /* In: srcAlpha format; Out: dstAlpha format (10 R8Unorm, 1 A8Unorm, 115 RGBA16Float) */ int a8_semantics; } case_t;

static int run_case(const case_t *cs, bool *skipped) {
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    size_t ln = 0; uint8_t *lib = slurp("default.metallib", &ln);
    if (!lib) { *skipped = true; return 0; }
    if (cs->k == K_OUT) {   /* make BlitInRGB (first kernel) a non-kernel in the guest copy so the resolver takes BlitOutRGB: flip the first TYPE tag's stage byte 2 -> 0 */
        size_t i; for (i = 0; i + 7 < ln; i++) if (!memcmp(lib + i, "TYPE", 4) && lib[i + 4] == 1 && lib[i + 5] == 0 && lib[i + 6] == 2) { lib[i + 6] = 0; break; }
        if (i + 7 >= ln) { printf("  FAIL: no TYPE tag found to patch\n"); return 1; }
    }
    put_function(REF_FN, 0x300, 6u, lib, ln);
    put_pipeline(REF_PIPE, 0x400, REF_FN);
    uint32_t fmt[3], bpp[3]; uint32_t vpn[3] = { VPN_T0, VPN_T1, VPN_T2 }, ref[3] = { REF_T0, REF_T1, REF_T2 };
    if (cs->k == K_IN) { fmt[0] = 115; bpp[0] = 8; fmt[1] = cs->aplane_fmt; bpp[1] = cs->aplane_fmt == 115 ? 8 : 1; fmt[2] = 115; bpp[2] = 8; }
    else { fmt[0] = 115; bpp[0] = 8; fmt[1] = 115; bpp[1] = 8; fmt[2] = cs->aplane_fmt; bpp[2] = cs->aplane_fmt == 115 ? 8 : 1; }
    for (int i = 0; i < 3; i++) put_texture(ref[i], 0x000 + 0x100 * (uint32_t)i, TW, TH, fmt[i], bpp[i], TW * bpp[i], vpn[i]);
    /* inputs */
    uint8_t img[TW * TH * 8];
    if (cs->k == K_IN) {
        for (int y = 0; y < TH; y++) for (int x = 0; x < TW; x++) { float c[4]; colour(x, y, c); uint16_t h[4]; for (int i = 0; i < 4; i++) h[i] = f2h_rne(c[i]); memcpy(img + ((size_t)y * TW + x) * 8, h, 8); }
        va_write((uint64_t)VPN_T0 << 14, img, TW * TH * 8);
        if (cs->aplane_fmt == 115) { for (int y = 0; y < TH; y++) for (int x = 0; x < TW; x++) { uint16_t h[4] = { f2h_rne(0.25f), 0, 0, f2h_rne((float)acode(x, y) / 255.0f) }; memcpy(img + ((size_t)y * TW + x) * 8, h, 8); } va_write((uint64_t)VPN_T1 << 14, img, TW * TH * 8); }
        else { for (int y = 0; y < TH; y++) for (int x = 0; x < TW; x++) img[y * TW + x] = acode(x, y); va_write((uint64_t)VPN_T1 << 14, img, TW * TH); }
    } else {
        for (int y = 0; y < TH; y++) for (int x = 0; x < TW; x++) { float c[4]; colour(x, y, c); c[3] = out_alpha(x, y); uint16_t h[4]; for (int i = 0; i < 4; i++) h[i] = f2h_rne(c[i]); memcpy(img + ((size_t)y * TW + x) * 8, h, 8); }
        va_write((uint64_t)VPN_T0 << 14, img, TW * TH * 8);
    }
    { uint8_t sent[TW * TH * 8]; memset(sent, 0xA5, sizeof sent); for (int i = 0; i < 3; i++) if ((cs->k == K_IN && i == 2) || (cs->k == K_OUT && i >= 1)) va_write((uint64_t)vpn[i] << 14, sent, TW * TH * bpp[i]); }
    g_segn = 8;
    { uint32_t r = REF_PIPE; rec(208, &r, 4); }
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t r[8 + 12 * 3]; w32(r, 0); w32(r + 4, 3); for (int i = 0; i < 3; i++) w32(r + 8 + 4 * i, ref[i]); rec(206, r, 8 + 12); }
    { uint8_t r[48] = {0}; w64(r, TW / 8); w64(r + 8, TH / 8); w64(r + 16, 1); w64(r + 24, 8); w64(r + 32, 8); w64(r + 40, 1); rec(200, r, 48); }   /* 2 x 1 groups of 8 x 8 threads = exactly 16 x 8 */
    w32(g_seg, g_segn); w32(g_seg + 4, 1); va_write(VA_CMD, g_seg, g_segn);
    {   /* exec: textures upload (1), the written ones also GPU-wrote (2) and write back (4) */
        uint32_t fl[3]; for (int i = 0; i < 3; i++) fl[i] = ((cs->k == K_IN && i == 2) || (cs->k == K_OUT && i >= 1)) ? (1 | 2 | 4) : 1;
        uint32_t w[3 + 6 + 4], n = 0; w[n++] = 1; w[n++] = 3; w[n++] = 1;
        for (int i = 0; i < 3; i++) w[n++] = ref[i], w[n++] = fl[i];
        uint64_t off = VA_CMD, l = g_segn; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
        uint64_t v0 = lagfx_vk_validation_msg_count;
        submit(p, 0x43, 0, w, n);
        __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
        int rc = 0;
        if (C->dispatches != 1) { printf("  FAIL: dispatches=%llu tex_binds=%llu simg_binds=%llu skip_unbound=%llu skip_tex=%llu skip_desc=%llu skip_local=%llu\n", (unsigned long long)C->dispatches, (unsigned long long)C->tex_binds, (unsigned long long)C->simg_binds, (unsigned long long)C->skip_unbound, (unsigned long long)C->skip_tex, (unsigned long long)C->skip_desc, (unsigned long long)C->skip_local); rc = 1; }
        if (lagfx_vk_validation_msg_count - v0) { printf("  FAIL: %llu validation message(s)\n", (unsigned long long)(lagfx_vk_validation_msg_count - v0)); rc = 1; }
        /* compare */
        unsigned n_rtz = 0, n_ulp1 = 0, n_color_bad = 0, n_alpha_bad = 0, n_stray = 0, shown = 0, n_ok = 0; int max_ulp_a = 0, max_ulp_c = 0, max_code = 0;
        const uint8_t *o[3]; for (int i = 0; i < 3; i++) o[i] = g_mem + ((uint64_t)(DATA_PFN0 + vpn[i]) << 14);
        for (int y = 0; y < TH; y++) for (int x = 0; x < TW; x++) {
            float c[4]; colour(x, y, c);
            uint16_t wantc[4] = { f2h_rne(c[0]), f2h_rne(c[1]), f2h_rne(c[2]), 0 }, gotc[4]; bool pix_ok = true;
            if (cs->k == K_IN) {
                memcpy(gotc, o[2] + ((size_t)y * TW + x) * 8, 8);
                /* alpha plane read value: R8Unorm (r = a), A8Unorm (r = 0, Metal reads (0,0,0,a)), RGBA16F row (r = the code/255 half) */
                wantc[3] = cs->a8_semantics ? 0 : f2h_rne((float)acode(x, y) / 255.0f);
                if (cs->aplane_fmt == 115) wantc[3] = f2h_rne(0.25f);   /* the RGBA16 'alpha' plane stores 0.25 in .r */
                if (getenv("LAGFX_TEST_MUTATION")) wantc[3] = f2h_rne(c[3]);   /* mutation: model takes the alpha from the colour plane -> every case must differ */
                for (int i = 0; i < 3; i++) { int d = ulp_diff(gotc[i], wantc[i]); if (d > max_ulp_c) max_ulp_c = d; if (d) { n_color_bad++; pix_ok = false; } }
                int d = ulp_diff(gotc[3], wantc[3]); if (d == 1) n_ulp1++; if (cs->aplane_fmt == 10 && gotc[3] == f2h_rtz((float)acode(x, y) / 255.0f)) n_rtz++; if (d > max_ulp_a) max_ulp_a = d; if (d > 1) { n_alpha_bad++; pix_ok = false; }
                if (!pix_ok && shown++ < 6) printf("  (%2d,%d): got %04x %04x %04x %04x want %04x %04x %04x %04x\n", x, y, gotc[0], gotc[1], gotc[2], gotc[3], wantc[0], wantc[1], wantc[2], wantc[3]);
            } else {
                memcpy(gotc, o[1] + ((size_t)y * TW + x) * 8, 8);
                for (int i = 0; i < 4; i++) { int d = ulp_diff(gotc[i], wantc[i]); if (d > max_ulp_c) max_ulp_c = d; if (d) { n_color_bad++; pix_ok = false; } }
                if (cs->aplane_fmt == 115) {   /* dstAlpha RGBA16F: (a, a, a, a) with a = the half of the source alpha */
                    uint16_t ga[4]; memcpy(ga, o[2] + ((size_t)y * TW + x) * 8, 8); uint16_t wa = f2h_rne(out_alpha(x, y));
                    for (int i = 0; i < 4; i++) { int d = ulp_diff(ga[i], wa); if (d > max_ulp_a) max_ulp_a = d; if (d) { n_alpha_bad++; pix_ok = false; } }
                } else {                       /* dstAlpha R8Unorm / A8Unorm: the stored unorm8 code (clamped) */
                    int got = o[2][y * TW + x], want = out_alpha_code(x, y), d = abs(got - want); if (d > max_code) max_code = d; if (d) { n_alpha_bad++; pix_ok = false; if (shown++ < 6) printf("  (%2d,%d): dstAlpha code got %d want %d\n", x, y, got, want); }
                }
                if (!pix_ok && shown < 6 && n_color_bad) { shown++; printf("  (%2d,%d): dstColor got %04x %04x %04x %04x want %04x %04x %04x %04x\n", x, y, gotc[0], gotc[1], gotc[2], gotc[3], wantc[0], wantc[1], wantc[2], wantc[3]); }
            }
            if (pix_ok) n_ok++;
        }
        (void)n_stray;
        printf("  %-52s pixels %3d: SAME %3u, DIFFERS %3u | colour mismatches %u (max %d ulp), alpha mismatches %u (max %d ulp, %u pixels at exactly 1 ulp / %d code)\n", cs->name, TW * TH, n_ok, (unsigned)(TW * TH) - n_ok, n_color_bad, max_ulp_c, n_alpha_bad, max_ulp_a, n_ulp1, max_code);
        if (cs->k == K_IN && cs->aplane_fmt == 10) printf("    alpha channel equals the float->half round-TOWARD-ZERO value (instead of round-to-nearest-even) in %u of %d pixels\n", n_rtz, TW * TH);
        if (n_ok != TW * TH) rc = 1;
        pfree(p); free(lib);
        return rc;
    }
}

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    puts("SKIP: built without Vulkan"); return 77;
#else
    (void)wf; (void)put_buffer_object;
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    if (!slurp("default.metallib", &(size_t){0})) { puts("SKIP: fixture default.metallib missing"); return 77; }
    static const case_t cases[] = {
        { "BlitIn : RGBA16F colour + R8Unorm alpha -> RGBA16F", K_IN, 10, 0 },
        { "BlitIn : RGBA16F colour + RGBA16F plane (.r) -> RGBA16F", K_IN, 115, 0 },
        { "BlitIn : alpha plane A8Unorm (reads (0,0,0,a)) -> alpha 0", K_IN, 1, 1 },
        { "BlitOut: RGBA16F -> RGBA16F colour + R8Unorm alpha", K_OUT, 10, 0 },
        { "BlitOut: RGBA16F -> RGBA16F colour + RGBA16F alpha", K_OUT, 115, 0 },
        { "BlitOut: RGBA16F -> RGBA16F colour + A8Unorm alpha", K_OUT, 1, 0 },
    };
    int rc = 0; bool skipped = false;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int r = run_case(&cases[i], &skipped);
        if (skipped) { puts("SKIP: fixture missing"); return 77; }
        if (r) printf("  ^ CASE DIFFERS: %s\n", cases[i].name);
        rc |= r;
    }
    puts(rc ? "FAIL: at least one case differs from the AIR-derived C model (see above)" : "PASS: every pixel of every case equals the AIR-derived C model (model-derived, NOT an Apple measurement)");
    return rc;
#endif
}
