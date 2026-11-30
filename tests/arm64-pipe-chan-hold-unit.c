/* LAGFX_PIPE_ASYNC=1 + LAGFX_PIPE_CHAN_HOLD=1: a channel whose command waits for a slow pipeline build holds only ITSELF. Another channel's exec (a different resource) runs and completes WHILE the
 * build runs (the old global hold kept every channel's exec behind it); an exec that shares a resource with the older deferred command waits behind it (order kept); synchronize still waits;
 * the default (env unset) keeps the old global hold. The slow builder is lagfx_pipe_async_test_builder (a sleeping fake that then builds the real pipeline): this says NOTHING about a hardware driver.
 * Harness: arm64-pipe-async-bound-unit.c (two compute channels, real lavapipe). SPDX-License-Identifier: MIT */
#define LAGFX_BOUND_AS_HARNESS 1
#include "arm64-pipe-async-bound-unit.c"

#ifdef LAGFX_HAVE_VULKAN
/* ch2 exec on REF_TEX2 only (a resource ch1's exec does not list), clearing it */
static void clear_tex2_ch2(lagfx_protocol_t *p, const double *clear) {
    cb_reset(); cb_pass(REF_TEX2, 2, clear);
    uint32_t len = cb_finish();
    uint64_t v = g_nextva, l = len; g_nextva += 0x1000; va_write(v, g_cb, len);
    uint32_t w[16], n = 0;
    w[n++] = 1; w[n++] = 1; w[n++] = 1; w[n++] = REF_TEX2; w[n++] = 2;
    memcpy(w + n, &v, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit_ch(p, 2, 0x43, w, n);
}
static uint16_t tex2_g(lagfx_protocol_t *p, lagfx_task_entry_t *t) {
    uint8_t img[RT_W * RT_H * 8]; uint32_t w, h;
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX2, img, sizeof img, &w, &h));
    uint16_t g; memcpy(&g, img + ((4u * RT_W + 4u) * 8u) + 2u, 2); return g;
}

/* (1) the point: ch2 completes during ch1's 700 ms build; ch1's own result comes after the build and equals the synchronous one */
static void test_other_channel_progresses(void) {
    setenv("LAGFX_PIPE_CHAN_HOLD", "1", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(700, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    uint64_t t0 = now_ms();
    draw_ch(p, 1, 2, 2, (double[4]){0, 0, 0, 1}, 1);                 /* ch1: needs the slow pipeline -> deferred */
    assert((p->a64_pipe_wait_mask & CH1) && R->exec_deferred_pipe == 1 && !ring_empty(1));
    const uint64_t cmds0 = p->total_cmds_seen;
    clear_tex2_ch2(p, (double[4]){0, 1, 0, 1});                      /* ch2: independent resource */
    assert(now_ms() - t0 < 400 && lagfx_a64_exec_pipe_inflight(p) == 1);   /* the build (700 ms) is still running */
    assert(ring_empty(2) && R->submits == 1 && p->total_cmds_seen == cmds0 + 1);   /* ch2 executed + completed (stamp) during the build */
    assert(tex2_g(p, t) == 0x3c00);                                  /* its pixels are there */
    assert(!(p->a64_pipe_wait_mask & CH2) && (p->a64_pipe_wait_mask & CH1) && !ring_empty(1));   /* ch1 still waits */
    clear_tex2_ch2(p, (double[4]){0, 0, 1, 1});                      /* more ch2 work: still flows */
    assert(ring_empty(2) && R->submits == 2);
    timer_until_idle(p, 10000);
    assert(ring_empty(1) && ring_empty(2) && R->submits == 3 && atomic_load(&g_calls) == 1);
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL) && px(img, 8, 8) == RED);   /* ch1's draw happened after the build */
    finish(p); unsetenv("LAGFX_PIPE_CHAN_HOLD");
    puts("PASS: chan-hold: another channel executes during a slow build; the deferred channel completes after it");
}

/* (2) conflict: ch2's exec lists REF_TEX (also in the deferred command): it waits behind it and runs after it (A then B) */
static void test_conflicting_channel_waits(void) {
    setenv("LAGFX_PIPE_CHAN_HOLD", "1", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(400, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    clear_ch(p, 2, (double[4]){0, 0, 1, 1});                         /* same texture */
    assert(R->submits == 0 && !ring_empty(2) && (p->a64_pipe_wait_mask & CH2) && R->exec_conflict_deferred == 1);
    assert(lagfx_a64_exec_pipe_inflight(p) == 1);   /* the conflict started no build of its own (checked at the end: one build in all) */
    timer_until_idle(p, 10000);
    assert(R->submits == 2 && ring_empty(1) && ring_empty(2) && !p->a64_pipe_wait_mask && atomic_load(&g_calls) == 1);
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL) && px(img, 8, 8) == BLUE);   /* A's triangle first, B's clear over it */
    finish(p); unsetenv("LAGFX_PIPE_CHAN_HOLD");
    puts("PASS: chan-hold: an exec sharing a resource with the deferred command waits behind it (order kept)");
}

/* (3) default (env unset): the old global hold, unchanged: the independent ch2 exec waits for ch1's build */
static void test_default_is_global_hold(void) {
    unsetenv("LAGFX_PIPE_CHAN_HOLD");
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(300, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 0, 0, 1}, 1);
    clear_tex2_ch2(p, (double[4]){0, 1, 0, 1});
    assert(R->submits == 0 && !ring_empty(2) && R->exec_conflict_deferred == 0);
    timer_until_idle(p, 10000);
    assert(R->submits == 2 && ring_empty(1) && ring_empty(2));
    finish(p);
    puts("PASS: default keeps the global hold");
}

/* (4) the bound still works per channel: a build that outlives LAGFX_PIPE_DEFER_MS releases its channel (the command re-runs once and fails if the build is still not finished), other channels were never held */
static void test_bound_with_chan_hold(void) {
    setenv("LAGFX_PIPE_CHAN_HOLD", "1", 1); setenv("LAGFX_PIPE_DEFER_MS", "200", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(1200, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 0, 0, 1}, 1);
    clear_tex2_ch2(p, (double[4]){0, 1, 0, 1});
    assert(ring_empty(2));
    uint64_t t0 = now_ms();
    timer_until_idle(p, 1100);
    assert(now_ms() - t0 < 1100 && R->pipe_wait_timeouts == 1 && ring_empty(1));   /* released by the bound, before the 1200 ms build ended */
    unsetenv("LAGFX_PIPE_DEFER_MS");
    finish(p); unsetenv("LAGFX_PIPE_CHAN_HOLD");
    puts("PASS: chan-hold: the per-channel wait is still bounded");
}

int main(void) {
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    lagfx_pipe_async_test_builder = slow_builder;
    test_other_channel_progresses();
    test_conflicting_channel_waits();
    test_default_is_global_hold();
    test_bound_with_chan_hold();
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
