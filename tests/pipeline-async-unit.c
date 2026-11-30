/* Asynchronous pipeline compile worker (src/vulkan/pipeline_async.c) with a FAKE builder: no GPU needed.
 * Proves: (1) the caller is not blocked while a slow build is in flight, (2) results are handed out per key (order of requests is the order of builds with one worker),
 * (3) one key requested many times / from many threads is built ONCE, (4) a failing build is reported (FAILED) and nothing deadlocks, plus owner teardown and shutdown bounds.
 * SPDX-License-Identifier: MIT */
#include "vulkan/pipeline_async.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef LAGFX_HAVE_VULKAN

static _Atomic int g_calls, g_active, g_max_active;
static _Atomic int g_delay_ms;
static _Atomic int g_fail;
static _Atomic int g_order[64], g_norder;
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }

static lagfx_status_t fake_build(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {
    (void)dev;
    int a = atomic_fetch_add(&g_active, 1) + 1;
    int m = atomic_load(&g_max_active); while (a > m && !atomic_compare_exchange_weak(&g_max_active, &m, a)) {}
    atomic_fetch_add(&g_calls, 1);
    int o = atomic_fetch_add(&g_norder, 1); if (o < 64) atomic_store(&g_order[o], (int)d->color_format);   /* color_format carries the test's id */
    usleep((useconds_t)atomic_load(&g_delay_ms) * 1000u);
    atomic_fetch_sub(&g_active, 1);
    if (var) *var = 7;
    if (atomic_load(&g_fail)) { *out = VK_NULL_HANDLE; return LAGFX_ERR_BACKEND; }
    *out = (VkPipeline)(uintptr_t)(0x1000u + (unsigned)d->color_format);
    return LAGFX_OK;
}

static void reset(int delay, int fail) { atomic_store(&g_calls, 0); atomic_store(&g_active, 0); atomic_store(&g_max_active, 0); atomic_store(&g_norder, 0); atomic_store(&g_delay_ms, delay); atomic_store(&g_fail, fail); }
static lagfx_pipeline_desc_t desc_id(int id) { lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d); d.color_format = (VkFormat)id; return d; }
static VkPipeline wait_result(lagfx_pipe_async_t *pa, const void *own, const void *k, size_t kl, lagfx_pipeline_desc_t *d, lagfx_pa_result_t *r, lagfx_pa_info_t *info, unsigned max_ms) {
    VkPipeline pl = VK_NULL_HANDLE; uint64_t t0 = now_ms();
    while ((*r = lagfx_pipe_async_request(pa, own, k, kl, d, &pl, info)) == LAGFX_PA_PENDING) { assert(now_ms() - t0 < max_ms); usleep(2000); }
    return pl;
}

/* (1) the request returns at once, the caller keeps working, the build finishes in the background, the result is the one the builder made */
static void test_nonblocking(void) {
    reset(300, 0);
    lagfx_pipe_async_t *pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 1);
    int owner; const char key[] = "k1"; lagfx_pipeline_desc_t d = desc_id(5); VkPipeline pl = VK_NULL_HANDLE; lagfx_pa_info_t info;
    uint64_t t0 = now_ms();
    assert(lagfx_pipe_async_request(pa, &owner, key, sizeof key, &d, &pl, &info) == LAGFX_PA_PENDING);
    assert(now_ms() - t0 < 100);   /* a 300 ms build did not block the caller */
    assert(lagfx_pipe_async_inflight(pa) == 1);
    uint64_t other = 0; for (int i = 0; i < 1000; i++) other += (uint64_t)i;   /* "another operation": runs and completes while the build is in flight */
    assert(other == 499500 && now_ms() - t0 < 150 && lagfx_pipe_async_inflight(pa) == 1);
    assert(lagfx_pipe_async_request(pa, &owner, key, sizeof key, &d, &pl, &info) == LAGFX_PA_PENDING);   /* still building */
    lagfx_pa_result_t r; pl = wait_result(pa, &owner, key, sizeof key, &d, &r, &info, 5000);
    assert(r == LAGFX_PA_READY && pl == (VkPipeline)(uintptr_t)0x1005 && info.variant == 7 && info.build_ns >= 250ull * 1000000ull);
    assert(lagfx_pipe_async_inflight(pa) == 0 && atomic_load(&g_calls) == 1);
    assert(lagfx_pipe_async_request(pa, &owner, key, sizeof key, &d, &pl, &info) == LAGFX_PA_PENDING);   /* the entry was consumed: a new request starts a new build */
    assert(lagfx_pipe_async_wait_idle(pa, 5000));
    assert(lagfx_pipe_async_forget_owner(pa, &owner, 1000));   /* the unconsumed result is dropped (fake handle: dev NULL, nothing destroyed) */
    assert(lagfx_pipe_async_free(pa, 1000));
    puts("PASS: request does not block, result handed out once");
}

