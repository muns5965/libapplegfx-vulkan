/* LAGFX_ARM64_DUMP_FINAL (final display-mapped pass dump) on lavapipe. Harness copied from swap-stamp-order-unit.c (mapped surfaces through the real executor).
 * Two passes: one on a mapped RGBA16Float surface ('RGhA', MAP_HALF) with several draws, one on an unrelated mapped surface (MAP_B); a swap naming the first. Checks: only that pass's
 * newest draws are dumped, the vertex buffer bytes equal the guest bytes (up to the cap, trunc set), the own byte budget, the counters, and that nothing is written with the switch unset.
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
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "protocol/arm64_dump.h"
#include "protocol/arm64_capture.h"

extern uint64_t lagfx_vk_validation_msg_count;

#define MEM_SIZE   (2u << 20)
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
static uint32_t g_snap_stamp, g_snap_px; static int g_snap_n; static uint32_t g_snap_off;   /* the guest surface pixel at the moment `g_snap_stamp` is written to the stamp cell */
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false;
    if (len == 4 && gpa == ((uint64_t)STAMP_PFN << 14) + 4) { uint32_t v; memcpy(&v, src, 4); if (g_snap_stamp && v == g_snap_stamp) { memcpy(&g_snap_px, g_mem + ((uint64_t)64u << 14) + g_snap_off, 4); g_snap_n++; } }
    if (len == 4 && gpa == ((uint64_t)STAMP_PFN << 14) + 4 && g_nstamps < 256) { memcpy(&g_stamps[g_nstamps++], src, 4); atomic_store(&g_last_stamp, g_stamps[g_nstamps - 1]); } memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; g_irq++; }
   /* only called under the execution lock / cq lock: one thread at a time */
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static void put32(uint64_t gpa, uint32_t v) { memcpy(g_mem + gpa, &v, 4); }
__attribute__((unused)) static uint32_t cell(uint32_t slot) { uint32_t v; memcpy(&v, g_mem + ((uint64_t)STAMP_PFN << 14) + 4u * slot, 4); return v; }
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
enum { MAP_OK = 7, MAP_OK2 = 17, MAP_RGHA = 8, MAP_HALF = 12, MAP_HOLE = 9, MAP_BADLIST = 10, MAP_BADGEOM = 11, MAP_NONE = 99, MAP_B = 20, MAP_422F = 30, MAP_422F_SHORT = 31 };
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
__attribute__((unused)) static void surf_fill(uint8_t v) { memset(surf_page(0), v, 2u << 14); }
static void surf_lists(void) {
    uint32_t *l = (uint32_t *)(g_mem + ((uint64_t)PFN_LIST << 14)), *l2 = (uint32_t *)(g_mem + ((uint64_t)PFN_LIST2 << 14));
    l[0] = ((PFN_SURF0 + 0u) << 2) | 1u; l[1] = ((PFN_SURF0 + 1u) << 2) | 1u; l[2] = ((PFN_SURF0 + 2u) << 2) | 1u; l[3] = ((PFN_SURF0 + 3u) << 2) | 1u;   /* (pfn << 14) >> 12 = pfn << 2, bit 0 present */
    { uint32_t *lb = (uint32_t *)(g_mem + ((uint64_t)PFN_LISTB << 14)); for (uint32_t i = 0; i < 4u; i++) lb[i] = ((PFN_SURFB + i) << 2) | 1u; }
    l2[0] = ((PFN_SURF0 + 0u) << 2) | 1u; l2[1] = ((PFN_SURF0 + 1u) << 2);     /* page 1: not present */
}
/* byte offset of pixel (x, y) in the surface's page run */
__attribute__((unused)) static uint32_t *surf_px(uint32_t x, uint32_t y) { return (uint32_t *)(surf_page(0) + SFIRST + (uint64_t)y * SROW + x * 4u); }

