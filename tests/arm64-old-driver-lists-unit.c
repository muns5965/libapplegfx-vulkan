#include "protocol/state.h"
#include "protocol/protocol.h"
#include "protocol/arm64_resources.h"
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"
#include "protocol/arm64_objects.h"
#include "dispatchers/channel_0_dispatcher.h"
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

#define REF 3u
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s (line %d)\n", m, __LINE__); fails++; } else printf("PASS %s\n", m); } while (0)

static lagfx_task_entry_t *def_task(lagfx_protocol_t *p, uint32_t task, bool root, bool live) {
    lagfx_task_entry_t *t = lagfx_protocol_alloc_task_slot(p);
    assert(t);
    t->id = task; t->live = live; t->root_page_pfn = root ? ROOT_PFN : 0;   /* what 0x38 leaves: no lists */
    return t;
}
static void put_entry(uint64_t table, uint32_t ref, uint32_t a, uint32_t b, uint32_t c) { uint32_t e[3] = {a, b, c}; va_write(table + ref * 12u, e, 12); }
static bool send_0x44(lagfx_protocol_t *p, uint32_t task, uint64_t objs, uint32_t olen) {
    uint32_t pl[7] = { task, (uint32_t)objs, (uint32_t)(objs >> 32), 0, 0, olen, 0 };
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h);
    h.opcode = 0x44; h.payload = (const uint8_t *)pl; h.payload_size = sizeof pl;
    return lagfx_define_task_lists(p, &h);
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    uint32_t e[3];

    { /* macOS 14: 0x38 only. Nothing happens at definition time; the first read of the table applies the fallback at task offset 0x4000. */
        lagfx_protocol_t *p = mk(); lagfx_task_entry_t *t = def_task(p, 1, true, true);
        put_entry(0x4000, REF, 0x0101, 0xaaaa, 0xbbbb);
        CHECK(!t->lists_set && !t->lists_fallback && !t->objects_addr, "0x38 alone sets no lists (the fallback is not applied at definition time)");
        CHECK(lagfx_a64_objects_read_entry(p, t, REF, e) && e[0] == 0x0101 && e[1] == 0xaaaa && e[2] == 0xbbbb, "old driver: object entry read from task offset 0x4000");
        CHECK(t->lists_set && t->lists_fallback && t->objects_addr == 0x4000 && t->objects_len == 0, "old driver: fallback recorded (objects 0x4000, no length bound, marked as fallback)");
        CHECK(!lagfx_a64_objects_read_entry(p, t, 0, e), "ref 0 is still never an object");
    }
    { /* macOS 15: 0x44 arrives first with its own list address; the fallback never applies */
        lagfx_protocol_t *p = mk(); lagfx_task_entry_t *t = def_task(p, 1, true, true);
        CHECK(send_0x44(p, 1, 0x100, 0), "0x44 accepted");
        put_entry(0x100, REF, 0x0202, 1, 2); put_entry(0x4000, REF, 0xdead, 0xdead, 0xdead);
        CHECK(lagfx_a64_objects_read_entry(p, t, REF, e) && e[0] == 0x0202, "new driver: entry read from the 0x44 address, not from 0x4000");
        CHECK(t->lists_set && !t->lists_fallback && t->objects_addr == 0x100, "new driver: no fallback marked, address untouched");
    }
    { /* 0x44 not yet arrived when nothing needs the table: a later 0x44 is the real answer (a macOS 15 guest is never classified early) */
        lagfx_protocol_t *p = mk(); lagfx_task_entry_t *t = def_task(p, 1, true, true);
        CHECK(!t->lists_set, "before any use the task has no lists");
        CHECK(send_0x44(p, 1, 0x100, 0) && t->lists_set && !t->lists_fallback && t->objects_addr == 0x100, "0x44 after definition and before any use wins cleanly");
    }
    { /* a real 0x44 AFTER the fallback was used: the real lists replace it, fallback flag cleared, the next read uses the new table */
        lagfx_protocol_t *p = mk(); lagfx_task_entry_t *t = def_task(p, 1, true, true);
        put_entry(0x4000, REF, 0x0303, 0, 0); put_entry(0x100, REF, 0x0404, 0, 0);
        CHECK(lagfx_a64_objects_read_entry(p, t, REF, e) && e[0] == 0x0303 && t->lists_fallback, "fallback in use first");
        CHECK(send_0x44(p, 1, 0x100, 0), "late 0x44 accepted");
        CHECK(t->lists_set && !t->lists_fallback && t->objects_addr == 0x100, "late 0x44: real lists replace the fallback, flag cleared");
        CHECK(lagfx_a64_objects_read_entry(p, t, REF, e) && e[0] == 0x0404, "late 0x44: the next read uses the new table");
    }
    { /* no fallback for a task that is not usable */
        lagfx_protocol_t *p = mk();
        lagfx_task_entry_t *noroot = def_task(p, 1, false, true), *dead = def_task(p, 2, true, false);
        put_entry(0x4000, REF, 1, 2, 3);
        CHECK(!lagfx_a64_objects_read_entry(p, noroot, REF, e) && !noroot->lists_set, "no root page: no fallback");
        CHECK(!lagfx_a64_objects_read_entry(p, dead, REF, e) && !dead->lists_set, "slot not live: no fallback");
        CHECK(!lagfx_task_lists_ready(NULL), "NULL task is not ready");
    }
    printf(fails ? "RESULT FAIL %d\n" : "RESULT pass\n", fails);
    lagfx_device_free(g_dev); free(g_mem);
    return fails != 0;
}
