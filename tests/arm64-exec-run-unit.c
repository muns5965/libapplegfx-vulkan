/* ARM64 0x43/0x45 execution of Render segments (LAGFX_ARM64_EXEC=1): (task, ref) object table lifetime, and real Vulkan recording
 * (lavapipe in CI / this container; NOT verified on a hardware GPU) read back pixel by pixel. SKIPs the Vulkan part when no ICD is present.
 * SPDX-License-Identifier: MIT */
#include "validation-control.h"
#include "dispatchers/channel_compute_dispatcher.h"
#include "dispatchers/ring_common.h"
#include "protocol/state.h"
#include "protocol/arm64_exec_decode.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/arm64_objects.h"
#include "protocol/arm64_completion.h"
#include "protocol/draw_diag.h"
#include "protocol/spec_fs.h"
#include "device.h"
#include "libapplegfx-vulkan.h"
#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/instance.h"
#include "vulkan/render_pass.h"
#include <vulkan/vulkan.h>
#include "arm64-exec-run-shaders.h"
#include "arm64-exec-blend-shader.h"
#include "arm64-exec-fetch-shader.h"
#include "arm64-exec-ds-shaders.h"
#endif
#include <assert.h>
#include "protocol/spec_fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <dirent.h>
#include "vulkan/pipeline_bundle.h"
#include "protocol/arm64_resources.h"

#define MEM_SIZE   (2u << 20)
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

/* Release a protocol made by mk() the way the product does: device.c shuts the completion queue down while Vulkan is alive, then lifecycle.c (lagfx_protocol_free) frees the completion queue,
 * the exec objects (tasks, pipelines, resource mirror), the scratch heap and the draw-diag block. Without this every case leaked what the drain allocated lazily (LeakSanitizer: draw_diag,
 * cq, make_pipeline). Must run BEFORE lagfx_device_free(g_dev): the exec objects own Vulkan handles. Safe after an earlier lagfx_a64_exec_free / cq shutdown in the test (both are idempotent).
 * Not lagfx_protocol_free itself: it also resets the process-wide gamma selection, which tests sharing this harness set once. */
static void unmk(lagfx_protocol_t *p) {
    if (!p) return;
    lagfx_arm64_cq_shutdown(p, 2000);
    lagfx_a64_exec_free(p);
    free(p->scratch_exec_heap);
    lagfx_draw_diag_free(p);
    free(p);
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
#define REF_IB  4u
#define REF_TEX2 5u
#define VPN_TEX2 13u
#define REF_TEX3 20u         /* arm64-exec-res-unit.c: a 3D texture */
#define VPN_TEX3 16u
#define REF_CFG 24u          /* spec_fs tests: fragment buffer 0 (52-byte config) */
#define VPN_CFG 17u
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
static void cb_pipeline(uint32_t ref) { cb_cmd(116, &ref, 4); }
static void cb_vbuf(uint32_t ref, uint64_t off) { uint8_t r[20]; uint32_t idx = 0, cnt = 1; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &ref, 4); memcpy(r + 12, &off, 8); cb_cmd(125, r, 20); }
static int g_res_cfg;
static void cb_fbuf(uint32_t ref, uint64_t off) { uint8_t r[20]; uint32_t idx = 0, cnt = 1; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &ref, 4); memcpy(r + 12, &off, 8); cb_cmd(110, r, 20); }
static void cb_draw(uint32_t start, uint32_t count) { uint8_t r[8]; uint32_t prim = 3; uint16_t s = (uint16_t)start, c = (uint16_t)count; memcpy(r, &prim, 4); memcpy(r + 4, &s, 2); memcpy(r + 6, &c, 2); cb_cmd(1, r, 8); }
static void cb_draw_inst(uint32_t start, uint32_t count, uint32_t inst, uint32_t prim) { uint8_t r[8]; uint16_t v[4] = { (uint16_t)start, (uint16_t)count, (uint16_t)inst, (uint16_t)prim }; memcpy(r, v, 8); cb_cmd(3, r, 8); }
static void cb_draw_indexed_prim(uint32_t ref, uint32_t count, uint32_t prim_) { uint8_t r[12] = {0}; uint16_t prim = (uint16_t)prim_, it = 0, c = (uint16_t)count; memcpy(r, &prim, 2); memcpy(r + 2, &it, 2); memcpy(r + 4, &ref, 4); memcpy(r + 8, &c, 2); cb_cmd(7, r, 12); }
static void cb_draw_indexed(uint32_t ref, uint32_t count) { uint8_t r[12] = {0}; uint16_t prim = 3, it = 0, c = (uint16_t)count; memcpy(r, &prim, 2); memcpy(r + 2, &it, 2); memcpy(r + 4, &ref, 4); memcpy(r + 8, &c, 2); cb_cmd(7, r, 12); }
static uint32_t cb_finish(void) {
    uint32_t seglen = g_cbn, info = 0;      /* seglen = the whole buffer incl. the 8-byte header, as the real guest writes it; type 0 render */
    memcpy(g_cb, &seglen, 4); memcpy(g_cb + 4, &info, 4);
    va_write(VA_CMD, g_cb, g_cbn);
    return g_cbn;
}
static bool g_res_tex2;   /* also list the second render target in the exec's resource list */
static bool g_res_tex3;   /* ... and the 3D texture of arm64-exec-res-unit.c */
static void exec(lagfx_protocol_t *p, uint32_t task, uint32_t len, bool with_res) {
    uint32_t w[3 + 14 + 4], n = 0;
    w[n++] = task; w[n++] = with_res ? (4u + (g_res_tex2 ? 1u : 0u) + (g_res_tex3 ? 1u : 0u) + (g_res_cfg ? 1u : 0u)) : 0; w[n++] = 1;
    if (with_res) { w[n++] = REF_TEX; w[n++] = 2; w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = REF_IB; w[n++] = 1; if (g_res_tex2) { w[n++] = REF_TEX2; w[n++] = 2; } if (g_res_cfg) { w[n++] = REF_CFG; w[n++] = 1; } if (g_res_tex3) { w[n++] = REF_TEX3; w[n++] = 2; } }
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
    unmk(p);
    puts("PASS: object table lifetime");
}

#ifdef LAGFX_HAVE_VULKAN
/* ---- pipeline resolver: the two trivial SPIR-V shaders + the empty layout ---- */
static VkShaderModule g_vs, g_fs, g_fs_half, g_fs_mrt, g_vs3, g_fs_green;
static struct { int on; } g_ds;   /* depth / stencil / raster tests: float3 positions, REF_PIPE draws red, REF_PIPE2 green */
#define REF_PIPE2 7u
static struct { int set, enable, mrt; uint32_t sf, df, op, saf, daf, aop, mask, mask1; int s1add, nomasks, fetch, fail; } g_blend;
static VkShaderModule g_fs_fetch2, g_fetch2_unused; static VkDescriptorSetLayout g_fetch2_dsl; static VkPipelineLayout g_fetch2_pl;
static VkShaderModule g_fs_fetch; static VkDescriptorSetLayout g_fetch_dsl; static VkPipelineLayout g_fetch_pl;   /* desc.blend_* the resolver hands out (set == 0: the fixed state) */
static int g_released;
static int g_spec, g_spec_writable; static VkDescriptorSetLayout g_spec_dsl; static VkPipelineLayout g_spec_pl;   /* spec_fs fallback tests: 1 = pair known, 2 = other fragment hash */
static int g_uber;   /* resolver: label the pipeline as the Uber pair (AIR hashes b3ff20df / a08c83bf) */
static int g_bundle_spv;   /* resolver: hand out the SPIR-V (exec-failure bundle test) */
static int g_quar_spv;     /* resolver: hand out the SPIR-V of exactly the modules it picked (arm64-quarantine-unit.c: the quarantine key is the SPIR-V hash pair, so REF_PIPE and REF_PIPE2 differ) */
static void rel(void *u) { (void)u; g_released++; }
/* runtime specialization (spec_fs callback of the pipeline source): a mock that decides by the first config byte. 0x10 / 0x11 -> module 1, 0x12 -> module 2 (same bytes, another identity),
 * 0x13 -> declined, 0x14 -> failed, 0x40 and above -> module identity = the byte (same bytes) */
static int g_rt_calls, g_rt_spv_calls;
static int mock_spec_fs(const lagfx_a64_pipeline_src_t *src, lagfx_protocol_t *p, const uint8_t *cfg, uint32_t len, uint64_t *rid, uint8_t **spv, size_t *sz) {
    (void)src; (void)p; (void)len;
    g_rt_calls++;
    if (cfg[0] == 0x13) return 0;
    if (cfg[0] == 0x14) return -1;
    *rid = cfg[0] >= 0x40 ? cfg[0] : cfg[0] == 0x12 ? 2u : 1u;   /* 0x40.. : one module identity per value (the 48-slot test) */
    if (spv) { g_rt_spv_calls++; *spv = malloc(sizeof k_fs_half_spv); memcpy(*spv, k_fs_half_spv, sizeof k_fs_half_spv); *sz = sizeof k_fs_half_spv; }
    return 1;
}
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
    if (g_bundle_spv) {   /* the exec-failure bundle needs the modules' SPIR-V (the production resolver keeps it while the capture option is on) */
        out->desc.vertex_spv = k_vs_spv, out->desc.vertex_spv_bytes = sizeof k_vs_spv;
        out->desc.fragment_spv = g_blend.mrt ? k_fs_mrt_spv : k_fs_spv, out->desc.fragment_spv_bytes = g_blend.mrt ? sizeof k_fs_mrt_spv : sizeof k_fs_spv;
    }
    if (g_quar_spv) {
        if (g_ds.on) out->desc.vertex_spv = k_vs3_spv, out->desc.vertex_spv_bytes = sizeof k_vs3_spv; else out->desc.vertex_spv = k_vs_spv, out->desc.vertex_spv_bytes = sizeof k_vs_spv;
        if (g_ds.on && ref == REF_PIPE2) out->desc.fragment_spv = k_fs_green_spv, out->desc.fragment_spv_bytes = sizeof k_fs_green_spv; else out->desc.fragment_spv = k_fs_spv, out->desc.fragment_spv_bytes = sizeof k_fs_spv;
    }
    if (g_spec && ref == REF_PIPE) {   /* spec_fs fallback tests: the pipeline is labelled as the uber pair and declares fragment buffer 0 at binding 16 (layout with that one storage buffer, unused by the shader) */
        struct lagfx_vk_state *vk2 = ((lagfx_device_t *)p->dev)->vk;
        if (!g_spec_pl) {
            VkDescriptorSetLayoutBinding lb = { .binding = 16, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT };
            VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb };
            assert(vkCreateDescriptorSetLayout(vk2->device, &dl, NULL, &g_spec_dsl) == VK_SUCCESS);
            VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_spec_dsl };
            assert(vkCreatePipelineLayout(vk2->device, &pl, NULL, &g_spec_pl) == VK_SUCCESS);
        }
        out->desc.layout = g_spec_pl, out->dsl = g_spec_dsl;
        out->n_bind = 1, out->bind[0].binding = 16, out->bind[0].kind = LAGFX_A64_BIND_BUFFER, out->bind[0].stage = 1, out->bind[0].metal_index = 0, out->bind[0].writable = g_spec_writable;
        out->vs_hash = 0x1111; out->fs_hash = g_spec == 2 ? 0x3333 : 0x2222; if (g_spec == 3) out->desc.air_vs_hash32 = 0xb3ff20dfu, out->desc.air_fs_hash32 = 0xa08c83bfu; snprintf(out->fs_name, sizeof out->fs_name, "A2Xghfc");
    }
    if (g_uber && ref == REF_PIPE) out->desc.air_vs_hash32 = 0xb3ff20dfu, out->desc.air_fs_hash32 = 0xa08c83bfu;
    if (g_spec == 4 && ref == REF_PIPE) out->spec_fs = mock_spec_fs;
    out->release = rel;
    return true;
}

static uint32_t px(const uint8_t *img, uint32_t x, uint32_t y) { uint32_t v; memcpy(&v, img + (y * RT_W + x) * 4, 4); return v; }
#define RED   0xffff0000u   /* B8G8R8A8 little-endian word: A R G B */
#define GREEN 0xff00ff00u

static void test_exec_disabled(void) {
    unsetenv("LAGFX_ARM64_EXEC");
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1); (void)t;
    build_objects();
    static const double g[4] = { 0, 1, 0, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    assert(p->a64_exec == NULL && p->diag2.exec.run.execs == 0 && p->diag2.exec.run.passes == 0);
    assert(p->diag2.exec.received == 1 && p->diag2.exec.decoded == 1);              /* decode unchanged */
    /* x86 mode with the env on: still nothing */
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *q = mk(0);
    def_task(q, 1); build_objects();
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_finish();
    exec(q, 1, g_cbn, true);
    assert(q->a64_exec == NULL && q->diag2.exec.run.execs == 0);
    unsetenv("LAGFX_ARM64_EXEC");
    unmk(p); unmk(q);
    puts("PASS: execution off by default / in x86 mode");
}

/* The common binding record (tag 125 = setVertexBuffers: {index, count}, {ref, offset}): which buffer (Ref) and which byte (Offset) the draw reads, on final pixels (lavapipe).
 * A: REF_VB offset 0 = big triangle; B: REF_VB offset 32 = a small triangle in the right half; C: another buffer (REF_CFG) offset 0 = a small triangle in the left half.
 * Each draw runs in its own exec with a fresh clear. Asserted: B differs from A and covers less; C differs from A and B; B and C do not overlap; repeating A afterwards gives A again
 * (no stale Ref / Offset kept from the previous exec). */
