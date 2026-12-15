/* ARM64 exec: a type 11 mapped texture of Metal pixel format 541 over a '422f' (bi-planar 4:2:2) guest surface, through the real mapped-texture path (fake shell: get_surface_desc +
 * guest memory behind a page list; the harness of arm64-mapped-unit.c, reduced).
 *   env off  : refused exactly as before (mapped_unsupported site 0 + 1, nothing created, no 541 counter but p541_seen)
 *   env on   : ONE B8G8R8A8 image of the luma size whose GPU contents (read back) equal a reference computed here from the textbook formulas; odd width, padded rows, shuffled pages
 *   refresh  : guest bytes changed + an exec WITHOUT resource flag 0x01 -> the image is NOT re-read; with 0x01 -> the new content (the staleness model of every mapped surface)
 *   selectors: LAGFX_422F_MATRIX=709 / LAGFX_422F_CHROMA=linear take effect at the next upload
 *   writes   : flag 2|4, synchronize, a clear pass into it -> counted, the image is rendered, the guest's planes are NOT touched
 *   refusals : alloc one row short / a 16-byte alloc -> site 0 + p541_rejected_layout, nothing created
 *   4K       : 3840x2160 through the same path, upload time printed
 * lavapipe only. What is tested is the mirror's arithmetic and bookkeeping; that the guest MEANS "RGB over both planes" by format 541 is an assumption no host test can check.
 * SPDX-License-Identifier: MIT */
#include "dispatchers/channel_compute_dispatcher.h"
#include "dispatchers/ring_common.h"
#include "protocol/state.h"
#include "protocol/protocol.h"
#include "protocol/arm64_exec_decode.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/arm64_resources.h"
#include "protocol/arm64_completion.h"
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include <vulkan/vulkan.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern uint64_t lagfx_vk_validation_msg_count;

#define MEM_SIZE   (40u << 20)
#define SHARED_PFN 1u
#define TABLE_PFN  2u
#define RING_PFN0  4u
#define STAMP_PFN  8u
#define ROOT_PFN   16u
#define TOP_PFN    17u
#define LEAF_PFN   18u
#define DATA_PFN0  32u
#define NVPN       24u
#define PFN_LIST_S 60u     /* page list of the small surface (shuffled) */
#define PFN_LIST_K 61u     /* page list of the 4K surface (1013 entries: one 16 KiB page holds 4096) */
#define PFN_SURF_S 64u     /* 4 pages */
#define PFN_SURF_K 256u    /* 16.6 MiB from 4 MiB on */

static uint8_t *g_mem;
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static void put32(uint64_t gpa, uint32_t v) { memcpy(g_mem + gpa, &v, 4); }
static uint32_t cell(uint32_t slot) { uint32_t v; memcpy(&v, g_mem + ((uint64_t)STAMP_PFN << 14) + 4u * slot, 4); return v; }
static uint32_t g_wp;
static lagfx_device_t *g_dev;

