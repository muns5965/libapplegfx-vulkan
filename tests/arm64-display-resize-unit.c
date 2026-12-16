/* Display surface re-creation at another size (docs/field-audit-display-resize-2026-12.md): what the host does when the guest re-makes the framebuffer surface at another resolution.
 * Expected values are computed IN THIS FILE (analytic triangle-coverage model, a CPU page walker, hand-written binary16 words), never from the code under test; the guest side
 * is real ring commands (op 0x43 execs, op 0x08 swaps, op 0x25 forget) through channel_compute_dispatcher_drain.
 *
 *   R1  SAME ref, SAME table entry, SAME type-11 payload; the shell's descriptor of the mapping id is re-made at another size / pitch / first offset / pages.
 *       CURRENT behaviour, pinned and labelled as such (not claimed correct): the cached object keeps its image, the write-back is refused (mapped_unsupported by site), the new
 *       pages are not written, nothing of the old frame lands in them. A NEW ref over the same id recovers: new image of the new size, exact pixels at the new pitch / first offset,
 *       and the stale ref afterwards never touches the new pages.
 *   R2  the same in =swap mode: the debt is paid by a real op-8 swap, no perpetual debt is left behind by the refused surface.
 *   R3  SUPPORTED re-creation: op 0x25 (forget) of the ref, then the SAME entry / payload over a re-made surface, four times (64x48 -> 40x72 -> 101x37 -> 64x48): every cycle
 *       is rendered at the new size with exact pixels, the old pages stay untouched, display_info follows; on the legacy render pass the framebuffer cache keeps no stale entry.
 *   R4  payload rewritten IN PLACE (same entry) with another mapping id: CURRENT behaviour pinned (the cached object keeps the old mapping).
 *   R5  the refusal counters are visible in the shutdown statistics lines (g7-gpu-run / g7-gpu-unsup).
 *   R6  diagnostics: g7-mapdesc (type-11 description type / format / usage / width x height next to the surface's size, once per distinct combination, bounded) and g7-op8-word
 *       (op 0x08 raw words 0, 1, 4..9 once per distinct value per word, max 32 lines), counted on the captured stderr of real ring commands.
 * lavapipe only; run by meson with the default backend and with LAGFX_VK_FORCE_LEGACY_RENDERPASS=1. NO Metal oracle exists: "pass" means "equals the model written here".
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
#include "vulkan/render_pass.h"
#include "protocol/diag.h"
#include "protocol/display_diag.h"
#include <fcntl.h>
#include <unistd.h>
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


/* ---------------- helpers of this file ---------------- */
static void swap8(lagfx_protocol_t *p, uint32_t stamp, uint32_t mapping) { uint32_t w[10] = { 0, 0, mapping, 0, 0, 0, 0, 0, 0, 0 }; submit(p, 8, stamp, w, 10); }
static void forget25(lagfx_protocol_t *p, uint32_t stamp, uint32_t task, uint32_t ref) { uint32_t w[2] = { task, ref }; submit(p, 0x25, stamp, w, 2); }
static uint32_t all_pages_bytes(int k) { return g_s[k].npages << 14; }
static void snap_pages(int k, uint8_t *dst) { for (uint32_t i = 0; i < g_s[k].npages; i++) memcpy(dst + ((size_t)i << 14), g_mem + ((uint64_t)(g_s[k].pg_pfn0 + i) << 14), 0x4000); }
static bool pages_all(int k, uint8_t v) { for (uint32_t i = 0; i < g_s[k].npages; i++) { const uint8_t *q = g_mem + ((uint64_t)(g_s[k].pg_pfn0 + i) << 14); for (uint32_t j = 0; j < 0x4000; j++) if (q[j] != v) return false; } return true; }
static bool pages_same(int k, const uint8_t *ref) { for (uint32_t i = 0; i < g_s[k].npages; i++) if (memcmp(ref + ((size_t)i << 14), g_mem + ((uint64_t)(g_s[k].pg_pfn0 + i) << 14), 0x4000)) return false; return true; }
static lagfx_protocol_t *fresh(void) {
    lagfx_protocol_t *p = mk(); def_task(p, 1); build_common(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    p->diag2.t0_ns = 1;
    viewport_set(0, 0, 0, 0, 0, 0, 0);
    return p;
}
static bool info_is(lagfx_protocol_t *p, uint32_t id, uint32_t w, uint32_t h) { uint32_t iw = 0, ih = 0; return lagfx_a64_res_display_info(p, id, &iw, &ih, NULL, NULL, NULL) && iw == w && ih == h; }
static bool image_is(lagfx_protocol_t *p, uint32_t ref, uint32_t w, uint32_t h) { static uint8_t img[256 * 256 * 4]; uint32_t rw = 0, rh = 0; return lagfx_a64_res_readback(p, 1, ref, img, sizeof img, &rw, &rh) && rw == w && rh == h; }
static void check_rgha_tri(int k, const uint16_t clr[4], const char *what) {
    const surf_t *s = &g_s[k]; uint64_t bad = 0, nin = 0, pad_bad = 0; const uint16_t red[4] = { 0x3c00, 0, 0, 0x3c00 };
    for (uint32_t y = 0; y < s->h; y++) for (uint32_t x = 0; x < s->w; x++) {
        int c = tri_cover(0, 0, s->w, s->h, x, y); if (c < 0) continue; if (c) nin++;
        uint16_t got[4]; surf_get(k, x, y, 8, got);
        if (memcmp(got, c ? red : clr, 8)) bad++;
    }
    for (uint64_t off = 0; off < ((uint64_t)s->npages << 14); off++) if (!in_pixels(k, off, 8) && *surf_off(k, off) != SENT) pad_bad++;
    CHECK(bad == 0 && pad_bad == 0 && nin > 100, "%s: RGhA words: %llu bad pixels, %llu bad padding bytes (inside %llu)", what, (unsigned long long)bad, (unsigned long long)pad_bad, (unsigned long long)nin);
}

/* R1 / R2: same ref + entry + payload, the descriptor of mapping 7 re-made at 40x72 (pitch 232, first 0x3c, other pages); then a NEW ref over the same id */
static void run_r1(bool swapmode) {
    const char *tag = swapmode ? "R2 (=swap)" : "R1 (immediate)";
    if (swapmode) setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "swap", 1); else unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    lagfx_protocol_t *p = fresh();
    const uint32_t fl = swapmode ? 2u : (2u | 4u);
    surf_define(0, 7, BGRA, 64, 48, 288, 0x100, 100);
    put_mapped(10, 0, 7, 80, 0, 0);
    surf_poison(0, SENT);
    run_exec(p, 1, 10, 2, GREEN4, true, fl);
    swap8(p, 2, 7);
    check_bgra_tri(0, GREEN, 0, 0, 64, 48, tag);
    CHECK(info_is(p, 7, 64, 48) && image_is(p, 10, 64, 48), "%s: before the change display_info / image is not 64x48", tag);
    const uint64_t cr0 = CNT(p).mapped_created;

    /* the guest re-makes the surface of mapping id 7: the shell's table now describes 40x72 */
    g_s[0].used = false;
    surf_define(1, 7, BGRA, 40, 72, 232, 0x3c, 112);
    surf_poison(0, SENT); surf_poison(1, SENT);
    const uint64_t un0 = CNT(p).mapped_unsupported, wb0 = CNT(p).mapped_written_back, s1 = CNT(p).mapped_unsup_site[1], s2 = CNT(p).mapped_unsup_site[2];
    const uint64_t res0 = p->diag2.disp.surface_resolved, gc0 = p->diag2.disp.gpu_content, wbk0 = p->diag2.disp.written_back, gu0 = p->diag2.disp.gpu_unwritten;
    run_exec(p, 3, 10, 2, BLUE4, true, fl);   /* the SAME ref, the entry and the payload are byte-identical */
    swap8(p, 4, 7);
    printf("INFO %s: stale ref after the re-make: image 64x48=%d, unsupported +%llu (site1 +%llu site2 +%llu), mapped_written_back +%llu; swap: resolved +%llu gpu_content +%llu written_back +%llu gpu_unwritten +%llu; display_info(7) = %s; created +%llu\n",
           tag, (int)image_is(p, 10, 64, 48), (unsigned long long)(CNT(p).mapped_unsupported - un0), (unsigned long long)(CNT(p).mapped_unsup_site[1] - s1), (unsigned long long)(CNT(p).mapped_unsup_site[2] - s2),
           (unsigned long long)(CNT(p).mapped_written_back - wb0), (unsigned long long)(p->diag2.disp.surface_resolved - res0), (unsigned long long)(p->diag2.disp.gpu_content - gc0),
           (unsigned long long)(p->diag2.disp.written_back - wbk0), (unsigned long long)(p->diag2.disp.gpu_unwritten - gu0), info_is(p, 7, 64, 48) ? "64x48 (OLD)" : info_is(p, 7, 40, 72) ? "40x72 (new)" : "other", (unsigned long long)(CNT(p).mapped_created - cr0));
    /* CURRENT behaviour, pinned (not claimed correct): the cached object keeps the 64x48 image, the write-back is refused and counted, the new pages are not written */
    CHECK(CNT(p).mapped_created == cr0, "%s: a re-made surface under the SAME entry created a new image (behaviour changed: update docs/field-audit-display-resize-2026-12.md)", tag);
    CHECK(image_is(p, 10, 64, 48), "%s: the stale ref's image is no longer 64x48", tag);
    CHECK(CNT(p).mapped_unsupported > un0 && CNT(p).mapped_unsup_site[1] + CNT(p).mapped_unsup_site[2] > s1 + s2, "%s: the refused write-back was not counted (mapped_unsupported / site 1,2)", tag);
    CHECK(CNT(p).mapped_written_back == wb0, "%s: a write-back happened for the stale ref (+%llu)", tag, (unsigned long long)(CNT(p).mapped_written_back - wb0));
    CHECK(pages_all(1, SENT), "%s: the NEW surface's pages were written by the stale ref (geometry mismatch)", tag);
    CHECK(pages_all(0, SENT), "%s: the OLD surface's pages were written after the guest re-made the id (its descriptor is gone)", tag);

    /* recovery: the guest uses a NEW ref (new entry) over the same mapping id */
    put_mapped(12, 1, 7, 80, 0, 0);
    run_exec(p, 5, 12, 2, BLUE4, true, fl);
    swap8(p, 6, 7);
    CHECK(CNT(p).mapped_created == cr0 + 1, "%s: new ref over the re-made id created no image", tag);
    check_bgra_tri(1, BLUEc, 0, 0, 40, 72, tag);   /* exact pixels at the new pitch 232 / first 0x3c, padding intact */
    CHECK(info_is(p, 7, 40, 72) && image_is(p, 12, 40, 72), "%s: after the new ref display_info / image is not 40x72", tag);
    CHECK(pages_all(0, SENT), "%s: old pages touched by the recovery", tag);
    /* the stale ref keeps being used by the guest: it must never write into the new surface */
    { uint8_t *keep = malloc(all_pages_bytes(1)); snap_pages(1, keep);
      run_exec(p, 7, 10, 2, GREEN4, true, fl);
      swap8(p, 8, 7);
      CHECK(pages_same(1, keep), "%s: the stale ref's later exec changed the new surface's pages", tag);
      free(keep); }
    CHECK(!lagfx_a64_res_owed_or_parked(p), "%s: a debt (owed / parked copy) is left behind after the swaps", tag);
    printf("INFO %s: end counters: unsupported=%llu by_site[1]=%llu [2]=%llu remapped=%llu swap_dropped=%llu swap_failed=%llu\n", tag, (unsigned long long)CNT(p).mapped_unsupported,
           (unsigned long long)CNT(p).mapped_unsup_site[1], (unsigned long long)CNT(p).mapped_unsup_site[2], (unsigned long long)CNT(p).mapped_remapped, (unsigned long long)CNT(p).swap_dropped, (unsigned long long)CNT(p).swap_failed);
    if (!swapmode) {   /* R5: the refusal counters are in the shutdown statistics lines */
        char path[] = "/tmp/a3b-diag-XXXXXX"; int fd = mkstemp(path); assert(fd >= 0);
        fflush(stderr); int save = dup(2); dup2(fd, 2);
        lagfx_diag_final(p);
        fflush(stderr); dup2(save, 2); close(save);
        off_t n = lseek(fd, 0, SEEK_END); char *buf = calloc(1, (size_t)n + 1); lseek(fd, 0, SEEK_SET); ssize_t rr = read(fd, buf, (size_t)n); (void)rr; close(fd); unlink(path);
        char want[256];
        snprintf(want, sizeof want, "mapped_unsupported=%llu by_site[0=%llu 1=%llu 2=%llu", (unsigned long long)CNT(p).mapped_unsupported, (unsigned long long)CNT(p).mapped_unsup_site[0], (unsigned long long)CNT(p).mapped_unsup_site[1], (unsigned long long)CNT(p).mapped_unsup_site[2]);
        const char *u = strstr(buf, "g7-gpu-unsup:");
        CHECK(u && strstr(u, want), "R5: g7-gpu-unsup line lacks '%s'", want);
        snprintf(want, sizeof want, "mapped_unsupported=%llu", (unsigned long long)CNT(p).mapped_unsupported);
        const char *r = strstr(buf, "g7-gpu-run:");
        CHECK(r && strstr(r, want) && strstr(r, " swap_dropped=") && strstr(r, " mapped_remapped="), "R5: g7-gpu-run line lacks the write-back refusal counters");
        printf("INFO R5: g7-gpu-run has mapped_unsupported / swap_dropped / mapped_remapped, g7-gpu-unsup has by_site[0..11] (checked against the counters: '%s')\n", want);
        free(buf);
    }
}

