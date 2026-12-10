/* G1 duplicate write-back elimination (LAGFX_WB_G1=1, default off; src/protocol/arm64_resources.c g1_check): scenarios that must skip / must keep the full copy, randomized equivalence with G1 off, mutation checks of every safety
 * condition. Harness copied from wb-dirty-unit.c (which follows). lavapipe only; NOT verified on a hardware GPU.
 * Original header of the harness: Dirty-row write-back (LAGFX_WB_DIRTY, docs/writeback-dirty-region.md) on lavapipe with validation: randomized exec sequences over a mapped display surface (render passes with random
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
#define SURF_PFN0 64u
static void (*g_wr_hook)(void);
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false;
    if (len == 4 && gpa == ((uint64_t)STAMP_PFN << 14) + 4 && g_nstamps < 256) { memcpy(&g_stamps[g_nstamps++], src, 4); atomic_store(&g_last_stamp, g_stamps[g_nstamps - 1]); } memcpy(g_mem + gpa, src, len);
    if (g_wr_hook && len >= 256 && gpa >= ((uint64_t)SURF_PFN0 << 14) && gpa < ((uint64_t)(SURF_PFN0 + 4u) << 14)) g_wr_hook();   /* fault injection: the guest CPU writes right after a chunk of a surface write-back */
    return true; }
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
static int g_desc_write_n; static void (*g_desc_write_fn)(void);
static int g_desc_fail_n;   /* the next n descriptor lookups fail (fault injection) */
static uint64_t g_remap_list;   /* nonzero: MAP_OK / MAP_HALF are served with this page list (the guest re-mapped the surface) */
static bool get_desc(void *o, uint32_t id, uint8_t *out, size_t cap, size_t *len) {
    g_get_calls++; g_last_opaque = o; if (id < 32u) g_seen_ids_mask |= 1u << id;
    if (g_desc_fail_n > 0) { g_desc_fail_n--; return false; }
    if (g_desc_write_n > 0 && (id == MAP_OK || id == MAP_HALF) && --g_desc_write_n == 0 && g_desc_write_fn) g_desc_write_fn();   /* fault injection: the guest CPU writes at the k-th lookup of the surface's descriptor */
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
    uint64_t img_eq, img_act, down_eq, down_act, bands, full, cover, skip, viol, rows_eq, rows_act, why[16], wb, g1_skip, g1_bytes, g1_fb[12];
} run_t;

static void capture(run_t *r, lagfx_protocol_t *p) {
    r->img_eq = CNT(p).wbd_img_equiv, r->img_act = CNT(p).wbd_img_actual, r->down_eq = CNT(p).wbd_down_equiv, r->down_act = CNT(p).wbd_down_actual;
    r->bands = CNT(p).wbd_bands, r->full = CNT(p).wbd_full, r->cover = CNT(p).wbd_full_cover, r->skip = CNT(p).wbd_skip_clean, r->viol = CNT(p).wbd_violations;
    r->rows_eq = CNT(p).wbd_rows_equiv, r->rows_act = CNT(p).wbd_rows_actual, r->wb = CNT(p).mapped_written_back;
    memcpy(r->why, CNT(p).wbd_full_why, sizeof r->why);
    r->g1_skip = CNT(p).g1_skipped, r->g1_bytes = CNT(p).g1_skipped_bytes, memcpy(r->g1_fb, CNT(p).g1_fallback, sizeof r->g1_fb);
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
    lagfx_a64_res_display_swap(p);
    out->trace[NSTEPS] = guest_hash();
    capture(out, p);
    lagfx_a64_test_wbd_mutation = 0;
    end_run(p);
}

static int first_diff(const run_t *a, const run_t *b) { for (int i = 0; i <= NSTEPS; i++) if (a->trace[i] != b->trace[i]) return i; return -1; }

