/* The REAL guest compute kernel of the S23 run (VTMTSComputeFunction, fixtures/real_vtmts_compute_s23.metallib, unmodified Apple output) EXECUTED through the ARM64 compute
 * segment executor on lavapipe: a synthetic guest (task, object table, pipeline object naming the real library, 4 buffers, 2 textures, 1 sampler) issues
 * set pipeline (208) / set buffers (203) / sampler table (204) / texture table (206) / dispatchThreadgroups 1x1x1 of 32x32x1 (200); the dispatch is recorded into the exec's command
 * buffer, waited on (the exec's completion), and the writable RGBA32Uint texture is read back from the guest pages (exec flag 0x04) and compared with an independent CPU
 * reference of the kernel's source (readCombinedBlock / readPixel / writePixelCombined, read from the AIR with llvm-dis): per thread (gid) two rows of a texel (x = dst.offset.x/4 + gid.x,
 * y = dst.offset.y + 2*gid.y + {0,1}) holding four packed RGBA8 pixels (unorm4x8 of a YCbCr->RGB conversion of 4 samples of the source), written only inside the extents
 * [left,right] x [top,bottom] read from buffer 1 element 1.
 * The source texture is UNIFORM, so the reference does not depend on the runtime sampler's coordinate mode / filter / address mode (here REF_SAMP names no sampler object, so the
 * executor falls back to the default sampler; the applied sampler table is covered with non-uniform sources by arm64-compute-real-kernel-sampler-unit.c). That limits what is proven: buffer binding order, texture table, region logic, the YCbCr math, the write path. NOT proven: non-uniform
 * sampling with the guest's real sampler state (pixel coordinates!), the 3840x2160 / BGRA surfaces of the device.
 * The translated SPIR-V is scanned for OpImageWrite: when the translator does not emit it (integer texel writes are "not modelled" in air2spv), the output cannot match; the test then
 * reports KNOWN GAP and checks the weaker, still meaningful facts (the dispatch ran, the guest-visible texture is untouched, no validation message). With
 * LAGFX_TEST_REQUIRE_REAL_OUTPUT=1 the gap is a failure. When the translator emits OpImageWrite the comparison is strict (+-3 per byte for the half-float math).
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
#define VPN_SRC 8u
#define VPN_DST 9u      /* 3 pages */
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
#define SRC_W 16u
#define SRC_H 16u
#define DST_W 40u
#define DST_H 64u
#define OFF_X 8                 /* dst.offset.x: the kernel writes texel x = OFF_X / 4 + gid.x */
#define EXT_L 2u
#define EXT_T 4u
#define EXT_R 29u
#define EXT_B 57u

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

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    puts("SKIP: built without Vulkan"); return 77;
#else
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t ln = 0; uint8_t *lib = slurp("real_vtmts_compute_s23.metallib", &ln);
    if (!lib) { puts("SKIP: fixture real_vtmts_compute_s23.metallib missing"); return 77; }
    assert(ln < 0x4000u);
    /* strict by default: a kernel that produces no output fails. LAGFX_TEST_ALLOW_GAP=1 restores the old "KNOWN GAP" pass (never to be used to hide a regression). */
    const char *allow = getenv("LAGFX_TEST_ALLOW_GAP");
    const bool require_out = !(allow && allow[0] == '1');

    /* what the translator emits for the real kernel (independent of the executor) */
    bool has_write = false, has_sample = false;
    {
        lagfx_metallib_function_t fn[8]; size_t nf = 0;
        assert(lagfx_metallib_extract_functions(lib, ln, fn, 8, &nf) == LAGFX_OK && nf == 1);
        lagfx_air_module_t *m = NULL; uint8_t *spv = NULL; size_t sn = 0;
        assert(lagfx_air_module_open(fn[0].bitcode, fn[0].bitcode_len, &m) == LAGFX_OK && m);
        assert(lagfx_air2spv_translate_module(m, &spv, &sn) == LAGFX_OK && spv);
        has_write = spv_has_op(spv, sn, 99u /* OpImageWrite */);
        has_sample = spv_has_op(spv, sn, 87u /* ImageSampleImplicitLod */) || spv_has_op(spv, sn, 88u /* ImageSampleExplicitLod */);
        { const char *dp = getenv("LAGFX_TEST_DUMP_SPV"); if (dp && *dp) { FILE *df = fopen(dp, "wb"); if (df) { fwrite(spv, 1, sn, df); fclose(df); } } }
        free(spv); lagfx_air_module_free(m);
    }
    printf("translated SPIR-V: OpImageWrite=%d OpImageSample*=%d\n", has_write, has_sample);

    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_pipeline(REF_PIPE, 0x400, REF_FN);
    put_texture(REF_SRC, 0x000, SRC_W, SRC_H, 115 /* RGBA16Float */, 8, VPN_SRC);
    put_texture(REF_DST, 0x100, DST_W, DST_H, 123 /* RGBA32Uint */, 16, VPN_DST);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0);
    put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2);
    put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    /* uniform source colour (exact halves) */
    const float cr = 0.75f, cg = 0.625f, cb = 0.375f;
    uint16_t src[SRC_W * SRC_H * 4];
    for (uint32_t i = 0; i < SRC_W * SRC_H; i++) src[4 * i] = f2h(cr), src[4 * i + 1] = f2h(cg), src[4 * i + 2] = f2h(cb), src[4 * i + 3] = f2h(1.0f);
    va_write((uint64_t)VPN_SRC << 14, src, sizeof src);
    static uint8_t sent[DST_W * DST_H * 16]; memset(sent, 0xA5, sizeof sent); va_write((uint64_t)VPN_DST << 14, sent, sizeof sent);
    uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
    w32(b0 + 0, DST_W); w32(b0 + 4, DST_H); w32(b0 + 8, (uint32_t)OFF_X); w32(b0 + 12, 0);       /* dst.dimensions, dst.offset */
    wf(b0 + 32 + 0, 1.0f); wf(b0 + 32 + 12, 1.0f);                                               /* src[0].affine: a = d = 1 (irrelevant for a uniform source) */
    wf(b1 + 16, (float)EXT_L); wf(b1 + 20, (float)EXT_T); wf(b1 + 24, (float)EXT_R); wf(b1 + 28, (float)EXT_B);   /* TextureExtents[1] = {left, top, right, bottom} */
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);

    g_segn = 8;
    { uint32_t ref = REF_PIPE; rec(208, &ref, 4); }
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t r[8 + 48]; w32(r, 0); w32(r + 4, 4); const uint32_t refs[4] = { REF_B0, REF_B1, REF_B2, REF_B3 };
      for (int i = 0; i < 4; i++) w32(r + 8 + 12 * i, refs[i]), w64(r + 12 + 12 * i, 0); rec(203, r, sizeof r); }
    { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SAMP); rec(204, r, 12); }                          /* sampler table (ref names no object: default sampler) */
    { uint8_t r[16]; w32(r, 0); w32(r + 4, 2); w32(r + 8, REF_SRC); w32(r + 12, REF_DST); rec(206, r, 16); }   /* texture table: 0 = src (sample), 1 = dst (write) */
    { uint8_t r[48] = {0}; w64(r, 1); w64(r + 8, 1); w64(r + 16, 1); w64(r + 24, 32); w64(r + 32, 32); w64(r + 40, 1); rec(200, r, 48); }
    w32(g_seg, g_segn); w32(g_seg + 4, 1); va_write(VA_CMD, g_seg, g_segn);
    uint64_t v0 = lagfx_vk_validation_msg_count;
    exec_compute(p, 1, g_segn);

    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    printf("segment: dispatches=%llu groups=%llu tex_binds=%llu samp_binds=%llu simg_binds=%llu pipe_failed=%llu pipes=%llu skip_unbound=%llu skip_tex=%llu skip_bad_rec=%llu skip_desc=%llu skip_pipe_build=%llu validation_msgs=%llu\n",
           (unsigned long long)C->dispatches, (unsigned long long)C->groups, (unsigned long long)C->tex_binds, (unsigned long long)C->samp_binds, (unsigned long long)C->simg_binds,
           (unsigned long long)C->pipe_failed, (unsigned long long)C->pipes, (unsigned long long)C->skip_unbound, (unsigned long long)C->skip_tex, (unsigned long long)C->skip_bad_rec,
           (unsigned long long)C->skip_desc, (unsigned long long)C->skip_pipe_build, (unsigned long long)(lagfx_vk_validation_msg_count - v0));
    int rc = 0;
    if (C->dispatches != 1 || C->groups != 1 || C->tex_binds != 1 || C->samp_binds < 1 || C->simg_binds != 1) { printf("FAIL: the real kernel was not dispatched with 1 sampled texture, a sampler and 1 storage image\n"); rc = 1; }
    if (lagfx_vk_validation_msg_count != v0) { printf("FAIL: %llu validation message(s) during the dispatch\n", (unsigned long long)(lagfx_vk_validation_msg_count - v0)); rc = 1; }

    /* read back the writable texture from the guest pages and compare with the CPU reference */
    static uint8_t out[DST_W * DST_H * 16];
    memcpy(out, g_mem + ((uint64_t)(DATA_PFN0 + VPN_DST) << 14), sizeof out);
    const uint32_t want = ref_pack(cr, cg, cb);
    unsigned inside_ok = 0, inside_bad = 0, outside_touched = 0, inside_total = 0, shown = 0;
    for (uint32_t y = 0; y < DST_H; y++) for (uint32_t x = 0; x < DST_W; x++) {
        const uint8_t *t = out + ((size_t)y * DST_W + x) * 16;
        uint32_t px[4]; memcpy(px, t, 16);
        bool is_sent = true; for (int i = 0; i < 16; i++) if (t[i] != 0xA5) is_sent = false;
        /* kernel region: x = OFF_X/4 + gid.x (gid.x < 32), y = 2*gid.y + {0,1} (gid.y < 32), inside the extents */
        bool thread = x >= (uint32_t)OFF_X / 4u && x < (uint32_t)OFF_X / 4u + 32u && y < 64u;
        bool inside = thread && x >= EXT_L && x <= EXT_R && y >= EXT_T && y <= EXT_B;
        if (inside) {
            inside_total++;
            if (px[0] == px[1] && px[1] == px[2] && px[2] == px[3] && pack_close(px[0], want)) inside_ok++;
            else { inside_bad++; if (shown++ < 3) printf("  inside (%u,%u): got %08x %08x %08x %08x want %08x\n", x, y, px[0], px[1], px[2], px[3], want); }
        } else if (!is_sent) outside_touched++;
    }
    printf("readback: expected region %u texels of 0x%08x (colour (%.3f,%.3f,%.3f)): matching=%u wrong=%u; texels outside the region that changed=%u\n", inside_total, want, cr, cg, cb, inside_ok, inside_bad, outside_touched);
    if (inside_total != (EXT_R - EXT_L + 1u) * (EXT_B - EXT_T + 1u)) { printf("FAIL: test region arithmetic\n"); rc = 1; }
    if (outside_touched) { printf("FAIL: texels outside the extents were modified (bounds logic / binding order wrong)\n"); rc = 1; }
    if (has_write) {
        if (inside_ok != inside_total) { printf("FAIL: the translator emits OpImageWrite but the output differs from the CPU reference\n"); rc = 1; }
    } else {
        printf("KNOWN GAP: the translated real kernel contains no OpImageWrite%s: air.write_texture_2d.u.v4i32 (texture2d<uint, write>) is dropped by air2spv (translate_function.c: 'Integer texels are not modelled') -> the dispatch runs but writes nothing; %u of %u expected texels are correct (the guest texture is unchanged)\n",
               has_sample ? "" : " and no image sample (the sample result is an OpUndef)", inside_ok, inside_total);
        if (inside_ok) { printf("FAIL: unexpected correct texels without OpImageWrite\n"); rc = 1; }
        if (require_out) { printf("FAIL: the kernel (strict mode; LAGFX_TEST_ALLOW_GAP=1 disables)'s output is not produced\n"); rc = 1; }
    }
    free(lib); pfree(p);
    if (!rc) puts(has_write ? "PASS: the real VTMTSComputeFunction dispatched through the segment executor; every written texel equals the CPU reference; nothing outside the extents changed"
                            : "PASS (with KNOWN GAP): the real VTMTSComputeFunction dispatched through the segment executor on lavapipe (4 buffers, 2 textures, 1 sampler, 32x32x1), no validation message, no stray write; its texture output is NOT produced by the current translation");
    return rc;
#endif
}