static int red_count(const uint8_t *img) { int n = 0; for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) n += px(img, x, y) == RED; return n; }
static void bind_draw(lagfx_protocol_t *p, lagfx_task_entry_t *t, uint32_t ref, uint64_t off, uint8_t *img) {
    static const double g[4] = { 0, 1, 0, 1 }; uint32_t w, h;
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(ref, off); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, RT_W * RT_H * 4u, &w, &h) && w == RT_W && h == RT_H);
}
static void test_exec_vbuf_ref_offset(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    const float vb2[6] = { 0.1f, -0.8f, 0.9f, -0.8f, 0.9f, 0.8f };   /* offset 32 of REF_VB: right half */
    va_write(((uint64_t)VPN_VB << 14) + 32, vb2, sizeof vb2);
    const float cb2[6] = { -0.9f, -0.8f, -0.1f, -0.8f, -0.9f, 0.8f };   /* REF_CFG offset 0: left half */
    va_write((uint64_t)VPN_CFG << 14, cb2, sizeof cb2);
    put_buffer_object(REF_CFG, 0x240, 0x4000, VPN_CFG);
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_res_cfg = 1;
    uint8_t A[RT_W * RT_H * 4], B[RT_W * RT_H * 4], C[RT_W * RT_H * 4], A2[RT_W * RT_H * 4];
    bind_draw(p, t, REF_VB, 0, A);
    bind_draw(p, t, REF_VB, 32, B);
    bind_draw(p, t, REF_CFG, 0, C);
    bind_draw(p, t, REF_VB, 0, A2);
    /* D: both bindings re-bound inside ONE exec (B's buffer then C's): the second record must replace the first (union of B and C) */
    uint8_t D[RT_W * RT_H * 4]; { static const double g[4] = { 0, 1, 0, 1 }; uint32_t w, h;
      cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 32); cb_draw(0, 3); cb_vbuf(REF_CFG, 0); cb_draw(0, 3);
      exec(p, 1, cb_finish(), true);
      assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, D, sizeof D, &w, &h) && w == RT_W && h == RT_H); }
    g_res_cfg = 0;
    const int na = red_count(A), nb = red_count(B), nc = red_count(C);
    assert(na > 40 && nb > 6 && nc > 6);                 /* every draw covered something */
    assert(nb * 2 < na && nc * 2 < na);                  /* B and C are the small triangles */
    assert(memcmp(A, B, sizeof A) && memcmp(A, C, sizeof A) && memcmp(B, C, sizeof B));
    for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) assert(!(px(B, x, y) == RED && px(C, x, y) == RED));   /* right half vs left half */
    for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) assert((px(D, x, y) == RED) == (px(B, x, y) == RED || px(C, x, y) == RED));
    assert(!memcmp(A, A2, sizeof A));                    /* no stale Ref / Offset from the previous exec */
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
    puts("PASS: common binding record (tag 125): Ref swap and Offset change decide the pixels (A big / B offset 32 / C other buffer / A again)");
}

/* Tags 165 / 166 (vertex buffers WITH stride; the layout is Apple's host: 165 = {index, count}, then {ref u32, offset u64, stride u64} each; 166 = {index u32, offset u64, stride u64}).
 * The buffer and the offset are applied exactly like 125 / 126 (same pixels as the plain record); the stride only gets compared with the pipeline's (8 here): equal / differs / counted, and a
 * later plain 125 forgets the stride. Malformed records are counted and refused. */
static void cb_vbuf_stride(uint32_t ref, uint64_t off, uint64_t stride) { uint8_t r[28]; uint32_t idx = 0, cnt = 1; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &ref, 4); memcpy(r + 12, &off, 8); memcpy(r + 20, &stride, 8); cb_cmd(165, r, 28); }
static void cb_vbuf_off_stride(uint32_t idx, uint64_t off, uint64_t stride) { uint8_t r[20]; memcpy(r, &idx, 4); memcpy(r + 4, &off, 8); memcpy(r + 12, &stride, 8); cb_cmd(166, r, 20); }
static void test_exec_vbuf_stride_tags(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    const float vb2[6] = { 0.1f, -0.8f, 0.9f, -0.8f, 0.9f, 0.8f };   /* offset 32 of REF_VB: right half */
    va_write(((uint64_t)VPN_VB << 14) + 32, vb2, sizeof vb2);
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    static const double g[4] = { 0, 1, 0, 1 }; uint32_t w, h;
    uint8_t B[RT_W * RT_H * 4], S1[RT_W * RT_H * 4], S2[RT_W * RT_H * 4], S3[RT_W * RT_H * 4], S4[RT_W * RT_H * 4];
    bind_draw(p, t, REF_VB, 32, B);                                                                   /* the plain record: reference picture */
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    assert(R->vbs_tags == 0 && R->tag_done[165] == 0 && R->tag_unsup[165] == 0);
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf_stride(REF_VB, 32, 8); cb_draw(0, 3);       /* 165, stride = the pipeline's */
    exec(p, 1, cb_finish(), true);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, S1, sizeof S1, &w, &h) && w == RT_W && h == RT_H);
    assert(!memcmp(B, S1, sizeof B));
    assert(R->tag_partial[165] == 1 && R->tag_unsup[165] == 0 && R->vbs_tags == 1 && R->vbs_slots == 1 && R->vbs_draws_equal == 1 && R->vbs_draws_diff == 0 && R->vbs_draws_unknown == 0);
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf_stride(REF_VB, 32, 12); cb_draw(0, 3);      /* 165, a different stride: counted, the pipeline's stride is used */
    exec(p, 1, cb_finish(), true);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, S2, sizeof S2, &w, &h) && w == RT_W && h == RT_H);
    assert(!memcmp(B, S2, sizeof B));
    assert(R->vbs_tags == 2 && R->vbs_draws_equal == 1 && R->vbs_draws_diff == 1);
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_vbuf_off_stride(0, 32, 8); cb_draw(0, 3);   /* 166 moves the offset of the bound buffer */
    exec(p, 1, cb_finish(), true);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, S3, sizeof S3, &w, &h) && w == RT_W && h == RT_H);
    assert(!memcmp(B, S3, sizeof B));
    assert(R->tag_partial[166] == 1 && R->vbs_tags == 3 && R->vbs_draws_equal == 2);
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf_stride(REF_VB, 32, 12); cb_vbuf(REF_VB, 32); cb_draw(0, 3);   /* a plain 125 afterwards forgets the stride */
    exec(p, 1, cb_finish(), true);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, S4, sizeof S4, &w, &h) && w == RT_W && h == RT_H);
    assert(!memcmp(B, S4, sizeof B));
    assert(R->vbs_draws_diff == 1 && R->vbs_draws_equal == 2);   /* unchanged: this draw carried no stride */
    { uint8_t shortrec[4] = {0}; cb_reset(); cb_pass(REF_TEX, 2, g); cb_cmd(165, shortrec, 4); cb_cmd(166, shortrec, 4);   /* malformed: refused and counted */
      uint8_t big[8] = { 0, 0, 0, 0, 40, 0, 0, 0 }; cb_cmd(165, big, 8);                                                   /* count 40 > 31 */
      exec(p, 1, cb_finish(), true); }
    assert(R->vbs_bad == 3 && R->tag_unsup[165] == 2 && R->tag_unsup[166] == 1);
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
    puts("PASS: tags 165 / 166 (vertex buffers with stride): buffer and offset applied as 125 / 126 on final pixels, stride compared with the pipeline's and counted, malformed records refused");
}

static void test_exec_render(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    static const double g[4] = { 0, 1, 0, 1 };
    uint8_t img[RT_W * RT_H * 4];
    uint32_t w, h;

    /* exec 1: clear green, pipeline, vertex buffer, viewport, one draw; plus a tag nobody implements and fragment textures (recorded, not bound) */
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
    { uint8_t r[16] = {0}; cb_cmd(114, r, 8); cb_cmd(99, r, 8); }
    cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    assert(R->execs == 1 && R->passes == 1 && R->draws == 1 && R->submits == 1 && R->submit_failed == 0 && R->submit_pending == 0);
    assert(R->tag_done[26] == 1 && R->tag_done[116] == 1 && R->tag_done[125] == 1 && R->tag_done[130] == 1 && R->tag_done[1] == 1);
    assert(R->tag_done[114] == 1 && R->tag_unsup[99] == 1);                   /* fragment textures: bound now (count 0 here) */
    assert(p->diag2.exec.decoded == 1 && p->diag2.exec.failed == 0);                /* decode bookkeeping unchanged by execution */
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h) && w == RT_W && h == RT_H);
    assert(px(img, 8, 8) == RED);                                                   /* inside the triangle */
    int green = (px(img, 0, 0) == GREEN) + (px(img, 15, 0) == GREEN) + (px(img, 0, 15) == GREEN) + (px(img, 15, 15) == GREEN);
    assert(green >= 2);                                                             /* the clear colour survives outside it */

    /* exec 2: Load + indexed draw (index buffer in a second guest page) over what exec 1 drew; clear to green first in a fresh pass to check Load keeps pixels */
    cb_reset(); cb_pass(REF_TEX, 1, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw_indexed(REF_IB, 3);
    exec(p, 1, cb_finish(), true);
    assert(R->execs == 2 && R->passes == 2 && R->draws == 2 && R->tag_done[7] == 1 && R->submit_failed == 0);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h));
    assert(px(img, 8, 8) == RED && green == (px(img, 0, 0) == GREEN) + (px(img, 15, 0) == GREEN) + (px(img, 0, 15) == GREEN) + (px(img, 15, 15) == GREEN));

    /* exec 3: malformed records and a draw with no pipeline: counted, nothing aborts, the pass still ends and the exec completes */
    cb_reset(); cb_pass(REF_TEX, 2, g);
    { uint8_t r[4] = {0}; cb_cmd(125, r, 4); cb_cmd(130, r, 4); cb_cmd(116, r, 0); }
    cb_cmd(1, (uint8_t[8]){3, 0, 0, 0, 0, 0, 3, 0}, 8);                             /* draw without pipeline_set */
    { uint8_t sh[4] = {0}; cb_cmd(26, sh, 4); }                                                       /* short begin-pass record */
    exec(p, 1, cb_finish(), true);
    assert(R->execs == 3 && R->bad_rec >= 4 && R->no_pipeline >= 1 && p->diag2.exec.received == 3);

    /* object lifetime: everything created, nothing leaked after teardown */
    uint32_t live; uint64_t cr, de;
    lagfx_a64_exec_object_counts(p, &live, &cr, &de);
    assert(live >= 3 && cr >= 3 && cr - de <= live);
    lagfx_a64_exec_drop_task(p, 1);
    lagfx_a64_exec_object_counts(p, &live, &cr, &de);
    assert(live == 0 && cr == de && g_released == 1);
    lagfx_a64_exec_free(p);
    assert(p->a64_exec == NULL);
    unmk(p);
    puts("PASS: render exec on Vulkan (pixels, tags, malformed records, teardown)");
}

static void test_exec_no_resolver_and_pending(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    static const double g[4] = { 0, 1, 0, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    uint8_t img[RT_W * RT_H * 4];
    assert(R->pipeline_unresolved >= 1 && R->draws == 0 && R->draws_skipped == 1 && R->passes == 1 && R->submit_failed == 0);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL));
    assert(px(img, 8, 8) == GREEN);                                                 /* the clear still happened */
    lagfx_a64_exec_free(p); unmk(p);

    /* a 1 ms wait may end before lavapipe is done (first pipeline build): that is PENDING, not failed, and the result must still be right once polled */
    setenv("LAGFX_GPU_WAIT_MS", "1", 1);
    p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    t = def_task(p, 1); build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    unsetenv("LAGFX_GPU_WAIT_MS");   /* the 1 ms wait is for the exec above only: lagfx_a64_res_readback waits with the same setting and returned false (PENDING) under parallel load, which was the intermittent SIGABRT here (also present at 18c7315) */
    R = &p->diag2.exec.run;
    assert(R->submit_failed == 0 && R->submits == 1);
    struct timespec ts = { 0, 5 * 1000000 };
    for (int i = 0; i < 2000 && lagfx_a64_exec_poll(p); i++) nanosleep(&ts, NULL);
    assert(lagfx_a64_exec_poll(p) == 0);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL) && px(img, 8, 8) == RED);
    printf("INFO: 1 ms wait ended %s\n", R->submit_pending ? "PENDING (then reaped)" : "DONE (GPU was faster than 1 ms)");
    unsetenv("LAGFX_GPU_WAIT_MS");
    lagfx_a64_exec_free(p); unmk(p);
    puts("PASS: no resolver (draw skipped, clear kept) / bounded wait");
}
#endif


/* Blend state reaches the pixels: BGRA8 render target cleared to opaque blue (0,0,1,1), one triangle of the premultiplied colour (0.5,0,0,0.5) drawn over it
 * with the Vulkan state the resolver hands out. px() words are A R G B. */