/* ---- G1 scenarios ---- */
static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; if (!g_quiet) { printf("  CHECK FAILED %s:%d: %s -- ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static bool g_quiet;
enum { FB_NO_BASELINE = 1, FB_DIRTY, FB_STALE, FB_PENDING, FB_IDENT, FB_PLANE, FB_DESC, FB_HASH, FB_GUEST, FB_WBD2 };
static void sync1(lagfx_protocol_t *p, int fmt) { uint32_t refs[1] = { tgt_ref(fmt) }; lagfx_a64_res_sync_to_guest(p, 1, refs, 1); }
static void guest_cpu_write(int fmt) { for (uint32_t y = 10; y < 14; y++) { uint8_t *rp = cur_row(fmt, false, y); for (uint32_t k = 0; k < SW * px_bytes(fmt); k++) rp[k] = rbyte(k); } }
static uint32_t g_scen_fmt;
static void hook_write(void) { guest_cpu_write((int)g_scen_fmt); }
static int g_scen_wbd; static bool g_scen_start_hook;   /* scenario knobs: LAGFX_WB_DIRTY value; inject guest writes during the exec's own write-back */
static lagfx_protocol_t *scen_start(int g1, int fmt, uint64_t seed) {
    if (g1) setenv("LAGFX_WB_G1", "1", 1); else unsetenv("LAGFX_WB_G1");
    lagfx_protocol_t *p; setup_run(&p, g_scen_wbd, WB_FLAG4, seed);
    g_stamp = 0;
    if (g_scen_start_hook) g_wr_hook = hook_write;
    pass_exec(p, fmt, 6u | 1u, 1, true);   /* pull the guest bytes, draw, flag 4: written back inside the exec -> the G1 baseline */
    g_wr_hook = NULL;
    return p;
}

/* every scenario runs once with G1 off and once with G1 on: identical guest pages at the end (the contract), plus the exact counters of the G1 run */
typedef struct { uint64_t hash, skip; uint64_t fb[12], img_eq, recheck; } scen_t;
static scen_t fin(lagfx_protocol_t *p) { scen_t s; memset(&s, 0, sizeof s); s.hash = guest_hash(); s.skip = CNT(p).g1_skipped; s.img_eq = CNT(p).wbd_img_equiv; s.recheck = CNT(p).g1_recheck_changed; memcpy(s.fb, CNT(p).g1_fallback, sizeof s.fb); end_run(p); return s; }
/* A: two explicit syncs of an untouched surface */
static scen_t scen_A(int g1) { lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 1); sync1(p, g_scen_fmt); sync1(p, g_scen_fmt); return fin(p); }
/* B: the guest CPU writes between two syncs: the explicit sync still overwrites it with the GPU image (existing contract) */
static scen_t scen_B(int g1) { lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 2); sync1(p, g_scen_fmt); guest_cpu_write(g_scen_fmt); sync1(p, g_scen_fmt); return fin(p); }
/* C: a tracked GPU draw between the syncs (no flag 4: not written back by the exec) */
static scen_t scen_C(int g1) { lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 3); sync1(p, g_scen_fmt); g_sc_set = false; pass_exec(p, g_scen_fmt, 2u, 1, true); sync1(p, g_scen_fmt); return fin(p); }
/* D: the exec list says the GPU changes the surface (flag 2) but no writer ran: stale_no_tracked_write */
static scen_t scen_D(int g1) { lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 4); sync1(p, g_scen_fmt); { const uint32_t res[1][2] = { { tgt_ref(g_scen_fmt), 2u } }; static const double z[4] = { 0, 0, 0, 0 }; run_exec(p, ++g_stamp, tgt_ref(g_scen_fmt), 1, z, false, res, 1, false); } sync1(p, g_scen_fmt); return fin(p); }
/* E: the guest re-mapped the surface to another page list that holds the SAME bytes (the hash alone cannot see it) */
static scen_t scen_E(int g1) {
    lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 5); sync1(p, g_scen_fmt);
    for (uint32_t i = 0; i < 4u; i++) memcpy(pageB(i), surf_page(i), 0x4000);
    g_remap_list = (uint64_t)PFN_LISTB << 14; sync1(p, g_scen_fmt); sync1(p, g_scen_fmt); return fin(p);
}
/* F: a copy of this surface is already in flight (another generation) */
static scen_t scen_F(int g1) {
    lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 6); sync1(p, g_scen_fmt);
    const uint32_t mapping = g_scen_fmt ? MAP_HALF : MAP_OK; lagfx_a64_test_ms_force_pending(p, mapping);
    sync1(p, g_scen_fmt); return fin(p);
}
/* G: the descriptor cannot be read at the moment of the check */
static scen_t scen_G(int g1) { lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 7); sync1(p, g_scen_fmt); g_desc_fail_n = 1; sync1(p, g_scen_fmt); g_desc_fail_n = 0; return fin(p); }
/* H: Ref reuse: the guest object is forgotten and made again; the new mirror surface has no baseline */
static scen_t scen_H(int g1) { lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 8); sync1(p, g_scen_fmt); lagfx_a64_res_forget(p, 1, tgt_ref(g_scen_fmt)); pass_exec(p, g_scen_fmt, 6u | 1u, 1, true); sync1(p, g_scen_fmt); return fin(p); }

