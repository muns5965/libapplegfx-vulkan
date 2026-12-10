/* Dirty-row write-back (LAGFX_WB_DIRTY, docs/writeback-dirty-region.md) on lavapipe with validation: randomized exec sequences over a mapped display surface (render passes with random
 * scissors / viewports / load actions, image copies marked as compute writes, blits into the surface, guest CPU writes, page-list remaps, syncs, display swaps) run with LAGFX_WB_DIRTY=0, 1 and 2;
 * the guest-visible pages must be byte-identical after every step. Mutation checks (a band shrunk by one row, a writer the tracking does not see) must be DETECTED. Also: the reasons for full
 * copies, the documented behavioural difference (guest CPU rows outside the band survive), and an optional 1080p measurement (--bench). Harness (fake shell, protocol, exec builder) is the one of
 * arm64-mapped-unit.c. lavapipe only; NOT verified on a hardware GPU.
 * SPDX-License-Identifier: MIT */
#include "dispatchers/channel_compute_dispatcher.h"
#include "dispatchers/ring_common.h"
#include "protocol/state.h"
#include "protocol/protocol.h"
#include "protocol/arm64_exec_decode.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/arm64_resources.h"
#include "protocol/arm64_completion.h"
#include "protocol/arm64_hold.h"
#include "protocol/arm64_objects.h"
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"
#include <vulkan/vulkan.h>
#include "arm64-exec-run-shaders.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <unistd.h>
#include <sys/stat.h>
#include "protocol/arm64_dump.h"

extern uint64_t lagfx_vk_validation_msg_count;

#define MEM_SIZE   (24u << 20)
#define SHARED_PFN 1u
#define TABLE_PFN  2u
#define RING_PFN0  4u
#define STAMP_PFN  8u
#define ROOT_PFN   16u
#define TOP_PFN    17u
#define LEAF_PFN   18u
#define DATA_PFN0  32u
#define NVPN       24u

static uint8_t *g_mem;
static int g_irq;
static uint32_t g_stamps[256]; static int g_nstamps; static atomic_uint g_last_stamp;   /* every value written to the stamp cell of slot 1, in order */
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false;
    if (len == 4 && gpa == ((uint64_t)STAMP_PFN << 14) + 4 && g_nstamps < 256) { memcpy(&g_stamps[g_nstamps++], src, 4); atomic_store(&g_last_stamp, g_stamps[g_nstamps - 1]); } memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; g_irq++; }
   /* only called under the execution lock / cq lock: one thread at a time */
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static void put32(uint64_t gpa, uint32_t v) { memcpy(g_mem + gpa, &v, 4); }
static uint32_t cell(uint32_t slot) { uint32_t v; memcpy(&v, g_mem + ((uint64_t)STAMP_PFN << 14) + 4u * slot, 4); return v; }
static uint32_t g_wp;
static lagfx_device_t *g_dev;