/* ---- surfaces ---- */
#define SW 63u            /* odd width: 32 chroma samples, the last one under a single pixel */
#define SH 40u
#define SROW 96u          /* Y: 63 payload + 33 padding; CbCr: 64 payload + 32 padding */
#define SFIRST 0x1000u    /* 0x1000 + 2 * 96 * 40 = 11776 bytes: the surface straddles nothing by itself, so the page list is shuffled AND first sits late in page 0 for the short ones */
#define KW 3840u
#define KH 2160u
#define SENT 0xA5u
enum { MAP_S = 5, MAP_SHORT = 6, MAP_TINY = 7, MAP_4K = 8, MAP_BGRA = 9 };
static const uint32_t k_spage[4] = { 2, 0, 3, 1 };   /* surface page i of the small surface lives in fake-guest page PFN_SURF_S + k_spage[i] */
static void mkdesc(uint8_t *d, uint32_t list_pfn, uint32_t fourcc, uint64_t w, uint64_t h, uint64_t row, uint32_t first, uint64_t alloc) {
    memset(d, 0, 0x70);
    uint32_t l = ((list_pfn << 14) >> 12) | 1u;
    memcpy(d, &l, 4); memcpy(d + 4, &fourcc, 4); memcpy(d + 0x18, &alloc, 8); memcpy(d + 0x20, &w, 8); memcpy(d + 0x28, &h, 8); memcpy(d + 0x30, &row, 8);
    d[0x3e] = 2; memcpy(d + 0x60, &first, 4);
}
static bool get_desc(void *o, uint32_t id, uint8_t *out, size_t cap, size_t *len) {
    (void)o;
    uint8_t d[0x70];
    switch (id) {
    case MAP_S:     mkdesc(d, PFN_LIST_S, 0x34323266u, SW, SH, SROW, SFIRST + 0x3000u, (uint64_t)SROW * SH * 2u); break;                 /* first 0x4000: Y starts in surface page 1, the planes span pages 1 and 2 */
    case MAP_SHORT: mkdesc(d, PFN_LIST_S, 0x34323266u, SW, SH, SROW, SFIRST + 0x3000u, (uint64_t)SROW * SH * 2u - SROW); break;          /* the CbCr plane's last row does not fit */
    case MAP_TINY:  mkdesc(d, PFN_LIST_S, 0x34323266u, SW, SH, SROW, 0, 16); break;                                                       /* 16 bytes of surface for 63x40 */
    case MAP_4K:    mkdesc(d, PFN_LIST_K, 0x34323266u, KW, KH, KW, 0, (uint64_t)KW * KH * 2u); break;
    case MAP_BGRA:  mkdesc(d, PFN_LIST_S, 0x42475241u, 16, 16, 64, 0, 64 * 16); break;                                                    /* not a 422f surface: format 541 on it is not this path */
    default: return false;
    }
    if (cap < sizeof d) return false;
    memcpy(out, d, sizeof d); *len = sizeof d;
    return true;
}
/* byte `off` of the small surface (surface-relative, i.e. including first) */
static uint8_t *s_at(uint64_t off) { return g_mem + ((uint64_t)(PFN_SURF_S + k_spage[off >> 14]) << 14) + (off & 0x3fffu); }
#define S_Y0 ((uint64_t)SFIRST + 0x3000u)
#define S_C0 (S_Y0 + (uint64_t)SROW * SH)
static uint8_t *k_at(uint64_t off) { return g_mem + ((uint64_t)PFN_SURF_K << 14) + off; }
static void lists(void) {
    for (uint32_t i = 0; i < 4u; i++) put32(((uint64_t)PFN_LIST_S << 14) + 4u * i, ((PFN_SURF_S + k_spage[i]) << 2) | 1u);
    const uint32_t nk = (uint32_t)(((uint64_t)KW * KH * 2u + 0x3fffu) >> 14);
    for (uint32_t i = 0; i < nk; i++) put32(((uint64_t)PFN_LIST_K << 14) + 4u * i, ((PFN_SURF_K + i) << 2) | 1u);
}
static uint32_t g_rng = 99u;
static uint8_t rnd(void) { g_rng = g_rng * 1664525u + 1013904223u; return (uint8_t)(g_rng >> 24); }
/* content `seed` of the small surface: row 0 a grey ramp, row 1 saturated bars, the rest pseudo-random; padding = SENT */
static void s_fill(uint32_t seed) {
    memset(g_mem + ((uint64_t)PFN_SURF_S << 14), SENT, 4u << 14);
    g_rng = seed;
    for (uint32_t y = 0; y < SH; y++) {
        for (uint32_t x = 0; x < SW; x++) *s_at(S_Y0 + (uint64_t)y * SROW + x) = y == 0 ? (uint8_t)(x * 4u + seed) : y == 1 ? (uint8_t)(x & 8u ? 235 : 40) : rnd();
        for (uint32_t k = 0; k < (SW + 1u) / 2u; k++) {
            uint8_t *c = s_at(S_C0 + (uint64_t)y * SROW + 2u * k);
            if (y == 0) c[0] = c[1] = 128; else if (y == 1) c[0] = (uint8_t)(k & 2u ? 240 : 16), c[1] = (uint8_t)(k & 4u ? 240 : 16); else c[0] = rnd(), c[1] = rnd();
        }
    }
}

