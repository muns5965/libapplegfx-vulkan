/* ARM64 render replay capture (LAGFX_ARM64_DUMP_DATA=1) on lavapipe: harness copied from arm64-exec-run-unit.c.
 * ARM64 0x43/0x45 execution of Render segments (LAGFX_ARM64_EXEC=1): (task, ref) object table lifetime, and real Vulkan recording
 * (lavapipe in CI / this container; NOT verified on a hardware GPU) read back pixel by pixel. SKIPs the Vulkan part when no ICD is present.
 * SPDX-License-Identifier: MIT */
#include "dispatchers/channel_compute_dispatcher.h"
#include "dispatchers/ring_common.h"
#include "protocol/state.h"
#include "protocol/arm64_exec_decode.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/arm64_objects.h"
#include "protocol/arm64_capture.h"
#include "protocol/arm64_dump.h"
#include "protocol/arm64_capture_rec.h"
#include "protocol/arm64_hold.h"
#include "protocol/gap_diag.h"
#include "device.h"
#include "libapplegfx-vulkan.h"
#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/instance.h"
#include <vulkan/vulkan.h>
#include "arm64-exec-run-shaders.h"
#include "arm64-exec-blend-shader.h"
#include "arm64-exec-fetch-shader.h"
#include "arm64-exec-ds-shaders.h"
#endif
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef MEM_SIZE
#define MEM_SIZE   (2u << 20)
#endif
#define SHARED_PFN 1u
#define TABLE_PFN  2u
#define RING_PFN0  4u
#define ROOT_PFN   16u
#define TOP_PFN    17u
#define LEAF_PFN   18u
#define DATA_PFN0  32u
#ifndef NVPN
#define NVPN       24u
#endif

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

static lagfx_device_t *g_dev;   /* real device: Vulkan state when an ICD exists */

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
    assert(len <= sizeof cmd);
    memcpy(cmd, &op, 2); memcpy(cmd + 2, &arg8, 2); memcpy(cmd + 4, &len, 4);
    uint32_t stamp = g_wp + 1u; memcpy(cmd + 8, &stamp, 4);
    if (nwords) memcpy(cmd + 12, words, nwords * 4u);
    assert(g_wp % 0x10000u + len <= 0x10000u);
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

/* ---- guest layout ---- */
#define VA_OBJ    0x0100u            /* object list: ref * 12 (objects_addr must be non-zero) */
#define VA_PAY    0x4000u            /* payloads of the entries */
#define VA_CMD    0x8000u            /* command buffer */
#define VPN_VB    10u                /* vertex data page */
#define VPN_IB    11u
#define VPN_TEX   12u                /* guest pages behind the render-target texture */                /* index data page */
#define REF_TEX 1u
#define REF_VB  2u
#define REF_PIPE 3u
#define REF_PIPE2 7u
#define REF_IB  4u
#define REF_TEX2 5u
#define VPN_TEX2 13u
#define RT_W 16u
#define RT_H 16u

static void entry(uint32_t ref, uint32_t type, uint32_t size, uint64_t addr) {
    uint32_t e[3] = { type | size << 8, (uint32_t)addr, (uint32_t)(addr >> 32) };
    va_write(VA_OBJ + ref * 12u, e, 12);
}
static void put_buffer_object(uint32_t ref, uint32_t pay_off, uint64_t len, uint32_t vpage) {
    uint8_t h[16] = {0};
    memcpy(h, &len, 8); memcpy(h + 8, &vpage, 4);
    va_write(VA_PAY + pay_off, h, 16);
    entry(ref, LAGFX_A64_OBJ_BUFFER, 16, VA_PAY + pay_off);
}
static void build_objects(void) {
    /* texture (mirror layout): {u64 length, u32 vpage}, layout (mips = 1, mip table: off, row, w, h, d), {tag, size, ref}, v1 description (2D, BGRA8 = 80, w x h, 1 sample) */
    uint8_t t[220]; memset(t, 0, sizeof t);
    uint64_t tlen = RT_W * RT_H * 4u; uint32_t tvp = VPN_TEX;
    memcpy(t, &tlen, 8); memcpy(t + 8, &tvp, 4);
    t[12] = 1;                                   /* mips */
    { uint8_t *mp = t + 12 + 0x18; uint64_t row = RT_W * 4u; uint32_t mw = RT_W, mh = RT_H, md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec = 12 + 0x18 + 36, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 2; d[2] = 80;
    uint32_t w = RT_W, h = RT_H, one = 1;
    memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &one, 4);
    d[16] = 1; d[18] = 1;
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY, t, tsize);
    entry(REF_TEX, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY);
    /* vertex buffer: 4 vertices (float2). 0..2 a big triangle, 3 spare. */
    const float v[8] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f, 0.0f, 0.0f };
    va_write((uint64_t)VPN_VB << 14, v, sizeof v);
    put_buffer_object(REF_VB, 0x200, 0x4000, VPN_VB);
    const uint16_t idx[6] = { 0, 1, 2, 0, 1, 2 };
    va_write((uint64_t)VPN_IB << 14, idx, sizeof idx);
    put_buffer_object(REF_IB, 0x220, 0x4000, VPN_IB);
    uint8_t pl[16] = {0}; uint32_t ptag = 0xe; memcpy(pl, &ptag, 4);
    va_write(VA_PAY + 0x300, pl, 16);
    entry(REF_PIPE, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300);
    entry(REF_PIPE2, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300);   /* a second pipeline ref (same payload; the resolver tells them apart by ref) */
    {   /* a second render target: RGBA16Float (pixel format 115), 8 bytes per pixel */
        uint8_t t2[220]; memset(t2, 0, sizeof t2);
        uint64_t len2 = RT_W * RT_H * 8u; uint32_t vp2 = VPN_TEX2;
        memcpy(t2, &len2, 8); memcpy(t2 + 8, &vp2, 4);
        t2[12] = 1;
        { uint8_t *mp = t2 + 12 + 0x18; uint64_t row = RT_W * 8u; uint32_t mw = RT_W, mh = RT_H, md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
        uint32_t rec2 = 12 + 0x18 + 36, tag2 = 0x14;
        memcpy(t2 + rec2, &tag2, 4);
        uint8_t *d2 = t2 + rec2 + 12;
        d2[0] = 2; d2[2] = 115;
        uint32_t w2 = RT_W, h2 = RT_H, one2 = 1;
        memcpy(d2 + 4, &w2, 4); memcpy(d2 + 8, &h2, 4); memcpy(d2 + 12, &one2, 4);
        d2[16] = 1; d2[18] = 1;
        uint32_t ts2 = rec2 + 12 + 28;
        va_write(VA_PAY + 0x400, t2, ts2);
        entry(REF_TEX2, LAGFX_A64_OBJ_TEXTURE, ts2, VA_PAY + 0x400);
    }
}

/* ---- command buffer builder ---- */
static uint8_t g_cb[4096];
static uint32_t g_cbn;
static void cb_reset(void) { g_cbn = 8; memset(g_cb, 0, sizeof g_cb); }
static void cb_cmd(uint32_t tag, const void *payload, uint32_t n) {
    uint32_t sz = 8 + n;
    memcpy(g_cb + g_cbn, &tag, 4); memcpy(g_cb + g_cbn + 4, &sz, 4);
    if (n) memcpy(g_cb + g_cbn + 8, payload, n);
    g_cbn += sz;
}
static void cb_pass(uint32_t ref, uint16_t load, const double clear[4]) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    uint8_t *c = r + 0x4c;
    memcpy(c, &ref, 4);
    memcpy(c + 20, &load, 2);
    uint16_t store = 1; memcpy(c + 22, &store, 2);
    memcpy(c + 0x1c, clear, 32);
    cb_cmd(26, r, sizeof r);
}
/* a pass whose colour attachments are given per slot (0 = unused): texture ref, load action (2 clear), clear colour */
static void cb_pass_n(const uint32_t ref[2], const uint16_t load[2], const double clear[2][4]) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    for (int k = 0; k < 2; k++) {
        if (!ref[k]) continue;
        uint8_t *c = r + 0x4c + 0x3c * k;
        memcpy(c, &ref[k], 4);
        memcpy(c + 20, &load[k], 2);
        uint16_t store = 1; memcpy(c + 22, &store, 2);
        memcpy(c + 0x1c, clear[k], 32);
    }
    cb_cmd(26, r, sizeof r);
}
static void cb_viewport(double w, double h) { double v[6] = { 0, 0, w, h, 0, 1 }; cb_cmd(130, v, sizeof v); }
static void cb_scissor(uint64_t sx, uint64_t sy, uint64_t sw, uint64_t sh) { uint64_t v[4] = { sx, sy, sw, sh }; cb_cmd(117, v, sizeof v); }
static void cb_pipeline(uint32_t ref) { cb_cmd(116, &ref, 4); }
static void cb_vbuf(uint32_t ref, uint64_t off) { uint8_t r[20]; uint32_t idx = 0, cnt = 1; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &ref, 4); memcpy(r + 12, &off, 8); cb_cmd(125, r, 20); }
static void cb_draw(uint32_t start, uint32_t count) { uint8_t r[8]; uint32_t prim = 3; uint16_t s = (uint16_t)start, c = (uint16_t)count; memcpy(r, &prim, 4); memcpy(r + 4, &s, 2); memcpy(r + 6, &c, 2); cb_cmd(1, r, 8); }
static void cb_draw_indexed(uint32_t ref, uint32_t count) { uint8_t r[12] = {0}; uint16_t prim = 3, it = 0, c = (uint16_t)count; memcpy(r, &prim, 2); memcpy(r + 2, &it, 2); memcpy(r + 4, &ref, 4); memcpy(r + 8, &c, 2); cb_cmd(7, r, 12); }
static uint32_t cb_finish(void) {
    uint32_t seglen = g_cbn, info = 0;      /* seglen = the whole buffer incl. the 8-byte header, as the real guest writes it; type 0 render */
    memcpy(g_cb, &seglen, 4); memcpy(g_cb + 4, &info, 4);
    va_write(VA_CMD, g_cb, g_cbn);
    return g_cbn;
}
static bool g_res_tex2;   /* also list the second render target in the exec's resource list */
static void exec(lagfx_protocol_t *p, uint32_t task, uint32_t len, bool with_res) {
    uint32_t w[3 + 10 + 4], n = 0;
    w[n++] = task; w[n++] = with_res ? (g_res_tex2 ? 5 : 4) : 0; w[n++] = 1;
    if (with_res) { w[n++] = REF_TEX; w[n++] = 2; w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = REF_IB; w[n++] = 1; if (g_res_tex2) { w[n++] = REF_TEX2; w[n++] = 2; } }
    uint64_t off = VA_CMD, l = len;
    memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}

/* ---- (A) object table lifetime, no Vulkan ---- */
static int g_created, g_destroyed;
static void *fk_create(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3]) {
    (void)c; (void)p; (void)t; (void)e;
    g_created++;
    if (ref == 99) return NULL;                      /* a failing create */
    int *o = malloc(sizeof *o); *o = (int)ref; return o;
}
static void fk_destroy(void *c, void *o) { (void)c; g_destroyed++; free(o); }

static void test_objects(void) {
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t1 = def_task(p, 1), *t2 = def_task(p, 2);
    entry(1, 1, 16, 0x5000); entry(2, 1, 16, 0x5100); entry(3, 0, 0, 0); entry(99, 7, 16, 0x5200);
    lagfx_a64_obj_ops_t ops = { NULL, fk_create, fk_destroy };
    lagfx_a64_objects_t *t = lagfx_a64_objects_new(&ops);
    assert(t);
    g_created = g_destroyed = 0;
    uint32_t e[3];
    void *a = lagfx_a64_objects_get(t, p, t1, 1, e);
    assert(a && *(int *)a == 1 && (e[0] & 0xff) == 1 && g_created == 1);
    assert(lagfx_a64_objects_get(t, p, t1, 1, NULL) == a && g_created == 1);            /* hit: not created twice */
    assert(lagfx_a64_objects_get(t, p, t2, 1, NULL) != a && g_created == 2);            /* same ref, other task: its own object */
    assert(!lagfx_a64_objects_get(t, p, t1, 0, NULL));                                  /* ref 0 */
    assert(!lagfx_a64_objects_get(t, p, t1, 3, NULL) && g_created == 2);                /* empty slot: nothing built */
    assert(!lagfx_a64_objects_get(t, p, t1, 99, NULL) && g_created == 3);
    assert(!lagfx_a64_objects_get(t, p, t1, 99, NULL) && g_created == 3);               /* failure is remembered, not retried */
    entry(1, 1, 16, 0x6000);                                                            /* the guest rewrites the slot */
    void *a2 = lagfx_a64_objects_get(t, p, t1, 1, NULL);
    assert(a2 && g_created == 4 && g_destroyed == 1);                                   /* old destroyed, new created */
    entry(3, 1, 16, 0x5300);                                                            /* an empty slot gets filled later */
    assert(lagfx_a64_objects_get(t, p, t1, 3, NULL) && g_created == 5);
    lagfx_a64_obj_stats_t st;
    lagfx_a64_objects_stats(t, &st);
    assert(st.live == 4 && st.created == 4 && st.destroyed == 1 && st.failed == 1);      /* the failed create is not counted as created */
    assert(lagfx_a64_objects_drop_task(t, 1) == 3);                                     /* refs 1, 3 and the remembered failure 99 */
    lagfx_a64_objects_stats(t, &st);
    assert(st.live == 1);
    assert(lagfx_a64_objects_drop_task(t, 1) == 0);
    lagfx_a64_objects_free(t);
    assert(g_created - 1 == g_destroyed);                                               /* every created object (the NULL one aside) destroyed: no leaks */
    free(p);
    puts("PASS: object table lifetime");
}

