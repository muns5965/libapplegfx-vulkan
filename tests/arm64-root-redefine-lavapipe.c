/* A task gets a NEW root_page_pfn (CmdDefineHostTask 0x38 on an existing task): are objects built from the OLD address space returned afterwards?
 * Two backends are observed with the same scenario driver:
 *   mirror - the Vulkan mirror manager (arm64_resources.c: objs keyed {task, ref}, lagfx_a64_res_begin / lagfx_a64_res_object)
 *   cache  - the plain per-task object cache (arm64_objects.c, compares root_pfn), with a fake create op that records what it read
 * Guest RAM holds TWO address spaces (root A, root B) with IDENTICAL object tables / payload headers at the same VAs; only the DATA pages differ (A = 0xAA, B = 0xBB).
 * The commands are the real handlers: lagfx_define_host_task (0x38) and lagfx_define_task_lists (0x44); 0x20 is replayed exactly as channel_compute_dispatcher.c
 * does it (that handler is static): active_objects.count = 0 + lagfx_a64_exec_drop_task(p, slot >> 1).
 * "Correct" = after a root change the object is a NEW one (new generation) whose bytes come from address space B.
 * A test that exposes a still-open defect is marked EXPECTEDFAIL (assertion printed, exit 0; UNEXPECTEDPASS exits 1). None is open now: the mirror fix (obj root_pfn, arm64_resources.c) turned all six former mirror EXPECTEDFAILs into PASS.
 * lavapipe (CPU Vulkan) only. SPDX-License-Identifier: MIT */
#include "protocol/state.h"
#include "protocol/protocol.h"
#include "protocol/arm64_resources.h"
#include "protocol/arm64_objects.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/arm64_exec_decode.h"
#include "protocol/opcodes.h"
#include "dispatchers/channel_0_dispatcher.h"
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM_SIZE 0x800000u
#define PFN_ROOT(s) ((s) ? 19u : 16u)
#define PFN_TOP(s)  ((s) ? 20u : 17u)
#define PFN_LEAF(s) ((s) ? 21u : 18u)
#define PFN_DATA(s) ((s) ? 80u : 32u)
#define NVPN 40u
#define VA_TBL 0x100u
#define VA_PAY 0x4000u
#define VPN_BUF 10u
#define REF_R 5u
#define BYTE_A 0xAAu
#define BYTE_B 0xBBu

extern uint32_t lagfx_a64_res_sync_to_guest(lagfx_protocol_t *p, uint32_t task, const uint32_t *refs, uint32_t n);

static uint8_t *g_mem;
static lagfx_device_t *g_dev;
static int g_unexpected_pass, g_failed;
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
static uint8_t *va_ptr(int s, uint64_t va) { return g_mem + ((uint64_t)(PFN_DATA(s) + (va >> 14)) << 14) + (va & 0x3fff); }
static void va_write(int s, uint64_t va, const void *src, uint32_t n) { memcpy(va_ptr(s, va), src, n); }   /* callers stay inside one 16 KiB page */
static void build_spaces(void) {
    memset(g_mem, 0, MEM_SIZE);
    for (int s = 0; s < 2; s++) {
        put32((uint64_t)PFN_ROOT(s) << 14, PFN_TOP(s)); put32(((uint64_t)PFN_ROOT(s) << 14) + 4, 2);
        put32((uint64_t)PFN_TOP(s) << 14, PFN_LEAF(s));
        for (uint32_t v = 0; v < NVPN; v++) put32(((uint64_t)PFN_LEAF(s) << 14) + 4u * v, PFN_DATA(s) + v);
        /* the same object table entry and payload header in BOTH spaces: type 1 buffer, 0x4000 bytes, data page VPN_BUF */
        uint8_t h[16] = {0}; uint64_t len = 0x4000; uint32_t vp = VPN_BUF; memcpy(h, &len, 8); memcpy(h + 8, &vp, 4);
        va_write(s, VA_PAY + 0x200, h, 16);
        uint64_t addr = VA_PAY + 0x200; uint32_t e[3] = { 1u | 16u << 8, (uint32_t)addr, (uint32_t)(addr >> 32) };
        va_write(s, VA_TBL + REF_R * 12u, e, 12);
        memset(va_ptr(s, (uint64_t)VPN_BUF << 14), s ? BYTE_B : BYTE_A, 0x4000);
    }
}
static uint8_t page_byte(int s) { return *va_ptr(s, (uint64_t)VPN_BUF << 14); }

