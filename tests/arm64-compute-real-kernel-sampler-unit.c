/* The REAL guest compute kernel of the S23 run (VTMTSComputeFunction, fixtures/real_vtmts_compute_s23.metallib) with NON-UNIFORM source textures and the runtime sampler table
 * (dispatch tag 204) applied: a synthetic guest issues set pipeline (208) / set buffers (203) / sampler table (204 -> a serialized tag-3 sampler object) / texture table (206) /
 * dispatch (200 or 202); the writable RGBA32Uint texture is read back from the guest pages (exec flag 0x04) and EVERY texel of it is compared with an independent CPU reference
 * derived from the kernel AIR (llvm-dis of the bitcode at 308 + 20 in the metallib wrapper):
 *   thread gid = (gx, gy): fx = 4 gx, fy = 2 gy, p0 = (fx a + tx + fy c, fx b + ty + fy d) (buffer 0, src[0].affine {a,b,c,d,tx,ty} at byte 32); row 0 samples p0 + k (a, b), row 1 samples
 *   p0 + (c, d) + k (a, b), k = 0..3, each sample = sample(tex, runtime sampler inSmp0, coord) (half4); v = (g, b - .5, r - .5); rgb = (v0 + 1.7725 v1, v0 - .3438 v1 - .7139 v2,
 *   v0 + 1.4023 v2), alpha 1, unorm4x8-packed; the four packed words of a row are the texel (x, y) = (dst.offset.x / 4 + gx, dst.offset.y + 2 gy + row) of dst, written only when
 *   left <= x <= right and top <= y <= bottom (buffer 1, TextureExtents[1], floats converted to u32).
 * The reference models the sampler state word the guest put into the sampler object: coordinate mode (bit 31 normalized / unnormalized texel coordinates), min / mag filter
 * (nearest / linear), address mode S / T (clamp to edge / repeat / mirrored repeat). Every layout (204 table, serialized sampler object, state word) is ASSUMED, see
 * src/protocol/arm64_compute.c and arm64_sampler.h: this test pins the executor to those assumptions, it is NOT a device verification.
 * Strict: a mismatch of any texel fails the test (tolerance +-3 per unorm8 byte only for the kernel's half-float colour math, the sample itself is quantised to half like the kernel does).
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

static uint16_t f2h(float f) {
    union { float f; uint32_t u; } v = { f };
    uint32_t s = (v.u >> 16) & 0x8000u; int e = (int)((v.u >> 23) & 0xff) - 127 + 15; uint32_t m = v.u & 0x7fffffu;
    if (f == 0.0f) return (uint16_t)s;
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}
/* a serialized pipeline: {0x33, size, ref, length, tokens}; the kernel is named by a `01 04 <function ref>` token (as in the device dump) */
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
static void exec_compute(lagfx_protocol_t *p, uint32_t task, uint32_t len) {
    const uint32_t ents[][2] = { { REF_SRC, 1 }, { REF_DST, 1 | 2 | 4 }, { REF_B0, 1 }, { REF_B1, 1 }, { REF_B2, 1 }, { REF_B3, 1 } };   /* dst: upload (sentinel), GPU wrote, write back */
    uint32_t w[3 + 2 * 6 + 4], n = 0, ne = sizeof ents / sizeof ents[0];
    w[n++] = task; w[n++] = ne; w[n++] = 1;
    for (uint32_t i = 0; i < ne; i++) w[n++] = ents[i][0], w[n++] = ents[i][1];
    uint64_t off = VA_CMD, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}

/* the kernel's colour math in float (the AIR uses half; compared with a tolerance): v = (g, b - .5, r - .5); rgba = (dot(v,(1,1.7725,0)), dot(v,(1,-.3438,-.7139)), dot(v,(1,0,1.4023)), 1) */
static uint32_t ref_pack(float r, float g, float b) {
    float v0 = g, v1 = b - 0.5f, v2 = r - 0.5f;
    float c[4] = { v0 + 1.7725f * v1, v0 - 0.3438f * v1 - 0.7139f * v2, v0 + 1.4023f * v2, 1.0f };
    uint32_t p = 0;
    for (int i = 0; i < 4; i++) { float s = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i]; p |= (uint32_t)(s * 255.0f + 0.5f) << (8 * i); }
    return p;
}
static bool pack_close(uint32_t a, uint32_t b) {
    for (int i = 0; i < 4; i++) { int d = (int)((a >> (8 * i)) & 0xff) - (int)((b >> (8 * i)) & 0xff); if (d < -3 || d > 3) return false; }
    return true;
}
static bool spv_has_op(const uint8_t *spv, size_t n, uint32_t opc) {
    for (size_t w = 5; w < n / 4;) { uint32_t ins = lagfx_le32(spv + 4 * w), op = ins & 0xffffu, wc = ins >> 16; if (!wc) return false; if (op == opc) return true; w += wc; }
    return false;
}

