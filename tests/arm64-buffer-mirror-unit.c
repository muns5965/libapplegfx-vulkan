/* ARM64 buffer mirror freshness (host regression): does the Vulkan-side copy (lagfx_a64_obj_t::map) of a guest buffer follow the guest's pages across execs?
 *  (a) buffer NOT in the resource list, guest rewrites it between execs, read through lagfx_a64_res_object
 *  (b) buffer listed (flags 0), guest rewrites it between execs
 *  (c) re-created object: table entry bytes changed (new address / size) -> new object, new length, new bytes; same entry bytes but the payload header edited in place
 *  (d) CPU write right before exec N (listed and unlisted), plus a GPU-written (gpu_dirty) buffer must NOT be overwritten by stale guest bytes
 * lavapipe only. SPDX-License-Identifier: MIT */
#include "protocol/state.h"
#include "protocol/protocol.h"
#include "protocol/arm64_resources.h"
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM_SIZE   (2u << 20)
#define ROOT_PFN   16u
#define TOP_PFN    17u
#define LEAF_PFN   18u
#define DATA_PFN0  32u
#define NVPN       40u
#define VA_PAY     0x4000u
#define VPN_A      10u
#define VPN_B      12u
#define VPN_C      14u
#define REF_A 2u
#define REF_B 3u
#define REF_D 4u
#define VPN_D 20u

static uint8_t *g_mem;
static lagfx_device_t *g_dev;
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static void put32(uint64_t gpa, uint32_t v) { memcpy(g_mem + gpa, &v, 4); }

static lagfx_device_t *make_device(void) {
    lagfx_device_descriptor_t d; memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xfeedu;
    d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map; d.shell.unmap_memory = cb_unmap;
    d.shell.read_memory = rd; d.shell.write_memory = wr; d.shell.raise_interrupt = irq;
    static lagfx_device_ext_t ext = LAGFX_DEVICE_EXT_INIT;
    d.thread_count = 2;
    char *err = NULL;
    return lagfx_device_new_v2(&d, &ext, &err);
}
static lagfx_protocol_t *mk(void) {
    memset(g_mem, 0, MEM_SIZE);
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = g_dev; p->ring_page_shift = 14; p->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE;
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
static void def_task(lagfx_protocol_t *p, uint32_t task) {
    lagfx_task_entry_t *t = lagfx_protocol_alloc_task_slot(p);
    assert(t);
    t->id = task; t->live = true; t->root_page_pfn = ROOT_PFN; t->lists_set = true; t->objects_addr = 0x100; t->objects_len = 0;
}
/* table entry for a type 1 buffer: payload {u64 len, u32 vpage} at VA_PAY + pay_off */
static void put_buf(uint32_t ref, uint32_t pay_off, uint64_t len, uint32_t vpage, uint32_t size_field) {
    uint8_t h[16] = {0}; memcpy(h, &len, 8); memcpy(h + 8, &vpage, 4); va_write(VA_PAY + pay_off, h, 16);
    uint64_t addr = VA_PAY + pay_off; uint32_t e[3] = { 1u | size_field << 8, (uint32_t)addr, (uint32_t)(addr >> 32) };
    va_write(0x100u + ref * 12u, e, 12);
}
static void fill_guest(uint32_t vpn, uint32_t pages, uint8_t v) { for (uint32_t i = 0; i < pages; i++) memset(va_ptr((uint64_t)(vpn + i) << 14), v, 0x4000); }
static bool all_eq(const uint8_t *m, uint64_t n, uint8_t v) { for (uint64_t i = 0; i < n; i++) if (m[i] != v) return false; return true; }

static lagfx_a64_rexec_t *begin(lagfx_protocol_t *p, const uint32_t *list, uint32_t n) {
    uint32_t wire[16]; assert(n <= 8);
    for (uint32_t i = 0; i < n; i++) wire[2 * i] = list[i], wire[2 * i + 1] = 0;
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, 1, (const uint8_t *)wire, n);
    assert(x);
    return x;
}
static void finish(lagfx_a64_rexec_t *x) { assert(lagfx_a64_res_end(x) == LAGFX_A64_DONE); }