/* ---- the commands ---- */
static void cmd_0x38(lagfx_protocol_t *p, uint32_t task, uint32_t root) {
    uint8_t b[16] = {0}; uint32_t slot = task << 1; memcpy(b, &slot, 4); memcpy(b + 12, &root, 4);
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h); h.opcode = 0x38; h.length = 12 + 16; h.payload = b; h.payload_size = 16;
    if (!lagfx_define_host_task(p, &h)) { puts("FATAL: 0x38 refused"); exit(2); }
}
static void cmd_0x44(lagfx_protocol_t *p, uint32_t task) {
    uint32_t w[7] = { task, VA_TBL, 0, 0x2000, 0, 0, 0 };   /* objects at VA 0x100, len 0 (unbounded), placement unused */
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h); h.opcode = 0x44; h.length = 12 + 28; h.payload = (const uint8_t *)w; h.payload_size = 28;
    if (!lagfx_define_task_lists(p, &h)) { puts("FATAL: 0x44 refused"); exit(2); }
}
static lagfx_a64_objects_t *g_cache;   /* the cache backend's instance, dropped alongside the mirror like lagfx_a64_exec_drop_task does for the executor's */
static void cmd_0x20(lagfx_protocol_t *p, uint32_t arg) {   /* channel_compute_dispatcher.c: tasks[arg >> 1] */
    uint32_t tid = arg >> 1;
    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, tid);
    if (t && t->live) t->active_objects.count = 0;
    lagfx_a64_exec_drop_task(p, tid);
    if (g_cache) lagfx_a64_objects_drop_task(g_cache, tid);
}

/* ---- observation ---- */
typedef struct { bool ok; uint64_t id; uint8_t byte; uint64_t vpage; } obs_t;
typedef enum { B_MIRROR, B_CACHE } backend_t;
typedef struct { void *obj; uint64_t serial; uint8_t byte; uint64_t root; } fobj_t;
static uint64_t g_serial;
static void *f_create(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3]) {
    (void)ctx; (void)ref;
    fobj_t *o = calloc(1, sizeof *o); o->serial = ++g_serial; o->root = t->root_page_pfn;
    uint8_t h[16]; uint8_t b = 0;
    if (lagfx_arm64_task_read(p, t, (uint64_t)e[2] << 32 | e[1], h, 16)) { uint32_t vp; memcpy(&vp, h + 8, 4); lagfx_arm64_task_read(p, t, (uint64_t)vp << 14, &b, 1); }
    o->byte = b;
    return o;
}
static void f_destroy(void *ctx, void *o) { (void)ctx; free(o); }

static obs_t observe(backend_t be, lagfx_protocol_t *p, uint32_t task, bool gpu_dirty) {
    obs_t r = {0};
    if (be == B_CACHE) {
        lagfx_task_entry_t *t = lagfx_protocol_find_task(p, task);
        fobj_t *o = lagfx_a64_objects_get(g_cache, p, t, REF_R, NULL);
        if (o) r.ok = true, r.id = o->serial, r.byte = o->byte, r.vpage = o->root;   /* vpage field carries the root the object was built under */
        return r;
    }
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, task, NULL, 0);
    if (!x) return r;
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, REF_R);
    if (o) {
        r.ok = true; r.id = o->gen; r.byte = o->map[0]; r.vpage = o->vpage;
        if (gpu_dirty) { memset(o->map, 0xCC, 0x4000); lagfx_a64_res_buf_written(x, o); r.byte = 0xCC; }
    }
    lagfx_a64_res_end(x);
    return r;
}

