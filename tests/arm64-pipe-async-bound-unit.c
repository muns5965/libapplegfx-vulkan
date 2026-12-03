/* ARM64 exec with LAGFX_PIPE_ASYNC=1: the wait of a deferred command (a64_pipe_wait_mask) is always released and always bounded.
 * Paths: build FAILURE, CANCEL (task / pipeline dropped, ring reset by the guest), TIMEOUT (build never returns inside LAGFX_PIPE_DEFER_MS), SHUTDOWN (cq shutdown, exec free,
 * protocol reset: each alone must clear the mask, no manual clearing here). Also async-compile host tests: write-back rollback, Render + Info + Compute mix, multi-channel
 * order, worker thread / RSS. Harness: arm64-exec-run-unit.c (real lavapipe), slow / failing builder = lagfx_pipe_async_test_builder (a test hook).
 * Says NOTHING about a hardware driver: the hang is a sleeping fake builder.
 * SPDX-License-Identifier: MIT */
#define main exec_run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/pipeline_async.h"
#include "protocol/arm64_completion.h"
#include "protocol/protocol.h"
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

#define BLUE 0xff0000ffu
#define CH1 (1u << 1)
#define CH2 (1u << 2)
#define RING2_PFN0 60u
#define TABLE2_PFN 3u
static _Atomic int g_calls, g_fail, g_delay_ms;
static uint64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }
static lagfx_status_t slow_builder(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {
    atomic_fetch_add(&g_calls, 1);
    usleep((useconds_t)atomic_load(&g_delay_ms) * 1000u);
    if (atomic_load(&g_fail)) { *out = VK_NULL_HANDLE; if (var) *var = 0; return LAGFX_ERR_BACKEND; }
    return lagfx_pipeline_build_fallback(dev, d, out, var);
}
static void arm(int delay_ms, int fail) { atomic_store(&g_calls, 0); atomic_store(&g_delay_ms, delay_ms); atomic_store(&g_fail, fail); }

/* ---- two compute channels (1 and 2), own ring + write pointer each ---- */
static uint32_t g_wpc[3];
static bool g_stage_only;
static void setup_ch2(void) {
    uint64_t d = ((uint64_t)SHARED_PFN << 14) + LAGFX_RING_FIFO_DESC_BASE_OFFSET + LAGFX_RING_FIFO_DESC_BYTES;
    put32(d + 0x0c, 2); put32(d + 0x10, TABLE2_PFN);
    for (uint32_t i = 0; i < 4; i++) put32(((uint64_t)TABLE2_PFN << 14) + 4u * i, RING2_PFN0 + i);
    g_wpc[1] = g_wpc[2] = 0;
}
static uint64_t desc_of(uint32_t ch) { return ((uint64_t)SHARED_PFN << 14) + LAGFX_RING_FIFO_DESC_BASE_OFFSET + (uint64_t)(ch - 1u) * LAGFX_RING_FIFO_DESC_BYTES; }
static uint32_t get32(uint64_t gpa) { uint32_t v; memcpy(&v, g_mem + gpa, 4); return v; }
static void submit_ch(lagfx_protocol_t *p, uint32_t ch, uint16_t op, const uint32_t *words, uint32_t nwords) {
    uint32_t len = 12u + nwords * 4u;
    uint64_t ring = (uint64_t)(ch == 1 ? RING_PFN0 : RING2_PFN0) << 14;
    uint8_t cmd[2048]; memset(cmd, 0, sizeof cmd);
    uint16_t arg8 = 0; uint32_t stamp = g_wpc[ch] + 1u;
    memcpy(cmd, &op, 2); memcpy(cmd + 2, &arg8, 2); memcpy(cmd + 4, &len, 4); memcpy(cmd + 8, &stamp, 4);
    if (nwords) memcpy(cmd + 12, words, nwords * 4u);
    assert(g_wpc[ch] % 0x10000u + len <= 0x10000u);
    memcpy(g_mem + ring + (g_wpc[ch] % 0x10000u), cmd, len);
    g_wpc[ch] += len;
    put32(desc_of(ch) + 0x00, g_wpc[ch]);
    if (g_stage_only) return;   /* arm64-pipe-stall-unit.c: the command is in the ring, the drain (the doorbell) is rung from another thread */
    p->current_chan_id = (uint8_t)ch;
    channel_compute_dispatcher_drain(p, ch);
}
/* exec: task, resources {REF_TEX texflag, VB, PIPE, IB}, nbuf buffers {va, len} */
static void exec_bufs(lagfx_protocol_t *p, uint32_t ch, uint32_t texflag, uint32_t nbuf, const uint64_t *va, const uint64_t *len) {
    uint32_t w[64], n = 0;
    w[n++] = 1; w[n++] = 4; w[n++] = nbuf;
    w[n++] = REF_TEX; w[n++] = texflag; w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = REF_IB; w[n++] = 1;
    for (uint32_t i = 0; i < nbuf; i++) { memcpy(w + n, &va[i], 8); n += 2; memcpy(w + n, &len[i], 8); n += 2; }
    submit_ch(p, ch, 0x43, w, n);
}
/* every command buffer gets its own guest address: a command held in the ring is read again by the re-run, it must not see a later buffer */
static uint64_t g_nextva = 0xB000;
static void exec_ch(lagfx_protocol_t *p, uint32_t ch, uint32_t texflag, uint32_t len) {
    uint64_t v = g_nextva, l = len; g_nextva += 0x1000; va_write(v, g_cb, len); exec_bufs(p, ch, texflag, 1, &v, &l);
}
static void draw_ch(lagfx_protocol_t *p, uint32_t ch, uint32_t texflag, uint16_t load, const double *clear, int ndraw) {
    cb_reset(); cb_pass(REF_TEX, load, clear); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
    for (int i = 0; i < ndraw; i++) cb_draw(0, 3);
    exec_ch(p, ch, texflag, cb_finish());
}
static void clear_ch(lagfx_protocol_t *p, uint32_t ch, const double *clear) {
    cb_reset(); cb_pass(REF_TEX, 2, clear); exec_ch(p, ch, 2, cb_finish());
}
static void timer_until_idle(lagfx_protocol_t *p, unsigned max_ms) {
    uint64_t t0 = now_ms();
    while (p->a64_held_chan_mask || p->a64_pipe_wait_mask) {
        assert(now_ms() - t0 < max_ms);   /* an infinite hold would stop here */
        lagfx_arm64_poll_completions(p);
        usleep(5000);
    }
}
static lagfx_protocol_t *start(int delay_ms, int fail, lagfx_task_entry_t **t) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_PIPE_ASYNC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    setup_ch2();
    lagfx_task_entry_t *tt = def_task(p, 1);
    if (t) *t = tt;
    build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    arm(delay_ms, fail); g_nextva = 0xB000;
    return p;
}
static void finish(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p); }
static bool ring_empty(uint32_t ch) { return get32(desc_of(ch) + 0x04) == g_wpc[ch]; }