/* R3: SUPPORTED re-creation: forget (0x25) the ref, same entry + payload over a re-made surface, four sizes */
static void run_r3(void) {
    unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    lagfx_protocol_t *p = fresh();
    static const struct { uint32_t w, h; uint64_t row; uint32_t first; } G[4] = { { 64, 48, 288, 0x100 }, { 40, 72, 232, 0x3c }, { 101, 37, 456, 0x2a44 }, { 64, 48, 320, 0x24 } };
    uint8_t *prev[4] = { 0 };
    lagfx_render_cache_stats_t st0; memset(&st0, 0, sizeof st0); lagfx_vk_render_cache_stats(g_dev->vk, &st0);
    put_mapped(10, 0, 7, 80, 0, 0);   /* ONE payload for the whole test: byte-identical entry and payload in every cycle */
    for (int c = 0; c < 4; c++) {
        if (c) g_s[c - 1].used = false;
        surf_define(c, 7, BGRA, G[c].w, G[c].h, G[c].row, G[c].first, 100 + 12 * c);
        surf_poison(c, SENT);
        if (c) forget25(p, 10u + c, 1, 10);
        const uint64_t cr0 = CNT(p).mapped_created, un0 = CNT(p).mapped_unsupported;
        const bool blue = c & 1; viewport_set(0, 0, 0, 0, 0, 0, 0);
        run_exec(p, 20u + c, 10, 2, blue ? BLUE4 : GREEN4, true, 2 | 4);
        swap8(p, 30u + c, 7);
        char what[64]; snprintf(what, sizeof what, "R3 cycle %d (%ux%u row %llu first 0x%x)", c, G[c].w, G[c].h, (unsigned long long)G[c].row, G[c].first);
        CHECK(CNT(p).mapped_created == cr0 + 1 && CNT(p).mapped_unsupported == un0, "%s: created +%llu unsupported +%llu (want +1 / +0)", what, (unsigned long long)(CNT(p).mapped_created - cr0), (unsigned long long)(CNT(p).mapped_unsupported - un0));
        check_bgra_tri(c, blue ? BLUEc : GREEN, 0, 0, G[c].w, G[c].h, what);
        CHECK(info_is(p, 7, G[c].w, G[c].h) && image_is(p, 10, G[c].w, G[c].h), "%s: display_info / image size wrong", what);
        for (int o = 0; o < c; o++) CHECK(pages_same(o, prev[o]), "%s: the pages of the earlier surface %d (%ux%u) were written", what, o, G[o].w, G[o].h);
        prev[c] = malloc(all_pages_bytes(c)); snap_pages(c, prev[c]);
        lagfx_render_cache_stats_t st; memset(&st, 0, sizeof st); lagfx_vk_render_cache_stats(g_dev->vk, &st);
        printf("INFO R3 cycle %d: framebuffer cache created %llu destroyed %llu hits %llu live %u (all 0 on the dynamic backend)\n", c, (unsigned long long)(st.fb_created - st0.fb_created), (unsigned long long)(st.fb_destroyed - st0.fb_destroyed), (unsigned long long)(st.fb_hits - st0.fb_hits), st.fb_live);
    }
    { lagfx_render_cache_stats_t st; memset(&st, 0, sizeof st); lagfx_vk_render_cache_stats(g_dev->vk, &st);
      if (st.fb_created > st0.fb_created) {   /* legacy backend: each cycle's new image has new view handles -> a new framebuffer; the forgotten object's framebuffer was destroyed */
          CHECK(st.fb_created - st0.fb_created >= 4 && st.fb_destroyed - st0.fb_destroyed >= 3, "R3: legacy framebuffer cache: created %llu destroyed %llu over 4 re-creations", (unsigned long long)(st.fb_created - st0.fb_created), (unsigned long long)(st.fb_destroyed - st0.fb_destroyed));
          CHECK(st.fb_live - st0.fb_live == 1, "R3: legacy framebuffer cache keeps %d live entries for ONE live object (stale entries)", (int)(st.fb_live - st0.fb_live)); } }
    for (int c = 0; c < 4; c++) free(prev[c]);

    /* RGhA: 77x45 -> 50x30 (pitch 400, first 0x20), exact binary16 words */
    unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    surf_define(4, 9, RGHA, 77, 45, 656, 0x1004, 160);
    put_mapped(14, 4, 9, 115, 0, 0);
    surf_poison(4, SENT);
    run_exec(p, 40, 14, 2, HCLR, true, 2 | 4);
    { const uint16_t clr[4] = { 0x3400, 0x3800, 0x3a00, 0x3c00 }; check_rgha_tri(4, clr, "R3 RGhA 77x45"); }
    g_s[4].used = false;
    surf_define(5, 9, RGHA, 50, 30, 400, 0x20, 172);
    surf_poison(5, SENT);
    forget25(p, 41, 1, 14);
    run_exec(p, 42, 14, 2, HCLR, true, 2 | 4);
    { const uint16_t clr[4] = { 0x3400, 0x3800, 0x3a00, 0x3c00 }; check_rgha_tri(5, clr, "R3 RGhA 50x30"); }
    CHECK(info_is(p, 9, 50, 30) && image_is(p, 14, 50, 30), "R3 RGhA: display_info / image not 50x30");
    printf("R3 done\n");
}