typedef struct { obs_t old2, new2, old1, new1, old3, new3; } outcome_t;
/* drop_arg < 0: no 0x20.  The 0x20 comes BEFORE the 0x38, as in the real run. */
static outcome_t scenario(backend_t be, int drop_arg, bool root_change, bool send44, bool gpu_dirty_old) {
    build_spaces();
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = g_dev; p->ring_page_shift = 14; p->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE;
    g_cache = NULL;
    if (be == B_CACHE) { lagfx_a64_obj_ops_t ops = { .create = f_create, .destroy = f_destroy }; g_cache = lagfx_a64_objects_new(&ops); }
    outcome_t out; memset(&out, 0, sizeof out);
    for (uint32_t t = 1; t <= 3; t++) { cmd_0x38(p, t, PFN_ROOT(0)); cmd_0x44(p, t); }
    out.old1 = observe(be, p, 1, false); out.old2 = observe(be, p, 2, gpu_dirty_old); out.old3 = observe(be, p, 3, false);
    if (drop_arg >= 0) cmd_0x20(p, (uint32_t)drop_arg);
    if (root_change) cmd_0x38(p, 2, PFN_ROOT(1));
    if (send44) cmd_0x44(p, 2);
    out.new1 = observe(be, p, 1, false); out.new2 = observe(be, p, 2, false); out.new3 = observe(be, p, 3, false);
    if (be == B_MIRROR) {
        /* T6 hook: bytes of the mirror written back after the scenario (sync = Apple synchronize:), see t6() */
    }
    if (be == B_CACHE) { lagfx_a64_objects_free(g_cache); g_cache = NULL; }
    return out;   /* p is leaked on purpose (like the other tests); the mirror manager belongs to it */
}

static const char *show(const obs_t *o, char *buf, size_t n) {
    if (!o->ok) snprintf(buf, n, "none"); else snprintf(buf, n, "id#%llu byte=0x%02x %s=0x%llx", (unsigned long long)o->id, o->byte, "x", (unsigned long long)o->vpage);
    return buf;
}
/* verdict: cond = what a correct implementation does; xfail = the expectation is a known defect */
static void verdict(const char *name, bool cond, bool xfail, const char *assertion, const outcome_t *o) {
    char a[96], b[96];
    const char *v = cond ? (xfail ? "UNEXPECTEDPASS" : "PASS") : (xfail ? "EXPECTEDFAIL" : "FAIL");
    printf("%s: %s | task2 old[%s] -> new[%s]%s%s\n", v, name, show(&o->old2, a, sizeof a), show(&o->new2, b, sizeof b), cond ? "" : " | failing assertion: ", cond ? "" : assertion);
    if (cond && xfail) g_unexpected_pass++;
    if (!cond && !xfail) g_failed++;
}
#define FRESH(o) ((o)->new2.ok && (o)->new2.id != (o)->old2.id && (o)->new2.byte == BYTE_B)
#define SAME(o)  ((o)->new2.ok && (o)->new2.id == (o)->old2.id)

