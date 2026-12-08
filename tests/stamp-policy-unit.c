/* Stamp completion contract (agent E, D1 / D4): what the REAL library code (src/protocol/stamp.c + arm64_completion.c) does for a normal, duplicate, delayed / out-of-order,
 * parallel, failed and DEVICE_LOST completion, and what the execution lock does to a completion poll. CPU only (mock shell + mock GPU work), no Vulkan. Scope: HOST unit test.
 *
 * Documented rules the checks are taken from (repo docs, not guessed): CLAUDE.md "Stamps are monotonic. Never write 0 to a stamp cell. Predicate is >= target, not ==";
 * arm64_completion.h "stamps of one channel are retired strictly in submission order", "Teardown writes NO stamps", "Failure before any submit completes as failed (in order)",
 * FAULT "pending stamps complete as failed". Checks are labelled:
 *   RULE  = a documented rule; a failure is a defect.
 *   CHAR  = characterisation of the current implementation where no document decides (printed as OBSERVED; asserts that the behaviour did not change silently).
 * Expected values are written down independently of the code under test (the stamp values are test constants).
 * SPDX-License-Identifier: MIT */
#include "protocol/state.h"
#include "protocol/arm64_completion.h"
#include "device.h"
#include "protocol/protocol.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MEM_SIZE  (1u << 20)
#define STAMP_PFN 8u
#define CELL_GPA(slot) (((uint64_t)STAMP_PFN << 14) + 4u * (slot))

static int g_fail, g_checks;
#define CK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: %s -- ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t *g_mem;
static atomic_int g_irq;
static atomic_uint g_back, g_zero;                         /* writes that moved a cell backwards (signed compare) / wrote 0 */
static uint32_t g_log[64]; static atomic_int g_nlog;       /* every value written to slot 1's cell, in order */
static void (*g_rd_hook)(void);                            /* runs inside the first read of slot 1's cell (deterministic interleaving) */
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) {
    (void)o; if (gpa + len > MEM_SIZE) return false;
    if (g_rd_hook && gpa == CELL_GPA(1)) { void (*h)(void) = g_rd_hook; g_rd_hook = NULL; memcpy(dst, g_mem + gpa, len); h(); return true; }
    memcpy(dst, g_mem + gpa, len); return true;
}
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) {
    (void)o; if (gpa + len > MEM_SIZE) return false;
    if (len == 4 && gpa >= CELL_GPA(0) && gpa < CELL_GPA(16)) {
        uint32_t old, nw; memcpy(&old, g_mem + gpa, 4); memcpy(&nw, src, 4);
        if ((int32_t)(nw - old) < 0) atomic_fetch_add(&g_back, 1);
        if (nw == 0) atomic_fetch_add(&g_zero, 1);
        if (gpa == CELL_GPA(1)) { int i = atomic_fetch_add(&g_nlog, 1); if (i < 64) g_log[i] = nw; }
    }
    memcpy(g_mem + gpa, src, len); return true;
}
static void irq(void *o, uint32_t v) { (void)o; (void)v; atomic_fetch_add(&g_irq, 1); }
static uint32_t cell(uint32_t slot) { uint32_t v; memcpy(&v, g_mem + CELL_GPA(slot), 4); return v; }
static void setcell(uint32_t slot, uint32_t v) { memcpy(g_mem + CELL_GPA(slot), &v, 4); }

static lagfx_protocol_t *mk(void) {
    memset(g_mem, 0, MEM_SIZE);
    atomic_store(&g_irq, 0); atomic_store(&g_back, 0); atomic_store(&g_zero, 0); atomic_store(&g_nlog, 0); g_rd_hook = NULL;
    lagfx_device_t *dev = calloc(1, sizeof *dev);
    dev->desc.shell.read_memory = rd; dev->desc.shell.write_memory = wr; dev->desc.shell.raise_interrupt = irq;
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC; p->dev = dev;
    p->ring_page_shift = 14; p->protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE; p->ring_base_pfn = STAMP_PFN;
    return p;
}
static void rm(lagfx_protocol_t *p) { lagfx_arm64_cq_shutdown(p, 0); free(p->dev); free(p); }

