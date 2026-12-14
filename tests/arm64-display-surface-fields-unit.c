/* Display / surface field audit (docs/field-audit-display-surface.md): type-11 mapped textures over guest display surfaces with NON-DEFAULT geometry, checked against
 * expected values computed IN THIS FILE (an analytic triangle-coverage model, hand-written binary16 constants, a CPU pitch walker, an independent half -> 8 bit model),
 * never against output of the code under test.
 *
 *   A  BGRA 101x37, row pitch 456 (> 404), odd first-byte offset, rows straddling 16 KiB pages: clear + triangle, viewport UNSET (what the real guest sends), explicit full
 *      viewport, and a sub-rectangle viewport (crop / offset); padding bytes untouched.
 *   B  'RGhA' 77x45, row pitch 656 (> 616), first offset: exact binary16 words; guest upload of a coordinate pattern (flag 1) round-trips through the GPU image and a Load
 *      pass; the written-back guest pages converted by lagfx_rgha_to_bgra8 (strided, padding poisoned with NaN halves) equal an independent half -> unorm8 model.
 *   C  resolution change of ONE mapping id (64x48 -> 40x72, other pages / pitch / first): a new ref gets an image of the new size, written at the new geometry; the old
 *      surface's pages are not touched; the swap resolves to the newest size. Same ref + same entry after the change: observed and PRINTED (not asserted correct).
 *   D  A/B surfaces of different size and format (BGRA 64x48, BGRA 40x72, RGhA 77x45), immediate and =swap write-back, real op-8 commands through the dispatcher with
 *      arbitrary values in every payload word except the mapping id: the shell callback sees the command byte for byte, the counters move, the pages of the named
 *      surface hold its colour.
 *   E  the type-11 description's own width / height (32x16 / 200x200) differ from the surface's: the image has the SURFACE's size (current design, INFER vs Metal).
 *   F  Metal pixel format 80 vs 81 (sRGB) on a BGRA surface.
 * lavapipe only. Run twice by meson: default backend and LAGFX_VK_FORCE_LEGACY_RENDERPASS=1. NO Metal oracle exists: "pass" means "equals the model written here".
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
#include "vulkan/pixel_convert.h"
#include <vulkan/vulkan.h>
#include "arm64-exec-run-shaders.h"
#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

extern uint64_t lagfx_vk_validation_msg_count;

#define MEM_SIZE   (4u << 20)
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
static int g_fail;
static void fail(const char *fmt, ...) { va_list ap; va_start(ap, fmt); fputs("FAIL: ", stdout); vprintf(fmt, ap); putchar('\n'); va_end(ap); g_fail++; }
#define CHECK(c, ...) do { if (!(c)) fail(__VA_ARGS__); } while (0)

static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; g_irq++; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static void put32(uint64_t gpa, uint32_t v) { memcpy(g_mem + gpa, &v, 4); }
static lagfx_device_t *g_dev;
static uint32_t g_wp;

/* ---- the fake shell's surface table: mapping id -> geometry. Pages of one surface are laid in REVERSE pfn order (a contiguity assumption would fail). ---- */
#define BGRA 0x42475241u
#define RGHA 0x52476841u
typedef struct { bool used; uint32_t id, fourcc, w, h, first, list_pfn, pg_pfn0, npages; uint64_t row, alloc; } surf_t;
static surf_t g_s[8];
static int g_desc_calls;
static void surf_define(int k, uint32_t id, uint32_t fourcc, uint32_t w, uint32_t h, uint64_t row, uint32_t first, uint32_t pfn_base) {
    surf_t *s = &g_s[k];
    s->used = true, s->id = id, s->fourcc = fourcc, s->w = w, s->h = h, s->row = row, s->first = first, s->alloc = row * h;
    s->npages = (uint32_t)((s->alloc + first + 0x3fffu) >> 14);
    assert(s->npages <= 8u);
    s->list_pfn = pfn_base, s->pg_pfn0 = pfn_base + 1u;
    uint32_t *l = (uint32_t *)(g_mem + ((uint64_t)s->list_pfn << 14));
    for (uint32_t i = 0; i < s->npages; i++) l[i] = ((s->pg_pfn0 + (s->npages - 1u - i)) << 2) | 1u;   /* (pfn << 14) >> 12, bit 0 present */
}
static uint8_t *surf_off(int k, uint64_t off) { const surf_t *s = &g_s[k]; uint64_t pg = off >> 14; assert(pg < s->npages); return g_mem + ((uint64_t)(s->pg_pfn0 + (s->npages - 1u - pg)) << 14) + (off & 0x3fffu); }
static uint8_t *surf_px(int k, uint32_t x, uint32_t y, uint32_t bpp) { return surf_off(k, (uint64_t)g_s[k].first + (uint64_t)y * g_s[k].row + (uint64_t)x * bpp); }
/* byte-wise access: the pages of a surface are NOT contiguous in guest memory and an 8-byte pixel at an odd first offset straddles a page boundary */
static void surf_get(int k, uint32_t x, uint32_t y, uint32_t bpp, void *out) { uint64_t off = (uint64_t)g_s[k].first + (uint64_t)y * g_s[k].row + (uint64_t)x * bpp; for (uint32_t i = 0; i < bpp; i++) ((uint8_t *)out)[i] = *surf_off(k, off + i); }
static void surf_put(int k, uint32_t x, uint32_t y, uint32_t bpp, const void *in) { uint64_t off = (uint64_t)g_s[k].first + (uint64_t)y * g_s[k].row + (uint64_t)x * bpp; for (uint32_t i = 0; i < bpp; i++) *surf_off(k, off + i) = ((const uint8_t *)in)[i]; }
static void surf_poison(int k, uint8_t v) { for (uint32_t i = 0; i < g_s[k].npages; i++) memset(g_mem + ((uint64_t)(g_s[k].pg_pfn0 + i) << 14), v, 0x4000); }
static bool in_pixels(int k, uint64_t off, uint32_t bpp) {   /* is surface byte `off` inside a pixel of the w x h image (padding / head / tail excluded)? */
    const surf_t *s = &g_s[k];
    if (off < s->first) return false;
    uint64_t r = (off - s->first) / s->row, c = (off - s->first) % s->row;
    return r < s->h && c < (uint64_t)s->w * bpp;
}
static bool get_desc(void *o, uint32_t id, uint8_t *out, size_t cap, size_t *len) {
    (void)o; g_desc_calls++;
    for (int k = 0; k < 8; k++) if (g_s[k].used && g_s[k].id == id) {
        uint8_t d[0x70]; memset(d, 0, sizeof d);
        const surf_t *s = &g_s[k];
        uint32_t l = ((s->list_pfn << 14) >> 12) | 1u; uint64_t w = s->w, h = s->h;
        memcpy(d, &l, 4); memcpy(d + 4, &s->fourcc, 4); memcpy(d + 0x18, &s->alloc, 8); memcpy(d + 0x20, &w, 8); memcpy(d + 0x28, &h, 8); memcpy(d + 0x30, &s->row, 8); memcpy(d + 0x60, &s->first, 4);
        if (cap < sizeof d) return false;
        memcpy(out, d, sizeof d); *len = sizeof d;
        return true;
    }
    return false;
}
/* the shell's display_command: records the LAST command byte for byte */
static uint8_t g_dc[256]; static uint32_t g_dc_len, g_dc_chan; static int g_dc_n;
static void display_command(void *o, uint32_t chan, const uint8_t *cmd, uint32_t len) { (void)o; g_dc_n++; g_dc_chan = chan; g_dc_len = len; memcpy(g_dc, cmd, len < sizeof g_dc ? len : sizeof g_dc); }