/* (A) FAILURE: a failing build releases the wait of channel 1 AND the order hold on channel 2; both commands complete, nothing stays set */
static void test_failure_releases(void) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(150, 1, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    assert((p->a64_pipe_wait_mask & CH1) && R->exec_deferred_pipe == 1);
    clear_ch(p, 2, (double[4]){0, 0, 1, 1});
    assert(!ring_empty(2) && R->submits == 0);                       /* ch2 waits behind ch1 (order) */
    timer_until_idle(p, 10000);
    assert(!p->a64_pipe_wait_mask && !p->a64_held_chan_mask && ring_empty(1) && ring_empty(2));
    assert(R->pipe_async_fail == 1 && R->submits == 2);
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL) && px(img, 8, 8) == BLUE);   /* A (draw dropped) then B */
    finish(p);
    puts("PASS: failed build releases the wait and the other channel");
}

/* (B) TIMEOUT: the build outlives LAGFX_PIPE_DEFER_MS (it would take 1500 ms): the wait is released at ~200 ms, the command re-runs ONCE and, the build still being inside the driver, FAILS (no synchronous compile, nothing blocks, counted, never a normal draw), the other channel runs after it */
static void test_timeout_releases(void) {
    setenv("LAGFX_PIPE_DEFER_MS", "200", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(1500, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    clear_ch(p, 2, (double[4]){0, 0, 1, 1});
    assert((p->a64_pipe_wait_mask & CH1) && R->submits == 0 && lagfx_a64_exec_pipe_inflight(p) == 1);
    uint64_t t0 = now_ms();
    lagfx_arm64_poll_completions(p); usleep(100000); lagfx_arm64_poll_completions(p);
    assert(R->submits == 0 && R->pipe_wait_timeouts == 0);          /* 100 ms: still inside the bound, nothing forced yet */
    timer_until_idle(p, 1400);                                      /* bound + slack, well before the 1500 ms build */
    assert(now_ms() - t0 < 1400 && lagfx_a64_exec_pipe_inflight(p) == 1);   /* the build is STILL running: the wait ended without it */
    assert(R->pipe_wait_timeouts == 1 && R->submits == 2 && R->pipe_async_ok == 0);
    assert(R->pipe_deadline_failed == 1 && p->diag2.exec.pipe.pipe_build_failed >= 1);   /* the deadline is a counted FAILURE, not a success */
    assert(!p->a64_pipe_force_sync_mask && ring_empty(1) && ring_empty(2));
    assert(lagfx_a64_exec_pipe_inflight(p) == 1);                   /* still no second compile: the worker is the only one in the driver */
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL) && px(img, 8, 8) == BLUE);   /* order kept: A (failed: its draw is NOT drawn) then B (the clear) */
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);               /* the failure is cached: no deferral again, no new compile, the draw is skipped again */
    assert(R->exec_deferred_pipe == 1 && R->submits == 3 && R->pipe_deadline_failed == 1);
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL) && px(img, 8, 8) == 0xff00ff00u);   /* the pass's clear (green) ran, the draw (red) did not: a failed pipeline never draws */
    for (int i = 0; i < 300 && lagfx_a64_exec_pipe_inflight(p); i++) usleep(10000);   /* the late worker result is destroyed by the worker (ASan / lavapipe would show a leak or double free) */
    assert(lagfx_a64_exec_pipe_inflight(p) == 0);
    finish(p);
    unsetenv("LAGFX_PIPE_DEFER_MS");
    puts("PASS: a build that does not finish cannot hold the channel(s) beyond LAGFX_PIPE_DEFER_MS");
}