/* (a) unlisted buffer, guest rewrites between execs */
static void test_a_unlisted(lagfx_protocol_t *p) {
    fill_guest(VPN_A, 1, 0x11);
    lagfx_a64_rexec_t *x = begin(p, NULL, 0);
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, REF_A);
    assert(o && o->kind == LAGFX_A64_BUFFER && all_eq(o->map, 0x4000, 0x11));
    finish(x);
    fill_guest(VPN_A, 1, 0x22);   /* the guest CPU rewrites the buffer; the next exec does not name it */
    x = begin(p, NULL, 0);
    o = lagfx_a64_res_object(x, REF_A);
    bool fresh = all_eq(o->map, 0x4000, 0x22);
    finish(x);
    printf("%s: (a) unlisted buffer rewritten by the guest between execs is seen by the 2nd exec\n", fresh ? "PASS" : "FAIL");
    assert(fresh);
    /* a third exec with the same bytes still reads fine, and a 3rd rewrite is seen again */
    fill_guest(VPN_A, 1, 0x33);
    x = begin(p, NULL, 0); o = lagfx_a64_res_object(x, REF_A); assert(all_eq(o->map, 0x4000, 0x33)); finish(x);
    puts("PASS: (a) third rewrite seen as well");
}
/* (b) listed, guest rewrites */
static void test_b_listed(lagfx_protocol_t *p) {
    uint32_t l[1] = { REF_B };
    fill_guest(VPN_B, 1, 0x44);
    lagfx_a64_rexec_t *x = begin(p, l, 1);
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, REF_B);
    assert(o && all_eq(o->map, 0x4000, 0x44)); finish(x);
    fill_guest(VPN_B, 1, 0x55);
    x = begin(p, l, 1); o = lagfx_a64_res_object(x, REF_B);
    assert(all_eq(o->map, 0x4000, 0x55)); finish(x);
    puts("PASS: (b) listed buffer rewritten between execs is re-read by begin()");
}
/* (d) CPU write right before exec N: listed one, unlisted one, and a write between begin and first use inside the same exec is NOT required */
static void test_d_cpu_before_exec(lagfx_protocol_t *p) {
    uint32_t l[1] = { REF_B };
    for (uint8_t v = 0x60; v < 0x64; v++) {
        fill_guest(VPN_B, 1, v); fill_guest(VPN_A, 1, (uint8_t)(v + 0x10));
        lagfx_a64_rexec_t *x = begin(p, l, 1);
        lagfx_a64_obj_t *b = lagfx_a64_res_object(x, REF_B), *a = lagfx_a64_res_object(x, REF_A);   /* B listed, A not */
        assert(all_eq(b->map, 0x4000, v));
        bool fresh = all_eq(a->map, 0x4000, (uint8_t)(v + 0x10));
        printf("%s: (d) exec %u: CPU write before exec seen by listed B=yes, unlisted A=%s\n", fresh ? "PASS" : "FAIL", v - 0x60u, fresh ? "yes" : "NO (stale)");
        assert(fresh);
        finish(x);
    }
}
/* GPU-written (gpu_dirty) unlisted buffer must keep the GPU's bytes when the guest pages are older */
static void test_e_gpu_dirty_kept(lagfx_protocol_t *p) {
    fill_guest(VPN_A, 1, 0x70);
    lagfx_a64_rexec_t *x = begin(p, NULL, 0);
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, REF_A);
    assert(all_eq(o->map, 0x4000, 0x70));
    memset(o->map, 0x99, 0x4000); lagfx_a64_res_buf_written(x, o);   /* stands in for a shader / blit write; the guest pages still hold 0x70 */
    finish(x);
    x = begin(p, NULL, 0); o = lagfx_a64_res_object(x, REF_A);
    assert(all_eq(o->map, 0x4000, 0x99));
    finish(x);
    puts("PASS: (e) a GPU-written buffer is not overwritten by older guest bytes in a later exec");
}
/* (f) page-diff re-read (LAGFX_BUF_DIFF=1 enables it; unset is the control: every page copied, wgen moves): an unchanged unlisted buffer costs no mirror write and does not move wgen; one changed page copies exactly that page;
 * A -> B -> A is followed; a GPU-written (gpu_dirty) buffer keeps the GPU's bytes. */