/* ---- the fake shell's surface table: mapping id -> descriptor bytes ---- */
#define PFN_LIST   60u    /* page list of the surfaces (u32 per 16 KiB page) */
#define PFN_SURF0  64u    /* surface pages */
#define PFN_LIST2  61u
#define PFN_LISTB  62u    /* a SECOND surface: its own page list and pages (scanout-selection test) */
#define PFN_SURFB  72u
#define SW 64u
#define SH 80u
#define SROW 320u         /* > SW * 4 = 256: 64 bytes of row padding */
#define SFIRST 0x100u     /* first-byte offset; 0x100 + 320 * 80 spans two 16 KiB pages */
#define SENT 0xabu
#define HROW 640u         /* RGhA: 64 * 8 = 512 bytes of pixels + 128 of padding; 0x100 + 640 * 80 spans four pages */
#define PFN_LISTBIG 100u
#define PFN_BIG0    200u
#define BW 1920u
#define BH 1080u
#define BROW (BW * 8u)
enum { MAP_HB = 21, MAP_BIG = 22, MAP_OK = 7, MAP_OK2 = 17, MAP_RGHA = 8, MAP_HALF = 12, MAP_HOLE = 9, MAP_BADLIST = 10, MAP_BADGEOM = 11, MAP_NONE = 99, MAP_B = 20, MAP_422F = 30, MAP_422F_SHORT = 31 };
#define S422ROW 96u        /* 422f: Y row pitch (64 payload bytes + 32 padding); CbCr rows are 32 samples * 2 bytes = 64 payload bytes at the same pitch */
#define S422FIRST 0x1000u  /* first-byte offset: Y at 0x1000, CbCr at 0x1000 + 96 * 80; 0x1000 + 2 * 96 * 80 spans two 16 KiB pages */
static int g_get_calls;
static void *g_last_opaque; static uint32_t g_seen_ids_mask;   /* ext path: the opaque the library passes and the mapping ids it asked for */
static void mkdesc(uint8_t *d, uint32_t list_gpa, uint32_t fourcc, uint64_t row, uint32_t first) {
    memset(d, 0, 0x70);
    uint32_t l = (list_gpa >> 12) | 1u; uint64_t alloc = row * SH, w = SW, h = SH;
    memcpy(d, &l, 4); memcpy(d + 4, &fourcc, 4); memcpy(d + 0x18, &alloc, 8); memcpy(d + 0x20, &w, 8); memcpy(d + 0x28, &h, 8); memcpy(d + 0x30, &row, 8);
    d[0x3e] = 2; memcpy(d + 0x60, &first, 4);
}
static int g_desc_fail_n;   /* the next n descriptor lookups fail (fault injection) */
static uint64_t g_remap_list;   /* nonzero: MAP_OK / MAP_HALF are served with this page list (the guest re-mapped the surface) */
static bool get_desc(void *o, uint32_t id, uint8_t *out, size_t cap, size_t *len) {
    g_get_calls++; g_last_opaque = o; if (id < 32u) g_seen_ids_mask |= 1u << id;
    if (g_desc_fail_n > 0) { g_desc_fail_n--; return false; }
    uint8_t d[0x70];
    switch (id) {
    case MAP_OK: case MAP_OK2: mkdesc(d, PFN_LIST << 14, 0x42475241u, SROW, SFIRST); break;
    case MAP_RGHA: mkdesc(d, PFN_LIST << 14, 0x58585858u, SROW, SFIRST); break;                       /* an unknown fourcc: refused */
    case MAP_HALF: mkdesc(d, PFN_LIST << 14, 0x52476841u, HROW, SFIRST); break;                        /* 'RGhA': RGBA16Float, 8 bytes per pixel */
    case MAP_B: mkdesc(d, PFN_LISTB << 14, 0x42475241u, SROW, SFIRST); break;                          /* surface B: other pages */
    case MAP_422F: case MAP_422F_SHORT: {   /* '422f' (0x34323266): contiguous Y then CbCr planes with one pitch (the ASSUMED layout, surface_writeback.h); _SHORT: alloc one row too small for the CbCr plane */
        mkdesc(d, PFN_LIST << 14, 0x34323266u, S422ROW, S422FIRST);
        uint64_t alloc = (uint64_t)S422ROW * SH * 2u - (id == MAP_422F_SHORT ? S422ROW : 0u); memcpy(d + 0x18, &alloc, 8); break; }
    case MAP_HB: mkdesc(d, PFN_LISTB << 14, 0x52476841u, HROW, SFIRST); break;                         /* RGhA over surface B's pages */
    case MAP_BIG: { mkdesc(d, PFN_LISTBIG << 14, 0x52476841u, BROW, 0); uint64_t alloc = (uint64_t)BROW * BH, w = BW, h = BH; memcpy(d + 0x18, &alloc, 8); memcpy(d + 0x20, &w, 8); memcpy(d + 0x28, &h, 8); break; }
    case MAP_HOLE: mkdesc(d, PFN_LIST2 << 14, 0x42475241u, SROW, SFIRST); break;                       /* second page not present */
    case MAP_BADLIST: mkdesc(d, (uint32_t)(MEM_SIZE + 0x10000u), 0x42475241u, SROW, SFIRST); break;   /* page list outside guest memory */
    case MAP_BADGEOM: mkdesc(d, PFN_LIST << 14, 0x42475241u, 0x20000u, SFIRST); break;                 /* row pitch beyond Henge's bound */
    default: return false;
    }
    if (g_remap_list && (id == MAP_OK || id == MAP_HALF)) { uint32_t l = (uint32_t)(g_remap_list >> 12) | 1u; memcpy(d, &l, 4); }
    if (cap < sizeof d) return false;
    memcpy(out, d, sizeof d); *len = sizeof d;
    return true;
}
static uint8_t *surf_page(uint32_t i) { return g_mem + ((uint64_t)(PFN_SURF0 + i) << 14); }
static void surf_fill(uint8_t v) { memset(surf_page(0), v, 2u << 14); }
static void surf_lists(void) {
    uint32_t *l = (uint32_t *)(g_mem + ((uint64_t)PFN_LIST << 14)), *l2 = (uint32_t *)(g_mem + ((uint64_t)PFN_LIST2 << 14));
    l[0] = ((PFN_SURF0 + 0u) << 2) | 1u; l[1] = ((PFN_SURF0 + 1u) << 2) | 1u; l[2] = ((PFN_SURF0 + 2u) << 2) | 1u; l[3] = ((PFN_SURF0 + 3u) << 2) | 1u;   /* (pfn << 14) >> 12 = pfn << 2, bit 0 present */
    { uint32_t *lb = (uint32_t *)(g_mem + ((uint64_t)PFN_LISTB << 14)); for (uint32_t i = 0; i < 4u; i++) lb[i] = ((PFN_SURFB + i) << 2) | 1u; }
    l2[0] = ((PFN_SURF0 + 0u) << 2) | 1u; l2[1] = ((PFN_SURF0 + 1u) << 2);     /* page 1: not present */
}
/* byte offset of pixel (x, y) in the surface's page run */
static uint8_t *half_px(uint32_t x, uint32_t y) { return surf_page(0) + SFIRST + (uint64_t)y * HROW + x * 8u; }
static uint32_t *surf_px(uint32_t x, uint32_t y) { return (uint32_t *)(surf_page(0) + SFIRST + (uint64_t)y * SROW + x * 4u); }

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
    uint8_t cmd[2048]; memset(cmd, 0, sizeof cmd);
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
    memset(g_mem, 0, MEM_SIZE); g_wp = 0; g_irq = 0; g_nstamps = 0; atomic_store(&g_last_stamp, 0);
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
static lagfx_task_entry_t *def_task(lagfx_protocol_t *p, uint32_t task) {
    lagfx_task_entry_t *t = lagfx_protocol_alloc_task_slot(p);
    assert(t);
    t->id = task; t->live = true; t->root_page_pfn = ROOT_PFN;
    t->lists_set = true; t->objects_addr = 0x100; t->objects_len = 0;
    return t;
}


/* ---- guest layout ---- */
#define VA_PAY    0x4000u
#define VPN_VB    10u
#define VPN_CMD   16u
#define REF_VB   2u
#define REF_PIPE 3u
#define REF_M1   10u    /* type 11 -> mapping MAP_OK */
#define REF_M2   11u    /* type 11 -> the same mapping: shares the image */
#define REF_M3   12u    /* MAP_RGHA */
#define REF_M4   13u    /* MAP_NONE */
#define REF_M5   14u    /* MAP_HOLE */
#define REF_M6   15u    /* MAP_BADLIST */
#define REF_M7   16u    /* MAP_BADGEOM */
#define REF_M9   18u    /* MAP_HALF ('RGhA') */
#define REF_MB   19u    /* MAP_B: a second, independent surface */
#define REF_Y    21u    /* '422f' Y plane (R8Unorm 10) */
#define REF_C    22u    /* '422f' CbCr plane (RG8Unorm 30) */
#define REF_A8   23u    /* '422f' A8Unorm (1): the Y plane again */
#define REF_422B 24u    /* '422f' asked as BGRA8 (80): not a plane view */
#define REF_422S 25u    /* '422f' whose alloc is one row short */
#define REF_MHB  26u    /* MAP_HB */
#define REF_BIG  27u    /* MAP_BIG: 1920x1080 RGhA */
#define REF_M8   17u    /* MAP_OK2: another mapping id, same size */
#define RED   0xffff0000u
#define GREEN 0xff00ff00u
#define BLUE  0xff0000ffu