static void blend_case(const char *name, int enable, uint32_t sf, uint32_t df, uint32_t op, uint32_t mask, uint32_t a, uint32_t r, uint32_t g, uint32_t b) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_blend.set = 1, g_blend.enable = enable, g_blend.sf = sf, g_blend.df = df, g_blend.op = op, g_blend.saf = sf, g_blend.daf = df, g_blend.aop = op, g_blend.mask = mask;
    static const double blue[4] = { 0, 0, 1, 1 };
    uint8_t img[RT_W * RT_H * 4]; uint32_t w, h;
    cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h));
    uint32_t v = px(img, 8, 8), ga = v >> 24, gr = (v >> 16) & 255, gg = (v >> 8) & 255, gb = v & 255;
    int ok = (uint32_t)abs((int)ga - (int)a) <= 1 && (uint32_t)abs((int)gr - (int)r) <= 1 && (uint32_t)abs((int)gg - (int)g) <= 1 && (uint32_t)abs((int)gb - (int)b) <= 1;
    if (!ok) fprintf(stderr, "blend case %s: got A%u R%u G%u B%u, want A%u R%u G%u B%u\n", name, ga, gr, gg, gb, a, r, g, b);
    assert(ok);
    assert(px(img, 0, 0) == 0xff0000ffu || mask != 0xfu || !enable);   /* outside the triangle the clear colour stays */
    lagfx_a64_exec_drop_task(p, 1);
    lagfx_a64_exec_free(p);
    unmk(p);
    g_blend.set = 0;
}

static void test_exec_blend(void) {
    enum { ZERO = VK_BLEND_FACTOR_ZERO, ONE = VK_BLEND_FACTOR_ONE, OMSA = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA };
    const uint32_t ALL = 0xfu;   /* VK_COLOR_COMPONENT_R|G|B|A */
    blend_case("off (overwrite)",             0, ONE, ZERO, VK_BLEND_OP_ADD, ALL, 128, 128, 0, 0);
    blend_case("source-over premultiplied",   1, ONE, OMSA, VK_BLEND_OP_ADD, ALL, 255, 128, 0, 128);
    blend_case("additive",                    1, ONE, ONE, VK_BLEND_OP_ADD, ALL, 255, 128, 0, 255);
    blend_case("reverse subtract",            1, ONE, ONE, VK_BLEND_OP_REVERSE_SUBTRACT, ALL, 128, 0, 0, 255);
    blend_case("write mask none",             0, ONE, ZERO, VK_BLEND_OP_ADD, 0u, 255, 0, 0, 255);
    blend_case("write mask RGB (alpha kept)", 0, ONE, ZERO, VK_BLEND_OP_ADD, 0x7u, 255, 128, 0, 0);
    blend_case("write mask A only",           0, ONE, ZERO, VK_BLEND_OP_ADD, 0x8u, 128, 0, 0, 255);
    puts("PASS: blend state reaches the pixels (off, source-over, additive, reverse subtract, write masks) on lavapipe");
}

/* Two colour attachments (slot 0 BGRA8, slot 1 RGBA16Float) rendered by ONE draw whose fragment shader writes o0 = (0.5,0,0,0.5), o1 = (0,1,0,1). */
static uint16_t half_at(const uint8_t *img, uint32_t x, uint32_t y, uint32_t c) { uint16_t v; memcpy(&v, img + ((y * RT_W + x) * 4u + c) * 2u, 2); return v; }
static void mrt_case(const char *name, bool slot0, bool slot1, uint32_t mask0, uint32_t mask1) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_blend.set = 1, g_blend.mrt = 1, g_blend.enable = 0, g_blend.sf = VK_BLEND_FACTOR_ONE, g_blend.df = VK_BLEND_FACTOR_ZERO, g_blend.op = VK_BLEND_OP_ADD;
    g_blend.saf = g_blend.sf, g_blend.daf = g_blend.df, g_blend.aop = g_blend.op, g_blend.mask = mask0, g_blend.mask1 = mask1;
    g_res_tex2 = slot1;
    const uint32_t refs[2] = { slot0 ? REF_TEX : 0u, slot1 ? REF_TEX2 : 0u };
    const uint16_t loads[2] = { 2, 2 };
    const double clr[2][4] = { { 0, 0, 1, 1 }, { g_blend.s1add ? 0.5 : 0, 0, 0, 1 } };
    cb_reset(); cb_pass_n(refs, loads, clr); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    uint8_t img[RT_W * RT_H * 8]; uint32_t w, h;
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    /* an empty colour slot 0 is expressed on BOTH backends (legacy: VK_ATTACHMENT_UNUSED, slot 1 keeps its index): the same pixels, nothing refused */
    if (lagfx_vk_render_backend(g_dev->vk) == LAGFX_RENDER_LEGACY) {
        assert(R->no_target == 0);
        __typeof__(p->diag2.exec.pipe) *PP = &p->diag2.exec.pipe;
        assert(PP->legacy_shape_refused == 0 && PP->legacy_draws_dropped_pipe == 0);
        if (!slot0 && slot1) assert(PP->legacy_gap_passes >= 1);
        else assert(PP->legacy_gap_passes == 0);
    }
    if (slot0) {
        assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, RT_W * RT_H * 4, &w, &h));
        uint32_t v = px(img, 8, 8), want = (mask0 & 1u) ? 0x80000080u : 0xff0000ffu;   /* R mask bit 0: A R G B = 128 128 0 0 vs the blue clear */
        (void)want;
        if (mask0 == 0xfu) assert((v >> 24) >= 127 && (v >> 24) <= 129 && ((v >> 16) & 255) >= 127 && ((v >> 16) & 255) <= 129 && (v & 255) == 0 && ((v >> 8) & 255) == 0);
    }
    if (slot1) {
        assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX2, img, RT_W * RT_H * 8, &w, &h));
        if (mask1 == 0xfu && !g_blend.s1add) assert(half_at(img, 8, 8, 0) == 0 && half_at(img, 8, 8, 1) == 0x3c00 && half_at(img, 8, 8, 2) == 0 && half_at(img, 8, 8, 3) == 0x3c00);
        else if (mask1 == 0u && !g_blend.nomasks) assert(half_at(img, 8, 8, 1) == 0 && half_at(img, 8, 8, 3) == 0x3c00);   /* clear colour (0,0,0,1) stays */
    }
    if (slot1 && g_blend.s1add && g_dev->vk->have_independent_blend) assert(half_at(img, 8, 8, 0) == 0x3800 && half_at(img, 8, 8, 1) == 0x3c00);
    if (slot1 && g_blend.s1add && !g_dev->vk->have_independent_blend) assert(half_at(img, 8, 8, 0) == 0 && R->blend_indep_mismatch >= 1);   /* attachment 0's (off) state applies, and the difference is counted */   /* additive on slot 1 only: 0.5 + 0 red kept, green 1 */
    if (slot1 && g_blend.nomasks) assert(half_at(img, 8, 8, 1) == 0x3c00);   /* masks unknown: every slot writes */
    if (slot0 && slot1) assert(R->multi_attach >= 1);
    if (!slot0) assert(R->multi_attach >= 1 && R->submit_failed == 0);
    assert(R->submit_failed == 0 && R->draws == 1);
    lagfx_a64_exec_drop_task(p, 1);
    lagfx_a64_exec_free(p);
    unmk(p);
    g_blend.set = 0, g_blend.mrt = 0, g_res_tex2 = false;
    (void)name;
}

static void test_exec_fail_cache(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_blend.fail = 1;
    static const double c[4] = { 0, 0, 1, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, c); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); cb_draw(0, 3); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    assert(p->diag2.exec.pipe.pipe_build_failed == 1);        /* built (and failed) once, the other two draws hit the failure cache */
    assert(p->diag2.exec.run.draws_skipped == 3 && p->diag2.exec.run.submit_failed == 0);
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
    g_blend.fail = 0;
    puts("PASS: failed pipeline build is cached (one attempt for three draws)");
    /* eviction with a 2-entry cache per pipeline object (the product's is 64): (a) built pipelines are evicted and rebuilt under repeated use, every draw still draws (the evicted VkPipeline goes through the deferred destroy); (b) a cache holding only failures evicts the oldest failure and a later draw of it builds (and fails) again, counted. NOTE: the failure/success mix cannot be built here (the harness decides a pipeline OBJECT's failure when it is resolved, not per topology). */
    for (int allfail = 0; allfail < 2; allfail++) {
        lagfx_a64_test_pipe_cache_cap = 2; g_blend.fail = allfail;
        setenv("LAGFX_ARM64_EXEC", "1", 1);
        lagfx_protocol_t *p2 = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        def_task(p2, 1); build_objects();
        lagfx_a64_exec_set_pipeline_resolver(p2, resolver, NULL);
        static const double cc[4] = { 0, 0, 1, 1 };
        const uint32_t seq_prim[8] = { 1, 2, 3, 1, 2, 3, 4, 1 };
        for (int i = 0; i < 8; i++) {
            cb_reset(); cb_pass(REF_TEX, 2, cc); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw_inst(0, 3, 1, seq_prim[i]);
            exec(p2, 1, cb_finish(), true);
        }
        const __typeof__(p2->diag2.exec.run) *R = &p2->diag2.exec.run;
        if (!allfail) assert(R->draws == 8 && R->draws_skipped == 0 && p2->diag2.exec.pipe.pipe_build_failed == 0);
        else assert(R->draws == 0 && R->draws_skipped == 8 && p2->diag2.exec.pipe.pipe_build_failed == 8);   /* every draw's cache entry had been evicted by the two others: 8 builds, 8 failures (no cache hit at all with 3+ keys in a 2-entry cache) */
        lagfx_a64_exec_drop_task(p2, 1); lagfx_a64_exec_free(p2); unmk(p2);
        g_blend.fail = 0; lagfx_a64_test_pipe_cache_cap = 0;
    }
    puts("PASS: pipeline cache eviction under a 2-entry cache (built pipelines rebuilt, draws intact; all-failure cache evicts the oldest failure, counted)");
}

/* A failed exec writes a bundle of the pipelines it drew with. The descriptor in it must be the one the VkPipeline was BUILT from (two colour attachments, their formats), not the
 * resolver's base descriptor (which has none of that): a replay of the bundle would otherwise build a different pipeline than the one that hung. */
static void test_exec_fail_bundle_built_desc(void) {
    char dir[] = "/tmp/lagfx-execfail-XXXXXX";
    if (!mkdtemp(dir)) { puts("SKIP: no temp dir"); return; }
    setenv("LAGFX_PIPEFAIL_BUNDLE_DIR", dir, 1);
    lagfx_pipeline_bundle_reset();
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_bundle_spv = 1;
    g_blend.set = 1, g_blend.mrt = 1, g_blend.enable = 0, g_blend.sf = VK_BLEND_FACTOR_ONE, g_blend.df = VK_BLEND_FACTOR_ZERO, g_blend.op = VK_BLEND_OP_ADD;
    g_blend.saf = g_blend.sf, g_blend.daf = g_blend.df, g_blend.aop = g_blend.op, g_blend.mask = 0xf, g_blend.mask1 = 0xf;
    g_res_tex2 = true;
    const uint32_t refs[2] = { REF_TEX, REF_TEX2 };
    const uint16_t loads[2] = { 2, 2 };
    const double clr[2][4] = { { 0, 0, 1, 1 }, { 0, 0, 0, 1 } };
    cb_reset(); cb_pass_n(refs, loads, clr); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    lagfx_a64_test_hook = 5;   /* the exec's fence wait fails (device lost) */
    exec(p, 1, cb_finish(), true);
    lagfx_a64_test_hook = 0;
    assert(p->diag2.exec.run.submit_failed == 1);
    char st_path[512] = ""; DIR *dd = opendir(dir); struct dirent *de;
    while (dd && (de = readdir(dd))) if (de->d_name[0] != '.') { snprintf(st_path, sizeof st_path, "%s/%s/state", dir, de->d_name); break; }
    if (dd) closedir(dd);
    assert(st_path[0]);
    FILE *fp = fopen(st_path, "r"); assert(fp);
    char line[512]; int n_color = -1; unsigned f0 = 0, f1 = 0; int have_formats = 0;
    while (fgets(line, sizeof line, fp)) {
        if (sscanf(line, "desc.n_color %d", &n_color) == 1) continue;
        if (sscanf(line, "desc.color_formats %u %u", &f0, &f1) == 2) have_formats = 1;
    }
    fclose(fp);
    assert(n_color == 2 && have_formats && f0 != 0 && f1 != 0);   /* built descriptor: two colour slots with their real formats */
    lagfx_a64_exec_drop_task(p, 1);
    lagfx_a64_exec_free(p);
    unmk(p);
    g_blend.set = 0, g_blend.mrt = 0, g_res_tex2 = false, g_bundle_spv = 0;
    unsetenv("LAGFX_PIPEFAIL_BUNDLE_DIR");
    lagfx_pipeline_bundle_reset();
    char rm[600]; snprintf(rm, sizeof rm, "rm -rf '%s'", dir); (void)!system(rm);
    puts("PASS: exec-failure bundle carries the descriptor the pipeline was built from (2 colour slots + formats)");
}

/* LAGFX_SKIP_UBER=1 (temporary compatibility option): the draws of the Uber pair are dropped through the no_pipeline path, the other draws of the exec run, the exec completes. OFF = unchanged. */
static void test_exec_skip_uber(void) {
    static const double blue[4] = { 0, 0, 1, 1 };
    for (int mode = 0; mode < 3; mode++) {   /* 0: option OFF, Uber pair; 1: ON, Uber pair; 2: ON, an ordinary pipeline */
        setenv("LAGFX_ARM64_EXEC", "1", 1);
        if (mode) setenv("LAGFX_SKIP_UBER", "1", 1); else unsetenv("LAGFX_SKIP_UBER");
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        lagfx_task_entry_t *t = def_task(p, 1);
        build_objects();
        lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
        g_uber = mode != 2;
        cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); cb_draw(0, 3);
        exec(p, 1, cb_finish(), true);
        g_uber = 0;
        __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
        uint8_t img[RT_W * RT_H * 4]; uint32_t w, h;
        assert(R->submit_failed == 0 && R->submit_pending == 0 && R->submits == 1);
        assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h));
        if (mode == 1) {
            assert(R->draws == 0 && R->draws_skipped == 2 && R->uber_skip_draws == 2 && R->uber_skip_pipes == 1 && R->no_pipeline == 2);
            assert(px(img, 8, 8) == 0xff0000ffu);   /* only the clear: pass, submit and fence completed normally */
        } else {
            assert(R->draws == 2 && R->uber_skip_draws == 0 && R->uber_skip_pipes == 0);
            assert(px(img, 8, 8) != 0xff0000ffu);   /* drawn */
        }
        lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
    }
    unsetenv("LAGFX_SKIP_UBER");
    puts("PASS: LAGFX_SKIP_UBER=1 drops only the Uber pair's draws (counted), the exec completes; ordinary pipelines and OFF unchanged");
}