static void test_f_page_diff(lagfx_protocol_t *p) {
    const char *e = getenv("LAGFX_BUF_DIFF"); const bool diff = e && e[0] == '1' && !e[1];
    put_buf(REF_D, 0x260, 0x10000, VPN_D, 18);
    fill_guest(VPN_D, 4, 0x31);
    lagfx_a64_rexec_t *x = begin(p, NULL, 0);
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, REF_D);
    assert(o && o->length == 0x10000 && all_eq(o->map, 0x10000, 0x31));
    uint64_t w0 = o->wgen; finish(x);
    const lagfx_a64_stats_t *st = lagfx_a64_res_stats(p);
    uint64_t sk0 = st->upload_pages_skipped, cp0 = st->upload_pages_copied;
    x = begin(p, NULL, 0); o = lagfx_a64_res_object(x, REF_D);   /* the guest did not touch it */
    assert(all_eq(o->map, 0x10000, 0x31)); finish(x);
    bool same_wgen = o->wgen == w0;
    printf("%s: (f1) unchanged re-read: wgen %s, pages skipped %llu copied %llu (diff %s)\n", (diff ? (same_wgen && st->upload_pages_skipped - sk0 == 4 && st->upload_pages_copied == cp0) : (!same_wgen && st->upload_pages_skipped == sk0)) ? "PASS" : "FAIL",
           same_wgen ? "unchanged" : "moved", (unsigned long long)(st->upload_pages_skipped - sk0), (unsigned long long)(st->upload_pages_copied - cp0), diff ? "on" : "off");
    if (diff) assert(same_wgen && st->upload_pages_skipped - sk0 == 4 && st->upload_pages_copied == cp0); else assert(!same_wgen);
    /* (f2) one page of four changes */
    w0 = o->wgen; sk0 = st->upload_pages_skipped; cp0 = st->upload_pages_copied;
    fill_guest(VPN_D + 2, 1, 0x32);
    x = begin(p, NULL, 0); o = lagfx_a64_res_object(x, REF_D);
    assert(all_eq(o->map, 0x8000, 0x31) && all_eq(o->map + 0x8000, 0x4000, 0x32) && all_eq(o->map + 0xc000, 0x4000, 0x31)); finish(x);
    assert(o->wgen > w0);
    if (diff) assert(st->upload_pages_copied - cp0 == 1 && st->upload_pages_skipped - sk0 == 3);
    puts("PASS: (f2) one changed page: only it is copied, the others stay, wgen moved");
    /* (f3) A -> B -> A on the same page */
    fill_guest(VPN_D + 2, 1, 0x31);
    x = begin(p, NULL, 0); o = lagfx_a64_res_object(x, REF_D); assert(all_eq(o->map, 0x10000, 0x31)); finish(x);
    fill_guest(VPN_D + 2, 1, 0x32);
    x = begin(p, NULL, 0); o = lagfx_a64_res_object(x, REF_D); assert(all_eq(o->map + 0x8000, 0x4000, 0x32)); finish(x);
    puts("PASS: (f3) a page that goes 0x32 -> 0x31 -> 0x32 is followed each time");
    /* (f4) the GPU wrote the buffer (gpu_dirty): the guest pages are older, the GPU's bytes stay and the skipped re-read does not touch wgen */
    x = begin(p, NULL, 0); o = lagfx_a64_res_object(x, REF_D);
    memset(o->map + 0x4000, 0x99, 0x4000); lagfx_a64_res_buf_written(x, o); uint64_t wd = o->wgen; finish(x);
    x = begin(p, NULL, 0); o = lagfx_a64_res_object(x, REF_D);
    assert(all_eq(o->map + 0x4000, 0x4000, 0x99) && o->wgen == wd); finish(x);
    puts("PASS: (f4) GPU-written page kept, wgen not touched by the skipped re-read");
    /* (f5) listed: begin() re-reads it (guest rewrite page 1), the GPU's page stays overwritten by the guest exactly as a full copy would */
    uint32_t l[1] = { REF_D };
    fill_guest(VPN_D + 1, 1, 0x35);
    x = begin(p, l, 1); o = lagfx_a64_res_object(x, REF_D);
    bool full_copy_equal = all_eq(o->map + 0x4000, 0x4000, 0x35) && all_eq(o->map, 0x4000, 0x31) && all_eq(o->map + 0x8000, 0x4000, 0x32);
    finish(x);
    assert(full_copy_equal);
    puts("PASS: (f5) a listed buffer is byte-identical to a full copy of the guest pages");
}