static void entry(uint32_t ref, uint32_t type, uint32_t size, uint64_t addr) {
    uint32_t e[3] = { type | size << 8, (uint32_t)addr, (uint32_t)(addr >> 32) };
    va_write(0x100u + ref * 12u, e, 12);
}
/* type 11 payload: {u64 mapping, u32 tag 0x39, u32 size 0x38, u32 ref, v2 description (0x38 bytes: type 2 at +0, format 80 at +1)} */
static void put_mapped_fmt(uint32_t ref, uint32_t pay_off, uint64_t mapping, uint32_t tag, uint32_t fmt) {
    uint8_t h[20 + 0x38]; memset(h, 0, sizeof h);
    uint32_t sz = tag == 0x2f ? 48u : 0x38u; memcpy(h, &mapping, 8); memcpy(h + 8, &tag, 4); memcpy(h + 12, &sz, 4); memcpy(h + 16, &ref, 4);
    uint8_t *d = h + 20;
    if (tag == 0x39) { d[0] = 2; d[1] = (uint8_t)fmt; d[2] = (uint8_t)(fmt >> 8); } else { d[0] = 2; d[2] = (uint8_t)fmt; d[3] = (uint8_t)(fmt >> 8); }
    va_write(VA_PAY + pay_off, h, sizeof h);
    entry(ref, 11, sizeof h, VA_PAY + pay_off);
}
static void put_mapped(uint32_t ref, uint32_t pay_off, uint64_t mapping, uint32_t tag) { put_mapped_fmt(ref, pay_off, mapping, tag, 80); }
static void build_objects(void) {
    const float v[8] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f, 0.0f, 0.0f };
    va_write((uint64_t)VPN_VB << 14, v, sizeof v);
    { uint8_t h[16] = {0}; uint64_t len = 0x4000; uint32_t vp = VPN_VB; memcpy(h, &len, 8); memcpy(h + 8, &vp, 4); va_write(VA_PAY + 0x200, h, 16); entry(REF_VB, 1, 16, VA_PAY + 0x200); }
    uint8_t pl[16] = {0}; uint32_t ptag = 0xe; memcpy(pl, &ptag, 4);
    va_write(VA_PAY + 0x300, pl, 16);
    entry(REF_PIPE, 7, 16, VA_PAY + 0x300);
    put_mapped(REF_M1, 0x400, MAP_OK, 0x39);
    put_mapped(REF_M2, 0x480, MAP_OK, 0x34);      /* a v1 description (tag != 0x39) over the same mapping */
    put_mapped(REF_M3, 0x500, MAP_RGHA, 0x39);
    put_mapped(REF_M4, 0x580, MAP_NONE, 0x39);
    put_mapped(REF_M5, 0x600, MAP_HOLE, 0x39);
    put_mapped(REF_M6, 0x680, MAP_BADLIST, 0x39);
    put_mapped(REF_M7, 0x700, MAP_BADGEOM, 0x39);
    put_mapped(REF_M8, 0x780, MAP_OK2, 0x39);
    put_mapped(REF_MB, 0x880, MAP_B, 0x39);
    put_mapped_fmt(REF_Y, 0x900, MAP_422F, 0x39, 10);
    put_mapped_fmt(REF_C, 0x980, MAP_422F, 0x39, 30);
    put_mapped_fmt(REF_A8, 0xa00, MAP_422F, 0x39, 1);
    put_mapped_fmt(REF_422B, 0xa80, MAP_422F, 0x39, 80);
    put_mapped_fmt(REF_422S, 0xb00, MAP_422F_SHORT, 0x39, 10);
    put_mapped(REF_M9, 0x800, MAP_HALF, 0x2f);
    put_mapped(REF_MHB, 0xb80, MAP_HB, 0x2f);
    put_mapped(REF_BIG, 0xc00, MAP_BIG, 0x2f);   /* the real guest's tag 0x2f, desc_size 48 (v1 layout) */
}

static uint8_t g_cb[4096];
static uint32_t g_cbn;
static void cb_reset(uint32_t type) { g_cbn = 8; memset(g_cb, 0, sizeof g_cb); memcpy(g_cb + 4, &type, 4); }
static void cb_cmd(uint32_t tag, const void *payload, uint32_t n) {
    uint32_t sz = 8 + n;
    memcpy(g_cb + g_cbn, &tag, 4); memcpy(g_cb + g_cbn + 4, &sz, 4);
    if (n) memcpy(g_cb + g_cbn + 8, payload, n);
    g_cbn += sz;
}
static uint32_t cb_finish(uint32_t slot) { memcpy(g_cb, &g_cbn, 4); va_write(((uint64_t)(VPN_CMD + slot) << 14), g_cb, g_cbn); return g_cbn; }
static void cb_pass(uint32_t ref, uint16_t load, const double clear[4]) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    uint8_t *c = r + 0x4c;
    memcpy(c, &ref, 4); memcpy(c + 20, &load, 2);
    uint16_t store = 1; memcpy(c + 22, &store, 2);
    memcpy(c + 0x1c, clear, 32);
    cb_cmd(26, r, sizeof r);
}
static bool g_sc_set; static uint64_t g_sc[4]; static double g_vp[6] = { 0, 0, SW, SH, 0, 1 };
static void cb_render_common(void) {
    cb_cmd(130, g_vp, sizeof g_vp);
    if (g_sc_set) cb_cmd(117, g_sc, sizeof g_sc);
    uint32_t pr = REF_PIPE; cb_cmd(116, &pr, 4);
    uint8_t r[20]; uint32_t idx = 0, cnt = 1, vb = REF_VB; uint64_t off = 0;
    memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &vb, 4); memcpy(r + 12, &off, 8); cb_cmd(125, r, 20);
}
/* one Render segment: pass on `target` (load action, clear colour), optionally a triangle; res = {ref, flags} pairs besides VB / PIPE */
static void run_exec(lagfx_protocol_t *p, uint32_t stamp, uint32_t target, uint16_t load, const double clear[4], bool draw, const uint32_t (*res)[2], uint32_t nres, bool with_cb) {
    uint32_t len = 0;
    if (with_cb) {
        cb_reset(0); cb_pass(target, load, clear); cb_render_common();
        if (draw) { uint8_t r[8] = { 3, 0, 0, 0, 0, 0, 3, 0 }; cb_cmd(1, r, 8); }
        len = cb_finish(0);
    }
    uint32_t w[3 + 2 * 16 + 4], n = 0;
    w[n++] = 1; w[n++] = nres + 2; w[n++] = with_cb ? 1 : 0;
    w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0;
    for (uint32_t i = 0; i < nres; i++) { w[n++] = res[i][0]; w[n++] = res[i][1]; }
    if (with_cb) { uint64_t off = (uint64_t)VPN_CMD << 14, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(p, 0x43, stamp, w, n);
}

static VkShaderModule g_vs, g_fs;
static void rel(void *u) { (void)u; }
static bool resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)ref; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_vs) {
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_spv, .pCode = k_vs_spv };
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_vs) == VK_SUCCESS);
        ci.codeSize = sizeof k_fs_spv, ci.pCode = k_fs_spv;
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_fs) == VK_SUCCESS);
    }
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_vs, out->desc.fragment_shader = g_fs, out->desc.layout = vk->empty_layout;
    out->desc.n_vtx_inputs = 1, out->desc.vtx_in_loc[0] = 0, out->desc.vtx_in_comp[0] = 2, out->desc.vtx_stride = 8;
    out->vertex_buffer_index = 0;
    out->release = rel;
    return true;
}


#define CNT(p) ((p)->diag2.exec.run)
#define NSTEPS 36
#define WB_FLAG4 0
#define WB_IMM   1
#define WB_SWAP  2

/* ---- deterministic random numbers ---- */
static uint64_t g_rs;
static uint32_t rnd(void) { g_rs ^= g_rs << 13; g_rs ^= g_rs >> 7; g_rs ^= g_rs << 17; return (uint32_t)(g_rs >> 11); }
static uint32_t rn(uint32_t n) { return n ? rnd() % n : 0; }