/* (C) CANCEL 1: the guest resets the ring while its command is deferred (nothing left to wait for): the stale bit is cleared, the other channel is not blocked */
static void test_ring_reset_clears_stale(void) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(700, 0, &t); (void)t;
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    assert((p->a64_pipe_wait_mask & CH1) && (p->a64_held_chan_mask & CH1));
    put32(desc_of(1) + 0x00, get32(desc_of(1) + 0x04));             /* write pointer := read pointer: the command is gone */
    g_wpc[1] = get32(desc_of(1) + 0x04);
    p->current_chan_id = 1; channel_compute_dispatcher_drain(p, 1);
    assert(!(p->a64_pipe_wait_mask & CH1) && !(p->a64_held_chan_mask & CH1) && R->pipe_wait_stale_cleared == 1);
    uint64_t t0 = now_ms();
    clear_ch(p, 2, (double[4]){0, 0, 1, 1});                        /* would wait for the 700 ms build if the bit were stale */
    assert(now_ms() - t0 < 300 && R->submits == 1 && ring_empty(2));
    finish(p);
    puts("PASS: ring reset while deferred clears the stale wait");
}

/* (D) CANCEL 2: the task's objects (pipeline included) are dropped while the build runs: queued/running entry is cancelled, the command re-runs and completes, nothing stays set */
static void test_drop_task_cancels(void) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(400, 0, &t); (void)t;
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    assert((p->a64_pipe_wait_mask & CH1));
    lagfx_a64_exec_drop_task(p, 1);                                 /* forget_owner: waits for the running build (bounded) */
    timer_until_idle(p, 15000);                                     /* the object is re-created from the guest tables, built again, run: each step bounded */
    assert(!p->a64_pipe_wait_mask && !p->a64_held_chan_mask && ring_empty(1) && R->submits >= 1);
    finish(p);
    puts("PASS: dropping the task during a build leaves no wait behind");
}