/* (3) the same key from many threads at once: ONE build, everyone sees PENDING until it is done, exactly one consumer gets the result */
static lagfx_pipe_async_t *g_pa; static int g_owner; static _Atomic int g_pending_seen, g_ready, g_start;
static void *hammer(void *a) {
    (void)a; const char key[] = "dup"; lagfx_pipeline_desc_t d = desc_id(9); VkPipeline pl; lagfx_pa_info_t info;
    while (!atomic_load(&g_start)) {}
    for (int i = 0; i < 20; i++) {   /* all inside the 150 ms the build takes: every answer is PENDING */
        lagfx_pa_result_t r = lagfx_pipe_async_request(g_pa, &g_owner, key, sizeof key, &d, &pl, &info);
        if (r == LAGFX_PA_PENDING) atomic_fetch_add(&g_pending_seen, 1);
        else atomic_fetch_add(&g_ready, 1);   /* only possible if the build had finished: counted, asserted below */
        usleep(2000);
    }
    return NULL;
}
static void test_duplicate_key(void) {
    reset(400, 0); atomic_store(&g_pending_seen, 0); atomic_store(&g_ready, 0); atomic_store(&g_start, 0);
    g_pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 4);
    pthread_t th[8];
    for (int i = 0; i < 8; i++) pthread_create(&th[i], NULL, hammer, NULL);
    atomic_store(&g_start, 1);
    for (int i = 0; i < 8; i++) pthread_join(th[i], NULL);
    assert(atomic_load(&g_ready) == 0 && atomic_load(&g_pending_seen) == 160);
    assert(lagfx_pipe_async_wait_idle(g_pa, 5000));
    assert(atomic_load(&g_calls) == 1);           /* the key was compiled once although 8 threads asked 160 times while it ran */
    assert(atomic_load(&g_max_active) == 1);      /* never two concurrent compiles of the key */
    lagfx_pa_stats_t st; lagfx_pipe_async_stats(g_pa, &st);
    assert(st.requested == 1 && st.dedup_hits == 159 && st.built_ok == 1 && st.consumed == 0);
    VkPipeline pl; lagfx_pa_result_t r; lagfx_pipeline_desc_t d = desc_id(9); lagfx_pa_info_t in;   /* exactly one consumer gets the result */
    pl = wait_result(g_pa, &g_owner, "dup", 4, &d, &r, &in, 1000);
    assert(r == LAGFX_PA_READY && pl == (VkPipeline)(uintptr_t)0x1009);
    assert(lagfx_pipe_async_free(g_pa, 1000));
    puts("PASS: duplicate key compiled once");
}

/* (2) distinct keys run in request order on one worker (the order the exec asked in), in parallel on several */
static void test_order_and_parallel(void) {
    reset(40, 0);
    lagfx_pipe_async_t *pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 1);
    int owner; VkPipeline pl;
    for (int i = 1; i <= 6; i++) { char k[8]; snprintf(k, sizeof k, "k%d", i); lagfx_pipeline_desc_t d = desc_id(i); assert(lagfx_pipe_async_request(pa, &owner, k, strlen(k) + 1, &d, &pl, NULL) == LAGFX_PA_PENDING); }
    assert(lagfx_pipe_async_wait_idle(pa, 5000) && atomic_load(&g_calls) == 6 && atomic_load(&g_max_active) == 1);
    for (int i = 0; i < 6; i++) assert(atomic_load(&g_order[i]) == i + 1);
    for (int i = 1; i <= 6; i++) { char k[8]; snprintf(k, sizeof k, "k%d", i); lagfx_pipeline_desc_t d = desc_id(i); lagfx_pa_result_t r; lagfx_pa_info_t in; VkPipeline x = wait_result(pa, &owner, k, strlen(k) + 1, &d, &r, &in, 1000); assert(r == LAGFX_PA_READY && x == (VkPipeline)(uintptr_t)(0x1000u + (unsigned)i)); }
    assert(lagfx_pipe_async_free(pa, 1000));
    reset(200, 0);
    pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 3);
    uint64_t t0 = now_ms();
    for (int i = 1; i <= 3; i++) { char k[8]; snprintf(k, sizeof k, "p%d", i); lagfx_pipeline_desc_t d = desc_id(i); assert(lagfx_pipe_async_request(pa, &owner, k, strlen(k) + 1, &d, &pl, NULL) == LAGFX_PA_PENDING); }
    assert(lagfx_pipe_async_wait_idle(pa, 5000));
    assert(now_ms() - t0 < 500 && atomic_load(&g_max_active) >= 2);   /* three 200 ms builds did not run one after the other */
    assert(lagfx_pipe_async_forget_owner(pa, &owner, 1000) && lagfx_pipe_async_free(pa, 1000));
    puts("PASS: build order and parallel workers");
}