/* ---- reference ---- */
static float h2f(uint16_t h) {
    uint32_t s = (uint32_t)(h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 1023u, u;
    if (!e) { if (!m) u = s; else { float f = (float)m / 1024.0f / 16384.0f; return (h & 0x8000u) ? -f : f; } }
    else u = s | ((e + 112u) << 23) | (m << 13);
    float f; memcpy(&f, &u, 4); return f;
}
static float qh(float f) { return h2f(f2h(f)); }   /* values here are non-negative and of few significant bits: truncation == rounding */
enum { P_GRAD, P_CHECK, P_SINGLE, P_BORDER, P_HASH };
static float pat(int kind, int x, int y, int ch, int W, int H) {
    switch (kind) {
    case P_GRAD: return ch == 0 ? (float)((x * 4) & 63) / 64.0f : ch == 1 ? (float)((y * 4) & 63) / 64.0f : (float)(((x + y) * 8) & 63) / 64.0f;
    case P_CHECK: return ch == 0 ? (((x + y) & 1) ? 1.0f : 0.0f) : ch == 1 ? ((((x >> 1) + (y >> 1)) & 1) ? 0.75f : 0.25f) : ((x & 1) ? 0.5f : 0.125f);
    case P_SINGLE: return (x == 5 && y == 9) ? 1.0f : 0.0625f * (float)(ch + 1);
    case P_BORDER: {
        bool l = x == 0, r = x == W - 1, t = y == 0, b = y == H - 1;
        static const float interior[3] = { 0.25f, 0.25f, 0.25f }, L[3] = { 1, 0, 0 }, R[3] = { 0, 1, 0 }, T[3] = { 0, 0, 1 }, B[3] = { 1, 1, 0 },
                           TL[3] = { 1, 1, 1 }, TR[3] = { 0.5f, 0, 0.5f }, BL[3] = { 0, 0.5f, 0.5f }, BR[3] = { 0.75f, 0.75f, 0 };
        const float *c = l && t ? TL : r && t ? TR : l && b ? BL : r && b ? BR : l ? L : r ? R : t ? T : b ? B : interior;
        if (l || r || t || b) return c[ch];
        return interior[ch] + ((x == 3 && y == 4) ? 0.5f : 0.0f);
    }
    default: return (float)((x * 7 + (x >> 6) * 5 + y * 13 + ch * 29) & 63) / 64.0f;
    }
}
static int addr_idx(long i, long n, int mode) {   /* mode: 0 clamp to edge, 2 repeat, 3 mirrored repeat */
    if (mode == 2) return (int)(((i % n) + n) % n);
    if (mode == 3) { long m = ((i % (2 * n)) + 2 * n) % (2 * n); return (int)(m < n ? m : 2 * n - 1 - m); }
    return (int)(i < 0 ? 0 : i >= n ? n - 1 : i);
}
typedef struct { int pat; int W, H; uint32_t state; } rsrc_t;
static void ref_sample(const rsrc_t *s, float u, float v, float out[3]) {
    bool norm = (s->state >> 31) != 0; int lin = (int)(s->state & 3u) != 0, mS = (int)((s->state >> 8) & 7u), mT = (int)((s->state >> 12) & 7u);
    double tx = norm ? (double)u * s->W : (double)u, ty = norm ? (double)v * s->H : (double)v;
    if (!norm) mS = mT = 0;
    if (!lin) {
        int ix = addr_idx((long)floor(tx), s->W, mS), iy = addr_idx((long)floor(ty), s->H, mT);
        for (int c = 0; c < 3; c++) out[c] = qh(pat(s->pat, ix, iy, c, s->W, s->H));
        return;
    }
    double fx = tx - 0.5, fy = ty - 0.5; long x0 = (long)floor(fx), y0 = (long)floor(fy); double wx = fx - (double)x0, wy = fy - (double)y0;
    int xa = addr_idx(x0, s->W, mS), xb = addr_idx(x0 + 1, s->W, mS), ya = addr_idx(y0, s->H, mT), yb = addr_idx(y0 + 1, s->H, mT);
    for (int c = 0; c < 3; c++) {
        double t00 = pat(s->pat, xa, ya, c, s->W, s->H), t10 = pat(s->pat, xb, ya, c, s->W, s->H), t01 = pat(s->pat, xa, yb, c, s->W, s->H), t11 = pat(s->pat, xb, yb, c, s->W, s->H);
        out[c] = qh((float)((1 - wx) * (1 - wy) * t00 + wx * (1 - wy) * t10 + (1 - wx) * wy * t01 + wx * wy * t11));
    }
}
/* one output texel (x, y) of the kernel for thread (gx, gy) row r: four packed words */
static void ref_texel(const rsrc_t *s, float a, float b, float c, float d, float tx, float ty, uint32_t gx, uint32_t gy, int r, uint32_t w[4]) {
    float fx = (float)(gx * 4u), fy = (float)(gy * 2u);
    float u = (fx * a + tx) + fy * c, v = (fx * b + ty) + fy * d;
    if (r) u += c, v += d;
    for (int k = 0; k < 4; k++) {
        float sm[3]; ref_sample(s, u, v, sm);
        w[k] = ref_pack(sm[0], sm[1], sm[2]);
        u += a, v += b;
    }
}

typedef struct {
    const char *name; int pat; uint32_t sw, sh, pitch;      /* source texture (pitch 0 = tight) */
    uint32_t state;                                         /* the sampler state word of the guest's sampler object (arm64_sampler.h) */
    float a, b, c, d, tx, ty;                               /* src[0].affine */
    uint32_t dw, dh; int offx; uint32_t L, T, R, B;         /* dst texture, dst.offset.x, extents */
    uint32_t gxg, gyg; bool threads; uint32_t thr[2];       /* dispatchThreadgroups grid of 32x32 groups, or dispatchThreads thr[0] x thr[1] */
    bool refused;                                           /* the executor must refuse the dispatch (nothing written, skip_nonuniform) */
    bool bad_sampler;                                       /* the table names an object that is no sampler: the default sampler is used (linear, clamp, normalized) and counted */
} case_t;

#define ST(norm, filt, s, t) ((norm ? 0x84000000u : 0x04000000u) | (uint32_t)(filt) | (uint32_t)(filt) << 2 | (uint32_t)(s) << 8 | (uint32_t)(t) << 12)
#define NEAR 0
#define LIN 1
#define CLAMP 0
#define REPEAT 2
#define MIRROR 3

#pragma GCC diagnostic ignored "-Woverride-init"
static int run_case(const case_t *k, bool *skipped) {
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    size_t ln = 0; static uint8_t *lib; if (!lib) lib = slurp("real_vtmts_compute_s23.metallib", &ln); else ln = 14180;
    if (!lib) { *skipped = true; return 0; }
    const uint32_t pitch = k->pitch ? k->pitch : k->sw * 8u;
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_pipeline(REF_PIPE, 0x400, REF_FN);
    put_texture(REF_SRC, 0x000, k->sw, k->sh, 115 /* RGBA16Float */, 8, pitch, VPN_SRC);
    put_texture(REF_DST, 0x100, k->dw, k->dh, 123 /* RGBA32Uint */, 16, k->dw * 16u, VPN_DST);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    { /* the sampler object: serialized entry, payload {u32 tag 3, u32 size 36, u32 ref, u32 state, u32 flags, f32 lod min, f32 lod max, pad} (arm64_sampler.h) */
        uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, k->state); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
        if (k->bad_sampler) w32(so, 0x77);
        va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500);
    }
    /* source texels (RGBA16F, row pitch `pitch`; the padding bytes hold a poison pattern that must never be sampled) */
    { uint8_t *sb = malloc((size_t)pitch * k->sh); memset(sb, 0x3c, (size_t)pitch * k->sh);
      for (uint32_t y = 0; y < k->sh; y++) for (uint32_t x = 0; x < k->sw; x++) {
          uint16_t px[4] = { f2h(pat(k->pat, (int)x, (int)y, 0, (int)k->sw, (int)k->sh)), f2h(pat(k->pat, (int)x, (int)y, 1, (int)k->sw, (int)k->sh)), f2h(pat(k->pat, (int)x, (int)y, 2, (int)k->sw, (int)k->sh)), f2h(1.0f) };
          memcpy(sb + (size_t)y * pitch + (size_t)x * 8u, px, 8);
      }
      va_write((uint64_t)VPN_SRC << 14, sb, pitch * k->sh); free(sb); }
    { size_t dn = (size_t)k->dw * k->dh * 16u; uint8_t *sent = malloc(dn); memset(sent, 0xA5, dn); va_write((uint64_t)VPN_DST << 14, sent, (uint32_t)dn); free(sent); }
    uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
    w32(b0 + 0, k->dw); w32(b0 + 4, k->dh); w32(b0 + 8, (uint32_t)k->offx); w32(b0 + 12, 0);
    wf(b0 + 32 + 0, k->a); wf(b0 + 32 + 4, k->b); wf(b0 + 32 + 8, k->c); wf(b0 + 32 + 12, k->d); wf(b0 + 32 + 16, k->tx); wf(b0 + 32 + 20, k->ty);
    wf(b1 + 16, (float)k->L); wf(b1 + 20, (float)k->T); wf(b1 + 24, (float)k->R); wf(b1 + 28, (float)k->B);
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);

    g_segn = 8;
    { uint32_t ref = REF_PIPE; rec(208, &ref, 4); }
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t r[8 + 48]; w32(r, 0); w32(r + 4, 4); const uint32_t refs[4] = { REF_B0, REF_B1, REF_B2, REF_B3 };
      for (int i = 0; i < 4; i++) w32(r + 8 + 12 * i, refs[i]), w64(r + 12 + 12 * i, 0); rec(203, r, sizeof r); }
    { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SAMP); rec(204, r, 12); }
    { uint8_t r[16]; w32(r, 0); w32(r + 4, 2); w32(r + 8, REF_SRC); w32(r + 12, REF_DST); rec(206, r, 16); }
    { uint8_t r[48] = {0};
      if (k->threads) { w64(r, k->thr[0]); w64(r + 8, k->thr[1]); w64(r + 16, 1); }
      else { w64(r, k->gxg); w64(r + 8, k->gyg); w64(r + 16, 1); }
      w64(r + 24, 32); w64(r + 32, 32); w64(r + 40, 1); rec(k->threads ? 202 : 200, r, 48); }
    w32(g_seg, g_segn); w32(g_seg + 4, 1); va_write(VA_CMD, g_seg, g_segn);
    lagfx_a64_cmp_sampler_stats_reset();
    uint64_t v0 = lagfx_vk_validation_msg_count;
    exec_compute(p, 1, g_segn);
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    const lagfx_a64_cmp_sampler_stats_t *S = lagfx_a64_cmp_sampler_stats();
    int rc = 0;
    uint64_t vm = lagfx_vk_validation_msg_count - v0;
    if (k->refused) { if (C->dispatches != 0 || C->skip_nonuniform != 1) { printf("  FAIL: expected the dispatch refused (skip_nonuniform=1), got dispatches=%llu skip_nonuniform=%llu\n", (unsigned long long)C->dispatches, (unsigned long long)C->skip_nonuniform); rc = 1; } }
    else if (C->dispatches != 1 || C->tex_binds != 1 || C->simg_binds != 1) { printf("  FAIL: dispatches=%llu tex_binds=%llu simg_binds=%llu skip_unbound=%llu skip_tex=%llu skip_desc=%llu skip_local=%llu\n", (unsigned long long)C->dispatches, (unsigned long long)C->tex_binds, (unsigned long long)C->simg_binds, (unsigned long long)C->skip_unbound, (unsigned long long)C->skip_tex, (unsigned long long)C->skip_desc, (unsigned long long)C->skip_local); rc = 1; }
    if (k->refused) { /* nothing was bound */ }
    else if (k->bad_sampler ? S->default_unreadable < 1u : (S->table_binds < 1u || S->default_unreadable || S->cache_full)) { printf("  FAIL: sampler table stats table_binds=%u created=%u unnorm=%u default_unset=%u default_unreadable=%u\n", S->table_binds, S->samplers_created, S->unnormalized, S->default_unset, S->default_unreadable); rc = 1; }
    if (!k->refused && !k->bad_sampler && ((k->state >> 31) == 0) != (S->unnormalized == 1u)) { printf("  FAIL: unnormalized sampler count %u does not match the state word 0x%08x\n", S->unnormalized, k->state); rc = 1; }
    if (vm) { printf("  FAIL: %llu validation message(s)\n", (unsigned long long)vm); rc = 1; }

    const uint32_t state = k->bad_sampler ? ST(1, LIN, CLAMP, CLAMP) : k->state;
    rsrc_t rs = { k->pat, (int)k->sw, (int)k->sh, state };
    const uint8_t *out = g_mem + ((uint64_t)(DATA_PFN0 + VPN_DST) << 14);
    uint32_t gw = k->threads ? k->thr[0] : k->gxg * 32u, gh = k->threads ? k->thr[1] : k->gyg * 32u;
    unsigned nexp = 0, nbad = 0, nsent_ok = 0, nsent_bad = 0, shown = 0, maxd = 0;
    for (uint32_t y = 0; y < k->dh; y++) for (uint32_t x = 0; x < k->dw; x++) {
        const uint8_t *t = out + ((size_t)y * k->dw + x) * 16; uint32_t px[4]; memcpy(px, t, 16);
        bool is_sent = true; for (int i = 0; i < 16; i++) if (t[i] != 0xA5) is_sent = false;
        long gxl = (long)x - k->offx / 4; uint32_t gy = y / 2;
        bool thread = !k->refused && gxl >= 0 && (uint32_t)gxl < gw && gy < gh;
        bool inside = thread && x >= k->L && x <= k->R && y >= k->T && y <= k->B;
        if (inside) {
            uint32_t want[4]; nexp++;
            ref_texel(&rs, k->a, k->b, k->c, k->d, k->tx, k->ty, (uint32_t)gxl, gy, (int)(y & 1), want);
            bool ok = true;
            for (int i = 0; i < 4; i++) {
                if (!pack_close(px[i], want[i])) ok = false;
                for (int q = 0; q < 4; q++) { int df = (int)((px[i] >> (8 * q)) & 0xff) - (int)((want[i] >> (8 * q)) & 0xff); if (df < 0) df = -df; if ((unsigned)df > maxd) maxd = (unsigned)df; }
            }
            if (ok) nsent_ok++; else { nbad++; if (shown++ < 4) printf("  texel (%u,%u): got %08x %08x %08x %08x want %08x %08x %08x %08x\n", x, y, px[0], px[1], px[2], px[3], want[0], want[1], want[2], want[3]); }
        } else if (!is_sent) nsent_bad++;
    }
    printf("  %-58s expected texels %5u: match %5u wrong %u, stray writes %u, max byte diff %u%s\n", k->name, nexp, nsent_ok, nbad, nsent_bad, maxd, "");
    if (!k->refused && !nexp) { printf("  FAIL: test region empty\n"); rc = 1; }
    if (nbad) { printf("  FAIL: %u texel(s) differ from the CPU reference\n", nbad); rc = 1; }
    if (nsent_bad) { printf("  FAIL: %u texel(s) outside the written region were modified\n", nsent_bad); rc = 1; }
    pfree(p);
    return rc;
}

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    puts("SKIP: built without Vulkan"); return 77;
#else
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    if (!slurp("real_vtmts_compute_s23.metallib", &(size_t){0})) { puts("SKIP: fixture real_vtmts_compute_s23.metallib missing"); return 77; }
    /* 16x16 source, 1:1 mapping: u = (4 gx + k + .5) / 16 (texel centres), v = (2 gy + r + .5) / 16 */
    const float U = 1.0f / 16.0f, H0 = 0.5f / 16.0f;
