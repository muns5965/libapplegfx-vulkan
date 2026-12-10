/* ARM64 compute segments (type 1). Part 1 (CPU only): decoder + encoder-state walk, incl. the one device-captured record (tag 203, payload u32 0,1,7,0,0).
 * Part 2 (lavapipe, SKIP without an ICD): a synthetic type-1 segment inside a 0x43 exec: setPipeline (ASSUMED layout) + setBuffers (ASSUMED) + dispatchThreadgroups
 * (ASSUMED) run a GLSL kernel (injected resolver; the AIR path is not exercised here) and the output buffer is checked in GUEST memory after the flag-0x04 write-back.
 * Every layout used here is an assumption pinned by this test; NOT device verified.
 * SPDX-License-Identifier: MIT */
#include "dispatchers/channel_compute_dispatcher.h"
#include "dispatchers/ring_common.h"
#include "protocol/state.h"
#include "protocol/arm64_exec_decode.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/arm64_objects.h"
#include "protocol/arm64_compute.h"
#include "protocol/arm64_completion.h"
#include "device.h"
#include "common/le.h"
#include "libapplegfx-vulkan.h"
#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/instance.h"
#include <vulkan/vulkan.h>
#include "arm64-compute-kernel.h"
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
#define VPN_LIB 6u        /* the kernel library (one 16 KiB page holds the 5.4 KB bitcode + container) */
#define VPN_SRC 8u
#define VPN_UBO 9u
#define VPN_WBUF 10u
#define REF_SRC 1u
#define REF_DST 2u
#define REF_UBO 3u
#define REF_WBUF 4u
#define REF_FN 5u
#define REF_TILE 6u
#define REF_DST4 7u       /* an RGBA8 target: the imageblock storage image does not match (fail closed) */
#define REF_DSTB 8u       /* a BGRA8 target (MTLPixelFormat 80 = VK_FORMAT_B8G8R8A8_UNORM): the unformatted-image kernel variant */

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

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
static void w32(uint8_t *b, uint32_t v) { memcpy(b, &v, 4); }
static void w64(uint8_t *b, uint64_t v) { memcpy(b, &v, 8); }
static uint8_t g_seg[1024]; static uint32_t g_segn;
static void rec(uint32_t tag, const void *pay, uint32_t n) { w32(g_seg + g_segn, tag); w32(g_seg + g_segn + 4, 8 + n); if (n) memcpy(g_seg + g_segn + 8, pay, n); g_segn += 8 + n; }
static void rec_pipe(uint32_t ref) { rec(208, &ref, 4); }
static void rec_buf(uint32_t first, uint32_t ref, uint64_t off) { uint8_t r[20]; w32(r, first); w32(r + 4, 1); w32(r + 8, ref); w64(r + 12, off); rec(203, r, 20); }
static void rec_disp(uint32_t tag, uint64_t a, uint64_t tg) { uint8_t r[48] = {0}; w64(r, a); w64(r + 8, 1); w64(r + 16, 1); w64(r + 24, tg); w64(r + 32, 1); w64(r + 40, 1); rec(tag, r, 48); }
static struct { unsigned n; uint64_t grid, tg; uint32_t pipe, ref0; uint64_t off0; bool threads; } g_ev;
static bool on_disp(void *c, const lagfx_a64_cmp_state_t *st, const lagfx_a64_cmp_rec_t *d) { (void)c; g_ev.n++; g_ev.grid = d->n[0], g_ev.tg = d->tg[0], g_ev.pipe = st->pipe_ref, g_ev.ref0 = st->buf[0].ref, g_ev.off0 = st->buf[0].off, g_ev.threads = d->threads; return true; }