static uint64_t fnv(const uint8_t *b, size_t n, uint64_t h) { for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull; return h; }
static uint8_t *pageB(uint32_t i) { return g_mem + ((uint64_t)(PFN_SURFB + i) << 14); }
/* every byte of the guest's two surfaces (A and B pages, padding included): what the guest can see */
static uint64_t guest_hash(void) { uint64_t h = 1469598103934665603ull; for (uint32_t i = 0; i < 4u; i++) h = fnv(surf_page(i), 0x4000, h); for (uint32_t i = 0; i < 4u; i++) h = fnv(pageB(i), 0x4000, h); return h; }

typedef struct {
    uint64_t trace[NSTEPS + 1];
    uint64_t img_eq, img_act, down_eq, down_act, bands, full, cover, skip, viol, rows_eq, rows_act, why[16], wb, dcopies, drows_t, drows_w, dsaved;
} run_t;

static void capture(run_t *r, lagfx_protocol_t *p) {
    r->img_eq = CNT(p).wbd_img_equiv, r->img_act = CNT(p).wbd_img_actual, r->down_eq = CNT(p).wbd_down_equiv, r->down_act = CNT(p).wbd_down_actual;
    r->bands = CNT(p).wbd_bands, r->full = CNT(p).wbd_full, r->cover = CNT(p).wbd_full_cover, r->skip = CNT(p).wbd_skip_clean, r->viol = CNT(p).wbd_violations;
    r->rows_eq = CNT(p).wbd_rows_equiv, r->rows_act = CNT(p).wbd_rows_actual, r->wb = CNT(p).mapped_written_back;
    memcpy(r->why, CNT(p).wbd_full_why, sizeof r->why);
    r->dcopies = CNT(p).wbd_diff_copies, r->drows_t = CNT(p).wbd_diff_rows_total, r->drows_w = CNT(p).wbd_diff_rows_written, r->dsaved = CNT(p).wbd_diff_bytes_saved;
}

/* random guest bytes without half-float NaN / Inf (bit 14 of every odd byte cleared): an image round trip need not keep NaN payloads, and that is not what this test is about */
static uint8_t rbyte(uint32_t k) { uint8_t b = (uint8_t)rnd(); return (k & 1u) ? (uint8_t)(b & 0xbfu) : b; }

static void setup_run(lagfx_protocol_t **pp, int wbd, int wbmode, uint64_t seed) {
    char v[2] = { (char)('0' + wbd), 0 };
    if (wbd) setenv("LAGFX_WB_DIRTY", v, 1); else unsetenv("LAGFX_WB_DIRTY");
    if (wbmode == WB_IMM) setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    else if (wbmode == WB_SWAP) setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "swap", 1);
    else unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    lagfx_protocol_t *p = mk();
    def_task(p, 1);
    build_objects(); surf_lists();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_rs = seed * 0x9e3779b97f4a7c15ull + 12345u; if (!g_rs) g_rs = 1;
    for (uint32_t i = 0; i < 4u; i++) for (uint32_t k = 0; k < 0x4000; k++) surf_page(i)[k] = rbyte(k), pageB(i)[k] = rbyte(k);
    g_remap_list = 0; g_sc_set = false; g_vp[0] = 0, g_vp[1] = 0, g_vp[2] = SW, g_vp[3] = SH;
    *pp = p;
}
static void end_run(lagfx_protocol_t *p) { lagfx_a64_res_destroy(p); free(p); }

static uint32_t tgt_ref(int fmt) { return fmt ? REF_M9 : REF_M1; }
static uint32_t src_ref(int fmt) { return fmt ? REF_MHB : REF_MB; }
static uint32_t px_bytes(int fmt) { return fmt ? 8u : 4u; }
static uint8_t *cur_row(int fmt, bool remapped, uint32_t y) {
    const uint64_t off = SFIRST + (uint64_t)y * (fmt ? HROW : SROW);
    uint8_t *base = remapped ? pageB(0) : surf_page(0);
    return base + off;
}

/* one exec that goes through the whole protocol: a pass on the target (load action, optional scissor / viewport, optional draw) */
static uint32_t g_stamp;
static void pass_exec(lagfx_protocol_t *p, int fmt, uint32_t flags, uint16_t load, bool draw) {
    static const double col[4] = { 0.25, 0.5, 0.75, 1.0 };
    double c[4]; for (int i = 0; i < 4; i++) c[i] = col[(i + (int)rn(4)) & 3];
    const uint32_t res[1][2] = { { tgt_ref(fmt), flags } };
    run_exec(p, ++g_stamp, tgt_ref(fmt), load, c, draw, res, 1, true);
    assert(cell(1) == g_stamp);
}
static void rnd_region(int surf_h, bool allow_unset) {
    g_sc_set = !(allow_unset && rn(4) == 0);
    if (g_sc_set) {
        uint32_t y = rn((uint32_t)surf_h), h = 1 + rn(24); uint32_t x = rn(SW), w = 1 + rn(SW);
        if (rn(5) == 0) y = (uint32_t)surf_h + rn(3);   /* partly / fully off the bottom */
        g_sc[0] = x, g_sc[1] = y, g_sc[2] = w, g_sc[3] = h;
    }
    g_vp[0] = 0, g_vp[1] = 0, g_vp[2] = SW, g_vp[3] = SH;
    if (rn(3) == 0) { g_vp[0] = rn(8), g_vp[1] = rn(8), g_vp[2] = 24 + rn(SW - 24), g_vp[3] = 24 + rn(SH - 24); }
}