/* (4) a failing build is reported as FAILED (once), the worker survives and builds the next key, nothing deadlocks */
static void test_failure(void) {
    reset(30, 1);
    lagfx_pipe_async_t *pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 1);
    int owner; lagfx_pipeline_desc_t d = desc_id(3); lagfx_pa_result_t r; lagfx_pa_info_t in;
    VkPipeline pl = wait_result(pa, &owner, "f", 2, &d, &r, &in, 5000);
    assert(r == LAGFX_PA_FAILED && pl == VK_NULL_HANDLE && in.variant == 7);
    atomic_store(&g_fail, 0);
    d = desc_id(4); pl = wait_result(pa, &owner, "g", 2, &d, &r, &in, 5000);
    assert(r == LAGFX_PA_READY && pl == (VkPipeline)(uintptr_t)0x1004);
    lagfx_pa_stats_t st; lagfx_pipe_async_stats(pa, &st);
    assert(st.built_fail == 1 && st.built_ok == 1 && st.consumed == 2);
    assert(lagfx_pipe_async_free(pa, 1000));
    puts("PASS: failed build reported, no deadlock");
}

/* teardown: queued builds of a dying owner are cancelled, a running one is waited for; shutdown is bounded and cancels what has not started */
static void test_teardown(void) {
    reset(300, 1);   /* failing fake: no handle to destroy */
    lagfx_pipe_async_t *pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 1);
    int a, b; VkPipeline pl;
    lagfx_pipeline_desc_t d = desc_id(1);
    assert(lagfx_pipe_async_request(pa, &a, "x", 2, &d, &pl, NULL) == LAGFX_PA_PENDING);   /* starts */
    usleep(50000);
    assert(lagfx_pipe_async_request(pa, &a, "y", 2, &d, &pl, NULL) == LAGFX_PA_PENDING);   /* queued behind it */
    assert(lagfx_pipe_async_request(pa, &b, "z", 2, &d, &pl, NULL) == LAGFX_PA_PENDING);   /* another owner, queued */
    uint64_t t0 = now_ms();
    assert(!lagfx_pipe_async_forget_owner(pa, &a, 50));            /* x is still inside the builder: not released */
    assert(now_ms() - t0 < 250);
    assert(lagfx_pipe_async_forget_owner(pa, &a, 2000));           /* x finished, y was cancelled */
    assert(atomic_load(&g_calls) <= 2);
    t0 = now_ms();
    assert(lagfx_pipe_async_free(pa, 3000));                       /* z: either cancelled or finished, bounded */
    assert(now_ms() - t0 < 1500);
    /* shutdown with a build that outlives the bound: free returns in time, reports false, worker is detached and cleans up after itself */
    reset(500, 1);
    pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 1);
    assert(lagfx_pipe_async_request(pa, &a, "x", 2, &d, &pl, NULL) == LAGFX_PA_PENDING);
    usleep(50000);
    t0 = now_ms();
    assert(!lagfx_pipe_async_free(pa, 100));
    assert(now_ms() - t0 < 400);
    usleep(800000);   /* the detached worker finishes and frees; a crash / use-after-free would show here */
    assert(atomic_load(&g_calls) == 1);
    puts("PASS: owner teardown and bounded shutdown");
}

/* LONG (only with LAGFX_LONG_TESTS=1, ~30 s): the device-observed Turnip compile time (25 s) with the real timing: while two builds run, every request / poll returns in well under 50 ms,
 * unrelated work keeps running, the result arrives only after the build, and a shutdown during the build returns within its bound instead of waiting the 25 s. */