typedef struct { atomic_int done, fail, released; } mock_t;
static bool mock_wait(void *o, uint64_t t, bool *failed) { mock_t *m = o; (void)t; if (!atomic_load(&m->done)) return false; if (atomic_load(&m->fail) && failed) *failed = true; return true; }
static void mock_rel(void *o) { atomic_fetch_add(&((mock_t *)o)->released, 1); }
static bool sub(lagfx_protocol_t *p, uint32_t slot, uint32_t stamp, mock_t *m, bool fail_pre) {
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h); h.opcode = 0x24; h.length = 12; h.stamp = stamp;
    lagfx_arm64_submit_ctx_t *c = lagfx_arm64_submit_begin(p, slot, &h);
    CK(c != NULL, "begin");
    if (!c) return false;
    if (m) { lagfx_arm64_gpu_work_t w = { m, mock_wait, mock_rel }; lagfx_arm64_submit_add_work(c, &w); }
    if (fail_pre) lagfx_arm64_submit_mark_failed(c);
    return lagfx_arm64_submit_end(p, c);
}

/* ---------------- D1 part 1: the policy function itself (stamp.c), slot 1 ---------------- */
static void d1_policy(void) {
    lagfx_protocol_t *p = mk();
    /* normal: the real guest's stamps advance by 0x100 per command (S26 logs, 3 runs, 36,434 completions, every delta 256). Expected cell == target each time. */
    for (uint32_t k = 1; k <= 10; k++) { lagfx_protocol_complete_stamp_slot_noirq(p, 1, k * 256u); CK(cell(1) == k * 256u, "normal k=%u cell=%x", k, cell(1)); }
    CK(atomic_load(&g_nlog) == 10, "ten completions = ten cell writes (%d)", atomic_load(&g_nlog));
    CK(atomic_load(&g_back) == 0 && atomic_load(&g_zero) == 0, "RULE monotonic + never 0 on the normal sequence");
    CK((atomic_load(&p->pending_stamps_bitmask) & 2u) != 0, "pending bit of slot 1 set (bit = slot)");
    /* duplicate: the same stamp reported twice */
    lagfx_protocol_complete_stamp_slot_noirq(p, 1, 2560u);
    uint32_t after_dup = cell(1);
    CK((int32_t)(after_dup - 2560u) >= 0, "RULE cell >= target after a duplicate (%u)", after_dup);
    CK(after_dup == 2561u, "CHAR duplicate of the current stamp advances the cell by one (policy max(target, cur+1)): %u", after_dup);
    printf("OBSERVED D1 duplicate: cell 2560 -> %u (a waiter for the NEXT command's stamp 2561 would be released although that command has not run); not reached: 0 non-advancing completions in 36,434 real ones\n", after_dup);
    /* delayed / out-of-order: an older stamp arrives after a newer one */
    lagfx_protocol_complete_stamp_slot_noirq(p, 1, 5120u);
    lagfx_protocol_complete_stamp_slot_noirq(p, 1, 3840u);
    CK(cell(1) != 3840u && (int32_t)(cell(1) - 5120u) >= 0, "RULE a late older stamp must not lower the cell (cell=%u)", cell(1));
    CK(cell(1) == 5121u, "CHAR late older stamp: cell = cur+1 = 5121 (got %u)", cell(1));
    CK(atomic_load(&g_back) == 0 && atomic_load(&g_zero) == 0, "RULE no backward store, no zero store across duplicate / out-of-order");
    /* other slots are independent */
    lagfx_protocol_complete_stamp_slot_noirq(p, 3, 256u);
    CK(cell(3) == 256u && cell(1) == 5121u, "slots independent");
    rm(p);
    /* first stamp 0 on a fresh cell: never written as 0 */
    p = mk();
    lagfx_protocol_complete_stamp_slot_noirq(p, 1, 0u);
    CK(cell(1) == 1u && atomic_load(&g_zero) == 0, "RULE target 0 on a fresh cell writes 1, not 0 (cell=%u)", cell(1));
    rm(p);
    /* 32-bit wrap: the policy is an unsigned compare */
    p = mk();
    setcell(1, 0xFFFFFF00u);
    lagfx_protocol_complete_stamp_slot_noirq(p, 1, 0x00000000u);   /* next stamp after the wrap (0xFFFFFF00 + 0x100) */
    uint32_t w1 = cell(1);
    setcell(1, 0xFFFFFFFFu); atomic_store(&g_nlog, 0);
    lagfx_protocol_complete_stamp_slot_noirq(p, 1, 2u);
    uint32_t w2 = cell(1);
    CK(w1 == 0xFFFFFF01u && w2 == 1u, "CHAR across the wrap the cell does not follow the target: (0xFFFFFF00, target 0) -> %08x, (0xFFFFFFFF, target 2) -> %08x", w1, w2);
    printf("OBSERVED D1 wrap: (cur 0xFFFFFF00, target 0x0) -> 0x%08x; (cur 0xFFFFFFFF, target 2) -> 0x%08x. The unsigned compare is not wrap-aware (docs/arm64-litmus.md: wrap-aware >= is the correct one); reached only after 2^32 stamps = 16.7 M commands on one channel at 0x100 per command. Guest predicate across the wrap is UNKNOWN (no document): not changed.\n", w1, w2);
    rm(p);
    /* no stamp page published: no write (a write at GPA slot*4 would hit low RAM) */
    p = mk(); p->ring_base_pfn = 0;
    lagfx_protocol_complete_stamp_slot_noirq(p, 1, 256u);
    CK(cell(1) == 0 && atomic_load(&g_nlog) == 0, "no stamp page: nothing written");
    rm(p);
}