static int cpu_tests(void) {
    /* the device sample: tag 203, 28 bytes total, payload words 0,1,7,0,0 */
    const uint8_t sample[20] = { 0,0,0,0, 1,0,0,0, 7,0,0,0, 0,0,0,0, 0,0,0,0 };
    lagfx_a64_cmp_rec_t r;
    CHECK(lagfx_a64_cmp_decode(203, sample, 20, &r) && r.kind == LAGFX_A64_CMP_REC_SET_BUFFERS && r.assumed && r.first == 0 && r.count == 1);
    uint32_t ref; uint64_t off; lagfx_a64_cmp_buffers_entry(&r, 0, &ref, &off);
    CHECK(ref == 7 && off == 0);
    CHECK(!lagfx_a64_cmp_decode(203, sample, 19, &r) && r.kind == LAGFX_A64_CMP_REC_BAD);                 /* short */
#ifdef LAGFX_HAVE_VULKAN
    {   /* kernel probe (log only): classifier + distinct tag-208 refs of a segment body */
        lagfx_a64_cmp_probe_counts_t pc;
        lagfx_air_arg_binding_t b1[3] = { {1, 0, 1}, {1, 1, 0}, {1, 2, 0} }, b2[2] = { {1, 0, 0}, {2, 0, 0} }, b3[2] = { {1, 0, 0}, {2, 1, 1} }, b4[2] = { {1, 0, 0}, {3, 0, 0} }, b5[1] = { {9, 0, 0} };
        CHECK(!strcmp(lagfx_a64_cmp_probe_classify(b1, 3, &pc), "buffers_only") && pc.buffers == 3 && !pc.textures);
        CHECK(!strcmp(lagfx_a64_cmp_probe_classify(b2, 2, &pc), "needs_texture_or_sampler") && pc.buffers == 1 && pc.textures == 1 && !pc.textures_written);
        CHECK(!strcmp(lagfx_a64_cmp_probe_classify(b3, 2, &pc), "needs_storage_image") && pc.textures_written == 1);
        CHECK(!strcmp(lagfx_a64_cmp_probe_classify(b4, 2, &pc), "needs_texture_or_sampler") && pc.samplers == 1);
        CHECK(!strcmp(lagfx_a64_cmp_probe_classify(b5, 1, &pc), "unknown_kind") && pc.other == 1);
        CHECK(!strcmp(lagfx_a64_cmp_probe_classify(NULL, 0, &pc), "no_arg_metadata"));
        uint8_t body[96]; memset(body, 0, sizeof body);
        w32(body, 208); w32(body + 4, 12); w32(body + 8, 10);              /* the census shape: tag 208 {10} */
        w32(body + 12, 219); w32(body + 16, 12); w32(body + 20, 0);
        w32(body + 24, 208); w32(body + 28, 12); w32(body + 32, 10);       /* a repeat */
        w32(body + 36, 208); w32(body + 40, 12); w32(body + 44, 11);
        uint32_t refs[4]; uint32_t nr = lagfx_a64_cmp_probe_refs(body, 48, refs, 4);
        CHECK(nr == 2 && refs[0] == 10 && refs[1] == 11);
        CHECK(lagfx_a64_cmp_probe_refs(body, 40, refs, 4) == 1);           /* a record running past the body ends the walk */
        CHECK(lagfx_a64_cmp_probe_refs(body, 48, refs, 1) == 1 && refs[0] == 10);   /* cap */
        CHECK(lagfx_a64_cmp_probe_refs(NULL, 0, refs, 4) == 0);
    }
#endif
    { uint8_t big[20]; memcpy(big, sample, 20); w32(big, 30); w32(big + 4, 2); CHECK(!lagfx_a64_cmp_decode(203, big, 20, &r)); }   /* first+count > 31 */
    { uint8_t t[12]; w64(t, 0x1100); w32(t + 8, 3); CHECK(lagfx_a64_cmp_decode(211, t, 12, &r) && r.kind == LAGFX_A64_CMP_REC_TGMEM && !r.assumed && r.length == 0x1100 && r.index == 3); }
    { uint8_t t[4]; w32(t, 1); CHECK(lagfx_a64_cmp_decode(219, t, 4, &r) && r.kind == LAGFX_A64_CMP_REC_DESCRIPTOR && r.dispatch_type == 1); }
    CHECK(lagfx_a64_cmp_decode(201, NULL, 0, &r) && r.kind == LAGFX_A64_CMP_REC_UNSUPPORTED);
    CHECK(lagfx_a64_cmp_decode(209, NULL, 0, &r) && r.kind == LAGFX_A64_CMP_REC_TAINT);   /* 0xd1 stage-in region: a state record this path does not apply */
    {   /* 216 setImageblockWidth:height: {u32 w, u32 h}: Apple's host applies it only for 8+ bytes and 1..256 each */
        uint8_t t[8]; w32(t, 32); w32(t + 4, 16);
        CHECK(lagfx_a64_cmp_decode(216, t, 8, &r) && r.kind == LAGFX_A64_CMP_REC_IMAGEBLOCK && r.ib_w == 32 && r.ib_h == 16);
        w32(t, 256); w32(t + 4, 256); CHECK(lagfx_a64_cmp_decode(216, t, 8, &r) && r.kind == LAGFX_A64_CMP_REC_IMAGEBLOCK);
        w32(t, 257); w32(t + 4, 16); CHECK(lagfx_a64_cmp_decode(216, t, 8, &r) && r.kind == LAGFX_A64_CMP_REC_IGNORED);
        w32(t, 0); w32(t + 4, 16); CHECK(lagfx_a64_cmp_decode(216, t, 8, &r) && r.kind == LAGFX_A64_CMP_REC_IGNORED);
        w32(t, 16); w32(t + 4, 0); CHECK(lagfx_a64_cmp_decode(216, t, 8, &r) && r.kind == LAGFX_A64_CMP_REC_IGNORED);
        CHECK(lagfx_a64_cmp_decode(216, t, 7, &r) && r.kind == LAGFX_A64_CMP_REC_IGNORED);
    }
    /* 205 / 209 / 210 / 217 / 218 stay TAINT (not result-neutral by any source; Apple's host skips them) */
    CHECK(lagfx_a64_cmp_decode(205, NULL, 0, &r) && r.kind == LAGFX_A64_CMP_REC_TAINT);
    CHECK(lagfx_a64_cmp_decode(210, NULL, 0, &r) && r.kind == LAGFX_A64_CMP_REC_TAINT);
    CHECK(lagfx_a64_cmp_decode(217, NULL, 0, &r) && r.kind == LAGFX_A64_CMP_REC_TAINT);
    CHECK(lagfx_a64_cmp_decode(218, NULL, 0, &r) && r.kind == LAGFX_A64_CMP_REC_TAINT);
    {   /* 207 setBufferOffset {u32 index, u64 offset}: the layout of Apple's host (devices/pvg_metal.m case 207) */
        uint8_t t[12]; w32(t, 3); w64(t + 4, 0x123456789abcull);
        CHECK(lagfx_a64_cmp_decode(207, t, 12, &r) && r.kind == LAGFX_A64_CMP_REC_SET_BUFFER_OFFSET && !r.assumed && r.index == 3 && r.offset == 0x123456789abcull);
        CHECK(!lagfx_a64_cmp_decode(207, t, 11, &r) && r.kind == LAGFX_A64_CMP_REC_BAD);                      /* short */
        w32(t, 31); CHECK(!lagfx_a64_cmp_decode(207, t, 12, &r) && r.kind == LAGFX_A64_CMP_REC_BAD);          /* index beyond the 31 slots */
    }
    /* tags 204 / 206: the two device samples (20 B total, payload u32 0,1,2 and 0,1,12) are well-formed {first, count, count x ref} tables: recorded, NOT a taint (they were before) */
    { const uint8_t a[12] = { 0,0,0,0, 1,0,0,0, 2,0,0,0 }, b[12] = { 0,0,0,0, 1,0,0,0, 12,0,0,0 };
      CHECK(lagfx_a64_cmp_decode(204, a, 12, &r) && r.kind == LAGFX_A64_CMP_REC_AUX_TABLE && r.assumed && r.table == 0 && r.first == 0 && r.count == 1 && r.entries[0] == 2);
      CHECK(lagfx_a64_cmp_decode(206, b, 12, &r) && r.kind == LAGFX_A64_CMP_REC_AUX_TABLE && r.table == 1 && r.entries[0] == 12);
      CHECK(!lagfx_a64_cmp_decode(204, a, 11, &r) && r.kind == LAGFX_A64_CMP_REC_BAD);                           /* short */
      CHECK(!lagfx_a64_cmp_decode(206, a, 16, &r) && r.kind == LAGFX_A64_CMP_REC_BAD);                           /* length does not match count */
      { uint8_t c[12]; memcpy(c, a, 12); w32(c + 4, 2); CHECK(!lagfx_a64_cmp_decode(204, c, 12, &r)); }          /* count 2 needs 16 bytes */
      { uint8_t c[12]; memcpy(c, a, 12); w32(c, 31); CHECK(!lagfx_a64_cmp_decode(204, c, 12, &r)); }             /* first + count > 31 */
    }
    /* walk: state + dispatch */
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    lagfx_a64_cmp_state_t st; memset(&st, 0, sizeof st); memset(&g_ev, 0, sizeof g_ev); g_segn = 0;
    rec_pipe(5); rec_buf(0, 7, 256); rec_disp(200, 4, 64); rec_disp(202, 256, 64);
    CHECK(lagfx_a64_cmp_walk(p, g_seg, g_segn, &st, on_disp, NULL) == 2 && g_ev.n == 2 && g_ev.pipe == 5 && g_ev.ref0 == 7 && g_ev.off0 == 256 && g_ev.threads && g_ev.grid == 256 && g_ev.tg == 64);
    CHECK(p->diag2.exec.cmp.records == 4 && p->diag2.exec.cmp.rec_assumed == 4);
    /* a dispatch without a pipeline, and after an unknown binding record, is not passed on */
    memset(&st, 0, sizeof st); memset(&g_ev, 0, sizeof g_ev); g_segn = 0;
    rec_disp(200, 1, 1);
    CHECK(lagfx_a64_cmp_walk(p, g_seg, g_segn, &st, on_disp, NULL) == 0 && g_ev.n == 0);
    memset(&st, 0, sizeof st); g_segn = 0;
    rec_pipe(5); rec(209, NULL, 0); rec_disp(200, 1, 1);
    CHECK(lagfx_a64_cmp_walk(p, g_seg, g_segn, &st, on_disp, NULL) == 0 && g_ev.n == 0 && st.tainted);
    {   /* 207 moves the offset of a BOUND buffer; a later dispatch sees it (the first one saw the old offset); an unbound index is dropped, a short record taints like any broken state record */
        uint8_t o[12]; memset(&st, 0, sizeof st); memset(&g_ev, 0, sizeof g_ev); g_segn = 0;
        w32(o, 0); w64(o + 4, 4096);
        rec_pipe(5); rec_buf(0, 7, 256); rec_disp(200, 4, 64); rec(207, o, 12); rec_disp(200, 4, 64);
        CHECK(lagfx_a64_cmp_walk(p, g_seg, g_segn, &st, on_disp, NULL) == 2 && g_ev.n == 2 && g_ev.off0 == 4096 && !st.tainted && st.buf[0].ref == 7);
        memset(&st, 0, sizeof st); memset(&g_ev, 0, sizeof g_ev); g_segn = 0;
        w32(o, 5); w64(o + 4, 64);
        rec_pipe(5); rec_buf(0, 7, 256); rec(207, o, 12); rec_disp(200, 4, 64);
        CHECK(lagfx_a64_cmp_walk(p, g_seg, g_segn, &st, on_disp, NULL) == 1 && g_ev.off0 == 256 && !st.buf[5].bound && !st.tainted);
        memset(&st, 0, sizeof st); memset(&g_ev, 0, sizeof g_ev); g_segn = 0;
        rec_pipe(5); rec_buf(0, 7, 256); rec(207, o, 8); rec_disp(200, 4, 64);
        CHECK(lagfx_a64_cmp_walk(p, g_seg, g_segn, &st, on_disp, NULL) == 0 && st.tainted);
    }
    /* a segment shaped like the device census (g7-seg-census, 153 compute segments: per segment 219 x1, 208 x1, 203 x4, 204 x0.78, 206 x2, 200 x1; sizes 12 / 12 / 28 / 20 / 20 / 56; the sample
     * payloads: 208 = {10}, 203 = {0,1,7,0,0}, 204 = {0,1,2}, 206 = {0,1,12}, 200 = {4,8,1 / 32,32,1}). The ORDER inside a segment is not in the log (only the order of first sightings), so 204 / 206 are
     * placed between the buffer tables and the dispatch, the position that matters most (a taint there blocks the dispatch). */
    {
        unsigned seg_n = 153, runs = 0, tainted = 0;
        for (unsigned i = 0; i < seg_n; i++) {
            memset(&st, 0, sizeof st); memset(&g_ev, 0, sizeof g_ev); g_segn = 0;
            uint32_t zero = 0, ten = 10;
            rec(219, &zero, 4);
            rec(208, &ten, 4);
            rec_buf(0, 7, 0); rec_buf(1, 8, 0); rec_buf(2, 9, 0); rec_buf(3, 11, 0);
            if (i % 100 < 78) { const uint8_t a[12] = { 0,0,0,0, 1,0,0,0, 2,0,0,0 }; rec(204, a, 12); }
            { const uint8_t b[12] = { 0,0,0,0, 1,0,0,0, 12,0,0,0 }; rec(206, b, 12); rec(206, b, 12); }
            { uint8_t d[48]; w64(d, 4); w64(d + 8, 8); w64(d + 16, 1); w64(d + 24, 32); w64(d + 32, 32); w64(d + 40, 1); rec(200, d, 48); }
            lagfx_a64_cmp_walk(p, g_seg, g_segn, &st, on_disp, NULL);
            runs += g_ev.n; tainted += st.tainted;
        }
        printf("census-shaped compute segments: %u walked, %u dispatches reached the executor, %u tainted (before this change: 0 / 153 / 153 expected: 204 and 206 tainted every one)\n", seg_n, runs, tainted);
        CHECK(runs == seg_n && tainted == 0);
        CHECK(p->diag2.exec.cmp.rec_aux > 0);
    }
    /* a malformed 204 still taints: the dispatch after it is not passed on */
    memset(&st, 0, sizeof st); memset(&g_ev, 0, sizeof g_ev); g_segn = 0;
    { const uint8_t a[12] = { 0,0,0,0, 2,0,0,0, 2,0,0,0 }; rec_pipe(5); rec(204, a, 12); rec_disp(200, 1, 1); }
    CHECK(lagfx_a64_cmp_walk(p, g_seg, g_segn, &st, on_disp, NULL) == 0 && g_ev.n == 0 && st.tainted);
    /* truncated record stops the walk */
    memset(&st, 0, sizeof st); g_segn = 0; rec_pipe(5); w32(g_seg + g_segn, 200); w32(g_seg + g_segn + 4, 56); g_segn += 8;
    CHECK(lagfx_a64_cmp_walk(p, g_seg, g_segn, &st, on_disp, NULL) == 0);
    {   /* per-tag histogram of the records that are NOT applied (g7-gpu-compute-unsup): unsupported (201 / 230 / unknown), taint (209), bad (short 208), out of range, applied ones not counted */
        lagfx_protocol_t *q = calloc(1, sizeof *q);
        memset(&st, 0, sizeof st); g_segn = 0;
        rec_pipe(5); rec(201, NULL, 0); rec(201, NULL, 0); rec(230, NULL, 0); rec(209, NULL, 0); rec(300, NULL, 0); rec(4000000000u, NULL, 0); rec(208, "\0\0", 2);
        lagfx_a64_cmp_walk(q, g_seg, g_segn, &st, on_disp, NULL);
        const __typeof__(q->diag2.exec.cmp) *C = &q->diag2.exec.cmp;
        CHECK(C->rec_cls_tag[0][1] == 2 && C->rec_cls_tag[0][30] == 1 && C->rec_cls_tag[1][9] == 1 && C->rec_cls_tag[2][8] == 1);
        CHECK(C->rec_cls_over[0] == 2 && C->rec_cls_over[1] == 0 && C->rec_cls_over[2] == 0);
        uint64_t tot = 0; for (int c = 0; c < 3; c++) { for (int t = 0; t < 64; t++) tot += C->rec_cls_tag[c][t]; tot += C->rec_cls_over[c]; }
        CHECK(tot == 7 && C->rec_unsupported == 6 && C->rec_bad == 1);   /* 201 x2, 230, 209, 300, 4e9 = 6 unsupported/taint; 208 short = bad */
        free(q);
    }
    free(p);
    printf("compute decoder/walk (CPU): OK\n");
    return 0;
}