/* (E) SHUTDOWN: each teardown entry point alone clears the mask (no manual clearing) */
static void test_shutdown_clears(void) {
    setenv("LAGFX_PIPE_JOIN_MS", "5000", 1);
    for (int how = 0; how < 3; how++) {
        lagfx_protocol_t *p = start(300, 1, NULL);
        draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
        clear_ch(p, 2, (double[4]){0, 0, 1, 1});
        assert((p->a64_pipe_wait_mask & CH1) && (p->a64_held_chan_mask & CH1));
        usleep(30000);
        if (how == 0) { lagfx_arm64_cq_shutdown(p, 100); assert(!p->a64_pipe_wait_mask && !p->a64_held_chan_mask); lagfx_a64_exec_free(p); }
        if (how == 1) { lagfx_a64_exec_free(p); assert(!p->a64_pipe_wait_mask); }                     /* exec free alone (device free path) */
        if (how == 2) { lagfx_protocol_reset(p); assert(!p->a64_pipe_wait_mask && !p->a64_held_chan_mask && !p->a64_pipe_force_sync_mask); }
        assert(lagfx_a64_exec_pipe_inflight(p) == 0);
        unmk(p);
    }
    unsetenv("LAGFX_PIPE_JOIN_MS");
    puts("PASS: cq shutdown / exec free / protocol reset each release the wait");
}

/* (F) multi-channel order: A (ch1, slow build, draws) then B (ch2, clear) then C (ch1 again, no draw): B and C never overtake A; per channel A then C */
static void test_multichannel_order(void) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(300, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    clear_ch(p, 2, (double[4]){1, 1, 0, 1});
    clear_ch(p, 1, (double[4]){0, 0, 1, 1});                        /* behind A on its own channel */
    assert(R->submits == 0 && !ring_empty(1) && !ring_empty(2));
    timer_until_idle(p, 10000);
    assert(R->submits == 3 && ring_empty(1) && ring_empty(2));
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL) && px(img, 8, 8) != RED && px(img, 8, 8) != GREEN);   /* A's triangle / green clear are covered by the later clears: nothing ran ahead of A. Order BETWEEN channels B / C is the retry order (ch1 then ch2), per-channel order is what is guaranteed */
    finish(p);
    puts("PASS: multi-channel order behind a deferred exec");
}

/* (G) write-back rollback: flag 0x04 (image -> guest) of a deferred exec writes NOTHING to the guest's pages until the re-run; the guest content (Load) survives the discarded recording */
static void test_writeback_rollback(void) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(400, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    uint32_t pat[RT_W * RT_H]; for (uint32_t i = 0; i < RT_W * RT_H; i++) pat[i] = 0xff112233u;
    va_write((uint64_t)VPN_TEX << 14, pat, sizeof pat);
    const uint8_t *guest = g_mem + ((uint64_t)(DATA_PFN0 + VPN_TEX) << 14);
    draw_ch(p, 1, 0x7u /* upload + render + write-back */, 1 /* Load */, (double[4]){0, 0, 0, 0}, 1);
    assert((p->a64_pipe_wait_mask & CH1) && R->submits == 0);
    assert(memcmp(guest, pat, sizeof pat) == 0);                    /* deferred: the guest's pages are untouched */
    timer_until_idle(p, 10000);
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL) && px(img, 8, 8) == RED && px(img, 0, 0) == 0xff112233u);
    uint32_t g88, g00; memcpy(&g88, guest + (8 * RT_W + 8) * 4, 4); memcpy(&g00, guest, 4);
    assert(g00 == 0xff112233u);                                     /* Load kept the guest content outside the triangle, written back once */
    assert(g88 != 0xff112233u);                                     /* the drawn pixel reached the guest after the re-run */
    finish(p);
    puts("PASS: write-back / upload rolled back for a deferred exec, applied once by the re-run");
}

/* (H) Render + Info + Compute mix in one exec. Info after Render: not executed in the discarded run (replies written once, by the re-run). Info BEFORE Render: committed, the
 * build is synchronous and nothing defers (the Info reply already left, an exec cannot be re-run). Compute (type 1) segments are only counted. */