/* ---- the reference (textbook, from Kr / Kb; full range) ---- */
static int clampi(double v) { v = floor(v + 0.5); return v < 0 ? 0 : v > 255 ? 255 : (int)v; }
static void ref_bgr(int m709, int y, int cb, int cr, int bgr[3]) {
    const double kr = m709 ? 0.2126 : 0.299, kb = m709 ? 0.0722 : 0.114, kg = 1.0 - kr - kb;
    const double r = y + 2.0 * (1.0 - kr) * (cr - 128.0), b = y + 2.0 * (1.0 - kb) * (cb - 128.0), g = (y - kr * r - kb * b) / kg;
    bgr[0] = clampi(b), bgr[1] = clampi(g), bgr[2] = clampi(r);
}
/* compares a BGRA image with the surface read through `at` (Y at y0, CbCr at c0, one pitch); returns the largest channel difference, asserts alpha */
static int cmp_img(const uint8_t *img, uint32_t w, uint32_t h, uint8_t *(*at)(uint64_t), uint64_t y0, uint64_t c0, uint64_t row, int m709, int lin, bool grey_row0_exact) {
    const uint32_t cw = (w + 1u) / 2u; int worst = 0;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *yr = at(y0 + (uint64_t)y * row), *cr_ = at(c0 + (uint64_t)y * row);   /* rows of the 4K surface are contiguous; the small surface's rows are read per byte below */
        for (uint32_t x = 0; x < w; x++) {
            const uint32_t k = x / 2u, k1 = k + 1u < cw ? k + 1u : k;
            const int Y = at == s_at ? *at(y0 + (uint64_t)y * row + x) : yr[x];
            int cb = at == s_at ? *at(c0 + (uint64_t)y * row + 2u * k) : cr_[2u * k], cr = at == s_at ? *at(c0 + (uint64_t)y * row + 2u * k + 1u) : cr_[2u * k + 1u];
            if (lin && (x & 1u)) {
                const int cb1 = at == s_at ? *at(c0 + (uint64_t)y * row + 2u * k1) : cr_[2u * k1], cr1 = at == s_at ? *at(c0 + (uint64_t)y * row + 2u * k1 + 1u) : cr_[2u * k1 + 1u];
                cb = (cb + cb1 + 1) >> 1, cr = (cr + cr1 + 1) >> 1;
            }
            int ref[3]; ref_bgr(m709, Y, cb, cr, ref);
            const uint8_t *q = img + ((size_t)y * w + x) * 4u;
            for (int ch = 0; ch < 3; ch++) { const int d = abs((int)q[ch] - ref[ch]); if (d > worst) worst = d; }
            assert(q[3] == 255);
            if (grey_row0_exact && y == 0) assert(q[0] == Y && q[1] == Y && q[2] == Y);
        }
    }
    return worst;
}