#ifdef LAGFX_HAVE_VULKAN
#define VPN_IN 8u
#define VPN_OUT 9u
#define REF_IN 1u
#define REF_OUT 2u
#define REF_PIPE 3u
#define NELEM 256u
static bool g_ib_kernel, g_rec216;   /* the injected resolver reports an imageblock kernel / the segment carries tag 216 {32,32} */
static bool test_resolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx; (void)p; (void)task;
    if (ref != REF_PIPE) return false;
    memset(out, 0, sizeof *out);
    out->spv = malloc(sizeof k_cmp_spv); memcpy(out->spv, k_cmp_spv, sizeof k_cmp_spv); out->spv_len = sizeof k_cmp_spv; strcpy(out->entry, "main");
    out->n_bind = 2;
    out->bind[0] = (lagfx_a64_bind_t){ .binding = 0, .kind = LAGFX_A64_BIND_BUFFER, .metal_index = 0, .writable = 0 };
    out->bind[1] = (lagfx_a64_bind_t){ .binding = 1, .kind = LAGFX_A64_BIND_BUFFER, .metal_index = 1, .writable = 1 };
    if (g_ib_kernel) lagfx_a64_cmp_resolver_note_imageblock();
    return true;
}
static void exec_compute(lagfx_protocol_t *p, uint32_t task, uint32_t len) {
    uint32_t w[3 + 2 * 2 + 4], n = 0;
    w[n++] = task; w[n++] = 2; w[n++] = 1;
    w[n++] = REF_IN; w[n++] = 1; w[n++] = REF_OUT; w[n++] = 1 | 4;   /* the output is written back to the guest (flag 4) */
    uint64_t off = VA_CMD, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}
