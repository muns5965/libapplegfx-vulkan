/* Bounded single-worker FIFO of the asynchronous capture writer (src/protocol/arm64_capq.inc, included here so the test builds and can be mutated on its own):
 * order, memory / job saturation (drop + count, never block), flush, stop with discard, failure injection, reservation accounting. Scope: host only. */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "protocol/arm64_capture.h"
#include "../src/protocol/arm64_capq.inc"

static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }
static void msleep(unsigned ms) { struct timespec t = { 0, (long)ms * 1000000L }; nanosleep(&t, NULL); }

typedef struct { int id; bool fail; unsigned work_ms; } job_t;
static struct {
    pthread_mutex_t mu; int seq[4096]; int n; int discarded[4096]; int nd; int failed; volatile int gate_closed; volatile int in_job;
} G = { .mu = PTHREAD_MUTEX_INITIALIZER };

static void run(void *job, void *ctx, bool discard) {
    (void)ctx;
    job_t *j = job;
    if (!discard) {
        G.in_job = 1;
        while (G.gate_closed) msleep(1);
        if (j->work_ms) msleep(j->work_ms);
    }
    pthread_mutex_lock(&G.mu);
    if (discard) G.discarded[G.nd++] = j->id;
    else { G.seq[G.n++] = j->id; if (j->fail) G.failed++; }
    pthread_mutex_unlock(&G.mu);
    if (!discard) G.in_job = 0;
    free(j);
}
static void reset(void) { pthread_mutex_lock(&G.mu); G.n = G.nd = G.failed = 0; G.gate_closed = 0; G.in_job = 0; pthread_mutex_unlock(&G.mu); }
static bool submit(lagfx_cq_t *q, int id, uint64_t bytes, bool fail, unsigned work_ms, lagfx_cq_rc_t *rc_out) {
    lagfx_cq_rc_t rc = lagfx_cq_reserve(q, bytes);
    if (rc_out) *rc_out = rc;
    if (rc != LAGFX_CQ_OK) return false;
    job_t *j = malloc(sizeof *j);
    j->id = id, j->fail = fail, j->work_ms = work_ms;
    lagfx_cq_push(q, j, bytes);
    return true;
}

/* 1. order: jobs run exactly in submission order, all of them, accounting returns to zero */
static void test_order(void) {
    reset();
    lagfx_cq_t *q = lagfx_cq_new(1u << 30, 1000, run, NULL);
    assert(q);
    for (int i = 0; i < 300; i++) assert(submit(q, i, 100, false, i % 17 == 0 ? 1 : 0, NULL));
    assert(lagfx_cq_flush(q, 20000));
    lagfx_cq_stats_t st; lagfx_cq_stats(q, &st);
    assert(G.n == 300 && st.submitted == 300 && st.done == 300 && st.bytes_now == 0 && st.jobs_now == 0);
    for (int i = 0; i < 300; i++) assert(G.seq[i] == i);
    assert(lagfx_cq_free(q, 1000) == 0);
    puts("PASS: capq order (300 jobs in submission order, accounting back to zero)");
}