/* raw image copy B -> target rows [ry, ry + rh) recorded straight into the exec's command buffer: what a compute kernel / unmodelled writer does. hook: tell the library (lagfx_a64_res_tex_written) */
static void raw_exec(lagfx_protocol_t *p, int fmt, uint32_t flags, uint32_t ry, uint32_t rh, bool hook, bool note_rows, uint32_t nr0, uint32_t nr1) {
    uint32_t wire[4] = { tgt_ref(fmt), flags, src_ref(fmt), 1 };
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, 1, (const uint8_t *)wire, 2);
    assert(x);
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, tgt_ref(fmt)), *s = lagfx_a64_res_object(x, src_ref(fmt));
    assert(o && s && o->img && s->img);
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(lagfx_a64_res_cmdbuf(x), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VkImageCopy cp = { .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .srcOffset = { 0, (int32_t)ry, 0 }, .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .dstOffset = { 0, (int32_t)ry, 0 }, .extent = { SW, rh, 1 } };
    vkCmdCopyImage(lagfx_a64_res_cmdbuf(x), s->img, VK_IMAGE_LAYOUT_GENERAL, o->img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    if (note_rows) lagfx_a64_res_rows_note(x, o, nr0, nr1);
    if (hook) lagfx_a64_res_tex_written(x, o);
    assert(lagfx_a64_res_end(x) == LAGFX_A64_DONE);
}

/* blit 300 (buffer -> texture) of the vertex buffer's bytes into rows [oy, oy + ch) at x = ox */
static void blit_exec(lagfx_protocol_t *p, int fmt, uint32_t flags, uint32_t ox, uint32_t oy, uint32_t cw, uint32_t ch) {
    uint8_t rnd_bytes[256]; for (uint32_t i = 0; i < sizeof rnd_bytes; i++) rnd_bytes[i] = rbyte(i);
    for (uint32_t off = 64; off + sizeof rnd_bytes <= 0x4000; off += sizeof rnd_bytes) va_write(((uint64_t)VPN_VB << 14) + off, rnd_bytes, sizeof rnd_bytes);
    uint32_t wire[4] = { tgt_ref(fmt), flags, REF_VB, 1 };
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, 1, (const uint8_t *)wire, 2);
    assert(x);
    uint8_t r[0x58]; memset(r, 0, sizeof r);
    uint32_t b = REF_VB, t = tgt_ref(fmt); uint64_t so = 64, row = (uint64_t)cw * px_bytes(fmt), img = row * ch, w = cw, h = ch, d = 1, oxx = ox, oyy = oy, oz = 0;
    memcpy(r, &b, 4); memcpy(r + 4, &t, 4); memcpy(r + 8, &so, 8); memcpy(r + 0x10, &row, 8); memcpy(r + 0x18, &img, 8);
    memcpy(r + 0x20, &w, 8); memcpy(r + 0x28, &h, 8); memcpy(r + 0x30, &d, 8); memcpy(r + 0x38, &oxx, 8); memcpy(r + 0x40, &oyy, 8); memcpy(r + 0x48, &oz, 8);
    assert(lagfx_a64_blit_op(p, 300, r, sizeof r) == 1);
    assert(lagfx_a64_res_end(x) == LAGFX_A64_DONE);
}

/* blit 303 (image -> image) from the second surface (src_ref) into rows [oy, oy + ch) of the target at x = ox (the same box on both sides, so the result is deterministic) */
static void blit303_exec(lagfx_protocol_t *p, int fmt, uint32_t flags, uint32_t ox, uint32_t oy, uint32_t cw, uint32_t ch) {
    uint32_t wire[4] = { tgt_ref(fmt), flags, src_ref(fmt), 1 };
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, 1, (const uint8_t *)wire, 2);
    assert(x);
    uint8_t r[0x58]; memset(r, 0, sizeof r);
    uint32_t a = src_ref(fmt), b = tgt_ref(fmt); uint64_t sx = ox, sy = oy, sz0 = 0, w = cw, h = ch, d = 1, dx = ox, dy = oy, dz = 0;
    memcpy(r, &a, 4); memcpy(r + 4, &b, 4); memcpy(r + 8, &sx, 8); memcpy(r + 0x10, &sy, 8); memcpy(r + 0x18, &sz0, 8);
    memcpy(r + 0x20, &w, 8); memcpy(r + 0x28, &h, 8); memcpy(r + 0x30, &d, 8); memcpy(r + 0x38, &dx, 8); memcpy(r + 0x40, &dy, 8); memcpy(r + 0x48, &dz, 8);
    assert(lagfx_a64_blit_op(p, 303, r, sizeof r) == 1);
    assert(lagfx_a64_res_end(x) == LAGFX_A64_DONE);
}

/* one randomized sequence; the same (seed, fmt, wbmode) must give the same guest-visible trace for every LAGFX_WB_DIRTY */
static bool g_final_pull;   /* DIFF passes: a guest CPU write that no exec announced is overwritten by the full write-back and kept by a row diff (the documented difference); the sequence ends with an announcing exec so the traces are comparable */
static void do_run(run_t *out, int wbd, int fmt, int wbmode, uint64_t seed, int mutation) {
    lagfx_protocol_t *p;
    setup_run(&p, wbd, wbmode, seed);
    lagfx_a64_test_wbd_mutation = mutation;
    memset(out, 0, sizeof *out);
    const uint32_t wf = wbmode == WB_FLAG4 ? 6u : 2u;
    bool need_pull = true, remapped = false, force_exec = false;
    for (int step = 0; step < NSTEPS; step++) {
        uint32_t op = rn(100);
        if (force_exec && op >= 70u) op = rn(70u);   /* a guest write / remap is followed by an exec that re-reads the surface (flag 1) before anything writes the image back */
        const uint32_t fl = wf | (need_pull ? 1u : 0u);
        if (op < 30u) { rnd_region(SH, true); pass_exec(p, fmt, fl, 1, true); need_pull = false; force_exec = false; }
        else if (op < 38u) { rnd_region(SH, true); pass_exec(p, fmt, fl, 2, rn(2) != 0); need_pull = false; force_exec = false; }
        else if (op < 42u) { rnd_region(SH, true); pass_exec(p, fmt, fl, 0, true); need_pull = false; force_exec = false; }
        else if (op < 46u) { pass_exec(p, fmt, fl, 1, false); need_pull = false; force_exec = false; }   /* flagged GPU write, no pass: nothing tracked */
        else if (op < 56u) { uint32_t ry = rn(SH - 1), rh = 1 + rn(SH - ry - 1 > 20 ? 20 : SH - ry - 1); raw_exec(p, fmt, fl, ry, rh, true, false, 0, 0); need_pull = false; force_exec = false; }
        else if (op < 66u) { uint32_t cw = 1 + rn(SW), ch = 1 + rn(12), ox = rn(SW - cw + 1), oy = rn(SH - ch + 1); if (rn(2)) blit303_exec(p, fmt, fl, ox, oy, cw, ch); else blit_exec(p, fmt, fl, ox, oy, cw, ch); need_pull = false; force_exec = false; }
        else if (op < 70u) { rnd_region(SH, false); g_sc[1] = rn(20); g_sc[3] = 1 + rn(3); pass_exec(p, fmt, fl, 1, true); need_pull = false; force_exec = false; }   /* a thin band near the top */
        else if (op < 82u) {   /* guest CPU writes some rows (pixel bytes only) */
            uint32_t y0 = rn(SH), n = 1 + rn(10);
            for (uint32_t y = y0; y < y0 + n && y < SH; y++) { uint8_t *rp = cur_row(fmt, remapped, y); for (uint32_t k = 0; k < SW * px_bytes(fmt); k++) rp[k] = rbyte(k); }
            need_pull = true; force_exec = true;
        }
        else if (op < 86u) { remapped = !remapped; g_remap_list = remapped ? (uint64_t)PFN_LISTB << 14 : 0; need_pull = true; force_exec = true; }
        else if (op < 92u) lagfx_a64_res_display_swap(p);
        else if (op < 97u) { uint32_t refs[1] = { tgt_ref(fmt) }; lagfx_a64_res_sync_to_guest(p, 1, refs, 1); }
        else { const uint32_t res[1][2] = { { tgt_ref(fmt), fl } }; static const double z[4] = { 0, 0, 0, 0 }; run_exec(p, ++g_stamp, tgt_ref(fmt), 1, z, false, res, 1, false); need_pull = false; force_exec = false; }   /* flagged, no command buffer at all */
        out->trace[step] = guest_hash();
        if (getenv("WBD_TRACE")) fprintf(stderr, "wbd=%d fmt=%d wbmode=%d step %d op %u sc=%d [%llu %llu %llu %llu] hash %016llx\n", wbd, fmt, wbmode, step, op, g_sc_set, (unsigned long long)g_sc[0], (unsigned long long)g_sc[1], (unsigned long long)g_sc[2], (unsigned long long)g_sc[3], (unsigned long long)out->trace[step]);
    }
    if (g_final_pull && need_pull) { rnd_region(SH, false); pass_exec(p, fmt, wf | 1u, 1, true); }
    lagfx_a64_res_display_swap(p);
    out->trace[NSTEPS] = guest_hash();
    capture(out, p);
    lagfx_a64_test_wbd_mutation = 0;
    end_run(p);
}