static void put_seg(uint32_t type) {
    uint32_t info = type; w32(g_seg, g_segn); w32(g_seg + 4, info);
    va_write(VA_CMD, g_seg, g_segn);
}
static bool g_aux;   /* add the device-census 204 / 206 tables to the segment */
static int gpu_run(const char *tag, uint32_t dispatch_tag, uint64_t tg, uint64_t grid_arg, bool expect_run, bool taint, unsigned expect_nonuniform) {
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1); (void)t;
    put_buffer_object(REF_IN, 0x000, 0x4000, VPN_IN); put_buffer_object(REF_OUT, 0x020, 0x4000, VPN_OUT);
    uint32_t in[NELEM]; for (uint32_t i = 0; i < NELEM; i++) in[i] = i * 11u + 1u;
    va_write((uint64_t)VPN_IN << 14, in, sizeof in);
    uint32_t sent[NELEM]; memset(sent, 0xEE, sizeof sent); va_write((uint64_t)VPN_OUT << 14, sent, sizeof sent);
    { uint8_t pl[64] = {0}; w32(pl, 0x33); w32(pl + 4, 16); w32(pl + 8, REF_PIPE); va_write(VA_PAY + 0x100, pl, 16); entry(REF_PIPE, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x100); }
    lagfx_a64_exec_set_compute_resolver(p, test_resolver, NULL);
    g_segn = 8; rec_pipe(REF_PIPE); rec_buf(0, REF_IN, 0); rec_buf(1, REF_OUT, 0); if (taint) rec(209, NULL, 0);
    if (g_aux) { const uint8_t a[12] = { 0,0,0,0, 1,0,0,0, 2,0,0,0 }, b[12] = { 0,0,0,0, 1,0,0,0, 12,0,0,0 }; rec(204, a, 12); rec(206, b, 12); rec(206, b, 12); }
    if (g_rec216) { const uint8_t ib[8] = { 32,0,0,0, 32,0,0,0 }; rec(216, ib, 8); }
    rec_disp(dispatch_tag, grid_arg, tg); put_seg(1);
    exec_compute(p, 1, g_segn);
    uint32_t out[NELEM]; uint64_t base = (uint64_t)(DATA_PFN0 + VPN_OUT) << 14; memcpy(out, g_mem + base, sizeof out);
    unsigned bad = 0;
    for (uint32_t i = 0; i < NELEM; i++) { uint32_t want = expect_run ? in[i] * 3u + 7u : 0xEEEEEEEEu; if (out[i] != want) { if (bad++ < 4) printf("  %s mismatch [%u] got %08x want %08x\n", tag, i, out[i], want); } }
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    printf("%s: dispatches=%llu groups=%llu skip_nonuniform=%llu skip_bad_rec=%llu bad=%u\n", tag, (unsigned long long)C->dispatches, (unsigned long long)C->groups, (unsigned long long)C->skip_nonuniform, (unsigned long long)C->skip_bad_rec, bad);
    if (bad || (expect_run && C->dispatches != 1) || (!expect_run && C->dispatches != 0) || C->skip_nonuniform != expect_nonuniform) { printf("FAIL %s\n", tag); return 1; }
    if (g_ib_kernel && (C->pipe_imageblock != 1 || C->pipe_failed != 1 || C->pipes != 0)) { printf("FAIL %s: imageblock kernel not counted as refused (pipe_imageblock=%llu pipe_failed=%llu pipes=%llu)\n", tag, (unsigned long long)C->pipe_imageblock, (unsigned long long)C->pipe_failed, (unsigned long long)C->pipes); return 1; }
    if (!g_ib_kernel && C->pipe_imageblock != 0) { printf("FAIL %s: pipe_imageblock counted for an ordinary kernel\n", tag); return 1; }
    pfree(p);
    return 0;
}