static int g_disp_cmds; static uint32_t g_disp_px;   /* display_command callbacks, and the guest pixel when the shell is told */
static void disp_cmd(void *o, uint32_t ch, const uint8_t *cmd, uint32_t len) { (void)o; (void)ch; (void)cmd; (void)len; g_disp_cmds++; memcpy(&g_disp_px, g_mem + ((uint64_t)64u << 14) + g_snap_off, 4); }
static lagfx_device_t *make_device(void) {
    lagfx_device_descriptor_t d;
    memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xfeedu;
    d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map; d.shell.unmap_memory = cb_unmap;
    d.shell.read_memory = rd; d.shell.write_memory = wr; d.shell.raise_interrupt = irq;
    static lagfx_device_ext_t ext = LAGFX_DEVICE_EXT_INIT; ext.get_surface_desc = get_desc; ext.display_command = disp_cmd;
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
    put_mapped(REF_M9, 0x800, MAP_HALF, 0x2f);   /* the real guest's tag 0x2f, desc_size 48 (v1 layout) */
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
static void cb_render_common(void) {
    double v[6] = { 0, 0, SW, SH, 0, 1 }; cb_cmd(130, v, sizeof v);
    uint32_t pr = REF_PIPE; cb_cmd(116, &pr, 4);
    uint8_t r[20]; uint32_t idx = 0, cnt = 1, vb = REF_VB; uint64_t off = 0;
    memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &vb, 4); memcpy(r + 12, &off, 8); cb_cmd(125, r, 20);
}
/* one Render segment: pass on `target` (load action, clear colour), optionally a triangle; res = {ref, flags} pairs besides VB / PIPE */
__attribute__((unused)) static void run_exec(lagfx_protocol_t *p, uint32_t stamp, uint32_t target, uint16_t load, const double clear[4], bool draw, const uint32_t (*res)[2], uint32_t nres, bool with_cb) {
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

/* ---- binary16 reference (IEEE 754): independent of the library, used by the colour tests ---- */
#define CNT(p) ((p)->diag2.exec.run)


#define CNT(p) ((p)->diag2.exec.run)
static const double k_blue[4] = { 0.0, 0.0, 1.0, 1.0 };
static char g_dir[300];
static void fresh_dir(void) {
    snprintf(g_dir, sizeof g_dir, "/tmp/lagfx-fin-%d-XXXXXX", (int)getpid());
    assert(mkdtemp(g_dir));
    setenv("LAGFX_ARM64_DUMP_DIR", g_dir, 1);
    lagfx_a64_dump_reset(); lagfx_a64_capture_reset();
}
static void fin_env(int on) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP", "1", 1);
    if (on) setenv("LAGFX_ARM64_DUMP_FINAL", "1", 1); else unsetenv("LAGFX_ARM64_DUMP_FINAL");
}
static void fin_env_clear(void) {
    const char *k[] = { "LAGFX_ARM64_DUMP_FINAL", "LAGFX_ARM64_DUMP_FINAL_DRAWS", "LAGFX_ARM64_DUMP_FINAL_BUF_MAX", "LAGFX_ARM64_DUMP_FINAL_TOTAL", "LAGFX_ARM64_DUMP_FINAL_RING", "LAGFX_ARM64_DUMP_FINAL_SWAPS", "LAGFX_ARM64_DUMP_FINAL_FROM", "LAGFX_ARM64_DUMP_DATA" };
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) unsetenv(k[i]);
}
/* a pass on `target` with nd draws; draw k reads its vertices at byte offset k * 8 + base */
static void run_multi(lagfx_protocol_t *p, uint32_t stamp, uint32_t target, uint32_t nd, uint32_t base) {
    cb_reset(0); cb_pass(target, 2, k_blue);
    double v[6] = { 0, 0, SW, SH, 0, 1 }; cb_cmd(130, v, sizeof v);
    uint32_t pr = REF_PIPE; cb_cmd(116, &pr, 4);
    for (uint32_t k = 0; k < nd; k++) {
        uint8_t r[20]; uint32_t idx = 0, cnt = 1, vb = REF_VB; uint64_t off = base + 8u * k;
        memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &vb, 4); memcpy(r + 12, &off, 8); cb_cmd(125, r, 20);
        uint8_t d[8] = { 3, 0, 0, 0, 0, 0, 3, 0 }; cb_cmd(1, d, 8);
    }
    uint32_t len = cb_finish(0);
    uint32_t w[3 + 2 * 2 + 4 + 8], n = 0;
    w[n++] = 1; w[n++] = 3; w[n++] = 1;
    w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = target; w[n++] = 2;
    { uint64_t off = (uint64_t)VPN_CMD << 14, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(p, 0x43, stamp, w, n);
    for (int i = 0; i < 200 && lagfx_a64_res_is_pending(p); i++) { lagfx_arm64_poll_completions(p); usleep(1000); }
}
static float g_vbf[0x1000];
static void fill_vb(void) {
    for (uint32_t i = 0; i < 0x1000; i++) g_vbf[i] = ((int)(i % 7) - 3) * 0.2f;
    va_write((uint64_t)VPN_VB << 14, g_vbf, sizeof g_vbf);
}
static char *slurp(const char *path) { FILE *f = fopen(path, "rb"); if (!f) return NULL; char *b = calloc(1, 1 << 20); size_t n = fread(b, 1, (1 << 20) - 1, f); b[n] = 0; fclose(f); return b; }
static lagfx_protocol_t *new_run(void) {
    lagfx_protocol_t *p = mk();
    def_task(p, 1); build_objects(); surf_lists(); fill_vb();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    return p;
}
static void end_run(lagfx_protocol_t *p) { lagfx_a64_capture_end_run(p, "test"); lagfx_arm64_cq_shutdown(p, 0); lagfx_a64_exec_free(p); free(p); lagfx_a64_capture_reset(); }
static unsigned count_str(const char *h, const char *n) { unsigned c = 0; for (const char *q = h; (q = strstr(q, n)); q += strlen(n)) c++; return c; }


