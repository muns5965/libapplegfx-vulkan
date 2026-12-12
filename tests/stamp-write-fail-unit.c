/* Stamp-cell write failure: what the guest sees when shell.write_memory refuses the stamp cell (src/protocol/stamp.c). CPU only, mock shell. Scope: HOST unit test.
 *
 * Why this is pinned, not "fixed": the real Android shell (henge devices/pvg_lagfx.c cb_write_memory) fails only when hv_phys_ptr() finds no RAM at the address -- a static
 * lookup, so the failure is permanent for that address, never transient. The cell address is a pure function of (ring_base_pfn, slot). The guest compares stamp >= target and
 * every later stamp of a slot is larger, so a later successful write publishes the highest stamp by itself. The original Henge (pvg_lite.c hv_pvg_lite_complete) does the same:
 * with no reachable cell it stores nothing and still sets the status bit and raises the interrupt. An interrupt for a cell that cannot change is harmless (the guest re-reads and waits on).
 *   RULE = must hold.  Stamp values are test constants.
 * SPDX-License-Identifier: MIT */
#include "protocol/state.h"
#include "device.h"
#include "protocol/protocol.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM_SIZE  (1u << 20)
#define STAMP_PFN 8u
#define CELL_GPA(slot) (((uint64_t)STAMP_PFN << 14) + 4u * (slot))

static int g_fail, g_checks;
#define CK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: %s -- ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t *g_mem;
static int g_irq, g_wr_calls, g_wr_fail_slot1, g_wr_fail_budget;   /* g_wr_fail_slot1: -1 = always fail slot 1's cell; else fail that many more */
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM_SIZE) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) {
    (void)o; g_wr_calls++;
    if (gpa + len > MEM_SIZE) return false;
    if (gpa == CELL_GPA(1) && g_wr_fail_slot1 != 0) { if (g_wr_fail_slot1 > 0) g_wr_fail_slot1--; return false; }
    memcpy(g_mem + gpa, src, len); return true;
}
static void irq(void *o, uint32_t v) { (void)o; (void)v; g_irq++; }
static uint32_t cell(uint32_t slot) { uint32_t v; memcpy(&v, g_mem + CELL_GPA(slot), 4); return v; }

static lagfx_protocol_t *mk(uint32_t pfn) {
    memset(g_mem, 0, MEM_SIZE); g_irq = 0; g_wr_calls = 0; g_wr_fail_slot1 = 0; (void)g_wr_fail_budget;
    lagfx_device_t *dev = calloc(1, sizeof *dev);
    dev->desc.shell.read_memory = rd; dev->desc.shell.write_memory = wr; dev->desc.shell.raise_interrupt = irq;
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = dev;
    p->ring_page_shift = 14; p->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE; p->ring_base_pfn = pfn;
    return p;
}
static void rm(lagfx_protocol_t *p) { free(p->dev); free(p); }
static uint32_t pend(lagfx_protocol_t *p) { return atomic_load(&p->pending_stamps_bitmask); }

/* Permanent failure: the guest-visible outcome (same as the original Henge with an unreachable cell). */
static void permanent(void) {
    lagfx_protocol_t *p = mk(STAMP_PFN);
    g_wr_fail_slot1 = -1;
    lagfx_protocol_complete_stamp_slot(p, 1, 256u);
    CK(g_wr_calls == 1, "one write attempted, got %d", g_wr_calls);
    CK(cell(1) == 0u, "cell stays old (0), is %x", cell(1));
    CK(g_irq == 1, "IRQ still raised once, got %d", g_irq);
    CK((pend(p) & 2u) == 2u, "pending bit for slot 1 set, mask %x", pend(p));
    CK(p->last_completed_stamp == 256u, "last_completed_stamp %x", p->last_completed_stamp);
    printf("OBSERVED permanent failure: irq=%d pending=%x cell=%x (guest cannot see the stamp; IRQ is harmless)\n", g_irq, pend(p), cell(1));
    rm(p);
}

/* Transient failure of one write: the next stamp (monotonic, larger) publishes by itself; the cell never goes backwards or to 0. */
static void transient(void) {
    lagfx_protocol_t *p = mk(STAMP_PFN);
    lagfx_protocol_complete_stamp_slot(p, 1, 256u);
    CK(cell(1) == 256u, "baseline %x", cell(1));
    g_wr_fail_slot1 = 1;                               /* the next write fails once */
    lagfx_protocol_complete_stamp_slot(p, 1, 512u);
    CK(cell(1) == 256u, "failed write leaves the old value, is %x", cell(1));
    lagfx_protocol_complete_stamp_slot(p, 1, 768u);
    CK(cell(1) == 768u, "next success publishes the highest stamp, is %x", cell(1));
    lagfx_protocol_complete_stamp_slot(p, 1, 512u);    /* late, older notice */
    CK(cell(1) >= 768u, "never lowered, is %x", cell(1));
    rm(p);
}

/* Batch (arm64_completion.c retire_locked): _noirq for each slot then ONE interrupt. A failing slot does not affect the other slot or the single IRQ. */
static void batch(void) {
    lagfx_protocol_t *p = mk(STAMP_PFN);
    g_wr_fail_slot1 = -1;
    lagfx_protocol_complete_stamp_slot_noirq(p, 1, 256u);
    lagfx_protocol_complete_stamp_slot_noirq(p, 2, 512u);
    lagfx_protocol_raise_completion_irq(p);
    CK(cell(1) == 0u, "slot 1 cell old, %x", cell(1));
    CK(cell(2) == 512u, "slot 2 cell published, %x", cell(2));
    CK(pend(p) == 6u, "both bits set, mask %x", pend(p));
    CK(g_irq == 1, "one IRQ for the batch, got %d", g_irq);
    rm(p);
}

/* No stamp page published (ring_base_pfn 0): no write at all (would hit low RAM); status + IRQ still go, as in the original (buf == 0). */
static void no_page(void) {
    lagfx_protocol_t *p = mk(0u);
    lagfx_protocol_complete_stamp_slot(p, 1, 256u);
    CK(g_wr_calls == 0, "no write, got %d", g_wr_calls);
    CK(g_irq == 1 && (pend(p) & 2u), "irq=%d mask=%x", g_irq, pend(p));
    rm(p);
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    permanent(); transient(); batch(); no_page();
    printf("stamp-write-fail-unit: %d checks, %d failures\n", g_checks, g_fail);
    free(g_mem);
    return g_fail ? 1 : 0;
}