/* I: a guest CPU write lands between the check in ms_record_down and the completion in ms_finish_down (the k-th descriptor lookup; k = 1..4 so one of them is the finish). G1 re-checks at the finish: the copy is not counted
 * as skipped, the full copy is owed, and after the next explicit sync the guest holds exactly what the old path leaves (same as scen_B). The windows that fall before the check are plain guest_changed fallbacks. */
static scen_t scen_I(int g1, int k) {
    lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 2);
    g_desc_write_n = k, g_desc_write_fn = hook_write; sync1(p, g_scen_fmt); g_desc_write_n = 0, g_desc_write_fn = NULL;
    sync1(p, g_scen_fmt); return fin(p);
}
/* J: the guest CPU writes while / right after the exec's own write-back (the one that makes the baseline): the baseline must be the GPU bytes (staging), not the guest pages read back, so the next sync sees the write and overwrites it */
static scen_t scen_J(int g1) { g_scen_start_hook = true; lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 9); g_scen_start_hook = false; sync1(p, g_scen_fmt); sync1(p, g_scen_fmt); return fin(p); }
/* K: LAGFX_WB_DIRTY=2 (verification): G1 must not take the verification copies away */
static scen_t scen_K(int g1) { g_scen_wbd = 2; lagfx_protocol_t *p = scen_start(g1, g_scen_fmt, 10); sync1(p, g_scen_fmt); sync1(p, g_scen_fmt); g_scen_wbd = 0; return fin(p); }

static int scenarios(void) {
    int before = g_fail;
    for (int fmt = 0; fmt < 2; fmt++) {
        g_scen_fmt = (uint32_t)fmt;
        scen_t o, g;
        o = scen_A(0); g = scen_A(1); CHECK(o.hash == g.hash, "A guest differs"); CHECK(g.skip == 2u && o.skip == 0, "A: both syncs of an untouched surface must be skipped (skipped=%llu)", (unsigned long long)g.skip);
        o = scen_B(0); g = scen_B(1); CHECK(o.hash == g.hash, "B guest differs (explicit sync contract broken)"); CHECK(g.fb[FB_GUEST] >= 1u, "B: guest_changed fallback not taken");
        o = scen_C(0); g = scen_C(1); CHECK(o.hash == g.hash, "C guest differs"); CHECK(g.fb[FB_DIRTY] >= 1u, "C: dirty fallback not taken");
        o = scen_D(0); g = scen_D(1); CHECK(o.hash == g.hash, "D guest differs"); CHECK(g.fb[FB_STALE] >= 1u && g.skip == 1u, "D: stale_no_tracked_write must keep the full copy (skipped=%llu)", (unsigned long long)g.skip);
        o = scen_E(0); g = scen_E(1); CHECK(o.hash == g.hash, "E guest differs"); CHECK(g.fb[FB_IDENT] >= 1u && g.skip == 1u, "E: a re-mapped surface must keep the full copy (skipped=%llu, only the first untouched resync may skip)", (unsigned long long)g.skip);
        o = scen_F(0); g = scen_F(1); CHECK(o.hash == g.hash, "F guest differs"); CHECK(g.fb[FB_PENDING] >= 1u && g.skip == 1u, "F: a copy in flight must block the skip (skipped=%llu)", (unsigned long long)g.skip);
        o = scen_G(0); g = scen_G(1); CHECK(o.hash == g.hash, "G guest differs"); CHECK(g.fb[FB_DESC] >= 1u && g.skip == 1u, "G: unreadable descriptor must keep the full copy (skipped=%llu)", (unsigned long long)g.skip);
        o = scen_H(0); g = scen_H(1); CHECK(o.hash == g.hash, "H guest differs"); CHECK(g.fb[FB_NO_BASELINE] >= 1u, "H: a re-made surface must keep the full copy (skipped=%llu)", (unsigned long long)g.skip);
        { /* I: at least one of the injection points must be the finish of a skipped copy */
            const scen_t ref = scen_B(0); unsigned hit = 0; scen_t gi;
            for (int k = 1; k <= 4; k++) {
                o = scen_I(0, k); gi = scen_I(1, k);
                CHECK(o.hash == ref.hash && gi.hash == ref.hash, "I(k=%d): guest differs from the old path after the next sync", k);
                if (gi.recheck) { hit++; CHECK(gi.recheck == 1u && gi.skip == 0, "I(k=%d): a write inside the window must not be counted as a skipped copy (recheck=%llu skipped=%llu)", k, (unsigned long long)gi.recheck, (unsigned long long)gi.skip); }
                else CHECK(gi.skip <= 2u, "I(k=%d): skipped=%llu", k, (unsigned long long)gi.skip);
            }
            CHECK(hit >= 1u, "I: no injection point reached the finish re-check (hit=%u)", hit);
        }
        o = scen_J(0); g = scen_J(1); CHECK(o.hash == g.hash, "J: guest differs (a guest write during the baseline write-back was taken as the baseline)"); CHECK(g.skip == 1u && g.fb[FB_GUEST] >= 1u, "J: the first sync must keep the full copy (the guest wrote during the baseline write-back), only the second may skip (skipped=%llu guest_changed=%llu)", (unsigned long long)g.skip, (unsigned long long)g.fb[FB_GUEST]);
        o = scen_K(0); g = scen_K(1); CHECK(o.hash == g.hash, "K guest differs"); CHECK(g.skip == 0 && g.fb[FB_WBD2] >= 2u, "K: under WB_DIRTY=2 nothing may be skipped (skipped=%llu wbd2=%llu)", (unsigned long long)g.skip, (unsigned long long)g.fb[FB_WBD2]); CHECK(o.img_eq == g.img_eq && g.img_eq > 0, "K: the verification copies were recorded differently (off=%llu on=%llu)", (unsigned long long)o.img_eq, (unsigned long long)g.img_eq);
    }
    return g_fail - before;
}