/* 2. saturation: with a worker that cannot drain, bytes and jobs are capped, the surplus is DROPPED and COUNTED, reserve never blocks */
static void test_saturation(void) {
    reset();
    G.gate_closed = 1;
    lagfx_cq_t *q = lagfx_cq_new(1000, 100, run, NULL);
    lagfx_cq_rc_t rc;
    uint64_t t0 = now_ms();
    assert(submit(q, 1, 400, false, 0, &rc) && rc == LAGFX_CQ_OK);
    assert(submit(q, 2, 400, false, 0, &rc));
    assert(!submit(q, 3, 400, false, 0, &rc) && rc == LAGFX_CQ_E_BYTES);        /* 1200 > 1000 */
    assert(submit(q, 4, 200, false, 0, &rc));                                   /* exactly fits: 1000 */
    assert(!submit(q, 5, 1, false, 0, &rc) && rc == LAGFX_CQ_E_BYTES);
    assert(!submit(q, 6, 5000, false, 0, &rc) && rc == LAGFX_CQ_E_BYTES);       /* larger than the whole cap */
    assert(now_ms() - t0 < 500);                                                /* none of the refusals waited for the stuck worker */
    lagfx_cq_stats_t st; lagfx_cq_stats(q, &st);
    assert(st.drop_bytes == 3 && st.drop_jobs == 0 && st.bytes_now == 1000 && st.jobs_now == 3 && st.bytes_max == 1000);
    /* a cancelled reservation is given back and is not a drop */
    G.gate_closed = 1;
    lagfx_cq_t *q2 = lagfx_cq_new(10, 2, run, NULL);
    assert(lagfx_cq_reserve(q2, 10) == LAGFX_CQ_OK);
    assert(lagfx_cq_reserve(q2, 1) == LAGFX_CQ_E_BYTES);
    lagfx_cq_cancel(q2, 10);
    assert(lagfx_cq_reserve(q2, 10) == LAGFX_CQ_OK);
    lagfx_cq_cancel(q2, 10);
    lagfx_cq_stats(q2, &st);
    assert(st.drop_bytes == 1 && st.bytes_now == 0 && st.jobs_now == 0 && st.submitted == 0);
    /* job-count cap */
    lagfx_cq_t *q3 = lagfx_cq_new(1u << 30, 3, run, NULL);
    for (int i = 0; i < 3; i++) assert(submit(q3, 100 + i, 1, false, 0, &rc));
    assert(!submit(q3, 103, 1, false, 0, &rc) && rc == LAGFX_CQ_E_JOBS);
    lagfx_cq_stats(q3, &st);
    assert(st.drop_jobs == 1 && st.jobs_now == 3);
    /* zero caps admit nothing */
    lagfx_cq_t *q4 = lagfx_cq_new(0, 0, run, NULL);
    assert(lagfx_cq_reserve(q4, 0) == LAGFX_CQ_E_JOBS);
    /* release: everything admitted runs, in order, nothing dropped is run */
    G.gate_closed = 0;
    assert(lagfx_cq_flush(q, 5000) && lagfx_cq_flush(q3, 5000));
    lagfx_cq_stats(q, &st);
    assert(st.done == 3 && st.bytes_now == 0);
    lagfx_cq_free(q, 1000); lagfx_cq_free(q2, 1000); lagfx_cq_free(q3, 1000); lagfx_cq_free(q4, 1000);
    pthread_mutex_lock(&G.mu);
    assert(G.n == 6);   /* 3 + 3 */
    int a[3] = { 1, 2, 4 }, found = 0;
    for (int i = 0; i < G.n; i++) for (int k = 0; k < 3; k++) if (G.seq[i] == a[k]) found |= 1 << k;
    assert(found == 7);
    for (int i = 0; i < G.n; i++) assert(G.seq[i] != 3 && G.seq[i] != 5 && G.seq[i] != 6 && G.seq[i] != 103);
    pthread_mutex_unlock(&G.mu);
    puts("PASS: capq saturation (bytes + jobs caps, drops counted, no blocking, cancel gives the reservation back)");
}

/* 3. a producer hammering a slow worker never exceeds the caps and attempts == accepted + dropped */
static void test_producer_bound(void) {
    reset();
    lagfx_cq_t *q = lagfx_cq_new(5000, 16, run, NULL);
    int acc = 0, att = 0;
    for (int i = 0; i < 2000; i++) { att++; if (submit(q, i, 100 + (uint64_t)(i % 7) * 100, false, i % 50 == 0 ? 2 : 0, NULL)) acc++; }
    assert(lagfx_cq_flush(q, 30000));
    lagfx_cq_stats_t st; lagfx_cq_stats(q, &st);
    assert(st.bytes_max <= 5000 && st.jobs_max <= 16);
    assert(st.submitted == (uint64_t)acc && st.done == (uint64_t)acc && st.drop_bytes + st.drop_jobs == (uint64_t)(att - acc) && acc > 0 && acc < att);
    for (int i = 1; i < G.n; i++) assert(G.seq[i] > G.seq[i - 1]);   /* order survives drops */
    lagfx_cq_free(q, 1000);
    puts("PASS: capq producer bound (never above the caps, attempts == accepted + dropped, order kept)");
}

static lagfx_cq_t *g_qq; static uint64_t g_discarded;
static void *freer(void *a) { (void)a; g_discarded = lagfx_cq_free(g_qq, 100); return NULL; }
/* 4. stop: a normal stop runs everything; a stop whose timeout expires discards the queued rest (and frees it), the running job finishes; reserve after stop is refused */
static void test_stop(void) {
    reset();
    lagfx_cq_t *q = lagfx_cq_new(1u << 30, 100, run, NULL);
    for (int i = 0; i < 10; i++) assert(submit(q, i, 10, false, 5, NULL));
    assert(lagfx_cq_free(q, 10000) == 0);
    assert(G.n == 10 && G.nd == 0);   /* flush on stop: nothing lost */

    reset();
    G.gate_closed = 1;
    q = lagfx_cq_new(1u << 30, 100, run, NULL);
    for (int i = 0; i < 6; i++) assert(submit(q, i, 10, false, 0, NULL));
    while (!G.in_job) msleep(1);                                        /* job 0 is running (blocked on the gate), 1..5 are queued */
    g_qq = q; g_discarded = 0;
    pthread_t th;
    pthread_create(&th, NULL, freer, NULL);
    msleep(40);
    lagfx_cq_rc_t rc = lagfx_cq_reserve(q, 1);                          /* stopping: refused, counted */
    assert(rc == LAGFX_CQ_E_STOPPED);
    msleep(150);                                                        /* the 100 ms timeout has expired: the queue is in discard mode */
    G.gate_closed = 0;
    pthread_join(th, NULL);
    assert(g_discarded == 5 && G.n == 1 && G.nd == 5 && G.seq[0] == 0);
    for (int i = 0; i < 5; i++) assert(G.discarded[i] == i + 1);       /* discards are in order too */
    puts("PASS: capq stop (drains by default, discards the rest after the timeout, refuses new work, joins)");
}