#ifdef LAGFX_HAVE_VULKAN
/* ---- pipeline resolver: the two trivial SPIR-V shaders + the empty layout ---- */
static VkShaderModule g_vs, g_fs, g_fs_half, g_fs_mrt, g_vs3, g_fs_green;
static struct { int on; } g_ds;   /* depth / stencil / raster tests: float3 positions, REF_PIPE draws red, REF_PIPE2 green */
static struct { int set, enable, mrt; uint32_t sf, df, op, saf, daf, aop, mask, mask1; int s1add, nomasks, fetch, fail; } g_blend;
static VkShaderModule g_fs_fetch2, g_fetch2_unused; static VkDescriptorSetLayout g_fetch2_dsl; static VkPipelineLayout g_fetch2_pl;
static VkShaderModule g_fs_fetch; static VkDescriptorSetLayout g_fetch_dsl; static VkPipelineLayout g_fetch_pl;   /* desc.blend_* the resolver hands out (set == 0: the fixed state) */
static int g_released;
static void rel(void *u) { (void)u; g_released++; }
static bool resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)e;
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
    out->desc.vtx_in_class[0] = 1, lagfx_pdesc_set_vtxmask(&out->desc, 0x123456789abcdefull), out->desc.vtx_fmt_valid = 1;   /* round-tripped through the capture file */
    out->vertex_buffer_index = 0;
    if (g_blend.set) {
        if (!g_fs_half) { VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_fs_half_spv, .pCode = k_fs_half_spv }; assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_fs_half) == VK_SUCCESS); }
        out->desc.fragment_shader = g_fs_half;   /* premultiplied (0.5, 0, 0, 0.5) */
        out->desc.blend_set = 1, out->desc.blend_enable = (uint8_t)g_blend.enable;
        out->desc.blend_src_rgb = g_blend.sf, out->desc.blend_dst_rgb = g_blend.df, out->desc.blend_op_rgb = g_blend.op;
        out->desc.blend_src_a = g_blend.saf, out->desc.blend_dst_a = g_blend.daf, out->desc.blend_op_a = g_blend.aop;
        out->desc.color_write_mask = g_blend.mask;
        out->desc.color_write_masks[0] = g_blend.mask, out->desc.color_write_masks[1] = g_blend.mask1, out->desc.color_write_masks[2] = out->desc.color_write_masks[3] = 0xfu;
        out->desc.masks_valid = 1;
        if (g_blend.s1add) { out->desc.slot_blend[1].set = 1, out->desc.slot_blend[1].enable = 1; out->desc.slot_blend[1].src_rgb = out->desc.slot_blend[1].dst_rgb = out->desc.slot_blend[1].src_a = out->desc.slot_blend[1].dst_a = VK_BLEND_FACTOR_ONE; }
        if (g_blend.nomasks) { out->desc.masks_valid = 0; for (int i = 0; i < 4; i++) out->desc.color_write_masks[i] = 0; }
        if (g_blend.mrt) {
            if (!g_fs_mrt) { VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_fs_mrt_spv, .pCode = k_fs_mrt_spv }; assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_fs_mrt) == VK_SUCCESS); }
            out->desc.fragment_shader = g_fs_mrt;
        }
    }
    if (g_blend.fetch == 1) {   /* framebuffer fetch: FS reads input attachment 0 (binding 24) = colour attachment 0 */
        if (!g_fs_fetch) {
            VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_fs_fetch_spv, .pCode = k_fs_fetch_spv };
            assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_fs_fetch) == VK_SUCCESS);
            VkDescriptorSetLayoutBinding lb = { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT };
            VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb };
            assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_fetch_dsl) == VK_SUCCESS);
            VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_fetch_dsl };
            assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_fetch_pl) == VK_SUCCESS);
        }
        out->desc.fragment_shader = g_fs_fetch, out->desc.layout = g_fetch_pl, out->dsl = g_fetch_dsl;
        out->n_bind = 1, out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_INPUT, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
    }
    if (g_blend.fetch == 2) {   /* two input attachments (bindings 24, 25) and two outputs */
        if (!g_fs_fetch2) {
            VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_fs_fetch2_spv, .pCode = k_fs_fetch2_spv };
            assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_fs_fetch2) == VK_SUCCESS);
            VkDescriptorSetLayoutBinding lb[2] = { { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT },
                                                   { .binding = 25, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
            VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = lb };
            assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_fetch2_dsl) == VK_SUCCESS);
            VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_fetch2_dsl };
            assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_fetch2_pl) == VK_SUCCESS);
        }
        out->desc.fragment_shader = g_fs_fetch2, out->desc.layout = g_fetch2_pl, out->dsl = g_fetch2_dsl;
        out->n_bind = 2;
        for (int i = 0; i < 2; i++) out->bind[i].binding = (uint8_t)(24 + i), out->bind[i].kind = LAGFX_A64_BIND_INPUT, out->bind[i].stage = 1, out->bind[i].metal_index = (int16_t)i;
        out->desc.blend_set = 1, out->desc.blend_enable = 0, out->desc.blend_src_rgb = out->desc.blend_src_a = VK_BLEND_FACTOR_ONE, out->desc.blend_dst_rgb = out->desc.blend_dst_a = VK_BLEND_FACTOR_ZERO;
        out->desc.color_write_mask = 0xf, out->desc.masks_valid = 1;
        for (int i = 0; i < 4; i++) out->desc.color_write_masks[i] = 0xf;
    }
    if (g_blend.fail) out->desc.fragment_shader = VK_NULL_HANDLE;   /* pipeline build refuses a missing stage */
    if (g_ds.on) {
        if (!g_vs3) {
            VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs3_spv, .pCode = k_vs3_spv };
            assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_vs3) == VK_SUCCESS);
            ci.codeSize = sizeof k_fs_green_spv, ci.pCode = k_fs_green_spv;
            assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_fs_green) == VK_SUCCESS);
        }
        out->desc.vertex_shader = g_vs3, out->desc.fragment_shader = ref == REF_PIPE2 ? g_fs_green : g_fs;
        out->desc.vtx_in_comp[0] = 3, out->desc.vtx_stride = 12;
    }
    out->desc.vertex_spv = k_vs_spv, out->desc.vertex_spv_bytes = sizeof k_vs_spv, out->desc.fragment_spv = k_fs_spv, out->desc.fragment_spv_bytes = sizeof k_fs_spv;
    out->blob_hash = 0x1234u;
    out->release = rel;
    return true;
}

static uint32_t px(const uint8_t *img, uint32_t x, uint32_t y) { uint32_t v; memcpy(&v, img + (y * RT_W + x) * 4, 4); return v; }
#define RED   0xffff0000u   /* B8G8R8A8 little-endian word: A R G B */
#define GREEN 0xff00ff00u

/* ---- capture tests ---- */
static char g_dir[256];
static void fresh_dir(void) {
    snprintf(g_dir, sizeof g_dir, "/tmp/lagfx-cap-%d-XXXXXX", (int)getpid());
    assert(mkdtemp(g_dir));
    setenv("LAGFX_ARM64_DUMP_DIR", g_dir, 1);
    lagfx_a64_dump_reset();
    lagfx_a64_capture_reset();
}
static void cap_env(const char *draws, const char *fail, const char *total) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP", "1", 1); setenv("LAGFX_ARM64_DUMP_DATA", "1", 1); setenv("LAGFX_ARM64_DUMP_DATA_PNG", "1", 1);
    if (draws) setenv("LAGFX_ARM64_DUMP_DATA_DRAWS", draws, 1); else unsetenv("LAGFX_ARM64_DUMP_DATA_DRAWS");
    if (fail) setenv("LAGFX_ARM64_DUMP_DATA_FAIL", fail, 1); else unsetenv("LAGFX_ARM64_DUMP_DATA_FAIL");
    if (total) setenv("LAGFX_ARM64_DUMP_DATA_MAX_TOTAL", total, 1); else unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_TOTAL");
}
static void cap_env_off(void) {
    unsetenv("LAGFX_ARM64_DUMP_DATA"); unsetenv("LAGFX_ARM64_DUMP"); unsetenv("LAGFX_ARM64_DUMP_DIR"); unsetenv("LAGFX_ARM64_DUMP_DATA_DRAWS"); unsetenv("LAGFX_ARM64_DUMP_DATA_FAIL");
    unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_TOTAL"); unsetenv("LAGFX_ARM64_DUMP_DATA_PNG"); unsetenv("LAGFX_ARM64_EXEC");
    lagfx_a64_dump_reset(); lagfx_a64_capture_reset();
}
static const double G4[4] = { 0, 1, 0, 1 };

/* two execs: (1) clear green + draw, (2) Load + indexed draw */
static lagfx_protocol_t *two_execs(void) {
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    cb_reset(); cb_pass(REF_TEX, 1, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw_indexed(REF_IB, 3);
    exec(p, 1, cb_finish(), true);
    return p;
}

/* LAGFX_ARM64_DUMP_DATA_SWAPS selects by swaps completed (display op 8 seen). In the default immediate write-back mode run.swap_events stays 0, so the selector used to refuse every pass once the range started above 0. */
static void test_capture_swap_selector(void) {
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_SWAPS", "2-2", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    for (uint64_t swaps = 0; swaps <= 3; swaps++) {
        p->diag2.disp.op_swap = swaps;   /* the dispatcher's count of op 8 commands */
        cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
        exec(p, 1, cb_finish(), true);
    }
    assert(p->diag2.exec.run.swap_events == 0);   /* the old selector input did not move in this mode */
    assert(p->diag2.exec.pipe.cap_passes == 1);   /* only the pass seen while 2 swaps were completed */
    unsetenv("LAGFX_ARM64_DUMP_DATA_SWAPS"); cap_env_off();
}

/* LAGFX_ARM64_DUMP_DATA_ON_GAP=1: nothing is captured until a gap after op 0x44 with op 0x38 shortly before opens the window; the passes of the window use their own budget (named passes), the window
 * closes after its swaps. Without the variable the same sequence captures exactly as before (the default 256-draw window). */
static void gap_cmd(uint64_t t_ms, int src, uint32_t ch, uint32_t op) {
    uint8_t raw[12] = { 0 }; raw[0] = (uint8_t)op, raw[1] = (uint8_t)(op >> 8); raw[4] = 12;
    static uint64_t seq; lagfx_gap_note_cmd(t_ms * 1000000ull, 0, src, ch, ++seq, 1, raw, 12);
}
static void run_pass(lagfx_protocol_t *p) {
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
}
static void test_capture_on_gap(void) {
    for (int mode = 0; mode < 2; mode++) {   /* 0: ON_GAP unset (old behaviour), 1: ON_GAP=1 */
        fresh_dir(); cap_env(NULL, NULL, NULL);
        if (mode) setenv("LAGFX_ARM64_DUMP_DATA_ON_GAP", "1", 1); else unsetenv("LAGFX_ARM64_DUMP_DATA_ON_GAP");
        setenv("LAGFX_GAPDIAG_GAP_MS", "100", 1); lagfx_gap_reset();
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
        run_pass(p); run_pass(p); run_pass(p);                                   /* before any gap */
        const uint64_t before = p->diag2.exec.pipe.cap_passes;
        if (!mode) assert(before == 3); else assert(before == 0);
        gap_cmd(1000, 1, 3, 0x38); gap_cmd(1005, 1, 2, 0x44); gap_cmd(2000, 1, 4, 0x0a);   /* 995 ms of silence after the task redefinition */
        run_pass(p); run_pass(p);                                                 /* the two passes after the gap */
        const uint64_t mid = p->diag2.exec.pipe.cap_passes;
        if (!mode) assert(mid == 5); else assert(mid == 2);                       /* ON_GAP: exactly the passes of the window */
        for (int i = 0; i < 3; i++) gap_cmd(2010 + (uint64_t)i, 1, 4, 0x08);       /* three swaps close the window */
        run_pass(p); run_pass(p);
        const uint64_t after = p->diag2.exec.pipe.cap_passes;
        if (!mode) assert(after == 7); else assert(after == 2);                   /* nothing is captured after the window */
        printf("PASS: ON_GAP=%d: captured passes before / in / after the gap window = %llu / %llu / %llu\n", mode, (unsigned long long)before, (unsigned long long)(mid - before), (unsigned long long)(after - mid));
        unsetenv("LAGFX_ARM64_DUMP_DATA_ON_GAP"); unsetenv("LAGFX_GAPDIAG_GAP_MS"); lagfx_gap_reset(); cap_env_off();
    }
}

/* Gap reserve (default ON, LAGFX_GAPCAP_RESERVE=0 = off): the ordinary budget (here 2 draws) is spent long before the stall; the passes after a qualifying gap (op 0x38, op 0x44, silence) are still captured with
 * their vertex buffer, bindings, attachment pre / post images (hashes), and the gap lines read ARMED ... CLOSED ... N passes taken with N >= 1. Off: the same run captures nothing after the gap (N = 0).
 * The reserve is carved out of max_total (64 KiB here -> reserve = half = 32 KiB), never added. Capture is observation only: the pixels a pass renders do not depend on it (checked against a run with capture off). */
static char g_gl[64][1024]; static int g_gn;
static void gl_sink(const char *l) { if (g_gn < 64) snprintf(g_gl[g_gn++], sizeof g_gl[0], "%s", l); }
static const char *gl_find(const char *pre) { for (int i = 0; i < g_gn; i++) if (!strncmp(g_gl[i], pre, strlen(pre))) return g_gl[i]; return NULL; }
static void test_capture_gap_reserve(void) {
    uint8_t px_cap[RT_W * RT_H * 4] = { 0 }, px_off[RT_W * RT_H * 4] = { 0 };
    for (int mode = 0; mode < 4; mode++) {   /* 0 reserve ON (default), 1 LAGFX_GAPCAP_RESERVE=0, 2 capture off (pixels only), 3 reserve ON, tiny total */
        fresh_dir(); cap_env(NULL, NULL, mode == 3 ? "65536" : NULL);
        if (mode == 2) { unsetenv("LAGFX_ARM64_DUMP_DATA"); lagfx_a64_capture_reset(); }
        setenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", "2", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE", "0", 1);
        if (mode == 1) setenv("LAGFX_GAPCAP_RESERVE", "0", 1); else unsetenv("LAGFX_GAPCAP_RESERVE");
        setenv("LAGFX_GAPDIAG_GAP_MS", "100", 1); lagfx_gap_reset(); g_gn = 0; lagfx_gap_set_sink(gl_sink);
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
        for (int i = 0; i < 5; i++) run_pass(p);                                   /* the ordinary 2-draw budget is spent here */
        const uint64_t before = p->diag2.exec.pipe.cap_passes;
        if (mode != 2) assert(before == 2);
        gap_cmd(1000, 1, 3, 0x38); gap_cmd(1005, 1, 2, 0x44); gap_cmd(2000, 1, 4, 0x0a);   /* 995 ms of silence after the redefinition */
        run_pass(p); run_pass(p);                                                 /* the first two passes after the gap */
        const uint64_t mid = p->diag2.exec.pipe.cap_passes;
        for (int i = 0; i < 3; i++) gap_cmd(2010 + (uint64_t)i, 1, 4, 0x08);       /* three swaps close the window */
        run_pass(p); run_pass(p);
        const uint64_t after = p->diag2.exec.pipe.cap_passes;
        assert(gl_find("g7-gap-capture: ARMED"));
        const char *cl = gl_find("g7-gap-capture: CLOSED");
        assert(cl);
        if (mode == 0 || mode == 3) {
            assert(mid - before == 2 && after == mid);                            /* both passes of the window, nothing after it */
            assert(strstr(cl, "CLOSED after 3 swaps, 2 passes taken"));
            const char *err = NULL; lagfx_cap_t *c = lagfx_cap_load(g_dir, &err);
            assert(c && c->npasses == 4 && c->ndraws == 4);
            for (size_t k = 2; k < 4; k++) {                                      /* the post-gap draws: vertex buffer content, attachment pre / post hashes */
                const lagfx_cap_draw_t *d = &c->draws[k];
                const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, d->vtx_buf);
                assert(vb && vb->blob && vb->ref == REF_VB);
                size_t n; uint8_t *vd = lagfx_cap_read_blob(c, vb->blob, &n);
                const float v[8] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f, 0.0f, 0.0f };
                assert(vd && n >= sizeof v && !memcmp(vd, v, sizeof v)); free(vd);
                assert(d->vs_spv && d->fs_spv && d->n_vtx_in == 1 && d->vtx_stride == 8);
            }
            for (size_t k = 2; k < 4; k++) {
                const lagfx_cap_att_t *a = &c->atts[k];
                const lagfx_cap_img_t *pre = lagfx_cap_find_img(c, a->pre), *post = lagfx_cap_find_img(c, a->post);
                assert(pre && post && pre->blob && post->blob);
                const lagfx_cap_blob_t *bp = lagfx_cap_find_blob(c, pre->blob), *bq = lagfx_cap_find_blob(c, post->blob);
                assert(bp && bq && bp->hash && bq->hash && bq->bytes == RT_W * RT_H * 4u);
                assert(bp->bytes == bq->bytes);                                   /* (the same scene was drawn before the gap, so pre == post here; the point is that both hashes exist) */
            }
            lagfx_cap_free(c);
            if (mode == 3) {   /* the reserve is carved OUT of the total: written bytes stay inside max_total + the (unchanged) small reserve */
                uint64_t total = 0; DIR *dd = opendir(g_dir); struct dirent *de;
                while (dd && (de = readdir(dd))) { if (strncmp(de->d_name, "cap_", 4)) continue; char fp[600]; snprintf(fp, sizeof fp, "%s/%s", g_dir, de->d_name); struct stat st; if (!stat(fp, &st) && strstr(de->d_name, ".bin")) total += (uint64_t)st.st_size; }
                if (dd) closedir(dd);
                assert(total <= 65536u + (48u << 20));
            }
        } else if (mode == 1) {
            assert(mid == before && after == before);                             /* off: exactly the old behaviour, nothing after the ordinary budget */
            assert(strstr(cl, "CLOSED after 3 swaps, 0 passes taken"));
        }
        { uint32_t w, h; uint8_t *dst = mode == 2 ? px_off : px_cap;
          if (mode == 0 || mode == 2) assert(lagfx_a64_exec_readback_texture(p, lagfx_protocol_find_task(p, 1), REF_TEX, dst, RT_W * RT_H * 4u, &w, &h)); }
        printf("PASS: gap reserve mode %d: captured passes before / in / after the window = %llu / %llu / %llu\n", mode, (unsigned long long)before, (unsigned long long)(mid - before), (unsigned long long)(after - mid));
        unsetenv("LAGFX_GAPCAP_RESERVE"); unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS"); unsetenv("LAGFX_ARM64_DUMP_FOCUS"); unsetenv("LAGFX_ARM64_DUMP_COMPOSITE"); unsetenv("LAGFX_GAPDIAG_GAP_MS");
        lagfx_gap_set_sink(NULL); lagfx_gap_reset(); cap_env_off();
    }
    assert(!memcmp(px_cap, px_off, sizeof px_cap));   /* capture (with the gap reserve) on / off: identical pixels */
    puts("PASS: gap reserve capture on/off gives identical pixels");
}