static lagfx_device_t *make_device(void) {
    lagfx_device_descriptor_t d;
    memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xfeedu;
    d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map; d.shell.unmap_memory = cb_unmap;
    d.shell.read_memory = rd; d.shell.write_memory = wr; d.shell.raise_interrupt = irq;
    static lagfx_device_ext_t ext = LAGFX_DEVICE_EXT_INIT; ext.get_surface_desc = get_desc; ext.display_command = display_command;
    d.thread_count = 2;
    char *err = NULL;
    return lagfx_device_new_v2(&d, &ext, &err);
}

static void submit_raw(lagfx_protocol_t *p, uint16_t op, uint16_t arg8, uint32_t stamp, const uint32_t *words, uint32_t nwords) {
    uint32_t len = 12u + nwords * 4u;
    uint64_t ring = (uint64_t)RING_PFN0 << 14;
    uint8_t cmd[2048]; memset(cmd, 0, sizeof cmd);
    assert(len <= sizeof cmd);
    memcpy(cmd, &op, 2); memcpy(cmd + 2, &arg8, 2); memcpy(cmd + 4, &len, 4); memcpy(cmd + 8, &stamp, 4);
    if (nwords) memcpy(cmd + 12, words, nwords * 4u);
    assert(g_wp % 0x10000u + len <= 0x10000u);
    memcpy(g_mem + ring + (g_wp % 0x10000u), cmd, len);
    g_wp += len;
    put32(((uint64_t)SHARED_PFN << 14) + LAGFX_RING_FIFO_DESC_BASE_OFFSET + 0x00, g_wp);
    p->current_chan_id = 1;
    channel_compute_dispatcher_drain(p, 1);
}
static void submit(lagfx_protocol_t *p, uint16_t op, uint32_t stamp, const uint32_t *words, uint32_t nwords) { submit_raw(p, op, 0, stamp, words, nwords); }