static lagfx_device_t *make_device(void) {
    lagfx_device_descriptor_t d;
    memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xfeedu;
    d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map; d.shell.unmap_memory = cb_unmap;
    d.shell.read_memory = rd; d.shell.write_memory = wr; d.shell.raise_interrupt = irq;
    static lagfx_device_ext_t ext = LAGFX_DEVICE_EXT_INIT; ext.get_surface_desc = get_desc;
    d.thread_count = 2;
    char *err = NULL;
    return lagfx_device_new_v2(&d, &ext, &err);
}
static void submit(lagfx_protocol_t *p, uint16_t op, uint32_t stamp, const uint32_t *words, uint32_t nwords) {
    uint32_t len = 12u + nwords * 4u;
    uint64_t ring = (uint64_t)RING_PFN0 << 14;
    uint8_t cmd[512]; memset(cmd, 0, sizeof cmd);
    assert(len <= sizeof cmd);
    memcpy(cmd, &op, 2); memcpy(cmd + 4, &len, 4); memcpy(cmd + 8, &stamp, 4);
    if (nwords) memcpy(cmd + 12, words, nwords * 4u);
    assert(g_wp % 0x10000u + len <= 0x10000u);
    memcpy(g_mem + ring + (g_wp % 0x10000u), cmd, len);
    g_wp += len;
    put32(((uint64_t)SHARED_PFN << 14) + LAGFX_RING_FIFO_DESC_BASE_OFFSET + 0x00, g_wp);
    p->current_chan_id = 1;
    channel_compute_dispatcher_drain(p, 1);
}
static lagfx_protocol_t *mk(void) {
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = g_dev;
    p->ring_page_shift = 14; p->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE;
    p->ring_shared_page_pfn = SHARED_PFN; p->ring_base_pfn = STAMP_PFN;
    uint64_t d = ((uint64_t)SHARED_PFN << 14) + LAGFX_RING_FIFO_DESC_BASE_OFFSET;
    put32(d + 0x0c, 1); put32(d + 0x10, TABLE_PFN);
    for (uint32_t i = 0; i < 4; i++) put32(((uint64_t)TABLE_PFN << 14) + 4u * i, RING_PFN0 + i);
    put32((uint64_t)ROOT_PFN << 14, TOP_PFN); put32(((uint64_t)ROOT_PFN << 14) + 4, 2);
    put32((uint64_t)TOP_PFN << 14, LEAF_PFN);
    for (uint32_t v = 0; v < NVPN; v++) put32(((uint64_t)LEAF_PFN << 14) + 4u * v, DATA_PFN0 + v);
    return p;
}
static uint8_t *va_ptr(uint64_t va) { assert((va >> 14) < NVPN); return g_mem + ((uint64_t)(DATA_PFN0 + (va >> 14)) << 14) + (va & 0x3fff); }
static void va_write(uint64_t va, const void *src, uint32_t n) {
    const uint8_t *s = src;
    while (n) { uint32_t in = (uint32_t)(va & 0x3fff), c = 0x4000 - in < n ? 0x4000 - in : n; memcpy(va_ptr(va), s, c); va += c; s += c; n -= c; }
}
#define VA_PAY  0x4000u
#define VPN_CMD 16u
enum { REF_S = 10, REF_S2 = 11, REF_SHORT = 12, REF_TINY = 13, REF_4K = 14, REF_BGRA = 15, REF_SV1 = 16 };
/* type 11 payload {u64 mapping, u32 tag, u32 size, u32 ref, description}; v2 (tag 0x39): type 2 at +0, format u16 at +1, usage u32 at +3, size at +7 / +11, plane index u16 at +0x28 */
static void put_mapped(uint32_t ref, uint32_t pay_off, uint64_t mapping, uint32_t tag, uint32_t fmt, uint32_t usage, uint32_t w, uint32_t h) {
    uint8_t hd[20 + 0x38]; memset(hd, 0, sizeof hd);
    uint32_t sz = 0x38u; memcpy(hd, &mapping, 8); memcpy(hd + 8, &tag, 4); memcpy(hd + 12, &sz, 4); memcpy(hd + 16, &ref, 4);
    uint8_t *d = hd + 20;
    if (tag == 0x39) { d[0] = 2; d[1] = (uint8_t)fmt; d[2] = (uint8_t)(fmt >> 8); memcpy(d + 3, &usage, 4); memcpy(d + 7, &w, 4); memcpy(d + 11, &h, 4); }
    else { d[0] = 2; d[1] = (uint8_t)usage; d[2] = (uint8_t)fmt; d[3] = (uint8_t)(fmt >> 8); memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); }
    va_write(VA_PAY + pay_off, hd, sizeof hd);
    uint32_t e[3] = { 11u | (uint32_t)sizeof hd << 8, VA_PAY + pay_off, 0 };
    va_write(0x100u + ref * 12u, e, 12);
}
/* one exec: resources {ref, flags}; clear_target != 0 adds a Render segment whose only command is a pass on that ref (clear load, store) */
static void run_exec(lagfx_protocol_t *p, uint32_t stamp, const uint32_t (*res)[2], uint32_t nres, uint32_t clear_target, const double clear[4]) {
    uint32_t len = 0;
    if (clear_target) {
        static uint8_t cb[1024]; memset(cb, 0, sizeof cb);
        uint32_t n = 8, type = 0, tag = 26, sz = 8 + 584; memcpy(cb + 4, &type, 4);
        memcpy(cb + n, &tag, 4); memcpy(cb + n + 4, &sz, 4);
        uint8_t *c = cb + n + 8 + 0x4c; uint16_t load = 2, store = 1;
        memcpy(c, &clear_target, 4); memcpy(c + 20, &load, 2); memcpy(c + 22, &store, 2); memcpy(c + 0x1c, clear, 32);
        n += sz; memcpy(cb, &n, 4);
        va_write((uint64_t)VPN_CMD << 14, cb, n); len = n;
    }
    uint32_t w[3 + 2 * 8 + 4], n = 0;
    w[n++] = 1; w[n++] = nres; w[n++] = clear_target ? 1 : 0;
    for (uint32_t i = 0; i < nres; i++) { w[n++] = res[i][0]; w[n++] = res[i][1]; }
    if (clear_target) { uint64_t off = (uint64_t)VPN_CMD << 14, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(p, 0x43, stamp, w, n);
    assert(cell(1) == stamp);
}
static void synchronize(lagfx_protocol_t *p, uint32_t stamp, uint32_t ref) { uint32_t w[3] = { 1, 1, ref }; submit(p, 0x35, stamp, w, 3); }
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
#define CNT(p) ((p)->diag2.exec.run)

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    assert(g_mem);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    unsetenv("LAGFX_422F_RGB541"); unsetenv("LAGFX_422F_MATRIX"); unsetenv("LAGFX_422F_RANGE"); unsetenv("LAGFX_422F_CHROMA"); unsetenv("LAGFX_422F_LAYOUT"); unsetenv("LAGFX_422F_CBCR_OFFSET");
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk();
    { lagfx_task_entry_t *t = lagfx_protocol_alloc_task_slot(p); assert(t); t->id = 1; t->live = true; t->root_page_pfn = ROOT_PFN; t->lists_set = true; t->objects_addr = 0x100; t->objects_len = 0; }
    lists();
    put_mapped(REF_S, 0x400, MAP_S, 0x39, 541, 1, SW, SH);            /* usage ShaderRead */
    put_mapped(REF_S2, 0x480, MAP_S, 0x39, 541, 1 | 4, SW, SH);       /* a second ref of the same mapping, usage ShaderRead | RenderTarget */
    put_mapped(REF_SHORT, 0x500, MAP_SHORT, 0x39, 541, 1, SW, SH);
    put_mapped(REF_TINY, 0x580, MAP_TINY, 0x39, 541, 1, SW, SH);
    put_mapped(REF_4K, 0x600, MAP_4K, 0x39, 541, 1, KW, KH);
    put_mapped(REF_BGRA, 0x680, MAP_BGRA, 0x39, 541, 1, 16, 16);
    put_mapped(REF_SV1, 0x700, MAP_S, 0x34, 541, 1, SW, SH);          /* a v1 description of the same texture */
    s_fill(1);
    uint8_t *img = malloc((size_t)KW * KH * 4u); uint32_t w = 0, h = 0;
    assert(img);
    uint32_t stamp = 0;

    /* (b0) env off: refused exactly as at d7e8d31: one mapped_unsupported at site 0, nothing created / uploaded / shared, no descriptor failure, no object */
    { const uint64_t un = CNT(p).mapped_unsupported, s0 = CNT(p).mapped_unsup_site[0], cr = CNT(p).mapped_created, up = CNT(p).mapped_uploaded, nd = CNT(p).mapped_no_desc, sh = CNT(p).mapped_shared;
      const uint32_t res[1][2] = { { REF_S, 1 } };
      run_exec(p, ++stamp, res, 1, 0, NULL);
      assert(CNT(p).mapped_unsupported == un + 1 && CNT(p).mapped_unsup_site[0] == s0 + 1 && CNT(p).mapped_created == cr && CNT(p).mapped_uploaded == up && CNT(p).mapped_no_desc == nd && CNT(p).mapped_shared == sh);
      assert(!lagfx_a64_res_lookup(p, 1, REF_S));
      assert(CNT(p).p541_created == 0 && CNT(p).p541_uploads == 0 && CNT(p).p541_convert_ns == 0 && CNT(p).p541_rejected_layout == 0 && CNT(p).p541_write_use == 0 && CNT(p).p541_writes_not_written_back == 0 && CNT(p).p541_seen == 1);
      setenv("LAGFX_422F_RGB541", "0", 1);   /* anything but "1" is off */
      run_exec(p, ++stamp, res, 1, 0, NULL);
      assert(CNT(p).mapped_unsupported == un + 2 && CNT(p).mapped_unsup_site[0] == s0 + 2 && CNT(p).mapped_created == cr && !lagfx_a64_res_lookup(p, 1, REF_S) && CNT(p).p541_created == 0);
      { uint64_t sum = 0; for (int k = 0; k < 12; k++) sum += CNT(p).mapped_unsup_site[k]; assert(sum == CNT(p).mapped_unsupported); }
      puts("PASS: env unset / \"0\": format 541 on a 422f surface refused at site 0, nothing created (counters as before the change)"); }

    /* (b) env on: created, uploaded once, the GPU image equals the textbook reference (BT.601 full, nearest chroma) */
    setenv("LAGFX_422F_RGB541", "1", 1);
    { const uint64_t un = CNT(p).mapped_unsupported, cr = CNT(p).mapped_created, up = CNT(p).mapped_uploaded, bu = CNT(p).mapped_bytes_up;
      const uint32_t res[1][2] = { { REF_S, 1 } };
      run_exec(p, ++stamp, res, 1, 0, NULL);
      lagfx_a64_obj_t *o = lagfx_a64_res_lookup(p, 1, REF_S);
      assert(o && o->format == VK_FORMAT_B8G8R8A8_UNORM && o->width == SW && o->height == SH && o->bpp == 4 && o->mtl_format == 541);
      assert(CNT(p).mapped_unsupported == un && CNT(p).mapped_created == cr + 1 && CNT(p).mapped_uploaded == up + 1 && CNT(p).p541_created == 1 && CNT(p).p541_uploads == 1 && CNT(p).p541_convert_ns > 0);
      assert(CNT(p).mapped_bytes_up == bu + (uint64_t)SW * SH + (uint64_t)(SW + 1u) * SH);   /* payload bytes of both planes, no padding */
      assert(lagfx_a64_res_readback(p, 1, REF_S, img, (size_t)SW * SH * 4u, &w, &h) && w == SW && h == SH);
      const int worst = cmp_img(img, SW, SH, s_at, S_Y0, S_C0, SROW, 0, 0, true);
      assert(worst <= 1);
      printf("PASS: env on: 541 on a 63x40 422f surface (padded rows, shuffled pages) -> one B8G8R8A8 image; GPU readback vs textbook BT.601 full, nearest: max diff %d, grey row exact, alpha 255\n", worst); }

    /* a second ref (and a v1 description) of the same mapping shares the surface; its RenderTarget usage bit is only counted */
    { const uint64_t sh = CNT(p).mapped_shared, cr = CNT(p).mapped_created, up = CNT(p).p541_uploads;
      const uint32_t res[2][2] = { { REF_S2, 0 }, { REF_SV1, 0 } };
      run_exec(p, ++stamp, res, 2, 0, NULL);
      assert(CNT(p).p541_usage_write_bits == 1);
      assert(CNT(p).mapped_shared == sh + 2 && CNT(p).mapped_created == cr && CNT(p).p541_created == 1 && CNT(p).p541_uploads == up && lagfx_a64_res_lookup(p, 1, REF_S2) && lagfx_a64_res_lookup(p, 1, REF_SV1));
      puts("PASS: further refs of the mapping (v2 with RenderTarget usage, v1) share the one RGB surface, no second upload"); }

    /* (c) the guest changes its planes. Without resource flag 0x01 the image is not re-read (as for every mapped surface); with it the next exec shows the new content */
    { uint8_t *old = malloc((size_t)SW * SH * 4u); assert(old); memcpy(old, img, (size_t)SW * SH * 4u);
      s_fill(77);
      const uint64_t up = CNT(p).p541_uploads;
      const uint32_t r0[1][2] = { { REF_S, 0 } }, r1[1][2] = { { REF_S, 1 } };
      run_exec(p, ++stamp, r0, 1, 0, NULL);
      assert(CNT(p).p541_uploads == up && lagfx_a64_res_readback(p, 1, REF_S, img, (size_t)SW * SH * 4u, &w, &h) && !memcmp(img, old, (size_t)SW * SH * 4u));
      run_exec(p, ++stamp, r1, 1, 0, NULL);
      assert(CNT(p).p541_uploads == up + 1 && lagfx_a64_res_readback(p, 1, REF_S, img, (size_t)SW * SH * 4u, &w, &h) && memcmp(img, old, (size_t)SW * SH * 4u));
      assert(cmp_img(img, SW, SH, s_at, S_Y0, S_C0, SROW, 0, 0, true) <= 1);
      /* the selectors are read at each upload */
      setenv("LAGFX_422F_MATRIX", "709", 1); setenv("LAGFX_422F_CHROMA", "linear", 1);
      run_exec(p, ++stamp, r1, 1, 0, NULL);
      assert(lagfx_a64_res_readback(p, 1, REF_S, img, (size_t)SW * SH * 4u, &w, &h));
      assert(cmp_img(img, SW, SH, s_at, S_Y0, S_C0, SROW, 1, 1, true) <= 1 && cmp_img(img, SW, SH, s_at, S_Y0, S_C0, SROW, 0, 0, false) > 1);
      unsetenv("LAGFX_422F_MATRIX"); unsetenv("LAGFX_422F_CHROMA");
      run_exec(p, ++stamp, r1, 1, 0, NULL);
      assert(lagfx_a64_res_readback(p, 1, REF_S, img, (size_t)SW * SH * 4u, &w, &h) && cmp_img(img, SW, SH, s_at, S_Y0, S_C0, SROW, 0, 0, true) <= 1);
      free(old);
      puts("PASS: refresh: changed guest planes are NOT re-read by an exec without flag 0x01, ARE by one with it; LAGFX_422F_MATRIX=709 + LAGFX_422F_CHROMA=linear apply at the next upload"); }

    /* writes: flag 2|4, synchronize, a clear pass into the texture. Counted; the image takes the render; the guest's four surface pages stay byte-identical */
    { uint8_t *snap = malloc(4u << 14); assert(snap); memcpy(snap, g_mem + ((uint64_t)PFN_SURF_S << 14), 4u << 14);
      const uint64_t wu = CNT(p).p541_write_use, nw = CNT(p).p541_writes_not_written_back, wb = CNT(p).mapped_written_back, bd = CNT(p).mapped_bytes_down;
      const uint32_t r24[1][2] = { { REF_S, 2 | 4 } }, r2[1][2] = { { REF_S, 2 } }, r1[1][2] = { { REF_S, 1 } };
      run_exec(p, ++stamp, r24, 1, 0, NULL);
      assert(CNT(p).p541_write_use == wu + 1 && CNT(p).p541_writes_not_written_back == nw + 1);
      synchronize(p, ++stamp, REF_S);
      assert(CNT(p).p541_writes_not_written_back == nw + 2);
      static const double cl[4] = { 0.2, 0.4, 0.6, 1.0 };
      const uint64_t passes = CNT(p).passes;
      run_exec(p, ++stamp, r2, 1, REF_S, cl);
      assert(CNT(p).passes == passes + 1 && CNT(p).p541_write_use == wu + 2 && CNT(p).p541_writes_not_written_back == nw + 3);
      assert(lagfx_a64_res_readback(p, 1, REF_S, img, (size_t)SW * SH * 4u, &w, &h));
      for (uint32_t i = 0; i < SW * SH; i += 37) assert(img[4 * i] == 153 && img[4 * i + 1] == 102 && img[4 * i + 2] == 51 && img[4 * i + 3] == 255);   /* B, G, R, A of the clear colour */
      lagfx_a64_res_display_swap(p);   /* a display command: nothing is owed for this surface */
      assert(!lagfx_a64_res_owed_or_parked(p));
      assert(CNT(p).mapped_written_back == wb && CNT(p).mapped_bytes_down == bd && !memcmp(snap, g_mem + ((uint64_t)PFN_SURF_S << 14), 4u << 14));
      run_exec(p, ++stamp, r1, 1, 0, NULL);   /* the guest says it wrote: its planes replace the rendered image again */
      assert(lagfx_a64_res_readback(p, 1, REF_S, img, (size_t)SW * SH * 4u, &w, &h) && cmp_img(img, SW, SH, s_at, S_Y0, S_C0, SROW, 0, 0, true) <= 1);
      assert(!memcmp(snap, g_mem + ((uint64_t)PFN_SURF_S << 14), 4u << 14));
      free(snap);
      printf("PASS: GPU writes (flag 2|4, synchronize, clear pass as colour target): p541_write_use +2, p541_writes_not_written_back +3, image = clear colour, guest planes + padding untouched, nothing owed; flag 0x01 restores the guest's content\n"); }

    /* (d) refusals with the env on: a layout that does not check -> site 0 + p541_rejected_layout, no object, no crash */
    { const uint64_t un = CNT(p).mapped_unsupported, s0 = CNT(p).mapped_unsup_site[0], rj = CNT(p).p541_rejected_layout, cr = CNT(p).mapped_created;
      const uint32_t ra[1][2] = { { REF_SHORT, 1 } }, rb[1][2] = { { REF_TINY, 1 } };
      run_exec(p, ++stamp, ra, 1, 0, NULL);
      assert(CNT(p).mapped_unsupported == un + 1 && CNT(p).mapped_unsup_site[0] == s0 + 1 && CNT(p).p541_rejected_layout == rj + 1 && !lagfx_a64_res_lookup(p, 1, REF_SHORT));
      run_exec(p, ++stamp, rb, 1, 0, NULL);
      assert(CNT(p).mapped_unsupported == un + 2 && CNT(p).mapped_unsup_site[0] == s0 + 2 && CNT(p).p541_rejected_layout == rj + 2 && !lagfx_a64_res_lookup(p, 1, REF_TINY));
      assert(CNT(p).mapped_created == cr && CNT(p).p541_created == 1);
      { uint64_t sum = 0; for (int k = 0; k < 12; k++) sum += CNT(p).mapped_unsup_site[k]; assert(sum == CNT(p).mapped_unsupported); }
      /* format 541 on a BGRA surface is not this path: the long-standing whole-surface decode applies, no 541 counter moves */
      const uint64_t seen = CNT(p).p541_seen; const uint32_t rc[1][2] = { { REF_BGRA, 1 } };
      run_exec(p, ++stamp, rc, 1, 0, NULL);
      assert(CNT(p).p541_seen == seen && CNT(p).p541_created == 1 && CNT(p).p541_rejected_layout == rj + 2 && CNT(p).mapped_created == cr + 1);
      puts("PASS: alloc one row short / 16-byte alloc: refused (site 0 + p541_rejected_layout), by-site sum intact; 541 on a BGRA surface untouched by the path"); }

    /* (d2) LAGFX_422F_RGB541=raw: the image holds the guest planes UNCONVERTED as one sample (R=Cr, G=Y, B=Cb, A=255) - what the guest kernel (VTMTSComputeFunction) converts itself. Execution of the object, not refusal. */
    { setenv("LAGFX_422F_RGB541", "raw", 1);
      const uint32_t r1[1][2] = { { REF_S, 1 } };
      const uint64_t up = CNT(p).p541_uploads;
      run_exec(p, ++stamp, r1, 1, 0, NULL);
      assert(CNT(p).p541_uploads == up + 1 && lagfx_a64_res_readback(p, 1, REF_S, img, (size_t)SW * SH * 4u, &w, &h) && w == SW && h == SH);
      const uint32_t cw = (SW + 1u) / 2u; (void)cw;
      for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) {
          const uint32_t k = x / 2u; const uint8_t *q = img + ((size_t)y * SW + x) * 4u;
          assert(q[1] == *s_at(S_Y0 + (uint64_t)y * SROW + x) && q[0] == *s_at(S_C0 + (uint64_t)y * SROW + 2u * k) && q[2] == *s_at(S_C0 + (uint64_t)y * SROW + 2u * k + 1u) && q[3] == 255);
      }
      setenv("LAGFX_422F_RGB541", "1", 1);
      run_exec(p, ++stamp, r1, 1, 0, NULL);   /* back to the converted opt-in: the converted image again (the selector is read at each upload) */
      assert(lagfx_a64_res_readback(p, 1, REF_S, img, (size_t)SW * SH * 4u, &w, &h) && cmp_img(img, SW, SH, s_at, S_Y0, S_C0, SROW, 0, 0, true) <= 1);
      puts("PASS: LAGFX_422F_RGB541=raw: object created and uploaded; GPU readback = (Cb,Y,Cr) bytes of the guest planes unconverted (padded rows, shuffled pages), alpha 255; =1 converts again"); }

    /* (e) 3840x2160 through the same path: time of one upload (guest read of both planes + conversion + staging copy) and of the conversion alone */
    { g_rng = 4242u;
      for (uint64_t i = 0; i < (uint64_t)KW * KH * 2u; i++) *k_at(i) = rnd();
      for (uint32_t x = 0; x < KW; x++) { *k_at(x) = (uint8_t)x; }                                   /* row 0: grey ramp */
      memset(k_at((uint64_t)KW * KH), 128, KW);
      const uint64_t ns0 = CNT(p).p541_convert_ns, up0 = CNT(p).p541_uploads; const uint32_t res[1][2] = { { REF_4K, 1 } };
      double t0 = now_ms();
      run_exec(p, ++stamp, res, 1, 0, NULL);
      const double t_first = now_ms() - t0;
      assert(lagfx_a64_res_lookup(p, 1, REF_4K) && CNT(p).p541_created == 2 && CNT(p).p541_uploads == up0 + 1);
      const double conv1 = (double)(CNT(p).p541_convert_ns - ns0) / 1e6;
      t0 = now_ms();
      run_exec(p, ++stamp, res, 1, 0, NULL);   /* steady state: the image and buffers exist */
      const double t_again = now_ms() - t0, conv2 = (double)(CNT(p).p541_convert_ns - ns0) / 1e6 - conv1;
      assert(CNT(p).p541_uploads == up0 + 2);
      assert(lagfx_a64_res_readback(p, 1, REF_4K, img, (size_t)KW * KH * 4u, &w, &h) && w == KW && h == KH);
      const int worst = cmp_img(img, KW, KH, k_at, 0, (uint64_t)KW * KH, KW, 0, 0, true);
      assert(worst <= 1);
      printf("TIMING: 3840x2160 format-541 upload on this host (lavapipe): conversion alone %.2f ms (first) / %.2f ms (second); whole exec incl. creation %.1f ms, steady-state exec (guest read + conversion + copy + fence) %.1f ms; all 8294400 pixels within %d of the reference\n", conv1, conv2, t_first, t_again, worst);
      assert(conv2 < 5000.0); }

    printf("INFO: p541 counters: created=%llu uploads=%llu convert_ms=%.2f rejected_layout=%llu write_use=%llu writes_not_written_back=%llu usage_write_bits=%llu seen=%llu; validation messages %llu\n",
           (unsigned long long)CNT(p).p541_created, (unsigned long long)CNT(p).p541_uploads, (double)CNT(p).p541_convert_ns / 1e6, (unsigned long long)CNT(p).p541_rejected_layout, (unsigned long long)CNT(p).p541_write_use,
           (unsigned long long)CNT(p).p541_writes_not_written_back, (unsigned long long)CNT(p).p541_usage_write_bits, (unsigned long long)CNT(p).p541_seen, (unsigned long long)lagfx_vk_validation_msg_count);
    assert(lagfx_vk_validation_msg_count == 0);
    free(img);
    lagfx_arm64_cq_shutdown(p, 0);
    lagfx_a64_exec_free(p);
    free(p);
    lagfx_device_free(g_dev);
    free(g_mem);
    puts("PASS: arm64 mapped texture, format 541 over 422f");
    return 0;
}