static uint32_t put_seg(uint32_t va, uint32_t type, uint32_t tag) {
    uint8_t b[64]; memset(b, 0, sizeof b);
    uint32_t inner[4] = { tag, 16, 0, 0 }, total = 8u + 16u, info = type;
    memcpy(b, &total, 4); memcpy(b + 4, &info, 4); memcpy(b + 8, inner, 16);
    va_write(va, b, total);
    return total;
}
static void test_render_info_compute_mix(void) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(300, 0, &t); (void)t;
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    cb_reset(); cb_pass(REF_TEX, 2, (double[4]){0, 1, 0, 1}); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    uint32_t rl = cb_finish();
    uint32_t il = put_seg(0x9000, 4, 0x500), cl = put_seg(0xa000, 1, 8);
    uint64_t va[3] = { VA_CMD, 0x9000, 0xa000 }, ln[3] = { rl, il, cl };
    exec_bufs(p, 1, 2, 3, va, ln);
    assert((p->a64_pipe_wait_mask & CH1) && R->exec_deferred_pipe == 1 && R->submits == 0);
    assert(R->seg_info == 0);                                       /* the Info segment of the thrown-away run did not execute */
    uint64_t unsup0 = R->seg_unsupported;
    timer_until_idle(p, 10000);
    assert(R->submits == 1 && R->seg_info == 1 && R->info_unknown == 1);   /* exactly one Info execution (by the re-run) */
    assert(R->seg_unsupported == unsup0 + 1);                       /* the Compute segment is counted again by the re-run (diagnostic counter only: seen twice in total) */
    /* Info first: committed -> no deferral. A new pipeline is needed: drop the cached one by using a second task-wide key (another sample count is not available): reuse REF_PIPE2 */
    finish(p);
    t = NULL;
    p = start(300, 0, &t);
    R = &p->diag2.exec.run;
    cb_reset(); cb_pass(REF_TEX, 2, (double[4]){0, 1, 0, 1}); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    rl = cb_finish();
    il = put_seg(0x9000, 4, 0x500);
    uint64_t va2[2] = { 0x9000, VA_CMD }, ln2[2] = { il, rl };
    exec_bufs(p, 1, 2, 2, va2, ln2);
    assert(R->exec_deferred_pipe == 0 && !p->a64_pipe_wait_mask && R->submits == 1 && R->seg_info == 1);   /* synchronous build, no deferral, Info ran once */
    finish(p);
    puts("PASS: Render + Info + Compute mix: Info runs once, Info-first commits to a synchronous build");
}

/* (I) worker thread / RSS: thousands of builds through the worker with a failing fake builder: thread count bounded, RSS flat, threads gone after free */
static uint64_t status_kb(const char *key) {
    FILE *f = fopen("/proc/self/status", "r"); char line[256]; uint64_t v = 0;
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) if (!strncmp(line, key, strlen(key))) { v = strtoull(line + strlen(key), NULL, 10); break; }
    fclose(f);
    return v;
}
static lagfx_status_t fail_fast_builder(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) { (void)dev; (void)d; *out = VK_NULL_HANDLE; if (var) *var = 0; return LAGFX_ERR_BACKEND; }
static void test_worker_rss(void) {
    lagfx_pipe_async_build_fn saved = lagfx_pipe_async_test_builder;
    lagfx_pipe_async_test_builder = fail_fast_builder;
    uint64_t threads0 = status_kb("Threads:");
    lagfx_pipe_async_t *pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 2);
    assert(pa);
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    int owner = 0; uint64_t rss_warm = 0;
    for (uint32_t round = 0; round < 60; round++) {
        VkPipeline out = VK_NULL_HANDLE; lagfx_pa_info_t info;
        for (uint32_t k = 0; k < 64; k++) { uint32_t key[2] = { round, k }; (void)lagfx_pipe_async_request(pa, &owner, key, sizeof key, &d, &out, &info); }
        assert(lagfx_pipe_async_wait_idle(pa, 10000));
        for (uint32_t k = 0; k < 64; k++) { uint32_t key[2] = { round, k }; assert(lagfx_pipe_async_request(pa, &owner, key, sizeof key, &d, &out, &info) == LAGFX_PA_FAILED); }   /* consumed */
        if (round == 9) rss_warm = status_kb("VmRSS:");
    }
    uint64_t rss_end = status_kb("VmRSS:");
    assert(status_kb("Threads:") <= threads0 + 2);                   /* at most the two workers */
#if defined(__SANITIZE_ADDRESS__)
    (void)rss_end; (void)rss_warm;                                   /* ASan keeps freed blocks in its quarantine: RSS is not a leak signal there (leaks are LeakSanitizer's job) */