/* spec_fs fallback (src/protocol/spec_fs.h): the ORIGINAL pipeline is forced to fail (test hook); a pre-built module (here: the test's half-red fragment shader) is used only when the pair hashes
 * and the 52 bytes of fragment buffer 0 match its entry exactly. Different config / other pair / switch off / unreadable buffer keep the skipped-draw path. */
static void spec_ent(lagfx_specfs_t *e, const char *nm, const uint8_t *cfg, unsigned idx1) { memset(e, 0, sizeof *e); e->name = nm; memcpy(e->cfg, cfg, 52); memset(e->mask, 0xff, 52); e->canon = idx1; e->spv = k_fs_half_spv; e->spv_bytes = sizeof k_fs_half_spv; }
static void test_exec_spec_fs(void) {
    static const double blue[4] = { 0, 0, 1, 1 };
    static uint8_t cfg_a[52], cfg_b[52];
    for (int i = 0; i < 52; i++) cfg_a[i] = (uint8_t)(i * 7 + 3), cfg_b[i] = cfg_a[i];
    cfg_b[37] ^= 0x01;   /* one bit differs: no match */
    static lagfx_specfs_t tab[1];
    spec_ent(&tab[0], "unit", cfg_a, 1);
    lagfx_specfs_test_override(tab, 1, 0x1111, 0x2222);
    lagfx_specfs_test_fail_original = 1;
    for (int mode = 0; mode < 7; mode++) {   /* 6: the pipeline binds buffer 0 writable, so after the first draw the buffer is GPU dirty: the second draw must NOT be specialized; 0 match; 1 other config; 2 other fragment hash; 3 LAGFX_SPEC_FS=0; 4 match, run twice on one pipeline object (slot reused); 5 buffer 0 unbound */
        if (mode == 3) setenv("LAGFX_SPEC_FS", "0", 1); else unsetenv("LAGFX_SPEC_FS");
        setenv("LAGFX_ARM64_EXEC", "1", 1);
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        lagfx_task_entry_t *t = def_task(p, 1);
        build_objects();
        va_write((uint64_t)VPN_CFG << 14, mode == 1 ? cfg_b : cfg_a, 52);
        put_buffer_object(REF_CFG, 0x240, 0x4000, VPN_CFG);
        lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
        g_spec = mode == 2 ? 2 : 1; g_res_cfg = 1; g_spec_writable = mode == 6;
        for (int rep = 0; rep < (mode == 4 ? 2 : 1); rep++) {
            cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
            if (mode != 5) cb_fbuf(REF_CFG, 0);
            cb_draw(0, 3);
            if (mode == 6) cb_draw(0, 3);   /* same exec: the first draw's writable bind marks the buffer GPU dirty */
            exec(p, 1, cb_finish(), true);
        }
        g_spec = 0; g_res_cfg = 0; g_spec_writable = 0;
        __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
        uint8_t img[RT_W * RT_H * 4]; uint32_t w, h;
        assert(R->submit_failed == 0 && R->submit_pending == 0);
        assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h));
        if (mode == 6) {
            assert(R->draws == 1 && R->spec_draws == 1 && R->spec_built == 1 && R->spec_cfg_dirty == 1 && R->draws_skipped == 1);   /* draw 1 specialized, then the GPU-dirty buffer stops it */
        } else if (mode == 0 || mode == 4) {
            const uint64_t n = mode == 4 ? 2 : 1;
            assert(R->draws == n && R->spec_draws == n && R->spec_built == 1 && R->spec_build_failed == 0);   /* the variant slot is built once and reused */
            assert(px(img, 8, 8) != 0xff0000ffu);   /* drawn by the specialized module */
        } else {
            assert(R->draws == 0 && R->draws_skipped == 1 && R->spec_draws == 0 && R->spec_built == 0);
            assert(px(img, 8, 8) == 0xff0000ffu);   /* only the clear */
            if (mode == 1) assert(R->spec_cfg_nomatch == 1);
            if (mode == 2) assert(R->spec_pair_miss == 1);
            if (mode == 5) assert(R->spec_cfg_unread == 1);
        }
        lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
    }
    lagfx_specfs_test_fail_original = 0; lagfx_specfs_test_override(NULL, 0, 0, 0); unsetenv("LAGFX_SPEC_FS");
    puts("PASS: spec_fs fallback runs only after the original pipeline failed and only for an exact pair + 52-byte config match (other config / other pair / off / unbound keep the skipped draw; slot reused)");
}


/* spec_fs on ONE pipeline object across several execs, and the refusal paths. seq[i] = the 52 bytes written at guest offset off[i] of buffer 0 before exec i (a draw each). */
static __typeof__(((lagfx_protocol_t *)0)->diag2.exec.run) g_sR;
static void spec_scenario(const lagfx_specfs_t *tab, unsigned ntab, uint64_t tab_vs, int fail_orig, int gspec, const uint8_t (*seq)[52], const uint64_t *off, int n) {
    static const double blue[4] = { 0, 0, 1, 1 };
    lagfx_specfs_test_override(tab, ntab, tab_vs, 0x2222);
    lagfx_specfs_test_fail_original = fail_orig;
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    (void)t;
    build_objects();
    put_buffer_object(REF_CFG, 0x240, 0x4000, VPN_CFG);
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_spec = gspec; g_res_cfg = 1;
    for (int i = 0; i < n; i++) {
        if (off[i] + 52u <= 0x4000u && off[i] < 0x4000u) va_write(((uint64_t)VPN_CFG << 14) + off[i], seq[i], 52);
        cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
        cb_fbuf(REF_CFG, off[i]);
        cb_draw(0, 3);
        exec(p, 1, cb_finish(), true);
    }
    g_spec = 0; g_res_cfg = 0;
    g_sR = p->diag2.exec.run;
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
    lagfx_specfs_test_fail_original = 0; lagfx_specfs_test_override(NULL, 0, 0, 0);
}
static void test_exec_spec_fs_pso(void) {
    uint8_t A[52], B[52], C[52];
    for (int i = 0; i < 52; i++) A[i] = (uint8_t)(i * 7 + 3), B[i] = (uint8_t)(i * 5 + 1), C[i] = (uint8_t)(i * 11 + 9);
    static lagfx_specfs_t tab2[2];
    spec_ent(&tab2[0], "unitA", A, 1);
    spec_ent(&tab2[1], "unitB", B, 2);
    unsetenv("LAGFX_SPEC_FS"); unsetenv("LAGFX_SKIP_UBER");
    const uint64_t z[128] = { 0 };   /* offsets for up to 128 draws (was 8: the 16-draw scenario read past it) */

    /* the same pipeline object: A -> B -> C (no entry) -> A: two modules built once each, C keeps the failure, A comes back from its slot */
    { const uint8_t seq[4][52] = { { 0 } }; uint8_t s4[4][52]; memcpy(s4[0], A, 52); memcpy(s4[1], B, 52); memcpy(s4[2], C, 52); memcpy(s4[3], A, 52); (void)seq;
      spec_scenario(tab2, 2, 0x1111, 1, 1, (const uint8_t (*)[52])s4, z, 4);
      assert(g_sR.draws == 3 && g_sR.spec_draws == 3 && g_sR.spec_built == 2 && g_sR.spec_cfg_nomatch == 1 && g_sR.draws_skipped == 1 && g_sR.spec_build_failed == 0); }

    /* the original pipeline builds: the specialized path is never looked at */
    { uint8_t s1[1][52]; memcpy(s1[0], A, 52);
      spec_scenario(tab2, 2, 0x1111, 0, 1, (const uint8_t (*)[52])s1, z, 1);
      assert(g_sR.draws == 1 && g_sR.spec_draws == 0 && g_sR.spec_built == 0 && g_sR.spec_cfg_nomatch == 0 && g_sR.spec_cfg_unread == 0 && g_sR.spec_cfg_dirty == 0); }

    /* another vertex hash: the pair is not known */
    { uint8_t s1[1][52]; memcpy(s1[0], A, 52);
      spec_scenario(tab2, 2, 0x9999, 1, 1, (const uint8_t (*)[52])s1, z, 1);
      assert(g_sR.draws == 0 && g_sR.spec_pair_miss == 1 && g_sR.spec_built == 0); }

    /* slots: 16 and 33 distinct modules on one pipeline all get a slot (the 15-slot / 4-bit-key limit is gone: the Y700's PSO 38 needs 22); every one is reused on a second pass */
    { static lagfx_specfs_t tabn[33]; uint8_t sn[66][52]; char nm[33][8];
      for (int i = 0; i < 33; i++) { memcpy(sn[i], A, 52); sn[i][0] = (uint8_t)(0x40 + i); snprintf(nm[i], sizeof nm[i], "u%d", i); spec_ent(&tabn[i], nm[i], sn[i], (unsigned)i + 1u); memcpy(sn[33 + i], sn[i], 52); }
      spec_scenario(tabn, 16, 0x1111, 1, 1, (const uint8_t (*)[52])sn, z, 16);
      assert(g_sR.draws == 16 && g_sR.spec_built == 16 && g_sR.spec_build_failed == 0 && g_sR.spec_variant_full == 0 && g_sR.draws_skipped == 0);
      spec_scenario(tabn, 33, 0x1111, 1, 1, (const uint8_t (*)[52])sn, z, 66);
      assert(g_sR.draws == 66 && g_sR.spec_built == 33 && g_sR.spec_variant_hit == 33 && g_sR.spec_variant_full == 0 && g_sR.spec_build_failed == 0 && g_sR.draws_skipped == 0); }

    /* beyond the slot table (49 distinct modules, 48 slots): the 49th keeps the failure and is counted as SLOTS FULL, not as a build failure */
    { static lagfx_specfs_t tabm[49]; uint8_t sm[49][52]; char nm[49][8];
      for (int i = 0; i < 49; i++) { memcpy(sm[i], A, 52); sm[i][0] = (uint8_t)(0x40 + i); snprintf(nm[i], sizeof nm[i], "w%d", i); spec_ent(&tabm[i], nm[i], sm[i], (unsigned)i + 1u); }
      spec_scenario(tabm, 49, 0x1111, 1, 1, (const uint8_t (*)[52])sm, z, 49);
      assert(g_sR.draws == 48 && g_sR.spec_built == 48 && g_sR.spec_variant_full == 1 && g_sR.spec_build_failed == 0 && g_sR.draws_skipped == 1); }

    /* masks: bytes outside the mask do not matter (same module, same slot), a differing masked byte does; two entries with one module share one slot */
    { static lagfx_specfs_t tm[2]; spec_ent(&tm[0], "m0", A, 1); memset(tm[0].mask + 48, 0, 4);   /* bytes 48..51 were not folded */
      spec_ent(&tm[1], "m1", B, 1);   /* another config, canon = the first entry's module */
      uint8_t s5[5][52]; memcpy(s5[0], A, 52); memcpy(s5[1], A, 52); s5[1][50] ^= 0x5a; memcpy(s5[2], A, 52); s5[2][10] ^= 0x01; memcpy(s5[3], B, 52); memcpy(s5[4], A, 52); s5[4][48] ^= 0xff;
      spec_scenario(tm, 2, 0x1111, 1, 1, (const uint8_t (*)[52])s5, (const uint64_t[5]){ 0, 0, 0, 0, 0 }, 5);
      assert(g_sR.draws == 4 && g_sR.spec_draws == 4 && g_sR.spec_built == 1 && g_sR.spec_cfg_nomatch == 1 && g_sR.draws_skipped == 1); }

    /* buffer range: offset so that fewer than 52 bytes remain, exactly at the end, and one that would wrap a 64-bit sum */
    { uint8_t s3[3][52]; memcpy(s3[0], A, 52); memcpy(s3[1], A, 52); memcpy(s3[2], A, 52);
      const uint64_t o3[3] = { 0x4000u - 16u, 0x4000u, 0xFFFFFFFFFFFFFFF0ull };
      spec_scenario(tab2, 2, 0x1111, 1, 1, (const uint8_t (*)[52])s3, o3, 3);
      assert(g_sR.draws == 0 && g_sR.spec_built == 0 && g_sR.spec_draws == 0 && g_sR.spec_cfg_unread == 3);   /* the three offsets are refused without reading (the diagnostic capture of the same buffer is overflow-safe too: this test crashed it before) */ }

    /* LAGFX_SKIP_UBER=1 on the uber pair: an explicit skip is never answered with a replacement module */
    setenv("LAGFX_SKIP_UBER", "1", 1);
    { uint8_t s1[1][52]; memcpy(s1[0], A, 52);
      spec_scenario(tab2, 2, 0x1111, 0, 3, (const uint8_t (*)[52])s1, z, 1);
      assert(g_sR.uber_skip_draws == 1 && g_sR.draws == 0 && g_sR.spec_built == 0 && g_sR.spec_draws == 0); }
    unsetenv("LAGFX_SKIP_UBER");
    puts("PASS: spec_fs on one pipeline object: A->B->C->A reuses slots, unmasked bytes ignored / masked byte decides / one module = one slot, original success never specializes, other VS / 16th slot / bad buffer range / LAGFX_SKIP_UBER keep the failure");
}


