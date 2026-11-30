/* Who waits while ONE pipeline compiles (Turnip: 20-34 s)? Host evidence for the lock / wait table (docs in the C4 hand-back) with a sleeping fake compile (the real driver is NOT involved):
 *   (1) SYNC (LAGFX_PIPE_ASYNC unset): the thread that rang the doorbell is inside the compile, AND a second thread that rings another channel blocks on the exec lock for the rest of it.
 *   (2) ASYNC + CHAN_HOLD: both doorbell calls return at once; the other channel's exec RUNS during the compile; the waiting channel completes within build time + slack.
 *   (3) ASYNC, global hold (default): both calls return at once (no CPU stall), the other channel's exec waits in its ring and completes after the build.
 *   (4) a pipeline object released while its compile runs does NOT block the exec thread (parked, released after the compile returned).
 *   (5) DEVICE_LOST during a compile (async worker / synchronous): latched, queued builds skipped, commands complete as failed, no hang, shutdown prompt.
 *   (6) the door dispatcher's current_chan_id write (before the lock) cannot redirect a drain that runs under the lock.
 * Harness: arm64-pipe-async-bound-unit.c (two compute channels, real lavapipe, fake slow builder). SPDX-License-Identifier: MIT */
#define LAGFX_BOUND_AS_HARNESS 1
#include "arm64-pipe-async-bound-unit.c"

#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/command.h"