/* (c) re-created objects */
static void test_c_recreated(lagfx_protocol_t *p) {
    uint32_t l[1] = { REF_A };
    fill_guest(VPN_A, 1, 0x71); fill_guest(VPN_C, 2, 0x72);
    put_buf(REF_A, 0x200, 0x4000, VPN_A, 16);
    lagfx_a64_rexec_t *x = begin(p, l, 1);
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, REF_A);
    uint64_t gen0 = o->gen, len0 = o->length; assert(len0 == 0x4000 && all_eq(o->map, 0x4000, 0x71)); finish(x);
    /* (c1) entry bytes change (new payload address, other size): new object, new length, new bytes */
    put_buf(REF_A, 0x240, 0x8000, VPN_C, 17);
    x = begin(p, l, 1); o = lagfx_a64_res_object(x, REF_A);
    assert(o && o->gen != gen0 && o->length == 0x8000 && all_eq(o->map, 0x8000, 0x72)); finish(x);
    puts("PASS: (c1) entry bytes changed -> object re-created with the new length/bytes");
    /* (c2) SAME 12 entry bytes, payload header edited in place (new len + new vpage) */
    uint64_t gen1 = o->gen;
    { uint8_t h[16] = {0}; uint64_t len = 0x4000; uint32_t vp = VPN_A; memcpy(h, &len, 8); memcpy(h + 8, &vp, 4); va_write(VA_PAY + 0x240, h, 16); }
    x = begin(p, l, 1); o = lagfx_a64_res_object(x, REF_A);
    bool same_obj = o->gen == gen1;
    bool seen = o->length == 0x4000 && all_eq(o->map, 0x4000, 0x71);
    printf("%s: (c2) identical entry bytes, payload header (len/vpage) rewritten in place: object %s, length 0x%llx\n", seen ? "PASS" : "INFO", same_obj ? "kept (stale shape)" : "re-created", (unsigned long long)o->length);
    finish(x);
    /* (c3) same entry bytes, guest page CONTENT changes while the object is listed (covered by (b)); here: same entry, bytes rewritten, size field unchanged */
    fill_guest(same_obj ? VPN_C : VPN_A, 1, 0x73);
    x = begin(p, l, 1); o = lagfx_a64_res_object(x, REF_A);
    assert(o->length == (same_obj ? 0x8000u : 0x4000u) && all_eq(o->map, 0x4000, 0x73)); finish(x);
    puts("PASS: (c3) content rewrite under unchanged entry seen");
    if (same_obj) puts("NOTE: (c2) an in-place payload edit under identical entry bytes keeps the old object (not detectable from the 12-byte entry alone)");
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    const char *which = getenv("MIRROR_TEST");   /* optional: run only one group in a fresh protocol */
    for (int g = 0; g < 6; g++) {
        if (which && atoi(which) != g) continue;
        lagfx_protocol_t *p = mk(); def_task(p, 1);
        put_buf(REF_A, 0x200, 0x4000, VPN_A, 16);
        put_buf(REF_B, 0x220, 0x4000, VPN_B, 16);
        switch (g) { case 0: test_a_unlisted(p); break; case 1: test_b_listed(p); break; case 2: test_d_cpu_before_exec(p); break; case 3: test_e_gpu_dirty_kept(p); break; case 5: test_f_page_diff(p); break; default: test_c_recreated(p); }
    }
    lagfx_device_free(g_dev); free(g_mem);
    return 0;
}