/* RUNTIME specialization (arm64_exec_run.c spec_rt_variant): used only after the original pipeline failed, for a config the pre-built table has no entry for (or another pair); one slot per
 * module identity; declined / failed results keep the skipped draw (counted); LAGFX_SPEC_RT=0 and LAGFX_SPEC_FS=0 turn it off; a table match is never answered by the runtime path. */
static void test_exec_spec_rt(void) {
    uint8_t A[52], z[8] = { 0 };
    for (int i = 0; i < 52; i++) A[i] = (uint8_t)(i * 7 + 3);
    static lagfx_specfs_t tab[1]; spec_ent(&tab[0], "unit", A, 1);
    uint8_t s[6][52]; for (int i = 0; i < 6; i++) memset(s[i], 0, 52);
    const uint64_t zo[8] = { 0 };
    (void)z;
    /* 1. original fails, the table has no such config: 0x10, 0x11 (one module), 0x10 again, 0x12 (second module) */
    s[0][0] = 0x10, s[1][0] = 0x11, s[2][0] = 0x10, s[3][0] = 0x12;
    g_rt_calls = g_rt_spv_calls = 0;
    spec_scenario(tab, 1, 0x1111, 1, 4, (const uint8_t (*)[52])s, zo, 4);
    assert(g_sR.draws == 4 && g_sR.spec_draws == 4 && g_sR.spec_rt_built == 2 && g_sR.spec_rt_hit == 2 && g_sR.spec_rt_declined == 0 && g_sR.spec_rt_failed == 0 && g_sR.spec_built == 0);
    assert(g_rt_spv_calls == 2);   /* the SPIR-V is only asked for when a slot has to be made */
    /* 2. declined / failed: the draw stays skipped and is counted */
    s[0][0] = 0x13, s[1][0] = 0x14;
    spec_scenario(tab, 1, 0x1111, 1, 4, (const uint8_t (*)[52])s, zo, 2);
    assert(g_sR.draws == 0 && g_sR.draws_skipped == 2 && g_sR.spec_rt_declined == 1 && g_sR.spec_rt_failed == 1 && g_sR.spec_rt_built == 0);
    /* 3. the table wins: its config is answered by the pre-built module, the runtime callback is not consulted */
    memcpy(s[0], A, 52); g_rt_calls = 0;
    spec_scenario(tab, 1, 0x1111, 1, 4, (const uint8_t (*)[52])s, zo, 1);
    assert(g_sR.draws == 1 && g_sR.spec_built == 1 && g_sR.spec_rt_built == 0 && g_rt_calls == 0);
    /* 4. a pair the table was not built for: the runtime path still works (and the pair miss is counted) */
    s[0][0] = 0x10;
    spec_scenario(tab, 1, 0x9999, 1, 4, (const uint8_t (*)[52])s, zo, 1);
    assert(g_sR.draws == 1 && g_sR.spec_rt_built == 1 && g_sR.spec_pair_miss == 1);
    /* 5. the original builds fine: never specialized */
    g_rt_calls = 0;
    spec_scenario(tab, 1, 0x1111, 0, 4, (const uint8_t (*)[52])s, zo, 1);
    assert(g_sR.draws == 1 && g_sR.spec_rt_built == 0 && g_rt_calls == 0);
    /* 6. switches */
    setenv("LAGFX_SPEC_RT", "0", 1); g_rt_calls = 0;
    spec_scenario(tab, 1, 0x1111, 1, 4, (const uint8_t (*)[52])s, zo, 1);
    assert(g_sR.draws == 0 && g_sR.draws_skipped == 1 && g_sR.spec_rt_built == 0 && g_rt_calls == 0);
    unsetenv("LAGFX_SPEC_RT"); setenv("LAGFX_SPEC_FS", "0", 1);
    spec_scenario(tab, 1, 0x1111, 1, 4, (const uint8_t (*)[52])s, zo, 1);
    assert(g_sR.draws == 0 && g_sR.spec_rt_built == 0 && g_rt_calls == 0);
    unsetenv("LAGFX_SPEC_FS");
    /* 7. the per-pipeline limit of 48 fragment-variant slots (A64_FS_VARIANTS) is NOT the SPIR-V cache's limit (24 entries / 1 MiB, spec_rt.h; the mock here does not use that cache at all): the 49th and 50th
     * distinct module identity of one pipeline object are skipped and counted spec_variant_full (draws_skipped, never a failed build), a config that already owns a slot is still served, and nothing is rebuilt */
    {   static uint8_t sq[51][52]; static uint64_t z51[51];
        for (int i = 0; i < 50; i++) sq[i][0] = (uint8_t)(0x40 + i);
        sq[50][0] = 0x40;
        g_rt_spv_calls = 0;
        spec_scenario(tab, 1, 0x1111, 1, 4, (const uint8_t (*)[52])sq, z51, 51);
        assert(g_sR.spec_rt_built == 48 && g_sR.spec_draws == 49 && g_sR.draws == 49);   /* 48 slots + the repeat of the first config */
        assert(g_sR.spec_variant_full == 2 && g_sR.draws_skipped == 2);                  /* identities 49 and 50 */
        assert(g_sR.spec_rt_hit == 1 && g_sR.spec_rt_failed == 0 && g_sR.spec_build_failed == 0);
        assert(g_rt_spv_calls == 48);                                                     /* the SPIR-V is only asked for when a slot is made: not for the full pipeline's refusals */
    }
    puts("PASS: runtime specialization: only after the original failed, one slot per module identity, table match first, declined / failed counted and skipped, LAGFX_SPEC_RT=0 / LAGFX_SPEC_FS=0 off, the 49th identity of a pipeline is spec_variant_full");
}

static void test_exec_fetch(void) {
    if (!lagfx_vk_fetch_capable(g_dev->vk)) {   /* LAGFX_VK_NO_LOCAL_READ=1 run: the draw is refused and counted, the clear survives */
        setenv("LAGFX_ARM64_EXEC", "1", 1);
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        lagfx_task_entry_t *t = def_task(p, 1);
        build_objects();
        lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
        g_blend.fetch = 1;
        static const double blue[4] = { 0, 0, 1, 1 };
        cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
        exec(p, 1, cb_finish(), true);
        uint8_t img[RT_W * RT_H * 4]; uint32_t w, h;
        assert(p->diag2.exec.pipe.stub_fbfetch == 1 && p->diag2.exec.run.draws_skipped == 1 && p->diag2.exec.run.submit_failed == 0);
        assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h) && px(img, 8, 8) == 0xff0000ffu);
        lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p);
        g_blend.fetch = 0;
        puts("PASS: framebuffer fetch without local read: draw refused and counted, clear kept");
        return;
    }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_blend.fetch = 1;
    static const double blue[4] = { 0, 0, 1, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    uint8_t img[RT_W * RT_H * 4]; uint32_t w, h;
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    assert(R->submit_failed == 0 && R->draws == 2);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h));
    uint32_t v = px(img, 8, 8);   /* clear (0,0,1,1) read back by the FS, +0.5 red per draw: two draws -> red saturates at 1.0 (second draw reads the first draw's result) */
    assert(((v >> 16) & 255) == 255 && ((v >> 8) & 255) == 0 && (v & 255) == 255);
    assert(px(img, 0, 15) == 0xff0000ffu);   /* outside the triangle: the clear colour */
    assert(p->diag2.exec.pipe.fbfetch_draws == 2);
    lagfx_a64_exec_drop_task(p, 1);
    lagfx_a64_exec_free(p);
    unmk(p);
    g_blend.fetch = 0;
    {   /* ONE indexed draw of two overlapping identical triangles: the second fragment must read what the first wrote (0.5 -> 1.0 red) */
        lagfx_protocol_t *q = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        lagfx_task_entry_t *tq = def_task(q, 1);
        build_objects();
        lagfx_a64_exec_set_pipeline_resolver(q, resolver, NULL);
        g_blend.fetch = 1;
        cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw_indexed(REF_IB, 6);
        exec(q, 1, cb_finish(), true);
        assert(q->diag2.exec.run.submit_failed == 0 && q->diag2.exec.run.draws == 1);
        assert(lagfx_a64_exec_readback_texture(q, tq, REF_TEX, img, sizeof img, &w, &h));
        uint32_t v2 = px(img, 8, 8);
        assert(((v2 >> 16) & 255) == 255 && (v2 & 255) == 255);
        /* the split is what makes the overlap correct without the EXT ordering: a legacy pass never has it (lagfx_vk_raster_order), so the draw MUST have been split into ordered sub-draws */
        if (lagfx_vk_render_backend(g_dev->vk) == LAGFX_RENDER_LEGACY) assert(q->diag2.exec.fmt.fbf_split_draws >= 1 && q->diag2.exec.fmt.fbf_split_subdraws >= 2);
        printf("PASS: framebuffer fetch, one draw of overlapping primitives (%s): %llu split draw(s), %llu sub-draw(s), second fragment read the first one's write\n", lagfx_vk_render_backend(g_dev->vk) == LAGFX_RENDER_LEGACY ? "legacy, no rasterization order" : "dynamic", (unsigned long long)q->diag2.exec.fmt.fbf_split_draws, (unsigned long long)q->diag2.exec.fmt.fbf_split_subdraws);
        lagfx_a64_exec_drop_task(q, 1); lagfx_a64_exec_free(q); unmk(q);
        g_blend.fetch = 0;
    }
    {   /* split edge cases (fbf_split_plan): instanced, triangle strip (indexed), and over the split cap. Pixel results hold on both backends (lavapipe executes in order); the COUNTERS pin the legacy behaviour. */
        struct { const char *nm; int kind; uint64_t min_sub; } cs[3] = { { "instanced x2", 0, 2 }, { "indexed triangle strip (4 prims)", 1, 4 }, { "over cap (16385 instances)", 2, 0 } };
        for (int ci = 0; ci < 3; ci++) {
            lagfx_protocol_t *q = mk(LAGFX_PROTO_ARM64_VMAPPLE);
            lagfx_task_entry_t *tq = def_task(q, 1);
            build_objects();
            lagfx_a64_exec_set_pipeline_resolver(q, resolver, NULL);
            g_blend.fetch = 1;
            cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
            if (cs[ci].kind == 0) cb_draw_inst(0, 3, 2, 3); else if (cs[ci].kind == 1) cb_draw_indexed_prim(REF_IB, 6, 4); else cb_draw_inst(0, 3, 16385, 3);
            exec(q, 1, cb_finish(), true);
            const bool refused = cs[ci].kind == 2 && !lagfx_vk_raster_order(g_dev->vk);   /* over the split cap on a backend without rasterization order: refused, never run unordered */
            assert(q->diag2.exec.run.submit_failed == 0 && q->diag2.exec.run.draws == (refused ? 0u : 1u) && q->diag2.exec.run.draws_skipped == (refused ? 1u : 0u));
            assert(lagfx_a64_exec_readback_texture(q, tq, REF_TEX, img, sizeof img, &w, &h));
            if (refused) { assert(px(img, 8, 8) == 0xff0000ffu); goto split_case_done; }   /* the clear survives */
            uint32_t vv = px(img, 8, 8);
            assert(((vv >> 16) & 255) == 255 && (vv & 255) == 255);   /* blue kept, red saturated by the overlapping fragments */
            assert(px(img, 0, 15) == 0xff0000ffu);
            if (!lagfx_vk_raster_order(g_dev->vk)) {
                if (cs[ci].kind == 2) assert(q->diag2.exec.fmt.fbf_split_capped == 1 && q->diag2.exec.fmt.fbf_split_draws == 0);
                else assert(q->diag2.exec.fmt.fbf_split_draws == 1 && q->diag2.exec.fmt.fbf_split_subdraws == cs[ci].min_sub && q->diag2.exec.fmt.fbf_split_capped == 0);
            }
split_case_done:;
            printf("PASS: framebuffer fetch split edge case \"%s\": split_draws=%llu subdraws=%llu capped=%llu\n", cs[ci].nm, (unsigned long long)q->diag2.exec.fmt.fbf_split_draws, (unsigned long long)q->diag2.exec.fmt.fbf_split_subdraws, (unsigned long long)q->diag2.exec.fmt.fbf_split_capped);
            lagfx_a64_exec_drop_task(q, 1); lagfx_a64_exec_free(q); unmk(q);
            g_blend.fetch = 0;
        }
    }
    {   /* indexed strips WITH primitive restart through the framebuffer-fetch split (fbf_split_plan) with face culling: the facing of the odd triangles of a strip counts from the LAST restart, not from
         * the draw start. Each case is compared against the same triangles drawn as a plain list (Metal strip rule: odd triangle (v1, v0, v2)), for both cull modes; on a backend that does not split
         * (rasterization order) the strip goes through one draw and the comparison still has to hold. */
        enum { NC = 3 };
        static const uint16_t R = 0xffffu;
        static const uint16_t si[NC][12] = { { 0, 1, R, 0, 1, 2, 3 }, { 0, 1, 2, R, 0, 1, 2, 3 }, { 0, 1, R, 0, 1, 2, R, 1, 2, 3 } };
        static const uint32_t sn[NC] = { 7, 8, 10 };
        static const uint16_t li[NC][12] = { { 0, 1, 2, 2, 1, 3 }, { 0, 1, 2, 0, 1, 2, 2, 1, 3 }, { 0, 1, 2, 1, 2, 3 } };
        static const uint32_t ln[NC] = { 6, 9, 6 };
        for (int ci = 0; ci < NC; ci++)
            for (uint64_t cull = 1; cull <= 2; cull++) {
                uint8_t imgs[2][RT_W * RT_H * 4];
                for (int mode = 0; mode < 2; mode++) {
                    lagfx_protocol_t *q = mk(LAGFX_PROTO_ARM64_VMAPPLE);
                    lagfx_task_entry_t *tq = def_task(q, 1);
                    build_objects();
                    if (mode == 0) va_write((uint64_t)VPN_IB << 14, si[ci], sn[ci] * 2u); else va_write((uint64_t)VPN_IB << 14, li[ci], ln[ci] * 2u);
                    lagfx_a64_exec_set_pipeline_resolver(q, resolver, NULL);
                    g_blend.fetch = 1;
                    cb_reset(); cb_pass(REF_TEX, 2, blue); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_cmd(107, &cull, 8);
                    cb_draw_indexed_prim(REF_IB, mode == 0 ? sn[ci] : ln[ci], mode == 0 ? 4u : 3u);
                    exec(q, 1, cb_finish(), true);
                    assert(q->diag2.exec.run.submit_failed == 0 && q->diag2.exec.run.draws == 1);
                    assert(lagfx_a64_exec_readback_texture(q, tq, REF_TEX, imgs[mode], sizeof imgs[mode], &w, &h));
                    lagfx_a64_exec_drop_task(q, 1); lagfx_a64_exec_free(q); unmk(q);
                    g_blend.fetch = 0;
                }
                if (memcmp(imgs[0], imgs[1], sizeof imgs[0])) {
                    for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) if (px(imgs[0], x, y) != px(imgs[1], x, y)) { fprintf(stderr, "case %d cull %llu: first difference at (%u,%u) strip %08x list %08x\n", ci, (unsigned long long)cull, x, y, px(imgs[0], x, y), px(imgs[1], x, y)); y = RT_H; break; }
                }
                assert(!memcmp(imgs[0], imgs[1], sizeof imgs[0]));
            }
        puts("PASS: framebuffer fetch, indexed strips with primitive restart and face culling (restart at odd / even positions, two restarts, cull front / back): identical to the same triangles drawn as a list");
    }
    {   /* framebuffer fetch WITH blending on, one draw of overlapping primitives (split on the legacy backend, one draw with rasterization order): the FS output o = dst + (0.5,0,0,0) is
         * then blended ONE + ONE with the destination, so every primitive must see what the previous one left. Expected values from the sequential model, per primitive n (1..4):
         * blue / alpha = 26 * 2^n (26/255 = the clear 0.1 stored as unorm8), red 0.5 after one primitive (128) and saturated after two, green 0. A draw whose primitives read the ORIGINAL destination would stay at 52. */
        const double clr[4] = { 0, 0, 0.1, 0.1 };
        for (int np = 1; np <= 4; np++) {
            lagfx_protocol_t *q = mk(LAGFX_PROTO_ARM64_VMAPPLE);
            lagfx_task_entry_t *tq = def_task(q, 1);
            build_objects();
            { const uint16_t idx[6] = { 0, 1, 2, 0, 1, 2 }; va_write((uint64_t)VPN_IB << 14, idx, sizeof idx); }
            lagfx_a64_exec_set_pipeline_resolver(q, resolver, NULL);
            g_blend.fetch = 1;
            g_blend.set = 1, g_blend.enable = 1, g_blend.sf = g_blend.df = g_blend.saf = g_blend.daf = VK_BLEND_FACTOR_ONE, g_blend.op = g_blend.aop = VK_BLEND_OP_ADD, g_blend.mask = 0xfu, g_blend.mask1 = 0xfu;
            cb_reset(); cb_pass(REF_TEX, 2, clr); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
            cb_draw_indexed_prim(REF_IB, (uint32_t)np + 2u, 4);   /* strip of np + 2 indices: np primitives, all the same triangle */
            exec(q, 1, cb_finish(), true);
            assert(q->diag2.exec.run.submit_failed == 0 && q->diag2.exec.run.draws == 1);
            assert(lagfx_a64_exec_readback_texture(q, tq, REF_TEX, img, sizeof img, &w, &h));
            uint32_t v3 = px(img, 8, 8), want = 26u << np, wantr = np == 1 ? 128u : 255u;
            if (want > 255u) want = 255u;
            const uint32_t gb = v3 & 255, ga = v3 >> 24, gr = (v3 >> 16) & 255, gg = (v3 >> 8) & 255;
            if ((uint32_t)abs((int)gb - (int)want) > 1 || (uint32_t)abs((int)ga - (int)want) > 1 || (uint32_t)abs((int)gr - (int)wantr) > 1 || gg != 0) fprintf(stderr, "fetch + blend, %d primitives: got A%u R%u G%u B%u, want A%u R%u G0 B%u\n", np, ga, gr, gg, gb, want, wantr, want);
            assert((uint32_t)abs((int)gb - (int)want) <= 1 && (uint32_t)abs((int)ga - (int)want) <= 1 && (uint32_t)abs((int)gr - (int)wantr) <= 1 && gg == 0);
            lagfx_a64_exec_drop_task(q, 1); lagfx_a64_exec_free(q); unmk(q);
            g_blend.fetch = 0; g_blend.set = 0;
        }
        puts("PASS: framebuffer fetch with ONE + ONE blending, 1..4 overlapping primitives of one indexed strip draw: each primitive reads the previous one's blended result (sequential model)");
    }
    /* two attachments: BGRA8 slot 0 + RGBA16F slot 1, FS reads BOTH (dest_0 / dest_1 told apart) and writes both */
    {
        lagfx_protocol_t *q = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        lagfx_task_entry_t *tq = def_task(q, 1);
        build_objects();
        lagfx_a64_exec_set_pipeline_resolver(q, resolver, NULL);
        g_blend.fetch = 2; g_blend.set = 0; g_res_tex2 = true;
        const uint32_t refs[2] = { REF_TEX, REF_TEX2 };
        const uint16_t loads[2] = { 2, 2 };
        const double clr[2][4] = { { 0, 0, 1, 1 }, { 0, 1, 0, 1 } };
        cb_reset(); cb_pass_n(refs, loads, clr); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
        exec(q, 1, cb_finish(), true);
        __typeof__(q->diag2.exec.run) *R2 = &q->diag2.exec.run;
        assert(R2->submit_failed == 0 && R2->draws == 1);
        assert(lagfx_a64_exec_readback_texture(q, tq, REF_TEX, img, sizeof img, &w, &h));
        assert(px(img, 8, 8) == GREEN);                         /* slot 0 now holds what slot 1 had (0,1,0,1) */
        uint8_t img8[RT_W * RT_H * 8];
        assert(lagfx_a64_exec_readback_texture(q, tq, REF_TEX2, img8, sizeof img8, &w, &h));
        assert(half_at(img8, 8, 8, 0) == 0x3800 && half_at(img8, 8, 8, 1) == 0 && half_at(img8, 8, 8, 2) == 0x3c00 && half_at(img8, 8, 8, 3) == 0x3c00);   /* slot 0's blue + 0.5 red, FP16 preserved */
        lagfx_a64_exec_drop_task(q, 1); lagfx_a64_exec_free(q); unmk(q);
        g_blend.fetch = 0; g_res_tex2 = false;
    }
    puts("PASS: framebuffer fetch (input attachment 0 = colour attachment 0, two draws read each other's output) on lavapipe");
}