/* randomized equivalence: the same sequence with G1 off and on gives the same guest bytes after every step */
static uint64_t g_rand_skips;
static int randomized(void) {
    int before = g_fail; static run_t r0, r1;
    for (int fmt = 0; fmt < 2; fmt++) for (int wbmode = 0; wbmode < 3; wbmode++) for (uint64_t seed = 1; seed <= 6; seed++) {
        unsetenv("LAGFX_WB_G1"); do_run(&r0, 0, fmt, wbmode, seed, 0);
        setenv("LAGFX_WB_G1", "1", 1); do_run(&r1, 0, fmt, wbmode, seed, 0);
        const int d = first_diff(&r0, &r1);
        CHECK(d < 0, "fmt=%d wbmode=%d seed=%llu: G1 differs from G1 off at step %d", fmt, wbmode, (unsigned long long)seed, d);
        g_rand_skips += r1.g1_skip;
    }
    unsetenv("LAGFX_WB_G1");
    return g_fail - before;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    /* 1. correct build: scenarios + randomized equivalence */
    int bad = scenarios() + randomized();
    if (bad) { printf("FAIL: %d checks failed\n", bad); return 1; }
    assert(g_rand_skips > 0);   /* the random sequences really exercise the skip */
    printf("PASS: 11 scenarios x 2 formats (guest write inside the check->finish window re-checked and owed; guest write during the baseline write-back not taken as baseline; WB_DIRTY=2 keeps its verification copies; untouched resync skipped; guest CPU write / tracked draw / stale_no_tracked_write / re-map with identical bytes / copy in flight / unreadable descriptor / re-made object keep the full copy and give the same guest pages as G1 off) + 36 randomized sequences with G1 on == off after every step (%llu skipped copies)\n", (unsigned long long)g_rand_skips);
    /* 2. mutation checks: each safety condition removed must be noticed by at least one check */
    static const struct { int id; const char *name; bool equivalent; } mut[] = {
        { 2, "dirty_or_unknown", false }, { 3, "stale_no_tracked_write", false }, { 4, "copy_pending", false }, { 5, "identity", false }, { 7, "guest_hash", false },
        { 1, "no_baseline", false }, { 8, "wbd2_bypass", false }, { 9, "finish_recheck", false }, { 10, "baseline_from_guest_pages", false }, { 6, "plane (redundant: only plane 0 ever gets a baseline)", true } };
    int undetected = 0;
    g_quiet = true;
    for (unsigned i = 0; i < sizeof mut / sizeof mut[0]; i++) {
        lagfx_a64_test_g1_mutation = mut[i].id;
        const int f = scenarios() + randomized();
        lagfx_a64_test_g1_mutation = 0;
        printf("%s: mutation '%s' -> %d failed checks\n", f ? "DETECTED" : (mut[i].equivalent ? "EQUIVALENT" : "UNDETECTED"), mut[i].name, f);
        if (!f && !mut[i].equivalent) undetected++;
    }
    g_quiet = false;
    if (undetected) { printf("FAIL: %d mutations undetected\n", undetected); return 1; }
    lagfx_device_free(g_dev); free(g_mem);
    return 0;
}