static lagfx_protocol_t *mk(void) {
    memset(g_mem, 0, MEM_SIZE); g_wp = 0; g_irq = 0;
    memset(g_s, 0, sizeof g_s);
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

#define VA_PAY    0x4000u
#define VPN_VB    10u
#define VPN_CMD   16u
#define REF_VB    2u
#define REF_PIPE  3u
static void entry(uint32_t ref, uint32_t type, uint32_t size, uint64_t addr) {
    uint32_t e[3] = { type | size << 8, (uint32_t)addr, (uint32_t)(addr >> 32) };
    va_write(0x100u + ref * 12u, e, 12);
}
/* type 11 payload {u64 mapping, u32 tag 0x39, u32 size 0x38, u32 ref, v2 description (type +0, format u16 +1, usage u32 +3, width u32 +7, height u32 +11)}; dw / dh = the description's own size (0 = unset) */
static void put_mapped(uint32_t ref, uint32_t slot, uint64_t mapping, uint32_t fmt, uint32_t dw, uint32_t dh) {
    uint8_t h[20 + 0x38]; memset(h, 0, sizeof h);
    uint32_t tag = 0x39, sz = 0x38; memcpy(h, &mapping, 8); memcpy(h + 8, &tag, 4); memcpy(h + 12, &sz, 4); memcpy(h + 16, &ref, 4);
    uint8_t *d = h + 20;
    d[0] = 2; d[1] = (uint8_t)fmt; d[2] = (uint8_t)(fmt >> 8);
    memcpy(d + 7, &dw, 4); memcpy(d + 11, &dh, 4);
    va_write(VA_PAY + 0x400 + slot * 0x80, h, sizeof h);
    entry(ref, 11, sizeof h, VA_PAY + 0x400 + slot * 0x80);
}
static void build_common(void) {
    const float v[8] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f, 0.0f, 0.0f };
    va_write((uint64_t)VPN_VB << 14, v, sizeof v);
    { uint8_t h[16] = {0}; uint64_t len = 0x4000; uint32_t vp = VPN_VB; memcpy(h, &len, 8); memcpy(h + 8, &vp, 4); va_write(VA_PAY + 0x200, h, 16); entry(REF_VB, 1, 16, VA_PAY + 0x200); }
    uint8_t pl[16] = {0}; uint32_t ptag = 0xe; memcpy(pl, &ptag, 4);
    va_write(VA_PAY + 0x300, pl, 16);
    entry(REF_PIPE, 7, 16, VA_PAY + 0x300);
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
/* viewport mode: 0 = none sent (the real guest's case: unset = the whole target), 1 = explicit {0, 0, w, h}, 2 = the sub-rectangle g_vp[] */
static int g_vp_mode; static double g_vp[4]; static uint32_t g_tw, g_th;
static void cb_render_common(void) {
    if (g_vp_mode == 1) { double v[6] = { 0, 0, g_tw, g_th, 0, 1 }; cb_cmd(130, v, sizeof v); }
    if (g_vp_mode == 2) { double v[6] = { g_vp[0], g_vp[1], g_vp[2], g_vp[3], 0, 1 }; cb_cmd(130, v, sizeof v); }
    uint32_t pr = REF_PIPE; cb_cmd(116, &pr, 4);
    uint8_t r[20]; uint32_t idx = 0, cnt = 1, vb = REF_VB; uint64_t off = 0;
    memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &vb, 4); memcpy(r + 12, &off, 8); cb_cmd(125, r, 20);
}
static void run_exec(lagfx_protocol_t *p, uint32_t stamp, uint32_t target, uint16_t load, const double clear[4], bool draw, uint32_t rflags) {
    cb_reset(0); cb_pass(target, load, clear); cb_render_common();
    if (draw) { uint8_t r[8] = { 3, 0, 0, 0, 0, 0, 3, 0 }; cb_cmd(1, r, 8); }
    uint32_t len = cb_finish(0);
    uint32_t w[3 + 2 * 3 + 4], n = 0;
    w[n++] = 1; w[n++] = 3; w[n++] = 1;
    w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = target; w[n++] = rflags;
    { uint64_t off = (uint64_t)VPN_CMD << 14, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(p, 0x43, stamp, w, n);
}
/* flag-only exec without a command buffer (resource flags such as 0x01 = guest wrote it) */
static void run_flags(lagfx_protocol_t *p, uint32_t stamp, uint32_t ref, uint32_t rflags) {
    uint32_t w[3 + 2 * 3], n = 0;
    w[n++] = 1; w[n++] = 3; w[n++] = 0;
    w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = ref; w[n++] = rflags;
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

/* ---- independent expected values ---- */
/* The triangle of the vertex buffer in METAL conventions (documented API fact: clip +y is up, the viewport origin is top-left): apex (0, +0.9) near the TOP of the
 * viewport, base y = -0.9 near the bottom. px = ox + (x + 1) / 2 * vw, py = oy + (1 - y) / 2 * vh. Coverage by edge functions at the pixel centre; a pixel whose centre is
 * within 1.25 px of an edge is "don't care" (rasterisation rule details are not part of this audit). Returns 1 inside, 0 outside, -1 don't care. */
static int tri_cover(double ox, double oy, double vw, double vh, uint32_t x, uint32_t y) {
    const double ax = ox + 0.05 * vw, ay = oy + 0.95 * vh, bx = ox + 0.95 * vw, by = oy + 0.95 * vh, cx = ox + 0.5 * vw, cy = oy + 0.05 * vh;
    const double px = x + 0.5, py = y + 0.5;
    const double ex[3][4] = { { ax, ay, bx, by }, { bx, by, cx, cy }, { cx, cy, ax, ay } };
    int inside = 1; double mind = 1e30;
    for (int i = 0; i < 3; i++) {
        double dx = ex[i][2] - ex[i][0], dy = ex[i][3] - ex[i][1], len = sqrt(dx * dx + dy * dy);
        double cr = (dx * (py - ex[i][1]) - dy * (px - ex[i][0])) / len;   /* signed distance to the edge line */
        if (fabs(cr) < mind) mind = fabs(cr);
        if (cr > 0) inside = 0;   /* a -> b -> c is clockwise in a y-down frame here: inside = all cross products <= 0 */
    }
    if (mind < 1.25) return -1;
    return inside;
}

/* unorm8 of a binary16 word, independent of pixel_convert.c: decode with ldexp, clamp, floor(v * 255 + 0.5) */
static uint8_t model_u8(uint16_t h) {
    int e = (h >> 10) & 31, m = h & 1023; double v;
    if (e == 31) return m ? 0 : (h & 0x8000 ? 0 : 255);
    v = e ? ldexp(1.0 + m / 1024.0, e - 15) : ldexp(m / 1024.0, -14);
    if (h & 0x8000) v = -v;
    if (!(v > 0)) return 0;
    if (v >= 1) return 255;
    return (uint8_t)floor(v * 255.0 + 0.5);
}

static const double GREEN4[4] = { 0, 1, 0, 1 }, BLUE4[4] = { 0, 0, 1, 1 }, HCLR[4] = { 0.25, 0.5, 0.75, 1.0 };   /* 0.25 / 0.5 / 0.75 / 1 are exact binary16: 0x3400 0x3800 0x3a00 0x3c00 */
#define GREEN 0xff00ff00u
#define RED   0xffff0000u
#define BLUEc 0xff0000ffu
#define SENT  0xabu

/* verify a BGRA surface k after an exec that cleared to `clr` and drew the triangle of the viewport (ox, oy, vw, vh); padding must still be SENT */
static void check_bgra_tri(int k, uint32_t clr, double ox, double oy, double vw, double vh, const char *what) {
    const surf_t *s = &g_s[k];
    uint64_t nin = 0, nout = 0, bad = 0, pad_bad = 0;
    for (uint32_t y = 0; y < s->h; y++) for (uint32_t x = 0; x < s->w; x++) {
        int c = tri_cover(ox, oy, vw, vh, x, y);
        uint32_t got; memcpy(&got, surf_px(k, x, y, 4), 4);
        if (c < 0) continue;
        if (c) nin++; else nout++;
        if (got != (c ? RED : clr)) { if (bad++ < 3) printf("  %s: px(%u,%u) got %08x want %08x\n", what, x, y, got, c ? RED : clr); }
    }
    for (uint64_t off = 0; off < ((uint64_t)s->npages << 14); off++) if (!in_pixels(k, off, 4) && *surf_off(k, off) != SENT) pad_bad++;
    CHECK(bad == 0, "%s: %llu pixels differ from the model (inside %llu, outside %llu)", what, (unsigned long long)bad, (unsigned long long)nin, (unsigned long long)nout);
    CHECK(pad_bad == 0, "%s: %llu padding / head / tail bytes were overwritten", what, (unsigned long long)pad_bad);
    CHECK(nin > (uint64_t)(s->w * s->h) / 8u && nout > (uint64_t)(s->w * s->h) / 8u, "%s: model not discriminating (in %llu out %llu)", what, (unsigned long long)nin, (unsigned long long)nout);
}
static void viewport_set(int mode, uint32_t tw, uint32_t th, double ox, double oy, double vw, double vh) { g_vp_mode = mode, g_tw = tw, g_th = th, g_vp[0] = ox, g_vp[1] = oy, g_vp[2] = vw, g_vp[3] = vh; }

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    setenv("VK_LAYER_ENABLES", "VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT", 0);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk();
    def_task(p, 1);
    build_common();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);

    /* ---------------- A: BGRA 101x37, row 456, first 0x2a44 ---------------- */
    surf_define(0, 7, BGRA, 101, 37, 456, 0x2a44, 100);
    put_mapped(10, 0, 7, 80, 0, 0);
    for (int mode = 0; mode < 3; mode++) {
        surf_poison(0, SENT);
        viewport_set(mode, 101, 37, 20, 6, 60, 25);
        run_exec(p, 1 + mode, 10, 2, GREEN4, true, 2 | 4);
        const double ox = mode == 2 ? 20 : 0, oy = mode == 2 ? 6 : 0, vw = mode == 2 ? 60 : 101, vh = mode == 2 ? 25 : 37;
        check_bgra_tri(0, GREEN, ox, oy, vw, vh, mode == 0 ? "A viewport unset" : mode == 1 ? "A viewport full" : "A viewport sub-rect (crop+offset)");
    }
    CHECK(CNT(p).mapped_created == 1 && CNT(p).mapped_unsupported == 0 && CNT(p).no_target == 0, "A: counters created=%llu unsupported=%llu no_target=%llu", (unsigned long long)CNT(p).mapped_created, (unsigned long long)CNT(p).mapped_unsupported, (unsigned long long)CNT(p).no_target);
    { uint32_t w = 0, h = 0, fc = 0, mf = 0; int32_t vf = 0;
      CHECK(lagfx_a64_res_display_info(p, 7, &w, &h, &fc, &mf, &vf) && w == 101 && h == 37 && fc == BGRA && vf == VK_FORMAT_B8G8R8A8_UNORM, "A: display_info %ux%u fourcc %08x vk %d", w, h, fc, vf); }
    printf("A done (BGRA 101x37 row 456 first 0x2a44)\n");

    /* ---------------- H: guest pattern upload (flag 1) on A: x/y encoded, pitch + first honoured; Load pass + flag 4 leaves the pages as they were ---------------- */
    for (uint32_t y = 0; y < 37; y++) for (uint32_t x = 0; x < 101; x++) { uint8_t *q = surf_px(0, x, y, 4); q[0] = (uint8_t)x; q[1] = (uint8_t)y; q[2] = (uint8_t)(x * 3 + y); q[3] = 0xff; }
    run_flags(p, 10, 10, 1);
    { uint8_t img[101 * 37 * 4]; uint32_t w = 0, h = 0; uint64_t bad = 0;
      CHECK(lagfx_a64_res_readback(p, 1, 10, img, sizeof img, &w, &h) && w == 101 && h == 37, "H: readback %ux%u", w, h);
      for (uint32_t y = 0; y < 37; y++) for (uint32_t x = 0; x < 101; x++) { const uint8_t *q = img + ((size_t)y * 101 + x) * 4; if (q[0] != (uint8_t)x || q[1] != (uint8_t)y || q[2] != (uint8_t)(x * 3 + y) || q[3] != 0xff) bad++; }
      CHECK(bad == 0, "H: %llu pixels of the uploaded pattern differ in the GPU image (pitch / first offset / page straddle)", (unsigned long long)bad); }
    printf("H done (guest upload honours pitch / first)\n");

    /* ---------------- B: RGhA 77x45, row 656, first 0x1004 ---------------- */
    surf_define(1, 8, RGHA, 77, 45, 656, 0x1004, 112);
    put_mapped(11, 1, 8, 115, 0, 0);
    surf_poison(1, SENT);
    viewport_set(0, 77, 45, 0, 0, 0, 0);
    run_exec(p, 20, 11, 2, HCLR, true, 2 | 4);
    { const surf_t *s = &g_s[1]; uint64_t bad = 0, nin = 0, pad_bad = 0;
      const uint16_t clr[4] = { 0x3400, 0x3800, 0x3a00, 0x3c00 }, red[4] = { 0x3c00, 0, 0, 0x3c00 };
      for (uint32_t y = 0; y < s->h; y++) for (uint32_t x = 0; x < s->w; x++) {
          int c = tri_cover(0, 0, 77, 45, x, y); if (c < 0) continue; if (c) nin++;
          uint16_t got[4]; surf_get(1, x, y, 8, got);
          if (memcmp(got, c ? red : clr, 8)) { if (bad++ < 3) printf("  B: px(%u,%u) got %04x %04x %04x %04x\n", x, y, got[0], got[1], got[2], got[3]); }
      }
      for (uint64_t off = 0; off < ((uint64_t)s->npages << 14); off++) if (!in_pixels(1, off, 8) && *surf_off(1, off) != SENT) pad_bad++;
      CHECK(bad == 0 && pad_bad == 0 && nin > 300, "B: RGhA words: %llu bad pixels, %llu bad padding bytes (inside %llu)", (unsigned long long)bad, (unsigned long long)pad_bad, (unsigned long long)nin);
      /* half -> BGRA8 on the written-back pages: padded source (NaN halves in the padding), padded destination */
      const uint32_t ss = 656, ds = 77 * 4 + 12;
      uint8_t *src = malloc((size_t)ss * 45), *dst = malloc((size_t)ds * 45);
      for (uint32_t y = 0; y < 45; y++) { for (uint32_t i = 0; i < ss; i += 2) { src[(size_t)y * ss + i] = 0x00; src[(size_t)y * ss + i + 1] = 0x7e; } for (uint32_t x = 0; x < 77; x++) surf_get(1, x, y, 8, src + (size_t)y * ss + x * 8); }
      memset(dst, 0x5c, (size_t)ds * 45);
      CHECK(lagfx_rgha_to_bgra8(src, ss, dst, ds, 77, 45), "B: rgha_to_bgra8 refused strided input");
      uint64_t cbad = 0, dpad = 0;
      for (uint32_t y = 0; y < 45; y++) {
          for (uint32_t x = 0; x < 77; x++) {
              uint16_t hw[4]; memcpy(hw, src + (size_t)y * ss + x * 8, 8);
              const uint8_t *q = dst + (size_t)y * ds + x * 4;
              if (q[2] != model_u8(hw[0]) || q[1] != model_u8(hw[1]) || q[0] != model_u8(hw[2]) || q[3] != model_u8(hw[3])) cbad++;
          }
          for (uint32_t i = 77 * 4; i < ds; i++) if (dst[(size_t)y * ds + i] != 0x5c) dpad++;
      }
      /* the model itself: clear colour 0.25 / 0.5 / 0.75 / 1 -> floor(v * 255 + 0.5) = 64 / 128 / 191 / 255 (BGRA: 191 128 64 255) */
      const uint8_t *q = dst + 0 * ds + 0 * 4; /* pixel (0,0) is outside the triangle */
      CHECK(q[0] == 191 && q[1] == 128 && q[2] == 64 && q[3] == 255, "B: converted clear pixel b g r a = %u %u %u %u (want 191 128 64 255)", q[0], q[1], q[2], q[3]);
      CHECK(cbad == 0 && dpad == 0, "B: half -> BGRA8: %llu pixels differ from the model, %llu destination padding bytes written", (unsigned long long)cbad, (unsigned long long)dpad);
      free(src); free(dst); }
    /* pattern upload on RGhA (raw words encoding x / y), then a Load pass + flag 4: the guest pages are unchanged */
    for (uint32_t y = 0; y < 45; y++) for (uint32_t x = 0; x < 77; x++) { uint16_t w4[4] = { (uint16_t)(0x100u + x), (uint16_t)(0x200u + y), (uint16_t)(0x300u + x * 7 + y), 0x3c00 }; surf_put(1, x, y, 8, w4); }
    run_flags(p, 21, 11, 1);
    { static const double none[4] = { 0, 0, 0, 0 };
      run_exec(p, 22, 11, 1, none, false, 2 | 4);   /* Load, no draw: the pixels must survive GPU -> guest unchanged */
      uint64_t bad = 0;
      for (uint32_t y = 0; y < 45; y++) for (uint32_t x = 0; x < 77; x++) { uint16_t w4[4] = { (uint16_t)(0x100u + x), (uint16_t)(0x200u + y), (uint16_t)(0x300u + x * 7 + y), 0x3c00 }, g[4]; surf_get(1, x, y, 8, g); if (memcmp(g, w4, 8)) bad++; }
      CHECK(bad == 0, "B: pattern upload + Load pass + write-back: %llu pixels changed", (unsigned long long)bad); }
    printf("B done (RGhA 77x45 row 656)\n");

    /* ---------------- C: resolution change of mapping id 7: 101x37 -> 40x72 (other pitch / first / pages), via a NEW ref ---------------- */
    surf_poison(0, SENT);
    run_exec(p, 30, 10, 2, BLUE4, false, 2 | 4);   /* the old surface, last time */
    CHECK(*(uint32_t *)surf_px(0, 50, 20, 4) == BLUEc, "C: old surface not blue before the change");
    surf_define(2, 7, BGRA, 40, 72, 232, 0x3c, 120);   /* same id 7, new geometry; surface slot 0 (old geometry) is replaced in the shell table: only ONE descriptor per id exists */
    g_s[0].used = false;
    surf_poison(2, SENT);
    put_mapped(12, 2, 7, 80, 0, 0);
    viewport_set(0, 40, 72, 0, 0, 0, 0);
    { uint64_t cr0 = CNT(p).mapped_created;
      run_exec(p, 31, 12, 2, GREEN4, true, 2 | 4);
      CHECK(CNT(p).mapped_created == cr0 + 1, "C: new ref over a re-sized mapping created no new image (created %llu -> %llu)", (unsigned long long)cr0, (unsigned long long)CNT(p).mapped_created);
      check_bgra_tri(2, GREEN, 0, 0, 40, 72, "C new size 40x72");
      uint32_t w = 0, h = 0; lagfx_a64_res_display_info(p, 7, &w, &h, NULL, NULL, NULL);
      CHECK(w == 40 && h == 72, "C: display_info after the change %ux%u (want 40x72)", w, h);
      uint8_t img[40 * 72 * 4]; uint32_t rw = 0, rh = 0;
      CHECK(lagfx_a64_res_readback(p, 1, 12, img, sizeof img, &rw, &rh) && rw == 40 && rh == 72, "C: readback of the new ref %ux%u", rw, rh); }
    /* the OLD ref (same entry, payload unchanged) after the change: observed behaviour, printed */
    { uint64_t wb0 = CNT(p).mapped_written_back, un0 = CNT(p).mapped_unsupported;
      surf_poison(2, SENT);
      run_exec(p, 32, 10, 2, BLUE4, false, 2 | 4);
      uint32_t w = 0, h = 0; lagfx_a64_obj_t *o = lagfx_a64_res_lookup(p, 1, 10);
      uint8_t tmp[101 * 37 * 4]; lagfx_a64_res_readback(p, 1, 10, tmp, sizeof tmp, &w, &h);
      printf("INFO C: old ref 10 (entry unchanged) after the id was re-made 101x37 -> 40x72: image %ux%u, object ms=%p, written_back +%llu, unsupported +%llu, guest pages of the NEW surface first px %08x (SENT = nothing written)\n",
             w, h, o ? (void *)o->ms : NULL, (unsigned long long)(CNT(p).mapped_written_back - wb0), (unsigned long long)(CNT(p).mapped_unsupported - un0), *(uint32_t *)surf_px(2, 0, 0, 4)); }
    printf("C done\n");

    /* ---------------- D: A/B surfaces of different size and format, real op-8 commands ---------------- */
    p = mk(); def_task(p, 1);   /* a fresh protocol object = a fresh mirror: nothing of C is left (the old one is leaked on purpose) */
    build_common(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    surf_define(0, 7, BGRA, 64, 48, 288, 0x100, 100);
    surf_define(1, 20, BGRA, 40, 72, 200, 0x24, 112);
    surf_define(2, 30, RGHA, 77, 45, 656, 0x1004, 124);
    put_mapped(10, 0, 7, 80, 0, 0); put_mapped(11, 1, 20, 80, 0, 0); put_mapped(12, 2, 30, 115, 0, 0);
    viewport_set(0, 0, 0, 0, 0, 0, 0);
    for (int k = 0; k < 3; k++) surf_poison(k, SENT);
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "swap", 1);   /* execs only OWE the surfaces; a display command pays them */
    run_exec(p, 40, 10, 2, GREEN4, true, 2);
    run_exec(p, 41, 11, 2, BLUE4, true, 2);
    run_exec(p, 42, 12, 2, HCLR, true, 2);
    CHECK(*(uint8_t *)surf_px(0, 3, 3, 4) == SENT && *(uint8_t *)surf_px(1, 3, 3, 4) == SENT && *(uint8_t *)surf_px(2, 3, 3, 8) == SENT, "D: surfaces written before any display command in =swap mode");
    { uint32_t w[10] = { 0xaaaa0001u, 0x77u, 20u, 0u, 0x118000u, 0u, 0x4000u, 0u, 257u, 0x48400000u };   /* words 0 / 1 / 4..9: arbitrary values; mapping = words 2..3 */
      uint64_t sw0 = p->diag2.disp.op_swap, res0 = p->diag2.disp.surface_resolved, gc0 = p->diag2.disp.gpu_content, wbk0 = p->diag2.disp.written_back, hs0 = p->diag2.disp.handed_to_shell;
      int dn0 = g_dc_n;
      submit(p, 8, 50, w, 10);
      CHECK(p->diag2.disp.op_swap == sw0 + 1 && p->diag2.disp.surface_resolved == res0 + 1 && p->diag2.disp.gpu_content == gc0 + 1 && p->diag2.disp.written_back == wbk0 + 1 && p->diag2.disp.handed_to_shell == hs0 + 1, "D: swap counters");
      CHECK(g_dc_n == dn0 + 1 && g_dc_len == 12u + 40u && !memcmp(g_dc + 12, w, 40) && g_dc[0] == 8, "D: the shell did not get the command byte for byte (len %u)", g_dc_len);
      /* =swap pays EVERY owed surface, not only the named one (A and the RGhA one too) */
      check_bgra_tri(0, GREEN, 0, 0, 64, 48, "D surface A (named by no swap) 64x48");
      check_bgra_tri(1, 0xff0000ffu, 0, 0, 40, 72, "D surface B (named) 40x72");
      { const surf_t *s = &g_s[2]; uint64_t bad = 0; const uint16_t clr[4] = { 0x3400, 0x3800, 0x3a00, 0x3c00 };
        for (uint32_t y = 0; y < s->h; y++) for (uint32_t x = 0; x < s->w; x++) { int c = tri_cover(0, 0, 77, 45, x, y); if (c < 0) continue; uint16_t g[4]; surf_get(2, x, y, 8, g); const uint16_t red[4] = { 0x3c00, 0, 0, 0x3c00 }; if (memcmp(g, c ? red : clr, 8)) bad++; }
        CHECK(bad == 0, "D: RGhA surface after a swap that named another mapping: %llu bad pixels", (unsigned long long)bad); }
      uint32_t dw = 0, dh = 0; lagfx_a64_res_display_info(p, 20, &dw, &dh, NULL, NULL, NULL);
      CHECK(dw == 40 && dh == 72, "D: display_info(20) %ux%u", dw, dh);
      lagfx_a64_res_display_info(p, 30, &dw, &dh, NULL, NULL, NULL);
      CHECK(dw == 77 && dh == 45, "D: display_info(30) %ux%u", dw, dh); }
    /* barrier slots: arg_count_8b = 1 moves the arguments 8 bytes later; the library must read the mapping id from there */
    { uint32_t w[12] = { 0xdeadbeefu, 0xfeedfaceu, 0x1111u, 0x2222u, 0x3u, 0u, 0u, 0u, 0u, 0u, 0u, 0u }; w[4] = 7u; w[5] = 0u;   /* slot (2 words), then port, w1, mapping 7 */
      uint64_t res0 = p->diag2.disp.surface_resolved, un0 = p->diag2.disp.surface_unresolved;
      submit_raw(p, 8, 1, 51, w, 12);
      /* with the slot skipped, words 2..3 (barrier slot count 1 => 8 bytes) -> payload[8 + 8] = w[4], w[5] = mapping 7 */
      CHECK(p->diag2.disp.surface_resolved == res0 + 1 && p->diag2.disp.surface_unresolved == un0, "D: swap with one barrier slot did not resolve mapping 7 (resolved +%llu unresolved +%llu)", (unsigned long long)(p->diag2.disp.surface_resolved - res0), (unsigned long long)(p->diag2.disp.surface_unresolved - un0)); }
    unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    printf("D done (A/B surfaces 64x48 / 40x72 / RGhA 77x45)\n");

    /* ---------------- E: description width / height differ from the surface's ---------------- */
    surf_define(3, 40, BGRA, 64, 48, 288, 0, 136);
    put_mapped(13, 3, 40, 80, 32, 16);
    put_mapped(14, 4, 40, 80, 200, 200);
    surf_poison(3, SENT);
    run_exec(p, 60, 13, 2, GREEN4, false, 2 | 4);
    { uint8_t img[64 * 48 * 4]; uint32_t w = 0, h = 0; uint32_t g = *(uint32_t *)surf_px(3, 63, 47, 4);
      CHECK(lagfx_a64_res_readback(p, 1, 13, img, sizeof img, &w, &h) && w == 64 && h == 48, "E: description 32x16 -> image %ux%u (current design: the SURFACE's size)", w, h);
      CHECK(g == GREEN, "E: the last surface pixel was not written (%08x): the description's smaller size cropped the write-back", g); }
    { lagfx_a64_obj_t *a = lagfx_a64_res_lookup(p, 1, 13), *b = lagfx_a64_res_lookup(p, 1, 14);
      run_exec(p, 61, 14, 1, GREEN4, false, 2);
      b = lagfx_a64_res_lookup(p, 1, 14);
      CHECK(a && b && a->ms == b->ms, "E: two descriptions (32x16 and 200x200) over one mapping id do not share the image"); }
    printf("E done (INFER: whether Metal sizes the texture by the description is not verified here)\n");

    /* ---------------- F: Metal pixel format 80 vs 81 on a BGRA surface ---------------- */
    surf_define(4, 41, BGRA, 32, 32, 160, 0, 140);
    surf_define(5, 42, BGRA, 32, 32, 160, 0, 148);
    put_mapped(15, 5, 41, 80, 0, 0); put_mapped(16, 6, 42, 81, 0, 0);
    { static const double c02[4] = { 0.2, 0.2, 0.2, 1.0 };
      run_exec(p, 70, 15, 2, c02, false, 2 | 4);
      run_exec(p, 71, 16, 2, c02, false, 2 | 4);
      const uint8_t *u = surf_px(4, 5, 5, 4), *sr = surf_px(5, 5, 5, 4);
      const double enc = 1.055 * pow(0.2, 1.0 / 2.4) - 0.055;   /* sRGB OETF, IEC 61966-2-1 */
      const int want_s = (int)floor(enc * 255.0 + 0.5);
      CHECK(abs((int)u[0] - 51) <= 1 && abs((int)u[1] - 51) <= 1 && abs((int)u[2] - 51) <= 1, "F: format 80 clear 0.2 -> %u %u %u (want 51)", u[0], u[1], u[2]);
      CHECK(abs((int)sr[0] - want_s) <= 1 && abs((int)sr[2] - want_s) <= 1 && sr[3] == 255, "F: format 81 (sRGB) clear 0.2 -> %u %u %u a %u (want %d, linear -> encoded)", sr[0], sr[1], sr[2], sr[3], want_s); }
    printf("F done\n");

    printf("INFO: validation messenger %s, messages %llu\n", g_dev->vk->debug_messenger ? "ACTIVE" : "inactive", (unsigned long long)lagfx_vk_validation_msg_count);
    CHECK(lagfx_vk_validation_msg_count == 0, "validation layer reported %llu message(s)", (unsigned long long)lagfx_vk_validation_msg_count);
    printf("%s (%d failed checks)\n", g_fail ? "FAIL" : "PASS: display / surface field audit", g_fail);
    return g_fail ? 1 : 0;
}