/* ---------------- D1 part 2: a read-modify-write that two threads interleave (deterministic, one thread re-entering from the read hook) ---------------- */
static lagfx_protocol_t *g_ip;
static void interleave_b(void) { lagfx_protocol_complete_stamp_slot_noirq(g_ip, 1, 2000u); }   /* "thread B" completes a newer stamp between A's read and A's write */
static void d1_rmw_interleave(void) {
    lagfx_protocol_t *p = mk(); g_ip = p;
    g_rd_hook = interleave_b;
    lagfx_protocol_complete_stamp_slot_noirq(p, 1, 256u);   /* "thread A": read 0 .. [B writes 2000] .. writes 256 */
    printf("OBSERVED D1 unlocked RMW: A reads 0, B stores 2000, A stores %u -> cell %u (%u backward store seen)\n", cell(1), cell(1), atomic_load(&g_back));
    CK(atomic_load(&g_back) == 1 && cell(1) == 256u, "CHAR stamp.c's read-modify-write is not atomic: serialisation must come from the caller (cq lock / execution lock); back=%u cell=%u", atomic_load(&g_back), cell(1));
    rm(p);
}

/* ---------------- D1 part 3: through the real completion queue ---------------- */
static void cq_cases(void) {
    lagfx_protocol_t *p = mk();
    CK(lagfx_arm64_cq_enable(p), "cq enable");
    /* delayed / out-of-order GPU completion: the later work finishes first -> nothing completes; then both: ONE cell write of the last stamp */
    mock_t *a = calloc(1, sizeof *a), *b = calloc(1, sizeof *b);
    CK(!sub(p, 1, 256u, a, false) && !sub(p, 1, 512u, b, false), "both queued");
    atomic_store(&b->done, 1);
    CK(lagfx_arm64_poll_completions(p) == 0 && cell(1) == 0 && atomic_load(&g_nlog) == 0, "RULE later work finished first: no stamp visible (cell=%u)", cell(1));
    atomic_store(&a->done, 1);
    CK(lagfx_arm64_poll_completions(p) == 2 && cell(1) == 512u && atomic_load(&g_nlog) == 1 && g_log[0] == 512u, "one batch: one write of 512 (cell=%u, writes=%d)", cell(1), atomic_load(&g_nlog));
    CK(atomic_load(&g_irq) == 1, "one interrupt for the batch (%d)", atomic_load(&g_irq));
    /* duplicate through the queue: the same stamp submitted twice, nothing pending -> immediate both times */
    CK(sub(p, 1, 768u, NULL, false) && cell(1) == 768u, "normal immediate");
    CK(sub(p, 1, 768u, NULL, false), "duplicate immediate");
    CK(cell(1) == 769u, "CHAR duplicate submit: cell 769 (got %u)", cell(1));
    /* failed before any submit: completes in order, stamp visible, counted apart */
    mock_t *c = calloc(1, sizeof *c);
    CK(!sub(p, 1, 1024u, c, false), "queued behind work");
    CK(!sub(p, 1, 1280u, NULL, true), "failed-pre queued behind work, in order");
    CK(cell(1) == 769u, "failed-pre does not overtake the pending work (cell=%u)", cell(1));
    atomic_store(&c->done, 1);
    CK(lagfx_arm64_poll_completions(p) == 2 && cell(1) == 1280u, "RULE failed-pre completes after the earlier work, stamp = its own (cell=%u)", cell(1));
    lagfx_arm64_cq_stats_t q; lagfx_arm64_cq_stats(p, &q);
    CK(q.failed_pre == 1 && !q.fault, "failed_pre counted (%llu), no FAULT", (unsigned long long)q.failed_pre);
    /* DEVICE_LOST: pending completes as failed with ITS stamps, later commands complete at once, stamps stay monotonic and non-zero; guest cannot tell failure from success by the stamp */
    mock_t *d = calloc(1, sizeof *d), *e = calloc(1, sizeof *e);
    atomic_store(&d->done, 1); atomic_store(&d->fail, 1);
    CK(!sub(p, 1, 1536u, d, false) && !sub(p, 1, 1792u, e, false), "two pending");
    CK(lagfx_arm64_poll_completions(p) == 2 && cell(1) == 1792u, "RULE DEVICE_LOST: both pending stamps complete (cell=%u)", cell(1));
    lagfx_arm64_cq_stats(p, &q);
    CK(q.fault && q.fault_completed == 2, "fault counted (%llu)", (unsigned long long)q.fault_completed);
    CK(sub(p, 1, 2048u, NULL, false) && cell(1) == 2048u, "after FAULT a new command completes at once with its stamp");
    CK(atomic_load(&e->released) == 1 && atomic_load(&d->released) == 1, "work released exactly once");
    CK(atomic_load(&g_back) == 0 && atomic_load(&g_zero) == 0, "RULE no backward / zero store in the whole queue sequence (back=%u zero=%u)", atomic_load(&g_back), atomic_load(&g_zero));
    free(a); free(b); free(c); free(d); free(e);
    rm(p);
    /* teardown writes NO stamps */
    p = mk(); lagfx_arm64_cq_enable(p);
    mock_t *f = calloc(1, sizeof *f); sub(p, 2, 256u, f, false);
    lagfx_arm64_cq_shutdown(p, 0);
    CK(cell(2) == 0 && atomic_load(&g_irq) == 0, "RULE shutdown completes nothing");
    CK(atomic_load(&f->released) == 1, "work released at shutdown");
    free(f); free(p->dev); free(p);
}