static void test_capture_basic(void) {
    fresh_dir(); cap_env(NULL, NULL, NULL);
    lagfx_protocol_t *p = two_execs();
    assert(p->diag2.exec.run.draws == 2);
    __typeof__(p->diag2.exec.pipe) *Q = &p->diag2.exec.pipe;
    assert(Q->cap_draws == 2 && Q->cap_passes == 2 && Q->cap_failed == 0 && Q->cap_snaps >= 6 && Q->cap_bytes > 0);
    const char *err = NULL;
    lagfx_cap_t *c = lagfx_cap_load(g_dir, &err);
    assert(c && c->version == 1 && c->npasses == 2 && c->ndraws == 2 && c->natts == 2);
    /* command order and process-wide draw numbers */
    assert(c->passes[0].seq == 1 && c->draws[0].seq == 2 && c->passes[1].seq == 1 && c->draws[1].seq == 2 && c->draws[0].n == 0 && c->draws[1].n == 1);
    assert(c->passes[0].w == RT_W && c->passes[0].h == RT_H && c->passes[0].ncolor == 1 && c->passes[0].exec != c->passes[1].exec);
    const lagfx_cap_draw_t *d0 = &c->draws[0], *d1 = &c->draws[1];
    assert(d0->prim == 3 && d0->count == 3 && d0->instances == 1 && !d0->indexed && !d0->skip[0] && d0->pipe_ref == REF_PIPE && d0->pipe_hash == 0x1234u && d0->vtx_stride == 8 && d0->n_vtx_in == 1);
    assert(d0->vtx_in_class[0] == 1 && d0->vtx_fmt_mask == 0x123456789abcdefull && d0->vtx_fmt_valid == 1);   /* the capturing device's mask is recorded, not assumed to be the replaying device's */
    assert(d1->indexed && d1->index_buf && d1->count == 3 && d1->index_type == 0);
    assert(d0->vp[2] == (float)RT_W && d0->vp[3] == (float)RT_H);
    /* shaders */
    size_t n;
    uint8_t *vs = lagfx_cap_read_blob(c, d0->vs_spv, &n);
    assert(vs && n == sizeof k_vs_spv && !memcmp(vs, k_vs_spv, n)); free(vs);
    uint8_t *fs = lagfx_cap_read_blob(c, d0->fs_spv, &n);
    assert(fs && n == sizeof k_fs_spv && !memcmp(fs, k_fs_spv, n)); free(fs);
    /* fs_run: which fragment module actually ran = the original pipeline (id = SPIR-V hash, bytes = its size); no executed-SPV blob unless asked for */
    assert(d0->has_fs_run && !strcmp(d0->fs_run_src, "orig") && d0->fs_run_id == lagfx_pipeline_spv_hash(k_fs_spv, sizeof k_fs_spv) && d0->fs_run_bytes == sizeof k_fs_spv && d0->fs_run_spv == 0 && c->ncdisps == 0 && !c->ccap.present);
    /* vertex buffer snapshot = the guest bytes (first 32 bytes of the vertex page) + object generation recorded */
    const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, d0->vtx_buf);
    assert(vb && vb->ref == REF_VB && vb->gen > 0 && vb->length == 0x4000 && vb->off == 0 && vb->len == 0x4000);
    uint8_t *vd = lagfx_cap_read_blob(c, vb->blob, &n);
    const float v[8] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f, 0.0f, 0.0f };
    assert(vd && n == 0x4000 && !memcmp(vd, v, sizeof v)); free(vd);
    const lagfx_cap_buf_t *ib = lagfx_cap_find_buf(c, d1->index_buf);
    const uint16_t idx[6] = { 0, 1, 2, 0, 1, 2 };
    uint8_t *id = ib ? lagfx_cap_read_blob(c, ib->blob, &n) : NULL;
    assert(id && !memcmp(id, idx, sizeof idx)); free(id);
    /* attachments: pre of pass 1 = zeros, post of pass 1 = what the GPU drew (read back through the mirror) and pre of pass 2 is the SAME blob (dedupe by hash) */
    const lagfx_cap_att_t *a0 = &c->atts[0], *a1 = &c->atts[1];
    assert(a0->slot == 0 && a0->load == 2 && a0->clear[1] == 1.0f && a0->w == RT_W && a0->bpp == 4 && a0->vkfmt == (uint32_t)VK_FORMAT_B8G8R8A8_UNORM && a0->mtlfmt == 80);
    assert(a1->load == 1 && a1->gen == a0->gen);
    const lagfx_cap_img_t *pre0 = lagfx_cap_find_img(c, a0->pre), *post0 = lagfx_cap_find_img(c, a0->post), *pre1 = lagfx_cap_find_img(c, a1->pre);
    assert(pre0 && post0 && pre1 && !pre0->mirror && pre0->row == RT_W * 4u && pre0->len == RT_W * RT_H * 4u);
    assert(post0->blob && pre1->blob == post0->blob && pre0->blob != post0->blob);
    assert(Q->cap_blobs_dedup >= 1);
    uint8_t *post = lagfx_cap_read_blob(c, post0->blob, &n);
    assert(post && n == RT_W * RT_H * 4u && px(post, 8, 8) == RED);
    int green = (px(post, 0, 0) == GREEN) + (px(post, 15, 0) == GREEN) + (px(post, 0, 15) == GREEN) + (px(post, 15, 15) == GREEN);
    assert(green >= 2);
    uint8_t rb[RT_W * RT_H * 4]; uint32_t w, h;   /* and the final state is what the mirror reads back */
    assert(lagfx_a64_exec_readback_texture(p, lagfx_protocol_find_task(p, 1), REF_TEX, rb, sizeof rb, &w, &h));
    const lagfx_cap_img_t *post1 = lagfx_cap_find_img(c, a1->post);
    uint8_t *post_b = lagfx_cap_read_blob(c, post1->blob, &n);
    assert(post_b && !memcmp(post_b, rb, sizeof rb)); free(post_b); free(post);
    /* PNG next to it (8-bit conversion of the post image) */
    assert(a0->post_png[0] && strncmp(a0->post_png, "-", 2) && a0->post_png[strlen(a0->post_png) - 1] == 'g');
    char pp[600]; snprintf(pp, sizeof pp, "%s/%s", g_dir, a0->post_png);
    FILE *f = fopen(pp, "rb"); uint8_t sig[8] = {0}; assert(f && fread(sig, 1, 8, f) == 8 && !memcmp(sig, "\x89PNG\r\n\x1a\n", 8)); fclose(f);
    lagfx_cap_free(c);
    free(p);
    cap_env_off();
    puts("PASS: capture: format round-trips through lagfx_cap_load (blobs, order, pre/post, shaders, dedupe, PNG)");
}

static void test_capture_filters_and_caps(void) {
    /* draw number filter: only n = 1 */
    fresh_dir(); cap_env("1-1", NULL, NULL);
    lagfx_protocol_t *p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 1 && p->diag2.exec.pipe.cap_skipped_filter >= 1);
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->ndraws == 1 && c->draws[0].n == 1 && c->draws[0].indexed && c->npasses == 1);
    lagfx_cap_free(c); free(p);
    /* range already passed: the pass takes no pre snapshots at all */
    fresh_dir(); cap_env("0-0", NULL, NULL);
    p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 1);
    c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->ndraws == 1 && c->draws[0].n == 0);
    lagfx_cap_free(c); free(p);
    /* a pipeline filter that matches nothing records nothing (and writes no pass) */
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_PIPE", "99", 1);
    p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 0);
    c = lagfx_cap_load(g_dir, NULL);
    assert(!c || (c->ndraws == 0 && c->npasses == 0));
    lagfx_cap_free(c); free(p); unsetenv("LAGFX_ARM64_DUMP_DATA_PIPE");
    /* hard total cap: draws are still described, blobs are 0 and counted */
    fresh_dir(); cap_env(NULL, NULL, "1024");
    p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 2 && p->diag2.exec.pipe.cap_skipped_cap > 0 && p->diag2.exec.pipe.cap_bytes <= 1024);
    c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->ndraws == 2);
    for (size_t i = 0; i < c->nblobs; i++) assert(c->blobs[i].bytes <= 1024);
    lagfx_cap_free(c); free(p);
    /* small-blob reserve: with an explicit tiny total the reserve is 0 (above); with a reserve given, small blobs still land beyond the total, bounded by total + reserve */
    fresh_dir(); cap_env(NULL, NULL, "1024"); setenv("LAGFX_ARM64_DUMP_SMALL_RESERVE", "1048576", 1);
    p = two_execs();
    assert(p->diag2.exec.pipe.cap_bytes > 1024 && p->diag2.exec.pipe.cap_bytes <= 1024 + 1048576);
    free(p); unsetenv("LAGFX_ARM64_DUMP_SMALL_RESERVE");
    /* focus render target: with the ordinary draw cap at 1 only one draw is kept; a pass whose first attachment is the focus size is recorded from its own budget (both draws), and its blobs
     * do not need the total cap (here 1024 bytes) */
    fresh_dir(); cap_env(NULL, NULL, "1024"); setenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1);
    p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 1);
    free(p);
    fresh_dir(); cap_env(NULL, NULL, "1024"); setenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "16x16", 1);
    p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 2 && p->diag2.exec.pipe.cap_bytes > 1024);
    c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->ndraws == 2);
    lagfx_cap_free(c); free(p);
    unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS"); unsetenv("LAGFX_ARM64_DUMP_FOCUS");
    {   /* the window summary says WHY and that it was only a per-blob skip: metadata kept flowing, nothing lost, run id present */
        char path[300], txt[262144]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
        FILE *f = fopen(path, "r"); assert(f);
        size_t n = fread(txt, 1, sizeof txt - 1, f); txt[n] = 0; fclose(f);
        assert(strstr(txt, "cap_run id="));
        const char *w = strstr(txt, "cap_window capture_start_draw=");
        assert(w && strstr(w, "capture_stop_reason=total_cap") && strstr(w, "capture_stop_scope=per_blob_skip") && strstr(w, "run_id="));
        assert(strstr(w, "draws_recorded=2 draws_written=2 draws_lost=0") && strstr(w, "execs_failed=0"));
    }
    cap_env_off();
    puts("PASS: capture: draw-number / pipeline filters and the hard byte cap (counted in cap_skipped_*)");
}

/* per-exec key-buffer reserve (LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE): once max_exec is spent, vertex/index buffers still get a bounded per-exec extra; textures never do; off by default */
static bool kr_vb_stored(lagfx_cap_t *c, const lagfx_cap_draw_t *d, const float *want8) {
    const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, d->vtx_buf);
    if (!vb || !vb->blob) return false;
    size_t n; uint8_t *b = lagfx_cap_read_blob(c, vb->blob, &n);
    bool ok = b && n == 0x4000 && !memcmp(b, want8, 8 * sizeof(float)); free(b);
    return ok;
}
static bool kr_any_tex_blob(lagfx_cap_t *c) {
    for (size_t i = 0; i < c->natts; i++) {
        const lagfx_cap_img_t *a = lagfx_cap_find_img(c, c->atts[i].pre), *b = lagfx_cap_find_img(c, c->atts[i].post);
        if ((a && a->blob) || (b && b->blob)) return true;
    }
    return false;
}
static long long kr_idx(const char *key) {   /* value of "key=N" on the cap_window line of index.txt, -1 if absent */
    static char txt[262144]; char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    FILE *f = fopen(path, "r"); if (!f) return -1;
    size_t n = fread(txt, 1, sizeof txt - 1, f); txt[n] = 0; fclose(f);
    const char *w = NULL, *q = txt; while ((q = strstr(q, "cap_window capture_start_draw=")) != NULL) w = q++;   /* the summary is rewritten after every exec: take the last */
    if (!w) return -1;
    const char *k = strstr(w, key); if (!k) return -1;
    return atoll(k + strlen(key));
}
static void test_capture_exec_key_reserve(void) {
    const float v[8] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f, 0.0f, 0.0f };
    lagfx_protocol_t *p; lagfx_cap_t *c;
    /* 1. reserve off (default): the exec budget (1 byte) drops everything, as before */
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1);
    p = two_execs();
    c = lagfx_cap_load(g_dir, NULL); assert(c && c->ndraws == 2 && !kr_vb_stored(c, &c->draws[0], v) && !kr_any_tex_blob(c));
    lagfx_cap_free(c); free(p);
    /* 2. reserve 32 KiB per exec: the vertex buffer (16 KiB) is stored in both execs, the attachments (textures) are not */
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE", "32768", 1);
    p = two_execs();
    c = lagfx_cap_load(g_dir, NULL); assert(c && c->ndraws == 2);
    assert(kr_vb_stored(c, &c->draws[0], v) && kr_vb_stored(c, &c->draws[1], v));   /* second exec: the counter was reset per exec */
    assert(!kr_any_tex_blob(c));
    lagfx_cap_free(c); free(p);
    assert(kr_idx("key_reserve_blobs=") >= 2 && kr_idx("key_reserve_bytes=") >= 2 * 0x4000);   /* the log says how much the reserve carried */
    /* 3. the reserve is bounded: 16 KiB covers one 16 KiB buffer per exec, so exec 2's index buffer (second buffer) is lost while its vertex buffer is kept */
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE", "16384", 1);
    p = two_execs();
    c = lagfx_cap_load(g_dir, NULL); assert(c && c->ndraws == 2);
    assert(kr_vb_stored(c, &c->draws[0], v) && kr_vb_stored(c, &c->draws[1], v));
    { const lagfx_cap_buf_t *ib = lagfx_cap_find_buf(c, c->draws[1].index_buf); assert(!ib || !ib->blob); }
    lagfx_cap_free(c); free(p);
    assert(kr_idx("key_reserve_blobs=") == 2 && kr_idx("key_reserve_bytes=") == 2 * 0x4000);   /* exactly one 16 KiB buffer per exec: bounded and counted once */
    /* 4. a buffer larger than the reserve, or larger than SMALL_MAX, is not admitted */
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE", "4096", 1);
    p = two_execs(); c = lagfx_cap_load(g_dir, NULL); assert(c && !kr_vb_stored(c, &c->draws[0], v) && !kr_vb_stored(c, &c->draws[1], v)); lagfx_cap_free(c); free(p);
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE", "1048576", 1); setenv("LAGFX_ARM64_DUMP_SMALL_MAX", "4096", 1);
    p = two_execs(); c = lagfx_cap_load(g_dir, NULL); assert(c && !kr_vb_stored(c, &c->draws[0], v) && !kr_vb_stored(c, &c->draws[1], v)); lagfx_cap_free(c); free(p);
    unsetenv("LAGFX_ARM64_DUMP_SMALL_MAX");
    /* 5. the total cap still applies to reserve-admitted buffers */
    fresh_dir(); cap_env(NULL, NULL, "1024"); setenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE", "1048576", 1);
    p = two_execs(); assert(p->diag2.exec.pipe.cap_bytes <= 1024); free(p);
    /* 6. focus render target keeps working with the reserve on (its own budget, textures included) */
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "16x16", 1); setenv("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE", "32768", 1);
    p = two_execs();
    c = lagfx_cap_load(g_dir, NULL); assert(c && c->ndraws == 2 && kr_any_tex_blob(c) && kr_vb_stored(c, &c->draws[0], v));
    lagfx_cap_free(c); free(p);
    /* 7. a named pass (own budget) together with the reserve: the named snapshots are not charged to the reserve (no double count), the reserve never exceeds reserve x execs */
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE", "32768", 1); setenv("LAGFX_ARM64_DUMP_PASS", "1", 1);
    p = two_execs();
    c = lagfx_cap_load(g_dir, NULL); assert(c && kr_vb_stored(c, &c->draws[0], v));
    assert(kr_idx("key_reserve_bytes=") >= 0 && kr_idx("key_reserve_bytes=") <= 2 * 32768);
    lagfx_cap_free(c); free(p); unsetenv("LAGFX_ARM64_DUMP_PASS");
    /* 8. reserve off: the counters read 0 (default path unchanged) */
    unsetenv("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE");
    fresh_dir(); cap_env(NULL, NULL, NULL); setenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1);
    p = two_execs(); assert(kr_idx("key_reserve_blobs=") == 0 && kr_idx("key_reserve_bytes=") == 0); free(p);
    unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_EXEC");; unsetenv("LAGFX_ARM64_DUMP_FOCUS"); unsetenv("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE");
    cap_env_off();
    puts("PASS: capture: per-exec key-buffer reserve (off by default, bounded, per-exec reset, buffers only, total cap, focus)");
}

/* viewport state does not leak from one pass to the next (P0 static-analysis candidate: "dynamic state kept across a layer re-creation"): exec 1 records an explicit half-size viewport, exec 2 records none -> its draw has no viewport of
 * its own and the pixels cover the whole target (Metal default), not the old half */