static void test_long_build(void) {
    reset(25000, 0);
    lagfx_pipe_async_t *pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 2);
    int owner; const char k1[] = "turnip-fs-09fbb7b8", k2[] = "turnip-fs-other"; lagfx_pipeline_desc_t d1 = desc_id(11), d2 = desc_id(12); VkPipeline pl = VK_NULL_HANDLE; lagfx_pa_info_t info;
    uint64_t t0 = now_ms(), worst = 0; lagfx_pa_result_t r = LAGFX_PA_PENDING, r2 = LAGFX_PA_PENDING; uint64_t polls = 0;
    assert(lagfx_pipe_async_request(pa, &owner, k1, sizeof k1, &d1, &pl, &info) == LAGFX_PA_PENDING);
    assert(lagfx_pipe_async_request(pa, &owner, k2, sizeof k2, &d2, &pl, &info) == LAGFX_PA_PENDING);
    uint64_t t_k2 = 0; VkPipeline pl2 = VK_NULL_HANDLE; lagfx_pa_info_t info2;
    while (now_ms() - t0 < 40000u) {
        if (!t_k2) { lagfx_pa_result_t q = lagfx_pipe_async_request(pa, &owner, k2, sizeof k2, &d2, &pl2, &info2); if (q == LAGFX_PA_READY) t_k2 = now_ms() - t0; else assert(q == LAGFX_PA_PENDING); }
        uint64_t a = now_ms(); r = lagfx_pipe_async_request(pa, &owner, k1, sizeof k1, &d1, &pl, &info); uint64_t el = now_ms() - a; if (el > worst) worst = el; polls++;
        if (r != LAGFX_PA_PENDING) break;
        usleep(20000);
    }
    uint64_t took = now_ms() - t0;
    while (!t_k2 && now_ms() - t0 < 40000u) {   /* the second key was requested a moment after the first: it may still be a few ms away */
        lagfx_pa_result_t q = lagfx_pipe_async_request(pa, &owner, k2, sizeof k2, &d2, &pl2, &info2); if (q == LAGFX_PA_READY) t_k2 = now_ms() - t0; else usleep(2000);
    }
    assert(r == LAGFX_PA_READY && pl == (VkPipeline)(uintptr_t)0x100b && took >= 24900u && took < 27000u);
    assert(worst < 50u && polls > 500u);   /* every one of the >500 polls during the 25 s returned in < 50 ms */
    assert(atomic_load(&g_max_active) == 2 && atomic_load(&g_calls) == 2);   /* two keys built in parallel, not queued behind each other */
    assert(t_k2 >= 24900u && t_k2 < 27000u && pl2 == (VkPipeline)(uintptr_t)0x100c);   /* the second key finished in its own 25 s window, measured separately */
    (void)r2;
    /* shutdown with a 25 s build in flight: bounded */
    reset(25000, 0);
    const char k3[] = "turnip-fs-3"; lagfx_pipeline_desc_t d3 = desc_id(13);
    assert(lagfx_pipe_async_request(pa, &owner, k3, sizeof k3, &d3, &pl, &info) == LAGFX_PA_PENDING);
    usleep(100000); uint64_t f0 = now_ms(); bool clean = lagfx_pipe_async_free(pa, 300); uint64_t fd = now_ms() - f0;
    assert(!clean && fd >= 250u && fd < 700u);   /* bound 300 ms + scheduling slack, not the 25 s */   /* did not wait the 25 s: the worker is detached and the object left to the caller to leak */
    printf("long: 25 s build, %llu polls, worst poll %llu ms, shutdown during build %llu ms (clean=%d)\n", (unsigned long long)polls, (unsigned long long)worst, (unsigned long long)fd, (int)clean);
}

/* Shutdown ordering when the build SUCCEEDS after the owner gave up (free returned false): the worker must not touch the Vulkan device any more (the owner leaks it, see lagfx_vk_shutdown /
 * lagfx_a64_exec_free): neither destroy the late pipeline of an unconsumed entry nor that of an abandoned (orphaned) one. The device handle here is VK_NULL_HANDLE, so any vkDestroyPipeline
 * the worker made would crash through the loader; the pre-existing teardown test only used FAILING builds, which never reach that code. */