/* ================= integration through the REAL display-swap command (op 0x08 via the ring -> channel_compute_dispatcher -> lagfx_a64_display_count) ================= */
static char ip[400];

/* the final[...] counters are in the g7-capture-window LOG line only (not in index.txt): the log file (LAGFX_LOG_FILE, LAGFX_LOG=1, set in main) is read from the offset where a run began */
static long g_log_off; static char g_logpath[64];
static void log_begin(void) { FILE *f = fopen(g_logpath, "rb"); g_log_off = 0; if (f) { fseek(f, 0, SEEK_END); g_log_off = ftell(f); fclose(f); } }
static char *lg;   /* the captured log of the last run */
static void log_end(void) { free(lg); FILE *f = fopen(g_logpath, "rb"); assert(f); fseek(f, 0, SEEK_END); long n = ftell(f) - g_log_off; fseek(f, g_log_off, SEEK_SET); lg = calloc(1, (size_t)n + 1); size_t r = fread(lg, 1, (size_t)n, f); lg[r] = 0; fclose(f); }
static uint32_t g_stamp = 1000;
static void swap_to(lagfx_protocol_t *p, uint32_t mapping) {
    uint32_t w[10] = { 0 }; w[2] = mapping;   /* arg_count_8b = 0: the mapping id is at payload + 8, payload >= 40 bytes */
    submit(p, 0x08, ++g_stamp, w, 10);
    for (int i = 0; i < 200 && lagfx_a64_res_is_pending(p); i++) { lagfx_arm64_poll_completions(p); usleep(1000); }
}
static void pass_to(lagfx_protocol_t *p, uint32_t target, uint32_t nd, uint32_t base) { run_multi(p, ++g_stamp, target, nd, base); }
static const char *last_str(const char *h, const char *n) { const char *r = NULL; for (const char *q = h; (q = strstr(q, n)); q += strlen(n)) r = q; return r; }
static char *load_index(void) { snprintf(ip, sizeof ip, "%s/index.txt", g_dir); return slurp(ip); }
static unsigned dir_entries(void) { unsigned n = 0; DIR *d = opendir(g_dir); if (!d) return 0; struct dirent *e; while ((e = readdir(d))) if (!strncmp(e->d_name, "cap_", 4)) n++;   /* capture files (blobs); index.txt and pso_*.bin belong to LAGFX_ARM64_DUMP itself */ closedir(d); return n; }
static bool has_draw_off(const lagfx_cap_t *c, uint64_t off) { for (uint32_t i = 0; i < c->ndraws; i++) if (c->draws[i].vtx_off == off) return true; return false; }
static void wb_env(int on) { if (on) setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "swap", 1); else unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK"); }