static void test_capture_viewport_not_carried(void) {
    fresh_dir(); cap_env(NULL, NULL, NULL);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W / 2, RT_H / 2); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);   /* no viewport command */
    exec(p, 1, cb_finish(), true);
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->ndraws == 2);
    assert(c->draws[0].vp[2] == (float)(RT_W / 2) && c->draws[0].vp[3] == (float)(RT_H / 2));
    assert(c->draws[1].vp[2] == 0.0f && c->draws[1].vp[3] == 0.0f);   /* recorded as "not set", nothing inherited */
    lagfx_cap_free(c); free(p);
    cap_env_off();
    puts("PASS: capture: a pass without a viewport command does not inherit the previous pass's viewport");
}

static void test_capture_skipped_draw(void) {
    fresh_dir(); cap_env(NULL, "1", NULL);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_draw(0, 3);   /* no vertex buffer bound: the executor skips the draw */
    exec(p, 1, cb_finish(), true);
    assert(p->diag2.exec.run.draws_skipped == 1 && p->diag2.exec.pipe.cap_draws == 1);
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->ndraws == 1 && !strcmp(c->draws[0].skip, "no_vertex_buf") && c->draws[0].nbind == 0);
    lagfx_cap_free(c); free(p);
    /* default: skipped draws are not recorded */
    fresh_dir(); cap_env(NULL, NULL, NULL);
    p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    assert(p->diag2.exec.pipe.cap_draws == 0);
    free(p);
    cap_env_off();
    puts("PASS: capture: skipped draws only with LAGFX_ARM64_DUMP_DATA_FAIL, with the reason");
}

static void test_capture_off_by_default(void) {
    fresh_dir(); cap_env(NULL, NULL, NULL);
    unsetenv("LAGFX_ARM64_DUMP_DATA");
    lagfx_protocol_t *p = two_execs();
    assert(p->diag2.exec.run.draws == 2 && p->diag2.exec.pipe.cap_draws == 0 && p->diag2.exec.pipe.cap_snaps == 0 && p->diag2.exec.pipe.cap_passes == 0);
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(!c);   /* no cap_header was ever written */
    free(p);
    cap_env_off();
    puts("PASS: capture: off unless LAGFX_ARM64_DUMP_DATA=1 (no extra copies, no cap lines)");
}

static void test_capture_loader_unknown(void) {
    fresh_dir();
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    FILE *f = fopen(path, "w");
    fputs("cap_header version=1 byte_order=le\ncap_future x=1 y=2\ncap_blob id=1 file=cap_x.bin bytes=4 full=8 trunc=1 hash=ff extra=zz\nobj task=1 ref=2\n", f);
    fclose(f);
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->nblobs == 1 && c->blobs[0].trunc && c->blobs[0].full == 8 && c->blobs[0].hash == 0xff && c->lines_unknown == 1);
    lagfx_cap_free(c);
    const char *err = NULL;
    assert(!lagfx_cap_load("/nonexistent-dir-xyz", &err) && err && err[0]);
    cap_env_off();
    puts("PASS: capture loader ignores unknown kinds / keys");
}

/* fs_run=<id>:<bytes>:<src> + the executed-SPIR-V blob (LAGFX_ARM64_DUMP_EXEC_SPV=1) + old / new index compatibility */
static void test_capture_fs_run_and_compat(void) {
    /* executed SPIR-V blob stored, and in its own budget: the render budget (1 byte) does not drop it */
    fresh_dir(); cap_env(NULL, NULL, "1"); setenv("LAGFX_ARM64_DUMP_EXEC_SPV", "1", 1);
    lagfx_protocol_t *p = two_execs(); (void)p;
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->ndraws == 2);
    for (size_t i = 0; i < c->ndraws; i++) {
        const lagfx_cap_draw_t *d = &c->draws[i];
        assert(d->has_fs_run && !strcmp(d->fs_run_src, "orig") && d->fs_run_spv && (i || d->fs_spv == 0));   /* render budget exhausted: draw 0 has no fs_spv, but the executed module is stored; later draws may share that (deduplicated) blob */
        size_t n; uint8_t *x = lagfx_cap_read_blob(c, d->fs_run_spv, &n);
        assert(x && n == sizeof k_fs_spv && !memcmp(x, k_fs_spv, n) && lagfx_pipeline_spv_hash(x, n) == d->fs_run_id); free(x);
    }
    lagfx_cap_free(c);
    unsetenv("LAGFX_ARM64_DUMP_EXEC_SPV"); cap_env_off();
    /* default (no EXEC_SPV): fs_run present, no fs_run_spv, and no cap_xspv line */
    fresh_dir(); cap_env(NULL, NULL, NULL);
    two_execs();
    c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->draws[0].has_fs_run && c->draws[0].fs_run_spv == 0 && c->ncdisps == 0);
    lagfx_cap_free(c); cap_env_off();
    /* OLD-format index (no fs_run, no cap_c*): loads, new fields empty */
    fresh_dir();
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    FILE *f = fopen(path, "w");
    fputs("cap_header version=1 byte_order=le\ncap_draw seq=2 n=0 exec=1 prim=3 count=3 instances=1 indexed=0 pipe_ref=7 pipe_hash=1234\n", f); fclose(f);
    c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->ndraws == 1 && !c->draws[0].has_fs_run && c->draws[0].fs_run_spv == 0 && c->ncdisps == 0 && c->ncbufs == 0 && c->nctexs == 0 && c->ncsnaps == 0 && c->ncsamps == 0 && !c->ccap.present);
    lagfx_cap_free(c);
    /* NEW-format index with future keys: parsed, unknown keys ignored */
    f = fopen(path, "w");
    fputs("cap_header version=1 byte_order=le\n"
          "cap_ccfg mode=vtmts max=134217728 rows=64 rows_max=67108864 buf_max=65536 buf_total=33554432 future=1\n"
          "cap_cdisp id=1 exec=3 task=1 seq=5 status=skipped reason=skip_kernel_diag kernel=main fn=VTMTSComputeFunction spv_hash=00000000000000aa blob_hash=00000000000000bb lib_hash=00000000000000cc pipe_ref=9 grid=1,2,3 tg=32,16,1 threads=0,0,0 dispatch_type=0 nbuf=1 ntex=1 nsamp=1 zzz=9\n"
          "cap_ctex disp=1 binding=0 idx=0 ref=4 gen=2 mapping=2 mtlfmt=541 vkfmt=0 w=1920 h=1080 bpp=0 role=unresolved note=prepare_sampled future2=x\n"
          "cap_csnap disp=1 binding=0 when=pre scope=none status=skipped reason=unsupported_fmt_541 y0=0 rows=0 w=0 h=0 bpp=0 bytes=0 full=0 hash=0000000000000000 file=-\n"
          "cap_ccap_sum seen=1 recorded=1 ran=0 skipped=1 snap_full=0 snap_rows=0 snap_skipped=1 bytes=0 max=134217728 mode=vtmts\n"
          "cap_draw seq=2 n=0 exec=1 prim=3 count=3 instances=1 indexed=0 pipe_ref=7 pipe_hash=1234 fs_run=00000000000000ab:456:tbl:foo fs_run_spv=77 future3=1\n", f);
    fclose(f);
    c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->ncdisps == 1 && c->nctexs == 1 && c->ncsnaps == 1 && c->ccap.present && c->ccap.recorded == 1 && c->ccap.snap_skipped == 1);
    assert(!strcmp(c->cdisps[0].status, "skipped") && !strcmp(c->cdisps[0].reason, "skip_kernel_diag") && c->cdisps[0].grid[2] == 3 && c->cdisps[0].tg[1] == 16 && c->cdisps[0].spv_hash == 0xaa && c->cdisps[0].lib_hash == 0xcc);
    assert(c->nctexs == 1 && c->ctexs[0].mtlfmt == 541 && !strcmp(c->ctexs[0].role, "unresolved") && !strcmp(c->csnaps[0].reason, "unsupported_fmt_541"));
    assert(c->ndraws == 1 && c->draws[0].has_fs_run && c->draws[0].fs_run_id == 0xab && c->draws[0].fs_run_bytes == 456 && !strcmp(c->draws[0].fs_run_src, "tbl:foo") && c->draws[0].fs_run_spv == 77);
    assert(lagfx_cap_find_cdisp(c, 1) == &c->cdisps[0]);
    lagfx_cap_free(c);
    cap_env_off();
    puts("PASS: capture fs_run + executed-SPV blob (own budget) + old-format index loads empty + new compute records / future keys round-trip");
}


/* R-only saturation statistics (red-border signature): premultiplied (>=1,0,0,~0) in BGRA8 and RGBA16F, versus ordinary pixels and the near-misses */
static void test_rstat(void) {
    lagfx_a64_cap_rstat_t st;
    const uint8_t b8[5 * 4] = { 0,0,255,0,  0,0,255,255,  24,24,255,0,  50,50,50,255,  0,0,0,0 };   /* B,G,R,A */
    assert(lagfx_a64_cap_rstat(44, 5, 1, b8, sizeof b8, &st));
    assert(st.rsat == 2 && st.rsat_a0 == 1 && st.nonfinite == 0 && st.minx == 0 && st.maxx == 1);   /* (255,24,24): G,B not ~0 => NOT rsat */
    assert(st.a0 == 3 && st.r_high == 3 && st.r_high_a0 == 2);
    /* FP16 px: 0 R=1,A=0 | 1 R=65504,A=1 | 2 R=+inf | 3 R=NaN | 4 R=.5 | 5 zero | 6 R=1,G=-1,A=1 | 7 R=1,A=-.5 | 8 R=2,A=1.5   (expected values derived by hand per pixel) */
    uint16_t f[9 * 4] = { 0x3C00,0,0,0,  0x7BFF,0,0,0x3C00,  0x7C00,0,0,0,  0x7E00,0,0,0,  0x3800,0,0,0,  0,0,0,0,  0x3C00,0xBC00,0,0x3C00,  0x3C00,0,0,0xB800,  0x4000,0,0,0x3E00 };
    assert(lagfx_a64_cap_rstat(97, 9, 1, (const uint8_t *)f, sizeof f, &st));
    assert(st.nonfinite == 2 && st.nan_n == 1 && st.inf_r == 1 && st.inf_g == 0 && st.inf_b == 0 && st.inf_a == 0);
    assert(st.rsat == 4 && st.rsat_a0 == 1 && st.a0 == 3 /* idx0,4,5 */);
    assert(st.r_high == 5 && st.r_high_a0 == 1 && st.r_over1 == 2 && st.red_dom == 5);
    assert(st.neg_rgb == 1 && st.neg_a == 1 && st.a_gt1 == 1);
    assert(st.maxa == 1.5f && st.maxr == 65504.0f && st.nfin == 7);
    /* all-negative R: the true maximum is -0.5, not 0; no finite pixel => nfin 0 */
    uint16_t ng[3 * 4] = { 0xC000,0,0,0x3C00,  0xBC00,0,0,0x3C00,  0xB800,0,0,0x3C00 };   /* R = -2, -1, -0.5 */
    assert(lagfx_a64_cap_rstat(97, 3, 1, (const uint8_t *)ng, sizeof ng, &st) && st.maxr == -0.5f && st.nfin == 3 && st.neg_rgb == 3);
    uint16_t nn[1 * 4] = { 0x7E00,0,0,0 };
    assert(lagfx_a64_cap_rstat(97, 1, 1, (const uint8_t *)nn, sizeof nn, &st) && st.nfin == 0 && st.nonfinite == 1);
    /* rsat_a0 follows |A| (same rule as r_high_a0): A=-0.5 is NOT near zero */
    uint16_t na[2 * 4] = { 0x3C00,0,0,0xB800,  0x3C00,0,0,0xA000 };   /* A = -0.5 ; A = -2^-... small negative (0xA000 = -2^-7 = -0.0078) */
    assert(lagfx_a64_cap_rstat(97, 2, 1, (const uint8_t *)na, sizeof na, &st) && st.rsat == 2 && st.rsat_a0 == 1);
    /* 2-D bbox: 4x3 BGRA8, rsat pixels at (1,1) and (3,2) */
    uint8_t g2[4 * 3 * 4]; memset(g2, 0, sizeof g2);
    for (int k = 0; k < 12; k++) g2[k * 4 + 3] = 255;
    g2[(1 * 4 + 1) * 4 + 2] = 255; g2[(2 * 4 + 3) * 4 + 2] = 255;
    assert(lagfx_a64_cap_rstat(44, 4, 3, g2, sizeof g2, &st));
    assert(st.rsat == 2 && st.minx == 1 && st.miny == 1 && st.maxx == 3 && st.maxy == 2);
    assert(!lagfx_a64_cap_rstat(37, 2, 2, b8, sizeof b8, &st));          /* unsupported format */
    assert(!lagfx_a64_cap_rstat(44, 8, 8, b8, sizeof b8, &st));          /* too few bytes */
}

