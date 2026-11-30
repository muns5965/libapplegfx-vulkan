/* Behaviour of the device settings (protocol mode, ring page shift, display_command) as the CALLER selects them, driven through lagfx_device_new and a virtual
 * command ring. The same source builds against the header BEFORE the ABI restore (settings in lagfx_device_descriptor_t fields / lagfx_shell_callbacks_t) and
 * against the current header (settings in lagfx_device_ext_t): the "RESULT" lines are the behaviour and must be identical between the two builds; the
 * "EXTONLY" checks cover what only exists with the ext (lifetime, NULL ext, short ext).
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "dispatchers/channel_compute_dispatcher.h"
#include "dispatchers/ring_common.h"
#include "protocol/state.h"
#include "device.h"
#include "doorbell.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifdef LAGFX_EXT_MAGIC
#define NEW_HEADER 1
#endif

#define MEM_SIZE   (1u << 20)
#define SHARED_PFN 1u
#define TABLE_PFN  2u
#define RING_PFN0  4u
static uint8_t *g_mem;
static int g_layout_shift;                       /* how the fake guest laid out its pages (12 or 14) */
#define SENTINEL ((void *)0xfeedfaceu)
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static void put32(uint64_t gpa, uint32_t v) { memcpy(g_mem + gpa, &v, 4); }

static unsigned g_n; static uint32_t g_chan[8], g_len[8], g_hash[8]; static int g_opaque_ok = 1;
static uint32_t fnv(const uint8_t *p, uint32_t n) { uint32_t h = 2166136261u; while (n--) { h ^= *p++; h *= 16777619u; } return h; }
static void disp_cb(void *o, uint32_t ch, const uint8_t *cmd, uint32_t len) {
    if (o != SENTINEL) g_opaque_ok = 0;
    if (g_n < 8) { g_chan[g_n] = ch; g_len[g_n] = len; g_hash[g_n] = fnv(cmd, len); }
    g_n++;
}
static bool gsd(void *o, uint32_t m, uint8_t *out, size_t cap, size_t *n) { (void)o; (void)m; (void)out; (void)cap; (void)n; return false; }

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", m); fails++; } else printf("ok: %s\n", m); } while (0)

/* guest memory laid out the way a guest with page shift `layout` hands it over: shared page, ring page table, ring pages (contiguous) */
static void layout(int shift) {
    memset(g_mem, 0, MEM_SIZE); g_layout_shift = shift;
    uint64_t d = ((uint64_t)SHARED_PFN << shift) + LAGFX_RING_FIFO_DESC_BASE_OFFSET;
    put32(d + 0x0c, 1); put32(d + 0x10, TABLE_PFN);
    for (uint32_t i = 0; i < 4; i++) put32(((uint64_t)TABLE_PFN << shift) + 4u * i, RING_PFN0 + i);
}
static uint32_t g_wp;
static void submit(lagfx_protocol_t *p, uint16_t op, uint16_t arg8, const uint32_t *words, uint32_t nwords) {
    uint32_t len = 12u + nwords * 4u;
    uint8_t cmd[256]; memset(cmd, 0, sizeof cmd);
    memcpy(cmd, &op, 2); memcpy(cmd + 2, &arg8, 2); memcpy(cmd + 4, &len, 4);
    uint32_t stamp = g_wp + 1u; memcpy(cmd + 8, &stamp, 4);
    if (nwords) memcpy(cmd + 12, words, nwords * 4u);
    memcpy(g_mem + ((uint64_t)RING_PFN0 << g_layout_shift) + (g_wp % 0x1000u), cmd, len);
    g_wp += len;
    put32(((uint64_t)SHARED_PFN << g_layout_shift) + LAGFX_RING_FIFO_DESC_BASE_OFFSET + 0x00, g_wp);
    p->current_chan_id = 1;
    channel_compute_dispatcher_drain(p, 1);
}