static void test_exec_mrt(void) {
    mrt_case("both attachments written", true, true, 0xfu, 0xfu);
    mrt_case("attachment 1 write mask 0", true, true, 0xfu, 0u);
    mrt_case("only slot 1 attached (slot 0 unused)", false, true, 0xfu, 0xfu);
    g_blend.s1add = 1; mrt_case("slot 1 own blend (additive) while slot 0 is off", true, true, 0xfu, 0xfu); g_blend.s1add = 0;
    g_blend.nomasks = 1; mrt_case("masks not decoded: all slots write", true, true, 0u, 0u); g_blend.nomasks = 0;
    {   /* device without independentBlend: attachment 1 differs -> counted, not silently hidden */
        const uint8_t saved = g_dev->vk->have_independent_blend;
        g_dev->vk->have_independent_blend = 0;
        g_blend.s1add = 1;
        setenv("LAGFX_ARM64_EXEC", "1", 1);
        mrt_case("independentBlend off, differing slot 1", true, true, 0xfu, 0xfu);
        g_blend.s1add = 0; g_dev->vk->have_independent_blend = saved;
    }
    puts("PASS: two colour attachments (BGRA8 + RGBA16Float, original slots, per-slot write masks, unused slot 0) on lavapipe");
}

/* ---- depth / stencil / raster state (tags 26 depth + stencil attachments, 104 107 108 115 119 130), read back pixel by pixel on lavapipe ---- */
#define BLUE   0xff0000ffu
#define REF_VB3   6u
#define VPN_VB3   14u
#define REF_D32   8u    /* Depth32Float 252 */
#define REF_D32S8 9u    /* Depth32Float_Stencil8 260 */
#define REF_S8    21u   /* Stencil8 253 */
#define REF_D16   22u   /* Depth16Unorm 250 */
#define REF_D24S8 23u   /* Depth24Unorm_Stencil8 255 */
#define REF_COLOR_AS_DEPTH REF_TEX2
enum { DSS_LESS_W = 10, DSS_LESS_NW, DSS_GREATER_W, DSS_ALWAYS, DSS_ST_REPLACE, DSS_ST_EQUAL, DSS_ST_INC, DSS_LESSEQ_W, DSS_BAD_SIZE };

static void put_ds_tex(uint32_t ref, uint32_t pay_off, uint32_t mtl_fmt) {
    uint8_t t[220]; memset(t, 0, sizeof t);
    uint64_t tlen = RT_W * RT_H * 4u; uint32_t tvp = 15;
    memcpy(t, &tlen, 8); memcpy(t + 8, &tvp, 4);
    t[12] = 1;
    { uint8_t *mp = t + 12 + 0x18; uint64_t row = RT_W * 4u; uint32_t mw = RT_W, mh = RT_H, md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec = 12 + 0x18 + 36, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 2; d[2] = (uint8_t)(mtl_fmt & 255u); d[3] = (uint8_t)(mtl_fmt >> 8);
    uint32_t w = RT_W, h = RT_H, one = 1;
    memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &one, 4);
    d[16] = 1; d[18] = 1;
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + pay_off, t, tsize);
    entry(ref, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + pay_off);
}
static void w32le(uint8_t *b, uint32_t v) { memcpy(b, &v, 4); }
static void put_dss(uint32_t ref, uint32_t pay_off, uint8_t depth_state, uint32_t ops) {
    uint8_t b[40]; memset(b, 0xaa, sizeof b);
    w32le(b, 4), w32le(b + 4, 40), w32le(b + 8, ref); b[12] = depth_state;
    w32le(b + 16, ops), w32le(b + 20, 0xffu), w32le(b + 24, 0xffu), w32le(b + 28, ops), w32le(b + 32, 0xffu), w32le(b + 36, 0xffu);
    va_write(VA_PAY + pay_off, b, 40);
    entry(ref, LAGFX_A64_OBJ_SERIALIZED, 40, VA_PAY + pay_off);
}
static void build_ds_objects(void) {
    /* 15 vertices (float3): 0 CCW (on screen, y up) z .5 | 3 CCW z .3 | 6 CCW z .7 | 9 CW z .5 | 12 small CCW z .5 */
    const float v[54] = { -.9f, -.9f, .5f,  .9f, -.9f, .5f,  0.f, .9f, .5f,
                          -.9f, -.9f, .3f,  .9f, -.9f, .3f,  0.f, .9f, .3f,
                          -.9f, -.9f, .7f,  .9f, -.9f, .7f,  0.f, .9f, .7f,
                          -.9f, -.9f, .5f,  0.f, .9f, .5f,  .9f, -.9f, .5f,
                          -.3f, -.3f, .5f,  .3f, -.3f, .5f,  0.f, .3f, .5f,
                          -.9f, -.9f, 1.5f,  .9f, -.9f, 1.5f,  0.f, .9f, 1.5f };   /* 15: CCW, z 1.5 = beyond the far plane (depth clip mode) */
    va_write((uint64_t)VPN_VB3 << 14, v, sizeof v);
    put_buffer_object(REF_VB3, 0x500, 0x4000, VPN_VB3);
    uint8_t pl[16] = {0}; uint32_t ptag = 0xe; memcpy(pl, &ptag, 4);
    va_write(VA_PAY + 0x520, pl, 16);
    entry(REF_PIPE2, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x520);
    put_ds_tex(REF_D32, 0x600, 252); put_ds_tex(REF_D32S8, 0x700, 260); put_ds_tex(REF_S8, 0x800, 253); put_ds_tex(REF_D16, 0x900, 250); put_ds_tex(REF_D24S8, 0xa00, 255);
    /* depth state byte: bits 2:0 compare, bit 3 write, bits 5:4 = 3 as the serializer writes them; stencil ops word: compare 7 (Always) | pass op << 9 */
    put_dss(DSS_LESS_W, 0xb00, 0x39, 7); put_dss(DSS_LESS_NW, 0xb40, 0x31, 7); put_dss(DSS_GREATER_W, 0xb80, 0x3c, 7); put_dss(DSS_ALWAYS, 0xbc0, 0x37, 7);
    put_dss(DSS_ST_REPLACE, 0xc00, 0x37, 7u | 2u << 9); put_dss(DSS_ST_EQUAL, 0xc40, 0x37, 2u); put_dss(DSS_ST_INC, 0xc80, 0x37, 7u | 3u << 9); put_dss(DSS_LESSEQ_W, 0xcc0, 0x3b, 7);
    { uint8_t b[36] = {0}; w32le(b, 4), w32le(b + 4, 36); va_write(VA_PAY + 0xd00, b, 36); entry(DSS_BAD_SIZE, LAGFX_A64_OBJ_SERIALIZED, 36, VA_PAY + 0xd00); }
}
static void cb_pass_ds(uint32_t cref, uint16_t cload, uint32_t dref, uint16_t dload, double dclear, uint32_t sref, uint16_t sload, uint32_t sclear) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    uint16_t store = 1;
    if (cref) { uint8_t *c = r + 0x4c; double blue[4] = { 0, 0, 1, 1 }; memcpy(c, &cref, 4); memcpy(c + 20, &cload, 2); memcpy(c + 22, &store, 2); memcpy(c + 0x1c, blue, 32); }
    if (dref) { memcpy(r, &dref, 4); memcpy(r + 0x14, &dload, 2); memcpy(r + 0x16, &store, 2); memcpy(r + 0x1c, &dclear, 8); }
    if (sref) { memcpy(r + 0x28, &sref, 4); memcpy(r + 0x3c, &sload, 2); memcpy(r + 0x3e, &store, 2); memcpy(r + 0x44, &sclear, 4); }
    cb_cmd(26, r, sizeof r);
}
static void cb_dss(uint32_t ref) { cb_cmd(104, &ref, 4); }
static void cb_stref(uint32_t f, uint32_t b) { uint32_t r[2] = { f, b }; cb_cmd(119, r, 8); }
static void cb_u64(uint32_t tag, uint64_t v) { cb_cmd(tag, &v, 8); }
static void cb_bias(float b, float slope, float clamp) { float r[3] = { b, slope, clamp }; cb_cmd(108, r, 12); }
static void cb_viewport_z(double zn, double zf) { double v[6] = { 0, 0, RT_W, RT_H, zn, zf }; cb_cmd(130, v, sizeof v); }
static void cb_use_vb3(void) { cb_viewport(RT_W, RT_H); cb_vbuf(REF_VB3, 0); }