/* ---------------- parallel completions on ONE slot through the real queue: one submitting thread, a "GPU" thread finishing work in reverse order, two polling threads ---------------- */
#define NPAR 3000
static mock_t *g_pm[NPAR]; static atomic_int g_pstop;
static void *poll_thr(void *u) { (void)u; while (!atomic_load(&g_pstop)) lagfx_arm64_poll_completions(g_ip); return NULL; }
static void *gpu_thr(void *u) { (void)u; for (int i = NPAR - 1; i >= 0; i--) { if (i % 11 == 0) usleep(20); atomic_store(&g_pm[i]->done, 1); } return NULL; }
static void parallel_case(void) {
    lagfx_protocol_t *p = mk(); g_ip = p; lagfx_arm64_cq_enable(p);
    atomic_store(&g_pstop, 0);
    pthread_t pa, pb, gt; pthread_create(&pa, NULL, poll_thr, NULL); pthread_create(&pb, NULL, poll_thr, NULL);
    for (int i = 0; i < NPAR; i++) { g_pm[i] = calloc(1, sizeof(mock_t)); sub(p, 1, (uint32_t)(i + 1) * 256u, g_pm[i], false); }
    pthread_create(&gt, NULL, gpu_thr, NULL); pthread_join(gt, NULL);
    for (int i = 0; i < 3000 && lagfx_arm64_cq_pending(p); i++) usleep(1000);
    atomic_store(&g_pstop, 1); pthread_join(pa, NULL); pthread_join(pb, NULL);
    lagfx_arm64_poll_completions(p);
    CK(lagfx_arm64_cq_pending(p) == 0, "everything retired");
    CK(atomic_load(&g_back) == 0 && atomic_load(&g_zero) == 0, "RULE parallel polls + reverse-order GPU completion: no backward store, no zero (back=%u zero=%u)", atomic_load(&g_back), atomic_load(&g_zero));
    CK(cell(1) == (uint32_t)NPAR * 256u, "final cell == last stamp exactly (%u)", cell(1));
    int nw = atomic_load(&g_nlog); int inc = 1;
    for (int i = 1; i < nw && i < 64; i++) if ((int32_t)(g_log[i] - g_log[i - 1]) <= 0) inc = 0;
    CK(nw >= 1 && nw <= NPAR && inc, "each cell write strictly above the previous one (%d writes for %d completions)", nw, NPAR);
    for (int i = 0; i < NPAR; i++) free(g_pm[i]);
    rm(p);
}