static int first_diff(const run_t *a, const run_t *b) { for (int i = 0; i <= NSTEPS; i++) if (a->trace[i] != b->trace[i]) return i; return -1; }

/* ---- scenarios with exact expectations ---- */
static uint64_t a_hash(void) { uint64_t h = 1469598103934665603ull; for (uint32_t i = 0; i < 4u; i++) h = fnv(surf_page(i), 0x4000, h); return h; }

/* A: a clear pass writes everything (baseline), then a Load pass with a 4-row scissor, a raw writer the tracking does not see (rows 30..39) and a guest CPU write the next pass does not re-read.
 * kind 0 = the unseen writer only, kind 1 = the documented difference (guest CPU rows outside the band survive with LAGFX_WB_DIRTY=1; the full copy overwrites them with the image) */
static void scen(run_t *out, int wbd, int kind, uint64_t *ahash, uint8_t *probe) {
    lagfx_protocol_t *p;
    setup_run(&p, wbd, WB_FLAG4, 77);
    g_sc_set = false; g_vp[2] = SW, g_vp[3] = SH;
    pass_exec(p, 0, 6u | 1u, 2, true);                       /* clear + draw, pulls the random guest bytes first, writes back every row */
    if (kind == 0) {
        raw_exec(p, 0, 6u, 30, 10, false, true, 0, 4);       /* rows 30..39 written by a writer nobody told the library about; the tracking says rows 0..3 */
    } else {
        g_sc_set = true; g_sc[0] = 0, g_sc[1] = 10, g_sc[2] = SW, g_sc[3] = 4;
        pass_exec(p, 0, 6u, 1, true);                        /* band: rows 10..13 */
        for (uint32_t y = 50; y < 60; y++) memset(cur_row(0, false, y), 0x5a, SW * 4u);   /* the guest CPU writes rows 50..59 and does NOT flag the surface */
        pass_exec(p, 0, 6u, 1, true);                        /* another band pass: the image still has the pre-write rows 50..59 */
        *probe = cur_row(0, false, 55)[8];
    }
    *ahash = a_hash();
    capture(out, p);
    end_run(p);
}

/* the reasons that cannot occur in the random mix: a failed write-back (descriptor unreadable at the finish) and a remap detected at a finish; both are followed by a FULL copy, and the guest ends up identical to the full write-back */
static uint64_t scen_reason(run_t *out, int wbd, int kind) {
    lagfx_protocol_t *p;
    setup_run(&p, wbd, WB_FLAG4, 91);
    g_sc_set = false;
    pass_exec(p, 0, 6u | 1u, 2, true);                       /* baseline */
    g_sc_set = true; g_sc[0] = 0, g_sc[1] = 10, g_sc[2] = SW, g_sc[3] = 4;
    if (kind == 0) {
        lagfx_a64_test_hook = 4;                             /* this write-back finds the descriptor unreadable: owed, nothing trusted */
        pass_exec(p, 0, 6u, 1, true);
        assert(lagfx_a64_test_hook == 0);
        g_sc[1] = 40;
        pass_exec(p, 0, 6u, 1, true);                        /* rows 40..43 are the new band, but the failed one's rows must come along: a full copy */
    } else {
        g_remap_list = (uint64_t)PFN_LISTB << 14;            /* the guest re-maps the surface; this exec does not re-read it (no flag 1): the finish drops the write-back */
        pass_exec(p, 0, 6u, 1, true);
        g_remap_list = 0;                                    /* back to the pages the mirror was taken from */
        g_sc[1] = 40;
        pass_exec(p, 0, 6u, 1, true);
    }
    capture(out, p);
    uint64_t h = guest_hash();
    end_run(p);
    return h;
}

/* ---- 1080p measurement (--bench): lavapipe, NOT device data ---- */
static void big_lists(void) {
    uint32_t *l = (uint32_t *)(g_mem + ((uint64_t)PFN_LISTBIG << 14));
    const uint32_t np = (uint32_t)(((uint64_t)BROW * BH + 0x3fffu) >> 14);
    for (uint32_t i = 0; i < np; i++) l[i] = ((PFN_BIG0 + i) << 2) | 1u;
}
static void bench_one(const char *name, int wbd, int shape, int nexec) {
    char v[2] = { (char)('0' + wbd), 0 };
    if (wbd) setenv("LAGFX_WB_DIRTY", v, 1); else unsetenv("LAGFX_WB_DIRTY");
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    lagfx_protocol_t *p = mk();
    def_task(p, 1); build_objects(); surf_lists(); big_lists();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_vp[0] = 0, g_vp[1] = 0, g_vp[2] = BW, g_vp[3] = BH;
    static const double col[4] = { 0.3, 0.6, 0.9, 1 };
    for (int i = 0; i < nexec; i++) {
        const uint32_t res[1][2] = { { REF_BIG, 2u | (i == 0 ? 1u : 0u) } };
        g_sc_set = shape != 2;
        if (shape == 0) g_sc[0] = 0, g_sc[1] = (uint64_t)(i * 37) % (BH - 32), g_sc[2] = BW, g_sc[3] = 32;           /* small update rectangle */
        if (shape == 1) g_sc[0] = 0, g_sc[1] = 0, g_sc[2] = BW, g_sc[3] = BH / 2;                                  /* top half */
        run_exec(p, 100 + (uint32_t)i, REF_BIG, shape == 2 ? 2 : 1, col, true, res, 1, true);
    }
    printf("BENCH %-26s wbd=%d execs=%d written_back=%llu mapped_bytes_down=%llu (MB %.1f)  bytes_down_full_equiv=%llu bytes_down_actual=%llu  img_full_equiv=%llu img_actual=%llu  bands=%llu full=%llu skip=%llu\n",
           name, wbd, nexec, (unsigned long long)CNT(p).mapped_written_back, (unsigned long long)CNT(p).mapped_bytes_down, (double)CNT(p).mapped_bytes_down / 1048576.0,
           (unsigned long long)CNT(p).wbd_down_equiv, (unsigned long long)CNT(p).wbd_down_actual, (unsigned long long)CNT(p).wbd_img_equiv, (unsigned long long)CNT(p).wbd_img_actual,
           (unsigned long long)CNT(p).wbd_bands, (unsigned long long)CNT(p).wbd_full, (unsigned long long)CNT(p).wbd_skip_clean);
    end_run(p);
}