/* ---- Track A: raw FP16 margin probe, resource history, census st_surr, named pass (every expected value is written out by hand, not computed by the code under test) ---- */
static char g_slurp[262144];
static const char *slurp(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { g_slurp[0] = 0; return g_slurp; }
    size_t n = fread(g_slurp, 1, sizeof g_slurp - 1, f); g_slurp[n] = 0; fclose(f);
    return g_slurp;
}
static void test_margin_probe(void) {
    /* 6x4 RGBA16F, row pitch padded to w*8+16 bytes; half bits: 3c00 = 1.0, 3800 = 0.5, 7c00 = +inf, 7e00 = NaN, 8000 = -0, bc00 = -1, 0001 = smallest subnormal */
    enum { W = 6, H = 4, PITCH = W * 8 + 16 };
    uint8_t buf[PITCH * H]; memset(buf, 0, sizeof buf);
#define SETPX(x, y, r, g, b, a) do { uint16_t q_[4] = { r, g, b, a }; memcpy(buf + (y) * PITCH + (x) * 8, q_, 8); } while (0)
    SETPX(0, 0, 0x3c00, 0, 0, 0);          /* R=1, A=0           -> counted, red only */
    SETPX(5, 0, 0x3c00, 0x3800, 0, 0);     /* R=1, G=.5, A=0     -> counted, not red only */
    SETPX(2, 1, 0x3c00, 0, 0, 0x3c00);     /* A=1                -> not A==0 */
    SETPX(3, 2, 0x7e00, 0, 0, 0);          /* R=NaN              -> not R>0 */
    SETPX(4, 3, 0x8000, 0, 0, 0);          /* R=-0               -> not R>0 */
    SETPX(1, 3, 0xbc00, 0, 0, 0);          /* R=-1               -> not R>0 */
    SETPX(3, 3, 0x7c00, 0, 0, 0);          /* R=+inf, A=0        -> counted, red only */
    SETPX(5, 3, 0x0001, 0, 0, 0x8000);     /* R=subnormal, A=-0  -> counted, red only */
    lagfx_a64_margin_probe_t m;
    assert(lagfx_a64_cap_margin_probe(W, H, buf, PITCH, sizeof buf, NULL, &m));
    assert(m.w == 6 && m.h == 4 && m.rx == 0 && m.ry == 0 && m.rw == 6 && m.rh == 4);
    assert(m.a0 == 23 && m.r_gt0_a0 == 4 && m.r_only_a0 == 3 && m.minx == 0 && m.miny == 0 && m.maxx == 5 && m.maxy == 3);
    assert(m.px[0].x == 0 && m.px[0].y == 0 && m.px[0].v[0] == 0x3c00 && m.px[0].v[3] == 0);                        /* TL */
    assert(m.px[1].x == 5 && m.px[1].y == 0 && m.px[1].v[0] == 0x3c00 && m.px[1].v[1] == 0x3800);                    /* TR */
    assert(m.px[2].x == 0 && m.px[2].y == 3 && m.px[2].v[0] == 0);                                                    /* BL */
    assert(m.px[3].x == 5 && m.px[3].y == 3 && m.px[3].v[0] == 0x0001 && m.px[3].v[3] == 0x8000);                    /* BR */
    assert(m.px[4].x == 3 && m.px[4].y == 0 && m.px[5].x == 3 && m.px[5].y == 3 && m.px[5].v[0] == 0x7c00);          /* top / bottom midpoint */
    assert(m.px[6].x == 0 && m.px[6].y == 2 && m.px[7].x == 5 && m.px[7].y == 2);                                     /* left / right midpoint */
    char ln[1200];
    int n = lagfx_a64_cap_margin_line(&m, 7, 9, 3, 0xabcdull, ln, sizeof ln);
    assert(n > 0 && (size_t)n < sizeof ln);
    assert(strstr(ln, "g7-margin-probe: frame=7 swap=9 mapping=3 page_hash=000000000000abcd surface=6x4 rect=0,0,6,4 a0=23 r_gt0_a0=4 r_only_a0=3 r_sat=4 r_gt1=1 r_dom=5 a_tiny=0 nan=1/0/0/0 inf=1/0/0/0 bbox=0,0-5,3"));
    assert(m.r_sat == 4 && m.r_gt1 == 1 && m.r_dom == 5 && m.a_tiny == 0 && m.nan_c[0] == 1 && m.inf_c[0] == 1 && !m.nan_c[1] && !m.inf_c[3]);   /* hand count, see the SETPX table */
    assert(strstr(ln, " px5=(3,3):7c00,0000,0000,0000=inf/0/0/0") && strstr(ln, " px1=(5,0):3c00,3800,0000,0000=1/0.5/0/0"));
    printf("%s\n", ln);   /* one real line, for the report */
    /* a rect: x 3..5, y 2..3 (6 pixels: (3,2) NaN, (4,2), (5,2), (3,3) inf, (4,3) -0, (5,3) subnormal) */
    const uint32_t rect[4] = { 3, 2, 3, 2 };
    assert(lagfx_a64_cap_margin_probe(W, H, buf, PITCH, sizeof buf, rect, &m));
    assert(m.rx == 3 && m.ry == 2 && m.rw == 3 && m.rh == 2 && m.a0 == 6 && m.r_gt0_a0 == 2 && m.r_only_a0 == 2 && m.minx == 3 && m.miny == 3 && m.maxx == 5 && m.maxy == 3);
    assert(m.r_sat == 1 && m.r_gt1 == 1 && m.r_dom == 2 && m.nan_c[0] == 1 && m.inf_c[0] == 1);   /* rect: inf, subnormal (dominant), NaN */
    assert(m.px[0].x == 3 && m.px[0].y == 2 && m.px[0].v[0] == 0x7e00 && m.px[3].x == 5 && m.px[3].y == 3 && m.px[5].x == 4 && m.px[5].y == 3 && m.px[5].v[0] == 0x8000 && m.px[6].x == 3 && m.px[6].y == 3);
    const uint32_t out[4] = { 6, 0, 2, 2 };
    assert(!lagfx_a64_cap_margin_probe(W, H, buf, PITCH, sizeof buf, out, &m));         /* rect starts outside the frame */
    assert(!lagfx_a64_cap_margin_probe(W, H, buf, W * 8 - 1, sizeof buf, NULL, &m));    /* pitch smaller than a row */
    assert(!lagfx_a64_cap_margin_probe(W, H, NULL, PITCH, sizeof buf, NULL, &m));
    /* buffer length contract: a buffer one byte short of (h-1)*pitch + w*8 is refused, the exact size is accepted */
    assert(!lagfx_a64_cap_margin_probe(W, H, buf, PITCH, (uint64_t)(H - 1) * PITCH + W * 8 - 1, NULL, &m));
    assert(lagfx_a64_cap_margin_probe(W, H, buf, PITCH, (uint64_t)(H - 1) * PITCH + W * 8, NULL, &m));
    {   /* integer overflow: (h-1)*pitch + w*8 would wrap to 0x18 for h=3, pitch=0x8000000000000008 */
        uint16_t one[4] = { 0, 0, 0, 0 };
        assert(!lagfx_a64_cap_margin_probe(1, 3, one, 0x8000000000000008ull, 64, NULL, &m));
        assert(!lagfx_a64_cap_margin_probe(1, 0x80000001u, one, 0x200000000ull, 64, NULL, &m));   /* (h-1)*pitch = 2^31 * 2^33 = 2^64 wraps to 0, + w*8 = 8 <= 64: the old multiplication form accepted this */
    }
    {   /* the review's table: cases the old (A==0 && R>0) rule missed. half: 0x3c00=1, 0x4000=2, 0x2e66~0.1, 0x1000=2^-12 (alpha tiny), 0x7e00 NaN, 0x7c00 inf */
        uint16_t t5[5][4] = { { 0x3c00, 0, 0, 0x1000 }, { 0x3c00, 0x2e66, 0x2e66, 0x3c00 }, { 0x7e00, 0, 0, 0 }, { 0x4000, 0, 0, 0 }, { 0x7c00, 0, 0, 0 } };
        assert(lagfx_a64_cap_margin_probe(5, 1, t5, 40, sizeof t5, NULL, &m));
        assert(m.a0 == 3 && m.r_gt0_a0 == 2 && m.r_only_a0 == 2);                         /* old counters: only (2,0,0,0) and (inf,0,0,0) */
        assert(m.r_sat == 4 && m.r_gt1 == 2 && m.r_dom == 4 && m.a_tiny == 1 && m.nan_c[0] == 1 && m.inf_c[0] == 1);   /* new: (1,0,0,.0002) and (1,.1,.1,1) are now seen */
    }
    puts("PASS: margin probe: R>0 && A==0 (NaN, -0, negative, A=-0 cases), bbox, 8 raw pixels, rect clamp, line format");
}

static void test_reshist_reserve(void) {
    /* 512 keys: ordinary resources may use 384, 128 are reserved for watched ones (ref list or fmt:WxH signature); a watched line also survives the byte cap (extra budget) */
    char path[128]; snprintf(path, sizeof path, "/tmp/lagfx-capunit-rhr-%d.txt", (int)getpid());
    unlink(path);
    setenv("LAGFX_RES_HISTORY", path, 1); setenv("LAGFX_RES_HISTORY_WATCH_SIG", "97:800x600", 1); setenv("LAGFX_RES_HISTORY_MAX", "60000", 1);
    lagfx_a64_reshist_reset();
    for (uint32_t i = 0; i < 600; i++) lagfx_a64_reshist("create", 1, 1000 + i, 1, 44, 8, 8, NULL);   /* ordinary: only 384 admitted */
    char sum[400]; lagfx_a64_reshist_summary(sum, sizeof sum);
    assert(strstr(sum, "reshist_keys=384 ") && strstr(sum, "reshist_dropped_keys=216 ") && strstr(sum, "reshist_dropped_keys_watched=0 "));
    lagfx_a64_reshist("create", 1, 21, 136, 97, 800, 600, "watched_by_signature");                    /* ref number differs run to run, the signature does not */
    lagfx_a64_reshist("create", 1, 22, 1, 44, 800, 600, "not_watched");                                /* other format: refused, counted as an ordinary drop */
    lagfx_a64_reshist_summary(sum, sizeof sum);
    assert(strstr(sum, "reshist_keys=385 ") && strstr(sum, "reshist_dropped_keys=217 "));
    const char *t = slurp(path);
    assert(strstr(t, "ref=21 gen=136 vkfmt=97 800x600") && !strstr(t, "ref=22 gen=1 "));
    /* byte budget: exhaust the ordinary 3000 byte budget first, then a watched key must still log (extra budget), an ordinary one must not, the extra bytes are counted, and rh_sum of the watched key is written */
    unlink(path); setenv("LAGFX_RES_HISTORY", path, 1); setenv("LAGFX_RES_HISTORY_WATCH_SIG", "97:800x600", 1); setenv("LAGFX_RES_HISTORY_MAX", "3000", 1); setenv("LAGFX_RES_HISTORY_WATCH_EXTRA", "2000", 1); setenv("LAGFX_RES_HISTORY_PER_KEY", "2", 1);
    lagfx_a64_reshist_reset();
    for (uint32_t i = 0; i < 60; i++) lagfx_a64_reshist("create", 1, 3000 + i, 1, 44, 8, 8, NULL);   /* ordinary lines until the 3000 byte cap is hit */
    lagfx_a64_reshist_summary(sum, sizeof sum);
    assert(strstr(sum, "reshist_dropped_cap=") && !strstr(sum, "reshist_dropped_cap=0 ") && strstr(sum, "reshist_watched_extra_bytes=0 "));   /* ordinary budget really exhausted, extra untouched */
    const long drop0 = strtol(strstr(sum, "reshist_dropped_cap=") + strlen("reshist_dropped_cap="), NULL, 10);
    struct stat st0; assert(stat(path, &st0) == 0); const long before = (long)st0.st_size;
    lagfx_a64_reshist("create", 1, 21, 5, 97, 800, 600, "watched_after_cap");
    for (int i = 0; i < 6; i++) lagfx_a64_reshist("sample", 1, 21, 5, 97, 800, 600, "n=%d", i);       /* watched: exempt from the per-key limit of 2, all 6 logged from the extra budget */
    lagfx_a64_reshist("create", 1, 23, 1, 44, 8, 8, "ordinary_after_cap");
    lagfx_a64_reshist_flush();
    lagfx_a64_reshist_summary(sum, sizeof sum);
    t = slurp(path);
    assert(strstr(t, "watched_after_cap") && !strstr(t, "ordinary_after_cap"));
    assert(strstr(sum, "reshist_watched_extra_bytes=") && !strstr(sum, "reshist_watched_extra_bytes=0 "));
    struct stat st1; assert(stat(path, &st1) == 0 && (long)st1.st_size > before && (long)st1.st_size <= 3000 + 2000 + 200);   /* growth bounded by cap + extra */
    /* extra budget exhausted: a watched line is then dropped and counted too */
    unsetenv("LAGFX_RES_HISTORY_PER_KEY");
    for (int i = 0; i < 40; i++) lagfx_a64_reshist("sample", 1, 21, 5, 97, 800, 600, "fill=%d", i);
    lagfx_a64_reshist_summary(sum, sizeof sum);
    lagfx_a64_reshist_flush();
    t = slurp(path);
    struct stat st2; assert(stat(path, &st2) == 0 && (long)st2.st_size <= 3000 + 2000 + 65536 + 200);   /* extra budget 2000 (+64 KiB reserved for summaries only) */
    assert(strstr(t, "rh_sum task=1 ref=21 gen=5 vkfmt=97 800x600"));   /* events beyond the extra budget were dropped, and the summary that explains them is in the file */
    lagfx_a64_reshist_summary(sum, sizeof sum);
    {   /* the ordinary key's drop (1) is already counted before this phase: watched drops after the extra budget must raise the count further */
        const char *dc = strstr(sum, "reshist_dropped_cap="); assert(dc);
        const long drop1 = strtol(dc + strlen("reshist_dropped_cap="), NULL, 10);
        assert(drop1 > drop0 + 1);
    }
    unsetenv("LAGFX_RES_HISTORY_WATCH_EXTRA"); unsetenv("LAGFX_RES_HISTORY_PER_KEY");
    unsetenv("LAGFX_RES_HISTORY_WATCH_SIG"); unsetenv("LAGFX_RES_HISTORY_MAX"); unsetenv("LAGFX_RES_HISTORY");
    lagfx_a64_reshist_reset(); unlink(path);
    puts("PASS: resource history: 128 key slots reserved for watched refs/signatures, ordinary keys stop at 384, drops counted");
}

static void test_reshist(void) {
    char path[128]; snprintf(path, sizeof path, "/tmp/lagfx-capunit-rh-%d.txt", (int)getpid());
    unlink(path);
    unsetenv("LAGFX_RES_HISTORY"); lagfx_a64_reshist_reset();
    char sum[300];
    lagfx_a64_reshist("create", 1, 107, 162, 44, 800, 600, "src=guest");           /* off: nothing happens, no file */
    assert(access(path, F_OK) != 0 && lagfx_a64_reshist_summary(sum, sizeof sum) > 0 && !strcmp(sum, "reshist=off"));
    setenv("LAGFX_RES_HISTORY", path, 1); setenv("LAGFX_RES_HISTORY_PER_KEY", "3", 1); setenv("LAGFX_RES_HISTORY_WATCH", "9,56", 1);
    lagfx_a64_reshist_reset();
    lagfx_a64_reshist_ctx(5, 74);
    lagfx_a64_reshist("create", 1, 107, 162, 44, 800, 600, "src=guest");
    lagfx_a64_reshist("att", 1, 107, 162, 44, 800, 600, "idx=%u", 0u);
    lagfx_a64_reshist("att", 1, 34, 184, 44, 82, 82, NULL);                         /* first event is not a create: its creation predates the trace */
    lagfx_a64_reshist("create", 1, 34, 190, 44, 82, 82, NULL);                      /* same (task, ref), other gen: recreated */
    for (int i = 0; i < 5; i++) lagfx_a64_reshist("sample", 1, 107, 162, 44, 800, 600, "n=%d", i);   /* key 107/162: 2 + 5 = 7 events, per-key budget 3 */
    lagfx_a64_reshist_ctx(6, 75);
    for (int i = 0; i < 6; i++) lagfx_a64_reshist(i ? "blit_dst" : "upload", 1, 56, 183, 44, 126, 30, NULL);   /* watched ref: exempt from the per-key budget */
    lagfx_a64_reshist("bogus", 1, 77, 1, 0, 0, 0, NULL);                              /* unknown event name -> "other" */
    lagfx_a64_reshist_flush();
    const char *t = slurp(path);
    const char *want[] = {
        "rh 1 create task=1 ref=107 gen=162 vkfmt=44 800x600 exec=5 pass=74 src=guest\n",
        "rh 2 att task=1 ref=107 gen=162 vkfmt=44 800x600 exec=5 pass=74 idx=0\n",
        "rh 3 att task=1 ref=34 gen=184 vkfmt=44 82x82 exec=5 pass=74 first=no_create\n",
        "rh 4 create task=1 ref=34 gen=190 vkfmt=44 82x82 exec=5 pass=74 gen_from=184\n",
        "rh 5 sample task=1 ref=107 gen=162 vkfmt=44 800x600 exec=5 pass=74 n=0\n",
        "rh 6 upload task=1 ref=56 gen=183 vkfmt=44 126x30 exec=6 pass=75 first=no_create\n",
        "rh 11 blit_dst task=1 ref=56 gen=183 vkfmt=44 126x30 exec=6 pass=75\n",
        "rh 12 other task=1 ref=77 gen=1 vkfmt=0 0x0 exec=6 pass=75 first=no_create\n",
        "rh_sum task=1 ref=107 gen=162 vkfmt=44 800x600 events=7 lines=3 create=1 att=1 sample=5\n",
    };
    const char *at = t;
    for (size_t i = 0; i < sizeof want / sizeof *want; i++) { const char *f = strstr(at, want[i]); if (!f) fprintf(stderr, "missing line %zu: %s\n--- got:\n%s", i, want[i], t); assert(f); at = f + 1; }
    assert(!strstr(t, "n=1\n") && !strstr(t, "n=4\n"));                             /* suppressed sample lines are not in the file ... */
    lagfx_a64_reshist_summary(sum, sizeof sum);                                     /* ... but counted */
    assert(strstr(sum, "reshist_lines=13 ") && strstr(sum, "reshist_keys=5 ") && strstr(sum, "reshist_suppressed=4 ") && strstr(sum, "reshist_gen_changes=1 ") && strstr(sum, "reshist_no_create_keys=3") && strstr(sum, "reshist_dropped_cap=0 "));
    /* byte cap: a tiny budget drops lines and counts them, the file stays bounded */
    unlink(path); setenv("LAGFX_RES_HISTORY_MAX", "300", 1); lagfx_a64_reshist_reset();
    for (uint32_t i = 0; i < 20; i++) lagfx_a64_reshist("create", 1, 200 + i, 1, 44, 8, 8, NULL);
    lagfx_a64_reshist_summary(sum, sizeof sum);
    struct stat st; assert(stat(path, &st) == 0 && st.st_size <= 300 + 120 && st.st_size > 100);
    assert(strstr(sum, "reshist_dropped_cap=") && !strstr(sum, "reshist_dropped_cap=0 "));
    unsetenv("LAGFX_RES_HISTORY_MAX"); unsetenv("LAGFX_RES_HISTORY_PER_KEY"); unsetenv("LAGFX_RES_HISTORY_WATCH"); unsetenv("LAGFX_RES_HISTORY");
    lagfx_a64_reshist_reset(); unlink(path);
    puts("PASS: resource history: create / gen_from / first=no_create tags, per-key budget + watch exemption, rh_sum counts, byte cap, off by default");
}

