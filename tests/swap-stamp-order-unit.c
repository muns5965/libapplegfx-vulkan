/* ARM64 display swap (guest op 0x08) through the compute dispatcher, LAGFX_ARM64_MAPPED_WRITEBACK=swap: what the guest memory holds at the instant the swap's stamp
 * is published, and what a swap shows after the surface's last object was removed. Harness of compute-surface-visibility-unit.c. lavapipe only.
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

/* 0x34 invalidate {task, count, {ref, host invalid, host valid, guest invalid, guest valid}} */
static void invalidate(lagfx_protocol_t *p, uint32_t stamp, uint32_t ref, uint8_t host_inv, uint8_t host_val, uint8_t guest_inv, uint8_t guest_val) {
    uint8_t b[20] = {0}; uint32_t task = 1, cnt = 1;
    memcpy(b, &task, 4); memcpy(b + 4, &cnt, 4); memcpy(b + 8, &ref, 4);
    b[12] = host_inv; b[13] = host_val; b[14] = guest_inv; b[15] = guest_val;
    submit(p, 0x34, stamp, (const uint32_t *)b, 5);
}
static void synchronize(lagfx_protocol_t *p, uint32_t stamp, uint32_t ref) {
    uint32_t w[3] = { 1, 1, ref };
    submit(p, 0x35, stamp, w, 3);
}


/* ---- binary16 reference (IEEE 754): independent of the library, used by the colour tests ---- */
static uint16_t ref_half_from(float f, bool rtz) {
    uint32_t b; memcpy(&b, &f, 4);
    uint32_t sign = (b >> 16) & 0x8000u, e = (b >> 23) & 0xffu, m = b & 0x7fffffu;
    if (e == 0xffu) return (uint16_t)(sign | 0x7c00u | (m ? 0x200u : 0u));
    int32_t he = (int32_t)e - 127 + 15;
    if (he >= 31) return (uint16_t)(sign | (rtz ? 0x7bffu : 0x7c00u));
    uint32_t mant, shift;
    if (he <= 0) { if (he < -10) return (uint16_t)sign; mant = m | 0x800000u; shift = (uint32_t)(14 - he); he = 0; }
    else { mant = m; shift = 13; }
    uint32_t q = mant >> shift, rem = mant & ((1u << shift) - 1u), half = 1u << (shift - 1u);
    uint32_t out = he == 0 ? q : ((uint32_t)he << 10) | q;
    if (!rtz && (rem > half || (rem == half && (out & 1u)))) out++;   /* carries into the exponent (and to Inf) correctly */
    return (uint16_t)(sign | out);
}
static uint16_t ref_half_rne(float f) { return ref_half_from(f, false); }
static uint16_t ref_half_rtz(float f) { return ref_half_from(f, true); }
static bool ref_half_exact(float f) { return ref_half_rne(f) == ref_half_rtz(f); }
static float ref_srgb_encode(float v) { return v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f; }
static float ref_srgb_decode(float v) { return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f); }

#define CNT(p) ((p)->diag2.exec.run)


#define CNT(p) ((p)->diag2.exec.run)
static const double k_blue[4] = { 0.0, 0.0, 1.0, 1.0 };
static void swap_to(lagfx_protocol_t *p, uint32_t stamp, uint32_t mapping) {
    uint32_t w[10] = { 0 }; w[2] = mapping;
    submit(p, 0x08, stamp, w, 10);
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    g_snap_off = SFIRST + 40u * SROW + 32u * 4u;
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "swap", 1);
    lagfx_protocol_t *p = mk();
    def_task(p, 1);
    build_objects(); surf_lists();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    const uint32_t res[1][2] = { { REF_M1, 2 } };

    /* (1) normal swap: the copy finishes inside the bounded wait -> the guest holds the frame when the swap stamp is published (and when the shell is told) */
    surf_fill(SENT);
    run_exec(p, 100, REF_M1, 2, k_blue, false, res, 1, true);
    assert(cell(1) == 100 && *surf_px(32, 40) == 0xabababab);                 /* flag 2 only: owed, the guest pages are not told */
    g_snap_stamp = 101; g_snap_n = 0; g_disp_cmds = 0;
    swap_to(p, 101, MAP_OK);
    assert(cell(1) == 101 && g_snap_n == 1 && g_disp_cmds == 1);
    assert(g_snap_px == BLUE && g_disp_px == BLUE);
    printf("PASS: swap whose copy finishes in time: the guest holds the GPU frame when the shell is told and when the stamp is published\n");

    /* (2) the swap's copy does not finish inside the bounded wait (hook 13: its fence is not seen signalled): the stamp of the swap must NOT be published before the
     * copy has been paid. Same rule as a pending exec (arm64_exec_run.c: the stamp waits for the write-backs). */
    surf_fill(SENT);
    run_exec(p, 110, REF_M1, 2, k_blue, false, res, 1, true);
    assert(cell(1) == 110 && *surf_px(32, 40) == 0xabababab);
    g_snap_stamp = 111; g_snap_n = 0;
    lagfx_a64_test_hook = 13;
    swap_to(p, 111, MAP_OK);
    assert(lagfx_a64_res_is_pending(p) && *surf_px(32, 40) == 0xabababab);    /* the copy is parked: the guest still holds the old frame */
    printf("INFO: swap copy parked; stamp cell = %u (111 = published before the frame was captured)\n", cell(1));
    assert(cell(1) != 111);                                                    /* FAILS BEFORE THE FIX: the guest was told 'swap done' with the frame not captured */
    lagfx_a64_test_hook = 0;
    for (int i = 0; i < 200 && cell(1) != 111; i++) { lagfx_arm64_poll_completions(p); usleep(2000); }
    assert(cell(1) == 111 && g_snap_n == 1);
    assert(*surf_px(32, 40) == BLUE && g_snap_px == BLUE);                     /* when the stamp finally went out, the frame was in the guest pages */
    assert(!lagfx_a64_res_is_pending(p));
    printf("PASS: a swap whose copy is parked publishes its stamp only after the frame is in the guest pages\n");

    lagfx_arm64_cq_shutdown(p, 0);
    lagfx_a64_exec_free(p);
    free(p);
    if (g_dev->vk->device != VK_NULL_HANDLE) {
        if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
        if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
    }
    lagfx_device_free(g_dev);
    free(g_mem);
    puts("PASS: swap stamp order");
    return 0;
}