/* ---------------- D4: the execution lock vs a completion poll ---------------- */
static lagfx_protocol_t *g_lp; static atomic_int g_locked, g_release;
static void *holder(void *u) { (void)u; lagfx_a64_exec_lock(g_lp); atomic_store(&g_locked, 1); while (!atomic_load(&g_release)) usleep(1000); lagfx_a64_exec_unlock(g_lp); return NULL; }
static uint64_t now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u; }
static void d4_lock(void) {
    lagfx_protocol_t *p = mk(); g_lp = p; lagfx_arm64_cq_enable(p);
    mock_t *a = calloc(1, sizeof *a);
    CK(!sub(p, 1, 256u, a, false), "queued");
    atomic_store(&a->done, 1);                       /* the GPU is already finished: only the lock keeps the stamp back */
    /* same-thread recursion */
    CK(lagfx_a64_exec_trylock(p) && lagfx_a64_exec_trylock(p), "recursive trylock");
    lagfx_a64_exec_unlock(p); lagfx_a64_exec_unlock(p);
    atomic_store(&g_locked, 0); atomic_store(&g_release, 0);
    pthread_t h; pthread_create(&h, NULL, holder, NULL);
    while (!atomic_load(&g_locked)) usleep(100);
    uint64_t t0 = now_ms(); size_t n = lagfx_arm64_poll_completions(p); uint64_t dt = now_ms() - t0;
    CK(n == 0, "poll while another thread holds the execution lock retires nothing (%zu)", n);
    CK(dt < 100, "RULE the poll does not block behind the lock holder (took %llu ms; holder keeps the lock until released)", (unsigned long long)dt);
    CK(cell(1) == 0 && lagfx_arm64_cq_pending(p) == 1, "no stamp, entry still pending (not lost): cell=%u pending=%zu", cell(1), lagfx_arm64_cq_pending(p));
    CK(!lagfx_a64_exec_trylock(p), "trylock from another thread fails while held");
    atomic_store(&g_release, 1); pthread_join(h, NULL);
    CK(lagfx_arm64_poll_completions(p) == 1 && cell(1) == 256u && atomic_load(&g_irq) == 1, "after release the next poll retires it once: stamp %u, irq %d", cell(1), atomic_load(&g_irq));
    CK(lagfx_arm64_poll_completions(p) == 0 && atomic_load(&g_irq) == 1, "no duplicate completion");
    printf("OBSERVED D4: poll while the lock was held returned 0 in %llu ms; entry stayed pending and completed once after release\n", (unsigned long long)dt);
    free(a); rm(p);
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    d1_policy();
    d1_rmw_interleave();
    cq_cases();
    parallel_case();
    d4_lock();
    printf("stamp-policy-unit: %d checks, %d failed (host unit test; no Vulkan, no guest, no device)\n", g_checks, g_fail);
    free(g_mem);
    return g_fail ? 1 : 0;
}
