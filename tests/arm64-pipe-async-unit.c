/* ARM64 exec with LAGFX_PIPE_ASYNC=1: a draw whose pipeline is still compiling defers the whole command (it stays in the ring), and nothing else is blocked meanwhile.
 * Reuses the harness of arm64-exec-run-unit.c (real lavapipe recording, pixel readback). The slow / failing builder is a TEST HOOK (lagfx_pipe_async_test_builder) that sleeps and
 * then builds the real pipeline. Says NOTHING about a hardware GPU driver (no Adreno here): the 20-32 s Turnip compile itself is not reproduced, only its shape (a long wait).
 * SPDX-License-Identifier: MIT */
#define main exec_run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/pipeline_async.h"
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

#define BLUE 0xff0000ffu
static _Atomic int g_calls, g_fail, g_delay_ms, g_real = 1;
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }
static lagfx_status_t slow_builder(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {
    atomic_fetch_add(&g_calls, 1);
    usleep((useconds_t)atomic_load(&g_delay_ms) * 1000u);
    if (atomic_load(&g_fail)) { *out = VK_NULL_HANDLE; if (var) *var = 0; return LAGFX_ERR_BACKEND; }
    return lagfx_pipeline_build_fallback(dev, d, out, var);
}
static void arm(int delay_ms, int fail) { atomic_store(&g_calls, 0); atomic_store(&g_delay_ms, delay_ms); atomic_store(&g_fail, fail); }
#define CH1 (1u << 1)

/* run the held command(s) like the shell's timer does: poll until nothing is held (bounded) */
static void timer_until_idle(lagfx_protocol_t *p, unsigned max_ms) {
    uint64_t t0 = now_ms();
    while (p->a64_held_chan_mask || p->a64_pipe_wait_mask) {
        assert(now_ms() - t0 < max_ms);
        lagfx_arm64_poll_completions(p);
        usleep(5000);
    }
}
struct lk { lagfx_protocol_t *p; bool got; uint64_t us; };
static void *try_lock_thread(void *a) {
    struct lk *l = a; uint64_t t0 = now_ms();
    l->got = lagfx_a64_exec_trylock(l->p);
    if (l->got) lagfx_a64_exec_unlock(l->p);
    l->us = now_ms() - t0;
    return NULL;
}

static void draw_exec(lagfx_protocol_t *p, uint16_t load, const double *clear, int ndraw) {
    cb_reset(); cb_pass(REF_TEX, load, clear); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
    for (int i = 0; i < ndraw; i++) cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
}

/* (1) + (3) + rollback: the exec returns at once, the VM side stays usable, the exec is re-run when the build is done, result == the synchronous one */
static void test_defer_and_rerun(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_PIPE_ASYNC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    { uint32_t pat[RT_W * RT_H]; for (uint32_t i = 0; i < RT_W * RT_H; i++) pat[i] = 0xff112233u; va_write((uint64_t)VPN_TEX << 14, pat, sizeof pat); }   /* guest content of the target: a lost upload would show as a wrong pixel */
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    arm(600, 0);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    uint64_t seen0 = p->total_cmds_seen;
    uint64_t t0 = now_ms();
    draw_exec(p, 1 /* Load */, (double[4]){0, 0, 0, 0}, 2 /* two draws, same pipeline key */);
    assert(now_ms() - t0 < 300);                                       /* the 600 ms compile did NOT stall the doorbell path */
    assert(R->exec_deferred_pipe == 1 && R->submits == 0);             /* nothing was submitted */
    assert(R->draws_deferred_pend >= 1 && R->draws_deferred_pend == R->draws_skipped && R->no_pipeline == 0);   /* deferred-for-rerun draws are counted apart from real drops */
    assert((p->a64_pipe_wait_mask & CH1) && (p->a64_held_chan_mask & CH1));
    assert(p->total_cmds_seen == seen0);                               /* the command was not consumed: it stays in the ring, no stamp */
    assert(lagfx_a64_exec_pipe_inflight(p) == 1);                      /* one build for the two draws */
    /* (1) other work proceeds during the build: the timer poll returns at once, the execution lock is free for another thread */
    t0 = now_ms();
    lagfx_arm64_poll_completions(p);
    assert(now_ms() - t0 < 100 && (p->a64_pipe_wait_mask & CH1) && R->submits == 0);   /* still compiling: not re-run, not blocked */
    struct lk l = { p, false, 0 }; pthread_t th; pthread_create(&th, NULL, try_lock_thread, &l); pthread_join(th, NULL);
    assert(l.got && l.us < 100);
    timer_until_idle(p, 10000);
    assert(atomic_load(&g_calls) == 1);                                /* (3) built once: two draws, one re-run */
    assert(R->execs == 2 && R->submits == 1 && R->exec_redriven_pipe == 1 && R->pipe_async_ok == 1 && p->total_cmds_seen == seen0 + 1);
    uint8_t img[RT_W * RT_H * 4]; uint32_t w, h;
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h));
    assert(px(img, 8, 8) == RED);                                      /* drawn */
    assert(px(img, 0, 0) == 0xff112233u && px(img, 15, 15) == 0xff112233u);   /* Load kept what the guest page held: the upload of the discarded recording was redone */
    /* the pipeline is cached now: the next exec does not defer and does not build */
    draw_exec(p, 2, (double[4]){0, 1, 0, 1}, 1);
    assert(R->exec_deferred_pipe == 1 && atomic_load(&g_calls) == 1 && R->submits == 2);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, &w, &h) && px(img, 8, 8) == RED && px(img, 0, 0) == GREEN);
    lagfx_a64_exec_drop_task(p, 1);
    lagfx_a64_exec_free(p);
    unmk(p);
    puts("PASS: slow build defers the exec, VM side not blocked, re-run gives the synchronous result, one build per key");
}