/* R4: the payload rewritten IN PLACE with another mapping id under an unchanged entry */
static void run_r4(void) {
    unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    lagfx_protocol_t *p = fresh();
    surf_define(0, 7, BGRA, 64, 48, 288, 0x100, 100);
    surf_define(1, 8, BGRA, 40, 72, 232, 0x3c, 112);
    put_mapped(10, 0, 7, 80, 0, 0);
    surf_poison(0, SENT); surf_poison(1, SENT);
    run_exec(p, 1, 10, 2, GREEN4, true, 2 | 4);
    check_bgra_tri(0, GREEN, 0, 0, 64, 48, "R4 before");
    put_mapped(10, 0, 8, 80, 0, 0);   /* same slot, same entry bytes, mapping id 8 now */
    surf_poison(0, SENT);
    run_exec(p, 2, 10, 2, BLUE4, true, 2 | 4);
    lagfx_a64_obj_t *o = lagfx_a64_res_lookup(p, 1, 10);
    printf("INFO R4: after an in-place payload rewrite (mapping 7 -> 8, entry unchanged): object mapping=%u, surface 8 first px %08x (SENT = untouched), surface 7 first px %08x\n", o ? o->mapping : 0, *(uint32_t *)surf_px(1, 0, 0, 4), *(uint32_t *)surf_px(0, 0, 0, 4));
    /* CURRENT behaviour, pinned: the object keeps mapping 7 (the payload is not re-read for type 11), the frame goes to surface 7 */
    CHECK(o && o->mapping == 7, "R4: the object's mapping changed (behaviour changed: update docs/field-audit-display-resize-2026-12.md)");
    CHECK(pages_all(1, SENT), "R4: surface 8 was written");
    check_bgra_tri(0, BLUEc, 0, 0, 64, 48, "R4 after (current behaviour: still surface 7)");
    printf("R4 done\n");
}