/* 5. failure injection: a job that reports a failed write does not stop the worker or change the order; the producer never sees it */
static void test_failure(void) {
    reset();
    lagfx_cq_t *q = lagfx_cq_new(1u << 30, 100, run, NULL);
    for (int i = 0; i < 50; i++) assert(submit(q, i, 10, i % 3 == 0, 0, NULL));
    assert(lagfx_cq_flush(q, 5000));
    assert(G.n == 50 && G.failed == 17);
    for (int i = 0; i < 50; i++) assert(G.seq[i] == i);
    lagfx_cq_stats_t st; lagfx_cq_stats(q, &st);
    assert(st.done == 50 && st.jobs_now == 0);
    lagfx_cq_free(q, 1000);
    puts("PASS: capq failure injection (failing jobs do not stop or reorder the queue)");
}

/* 6. flush: returns false on timeout while a job is stuck, true afterwards */
static void test_flush(void) {
    reset();
    G.gate_closed = 1;
    lagfx_cq_t *q = lagfx_cq_new(1u << 30, 10, run, NULL);
    assert(lagfx_cq_flush(q, 50));                       /* empty: immediately true */
    assert(submit(q, 1, 1, false, 0, NULL));
    uint64_t t0 = now_ms();
    assert(!lagfx_cq_flush(q, 80));
    assert(now_ms() - t0 >= 70 && now_ms() - t0 < 2000);
    assert(!lagfx_cq_flush(q, 0));                       /* timeout 0 = poll */
    G.gate_closed = 0;
    assert(lagfx_cq_flush(q, 5000));
    lagfx_cq_free(q, 1000);
    puts("PASS: capq flush (bounded wait, false while busy, true when idle)");
}

/* 7. memory budget: bytes of the RUNNING job count until it finishes; reservation happens before any copy; a per-job cap refuses one oversized job; the peak is recorded and never above the cap */
static void test_budget(void) {
    reset();
    G.gate_closed = 1;
    lagfx_cq_t *q = lagfx_cq_new(1000, 10, run, NULL);
    assert(submit(q, 1, 600, false, 0, NULL));
    while (!G.in_job) msleep(1);                          /* job 1 is being processed by the worker: it is no longer queued, its 600 bytes are still held */
    lagfx_cq_stats_t st; lagfx_cq_stats(q, &st);
    assert(st.bytes_now == 600 && st.jobs_now == 1);
    lagfx_cq_rc_t rc;
    assert(!submit(q, 2, 600, false, 0, &rc) && rc == LAGFX_CQ_E_BYTES);   /* 600 running + 600 > 1000: refused although the queue itself is empty */
    assert(submit(q, 3, 400, false, 0, &rc));                              /* 600 + 400 fits exactly */
    G.gate_closed = 0;
    assert(lagfx_cq_flush(q, 5000));
    assert(submit(q, 4, 1000, false, 0, &rc));                             /* released after the worker finished */
    assert(lagfx_cq_flush(q, 5000));
    lagfx_cq_stats(q, &st);
    assert(st.bytes_max == 1000 && st.bytes_now == 0 && st.drop_bytes == 1);
    lagfx_cq_free(q, 1000);
    /* per-job cap */
    q = lagfx_cq_new(1u << 30, 10, run, NULL);
    lagfx_cq_set_max_job_bytes(q, 500);
    assert(submit(q, 10, 500, false, 0, &rc) && !submit(q, 11, 501, false, 0, &rc) && rc == LAGFX_CQ_E_EXEC);
    assert(lagfx_cq_flush(q, 5000));
    lagfx_cq_stats(q, &st);
    assert(st.drop_exec == 1 && st.drop_bytes == 0 && st.bytes_now == 0 && st.bytes_max == 500);
    lagfx_cq_free(q, 1000);
    /* a slow worker with a fast producer: the peak never passes the cap whatever the delay */
    reset();
    q = lagfx_cq_new(3000, 100, run, NULL);
    for (int i = 0; i < 100; i++) (void)submit(q, i, 700, false, 3, NULL);
    assert(lagfx_cq_flush(q, 30000));
    lagfx_cq_stats(q, &st);
    assert(st.bytes_max <= 3000 && st.bytes_max >= 2800 && st.drop_bytes > 0 && st.bytes_now == 0);
    lagfx_cq_free(q, 1000);
    puts("PASS: capq budget (running job counted, reserve before copy, per-job cap, peak <= cap with a slow worker)");
}

int main(void) {
    test_order();
    test_saturation();
    test_producer_bound();
    test_stop();
    test_failure();
    test_flush();
    test_budget();
    puts("arm64-capq-unit: OK");
    return 0;
}