static void test_census_st_surr(void) {
    unsetenv("LAGFX_RES_HISTORY");
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    p->diag2.exec.fmt.st_surr = 7; p->diag2.exec.fmt.img_created = 9; p->diag2.exec.fmt.img_trimmed = 3;
    char cl[1100];   /* diag.c prints the census through a 1100 byte buffer: the line must fit */
    int n = lagfx_a64_exec_census_line(p, cl, sizeof cl);
    assert(n > 0 && (size_t)n < sizeof cl);
    assert(strstr(cl, " st_surr=7 img_created=9 img_trimmed=3 reshist=off cap_skipped_cap="));
    free(p);
    printf("census line length %d of 1100\n", n);
    puts("PASS: census: st_surr / img_created / img_trimmed are printed, line fits the 1100 byte buffer");
}

static void test_coord_record(void) {
    /* one focus/named-style pass with a fractional-free viewport and a scissor that sticks out of the 16x16 target: the draw's coordinate line holds the guest values AND what Vulkan got */
    setenv("LAGFX_ARM64_DUMP_FOCUS", "16x16", 1);
    fresh_dir(); cap_env(NULL, NULL, NULL);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_scissor(3, 4, 20, 5); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); exec(p, 1, cb_finish(), true);
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    const char *ix = slurp(path), *cl = strstr(ix, "cap_draw_coord");
    assert(cl);
    const char *tail = strstr(cl, "guest_vp_set=");
    assert(tail && !strncmp(tail, "guest_vp_set=1 guest_vp=0,0,16,16 guest_sc_set=1 guest_sc=3,4,20,5 vk_status=0 vk_vp=0,16,16,-16,0,1 vk_sc=3,4,13,5", 110));
    assert(strstr(cl, "rt=16x16") && strstr(cl, "mono_ms="));
    free(p); cap_env_off(); unsetenv("LAGFX_ARM64_DUMP_FOCUS");
    puts("PASS: coordinate record: guest viewport / scissor, Vulkan viewport / scissor (clamped, y-flipped), target size, monotonic stamp, per draw");
}
static int count_str(const char *h, const char *n) { int c = 0; for (const char *q = h; (q = strstr(q, n)); q += strlen(n)) c++; return c; }
static void test_coord_lite(void) {
    /* product path: the ordinary data cap lets ONE draw through; the other draws of the exec are not selected, yet each distinct geometry still gets a coordinate-lite record, a repeat is merged,
       and the record count is bounded (the FIRST records are kept) */
    setenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE", "0", 1);
    fresh_dir(); cap_env(NULL, NULL, NULL);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
    cb_scissor(1, 2, 3, 4); cb_draw(0, 3); cb_draw(0, 3); cb_scissor(5, 6, 7, 2); cb_draw(0, 3); cb_scissor(0, 0, 8, 8); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    lagfx_a64_capture_end_run(p, "test");
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    const char *ix = slurp(path);
    assert(count_str(ix, "cap_draw_coord ") <= 1);                                                       /* only the one selected draw has the full coordinate line */
    assert(count_str(ix, "cap_coord_lite seq=") == 3);                                                   /* four draws, three geometries: the repeat is merged */
    assert(strstr(ix, "cap_coord_lite seq=1 repeat=2 ") && strstr(ix, "guest_sc=1,2,3,4"));            /* draws 1 and 2 share a scissor */
    assert(strstr(ix, "guest_sc=5,6,7,2") && strstr(ix, "guest_sc=0,0,8,8") && strstr(ix, "mono_ms="));
    assert(strstr(ix, "cap_coord_lite_summary draws_seen=4 records=3 merged_into_previous=1 dropped_after_max=0 first_dropped_mono_ms=0"));
    free(p); cap_env_off();
    /* bounded: max 2 records keep the FIRST two, count what is lost */
    setenv("LAGFX_ARM64_DUMP_COORD_MAX", "2", 1);
    fresh_dir(); cap_env(NULL, NULL, NULL);
    p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
    cb_scissor(1, 2, 3, 4); cb_draw(0, 3); cb_scissor(5, 6, 7, 2); cb_draw(0, 3); cb_scissor(0, 0, 8, 8); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    lagfx_a64_capture_end_run(p, "test");
    snprintf(path, sizeof path, "%s/index.txt", g_dir); ix = slurp(path);
    assert(count_str(ix, "cap_coord_lite seq=") == 2 && strstr(ix, "guest_sc=1,2,3,4") && strstr(ix, "guest_sc=5,6,7,2") && !strstr(ix, "guest_sc=0,0,8,8"));
    assert(strstr(ix, "cap_coord_lite_summary draws_seen=3 records=2 merged_into_previous=0 dropped_after_max=1 "));
    assert(strstr(ix, "first_dropped_seq=3 max=2"));
    free(p); cap_env_off();
    /* merge key: the same geometry in a DIFFERENT pass (and render target) must not merge into one record */
    unsetenv("LAGFX_ARM64_DUMP_COORD_MAX");
    g_res_tex2 = true;
    fresh_dir(); cap_env(NULL, NULL, NULL);
    p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    for (int k = 0; k < 2; k++) { cb_reset(); cb_pass(k == 0 ? REF_TEX : REF_TEX2, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_scissor(1, 2, 3, 4); cb_draw(0, 3); cb_draw(0, 3); exec(p, 1, cb_finish(), true); }
    lagfx_a64_capture_end_run(p, "test");
    snprintf(path, sizeof path, "%s/index.txt", g_dir); ix = slurp(path);
    assert(count_str(ix, "cap_coord_lite seq=") == 2 && strstr(ix, "repeat=2 ") && strstr(ix, "pass=1 ") && strstr(ix, "pass=2 "));
    assert(strstr(ix, "rt_ref=") && strstr(ix, "pipe="));
    free(p); cap_env_off(); g_res_tex2 = false;
    /* merge key: two PIPELINES in the same pass with the same geometry must not merge either */
    fresh_dir(); cap_env(NULL, NULL, NULL);
    p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_scissor(1, 2, 3, 4); cb_draw(0, 3); cb_pipeline(REF_PIPE2); cb_draw(0, 3); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    lagfx_a64_capture_end_run(p, "test");
    snprintf(path, sizeof path, "%s/index.txt", g_dir); ix = slurp(path);
    assert(count_str(ix, "cap_coord_lite seq=") == 2 && strstr(ix, "pipe=3 ") && strstr(ix, "pipe=7 ") && strstr(ix, "repeat=2 "));
    free(p); cap_env_off();
    /* off */
    unsetenv("LAGFX_ARM64_DUMP_COORD_MAX");
    puts("PASS: coordinate-lite: a record for draws the data capture did not select, repeats merged, the first records kept under the bound, totals counted");
    unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS"); unsetenv("LAGFX_ARM64_DUMP_FOCUS"); unsetenv("LAGFX_ARM64_DUMP_COMPOSITE");
}
static void test_composite_budgets(void) {
    /* product path: ordinary total byte cap 1 KiB (exhausted by the first pass), composite pass cap 1 */
    setenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1);
    setenv("LAGFX_ARM64_DUMP_COMPOSITE", "16x16", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS", "16x16", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE_PASSES", "1", 1);
    g_res_tex2 = true;
    fresh_dir(); cap_env(NULL, NULL, "1024");
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    for (int k = 0; k < 3; k++) { cb_reset(); cb_pass(k == 0 ? REF_TEX : REF_TEX2, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); exec(p, 1, cb_finish(), true); }
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->npasses == 2 && c->ndraws == 2);                                   /* pass 1 ordinary, pass 2 composite; pass 3 (a second composite) refused by the pass cap */
    const lagfx_cap_buf_t *vb0 = lagfx_cap_find_buf(c, c->draws[0].vtx_buf), *vb1 = lagfx_cap_find_buf(c, c->draws[1].vtx_buf);
    assert(vb0 && vb0->blob == 0);                                                    /* the ordinary total cap refused the 16 KiB vertex buffer */
    assert(vb1 && vb1->blob != 0 && vb1->len == 0x4000);                              /* the composite pass still got its vertex blob: its budget is not the ordinary one */
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    const char *ix = slurp(path);
    assert(strstr(ix, "cap_composite passes_selected=1 dropped_no_dependency=1 dropped_budget=1"));
    assert(strstr(ix, "cap_draw_coord draw=") );
    lagfx_cap_free(c); free(p); cap_env_off(); g_res_tex2 = false;
    unsetenv("LAGFX_ARM64_DUMP_COMPOSITE"); unsetenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS"); unsetenv("LAGFX_ARM64_DUMP_COMPOSITE_PASSES"); unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS"); unsetenv("LAGFX_ARM64_DUMP_FOCUS");
    puts("PASS: composite budgets: vertex blob written past the exhausted ordinary byte cap, pass cap refuses the next composite candidate and counts it");
}
static void test_composite_dependency_match(void) {
    /* the product match function: same-size different targets, a full-screen draw that samples nothing, Ref reuse with another Generation, other bindings */
    lagfx_a64_obj_t prod = { .kind = LAGFX_A64_TEXTURE, .task = 1, .ref = 7, .gen = 3 }, other = prod, reuse = prod, buf = prod;
    other.ref = 8; reuse.gen = 4; buf.kind = LAGFX_A64_BUFFER;
    lagfx_a64_cap_test_comp_dep_set(1, 7, 3, 12);
    lagfx_a64_cap_bind_in_t b[3]; uint32_t mask = 99;
    memset(b, 0, sizeof b);
    b[0].kind = LAGFX_A64_BIND_IMAGE; b[0].obj = &prod; b[0].binding = 5;
    assert(lagfx_a64_cap_test_comp_match(1, b, 1, &mask) == 1 && mask == 1u);                       /* samples the producer's target, same generation */
    b[0].obj = &other;
    assert(lagfx_a64_cap_test_comp_match(1, b, 1, &mask) == 0);                                      /* same size, other target: no dependency */
    assert(lagfx_a64_cap_test_comp_match(1, b, 0, &mask) == 0);                                      /* full-screen draw sampling nothing */
    b[0].obj = &reuse;
    assert(lagfx_a64_cap_test_comp_match(1, b, 1, &mask) == 1 && mask == 0u);                       /* Ref reused, Generation changed: found, flagged as not the producer's generation */
    b[0].obj = &prod;
    assert(lagfx_a64_cap_test_comp_match(2, b, 1, &mask) == 0);                                      /* other task */
    b[0].kind = LAGFX_A64_BIND_SAMPLER;
    assert(lagfx_a64_cap_test_comp_match(1, b, 1, &mask) == 0); b[0].kind = LAGFX_A64_BIND_IMAGE;   /* a sampler binding is not a texture read */
    b[0].obj = &buf;
    assert(lagfx_a64_cap_test_comp_match(1, b, 1, &mask) == 0);                                      /* a buffer with the same ref number */
    b[1] = b[0]; b[1].obj = &prod; b[1].binding = 9; b[0].obj = &other;
    assert(lagfx_a64_cap_test_comp_match(1, b, 2, &mask) == 1 && mask == 1u);                       /* one of two bindings */
    puts("PASS: composite dependency match: ref + task + generation, same-size other target, no-sampling draw, ref reuse, kinds");
}
static void test_composite_pass(void) {
    /* ordinary draw cap 1, no focus: pass 1 (REF_TEX, a dependency-size target) records the one ordinary draw. Pass 2 renders REF_TEX2 at the composite size after it
     * (no ordinary budget left) -> selected by the resource relation, own budget. A composite-size pass BEFORE any dependency target is refused and counted. */
    setenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1);
    setenv("LAGFX_ARM64_DUMP_COMPOSITE", "32x32", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS", "16x16", 1);
    g_res_tex2 = true;
    fresh_dir(); cap_env(NULL, NULL, NULL);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); exec(p, 1, cb_finish(), true);
    cb_reset(); cb_pass(REF_TEX2, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); exec(p, 1, cb_finish(), true);
    assert(p->diag2.exec.pipe.cap_draws == 1);                                       /* composite size 32x32 does not match the 16x16 target: pass 2 lost the ordinary budget */
    free(p); cap_env_off(); setenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1);
    setenv("LAGFX_ARM64_DUMP_COMPOSITE", "16x16", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS", "16x16", 1);
    fresh_dir(); cap_env(NULL, NULL, NULL);
    p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); exec(p, 1, cb_finish(), true);   /* no dependency yet: refused, then becomes one */
    cb_reset(); cb_pass(REF_TEX2, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); exec(p, 1, cb_finish(), true);   /* composite */
    assert(p->diag2.exec.pipe.cap_draws == 2 && p->diag2.exec.pipe.cap_passes == 2);
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    const char *ix = slurp(path);
    assert(strstr(ix, "cap_composite passes_selected=1 dropped_no_dependency=1 dropped_budget=0 dependency_targets_seen=1"));
    assert(strstr(ix, "cap_pass_named pass=2 predicted=2 match=1"));
    free(p); cap_env_off(); g_res_tex2 = false;
    unsetenv("LAGFX_ARM64_DUMP_COMPOSITE"); unsetenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS"); unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS"); unsetenv("LAGFX_ARM64_DUMP_FOCUS");
    puts("PASS: composite pass: selected after a dependency-size target from its own budget, refused (and counted) before one, off switch");
}
static void test_composite_default_dependency_sizes(void) {
    /* Why the composite selector selected nothing in the device run /tmp/q1 (selected=0 dropped_no_dependency=N dependency_targets_seen=0): composite_decide takes a composite-size pass only after a render
     * target of a DEPENDENCY size (LAGFX_ARM64_DUMP_COMPOSITE_DEPS, default 800x600,1600x1200) was seen. Here the composite size matches every pass (16x16) but no target has a default dependency size,
     * as in the run (its targets: 1920x1080, 960x540, 1224x804, 242x137, 2184x1344 ...): every pass is refused and counted as dropped_no_dependency, dependency_targets_seen stays 0. */
    setenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1);
    setenv("LAGFX_ARM64_DUMP_COMPOSITE", "16x16", 1); unsetenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS");
    g_res_tex2 = true;
    fresh_dir(); cap_env(NULL, NULL, NULL);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    for (int k = 0; k < 3; k++) { cb_reset(); cb_pass(k & 1 ? REF_TEX2 : REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); exec(p, 1, cb_finish(), true); }
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    const char *ix = slurp(path);
    assert(strstr(ix, "cap_composite passes_selected=0 dropped_no_dependency=3 dropped_budget=0 dependency_targets_seen=0"));
    free(p); cap_env_off(); g_res_tex2 = false;
    unsetenv("LAGFX_ARM64_DUMP_COMPOSITE"); unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS"); unsetenv("LAGFX_ARM64_DUMP_FOCUS");
    puts("PASS: composite selector with the default dependency sizes and no such target: selected=0 dropped_no_dependency=N dependency_targets_seen=0");
}
static void test_named_pass(void) {
    /* ordinary draw cap 1 + total cap 1024 B + no focus: pass 1 is recorded, pass 2 would not be. LAGFX_ARM64_DUMP_PASS=2 gives pass 2 its own budget (draws and blob bytes) */
    setenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", "1", 1); setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1);
    fresh_dir(); cap_env(NULL, NULL, "1024");
    lagfx_protocol_t *p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 1);                                      /* baseline: no named pass */
    free(p);
    setenv("LAGFX_ARM64_DUMP_PASS", "2", 1);
    fresh_dir(); cap_env(NULL, NULL, "1024");
    p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 2 && p->diag2.exec.pipe.cap_passes == 2);
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->npasses == 2 && c->ndraws == 2 && c->natts == 2);
    const lagfx_cap_buf_t *vb0 = lagfx_cap_find_buf(c, c->draws[0].vtx_buf), *vb1 = lagfx_cap_find_buf(c, c->draws[1].vtx_buf);
    assert(vb0 && vb0->blob == 0);                                                  /* pass 1: vertex buffer (16 KiB) refused by the 1 KiB total cap */
    assert(vb1 && vb1->blob != 0 && vb1->len == 0x4000);                            /* pass 2 (named): written */
    size_t n; uint8_t *vd = lagfx_cap_read_blob(c, vb1->blob, &n);
    const float v[8] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f, 0.0f, 0.0f };      /* the guest bytes the test wrote */
    assert(vd && n == 0x4000 && !memcmp(vd, v, sizeof v)); free(vd);
    const lagfx_cap_img_t *pre = lagfx_cap_find_img(c, c->atts[1].pre), *post = lagfx_cap_find_img(c, c->atts[1].post);
    assert(pre && pre->blob && post && post->blob);                                 /* ref107-style pre / post snapshots of the named pass */
    uint8_t *pd = lagfx_cap_read_blob(c, post->blob, &n);
    assert(pd && n == RT_W * RT_H * 4u && px(pd, 8, 8) == RED); free(pd);
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    assert(strstr(slurp(path), "cap_pass_named pass=2 predicted=2 match=1 process_pass=2"));
    lagfx_cap_free(c); free(p);
    /* the id list is ANDed with nothing: a list that names no pass changes nothing */
    setenv("LAGFX_ARM64_DUMP_PASS", "7,p9", 1);
    fresh_dir(); cap_env(NULL, NULL, "1024");
    p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 1);
    free(p);
    /* pN names the process-wide pass number */
    setenv("LAGFX_ARM64_DUMP_PASS", "p2", 1);
    fresh_dir(); cap_env(NULL, NULL, "1024");
    p = two_execs();
    assert(p->diag2.exec.pipe.cap_draws == 2);
    free(p);
    unsetenv("LAGFX_ARM64_DUMP_PASS"); unsetenv("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS"); unsetenv("LAGFX_ARM64_DUMP_FOCUS");
    cap_env_off();
    puts("PASS: named pass (LAGFX_ARM64_DUMP_PASS): own draw + byte budget past the exhausted ordinary window, vertex blob / pre / post written, id prediction, pN form");
}