static lagfx_device_descriptor_t base(void) {
    lagfx_device_descriptor_t d; memset(&d, 0, sizeof d);
    d.shell.opaque = SENTINEL; d.shell.read_memory = rd; d.shell.write_memory = wr; d.shell.raise_interrupt = irq; d.thread_count = 1;
    return d;
}
/* a device whose settings are chosen the way the build's header allows */
static lagfx_device_t *mkdev(uint32_t mode, uint32_t shift, bool callbacks) {
    lagfx_device_descriptor_t d = base();
    char *err = NULL; lagfx_device_t *dev;
#ifdef NEW_HEADER
    lagfx_device_ext_t e = LAGFX_DEVICE_EXT_INIT;
    e.protocol_mode = mode; e.ring_page_shift = shift;
    if (callbacks) { e.display_command = disp_cb; e.get_surface_desc = gsd; }
    dev = lagfx_device_new_v2(&d, &e, &err);
#else
    d.protocol_mode = mode; d.ring_page_shift = shift;
    if (callbacks) { d.shell.display_command = disp_cb; d.shell.get_surface_desc = gsd; }
    dev = lagfx_device_new(&d, &err);
#endif
    if (!dev) { printf("SKIP: device_new failed (%s)\n", err ? err : "?"); free(err); exit(77); }
    return dev;
}
static lagfx_protocol_t *prot(lagfx_device_t *dev) { lagfx_protocol_t *p = (lagfx_protocol_t *)dev->protocol_state; p->ring_shared_page_pfn = SHARED_PFN; return p; }