static __typeof__(((lagfx_protocol_t *)0)->diag2.exec.run) g_R;   /* counters of the last ds_run */
static uint64_t g_dss_decoded, g_dss_bad;
static uint32_t g_pix2;                                          /* the second probed pixel of the last ds_run */
/* Builds the command buffer with `build` on a fresh protocol, executes it and returns the pixel at (x, y) of the colour target (16x16 BGRA8: A R G B); (x2, y2) goes to g_pix2. */
static uint32_t ds_run(void (*build)(void), uint32_t x, uint32_t y, uint32_t x2, uint32_t y2) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects(); build_ds_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_ds.on = 1;
    cb_reset(); build();
    exec(p, 1, cb_finish(), true);
    g_R = p->diag2.exec.run;
    g_dss_decoded = g_R.dss_decoded, g_dss_bad = g_R.dss_bad;
    assert(g_R.submit_failed == 0 && g_R.submits == 1);
    uint8_t img[RT_W * RT_H * 4]; uint32_t w, h;
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h));
    uint32_t v = px(img, x, y);
    g_pix2 = px(img, x2, y2);
    lagfx_a64_exec_drop_task(p, 1);
    lagfx_a64_exec_free(p);
    unmk(p);
    g_ds.on = 0;
    return v;
}
#define COLOR_PASS(dref, dload, dclear) cb_pass_ds(REF_TEX, 2, (dref), (dload), (dclear), 0, 0, 0)
#define DRAW_RED(first)   do { cb_pipeline(REF_PIPE);  cb_draw((first), 3); } while (0)
#define DRAW_GREEN(first) do { cb_pipeline(REF_PIPE2); cb_draw((first), 3); } while (0)

/* depth test */
static void b_less_fail(void)  { COLOR_PASS(REF_D32, 2, 1.0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); DRAW_GREEN(6); }      /* 0.7 behind the stored 0.5 */
static void b_less_pass(void)  { COLOR_PASS(REF_D32, 2, 1.0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); DRAW_GREEN(3); }      /* 0.3 in front */
static void b_no_dss(void)     { COLOR_PASS(REF_D32, 2, 1.0); cb_use_vb3(); DRAW_RED(0); DRAW_GREEN(6); }                           /* default state: no depth test, painter's order */
static void b_always_dss(void) { COLOR_PASS(REF_D32, 2, 1.0); cb_use_vb3(); cb_dss(DSS_ALWAYS); DRAW_RED(0); DRAW_GREEN(6); }
static void b_no_write(void)   { COLOR_PASS(REF_D32, 2, 1.0); cb_use_vb3(); cb_dss(DSS_LESS_NW); DRAW_RED(0); DRAW_GREEN(6); }     /* nothing was written: 0.7 < 1.0 passes */
static void b_ref0_resets(void){ COLOR_PASS(REF_D32, 2, 1.0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); cb_dss(0); DRAW_GREEN(6); }   /* ref 0: the default state again */
static void b_clear04_less(void)    { COLOR_PASS(REF_D32, 2, 0.4); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); }                  /* 0.5 is not < 0.4 */
static void b_clear04_greater(void) { COLOR_PASS(REF_D32, 2, 0.4); cb_use_vb3(); cb_dss(DSS_GREATER_W); DRAW_RED(0); }               /* 0.5 > 0.4 */
static void b_clear_clamped(void)   { COLOR_PASS(REF_D32, 2, 7.0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); }                  /* clear depth is clamped to 1 */
static void b_bad_dss(void)    { COLOR_PASS(REF_D32, 2, 1.0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); cb_dss(DSS_BAD_SIZE); DRAW_GREEN(6); }   /* not decodable: back to the default state */
static void b_depth_only_load(void) {   /* pass 1: depth only (clear 1, write 0.5); pass 2: colour + depth Load, a farther triangle must fail */
    cb_pass_ds(0, 0, REF_D32, 2, 1.0, 0, 0, 0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0);
    COLOR_PASS(REF_D32, 1, 0.0); cb_use_vb3(); cb_dss(DSS_LESS_NW); DRAW_GREEN(6);
}
static void b_depth_only_load2(void) {
    cb_pass_ds(0, 0, REF_D32, 2, 1.0, 0, 0, 0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0);
    COLOR_PASS(REF_D32, 1, 0.0); cb_use_vb3(); cb_dss(DSS_LESS_NW); DRAW_GREEN(3);
}
static void b_d16(void)   { COLOR_PASS(REF_D16, 2, 1.0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); DRAW_GREEN(6); }
static void b_d24s8(void) { COLOR_PASS(REF_D24S8, 2, 1.0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); DRAW_GREEN(6); }
static void b_d32s8_depth_only_named(void) { cb_pass_ds(REF_TEX, 2, REF_D32S8, 2, 1.0, 0, 0, 0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); DRAW_GREEN(6); }   /* combined texture, only depth named */
static void b_vp_depth_range(void) { COLOR_PASS(REF_D32, 2, 0.35); cb_viewport_z(0.2, 0.4); cb_vbuf(REF_VB3, 0); cb_dss(DSS_LESS_W); DRAW_RED(0); }   /* z 0.5 -> 0.2 + 0.5 * 0.2 = 0.3 < 0.35 */
static void b_vp_depth_default(void) { COLOR_PASS(REF_D32, 2, 0.35); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); }
/* stencil */
static void st_pass(uint32_t ref) { cb_pass_ds(REF_TEX, 2, REF_D32S8, 2, 1.0, REF_D32S8, 2, 0); cb_use_vb3(); (void)ref; }
static void b_stencil_ref1(void) { st_pass(0); cb_dss(DSS_ST_REPLACE); cb_stref(1, 1); DRAW_RED(12); cb_dss(DSS_ST_EQUAL); cb_stref(1, 1); DRAW_GREEN(0); }
static void b_stencil_ref2(void) { st_pass(0); cb_dss(DSS_ST_REPLACE); cb_stref(1, 1); DRAW_RED(12); cb_dss(DSS_ST_EQUAL); cb_stref(2, 2); DRAW_GREEN(0); }
static void b_stencil_inc(void)  { st_pass(0); cb_dss(DSS_ST_INC); DRAW_RED(12); DRAW_RED(12); cb_dss(DSS_ST_EQUAL); cb_stref(2, 2); DRAW_GREEN(0); }   /* 0 -> 1 -> 2 */
static void b_stencil_inc_ref1(void) { st_pass(0); cb_dss(DSS_ST_INC); DRAW_RED(12); DRAW_RED(12); cb_dss(DSS_ST_EQUAL); cb_stref(1, 1); DRAW_GREEN(0); }
static void b_stencil_clear(void) { cb_pass_ds(REF_TEX, 2, REF_D32S8, 2, 1.0, REF_D32S8, 2, 5); cb_use_vb3(); cb_dss(DSS_ST_EQUAL); cb_stref(5, 5); DRAW_GREEN(0); }   /* the clear value is 5 */
static void b_stencil8_only(void) { cb_pass_ds(REF_TEX, 2, 0, 0, 0.0, REF_S8, 2, 0); cb_use_vb3(); cb_dss(DSS_ST_REPLACE); cb_stref(1, 1); DRAW_RED(12); cb_dss(DSS_ST_EQUAL); DRAW_GREEN(0); }
/* cull / winding (colour-only pass: pipelines still carry the dynamic raster state); tri 0 is CCW on screen, tri 3 (vertex 9) CW */
static uint64_t g_cull, g_wind; static int g_cull_set, g_wind_set; static uint32_t g_tri;
static void b_cull(void) { cb_pass(REF_TEX, 2, (double[4]){ 0, 0, 1, 1 }); cb_use_vb3(); if (g_cull_set) cb_u64(107, g_cull); if (g_wind_set) cb_u64(115, g_wind); DRAW_RED(g_tri); }
/* bias */
static float g_bias;
static void b_bias(void) { COLOR_PASS(REF_D32, 2, 1.0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); cb_bias(g_bias, 0.f, 0.f); cb_dss(DSS_LESS_NW); DRAW_GREEN(0); }