/* one exec of three segments: Render pass on `ta` (one draw at vertex offset 16), a Blit segment filling VB bytes [0, 256) with `val` (command 306), Render pass on `tb` (one draw at 16) */
static void cb_one_pass(uint32_t target, uint32_t base) {
    cb_reset(0); cb_pass(target, 2, k_blue);
    double v[6] = { 0, 0, SW, SH, 0, 1 }; cb_cmd(130, v, sizeof v); uint32_t pr = REF_PIPE; cb_cmd(116, &pr, 4);
    uint8_t r[20]; uint32_t idx = 0, cnt = 1, vb = REF_VB; uint64_t off = base; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &vb, 4); memcpy(r + 12, &off, 8); cb_cmd(125, r, 20);
    uint8_t d[8] = { 3, 0, 0, 0, 0, 0, 3, 0 }; cb_cmd(1, d, 8);
}
static void run_pass_fill_pass(lagfx_protocol_t *p, uint32_t stamp, uint32_t ta, uint32_t tb, uint8_t val) {
    cb_one_pass(ta, 16); uint32_t len0 = cb_finish(0);
    cb_reset(2);
    { uint8_t f[21]; uint32_t ref = REF_VB; uint64_t loc = 0, n = 256; memcpy(f, &ref, 4); memcpy(f + 4, &loc, 8); memcpy(f + 12, &n, 8); f[20] = val; cb_cmd(306, f, 21); }
    uint32_t len1 = cb_finish(1);
    cb_one_pass(tb, 16); uint32_t len2 = cb_finish(2);
    uint32_t w[24], n = 0;
    w[n++] = 1; w[n++] = 4; w[n++] = 3;
    w[n++] = REF_VB; w[n++] = 3; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = ta; w[n++] = 2; w[n++] = tb; w[n++] = 2;
    const uint32_t ls[3] = { len0, len1, len2 };
    for (uint32_t i = 0; i < 3; i++) { uint64_t off = (uint64_t)(VPN_CMD + i) << 14, l = ls[i]; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(p, 0x43, stamp, w, n);
    for (int i = 0; i < 200 && lagfx_a64_res_is_pending(p); i++) { lagfx_arm64_poll_completions(p); usleep(1000); }
}
/* the vertex-buffer bytes [0, 256) of the dumped draw whose vtx_off == off (NULL when none / no blob) */
static uint8_t *dumped_vb(lagfx_cap_t *c, uint64_t off, size_t *n) {
    for (uint32_t i = 0; i < c->ndraws; i++) if (c->draws[i].vtx_off == off) {
        const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, c->draws[i].vtx_buf);
        if (!vb || !vb->blob || vb->off != 0) return NULL;
        return lagfx_cap_read_blob(c, vb->blob, n);
    }
    return NULL;
}