/* (2) order: exec A (needs the slow pipeline) is followed by exec B (needs none). B must not overtake A: the final pixel is B's. */
static void test_order_preserved(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_PIPE_ASYNC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    arm(300, 0);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_exec(p, 2, (double[4]){0, 1, 0, 1}, 1);                       /* A: clear green + red triangle */
    cb_reset(); cb_pass(REF_TEX, 2, (double[4]){0, 0, 1, 1}); exec(p, 1, cb_finish(), true);   /* B: clear blue, no draw: would complete at once if it could overtake */
    assert(R->exec_deferred_pipe == 1 && R->submits == 0 && R->passes == 1);   /* B has NOT run (its pass would have counted) */
    timer_until_idle(p, 10000);
    assert(R->submits == 2 && atomic_load(&g_calls) == 1);
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL));
    assert(px(img, 8, 8) == BLUE && px(img, 0, 0) == BLUE);            /* A then B: B's clear covers A's triangle; the reverse order would leave RED at (8,8) */
    lagfx_a64_exec_drop_task(p, 1);
    lagfx_a64_exec_free(p);
    unmk(p);
    puts("PASS: command order preserved behind a deferred exec");
}

/* (4) a failing build: reported once, the exec completes without the draw, nothing hangs, the failure is cached (no second build) */
static void test_build_failure(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_PIPE_ASYNC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    arm(100, 1);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_exec(p, 2, (double[4]){0, 1, 0, 1}, 1);
    assert(R->exec_deferred_pipe == 1);
    timer_until_idle(p, 10000);
    assert(R->submits == 1 && R->pipe_async_fail == 1 && p->diag2.exec.pipe.pipe_build_failed == 1 && R->no_pipeline >= 1);
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL));
    assert(px(img, 8, 8) == GREEN);                                    /* the draw was dropped (as a failed synchronous build drops it), the clear is there */
    draw_exec(p, 2, (double[4]){0, 0, 1, 1}, 1);                       /* cached failure: no new build, no deferral */
    assert(atomic_load(&g_calls) == 1 && R->exec_deferred_pipe == 1 && R->submits == 2);
    lagfx_a64_exec_drop_task(p, 1);
    lagfx_a64_exec_free(p);
    unmk(p);
    puts("PASS: failed async build reported, exec completes, no deadlock");
}

/* shutdown while a build is running: bounded, nothing leaks into a crash; and with the bound shorter than the build the pipeline objects are leaked, not freed under the worker */
static void test_shutdown_during_build(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_PIPE_ASYNC", "1", 1);
    for (int pass = 0; pass < 2; pass++) {
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        def_task(p, 1);
        build_objects();
        lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
        arm(pass ? 500 : 250, 1);                                      /* failing fake: nothing real is built, so the worker never touches freed shader modules */
        setenv("LAGFX_PIPE_JOIN_MS", pass ? "50" : "5000", 1);
        draw_exec(p, 2, (double[4]){0, 1, 0, 1}, 1);
        assert(p->diag2.exec.run.exec_deferred_pipe == 1);
        usleep(30000);
        uint64_t t0 = now_ms();
        lagfx_a64_exec_free(p);
        uint64_t dt = now_ms() - t0;
        assert(pass ? dt < 400 : (dt < 1500));
        assert(g_dev->vk->leak_device == (pass == 1));   /* the worker is still in the driver only in the short-bound pass: the VkDevice must then be kept alive at device shutdown */
        g_dev->vk->leak_device = false;                    /* this device is shared with the other tests: the flag is only asserted here */
        p->a64_pipe_wait_mask = 0, p->a64_held_chan_mask = 0;
        unmk(p);
        if (pass) usleep(700000);                                      /* the detached worker ends and frees itself */
    }
    unsetenv("LAGFX_PIPE_JOIN_MS");
    puts("PASS: shutdown during a running build is bounded");
}

/* LAGFX_TEST_ONLY=<substring of a test name>: run only the matching tests (repeat loops under ASAN/TSAN: scripts/sanitizer-shutdown-loop.sh) */
#define RUN_TEST(fn) do { const char *only_ = getenv("LAGFX_TEST_ONLY"); if (!only_ || !*only_ || strstr(#fn, only_)) fn(); } while (0)

int main(void) {
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    lagfx_pipe_async_test_builder = slow_builder;
    RUN_TEST(test_defer_and_rerun);
    RUN_TEST(test_order_preserved);
    RUN_TEST(test_build_failure);
    RUN_TEST(test_shutdown_during_build);
    lagfx_pipe_async_test_builder = NULL;
    if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
    if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
    lagfx_device_free(g_dev);
    free(g_mem);
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