static void test_abandoned_late_success(void) {
    int a; VkPipeline pl;
    lagfx_pipeline_desc_t d = desc_id(3);
    for (int orphan = 0; orphan < 2; orphan++) {
        reset(400, 0);   /* successful fake: a handle is returned */
        lagfx_pipe_async_t *pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 1);
        assert(lagfx_pipe_async_request(pa, &a, "x", 2, &d, &pl, NULL) == LAGFX_PA_PENDING);
        usleep(50000);
        if (orphan) lagfx_pipe_async_abandon(pa, &a, "x", 2);   /* RUNNING: marked, the worker unlinks it when the driver call returns */
        uint64_t t0 = now_ms();
        assert(!lagfx_pipe_async_free(pa, 100));
        assert(now_ms() - t0 < 350);
        usleep(700000);   /* the detached worker returns with a real handle: it must leave the device alone and free only host memory */
        assert(atomic_load(&g_calls) == 1);
    }
    puts("PASS: a build that succeeds after the owner gave up never touches the device");
}


/* peek: non-consuming, per key. With two workers a short build (key A) is READY while a long one (key B) still runs: a waiter of A is not held by B. Stats carry the longest build. */
static _Atomic int g_by_id_delay[32];
static lagfx_status_t fake_build_by_id(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {
    (void)dev; (void)var;
    usleep((useconds_t)atomic_load(&g_by_id_delay[(int)d->color_format & 31]) * 1000u);
    *out = (VkPipeline)(uintptr_t)(0x2000u + (unsigned)d->color_format);
    return LAGFX_OK;
}
static void test_peek_per_key(void) {
    reset(0, 0);
    atomic_store(&g_by_id_delay[1], 50); atomic_store(&g_by_id_delay[2], 700);
    lagfx_pipe_async_test_builder = fake_build_by_id;
    lagfx_pipe_async_t *pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 2);
    int owner; const char ka[] = "A", kb[] = "B"; lagfx_pipeline_desc_t da = desc_id(1), db = desc_id(2); VkPipeline pl = VK_NULL_HANDLE; lagfx_pa_info_t info;
    assert(lagfx_pipe_async_peek(pa, &owner, ka, sizeof ka) == LAGFX_PA_REFUSED);   /* no entry */
    assert(lagfx_pipe_async_request(pa, &owner, kb, sizeof kb, &db, &pl, &info) == LAGFX_PA_PENDING);
    assert(lagfx_pipe_async_request(pa, &owner, ka, sizeof ka, &da, &pl, &info) == LAGFX_PA_PENDING);
    uint64_t t0 = now_ms();
    while (lagfx_pipe_async_peek(pa, &owner, ka, sizeof ka) == LAGFX_PA_PENDING) { assert(now_ms() - t0 < 600); usleep(2000); }
    assert(lagfx_pipe_async_peek(pa, &owner, ka, sizeof ka) == LAGFX_PA_READY);   /* A done ... */
    assert(lagfx_pipe_async_peek(pa, &owner, kb, sizeof kb) == LAGFX_PA_PENDING && lagfx_pipe_async_inflight(pa) == 1);   /* ... while B still builds */
    assert(lagfx_pipe_async_peek(pa, &owner, ka, sizeof ka) == LAGFX_PA_READY);   /* peek did not consume */
    assert(lagfx_pipe_async_take_finished(pa, &owner, ka, sizeof ka, &pl, &info) == LAGFX_PA_READY && pl == (VkPipeline)(uintptr_t)0x2001);
    assert(lagfx_pipe_async_peek(pa, &owner, ka, sizeof ka) == LAGFX_PA_REFUSED);   /* consumed: gone */
    assert(lagfx_pipe_async_wait_idle(pa, 5000));
    lagfx_pa_stats_t st; lagfx_pipe_async_stats(pa, &st);
    assert(st.max_build_ns >= 650ull * 1000000ull && st.slow_builds == 0);
    assert(lagfx_pipe_async_free(pa, 2000));
    lagfx_pipe_async_test_builder = fake_build;
    puts("PASS: peek is per key and non-consuming; an unrelated long build does not hold a finished key; max_build_ns");
}

int main(void) {
    lagfx_pipe_async_test_builder = fake_build;
    test_nonblocking();
    test_duplicate_key();
    test_order_and_parallel();
    test_failure();
    test_teardown();
    test_abandoned_late_success();
    test_peek_per_key();
    if (getenv("LAGFX_LONG_TESTS") && !strcmp(getenv("LAGFX_LONG_TESTS"), "1")) test_long_build();
    lagfx_pipe_async_test_builder = NULL;
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