/* the three display ops with distinct arguments; returns how many callbacks fired */
static unsigned run_display(lagfx_protocol_t *p) {
    g_n = 0; g_wp = 0; g_opaque_ok = 1;
    uint32_t a1[5] = { 4u, 0u, 0u, 0x0abcu, 0x55u };   /* set-page, one barrier slot (arg_count_8b = 1), then {a0, pfn} */
    uint32_t a2[2] = { 0x11111111u, 0x22222222u };      /* ack */
    uint32_t a8[3] = { 0x80000001u, 0x7u, 0x1234u };    /* swap */
    submit(p, 0x01, 1, a1, 5); submit(p, 0x02, 0, a2, 2); submit(p, 0x08, 0, a8, 3);
    submit(p, 0x30, 0, a2, 2);                          /* not a display op */
    return g_n;
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);

    /* (a) display_command: ops 1 / 2 / 8, same arguments as before the restore */
    {
        layout(14);
        lagfx_device_t *dev = mkdev(LAGFX_PROTO_ARM64_VMAPPLE, 14, true);
        unsigned n = run_display(prot(dev));
        printf("RESULT display arm64 shift14: n=%u opaque_ok=%d\n", n, g_opaque_ok);
        for (unsigned i = 0; i < n && i < 8; i++) printf("RESULT display[%u]: chan=%u len=%u fnv=%08x\n", i, g_chan[i], g_len[i], g_hash[i]);
        CHECK(n == 3 && g_opaque_ok, "display_command called for ops 1, 2, 8 only, with shell.opaque");
        CHECK(g_chan[0] == 1 && g_len[0] == 12u + 20u && g_len[1] == 12u + 8u && g_len[2] == 12u + 12u, "display_command: channel id and header length are the guest's");
        /* the bytes handed over are exactly the command the guest wrote (header + barrier slots + args) */
        uint32_t w1[8] = { 0 }; uint16_t op = 1, a8 = 1; uint32_t len = 32, stamp = 1; memcpy(w1, &op, 2); memcpy((uint8_t *)w1 + 2, &a8, 2); memcpy((uint8_t *)w1 + 4, &len, 4); memcpy((uint8_t *)w1 + 8, &stamp, 4);
        uint32_t args[5] = { 4u, 0u, 0u, 0x0abcu, 0x55u }; memcpy((uint8_t *)w1 + 12, args, 20);
        CHECK(g_hash[0] == fnv((uint8_t *)w1, 32), "display_command: command bytes identical to what the guest wrote");
        lagfx_device_free(dev);
        layout(14);
        dev = mkdev(LAGFX_PROTO_X86, 14, true);
        n = run_display(prot(dev));
        printf("RESULT display x86 shift14: n=%u\n", n);
        CHECK(n == 0, "x86 mode never forwards display ops");
        lagfx_device_free(dev);
        layout(14);
        dev = mkdev(LAGFX_PROTO_ARM64_VMAPPLE, 14, false);
        n = run_display(prot(dev));
        printf("RESULT display arm64 no-callback: n=%u\n", n);
        CHECK(n == 0, "arm64 without display_command: ops ignored, no crash");
        lagfx_device_free(dev);
    }
    /* (b) ring_page_shift: 14 decodes the 16 KiB PFNs; 12 and 0 read the same numbers as 4 KiB pages and find nothing */
    {
        static const uint32_t shifts[3] = { 14, 12, 0 };
        for (unsigned l = 0; l < 2; l++) {
            int lay = l ? 12 : 14;
            for (unsigned i = 0; i < 3; i++) {
                layout(lay);
                lagfx_device_t *dev = mkdev(LAGFX_PROTO_ARM64_VMAPPLE, shifts[i], true);
                lagfx_protocol_t *p = prot(dev);
                unsigned n = run_display(p);
                printf("RESULT shift: device shift %u, guest layout %d: effective=%u callbacks=%u\n", shifts[i], lay, lagfx_ring_page_shift(p), n);
                bool match = (shifts[i] == 14u) == (lay == 14);
                CHECK(match ? n == 3 : n == 0, "ring_page_shift decides which guest layout is read");
                CHECK(lagfx_ring_page_shift(p) == (shifts[i] ? shifts[i] : 12u), "effective shift (0 = 12)");
                lagfx_device_free(dev);
            }
        }
    }
    /* (c) protocol_mode selects the dispatcher: 0x122c, and the 0x100c shadow vs ring run */
    {
        layout(14);
        lagfx_device_t *dx = mkdev(LAGFX_PROTO_X86, 14, false), *da = mkdev(LAGFX_PROTO_ARM64_VMAPPLE, 14, false);
        uint32_t vx = (uint32_t)doorbell_handle_read(prot(dx), 0x122c), va = (uint32_t)doorbell_handle_read(prot(da), 0x122c);
        printf("RESULT mode: 0x122c x86=%u arm64=%u\n", vx, va);
        CHECK(vx == 9u && va == 1u, "protocol_mode ARM64 selects the ARM64 dispatcher (0x122c reads 1, x86 reads 9)");
        CHECK(lagfx_proto_arm64(prot(da)) && !lagfx_proto_arm64(prot(dx)), "lagfx_proto_arm64() follows the selected mode");
        lagfx_device_free(dx); lagfx_device_free(da);
    }