int main(int argc, char **argv) {
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    if (argc > 1 && !strcmp(argv[1], "--bench")) {
        for (int shape = 0; shape < 3; shape++) for (int wbd = 0; wbd < 2; wbd++) bench_one(shape == 0 ? "32-row update rectangle" : shape == 1 ? "top half" : "full clear each exec", wbd, shape, 12);
        return 0;
    }
    static run_t r0, r1, r2;
    uint64_t tot_img_eq = 0, tot_img_act = 0, tot_down_eq = 0, tot_down_act = 0, tot_bands = 0, tot_skip = 0, tot_full = 0, tot_why[16] = {0}, tot_viol = 0, runs = 0, tot_skip_pass = 0;

    /* 1. identical guest-visible results for 0 / 1 / 2, every format and write-back mode; second pass with LAGFX_WB_DIRTY_SKIP_CLEAN=1 */
    for (int skip_pass = 0; skip_pass < 2; skip_pass++) {
    if (skip_pass) setenv("LAGFX_WB_DIRTY_SKIP_CLEAN", "1", 1); else unsetenv("LAGFX_WB_DIRTY_SKIP_CLEAN");
    for (int fmt = 0; fmt < 2; fmt++) for (int wbmode = 0; wbmode < 3; wbmode++) for (uint64_t seed = 1; seed <= 6; seed++) {
        do_run(&r0, 0, fmt, wbmode, seed, 0);
        do_run(&r1, 1, fmt, wbmode, seed, 0);
        do_run(&r2, 2, fmt, wbmode, seed, 0);
        int d1 = first_diff(&r0, &r1), d2 = first_diff(&r0, &r2);
        if (d1 >= 0 || d2 >= 0) printf("MISMATCH fmt=%d wbmode=%d seed=%llu: dirty=1 first differs at step %d, dirty=2 at step %d\n", fmt, wbmode, (unsigned long long)seed, d1, d2);
        assert(d1 < 0 && d2 < 0);
        assert(r2.viol == 0 && r1.viol == 0);                         /* the tracking never missed a writer */
        assert(r0.wb == r1.wb || r1.wb <= r0.wb + 8);                 /* same number of write-backs up to retry noise (not asserted tighter: a skipped band is still a finished write-back) */
        assert(r1.img_act <= r1.img_eq && r1.down_act <= r1.down_eq);
        assert(r0.img_act == r0.img_eq && r0.down_act == r0.down_eq);  /* switch off: everything is a full copy */
        tot_img_eq += r1.img_eq, tot_img_act += r1.img_act, tot_down_eq += r1.down_eq, tot_down_act += r1.down_act, tot_bands += r1.bands, tot_skip += r1.skip, tot_full += r1.full, tot_viol += r2.viol, runs++;
        for (int k = 0; k < 16; k++) tot_why[k] += r1.why[k];
        if (skip_pass) tot_skip_pass += r1.skip;
    }
    }
    unsetenv("LAGFX_WB_DIRTY_SKIP_CLEAN");
    assert(tot_skip_pass > 0);
    assert(tot_bands > 0 && tot_img_act < tot_img_eq && tot_down_act < tot_down_eq);
    printf("PASS: %llu randomized sequences x %d steps (BGRA and RGhA, flag-4 / immediate / swap write-back, with and without LAGFX_WB_DIRTY_SKIP_CLEAN): guest pages byte-identical after every step for LAGFX_WB_DIRTY=0, 1, 2; mode 2 found 0 rows changed outside a band\n", (unsigned long long)runs, NSTEPS);
    printf("INFO: mode 1 over these sequences: bands=%llu skipped_clean=%llu full=%llu | image->staging %llu of %llu bytes (%.1f%%), staging->guest %llu of %llu bytes (%.1f%%) | full-copy reasons:",
           (unsigned long long)tot_bands, (unsigned long long)tot_skip, (unsigned long long)tot_full, (unsigned long long)tot_img_act, (unsigned long long)tot_img_eq, 100.0 * (double)tot_img_act / (double)tot_img_eq,
           (unsigned long long)tot_down_act, (unsigned long long)tot_down_eq, 100.0 * (double)tot_down_act / (double)tot_down_eq);
    for (int k = 1; k < 16; k++) if (tot_why[k]) printf(" %s=%llu", lagfx_a64_wbd_why_name((unsigned)k), (unsigned long long)tot_why[k]);
    printf(" (random mix, not a workload model)\n");
    assert(tot_why[5] > 0 && tot_why[7] > 0 && tot_why[11] > 0 && tot_why[13] > 0);   /* stale-without-tracked-write, load_not_load, blit, tex_written and clean_sync all occurred */
    assert(tot_why[9] == 0);   /* blit into level 0 / slice 0 is now marked by its destination rows (ms_mark_blit_dst), no longer as a whole-surface write */

    /* 2. mutation: a band one row short (bottom, then top) must be seen: by the guest trace in mode 1, by the staging check in mode 2 */
    for (int mut = 1; mut <= 2; mut++) {
        unsigned diffs = 0, viols = 0, runs_m = 0;
        for (int fmt = 0; fmt < 2; fmt++) for (int wbmode = 0; wbmode < 3; wbmode++) for (uint64_t seed = 1; seed <= 6; seed++) {
            do_run(&r0, 0, fmt, wbmode, seed, 0);
            do_run(&r1, 1, fmt, wbmode, seed, mut);
            do_run(&r2, 2, fmt, wbmode, seed, mut);
            if (first_diff(&r0, &r1) >= 0) diffs++;
            if (r2.viol) viols++;
            runs_m++;
        }
        printf("INFO: mutation %d (%s): %u of %u sequences differ from the full write-back in mode 1, %u flagged by the mode-2 staging check\n", mut, mut == 1 ? "band loses its last row" : "band loses its first row", diffs, runs_m, viols);
        assert(diffs > 0 && viols > 0);
    }
    printf("PASS: mutation check: a band one row too short is detected (guest bytes differ in mode 1, rows-outside-band violation in mode 2)\n");

    /* 2b. LAGFX_WB_DIRTY_DIFF=1 (with mode 1): the full copies write only rows that differ from what the last write-back left in the guest; guest bytes identical to the full write-back, rows really skipped */
    { uint64_t tot_rows = 0, tot_w = 0, tot_saved = 0, copies = 0;
      g_final_pull = true;
      for (int fmt = 0; fmt < 2; fmt++) for (int wbmode = 0; wbmode < 3; wbmode++) for (uint64_t seed = 1; seed <= 6; seed++) {
          unsetenv("LAGFX_WB_DIRTY_DIFF");
          do_run(&r0, 0, fmt, wbmode, seed, 0);
          setenv("LAGFX_WB_DIRTY_DIFF", "1", 1);
          do_run(&r1, 1, fmt, wbmode, seed, 0);
          do_run(&r2, 2, fmt, wbmode, seed, 0);   /* the switch has no effect in mode 2 (verify only) */
          unsetenv("LAGFX_WB_DIRTY_DIFF");
          int d1 = first_diff(&r0, &r1), d2 = first_diff(&r0, &r2);
          if (d1 >= 0 || d2 >= 0) printf("DIFF MISMATCH fmt=%d wbmode=%d seed=%llu: step %d / %d\n", fmt, wbmode, (unsigned long long)seed, d1, d2);
          assert(d1 < 0 && d2 < 0);
          assert(r1.viol == 0 && r2.viol == 0 && r2.dcopies == 0);
          assert(r1.drows_w <= r1.drows_t);
          tot_rows += r1.drows_t, tot_w += r1.drows_w, tot_saved += r1.dsaved, copies += r1.dcopies;
      }
      unsetenv("LAGFX_WB_DIRTY_DIFF");
      do_run(&r1, 1, 0, 1, 1, 0);
      assert(r1.dcopies == 0);   /* off by default: no diff copy, no counters */
      printf("INFO: LAGFX_WB_DIRTY_DIFF=1 over these sequences: %llu diff copies, %llu of %llu rows written (%.1f%%), %llu bytes not written\n", (unsigned long long)copies, (unsigned long long)tot_w, (unsigned long long)tot_rows, tot_rows ? 100.0 * (double)tot_w / (double)tot_rows : 0.0, (unsigned long long)tot_saved);
      assert(copies > 0 && tot_w < tot_rows && tot_saved > 0);
      /* mutation: the last row of every run left out (3) / no invalidation after a pull (4) must change the guest bytes of some sequence */
      for (int mut = 3; mut <= 4; mut++) {
          unsigned diffs = 0, n = 0;
          for (int fmt = 0; fmt < 2; fmt++) for (int wbmode = 0; wbmode < 3; wbmode++) for (uint64_t seed = 1; seed <= 24; seed++) {
              unsetenv("LAGFX_WB_DIRTY_DIFF");
              do_run(&r0, 0, fmt, wbmode, seed, 0);
              setenv("LAGFX_WB_DIRTY_DIFF", "1", 1);
              do_run(&r1, 1, fmt, wbmode, seed, mut);
              unsetenv("LAGFX_WB_DIRTY_DIFF");
              if (first_diff(&r0, &r1) >= 0) diffs++;
              n++;
          }
          printf("INFO: diff mutation %d (%s): %u of %u sequences differ from the full write-back\n", mut, mut == 3 ? "last row of each run missing" : "no invalidation after a pull", diffs, n);
          assert(diffs > 0);
      }
      g_final_pull = false;
      printf("PASS: LAGFX_WB_DIRTY_DIFF=1: guest bytes identical to the full write-back on every sequence, unchanged rows skipped, both diff mutations detected\n"); }

    /* 3. a writer the tracking cannot see: mode 1 loses its rows, mode 2 reports it */
    { uint64_t h0, h1, h2; uint8_t pr; scen(&r0, 0, 0, &h0, &pr); scen(&r1, 1, 0, &h1, &pr); scen(&r2, 2, 0, &h2, &pr);
      assert(h0 != h1);                      /* rows 30..39 never reached the guest */
      assert(h0 == h2);                      /* mode 2 copies everything */
      assert(r2.viol == 1);
      printf("PASS: an unseen writer (raw copy into rows 30..39 with only rows 0..3 tracked) is reported by LAGFX_WB_DIRTY=2 (violations=%llu); mode 1 would have lost those rows (why the switch stays off by default)\n", (unsigned long long)r2.viol); }

    /* 4. the documented difference: guest CPU writes outside the band that the exec list does not announce */
    { uint64_t h0, h1; uint8_t p0, p1; scen(&r0, 0, 1, &h0, &p0); scen(&r1, 1, 1, &h1, &p1);
      assert(p1 == 0x5a);                    /* kept by the band write-back */
      assert(p0 != 0x5a);                    /* the full write-back overwrote the guest's rows with the (older) image */
      assert(h0 != h1);
      printf("PASS: documented difference: an unannounced guest CPU write outside the band survives with LAGFX_WB_DIRTY=1 (byte %02x) and is overwritten by the full write-back (byte %02x)\n", p1, p0); }

    /* 5. full-copy reasons that need a staged failure */
    for (int kind = 0; kind < 2; kind++) {
        uint64_t h0 = scen_reason(&r0, 0, kind), h1 = scen_reason(&r1, 1, kind);
        const unsigned want = kind == 0 ? 3u : 2u;   /* failed_writeback / remap */
        assert(h0 == h1);
        printf("INFO: reason scenario %d: full=%llu bands=%llu skip=%llu why=[%llu %llu %llu %llu %llu %llu %llu %llu]\n", kind, (unsigned long long)r1.full, (unsigned long long)r1.bands, (unsigned long long)r1.skip, (unsigned long long)r1.why[0], (unsigned long long)r1.why[1], (unsigned long long)r1.why[2], (unsigned long long)r1.why[3], (unsigned long long)r1.why[4], (unsigned long long)r1.why[5], (unsigned long long)r1.why[6], (unsigned long long)r1.why[7]);
        assert(r1.why[want] == 1 && r1.full == 2 && r1.bands == 1);   /* the clear pass (full), one band, then the full copy that carries the reason */
        printf("PASS: after a %s the next copy is a full one (reason %s=1) and the guest bytes equal the full write-back's\n", kind == 0 ? "failed write-back" : "remap seen at a finish", lagfx_a64_wbd_why_name(want));
    }

    /* 6. counters of the first sequence of mode 1: reasons are the documented names, nothing negative */
    assert(!strcmp(lagfx_a64_wbd_why_name(1), "baseline") && !strcmp(lagfx_a64_wbd_why_name(5), "stale_no_tracked_write"));
    printf("INFO: validation messages: %llu\n", (unsigned long long)lagfx_vk_validation_msg_count);
    assert(lagfx_vk_validation_msg_count == 0);
    printf("PASS: wb-dirty (LAGFX_WB_DIRTY) on lavapipe\n");
    unsetenv("LAGFX_WB_DIRTY"); unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    lagfx_device_free(g_dev); free(g_mem);
    return 0;
}