#else
    assert(rss_end <= rss_warm + 4096);                              /* 3840 builds: no growth beyond 4 MiB after the warm-up */
#endif
    lagfx_pa_stats_t st; lagfx_pipe_async_stats(pa, &st);
    assert(st.requested == 3840 && st.consumed == 3840 && lagfx_pipe_async_inflight(pa) == 0);
    assert(lagfx_pipe_async_free(pa, 5000));
    for (int i = 0; i < 100 && status_kb("Threads:") != threads0; i++) usleep(10000);   /* /proc lags the join by a moment */
    assert(status_kb("Threads:") == threads0);                       /* joined */
    lagfx_pipe_async_test_builder = saved;
    puts("PASS: worker threads bounded, RSS flat over 3840 builds, joined at free");
}

/* (D) DEADLINE vs the STILL RUNNING builder: the expired command does NOT build synchronously (that would stall the exec lock again); it fails at once, counted, with the failure cached.
 * The worker is still inside the (fake) driver call for the SAME key: nothing waits for it, its late result is never installed (no cache entry / double use), the abandoned entry is
 * reaped by the worker when the call returns (no table slot / VkPipeline kept for ever), and a later identical draw hits the cached failure without a new build. */
static void test_forced_sync_orphan(void) {
    setenv("LAGFX_PIPE_DEFER_MS", "150", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(900, 0, &t);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    assert((p->a64_pipe_wait_mask & CH1) && lagfx_a64_exec_pipe_inflight(p) == 1); usleep(30000);
    uint64_t t0 = now_ms();
    timer_until_idle(p, 800);                                       /* released by the bound, long before the 900 ms builder returns */
    assert(now_ms() - t0 < 800 && R->pipe_wait_timeouts == 1 && R->submits == 1);
    assert(lagfx_a64_exec_pipe_inflight(p) == 1);                   /* the worker is STILL inside its call: the forced build did not wait for it, nor did it share a lock with it */
    assert(atomic_load(&g_calls) == 1 && R->pipe_deadline_failed == 1);   /* the fake builder ran once (the worker's); no synchronous build was started: the command failed at the deadline */
    for (int i = 0; i < 300 && lagfx_a64_exec_pipe_inflight(p); i++) usleep(10000);
    assert(lagfx_a64_exec_pipe_inflight(p) == 0);                   /* the worker finished and (orphaned entry) reaped it */
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    assert(R->exec_deferred_pipe == 1 && R->submits == 2 && R->pipe_async_ok == 0 && atomic_load(&g_calls) == 1);   /* cached failure: no new build, the late worker result was not installed */
    finish(p);                                                      /* exec free: must not find / destroy a leftover entry twice (ASAN / lavapipe would show it) */
    unsetenv("LAGFX_PIPE_DEFER_MS");
    puts("PASS: deadline with the worker still running: the command fails (counted), no synchronous build, orphan reaped, no block");
}

/* pipe_async level: take_finished / abandon (fake builder, no Vulkan objects) */
static _Atomic int g_pa_delay_ms;
static lagfx_status_t pa_fake(VkDevice d, const lagfx_pipeline_desc_t *desc, VkPipeline *out, uint32_t *var) {
    (void)d; (void)desc; usleep((useconds_t)atomic_load(&g_pa_delay_ms) * 1000u); *out = VK_NULL_HANDLE; if (var) *var = 0; return LAGFX_ERR_BACKEND;
}
static void test_pipe_async_take_abandon(void) {
    lagfx_pipe_async_build_fn saved = lagfx_pipe_async_test_builder;
    lagfx_pipe_async_test_builder = pa_fake;
    lagfx_pipe_async_t *pa = lagfx_pipe_async_new(VK_NULL_HANDLE, 1);
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    const int owner = 0; const char key[] = "k1"; VkPipeline pl = VK_NULL_HANDLE; lagfx_pa_info_t info;
    assert(lagfx_pipe_async_take_finished(pa, &owner, key, sizeof key, &pl, &info) == LAGFX_PA_REFUSED);   /* no entry: nothing queued by take */
    assert(lagfx_pipe_async_inflight(pa) == 0);
    /* finished build is taken exactly once */
    atomic_store(&g_pa_delay_ms, 10);
    assert(lagfx_pipe_async_request(pa, &owner, key, sizeof key, &d, &pl, &info) == LAGFX_PA_PENDING);
    assert(lagfx_pipe_async_wait_idle(pa, 3000));
    assert(lagfx_pipe_async_take_finished(pa, &owner, key, sizeof key, &pl, &info) == LAGFX_PA_FAILED);
    assert(lagfx_pipe_async_take_finished(pa, &owner, key, sizeof key, &pl, &info) == LAGFX_PA_REFUSED);
    /* running build: take says PENDING, abandon marks it, a request for the key is REFUSED meanwhile, the worker reaps it */
    atomic_store(&g_pa_delay_ms, 400);
    assert(lagfx_pipe_async_request(pa, &owner, key, sizeof key, &d, &pl, &info) == LAGFX_PA_PENDING);
    usleep(100000);
    assert(lagfx_pipe_async_take_finished(pa, &owner, key, sizeof key, &pl, &info) == LAGFX_PA_PENDING);
    lagfx_pipe_async_abandon(pa, &owner, key, sizeof key);
    assert(lagfx_pipe_async_request(pa, &owner, key, sizeof key, &d, &pl, &info) == LAGFX_PA_REFUSED);   /* never a second concurrent build of the same key */
    uint64_t t0 = now_ms();
    assert(lagfx_pipe_async_forget_owner(pa, &owner, 5000));          /* still waits for the running call (owner resources must outlive it), then nothing is left */
    assert(now_ms() - t0 >= 150);
    lagfx_pa_stats_t st; lagfx_pipe_async_stats(pa, &st);
    assert(st.dropped == 1 && st.consumed == 1 && lagfx_pipe_async_inflight(pa) == 0);
    assert(lagfx_pipe_async_take_finished(pa, &owner, key, sizeof key, &pl, &info) == LAGFX_PA_REFUSED);
    /* queued build: abandon cancels it */
    atomic_store(&g_pa_delay_ms, 300);
    const char k2[] = "k2", k3[] = "k3";
    assert(lagfx_pipe_async_request(pa, &owner, k2, sizeof k2, &d, &pl, &info) == LAGFX_PA_PENDING);   /* occupies the single worker */
    assert(lagfx_pipe_async_request(pa, &owner, k3, sizeof k3, &d, &pl, &info) == LAGFX_PA_PENDING);   /* queued behind it */
    usleep(50000);
    lagfx_pipe_async_abandon(pa, &owner, k3, sizeof k3);
    assert(lagfx_pipe_async_take_finished(pa, &owner, k3, sizeof k3, &pl, &info) == LAGFX_PA_REFUSED);
    assert(lagfx_pipe_async_wait_idle(pa, 3000));
    assert(lagfx_pipe_async_free(pa, 5000));
    lagfx_pipe_async_test_builder = saved;
    puts("PASS: pipe_async take_finished / abandon (running, queued, finished)");
}

/* LAGFX_TEST_ONLY=<substring of a test name>: run only the matching tests (repeat loops under ASAN/TSAN: scripts/sanitizer-shutdown-loop.sh) */
#define RUN_TEST(fn) do { const char *only_ = getenv("LAGFX_TEST_ONLY"); if (!only_ || !*only_ || strstr(#fn, only_)) fn(); } while (0)

#ifndef LAGFX_BOUND_AS_HARNESS   /* arm64-pipe-chan-hold-unit.c includes this file for its harness and has its own main */
int main(void) {
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    lagfx_pipe_async_test_builder = slow_builder;
    RUN_TEST(test_failure_releases);
    RUN_TEST(test_timeout_releases);
    RUN_TEST(test_ring_reset_clears_stale);
    RUN_TEST(test_drop_task_cancels);
    RUN_TEST(test_shutdown_clears);
    RUN_TEST(test_multichannel_order);
    RUN_TEST(test_writeback_rollback);
    RUN_TEST(test_render_info_compute_mix);
    RUN_TEST(test_worker_rss);
    RUN_TEST(test_forced_sync_orphan);
    RUN_TEST(test_pipe_async_take_abandon);
    lagfx_pipe_async_test_builder = NULL;
    if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
    if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
    lagfx_device_free(g_dev);
    free(g_mem);
    return 0;
}
#endif /* LAGFX_BOUND_AS_HARNESS */
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