static void run_backend(backend_t be) {
    const char *bn = be == B_MIRROR ? "mirror" : "cache ";
    const bool mx = false;   /* both backends compare the root_pfn an object was built under (the mirror since this fix): no expected failures remain */
    char nm[160]; outcome_t o;
    o = scenario(be, -1, false, false, false);
    snprintf(nm, sizeof nm, "%s T1 no root change: same object, same bytes (control)", bn);
    verdict(nm, SAME(&o) && o.new2.byte == BYTE_A, false, "task 2 object identity changed or bytes not A without a root change", &o);

    o = scenario(be, -1, true, true, false);
    snprintf(nm, sizeof nm, "%s T2 root A->B, same ref, no 0x20, with 0x44: new object from B", bn);
    verdict(nm, FRESH(&o), mx, "new2.id != old2.id && new2.byte == 0xBB", &o);
    o = scenario(be, -1, true, false, false);
    snprintf(nm, sizeof nm, "%s T5b root A->B, no 0x20, WITHOUT 0x44: new object from B", bn);
    verdict(nm, FRESH(&o), mx, "new2.id != old2.id && new2.byte == 0xBB", &o);

    o = scenario(be, -1, true, true, true);
    snprintf(nm, sizeof nm, "%s T2g root A->B, old object GPU-written (0xCC, guest pages untouched): new object from B", bn);
    verdict(nm, FRESH(&o), mx, "new2.id != old2.id && new2.byte == 0xBB (the old GPU-dirty bytes 0xCC from address space A survive)", &o);

    o = scenario(be, 4, true, true, false);   /* slot 4 -> task 2: the redefined task itself */
    snprintf(nm, sizeof nm, "%s T3 0x20 arg=4 (drops task 2 itself) then root A->B, 0x44: new object from B", bn);
    verdict(nm, FRESH(&o), false, "new2.id != old2.id && new2.byte == 0xBB", &o);

    o = scenario(be, 2, true, true, false);   /* real run: 0x20 arg=2 -> tasks[1]; 0x38 redefines task 2 */
    snprintf(nm, sizeof nm, "%s T4 0x20 arg=2 (drops task 1, arg == redefined task id) then task 2 root A->B, 0x44", bn);
    verdict(nm, FRESH(&o), mx, "new2.id != old2.id && new2.byte == 0xBB (task 2's pre-0x20 object survived)", &o);
    snprintf(nm, sizeof nm, "%s T4' same run: task 1 (the one 0x20 really dropped) is rebuilt", bn);
    verdict(nm, o.new1.ok && o.new1.id != o.old1.id, false, "task 1 object not rebuilt after 0x20 arg=2", &o);
    o = scenario(be, 2, true, false, false);
    snprintf(nm, sizeof nm, "%s T4b same as T4 but WITHOUT 0x44", bn);
    verdict(nm, FRESH(&o), mx, "new2.id != old2.id && new2.byte == 0xBB", &o);

    /* T7: tasks that were not redefined */
    o = scenario(be, -1, true, true, false);
    snprintf(nm, sizeof nm, "%s T7 task 3 (root unchanged) keeps its object; task 1 too", bn);
    verdict(nm, o.new3.ok && o.new3.id == o.old3.id && o.new3.byte == BYTE_A && o.new1.id == o.old1.id, false, "task 1 / 3 object changed although neither was touched", &o);
}

/* T6: where does a write-back go after the root change?  Mirror only (the cache has no write-back). Old object kept? and the bytes it writes into B. */
static void t6(void) {
    for (int gd = 0; gd < 2; gd++) {
        build_spaces();
        lagfx_protocol_t *p = calloc(1, sizeof *p);
        p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = g_dev; p->ring_page_shift = 14; p->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE;
        cmd_0x38(p, 2, PFN_ROOT(0)); cmd_0x44(p, 2);
        obs_t o0 = observe(B_MIRROR, p, 2, gd);   /* gd: the old object is GPU-written (0xCC), guest pages A stay 0xAA */
        cmd_0x38(p, 2, PFN_ROOT(1));
        obs_t o1 = observe(B_MIRROR, p, 2, false);
        uint32_t ref = REF_R; uint32_t n = lagfx_a64_res_sync_to_guest(p, 2, &ref, 1);
        uint8_t a = page_byte(0), b = page_byte(1);
        bool into_b_only = n == 1 && a == BYTE_A;   /* the write-back landed in the NEW space (page A untouched) */
        bool b_has_old_bytes = gd && b == 0xCC;                      /* B's page now holds bytes that were produced against A */
        printf("%s: mirror T6%s write-back after root change: object %s (id#%llu -> #%llu), sync wrote %u object(s); page A=0x%02x page B=0x%02x%s\n",
               (into_b_only && !b_has_old_bytes) ? "PASS" : "FAIL", gd ? "g" : " ", o1.id == o0.id ? "SAME (stale)" : "new", (unsigned long long)o0.id, (unsigned long long)o1.id, n, a, b,
               b_has_old_bytes ? " | failing assertion: page B must not receive bytes the old (address space A) object produced" : "");
        if (!into_b_only || b_has_old_bytes) g_failed++;
    }
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    if (!g_dev) { puts("FATAL: no device"); return 2; }
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    run_backend(B_CACHE);
    run_backend(B_MIRROR);
    t6();
    printf("summary: unexpected_pass=%d failed=%d\n", g_unexpected_pass, g_failed);
    lagfx_device_free(g_dev); free(g_mem);
    return (g_unexpected_pass || g_failed) ? 1 : 0;
}