/* Address path with compute ON: the buffers live on guest pages that are NOT the identity / linear mapping the other cases use (the page table here sends the input VPN and the output VPN to
 * scattered PFNs, the output buffer is two pages long and the second one is unmapped). A mapped surface in a real guest looks like this (scattered 16 KiB pages). Checks: the result lands on the
 * translated page, the pages the identity fallback (VA used as GPA) or the old linear layout would hit stay untouched (canaries), the legacy 4 KiB translator is never entered
 * (lagfx_xg stats), and the unmapped second page is simply not written. */
#include "protocol/xlate_guard.h"
#define PFN_IN_SCR  50u
#define PFN_OUT_SCR 45u
static int addr_run(void) {
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1); (void)t;
    lagfx_xg_reset();
    uint64_t leaf = (uint64_t)LEAF_PFN << 14;
    put32(leaf + 4u * VPN_IN, PFN_IN_SCR); put32(leaf + 4u * VPN_OUT, PFN_OUT_SCR); put32(leaf + 4u * (VPN_OUT + 1u), 0);   /* second output page unmapped */
    put_buffer_object(REF_IN, 0x000, 0x4000, VPN_IN); put_buffer_object(REF_OUT, 0x020, 0x8000, VPN_OUT);
    uint32_t in[NELEM]; for (uint32_t i = 0; i < NELEM; i++) in[i] = i * 11u + 1u;
    memcpy(g_mem + ((uint64_t)PFN_IN_SCR << 14), in, sizeof in);
    uint32_t sent[NELEM]; memset(sent, 0xEE, sizeof sent); memcpy(g_mem + ((uint64_t)PFN_OUT_SCR << 14), sent, sizeof sent);
    /* canaries: where the linear test layout, the identity fallback (GPA = VA) and a 12-bit (4 KiB) page reading would land */
    const uint64_t canary_at[4] = { (uint64_t)(DATA_PFN0 + VPN_IN) << 14, (uint64_t)(DATA_PFN0 + VPN_OUT) << 14, (uint64_t)VPN_OUT << 14, (uint64_t)VPN_IN << 14 };
    for (int i = 0; i < 4; i++) memset(g_mem + canary_at[i], 0xCC, 64);
    { uint8_t pl[64] = {0}; w32(pl, 0x33); w32(pl + 4, 16); w32(pl + 8, REF_PIPE); va_write(VA_PAY + 0x100, pl, 16); entry(REF_PIPE, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x100); }
    lagfx_a64_exec_set_compute_resolver(p, test_resolver, NULL);
    g_aux = true; g_segn = 8; rec_pipe(REF_PIPE); rec_buf(0, REF_IN, 0); rec_buf(1, REF_OUT, 0);
    { const uint8_t a[12] = { 0,0,0,0, 1,0,0,0, 2,0,0,0 }; rec(204, a, 12); } rec_disp(200, 4, 64); put_seg(1); g_aux = false;
    exec_compute(p, 1, g_segn);
    uint32_t out[NELEM]; memcpy(out, g_mem + ((uint64_t)PFN_OUT_SCR << 14), sizeof out);
    unsigned bad = 0; for (uint32_t i = 0; i < NELEM; i++) if (out[i] != in[i] * 3u + 7u) bad++;
    unsigned canary_bad = 0; for (int i = 0; i < 4; i++) for (int k = 0; k < 64; k++) if (g_mem[canary_at[i] + k] != 0xCC) canary_bad++;
    lagfx_xg_stats_t xs; lagfx_xg_snapshot(&xs);
    printf("scattered pages: dispatches=%llu wrong_words=%u canary_bytes_changed=%u legacy_xlate_in_arm64=%llu blocked=%llu\n", (unsigned long long)p->diag2.exec.cmp.dispatches, bad, canary_bad, (unsigned long long)xs.legacy_xlate_in_arm64, (unsigned long long)xs.blocked);
    if (p->diag2.exec.cmp.dispatches != 1 || bad || canary_bad || xs.legacy_xlate_in_arm64 || xs.blocked) { printf("FAIL scattered pages\n"); pfree(p); return 1; }
    pfree(p);
    return 0;
}
static int gpu_tests(void) {
    {   /* pure: a kernel's argument keys name imageblock memory iff one of them is air.imageblock */
        lagfx_stage_keys_t k; memset(&k, 0, sizeof k);
        k.n = 2; strcpy(k.key[0], "air.buffer"); strcpy(k.key[1], "air.thread_position_in_grid");
        CHECK(!lagfx_a64_cmp_kernel_keys_imageblock(&k));
        strcpy(k.key[1], "air.imageblock");
        CHECK(lagfx_a64_cmp_kernel_keys_imageblock(&k));
        k.n = 1; CHECK(!lagfx_a64_cmp_kernel_keys_imageblock(&k));   /* only the first n keys count */
        CHECK(!lagfx_a64_cmp_kernel_keys_imageblock(NULL));
    }
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { printf("SKIP: no Vulkan device\n"); return 77; }
    int rc = 0;
    rc |= gpu_run("dispatchThreadgroups 4x64", 200, 64, 4, true, false, 0);
    rc |= gpu_run("dispatchThreads 256/64", 202, 64, 256, true, false, 0);
    rc |= gpu_run("dispatchThreads 250/64 (nonuniform: refused)", 202, 64, 250, false, false, 1);
    rc |= gpu_run("tainted state: not run", 200, 64, 4, false, true, 0);
    g_aux = true;   /* the device-census records 204 x1, 206 x2 between the bindings and the dispatch: the dispatch must still run (they tainted it before) */
    rc |= gpu_run("with 204/206 tables: runs", 200, 64, 4, true, false, 0);
    rc |= gpu_run("with 204/206 tables + dispatchThreads 256/64", 202, 64, 256, true, false, 0);
    rc |= gpu_run("with 204/206 tables + tainting 207: not run", 200, 64, 4, false, true, 0);
    g_aux = false;
    /* compute imageblock (tag 216): the size record alone does not stop a kernel that does not use imageblock memory; a kernel that does is refused and counted, never run with undefined memory */
    g_rec216 = true;
    rc |= gpu_run("tag 216 {32,32} + ordinary kernel: runs", 200, 64, 4, true, false, 0);
    g_ib_kernel = true;
    rc |= gpu_run("tag 216 {32,32} + air.imageblock kernel: refused", 200, 64, 4, false, false, 0);
    g_rec216 = false;
    rc |= gpu_run("air.imageblock kernel without tag 216: refused", 200, 64, 4, false, false, 0);
    g_ib_kernel = false;
    rc |= addr_run();
    /* with the gate off the same segment is not executed */
    unsetenv("LAGFX_ARM64_COMPUTE");
    rc |= gpu_run("gate off", 200, 64, 4, false, false, 0);
    return rc;
}
#endif
int main(void) {
    if (cpu_tests()) return 1;
#ifdef LAGFX_HAVE_VULKAN
    g_mem = calloc(1, MEM_SIZE);
    int rc = gpu_tests();
    return rc;
#else
    printf("SKIP: built without Vulkan (GPU part)\n"); return 0;
#endif
}