static void test_reshist_with_capture(void) {
    char path[128]; snprintf(path, sizeof path, "/tmp/lagfx-capunit-rhc-%d.txt", (int)getpid());
    unlink(path);
    setenv("LAGFX_RES_HISTORY", path, 1);
    fresh_dir(); cap_env(NULL, NULL, NULL);          /* fresh_dir resets the capture state and the history */
    lagfx_protocol_t *p = two_execs();
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->natts == 2);
    const uint64_t gen = c->atts[0].gen;              /* the mirror object's generation as the capture index records it */
    char want[2][200];
    snprintf(want[0], sizeof want[0], "task=1 ref=%u gen=%llu vkfmt=44 16x16 exec=1 pass=1 idx=0 of=2 captured=1 named=0\n", REF_TEX, (unsigned long long)gen);
    snprintf(want[1], sizeof want[1], "task=1 ref=%u gen=%llu vkfmt=44 16x16 exec=2 pass=2 idx=0 of=2 captured=1 named=0\n", REF_TEX, (unsigned long long)gen);
    const char *t = slurp(path);
    const char *a = strstr(t, " att "), *b = a ? strstr(a + 1, want[1]) : NULL;
    assert(a && strstr(a, want[0]) && b);
    /* the real create hook (arm64_resources.c) now records the object's creation BEFORE its first attachment use: the key is not tagged first=no_create any more */
    const char *cr = strstr(t, " create task=1 ref=");
    assert(cr && cr < a);
    assert(!strstr(t, "first=no_create"));
    assert(strstr(t, "att_load task=1") && strstr(t, "slot=0 load=2 clear=0,1,0,1\n") && strstr(t, "slot=0 load=1 clear=0,1,0,1\n"));
    lagfx_cap_free(c); free(p);
    unsetenv("LAGFX_RES_HISTORY"); cap_env_off(); unlink(path);
    puts("PASS: resource history wired into the capture: att / att_load events carry exec, pass, gen, format, size, load action");
}


/* ---- asynchronous writer (LAGFX_CAPTURE_ASYNC=1): equivalence with the synchronous writer, lifetime, saturation, failure injection, hold accounting.
 * Scope: host only (lavapipe). The sync run of the same two execs is the independent expected value: the async output must equal it byte for byte. ---- */
static char g_norm_s[262144], g_norm_a[262144];
/* index.txt reduced to the cap_* lines of the run, without the run id (it differs per run). cap_window is cumulative and written after every exec: with the async writer the intermediate ones depend
 * on how far the recorder ran ahead (execs_begun / in_flight), only the LAST one is the final state, and only that one is compared. */
static void norm_index(char *out, size_t cap) {
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    FILE *f = fopen(path, "r"); size_t o = 0; out[0] = 0;
    char l[8192], last_win[8192]; last_win[0] = 0;
    while (f && fgets(l, sizeof l, f)) {
        if (strncmp(l, "cap_", 4) || !strncmp(l, "cap_run", 7)) continue;
        char *r = strstr(l, "run_id="); if (r) { char *e = r; while (*e && *e != ' ' && *e != '\n') e++; memmove(r, e, strlen(e) + 1); }
        if (!strncmp(l, "cap_coord_lite", 14)) continue;   /* clock readings and the exec after which a record is written differ between the sync and the async writer; test_coord_lite checks their content */
        { char *m = strstr(l, " mono_ms="); if (m) { char *e = m + 1; while (*e && *e != ' ' && *e != '\n') e++; memmove(m, e, strlen(e) + 1); } }   /* a clock reading differs between two runs of the same sequence */
        if (!strncmp(l, "cap_window ", 11)) { snprintf(last_win, sizeof last_win, "%s", l); continue; }
        size_t n = strlen(l); if (o + n < cap) memcpy(out + o, l, n + 1), o += n;
    }
    size_t n = strlen(last_win); if (n && o + n < cap) memcpy(out + o, last_win, n + 1);
    if (f) fclose(f);
}
static int count_cap_files(void) {
    char cmd[400]; snprintf(cmd, sizeof cmd, "ls %s | grep -c '^cap_'", g_dir);
    FILE *f = popen(cmd, "r"); int n = -1; if (f) { if (fscanf(f, "%d", &n) != 1) n = -1; pclose(f); }
    return n;
}
static uint64_t cap_sum(const lagfx_hold_stats_t *h, int role) { uint64_t t = 0; for (int i = 0; i < LAGFX_CAPSUB_COUNT; i++) t += h->cap_ns[role][i]; return t; }
static void async_env_off(void) { unsetenv("LAGFX_CAPTURE_ASYNC"); unsetenv("LAGFX_CAPTURE_ASYNC_MAX_JOBS"); unsetenv("LAGFX_CAPTURE_ASYNC_MAX_BYTES"); unsetenv("LAGFX_CAPTURE_ASYNC_MAX_EXEC_BYTES"); unsetenv("LAGFX_CAPTURE_ASYNC_FLUSH_MS"); unsetenv("LAGFX_ARM64_DUMP_DATA_DRAWS"); lagfx_a64_capture_test_pause_worker(0); lagfx_a64_capture_test_poison_source(0); lagfx_a64_capture_test_fail_writes(0); }
static void read_final(lagfx_protocol_t *p, uint8_t *rb, size_t n) { uint32_t w, h; assert(lagfx_a64_exec_readback_texture(p, lagfx_protocol_find_task(p, 1), REF_TEX, rb, n, &w, &h)); }

static uint8_t g_rb_s[RT_W * RT_H * 4], g_rb_a[RT_W * RT_H * 4];
static __typeof__(((lagfx_protocol_t *)0)->diag2.exec.pipe) g_q_s;
static lagfx_hold_stats_t g_h_s;
static int g_files_s;

static void sync_baseline(void) {
    async_env_off();
    fresh_dir(); cap_env(NULL, NULL, NULL);
    lagfx_hold_reset();
    lagfx_protocol_t *p = two_execs();
    lagfx_a64_capture_flush(p, 1000);
    norm_index(g_norm_s, sizeof g_norm_s);
    g_q_s = p->diag2.exec.pipe;
    lagfx_hold_get(&g_h_s);
    read_final(p, g_rb_s, sizeof g_rb_s);
    g_files_s = count_cap_files();
    free(p);
    cap_env_off();
}

static void test_async_equivalence(void) {
    sync_baseline();
    assert(strstr(g_norm_s, "cap_pass") && strstr(g_norm_s, "cap_window") && g_files_s > 4);
    /* sync accounting: everything happened on the lock thread, the byte counter of the file writes equals what the capture counted as written */
    assert(g_h_s.cap_n[0][LAGFX_CAPSUB_HASH] > 0 && g_h_s.cap_n[0][LAGFX_CAPSUB_BLOB_IO] > 0 && g_h_s.cap_n[0][LAGFX_CAPSUB_PNG] > 0 && g_h_s.cap_n[0][LAGFX_CAPSUB_INDEX] > 0 && g_h_s.cap_n[0][LAGFX_CAPSUB_FREE] == 2);
    assert(g_h_s.cap_bytes[0][LAGFX_CAPSUB_BLOB_IO] == g_q_s.cap_bytes && g_q_s.cap_bytes > 0);
    assert(cap_sum(&g_h_s, 1) == 0 && g_h_s.capq[LAGFX_CAPQ_SUBMITTED] == 0);
    assert(cap_sum(&g_h_s, 0) > 0 && cap_sum(&g_h_s, 0) <= g_h_s.ph[LAGFX_HOLD_F_HOOK].total_ns && g_h_s.ph[LAGFX_HOLD_F_HOOK].n == 2);   /* the sub-phases sum to the part of f_hook that ran in on_finish */

    async_env_off();
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1);
    lagfx_hold_reset();
    lagfx_protocol_t *p = two_execs();
    assert(p->diag2.exec.run.draws == 2);
    assert(lagfx_a64_capture_flush(p, 20000));
    norm_index(g_norm_a, sizeof g_norm_a);
    if (strcmp(g_norm_s, g_norm_a)) { FILE *d = fopen("/tmp/agentE4/norm_s.txt", "w"); fputs(g_norm_s, d); fclose(d); d = fopen("/tmp/agentE4/norm_a.txt", "w"); fputs(g_norm_a, d); fclose(d); }
    assert(!strcmp(g_norm_s, g_norm_a));                                   /* same ids, same order, same blob names (= content hashes), same window line */
    assert(count_cap_files() == g_files_s);
    __typeof__(p->diag2.exec.pipe) *Q = &p->diag2.exec.pipe;
    assert(Q->cap_draws == g_q_s.cap_draws && Q->cap_passes == g_q_s.cap_passes && Q->cap_snaps == g_q_s.cap_snaps && Q->cap_bytes == g_q_s.cap_bytes && Q->cap_blobs_dedup == g_q_s.cap_blobs_dedup
           && Q->cap_truncated == g_q_s.cap_truncated && Q->cap_skipped_cap == g_q_s.cap_skipped_cap && Q->cap_failed == g_q_s.cap_failed);
    read_final(p, g_rb_a, sizeof g_rb_a);
    assert(!memcmp(g_rb_s, g_rb_a, sizeof g_rb_a) && px(g_rb_a, 8, 8) == RED);   /* the guest-visible result of the execs is the same */
    lagfx_hold_stats_t h; lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_SUBMITTED] == 2 && h.capq[LAGFX_CAPQ_DONE] == 2 && h.capq[LAGFX_CAPQ_DROP_BYTES] + h.capq[LAGFX_CAPQ_DROP_JOBS] + h.capq[LAGFX_CAPQ_DROP_OTHER] + h.capq[LAGFX_CAPQ_FAIL] == 0);
    /* the lock thread did only the hand-off: copies + queue, no hashing / file / png / index work; the worker did all of it, and wrote the same bytes */
    assert(h.cap_n[0][LAGFX_CAPSUB_COPY] == 2 && h.cap_bytes[0][LAGFX_CAPSUB_COPY] > 0 && h.cap_n[0][LAGFX_CAPSUB_QUEUE] > 0);
    assert(h.cap_n[0][LAGFX_CAPSUB_HASH] == 0 && h.cap_n[0][LAGFX_CAPSUB_BLOB_IO] == 0 && h.cap_n[0][LAGFX_CAPSUB_PNG] == 0 && h.cap_n[0][LAGFX_CAPSUB_INDEX] == 0 && h.cap_n[0][LAGFX_CAPSUB_FOCUS] == 0);
    assert(h.cap_bytes[1][LAGFX_CAPSUB_BLOB_IO] == Q->cap_bytes && h.cap_n[1][LAGFX_CAPSUB_HASH] > 0 && h.cap_n[1][LAGFX_CAPSUB_FREE] == 2);
    assert(cap_sum(&h, 0) <= h.ph[LAGFX_HOLD_F_HOOK].total_ns);
    if (getenv("LAGFX_TEST_PRINT_HOLD")) {   /* before / after of the accounting on the replayed scenario (two execs, 16x16 targets: shape only, not a timing claim) */
        char ln[4096]; lagfx_hold_stats_t z; memset(&z, 0, sizeof z);
        lagfx_hold_format(ln, sizeof ln, &g_h_s, &z, 0.0); printf("HOLD-SYNC : %s\n", strstr(ln, " slow_lines="));
        lagfx_hold_format(ln, sizeof ln, &h, &z, 0.0); printf("HOLD-ASYNC: %s\n", strstr(ln, " slow_lines="));
        printf("HOLD-SYNC  f_hook n=%llu ms=%.3f | HOLD-ASYNC f_hook n=%llu ms=%.3f\n", (unsigned long long)g_h_s.ph[LAGFX_HOLD_F_HOOK].n, (double)g_h_s.ph[LAGFX_HOLD_F_HOOK].total_ns / 1e6, (unsigned long long)h.ph[LAGFX_HOLD_F_HOOK].n, (double)h.ph[LAGFX_HOLD_F_HOOK].total_ns / 1e6);
    }
    free(p);
    async_env_off(); cap_env_off();
    puts("PASS: async capture == sync capture (index, blob names, counters, guest-visible result); lock thread only copies + queues");
}

/* The queue cannot drain while the source is destroyed and recreated; the written capture still equals the baseline taken from the live source. The original staging bytes are overwritten after the
 * copy (poison seam), the protocol object is freed, the guest pages and objects rebuilt with different content: nothing the worker writes may come from any of that. */
static void test_async_lifetime(void) {
    sync_baseline();
    async_env_off();
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1);
    lagfx_a64_capture_test_pause_worker(1);
    lagfx_a64_capture_test_poison_source(1);
    lagfx_protocol_t *p = two_execs();
    lagfx_hold_stats_t h; lagfx_hold_get(&h);
    assert(!lagfx_a64_capture_flush(NULL, 50));                            /* still queued: the worker is held */
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    norm_index(g_norm_a, sizeof g_norm_a);
    assert(!strstr(g_norm_a, "cap_pass"));                                 /* nothing written yet: the VM ran both execs without the writer */
    /* destroy the source: free the protocol object (its object table, task, exec state), refill the guest memory with other bytes, build new objects */
    free(p);
    memset(g_mem, 0xA5, MEM_SIZE);
    lagfx_protocol_t *p2 = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p2, 1);
    build_objects();
    memset(g_mem + DATA_PFN0 * 4096u, 0x77, 8 * 4096u);
    lagfx_a64_capture_test_pause_worker(0);
    assert(lagfx_a64_capture_flush(NULL, 20000));
    norm_index(g_norm_a, sizeof g_norm_a);
    assert(!strcmp(g_norm_s, g_norm_a));                                   /* identical to what the live source produced */
    assert(count_cap_files() == g_files_s);
    /* and the blob bytes are the real ones (the red post image), read through the loader */
    const char *err = NULL;
    lagfx_cap_t *c = lagfx_cap_load(g_dir, &err);
    assert(c && c->npasses == 2);
    size_t n; const lagfx_cap_img_t *post0 = lagfx_cap_find_img(c, c->atts[0].post);
    uint8_t *post = lagfx_cap_read_blob(c, post0->blob, &n);
    assert(post && n == RT_W * RT_H * 4u && px(post, 8, 8) == RED);
    free(post); lagfx_cap_free(c);
    free(p2);
    async_env_off(); cap_env_off();
    puts("PASS: async capture lifetime (source freed / recreated / poisoned while queued: written data == data of the live source)");
}