#ifdef NEW_HEADER
    /* (d) EXTONLY: lifetime. The library copies the values; the caller may free / unmap the ext right after lagfx_device_new. */
    {
        long pg = sysconf(_SC_PAGESIZE);
        lagfx_device_ext_t *e = mmap(NULL, (size_t)pg, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
        CHECK(e != MAP_FAILED, "mmap ext page");
        *e = (lagfx_device_ext_t)LAGFX_DEVICE_EXT_INIT;
        e->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE; e->ring_page_shift = 14; e->display_command = disp_cb; e->get_surface_desc = gsd;
        lagfx_device_descriptor_t d = base();
        char *err = NULL; lagfx_device_t *dev = lagfx_device_new_v2(&d, e, &err);
        CHECK(dev != NULL, "device created from an mmap'ed ext");
        memset(e, 0xA5, sizeof *e);           /* poison ... */
        munmap(e, (size_t)pg);                /* ... and unmap: any later read of the pointer would fault */
        layout(14);
        unsigned n = run_display(prot(dev));
        CHECK(n == 3 && g_opaque_ok, "ext freed + unmapped after device_new: callbacks and settings still work");
        CHECK(((lagfx_protocol_t *)dev->protocol_state)->protocol_mode == 1u && lagfx_ring_page_shift(prot(dev)) == 14u, "ext freed: protocol_mode and shift kept");
        lagfx_device_free(dev);
        /* heap variant, poisoned then freed */
        lagfx_device_ext_t *h = malloc(sizeof *h); *h = (lagfx_device_ext_t)LAGFX_DEVICE_EXT_INIT;
        h->protocol_mode = 1; h->ring_page_shift = 14; h->display_command = disp_cb;
        d = base(); dev = lagfx_device_new_v2(&d, h, &err);
        memset(h, 0xA5, sizeof *h); free(h);
        layout(14); n = run_display(prot(dev));
        CHECK(dev && n == 3, "heap ext poisoned and freed after device_new: still works");
        lagfx_device_free(dev);
    }
    /* (e) EXTONLY: NULL ext = x86 default (4 KiB pages, no callbacks) */
    {
        lagfx_device_descriptor_t d = base();
        char *err = NULL; lagfx_device_t *dev = lagfx_device_new(&d, &err);
        CHECK(dev != NULL, "NULL ext: device created");
        lagfx_protocol_t *p = prot(dev);
        CHECK(p->protocol_mode == LAGFX_PROTO_X86 && lagfx_ring_page_shift(p) == 12u && p->ring_page_shift == 0u, "NULL ext: x86, 4 KiB");
        CHECK(!dev->shell_ext.display_command && !dev->shell_ext.get_surface_desc, "NULL ext: no ext callbacks");
        CHECK((uint32_t)doorbell_handle_read(p, 0x122c) == 9u, "NULL ext: x86 dispatcher (0x122c = 9)");
        layout(12); unsigned n = run_display(p);
        CHECK(n == 0, "NULL ext: display ops not forwarded");
        lagfx_device_free(dev);
    }
    /* (f) EXTONLY: an ext whose struct_size covers only up to protocol_mode (16 bytes): callbacks stay NULL and the library never reads past struct_size.
     * The 16 bytes sit at the very end of a mapped page; the next page is PROT_NONE, so any wider read would fault. */
    {
        long pg = sysconf(_SC_PAGESIZE);
        uint8_t *m = mmap(NULL, (size_t)pg * 2, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
        CHECK(m != MAP_FAILED && mprotect(m + pg, (size_t)pg, PROT_NONE) == 0, "guard page set up");
        lagfx_device_ext_t full = LAGFX_DEVICE_EXT_INIT;
        full.protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE; full.ring_page_shift = 14; full.display_command = disp_cb; full.get_surface_desc = gsd;   /* NOT covered by the short struct_size */
        lagfx_device_ext_t *e = (lagfx_device_ext_t *)(m + pg - LAGFX_DEVICE_EXT_V1_MIN_SIZE);
        memcpy(e, &full, LAGFX_DEVICE_EXT_V1_MIN_SIZE);
        e->struct_size = LAGFX_DEVICE_EXT_V1_MIN_SIZE;
        lagfx_device_descriptor_t d = base();
        char *err = NULL; lagfx_device_t *dev = lagfx_device_new_v2(&d, e, &err);
        CHECK(dev != NULL, "short ext (struct_size 16) at the end of a page: accepted, no read past struct_size");
        if (dev) {
            CHECK(!dev->shell_ext.display_command && !dev->shell_ext.get_surface_desc, "short ext: callbacks stay NULL");
            CHECK(((lagfx_protocol_t *)dev->protocol_state)->protocol_mode == 1u && lagfx_ring_page_shift(prot(dev)) == 14u, "short ext: protocol_mode and ring_page_shift still applied");
            layout(14); unsigned n = run_display(prot(dev));
            CHECK(n == 0, "short ext: display ops ignored (no callback), no crash");
            lagfx_device_free(dev);
        }
        munmap(m, (size_t)pg * 2);
    }
#endif
    free(g_mem);
    printf("%s\n", fails ? "FAILED" : "PASS");
    return fails ? 1 : 0;
}