#define BASE(nm, pt, stt) .name = nm, .pat = pt, .sw = 16, .sh = 16, .state = stt, .a = U, .b = 0, .c = 0, .d = U, .tx = H0, .ty = H0, .dw = 40, .dh = 64, .offx = 8, .L = 2, .T = 4, .R = 29, .B = 57, .gxg = 1, .gyg = 1
    static const case_t cases[] = {
        /* normalized coordinates, nearest, non-uniform sources, 1 group (x 2..33 are written inside the extents 2..29 x 4..57) */
        { BASE("norm nearest clamp, x/y gradient", P_GRAD, ST(1, NEAR, CLAMP, CLAMP)) },
        { BASE("norm nearest clamp, checkerboard", P_CHECK, ST(1, NEAR, CLAMP, CLAMP)) },
        { BASE("norm nearest clamp, single bright pixel (5,9)", P_SINGLE, ST(1, NEAR, CLAMP, CLAMP)) },
        { BASE("norm nearest clamp, border ring values", P_BORDER, ST(1, NEAR, CLAMP, CLAMP)) },
        /* zoom (a = d = 1/32) with an offset that starts outside [0,1]: clamp, repeat, mirrored repeat on every pattern that has structure at the edges */
        { BASE("norm nearest clamp, zoom x2 shifted outside (border)", P_BORDER, ST(1, NEAR, CLAMP, CLAMP)), .a = 1.0f / 32, .d = 1.0f / 32, .tx = -0.1875f + 1.0f / 64, .ty = -0.1875f + 1.0f / 64 },
        { BASE("norm nearest repeat, border ring (wraps 8x)", P_BORDER, ST(1, NEAR, REPEAT, REPEAT)), .tx = -2.5f / 16, .ty = -2.5f / 16 },
        { BASE("norm nearest mirror, border ring (8x)", P_BORDER, ST(1, NEAR, MIRROR, MIRROR)), .tx = -2.5f / 16, .ty = -2.5f / 16 },
        { BASE("norm nearest repeat S / clamp T, hash", P_HASH, ST(1, NEAR, REPEAT, CLAMP)), .tx = -3.5f / 16, .ty = -3.5f / 16 },
        { BASE("norm nearest clamp S / mirror T, gradient", P_GRAD, ST(1, NEAR, CLAMP, MIRROR)), .tx = -3.5f / 16, .ty = -3.5f / 16 },
        /* rotation / skew: b, c != 0 */
        { BASE("norm nearest repeat, affine with b, c != 0, hash", P_HASH, ST(1, NEAR, REPEAT, REPEAT)), .a = 1.0f / 16, .b = 1.0f / 32, .c = -1.0f / 32, .d = 1.0f / 16, .tx = 0.5f / 16, .ty = 0.5f / 16 },
        /* linear: fractional positions (weights 1/4, 3/4) */
        { BASE("norm linear clamp, gradient (frac .25)", P_GRAD, ST(1, LIN, CLAMP, CLAMP)), .tx = 0.25f / 16, .ty = 0.25f / 16 },
        { BASE("norm linear clamp, checkerboard (frac .5)", P_CHECK, ST(1, LIN, CLAMP, CLAMP)), .tx = 1.0f / 16, .ty = 1.0f / 16 },
        { BASE("norm linear clamp, single bright pixel (frac .5)", P_SINGLE, ST(1, LIN, CLAMP, CLAMP)), .tx = 1.0f / 16, .ty = 1.0f / 16 },
        { BASE("norm linear repeat, border ring (frac .25, wraps)", P_BORDER, ST(1, LIN, REPEAT, REPEAT)), .tx = -2.75f / 16, .ty = -2.75f / 16 },
        { BASE("norm linear mirror, border ring (frac .25)", P_BORDER, ST(1, LIN, MIRROR, MIRROR)), .tx = -2.75f / 16, .ty = -2.75f / 16 },
        { BASE("norm linear clamp, border ring (frac .25, beyond edges)", P_BORDER, ST(1, LIN, CLAMP, CLAMP)), .tx = -2.75f / 16, .ty = -2.75f / 16 },
        /* unnormalized (pixel) coordinates: texel units, clamp addressing only (Vulkan) */
        { BASE("pixel nearest clamp, gradient (texel centres)", P_GRAD, ST(0, NEAR, CLAMP, CLAMP)), .a = 1, .d = 1, .tx = 0.5f, .ty = 0.5f },
        { BASE("pixel nearest clamp, checkerboard (beyond edges)", P_CHECK, ST(0, NEAR, CLAMP, CLAMP)), .a = 0.25f, .d = 0.25f, .tx = -3.5f, .ty = -3.5f },
        { BASE("pixel nearest clamp, single bright pixel", P_SINGLE, ST(0, NEAR, CLAMP, CLAMP)), .a = 0.25f, .d = 0.25f, .tx = 0.5f, .ty = 0.5f },
        { BASE("pixel nearest clamp, border ring (zoom out)", P_BORDER, ST(0, NEAR, CLAMP, CLAMP)), .a = 0.5f, .d = 0.5f, .tx = -2.75f, .ty = -2.75f },
        { BASE("pixel linear clamp, gradient (frac .25)", P_GRAD, ST(0, LIN, CLAMP, CLAMP)), .a = 0.5f, .d = 0.5f, .tx = 0.25f, .ty = 0.25f },
        /* the dispatch is larger than the extents: threads outside write nothing */
        { BASE("dispatch 2x2 groups (64x64 threads) > extents + dst, hash", P_HASH, ST(1, NEAR, REPEAT, REPEAT)), .gxg = 2, .gyg = 2 },
        { BASE("dispatchThreads 64x32 (uniform) > extents, checker", P_CHECK, ST(1, NEAR, CLAMP, CLAMP)), .threads = true, .thr = { 64, 32 } },
        { BASE("dispatchThreads 48x32 (non-uniform) refused", P_CHECK, ST(1, NEAR, CLAMP, CLAMP)), .threads = true, .thr = { 48, 32 }, .refused = true },
        /* the table names no sampler object: documented fallback = default sampler (linear, clamp, normalized) */
        { BASE("fallback: tag-204 ref is not a sampler -> default sampler", P_GRAD, ST(0, NEAR, REPEAT, REPEAT)), .tx = 0.25f / 16, .ty = 0.25f / 16, .bad_sampler = true },
        /* NOTE: a normalized LINEAR sample of a 3840-wide texture exactly at a texel centre (a = 1/3840 is not a float) is a knife edge: lavapipe then returns the NEIGHBOUR texel for ~10 % of
         * the samples (max byte diff 84 against the continuous reference; reproduced with tight pitch, clamp and repeat; 256 / 1024 / 2048 wide and 3840 at frac .25 are exact). That is a
         * host sampler precision quirk, not an executor bug, so the 3840 linear case uses a quarter-texel offset. */
        /* 3840 wide sources: a row is 30720 bytes = more than one 16 KiB guest page; dst 960 x 8 texels; 30 groups of 32 threads in x, extents clip y at 7 */
        { .name = "3840x8 src tight pitch, pixel nearest, hash", .pat = P_HASH, .sw = 3840, .sh = 8, .state = ST(0, NEAR, CLAMP, CLAMP), .a = 1, .b = 0, .c = 0, .d = 1, .tx = 0.5f, .ty = 0.5f,
          .dw = 960, .dh = 8, .offx = 0, .L = 0, .T = 0, .R = 959, .B = 7, .gxg = 30, .gyg = 1 },
        { .name = "3840x8 src padded pitch (+512 B), pixel nearest, hash", .pat = P_HASH, .sw = 3840, .sh = 8, .pitch = 3840 * 8 + 512, .state = ST(0, NEAR, CLAMP, CLAMP), .a = 1, .b = 0, .c = 0, .d = 1, .tx = 0.5f, .ty = 0.5f,
          .dw = 960, .dh = 8, .offx = 0, .L = 0, .T = 0, .R = 959, .B = 7, .gxg = 30, .gyg = 1 },
        { .name = "3840x8 src padded pitch, norm linear repeat, hash (frac .25)", .pat = P_HASH, .sw = 3840, .sh = 8, .pitch = 3840 * 8 + 512, .state = ST(1, LIN, REPEAT, REPEAT), .a = 1.0f / 3840, .b = 0, .c = 0, .d = 1.0f / 8, .tx = 0.25f / 3840, .ty = 0.5f / 8,
          .dw = 960, .dh = 8, .offx = 0, .L = 0, .T = 0, .R = 959, .B = 7, .gxg = 30, .gyg = 1 },
    };
    int rc = 0; bool skipped = false;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int r = run_case(&cases[i], &skipped);
        if (skipped) { puts("SKIP: fixture missing"); return 77; }
        if (r) printf("  ^ CASE FAILED: %s\n", cases[i].name);
        rc |= r;
    }
    puts(rc ? "FAIL: at least one case differs from the CPU reference (see above)" : "PASS: every texel of every case equals the CPU reference; nothing outside the written region changed");
    return rc;
#endif
}