static void test_exec_depth_stencil(void) {
    uint32_t v;
    v = ds_run(b_less_fail, 8, 8, 0, 0);     assert(v == RED && g_pix2 == BLUE && g_R.ds_passes == 1 && g_R.dss_bound == 1 && g_R.ds_draws == 2 && g_dss_decoded == 1 && g_dss_bad == 0);   /* depth test fails: the closer red stays */
    assert(g_R.tag_done[104] == 1 && g_R.extra_attach_ignored == 0 && g_R.ds_attach_unsupported == 0);
    v = ds_run(b_less_pass, 8, 8, 0, 0);     assert(v == GREEN);                     /* depth test passes: green over red */
    v = ds_run(b_no_dss, 8, 8, 0, 0);        assert(v == GREEN && g_R.ds_draws == 0);   /* nothing bound: no depth test even with a depth attachment */
    v = ds_run(b_always_dss, 8, 8, 0, 0);    assert(v == GREEN);
    v = ds_run(b_no_write, 8, 8, 0, 0);      assert(v == GREEN);                     /* depth write off: the first triangle left no depth behind */
    v = ds_run(b_ref0_resets, 8, 8, 0, 0);   assert(v == GREEN);
    v = ds_run(b_bad_dss, 8, 8, 0, 0);       assert(v == GREEN && g_R.dss_bad == 1 && g_R.dss_unresolved == 1);   /* undecodable object: counted, state back to default */
    v = ds_run(b_clear04_less, 8, 8, 0, 0);  assert(v == BLUE);                      /* depth clear value reaches the attachment */
    v = ds_run(b_clear04_greater, 8, 8, 0, 0); assert(v == RED);
    v = ds_run(b_clear_clamped, 8, 8, 0, 0); assert(v == RED);
    v = ds_run(b_depth_only_load, 8, 8, 0, 0);  assert(v == BLUE && g_R.ds_depth_only_passes == 1 && g_R.ds_passes == 2);   /* depth written by a pass with no colour is stored and Loaded */
    v = ds_run(b_depth_only_load2, 8, 8, 0, 0); assert(v == GREEN);
    v = ds_run(b_d16, 8, 8, 0, 0);           assert(v == RED);                       /* Depth16Unorm */
    v = ds_run(b_d24s8, 8, 8, 0, 0);         assert(v == RED);                       /* Depth24Unorm_Stencil8 (or its D32_S8 stand-in) */
    v = ds_run(b_d32s8_depth_only_named, 8, 8, 0, 0); assert(v == RED && g_R.ds_passes == 1);
    v = ds_run(b_vp_depth_range, 8, 8, 0, 0);   assert(v == RED && g_R.viewport_depth_set == 1);
    v = ds_run(b_vp_depth_default, 8, 8, 0, 0); assert(v == BLUE);
    puts("PASS: depth attachment (Depth32Float / 16Unorm / 24S8 / combined, clear value, Load, depth-only pass, test / write / compare, default state, viewport depth range) on lavapipe");

    v = ds_run(b_stencil_ref1, 8, 8, 2, 14);  assert(v == GREEN && g_pix2 == BLUE && g_R.stencil_ref_set == 2);   /* the first triangle wrote 1 into its pixels: only there does the Equal test pass */
    v = ds_run(b_stencil_ref2, 8, 8, 2, 14);  assert(v == RED && g_pix2 == BLUE);
    v = ds_run(b_stencil_inc, 8, 8, 2, 14);   assert(v == GREEN && g_pix2 == BLUE);   /* IncrementClamp twice */
    v = ds_run(b_stencil_inc_ref1, 8, 8, 2, 14); assert(v == RED);
    v = ds_run(b_stencil_clear, 8, 8, 2, 14); assert(v == GREEN && g_pix2 == GREEN);
    v = ds_run(b_stencil8_only, 8, 8, 2, 14); assert(v == GREEN && g_pix2 == BLUE && g_R.ds_passes == 1);   /* Stencil8, no depth aspect */
    puts("PASS: stencil attachment (Replace, IncrementClamp, Equal with reference values, clear value, Stencil8) on lavapipe");

    static const struct { int cs; uint64_t cull; int ws; uint64_t wind; uint32_t tri; bool visible; const char *name; } cc[] = {
        { 0, 0, 0, 0, 0, true,  "default: nothing culled (CCW tri)" },
        { 0, 0, 0, 0, 9, true,  "default: nothing culled (CW tri)" },
        { 1, 2, 0, 0, 0, false, "cull back, default winding CW: the CCW tri is back-facing" },
        { 1, 2, 0, 0, 9, true,  "cull back, default winding CW: the CW tri stays" },
        { 1, 1, 0, 0, 0, true,  "cull front, CW: the CCW tri stays" },
        { 1, 1, 0, 0, 9, false, "cull front, CW: the CW tri is front-facing" },
        { 1, 2, 1, 1, 0, true,  "cull back, winding CCW: the CCW tri is front-facing" },
        { 1, 2, 1, 1, 9, false, "cull back, winding CCW: the CW tri is back-facing" },
        { 1, 0, 0, 0, 9, true,  "explicit cull none" },
    };
    for (unsigned i = 0; i < sizeof cc / sizeof *cc; i++) {
        g_cull_set = cc[i].cs, g_cull = cc[i].cull, g_wind_set = cc[i].ws, g_wind = cc[i].wind, g_tri = cc[i].tri;
        v = ds_run(b_cull, 8, 8, 0, 0);
        if ((v == RED) != cc[i].visible || (!cc[i].visible && v != BLUE)) fprintf(stderr, "cull case %u (%s): pixel 0x%08x\n", i, cc[i].name, v);
        assert((v == RED) == cc[i].visible && (cc[i].visible || v == BLUE));
        assert(g_R.cull_set == (uint64_t)cc[i].cs && g_R.winding_set == (uint64_t)cc[i].ws);
    }
    g_cull_set = g_wind_set = 0;
    puts("PASS: cull mode and front-facing winding (both triangle orientations, front / back / none) on lavapipe");

    g_bias = 0.f;       v = ds_run(b_bias, 8, 8, 0, 0); assert(v == RED && g_R.bias_set == 1);   /* equal depth: Less fails */
    g_bias = -1.0e6f;   v = ds_run(b_bias, 8, 8, 0, 0); assert(v == GREEN);                       /* a negative bias pulls the second triangle in front */
    g_bias = 1.0e6f;    v = ds_run(b_bias, 8, 8, 0, 0); assert(v == RED);
    puts("PASS: depth bias (constant factor, both directions) on lavapipe");
}

/* A pass whose depth attachment is a colour texture / a texture that cannot be one is counted and rendered without depth; render still completes. */
static void b_bad_attach(void) { cb_pass_ds(REF_TEX, 2, REF_COLOR_AS_DEPTH, 2, 1.0, 0, 0, 0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); DRAW_GREEN(6); }

/* ---- fill mode (124), depth clip mode (109), several scissor rects / viewports (118, 131) ---- */
static uint32_t g_rs_mode;
static void b_fill(void)   { COLOR_PASS(0, 0, 0.0); cb_use_vb3(); { uint32_t m[2] = { g_rs_mode, 0 }; cb_cmd(124, m, 8); } DRAW_RED(0); }
static void b_clip(void)   { COLOR_PASS(0, 0, 0.0); cb_use_vb3(); { uint32_t m[2] = { g_rs_mode, 0 }; cb_cmd(109, m, 8); } DRAW_RED(15); }
static void b_clip_bad(void) { COLOR_PASS(0, 0, 0.0); cb_use_vb3(); { uint32_t m[2] = { 7, 0 }; cb_cmd(109, m, 8); } DRAW_RED(0); }
static uint32_t g_rs_nrect, g_rs_head;
static void b_scissors(void) {
    COLOR_PASS(0, 0, 0.0); cb_use_vb3();
    uint64_t rr[12]; memset(rr, 0xee, sizeof rr);   /* header bytes, then rects: the first is the left half, the second (when sent) the right half */
    uint64_t *r0 = rr + g_rs_head / 8u; r0[0] = 0, r0[1] = 0, r0[2] = 8, r0[3] = RT_H;
    if (g_rs_nrect > 1) r0[4] = 8, r0[5] = 0, r0[6] = 8, r0[7] = RT_H;
    cb_cmd(118, rr, g_rs_head + 32u * g_rs_nrect); DRAW_RED(0);
}
static void b_viewports(void) {
    COLOR_PASS(0, 0, 0.0); cb_viewport(RT_W, RT_H); cb_vbuf(REF_VB3, 0);
    double vv[12]; memset(vv, 0, sizeof vv);   /* 48 bytes per viewport; header bytes first when g_rs_head */
    uint8_t buf[16 + 96]; memset(buf, 0xee, sizeof buf);
    double a[6] = { 0, 0, 8, RT_H, 0, 1 }, b[6] = { 8, 0, 8, RT_H, 0, 1 };
    memcpy(buf + g_rs_head, a, 48); if (g_rs_nrect > 1) memcpy(buf + g_rs_head + 48, b, 48);
    cb_cmd(131, buf, g_rs_head + 48u * g_rs_nrect); DRAW_RED(0);
}
static void test_exec_raster_state(void) {
    const bool poly = g_dev->vk->have_raster_poly_dyn, clamp = g_dev->vk->have_raster_clamp_dyn;
    uint32_t v;
    g_rs_mode = 0; v = ds_run(b_fill, 8, 8, 8, 14);
    assert(v == RED && g_pix2 == RED && g_R.tag_done[124] == 1 && g_R.tag_unsup[124] == 0 && g_R.raster_fill_set == (poly ? 1u : 0u) && g_R.raster_default_noop == (poly ? 0u : 1u));   /* mode 0 = fill: the default */
    g_rs_mode = 1; v = ds_run(b_fill, 8, 8, 8, 15);
    if (poly) assert(v == BLUE && g_pix2 == RED && g_R.tag_done[124] == 1 && g_R.raster_fill_set == 1 && g_R.raster_ext_unsup == 0);   /* lines: the inside stays empty, the bottom edge is drawn */
    else assert(v == RED && g_R.tag_unsup[124] == 1 && g_R.tag_done[124] == 0 && g_R.raster_ext_unsup == 1);    /* not applied and said so: still filled */
    g_rs_mode = 0; v = ds_run(b_clip, 8, 8, 0, 0);
    assert(v == BLUE && g_R.tag_done[109] == 1 && g_R.draws == 1);   /* clip (default): a triangle beyond the far plane is not drawn */
    g_rs_mode = 1; v = ds_run(b_clip, 8, 8, 0, 0);
    if (clamp) assert(v == RED && g_R.tag_done[109] == 1 && g_R.raster_clip_set == 1);   /* clamp: it is drawn, depth clamped to the viewport range */
    else assert(v == BLUE && g_R.tag_unsup[109] == 1 && g_R.raster_ext_unsup == 1);
    v = ds_run(b_clip_bad, 8, 8, 0, 0); assert(v == RED && g_R.tag_unsup[109] == 1 && g_R.bad_rec >= 1);   /* an unknown mode is refused, state untouched */
    puts(poly || clamp ? "PASS: fill mode and depth clip mode applied (dynamic polygon mode / depth clamp) on lavapipe" : "PASS: fill mode and depth clip mode: default accepted, non-default unsupported and counted (device without the opt-in)");

    static const struct { uint32_t head, n; bool ok, partial; } sc[] = { { 0, 1, true, false }, { 8, 1, true, false }, { 0, 2, true, true }, { 16, 2, true, true } };
    for (unsigned i = 0; i < sizeof sc / sizeof *sc; i++) {
        g_rs_head = sc[i].head, g_rs_nrect = sc[i].n;
        v = ds_run(b_scissors, 4, 8, 12, 8);
        assert(v == RED && g_pix2 == BLUE);   /* rect 0 (left half) applies, the second rect is not used */
        assert(g_R.tag_done[118] == (sc[i].partial ? 0u : 1u) && g_R.tag_partial[118] == (sc[i].partial ? 1u : 0u) && g_R.scissor_multi == (sc[i].partial ? 1u : 0u));
        g_rs_head = sc[i].head, g_rs_nrect = sc[i].n;
        v = ds_run(b_viewports, 4, 8, 12, 8);
        assert(v == RED && g_pix2 == BLUE);
        assert(g_R.tag_done[131] == (sc[i].partial ? 0u : 1u) && g_R.tag_partial[131] == (sc[i].partial ? 1u : 0u) && g_R.viewport_multi == (sc[i].partial ? 1u : 0u));
    }
    g_rs_head = 0, g_rs_nrect = 0; v = ds_run(b_scissors, 4, 8, 12, 8);
    assert(v == RED && g_R.tag_unsup[118] == 1);   /* no rectangle: counted, nothing applied */
    puts("PASS: setScissorRects / setViewports: one entry (with or without a header) = tags 117 / 130, several = the first entry only and counted as partial, none = unsupported");
}
static void test_exec_depth_unsupported(void) {
    uint32_t v = ds_run(b_bad_attach, 8, 8, 0, 0);
    assert(v == GREEN && g_R.ds_attach_unsupported == 1 && g_R.ds_passes == 0 && g_R.draws == 2);   /* no depth attachment: painter's order, nothing aborted */
    puts("PASS: a depth attachment that is not a depth texture is counted and ignored");
}

int main(void) {
    /* explained: a fragment shader that writes colour output 0 while the pass leaves slot 0 empty (mrt_case "only slot 1 attached"): Vulkan discards that output; the layer says so as a warning */
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    /* explained: a depth-only pass (one unused colour slot) whose fragment shader still declares a colour output; the layer warns, Vulkan discards the output */
    lagfx_test_validation_allow("Undefined-Value-ShaderFragmentOutputMismatch");
    /* explained by the layer's age (see validation-control.h), only while the installed layer predates local read */
    lagfx_test_validation_allow_old_layer_localread();
    /* ARM rasterization-order flag on a dynamic pipeline (VUID ...flags-06482): the layer rejects it without knowing the ARM/EXT rasterization-order extension form */
    if (lagfx_test_validation_layer_version() && lagfx_test_validation_layer_version() < VK_MAKE_API_VERSION(0, 1, 3, 287)) lagfx_test_validation_allow("VUID-VkGraphicsPipelineCreateInfo-flags-06482");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    test_objects();
#ifdef LAGFX_HAVE_VULKAN
    if (g_dev->vk && g_dev->vk->initialized) {
        test_exec_disabled();
        test_exec_render();
        test_exec_vbuf_ref_offset();
        test_exec_vbuf_stride_tags();
        test_exec_blend();
        test_exec_mrt();
        test_exec_fail_cache();
        test_exec_fail_bundle_built_desc();
        test_exec_skip_uber();
        test_exec_spec_fs(); test_exec_spec_fs_pso(); test_exec_spec_rt();
        test_exec_fetch();
        test_exec_depth_stencil();
        test_exec_raster_state();
        test_exec_depth_unsupported();
        test_exec_no_resolver_and_pending();
        if (lagfx_test_validation_expect(g_dev->vk, "arm64-exec-run") != 0) { puts("FAIL: validation"); return 1; }
        if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
        if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
        if (g_fs_half) vkDestroyShaderModule(g_dev->vk->device, g_fs_half, NULL);
        if (g_fs_mrt) vkDestroyShaderModule(g_dev->vk->device, g_fs_mrt, NULL);
        if (g_vs3) vkDestroyShaderModule(g_dev->vk->device, g_vs3, NULL);
        if (g_fs_green) vkDestroyShaderModule(g_dev->vk->device, g_fs_green, NULL);
        if (g_fs_fetch) vkDestroyShaderModule(g_dev->vk->device, g_fs_fetch, NULL);   /* test-owned modules that were never destroyed (VUID-vkDestroyDevice-device-05137), found with a create/destroy trace */
        if (g_fs_fetch2) vkDestroyShaderModule(g_dev->vk->device, g_fs_fetch2, NULL);
        if (g_fetch_pl) vkDestroyPipelineLayout(g_dev->vk->device, g_fetch_pl, NULL);
        if (g_fetch_dsl) vkDestroyDescriptorSetLayout(g_dev->vk->device, g_fetch_dsl, NULL);
        if (g_fetch2_pl) vkDestroyPipelineLayout(g_dev->vk->device, g_fetch2_pl, NULL);
        if (g_fetch2_dsl) vkDestroyDescriptorSetLayout(g_dev->vk->device, g_fetch2_dsl, NULL);
    } else {
        puts("SKIP: no Vulkan device; execution tests not run");
        lagfx_device_free(g_dev); free(g_mem);
        return 77;
    }
#else
    puts("SKIP: built without Vulkan");
    return 77;
#endif
    lagfx_device_free(g_dev);
    free(g_mem);
    return 0;
}