static void clear_tex2_ch2(lagfx_protocol_t *p, const double *clear) {
    cb_reset(); cb_pass(REF_TEX2, 2, clear);
    uint32_t len = cb_finish();
    uint64_t v = g_nextva, l = len; g_nextva += 0x1000; va_write(v, g_cb, len);
    uint32_t w[16], n = 0;
    w[n++] = 1; w[n++] = 1; w[n++] = 1; w[n++] = REF_TEX2; w[n++] = 2;
    memcpy(w + n, &v, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit_ch(p, 2, 0x43, w, n);
}

typedef struct { lagfx_protocol_t *p; uint32_t ch; uint64_t t0, t1; } dr_t;
static void *drain_thread(void *a) {
    dr_t *d = a;
    d->t0 = now_ms();
    channel_compute_dispatcher_drain(d->p, d->ch);
    d->t1 = now_ms();
    return NULL;
}
static void set_vk_lost(bool v) { g_dev->vk->device_lost = v; }

/* (1) control: the synchronous compile holds the exec lock; the second doorbell blocks behind it (this is the stall the knobs remove) */
static void test_sync_path_stalls_second_thread(void) {
    unsetenv("LAGFX_PIPE_CHAN_HOLD");
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(600, 0, &t);
    unsetenv("LAGFX_PIPE_ASYNC");
    lagfx_pipe_test_sync_builder = slow_builder;
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    g_stage_only = true;
    draw_ch(p, 1, 2, 2, (double[4]){0, 0, 0, 1}, 1);
    clear_tex2_ch2(p, (double[4]){0, 1, 0, 1});
    g_stage_only = false;
    dr_t a = { p, 1, 0, 0 }, b = { p, 2, 0, 0 }; pthread_t ta, tb;
    uint64_t t0 = now_ms();
    pthread_create(&ta, NULL, drain_thread, &a);
    usleep(100000);
    pthread_create(&tb, NULL, drain_thread, &b);
    pthread_join(ta, NULL); pthread_join(tb, NULL);
    assert(a.t1 - a.t0 >= 550);                      /* the doorbell thread was inside the compile */
    assert(b.t1 - b.t0 >= 350);                      /* the OTHER thread waited on the exec lock for the rest of it */
    assert(atomic_load(&g_calls) == 1 && R->submits == 2 && ring_empty(1) && ring_empty(2));
    assert(now_ms() - t0 < 3000);
    lagfx_pipe_test_sync_builder = NULL;
    finish(p);
    puts("PASS: sync path: the doorbell thread AND a second thread are stalled for the compile (control)");
}

/* (2)/(3) async: neither doorbell call blocks; chan_hold decides whether the other channel's EXEC runs during the build */
static void async_two_threads(bool chan_hold) {
    if (chan_hold) setenv("LAGFX_PIPE_CHAN_HOLD", "1", 1); else unsetenv("LAGFX_PIPE_CHAN_HOLD");
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(700, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    g_stage_only = true;
    draw_ch(p, 1, 2, 2, (double[4]){0, 0, 0, 1}, 1);
    clear_tex2_ch2(p, (double[4]){0, 1, 0, 1});
    g_stage_only = false;
    dr_t a = { p, 1, 0, 0 }, b = { p, 2, 0, 0 }; pthread_t ta, tb;
    uint64_t t0 = now_ms();
    pthread_create(&ta, NULL, drain_thread, &a);
    usleep(100000);
    pthread_create(&tb, NULL, drain_thread, &b);
    pthread_join(ta, NULL); pthread_join(tb, NULL);
    assert(a.t1 - a.t0 < 250 && b.t1 - b.t0 < 250);  /* no vCPU-side stall in either mode */
    assert(lagfx_a64_exec_pipe_inflight(p) == 1 && (p->a64_pipe_wait_mask & CH1));   /* the 700 ms build is still running, ch1 waits */
    if (chan_hold) assert(ring_empty(2) && R->submits == 1);        /* ch2's exec ran DURING the build */
    else assert(!ring_empty(2) && R->submits == 0);                 /* global hold: ch2's exec waits in its ring (order), the call still returned */
    timer_until_idle(p, 10000);
    assert(ring_empty(1) && ring_empty(2) && R->submits == 2);
    assert(now_ms() - t0 < 700 + 1500);              /* total wait bounded by build time + slack */
    assert(atomic_load(&g_calls) == 1 && R->pipe_async_ok == 1);
    finish(p); unsetenv("LAGFX_PIPE_CHAN_HOLD");
    printf("PASS: async%s: doorbell calls return < 250 ms; other channel exec %s during the build; total wait bounded\n", chan_hold ? " + chan_hold" : " (global hold)", chan_hold ? "RUNS" : "waits");
}
static void test_async_chan_hold_no_stall(void) { async_two_threads(true); }
static void test_async_global_hold_no_cpu_stall(void) { async_two_threads(false); }

/* (4) releasing a pipeline object (the guest dropped it / rewrote its payload) while its compile runs: the exec thread must not wait for the driver */
static void test_destroy_while_compiling_does_not_block(void) {
    setenv("LAGFX_PIPE_CHAN_HOLD", "1", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(900, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    assert((p->a64_pipe_wait_mask & CH1) && lagfx_a64_exec_pipe_inflight(p) == 1);
    usleep(50000);
    uint64_t t0 = now_ms();
    lagfx_a64_exec_drop_task(p, 1);                  /* before the fix: forget_owner waited for the running build (up to LAGFX_PIPE_JOIN_MS = 40 s) holding the exec lock */
    assert(now_ms() - t0 < 200);
    assert(R->pipe_destroy_parked == 1);
    timer_until_idle(p, 15000);                      /* the build returns, the re-created object builds again and the command completes; flush_deferred releases the parked object */
    assert(ring_empty(1) && !p->a64_pipe_wait_mask && R->submits >= 1);
    for (int i = 0; i < 200 && R->pipe_destroy_retired < 1; i++) { usleep(10000); lagfx_arm64_poll_completions(p); clear_tex2_ch2(p, (double[4]){0, 0, 1, 1}); }
    assert(R->pipe_destroy_retired == 1);
    finish(p); unsetenv("LAGFX_PIPE_CHAN_HOLD");
    puts("PASS: dropping a pipeline object during its compile returns at once; the object is parked and released after the compile");
}

/* (5) DEVICE_LOST */
static lagfx_status_t lost_builder(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {
    (void)dev; (void)d;
    atomic_fetch_add(&g_calls, 1);
    usleep((useconds_t)atomic_load(&g_delay_ms) * 1000u);
    lagfx_pipe_async_test_vr = VK_ERROR_DEVICE_LOST;   /* what lagfx_pipeline_build_last_result() reports after the driver call */
    *out = VK_NULL_HANDLE; if (var) *var = 0;
    return LAGFX_ERR_BACKEND;
}
static void test_lost_during_async_compile(void) {
    setenv("LAGFX_PIPE_CHAN_HOLD", "1", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(300, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    lagfx_pipe_async_test_builder = lost_builder;
    set_vk_lost(false);
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    clear_tex2_ch2(p, (double[4]){0, 0, 1, 1});
    assert((p->a64_pipe_wait_mask & CH1) && !lagfx_vk_device_lost(g_dev->vk));
    uint64_t t0 = now_ms();
    timer_until_idle(p, 10000);
    assert(now_ms() - t0 < 2000);
    assert(lagfx_vk_device_lost(g_dev->vk));          /* latched by the worker as soon as the compile returned */
    assert(ring_empty(1) && ring_empty(2) && !p->a64_pipe_wait_mask && !p->a64_held_chan_mask);   /* nothing hangs: both commands completed (as failed) */
    assert(atomic_load(&g_calls) == 1);
    const uint64_t submits_failed0 = R->submit_failed;
    t0 = now_ms();
    for (int i = 0; i < 5; i++) { draw_ch(p, 1, 2, 2, (double[4]){1, 0, 0, 1}, 1); clear_tex2_ch2(p, (double[4]){0, 1, 0, 1}); }
    assert(now_ms() - t0 < 1500);                     /* a lost device does not slow the guest down: no compile, no wait */
    assert(ring_empty(1) && ring_empty(2) && atomic_load(&g_calls) == 1 && !p->a64_pipe_wait_mask);
    assert(R->submit_failed >= submits_failed0 + 10 || R->no_vulkan > 0);   /* each command ended as a counted failure, not as a hang */
    t0 = now_ms();
    const uint64_t failed1 = R->submit_failed, skipped1 = R->pipe_lost_skipped;
    lagfx_a64_exec_drop_task(p, 1);
    draw_ch(p, 1, 2, 2, (double[4]){1, 0, 0, 1}, 1); /* a NEW pipeline object needs a build: never built, the builder is not called again */
    /* The property: no second driver compile, the command ends (as a counted failure) and nothing waits. Which layer stops it depends on the render backend: with dynamic rendering the build is requested
     * first and the skip counter moves; on the legacy VkRenderPass path (LAGFX_VK_LEGACY_RENDERPASS_GPU=1) the failed pass setup ends the command before a pipeline is asked for. */
    assert(atomic_load(&g_calls) == 1 && ring_empty(1) && now_ms() - t0 < 1000);
    assert(R->pipe_lost_skipped > skipped1 || R->submit_failed > failed1);
    t0 = now_ms();
    finish(p);                                        /* shutdown after the latch: prompt */
    assert(now_ms() - t0 < 2000);
    lagfx_pipe_async_test_builder = slow_builder;
    set_vk_lost(false); unsetenv("LAGFX_PIPE_CHAN_HOLD");
    puts("PASS: DEVICE_LOST in an async compile: latched by the worker, waiting commands complete as failed, later commands neither build nor wait, shutdown prompt");
}

/* queued builds are not handed to a lost device (pipeline_async level, real vk latch) */
static _Atomic int g_q_calls;
static lagfx_status_t q_lost_builder(VkDevice d, const lagfx_pipeline_desc_t *desc, VkPipeline *out, uint32_t *var) {
    (void)d; (void)desc;
    atomic_fetch_add(&g_q_calls, 1);
    usleep(300000);
    lagfx_pipe_async_test_vr = VK_ERROR_DEVICE_LOST;
    *out = VK_NULL_HANDLE; if (var) *var = 0;
    return LAGFX_ERR_BACKEND;
}
static void test_lost_skips_queued_builds(void) {
    lagfx_pipe_async_build_fn saved = lagfx_pipe_async_test_builder;
    lagfx_pipe_async_test_builder = q_lost_builder;
    set_vk_lost(false); atomic_store(&g_q_calls, 0);
    lagfx_pipe_async_t *pa = lagfx_pipe_async_new(g_dev->vk->device, 1);   /* ONE worker: the others are queued behind the first */
    lagfx_pipe_async_set_vk(pa, g_dev->vk);
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    const int owner = 0; VkPipeline pl = VK_NULL_HANDLE; lagfx_pa_info_t info; char key[4][4] = { "k0", "k1", "k2", "k3" };
    uint64_t t0 = now_ms();
    for (int i = 0; i < 4; i++) assert(lagfx_pipe_async_request(pa, &owner, key[i], 4, &d, &pl, &info) == LAGFX_PA_PENDING);
    assert(lagfx_pipe_async_wait_idle(pa, 5000));
    assert(now_ms() - t0 < 1200);                     /* 4 x 300 ms would be 1200 ms: only the first reached the driver */
    assert(atomic_load(&g_q_calls) == 1 && lagfx_vk_device_lost(g_dev->vk));
    for (int i = 0; i < 4; i++) { memset(&info, 0, sizeof info); assert(lagfx_pipe_async_request(pa, &owner, key[i], 4, &d, &pl, &info) == LAGFX_PA_FAILED && info.device_lost); }
    lagfx_pa_stats_t st; lagfx_pipe_async_stats(pa, &st);
    assert(st.lost_builds == 1 && st.skipped_lost == 3 && st.built_fail == 4);
    assert(lagfx_pipe_async_free(pa, 5000));
    lagfx_pipe_async_test_builder = saved; set_vk_lost(false);
    puts("PASS: after DEVICE_LOST the queued builds are skipped (3 of 4 never reach the driver) and reported as FAILED + device_lost");
}

/* the synchronous compile reports DEVICE_LOST: latched, the exec ends as failed, nothing hangs, the next draw does not compile */
static void test_lost_during_sync_compile(void) {
    unsetenv("LAGFX_PIPE_CHAN_HOLD");
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(200, 0, &t);
    unsetenv("LAGFX_PIPE_ASYNC");
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    lagfx_pipe_test_sync_builder = lost_builder;
    set_vk_lost(false);
    uint64_t t0 = now_ms();
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    assert(lagfx_vk_device_lost(g_dev->vk) && ring_empty(1) && atomic_load(&g_calls) == 1);
    assert(now_ms() - t0 < 1500);
    lagfx_a64_exec_drop_task(p, 1);                   /* a new object: would need a new compile */
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    assert(atomic_load(&g_calls) == 1 && ring_empty(1));   /* no second compile (skipped in pipeline_for, or the exec never got that far on the lost device) */
    (void)R;
    lagfx_pipe_test_sync_builder = NULL;
    finish(p); set_vk_lost(false);
    puts("PASS: DEVICE_LOST in a synchronous compile: latched at once, the command completes, a new pipeline object is not compiled");
}

/* the guest's doorbell path overwrote current_chan_id before the lock: a drain must use its own channel */
static void test_drain_uses_its_own_channel_id(void) {
    setenv("LAGFX_PIPE_CHAN_HOLD", "1", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(400, 0, &t);
    g_stage_only = true;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    g_stage_only = false;
    p->current_chan_id = 9;                           /* what a second vCPU's door write leaves behind */
    channel_compute_dispatcher_drain(p, 1);
    assert((p->a64_pipe_wait_mask & CH1) && lagfx_a64_exec_chan_wait_held(p, 1));   /* the deferral was recorded for channel 1, not for 9 */
    assert(!lagfx_a64_exec_chan_wait_held(p, 9));
    timer_until_idle(p, 10000);
    assert(ring_empty(1));
    finish(p); unsetenv("LAGFX_PIPE_CHAN_HOLD");
    puts("PASS: a drain records its deferral under its own channel id even if current_chan_id was overwritten before the lock");
}

int main(void) {
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    lagfx_pipe_async_test_builder = slow_builder;
    RUN_TEST(test_sync_path_stalls_second_thread);
    RUN_TEST(test_async_chan_hold_no_stall);
    RUN_TEST(test_async_global_hold_no_cpu_stall);
    RUN_TEST(test_destroy_while_compiling_does_not_block);
    RUN_TEST(test_drain_uses_its_own_channel_id);
    RUN_TEST(test_lost_skips_queued_builds);
    RUN_TEST(test_lost_during_async_compile);
    RUN_TEST(test_lost_during_sync_compile);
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