static void test_async_priority(void) {
    /* job cap 1, worker held: exec 1 (ordinary) fills the queue; exec 2 carries a composite pass: refused by the ordinary admission, taken from the priority reserve; exec 3 (ordinary) is dropped */
    async_env_off();
    setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE", "16x16", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS", "16x16", 1);
    g_res_tex2 = true;
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1); setenv("LAGFX_CAPTURE_ASYNC_MAX_JOBS", "1", 1); setenv("LAGFX_CAPTURE_ASYNC_PRIO_JOBS", "1", 1);
    lagfx_a64_capture_test_pause_worker(1);
    lagfx_hold_reset();
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    for (int k = 0; k < 3; k++) { cb_reset(); cb_pass(k == 1 ? REF_TEX2 : REF_TEX, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); exec(p, 1, cb_finish(), true); }
    lagfx_hold_stats_t h; lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_SUBMITTED] == 2 && h.capq[LAGFX_CAPQ_PRIO_ADMITTED] == 1 && h.capq[LAGFX_CAPQ_PRIO_DROPPED] == 0 && h.capq[LAGFX_CAPQ_DROP_JOBS] == 1);
    lagfx_a64_capture_test_pause_worker(0);
    assert(lagfx_a64_capture_flush(p, 20000));
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    assert(c && c->npasses == 2 && c->ndraws == 2);                                 /* exec 1 and the composite exec 2 were written; the ordinary exec 3 was the one dropped */
    lagfx_cap_free(c); free(p);
    /* reserve exhausted: two composite execs behind a full queue, reserve of 1 job: the second important exec is dropped AND counted as such */
    async_env_off(); cap_env_off();
    setenv("LAGFX_ARM64_DUMP_FOCUS", "0", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE", "16x16", 1); setenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS", "16x16", 1);
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1); setenv("LAGFX_CAPTURE_ASYNC_MAX_JOBS", "1", 1); setenv("LAGFX_CAPTURE_ASYNC_PRIO_JOBS", "1", 1);
    lagfx_a64_capture_test_pause_worker(1);
    lagfx_hold_reset();
    p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects(); lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    for (int k = 0; k < 4; k++) { cb_reset(); cb_pass(k == 0 ? REF_TEX : REF_TEX2, 2, G4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); exec(p, 1, cb_finish(), true); }
    lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_SUBMITTED] == 2 && h.capq[LAGFX_CAPQ_PRIO_ADMITTED] == 1 && h.capq[LAGFX_CAPQ_PRIO_DROPPED] >= 1);
    lagfx_a64_capture_test_pause_worker(0);
    assert(lagfx_a64_capture_flush(p, 20000));
    free(p); async_env_off(); cap_env_off(); g_res_tex2 = false;
    unsetenv("LAGFX_ARM64_DUMP_COMPOSITE"); unsetenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS"); unsetenv("LAGFX_ARM64_DUMP_FOCUS"); unsetenv("LAGFX_CAPTURE_ASYNC_PRIO_JOBS");
    puts("PASS: async capture priority: a composite exec is admitted from the bounded reserve past a full queue, ordinary execs are dropped, an exhausted reserve is counted");
}

static void test_async_saturation(void) {
    sync_baseline();
    /* job cap 1 with a held worker: exec 1 is queued, exec 2 is dropped and counted; the VM result is the same */
    async_env_off();
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1); setenv("LAGFX_CAPTURE_ASYNC_MAX_JOBS", "1", 1);
    lagfx_a64_capture_test_pause_worker(1);
    lagfx_hold_reset();
    uint64_t t0 = lagfx_hold_now_ns();
    lagfx_protocol_t *p = two_execs();
    uint64_t dt = lagfx_hold_now_ns() - t0;
    assert(dt < 20ull * 1000000000ull);                                    /* never waited for the held worker (a hang would hit the test timeout first) */
    assert(p->diag2.exec.run.draws == 2);
    read_final(p, g_rb_a, sizeof g_rb_a);
    assert(!memcmp(g_rb_s, g_rb_a, sizeof g_rb_a));
    lagfx_hold_stats_t h; lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_SUBMITTED] == 1 && h.capq[LAGFX_CAPQ_DROP_JOBS] == 1 && h.capq[LAGFX_CAPQ_DROP_BYTES] == 0);
    lagfx_a64_capture_test_pause_worker(0);
    assert(lagfx_a64_capture_flush(p, 20000));
    norm_index(g_norm_a, sizeof g_norm_a);
    assert(strstr(g_norm_a, "execs_dropped=1") && strstr(g_norm_a, "execs_in_flight=0") && strstr(g_norm_a, "execs_done=1"));
    const char *err = NULL; lagfx_cap_t *c = lagfx_cap_load(g_dir, &err);
    assert(c && c->npasses == 1 && c->ndraws == 1);                        /* only exec 1 was written */
    lagfx_cap_free(c);
    lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_DONE] == 1 && h.capq[LAGFX_CAPQ_JOBS_MAX] == 1);
    free(p);
    /* byte cap: 1 byte admits nothing; every exec is dropped, nothing is written, no cap_header appears */
    async_env_off(); cap_env_off();
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1); setenv("LAGFX_CAPTURE_ASYNC_MAX_BYTES", "1", 1);
    lagfx_hold_reset();
    p = two_execs();
    assert(p->diag2.exec.run.draws == 2);
    read_final(p, g_rb_a, sizeof g_rb_a);
    assert(!memcmp(g_rb_s, g_rb_a, sizeof g_rb_a));
    assert(lagfx_a64_capture_flush(p, 20000));
    lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_DROP_BYTES] == 2 && h.capq[LAGFX_CAPQ_SUBMITTED] == 0 && h.capq[LAGFX_CAPQ_DONE] == 0);
    norm_index(g_norm_a, sizeof g_norm_a);
    assert(!g_norm_a[0]);
    free(p);
    async_env_off(); cap_env_off();
    puts("PASS: async capture saturation (job cap and byte cap: the exec's capture is dropped and counted, nothing blocks, guest result unchanged)");
}

static void test_async_failure(void) {
    sync_baseline();
    async_env_off();
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1);
    lagfx_a64_capture_test_fail_writes(1000000);
    lagfx_hold_reset();
    lagfx_protocol_t *p = two_execs();
    assert(p->diag2.exec.run.draws == 2);                                  /* the VM is not affected by a failing disk */
    assert(lagfx_a64_capture_flush(p, 20000));
    read_final(p, g_rb_a, sizeof g_rb_a);
    assert(!memcmp(g_rb_s, g_rb_a, sizeof g_rb_a));
    lagfx_hold_stats_t h; lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_DONE] == 2 && h.capq[LAGFX_CAPQ_FAIL] >= 1);
    assert(p->diag2.exec.pipe.cap_failed > 0);
    norm_index(g_norm_a, sizeof g_norm_a);
    assert(strstr(g_norm_a, "capture_stop_reason=file_write_error") && strstr(g_norm_a, "capture_stop_scope=failure"));
    free(p);
    /* the disk recovers: the next run writes normally (the failure latched nothing beyond its own window) */
    async_env_off(); cap_env_off();
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1);
    p = two_execs();
    assert(lagfx_a64_capture_flush(p, 20000));
    norm_index(g_norm_a, sizeof g_norm_a);
    assert(!strcmp(g_norm_s, g_norm_a));
    free(p);
    async_env_off(); cap_env_off();
    puts("PASS: async capture failure injection (failing writes: VM unaffected, failure counted + stop_reason, recovery works)");
}

static int count_in_file(const char *needle) {
    char path[300]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    FILE *f = fopen(path, "r"); int n = 0; char l[8192];
    while (f && fgets(l, sizeof l, f)) if (strstr(l, needle)) n++;
    if (f) fclose(f);
    return n;
}
static void *unpause_later(void *a) { struct timespec ts = { 0, (long)(intptr_t)a * 1000000L }; nanosleep(&ts, NULL); lagfx_a64_capture_test_pause_worker(0); return NULL; }

/* orphan snapshots (taken but never written: no selected draw in the pass) are neither copied nor counted against the budget; what IS copied equals the sum of what the index refers to */
static void test_async_orphans_and_budget(void) {
    sync_baseline();
    async_env_off();
    fresh_dir(); cap_env("99", NULL, NULL);                                /* draw 99 only: the two passes have snapshots (pre) but no selected draw */
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1);
    lagfx_hold_reset();
    lagfx_protocol_t *p = two_execs();
    assert(lagfx_a64_capture_flush(p, 20000));
    lagfx_hold_stats_t h; lagfx_hold_get(&h);
    assert(p->diag2.exec.pipe.cap_snaps >= 1);                             /* snapshots were really taken ... */
    assert(h.capq[LAGFX_CAPQ_ORPHAN_SKIPPED] >= 1 && h.capq[LAGFX_CAPQ_ORPHAN_BYTES] > 0);   /* ... found unreferenced ... */
    assert(h.capq[LAGFX_CAPQ_COPIED] == 0 && h.cap_bytes[0][LAGFX_CAPSUB_COPY] == 0);        /* ... and none of their bytes were copied */
    free(p); async_env_off(); cap_env_off();
    /* the normal run copies exactly the referenced bytes, within the peak the queue recorded */
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1);
    lagfx_hold_reset();
    p = two_execs();
    assert(lagfx_a64_capture_flush(p, 20000));
    lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_COPIED] > 0 && h.capq[LAGFX_CAPQ_COPIED] == h.cap_bytes[0][LAGFX_CAPSUB_COPY] && h.capq[LAGFX_CAPQ_COPIED] <= h.capq[LAGFX_CAPQ_SUBMITTED] * h.capq[LAGFX_CAPQ_BYTES_MAX]);   /* each exec copied no more than the peak reservation */
    free(p); async_env_off(); cap_env_off();

    /* per-exec cap: reserved BEFORE copying, so a refused exec copies nothing */
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1); setenv("LAGFX_CAPTURE_ASYNC_MAX_EXEC_BYTES", "1000", 1);
    lagfx_hold_reset();
    p = two_execs();
    read_final(p, g_rb_a, sizeof g_rb_a); assert(!memcmp(g_rb_s, g_rb_a, sizeof g_rb_a));
    assert(lagfx_a64_capture_flush(p, 20000));
    lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_DROP_EXEC] == 2 && h.capq[LAGFX_CAPQ_COPIED] == 0 && h.cap_bytes[0][LAGFX_CAPSUB_COPY] == 0 && h.capq[LAGFX_CAPQ_SUBMITTED] == 0);
    free(p); async_env_off(); cap_env_off();

    /* worker delay: while the worker holds job 1 (held, not draining) the budget (~one exec) refuses job 2; the peak stays under the cap */
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1); setenv("LAGFX_CAPTURE_ASYNC_MAX_BYTES", "40000", 1);
    lagfx_a64_capture_test_pause_worker(1);
    lagfx_hold_reset();
    p = two_execs();
    lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_SUBMITTED] == 1 && h.capq[LAGFX_CAPQ_DROP_BYTES] == 1 && h.capq[LAGFX_CAPQ_BYTES_MAX] <= 40000 && h.capq[LAGFX_CAPQ_BYTES_MAX] > 20000);
    lagfx_a64_capture_test_pause_worker(0);
    assert(lagfx_a64_capture_flush(p, 20000));
    free(p); async_env_off(); cap_env_off();
    puts("PASS: async capture budget (orphans not copied, copied == referenced, per-exec cap refuses before copying, held worker keeps the budget, peak <= cap)");
}

/* end of a run: normal stop, device lost + flush timeout (queued job discarded and counted), killed process (no cap_end), next VM does not inherit the previous one */
static void test_async_end_run(void) {
    sync_baseline();
    async_env_off();
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1);
    lagfx_protocol_t *p = two_execs();
    lagfx_a64_capture_end_run(p, "stop");                                   /* normal stop: flushes, closes the run */
    assert(count_in_file("cap_end reason=stop complete=1 flush=ok") == 1);
    const char *err = NULL; lagfx_cap_t *c = lagfx_cap_load(g_dir, &err);
    assert(c && c->ended && c->end_complete && !strcmp(c->end_reason, "stop") && c->npasses == 2);
    lagfx_cap_free(c);
    free(p);
    /* the next VM in the same process and directory: new header, ids from 1, nothing of the first run is written again */
    p = two_execs();
    assert(lagfx_a64_capture_flush(p, 20000));
    assert(count_in_file("cap_header") == 2 && count_in_file("cap_end") == 1);
    c = lagfx_cap_load(g_dir, &err);
    assert(c && c->npasses == 2 && c->passes[0].id == 1 && !c->ended);       /* last run = the second VM, still open: not ended */
    lagfx_cap_free(c);
    free(p);
    async_env_off(); cap_env_off();

    /* device lost while the worker cannot finish: the flush times out, the queued job is discarded and counted, the run is marked incomplete */
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1); setenv("LAGFX_CAPTURE_ASYNC_FLUSH_MS", "100", 1);
    lagfx_a64_capture_test_pause_worker(1);
    lagfx_hold_reset();
    p = two_execs();                                                        /* job 1 is held by the worker, job 2 waits in the queue */
    pthread_t th; pthread_create(&th, NULL, unpause_later, (void *)(intptr_t)300);   /* the stuck job ends after the 100 ms flush timeout */
    uint64_t t0 = lagfx_hold_now_ns();
    lagfx_a64_capture_end_run(p, "device_lost");
    uint64_t dt = lagfx_hold_now_ns() - t0;
    pthread_join(th, NULL);
    assert(dt >= 90ull * 1000000 && dt < 10ull * 1000000000);               /* bounded by the timeout + the one running job */
    assert(count_in_file("cap_end reason=device_lost complete=0 flush=timeout") == 1 && count_in_file("jobs_discarded=1") == 1 && count_in_file("execs_dropped=1") >= 1);
    c = lagfx_cap_load(g_dir, &err);
    assert(c && c->ended && !c->end_complete && !strcmp(c->end_reason, "device_lost") && c->npasses == 1);   /* job 1 finished, job 2 discarded */
    lagfx_cap_free(c);
    /* a following VM must not see a late write of the discarded job */
    free(p);
    p = two_execs();
    assert(lagfx_a64_capture_flush(p, 20000));
    assert(count_in_file("cap_header") == 2);
    c = lagfx_cap_load(g_dir, &err);
    assert(c && c->npasses == 2 && c->passes[0].id == 1);
    lagfx_cap_free(c);
    free(p);
    async_env_off(); cap_env_off();

    /* forced kill: nothing runs at exit, so the index has no cap_end: the loader reports the run as not ended */
    fresh_dir(); cap_env(NULL, NULL, NULL);
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1);
    p = two_execs();
    assert(lagfx_a64_capture_flush(p, 20000));
    assert(count_in_file("cap_end") == 0);
    c = lagfx_cap_load(g_dir, &err);
    assert(c && !c->ended && !c->end_complete && c->npasses == 2);
    lagfx_cap_free(c);
    free(p);
    async_env_off(); cap_env_off();
    puts("PASS: async capture end of run (stop: cap_end complete=1; device lost + flush timeout: discarded + complete=0; kill: no cap_end; next VM starts a fresh run)");
}

/* default behaviour: LAGFX_CAPTURE_ASYNC unset or 0 = the synchronous writer (nothing queued, no worker thread work) */
static void test_async_default_off(void) {
    async_env_off();
    assert(!lagfx_a64_capture_async_enabled());   /* unset */
    setenv("LAGFX_CAPTURE_ASYNC", "true", 1); assert(!lagfx_a64_capture_async_enabled());   /* only "1" turns it on */
    setenv("LAGFX_CAPTURE_ASYNC", "1", 1); assert(lagfx_a64_capture_async_enabled());
    unsetenv("LAGFX_CAPTURE_ASYNC");
    fresh_dir(); cap_env(NULL, NULL, NULL);
    lagfx_hold_reset();
    lagfx_protocol_t *p = two_execs();
    lagfx_hold_stats_t h; lagfx_hold_get(&h);
    assert(h.capq[LAGFX_CAPQ_SUBMITTED] == 0 && cap_sum(&h, 1) == 0 && h.cap_n[0][LAGFX_CAPSUB_BLOB_IO] > 0);
    norm_index(g_norm_a, sizeof g_norm_a);
    sync_baseline();
    fresh_dir(); cap_env(NULL, NULL, NULL);   /* sync_baseline reset the dir: compare the earlier read with the baseline's */
    assert(g_norm_a[0] && !strcmp(g_norm_a, g_norm_s));
    free(p);
    async_env_off(); cap_env_off();
    puts("PASS: LAGFX_CAPTURE_ASYNC unset (default) / synchronous writer, nothing queued");
}

int main(void) {
    test_rstat();
    test_margin_probe();
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (g_dev->vk && g_dev->vk->initialized) {
        test_capture_off_by_default();
        test_capture_basic();
        test_capture_swap_selector();
        test_capture_on_gap();
        test_capture_gap_reserve();
        test_capture_filters_and_caps();
        test_capture_exec_key_reserve();
        test_capture_viewport_not_carried();
        test_capture_skipped_draw();
        test_capture_loader_unknown();
        test_capture_fs_run_and_compat();
        test_reshist();
    test_reshist_reserve();
        test_census_st_surr();
        test_named_pass();
    test_composite_pass();
    test_composite_budgets();
    test_composite_default_dependency_sizes();
    test_coord_lite();
    test_composite_dependency_match();
    test_coord_record();
        test_reshist_with_capture();
        test_async_default_off();
        test_async_equivalence();
        test_async_lifetime();
        test_async_saturation();
    test_async_priority();
        test_async_failure();
        test_async_orphans_and_budget();
        test_async_end_run();
        if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
        if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
    } else {
        puts("SKIP: no Vulkan device; capture tests not run");
        return 77;
    }
    lagfx_device_free(g_dev);
    free(g_mem);
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