int main(void) {
    snprintf(g_logpath, sizeof g_logpath, "/tmp/lagfx-fin-log-%d", (int)getpid()); setenv("LAGFX_LOG_FILE", g_logpath, 1); setenv("LAGFX_LOG", "1", 1);
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }

    /* (A) default off: the same passes + a swap call with the switch unset: no capture lines, no index growth */
    fin_env_clear(); fresh_dir(); fin_env(0);
    { lagfx_protocol_t *p = new_run();
      run_multi(p, 100, REF_M9, 3, 0); run_multi(p, 101, REF_MB, 2, 0);
      assert(!lagfx_a64_cap_final_swap(p, MAP_HALF));
      end_run(p);
      snprintf(ip, sizeof ip, "%s/index.txt", g_dir); char *ix = slurp(ip);
      assert(!ix || (!strstr(ix, "cap_pass") && !strstr(ix, "cap_final") && !strstr(ix, "cap_draw")));
      free(ix); }
    puts("PASS: switch unset: no capture line, final_swap returns false");

    /* (B) two passes, swap names the first: only its newest 2 draws, byte-exact vertex bytes up to the cap, trunc */
    fin_env_clear(); fresh_dir(); fin_env(1);
    setenv("LAGFX_ARM64_DUMP_FINAL_DRAWS", "2", 1); setenv("LAGFX_ARM64_DUMP_FINAL_BUF_MAX", "64", 1);
    { lagfx_protocol_t *p = new_run();
      run_multi(p, 100, REF_M9, 5, 0);      /* mapped RGBA16F, draws at vertex offsets 0 8 16 24 32 */
      run_multi(p, 101, REF_MB, 2, 0);      /* unrelated mapped surface */
      assert(!lagfx_a64_cap_final_swap(p, 12345u));   /* a swap naming nothing in the ring: nothing written */
      assert(lagfx_a64_cap_final_swap(p, MAP_HALF));
      assert(!lagfx_a64_cap_final_swap(p, MAP_HALF)); /* SWAPS default 1: no second dump */
      end_run(p);
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->npasses == 1 && c->ndraws == 2);
      assert(c->draws[0].pass == c->passes[0].id && c->draws[0].indexed == 0 && c->draws[1].vtx_off == 32 && c->draws[0].vtx_off == 24);   /* the pass's LAST two draws, not the unrelated pass's */
      const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, c->draws[0].vtx_buf);
      assert(vb && vb->blob && vb->len == 64 && vb->length >= 0x4000 && vb->off == 16);   /* window starts at the lowest bound offset (24) aligned down to 16, capped at 64 bytes */
      size_t n = 0; uint8_t *b = lagfx_cap_read_blob(c, vb->blob, &n);
      assert(b && n == 64 && !memcmp(b, (const uint8_t *)g_vbf + 16, 64));   /* byte-exact guest content */
      free(b);
      snprintf(ip, sizeof ip, "%s/index.txt", g_dir); char *ix = slurp(ip);
      assert(ix && strstr(ix, "cap_final swap=") && strstr(ix, "draws=2") && strstr(ix, "trunc=1"));
      assert(count_str(ix, "cap_final ") == 1 && count_str(ix, "cap_img ") == 0);   /* no image snapshot of any kind */
      free(ix); lagfx_cap_free(c); }
    puts("PASS: two passes, swap names the first: only its newest draws, byte-exact vertex bytes (capped, trunc), no image");

    /* (C) own byte budget: blobs refused (blob=0), counted; records still written */
    fin_env_clear(); fresh_dir(); fin_env(1);
    setenv("LAGFX_ARM64_DUMP_FINAL_TOTAL", "16", 1);
    { lagfx_protocol_t *p = new_run();
      run_multi(p, 100, REF_M9, 2, 0);
      assert(lagfx_a64_cap_final_swap(p, MAP_HALF));
      end_run(p);
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->npasses == 1 && c->ndraws == 2);
      const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, c->draws[0].vtx_buf);
      assert(vb && vb->blob == 0);
      snprintf(ip, sizeof ip, "%s/index.txt", g_dir); char *ix = slurp(ip);
      assert(ix && !strstr(ix, "budget_drop=0 (draws"));
      free(ix); lagfx_cap_free(c); }
    puts("PASS: own byte budget: record written with blob=0 and counted");

    /* (D) swap before the exec was written is resolved when the entry arrives; ring of 1 drops the older pass */
    fin_env_clear(); fresh_dir(); fin_env(1);
    setenv("LAGFX_ARM64_DUMP_FINAL_RING", "1", 1);
    { lagfx_protocol_t *p = new_run();
      run_multi(p, 100, REF_M9, 1, 0);
      run_multi(p, 101, REF_MB, 1, 0);      /* ring holds 1: the MAP_HALF entry is gone */
      assert(!lagfx_a64_cap_final_swap(p, MAP_HALF));
      end_run(p);
      snprintf(ip, sizeof ip, "%s/index.txt", g_dir); char *ix = slurp(ip);
      assert(!ix || !strstr(ix, "cap_final"));
      free(ix); }
    puts("PASS: ring of 1: the older pass is gone, an unmatched swap writes nothing");


    /* ===================== integration through the real swap (op 0x08) ===================== */
    /* (E-a) swap naming surface A (through op 0x08) dumps A's last passes and not B's */
    fin_env_clear(); fresh_dir(); fin_env(1); log_begin();
    { lagfx_protocol_t *p = new_run();
      pass_to(p, REF_M9, 2, 16);            /* A: draws at vertex offsets 16, 24 */
      pass_to(p, REF_MB, 2, 64);            /* B: 64, 72 */
      swap_to(p, MAP_HALF);
      end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->npasses == 1 && c->ndraws == 2 && has_draw_off(c, 16) && has_draw_off(c, 24) && !has_draw_off(c, 64) && !has_draw_off(c, 72));
      char *ix = load_index();
      assert(ix && count_str(ix, "cap_final ") == 1 && strstr(ix, "cap_final swap=1 mapping=12 "));
      const char *w = last_str(lg, "final[ring_hits=");
      assert(w && !strncmp(w, "final[ring_hits=1 no_match=0 ", 29) && strstr(w, "written=1 ") && strstr(w, "swaps=1]"));
      free(ix); lagfx_cap_free(c); }
    puts("PASS: real swap op 0x08 naming A: A's last passes dumped, B's not (ring_hits=1 no_match=0 written=1 swaps=1)");
    /* a swap naming B instead dumps B only */
    fin_env_clear(); fresh_dir(); fin_env(1); log_begin();
    { lagfx_protocol_t *p = new_run();
      pass_to(p, REF_M9, 2, 16); pass_to(p, REF_MB, 2, 64);
      swap_to(p, MAP_B);
      end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->ndraws == 2 && has_draw_off(c, 64) && has_draw_off(c, 72) && !has_draw_off(c, 16) && !has_draw_off(c, 24));
      char *ix = load_index(); assert(ix && count_str(ix, "cap_final ") == 1 && strstr(ix, "cap_final swap=1 mapping=20 ")); free(ix); lagfx_cap_free(c); }
    puts("PASS: real swap naming B dumps B only");

    /* (E-b) two different surfaces used alternately; swaps A then B (SWAPS=2): each dump holds the newest pass of its own mapping */
    fin_env_clear(); fresh_dir(); fin_env(1); log_begin(); setenv("LAGFX_ARM64_DUMP_FINAL_SWAPS", "2", 1);
    { lagfx_protocol_t *p = new_run();
      pass_to(p, REF_M9, 1, 16); pass_to(p, REF_MB, 1, 64); pass_to(p, REF_M9, 1, 32); pass_to(p, REF_MB, 1, 80);
      swap_to(p, MAP_HALF); swap_to(p, MAP_B);
      end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->npasses == 2 && c->ndraws == 2 && has_draw_off(c, 32) && has_draw_off(c, 80) && !has_draw_off(c, 16) && !has_draw_off(c, 64));   /* the older pass of each surface is superseded */
      char *ix = load_index();
      assert(ix && count_str(ix, "cap_final ") == 2 && strstr(ix, "swap=1 mapping=12 ") && strstr(ix, "swap=2 mapping=20 "));
      const char *w = last_str(lg, "final[ring_hits="); assert(w && !strncmp(w, "final[ring_hits=2 no_match=0 ", 29) && strstr(w, "written=2 ") && strstr(w, "swaps=2]"));
      free(ix); lagfx_cap_free(c); }
    puts("PASS: two surfaces used alternately: each swap dumps the newest pass of its own mapping only");

    /* (E-c) the same surface reused over several swaps: FROM=1, SWAPS=2: swap 1 skipped, swaps 2 and 3 written, swap 4 over the cap */
    fin_env_clear(); fresh_dir(); fin_env(1); log_begin(); setenv("LAGFX_ARM64_DUMP_FINAL_SWAPS", "2", 1); setenv("LAGFX_ARM64_DUMP_FINAL_FROM", "1", 1);
    { lagfx_protocol_t *p = new_run();
      for (uint32_t k = 0; k < 4; k++) { pass_to(p, REF_M9, 1, 16u + 16u * k); swap_to(p, MAP_HALF); }   /* passes at 16 32 48 64, one swap after each */
      end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->npasses == 2 && c->ndraws == 2 && has_draw_off(c, 32) && has_draw_off(c, 48) && !has_draw_off(c, 16) && !has_draw_off(c, 64));
      char *ix = load_index();
      assert(ix && count_str(ix, "cap_final ") == 2 && strstr(ix, "swap=2 mapping=12 ") && strstr(ix, "swap=3 mapping=12 "));
      const char *w = last_str(lg, "final[ring_hits="); assert(w && strstr(w, "written=2 ") && strstr(w, "swaps=4]"));
      free(ix); lagfx_cap_free(c); }
    puts("PASS: one surface over 4 swaps with FROM=1 SWAPS=2: swaps 2 and 3 dumped their own passes; 1 skipped, 4 over the cap, all 4 counted");

    /* (E-d) a 0x20 drop-task-cache (slot>>1 = task), a 0x38 re-definition of the task with another root and a change of the mirror root between the render exec and the swap: the dump is a private copy */
    fin_env_clear(); fresh_dir(); fin_env(1); log_begin();
    { lagfx_protocol_t *p = new_run();
      pass_to(p, REF_M9, 2, 16);
      { uint32_t w20[1] = { 2u }; submit(p, 0x20, ++g_stamp, w20, 1); }          /* task 1: object cache dropped (mirror objects freed after their fence) */
      { uint32_t w38[4] = { 2u, 0, 0, 40u }; submit(p, 0x38, ++g_stamp, w38, 4); }   /* task 1 re-defined with root pfn 40 (an empty page) */
      lagfx_task_entry_t *t = lagfx_protocol_find_task(p, 1); assert(t && t->root_page_pfn == 40u); t->root_page_pfn = ROOT_PFN + 5u;   /* and a mirror-root change after that */
      swap_to(p, MAP_HALF);
      end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->ndraws == 2 && has_draw_off(c, 16) && has_draw_off(c, 24));
      const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, c->draws[0].vtx_buf);
      assert(vb && vb->blob);
      size_t n = 0; uint8_t *b = lagfx_cap_read_blob(c, vb->blob, &n);
      assert(b && n >= 32 && !memcmp(b, (const uint8_t *)g_vbf + vb->off, 32));   /* the bytes are still the guest's bytes of the render exec */
      free(b); lagfx_cap_free(c); }
    puts("PASS: 0x20 drop-task-cache + 0x38 re-define + root change between the render exec and the swap: the ring entry is unaffected and dumped intact");

    /* (E-e) switch unset: no files, no counters; the rendered image (guest surface bytes written back at the swap) is identical to a run with the switch on */
    static uint8_t img_off[2][4u << 14], img_on[2][4u << 14];
    for (int on = 0; on < 2; on++) {
        fin_env_clear(); fresh_dir(); fin_env(on); log_begin(); wb_env(1);
        lagfx_protocol_t *p = new_run();
        pass_to(p, REF_M9, 3, 0); pass_to(p, REF_MB, 2, 8);
        swap_to(p, MAP_HALF); swap_to(p, MAP_B);
        end_run(p); log_end();
        memcpy((on ? img_on : img_off)[0], g_mem + ((uint64_t)PFN_SURF0 << 14), 4u << 14);
        memcpy((on ? img_on : img_off)[1], g_mem + ((uint64_t)PFN_SURFB << 14), 4u << 14);
        char *ix = load_index();
        if (!on) { assert(!ix || (!strstr(ix, "cap_final") && !strstr(ix, "final[") && !strstr(ix, "cap_pass") && !strstr(ix, "cap_draw"))); assert(dir_entries() == 0u); }
        else assert(ix && strstr(ix, "cap_final"));
        free(ix);
    }
    { unsigned nz = 0; for (unsigned i = 0; i < sizeof img_off[0]; i++) nz += img_off[0][i] != 0 || img_off[1][i] != 0;
      assert(nz > 1000u);   /* something was rendered and written back (not an all-zero comparison) */
      assert(!memcmp(img_off, img_on, sizeof img_off)); }
    wb_env(0);
    puts("PASS: switch unset: no cap_final / final[ / files; rendered surface bytes identical with the switch on (the dump does not change rendering)");

    /* (E-f) per-bind cap and byte budget through the real swap */
    fin_env_clear(); fresh_dir(); fin_env(1); log_begin(); setenv("LAGFX_ARM64_DUMP_FINAL_BUF_MAX", "16", 1);
    { lagfx_protocol_t *p = new_run();
      pass_to(p, REF_M9, 3, 32); swap_to(p, MAP_HALF); end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->ndraws == 3);
      const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, c->draws[0].vtx_buf);
      assert(vb && vb->blob && vb->len == 16 && vb->off == 32 && vb->length >= 0x4000);   /* per-bind cap 16: cut, full length reported */
      size_t n = 0; uint8_t *b = lagfx_cap_read_blob(c, vb->blob, &n); assert(b && n == 16 && !memcmp(b, (const uint8_t *)g_vbf + 32, 16)); free(b);
      char *ix = load_index(); assert(ix && strstr(ix, "trunc=1")); free(ix); lagfx_cap_free(c); }
    fin_env_clear(); fresh_dir(); fin_env(1); log_begin(); setenv("LAGFX_ARM64_DUMP_FINAL_TOTAL", "16", 1);
    { lagfx_protocol_t *p = new_run();
      pass_to(p, REF_M9, 2, 0); swap_to(p, MAP_HALF); end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->ndraws == 2);
      const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, c->draws[0].vtx_buf); assert(vb && vb->blob == 0);
      char *ix = load_index(); assert(ix && !strstr(ix, "budget_drop=0 (draws")); const char *w = last_str(lg, "final["); assert(w && !strstr(w, "budget_drop=0 ")); free(ix); lagfx_cap_free(c); }
    puts("PASS: through the real swap: per-bind cap (16 bytes, trunc=1) and own byte budget (blob=0, budget_drop counted)");

    /* (E-g) ring eviction: RING=2, three mapped passes (A, B, B): A is evicted; the swap naming A counts no_match and writes nothing; a later A pass resolves the pending swap */
    fin_env_clear(); fresh_dir(); fin_env(1); log_begin(); setenv("LAGFX_ARM64_DUMP_FINAL_RING", "2", 1);
    { lagfx_protocol_t *p = new_run();
      pass_to(p, REF_M9, 1, 16); pass_to(p, REF_MB, 1, 64); pass_to(p, REF_MB, 1, 72);
      swap_to(p, MAP_HALF);
      pass_to(p, REF_MB, 1, 80);   /* a following exec is written: its window line shows the swap as no_match (still pending) */
      end_run(p); log_end();
      { char *ix = load_index(); assert(!ix || !strstr(ix, "cap_final ")); free(ix);
        const char *w = last_str(lg, "final[ring_hits="); assert(w && !strncmp(w, "final[ring_hits=0 no_match=1 ", 29)); }
    }
    fin_env_clear(); fresh_dir(); fin_env(1); log_begin(); setenv("LAGFX_ARM64_DUMP_FINAL_RING", "2", 1);
    { lagfx_protocol_t *p = new_run();
      pass_to(p, REF_M9, 1, 16); pass_to(p, REF_MB, 1, 64); pass_to(p, REF_MB, 1, 72);
      swap_to(p, MAP_HALF);
      pass_to(p, REF_M9, 1, 48);   /* the pending swap now finds its pass */
      end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
      assert(c && c->ndraws == 1 && has_draw_off(c, 48) && !has_draw_off(c, 16));
      lagfx_cap_free(c); }
    puts("PASS: ring eviction: swap naming an evicted mapping counts no_match, writes nothing; a later pass of that mapping resolves the pending swap");

    /* (E-h) buffer data preservation: what does the dump hold for a vertex buffer that is changed AFTER the draw and before the swap?
     * The snapshot is a GPU copy recorded in the exec's command buffer right after the render pass ends (pass end, not draw time), taken into private memory (ring entry deep copy). */
    uint8_t orig[256], z7[256]; memcpy(orig, g_vbf, 256); memset(z7, 0x7f, 256);
    /* h1: the guest overwrites the buffer in guest memory after the exec, before the swap */
    fin_env_clear(); fresh_dir(); fin_env(1); setenv("LAGFX_ARM64_DUMP_FINAL_SWAPS", "2", 1);
    { lagfx_protocol_t *p = new_run();
      pass_to(p, REF_M9, 1, 16);
      uint8_t junk[256]; memset(junk, 0x55, sizeof junk); va_write((uint64_t)VPN_VB << 14, junk, sizeof junk);   /* guest overwrite */
      pass_to(p, REF_MB, 1, 16);                                   /* a later exec: the mirror takes the new guest bytes; its own dump must show them */
      swap_to(p, MAP_HALF); swap_to(p, MAP_B);
      end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL); assert(c && c->npasses == 2 && c->ndraws == 2);
      size_t na = 0, nb = 0; uint8_t *a = NULL, *b = NULL;
      for (uint32_t i = 0; i < c->ndraws; i++) { const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, c->draws[i].vtx_buf); size_t n = 0; uint8_t *x = vb && vb->blob ? lagfx_cap_read_blob(c, vb->blob, &n) : NULL; assert(x && n >= 256); if (!a) a = x, na = n; else b = x, nb = n; }
      (void)na; (void)nb;
      /* which draw is A's: the first written (swap 1 = MAP_HALF) */
      assert(!memcmp(a, orig, 256) && !memcmp(b, "\x55\x55\x55\x55", 4));
      free(a); free(b); lagfx_cap_free(c); }
    puts("PASS: guest overwrite after the draw: the dump of pass A holds the bytes of the draw (original), the later exec's dump holds the new ones");
    /* h2: a GPU write (blit fill 306) in the SAME exec after the render pass, then again in a later exec, before the swap */
    fin_env_clear(); fresh_dir(); fin_env(1); setenv("LAGFX_ARM64_DUMP_FINAL_SWAPS", "2", 1);
    { lagfx_protocol_t *p = new_run();
      run_pass_fill_pass(p, ++g_stamp, REF_M9, REF_MB, 0x7f);       /* pass A; then (same exec, later segment) the buffer's first 256 bytes become 0x7f; then pass B reads them */
      { const lagfx_a64_stats_t *S = lagfx_a64_res_stats(p); printf("INFO: blit_done=%u blit_rejected=%u seg_blit=%u passes=%u\n", (unsigned)S->blit_done, (unsigned)S->blit_rejected, (unsigned)p->diag2.exec.run.seg_blit, (unsigned)p->diag2.exec.run.passes); }
      swap_to(p, MAP_HALF); swap_to(p, MAP_B);
      end_run(p); log_end();
      lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL); assert(c && c->npasses == 2 && c->ndraws == 2);
      uint8_t *x[2]; for (uint32_t i = 0; i < 2; i++) { const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, c->draws[i].vtx_buf); size_t n = 0; x[i] = vb && vb->blob ? lagfx_cap_read_blob(c, vb->blob, &n) : NULL; assert(x[i] && n >= 256); }
      printf("INFO: GPU fill after the pass (same exec, B drawn after the fill): A's dumped first bytes %02x %02x %02x %02x, B's %02x %02x %02x %02x\n", x[0][0], x[0][1], x[0][2], x[0][3], x[1][0], x[1][1], x[1][2], x[1][3]);
      assert(!memcmp(x[1], z7, 256));                              /* the fill really happened on the GPU before B's snapshot (non-vacuous) */
      assert(!memcmp(x[0], orig, 256));                            /* A's dump holds the bytes at the end of A's pass, not the later GPU-written ones */
      free(x[0]); free(x[1]); lagfx_cap_free(c); }
    puts("PASS: GPU write (blit fill) after the pass in the same exec: A's dump keeps the pass-time bytes; the next pass's dump shows the filled bytes");

    lagfx_a64_capture_reset(); fin_env_clear(); unsetenv("LAGFX_ARM64_DUMP"); unsetenv("LAGFX_ARM64_EXEC");
    if (g_dev->vk->device != VK_NULL_HANDLE) {
        if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
        if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
    }
    lagfx_device_free(g_dev);
    free(g_mem);
    puts("PASS: final dump");
    return 0;
}