/* ---- stderr capture for the diagnostics checks ---- */
static char g_cap_path[64]; static int g_cap_fd = -1, g_cap_save = -1;
static void cap_begin(void) { snprintf(g_cap_path, sizeof g_cap_path, "/tmp/a3b-cap-XXXXXX"); g_cap_fd = mkstemp(g_cap_path); assert(g_cap_fd >= 0); fflush(stderr); g_cap_save = dup(2); dup2(g_cap_fd, 2); }
static char *cap_end(void) {
    fflush(stderr); dup2(g_cap_save, 2); close(g_cap_save);
    off_t n = lseek(g_cap_fd, 0, SEEK_END); char *b = calloc(1, (size_t)n + 1); lseek(g_cap_fd, 0, SEEK_SET); ssize_t r = read(g_cap_fd, b, (size_t)n); (void)r; close(g_cap_fd); unlink(g_cap_path);
    return b;
}
static unsigned count_sub(const char *hay, const char *needle) { unsigned n = 0; for (const char *q = hay; (q = strstr(q, needle)); q += strlen(needle)) n++; return n; }

/* R6: g7-mapdesc and g7-op8-word */
static void run_r6(void) {
    unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    lagfx_protocol_t *p = fresh();
    lagfx_dd_test_reset_op8_words();
    surf_define(0, 20, BGRA, 64, 48, 288, 0x100, 100);
    surf_define(1, 21, RGHA, 77, 45, 656, 0x1004, 112);
    put_mapped(10, 0, 20, 80, 1920, 1080); { uint32_t usage = 0x5; va_write(VA_PAY + 0x400 + 0 * 0x80 + 20 + 3, &usage, 4); }   /* v2 usage u32 at description +3: ShaderRead | RenderTarget */
    put_mapped(11, 1, 20, 80, 1920, 1080); { uint32_t usage = 0x5; va_write(VA_PAY + 0x400 + 1 * 0x80 + 20 + 3, &usage, 4); }   /* the same combination under another ref: no second line */
    put_mapped(12, 2, 21, 115, 77, 45);
    surf_poison(0, SENT); surf_poison(1, SENT);
    cap_begin();
    run_exec(p, 1, 10, 2, GREEN4, false, 2 | 4);
    run_exec(p, 2, 11, 2, GREEN4, false, 2 | 4);
    run_exec(p, 3, 12, 2, HCLR, false, 2 | 4);
    /* op 0x08: swap 1 = ten distinct words; swap 2 identical (no line); swap 3 changes word 0 and word 9 (two lines) */
    { uint32_t w[10] = { 1, 2, 20, 0, 0x118000, 0, 0x4000, 0, 257, 0x48400000 }; submit(p, 8, 10, w, 10); submit(p, 8, 11, w, 10); w[0] = 3; w[9] = 0x48400001; submit(p, 8, 12, w, 10); }
    char *o = cap_end();
    CHECK(count_sub(o, "g7-mapdesc: task") == 2, "R6: %u g7-mapdesc lines (want 2: one per distinct combination, the second ref of the same combination is silent)", count_sub(o, "g7-mapdesc: task"));
    CHECK(strstr(o, "mapping 20 payload_size 76 tag 0x39 (v2) type 2 mtl_format 80 usage 0x5 [ShaderRead RenderTarget ] description 1920x1080x0") && strstr(o, "| surface 64x48 fourcc 0x42475241 plane 0 (record plane index 0) row 288 first 256 | description is larger than the surface"), "R6: the 1920x1080 description over a 64x48 surface is not described by the g7-mapdesc line");
    CHECK(strstr(o, "mapping 21 payload_size 76 tag 0x39 (v2) type 2 mtl_format 115 usage 0x0 [] description 77x45x0") && strstr(o, "| surface 77x45 fourcc 0x52476841 plane 0 (record plane index 0) row 656 first 4100 | description equals the surface"), "R6: the RGhA 77x45 line is wrong");
    CHECK(count_sub(o, "g7-op8-word: word ") == 10, "R6: %u g7-op8-word lines (want 10: 8 positions for swap 1, words 0 and 9 for swap 3)", count_sub(o, "g7-op8-word: word "));
    CHECK(strstr(o, "g7-op8-word: word 0 = 0x00000001 (distinct value #1") && strstr(o, "g7-op8-word: word 0 = 0x00000003 (distinct value #2") && strstr(o, "g7-op8-word: word 1 = 0x00000002") && strstr(o, "g7-op8-word: word 4 = 0x00118000") &&
          strstr(o, "g7-op8-word: word 5 = 0x00000000") && strstr(o, "g7-op8-word: word 6 = 0x00004000") && strstr(o, "g7-op8-word: word 7 = 0x00000000") && strstr(o, "g7-op8-word: word 8 = 0x00000101") &&
          strstr(o, "g7-op8-word: word 9 = 0x48400000") && strstr(o, "g7-op8-word: word 9 = 0x48400001") && !strstr(o, "g7-op8-word: word 2 ") && !strstr(o, "g7-op8-word: word 3 "), "R6: the op-8 word lines do not carry the expected raw values");
    free(o);
    /* the budget: 12 swaps, every word of every swap distinct -> 8 values per word are tracked (64 candidates), 32 lines are printed, then exactly one budget line */
    lagfx_dd_test_reset_op8_words();
    cap_begin();
    for (uint32_t i = 0; i < 12; i++) { uint32_t w[10] = { 100 + i, 200 + i, 20, 0, 300 + i, 400 + i, 500 + i, 600 + i, 700 + i, 800 + i }; submit(p, 8, 20 + i, w, 10); }
    o = cap_end();
    CHECK(count_sub(o, "g7-op8-word: word ") == 32 && count_sub(o, "g7-op8-word: line budget (32) used") == 1, "R6: budget: %u word lines, %u budget lines (want 32 / 1)", count_sub(o, "g7-op8-word: word "), count_sub(o, "g7-op8-word: line budget (32) used"));
    free(o);
    printf("R6 done\n");
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    setenv("VK_LAYER_ENABLES", "VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT", 0);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    run_r1(false); printf("R1 done\n");
    run_r1(true); printf("R2 done\n");
    run_r3();
    run_r4();
    run_r6();
    printf("INFO: validation messenger %s, messages %llu\n", g_dev->vk->debug_messenger ? "ACTIVE" : "inactive", (unsigned long long)lagfx_vk_validation_msg_count);
    CHECK(lagfx_vk_validation_msg_count == 0, "validation layer reported %llu message(s)", (unsigned long long)lagfx_vk_validation_msg_count);
    printf("%s (%d failed checks)\n", g_fail ? "FAIL" : "PASS: display surface re-creation at another size", g_fail);
    return g_fail ? 1 : 0;
}
