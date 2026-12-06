/* lagfx_device_perf_snapshot(): sizing / versioning / valid flags (CPU only part) and, on lavapipe, that the call returns at once while ANOTHER thread is inside a drain
 * that is held (a sleeping fake pipeline compile on the exec lock, the same fixture as arm64-pipe-stall-unit.c). SPDX-License-Identifier: MIT */
#define LAGFX_BOUND_AS_HARNESS 1
#include "arm64-pipe-async-bound-unit.c"

#ifdef LAGFX_HAVE_VULKAN
#include "protocol/arm64_hold.h"

#define MS 1000000ull

static void test_sizing_and_flags(void) {
    lagfx_hold_reset();
    lagfx_hold_note_dur(LAGFX_HOLD_DRAIN, 7 * MS, 0, 1000000000ull);
    lagfx_hold_note_dur(LAGFX_HOLD_X_WAIT, 3 * MS, 0, 1000000000ull);
    lagfx_hold_note_dur(LAGFX_HOLD_X_SUBMIT, 1 * MS, 0, 1000000000ull);
    lagfx_hold_note_dur(LAGFX_HOLD_F_WB, 2 * MS, 4096, 1000000000ull);
    lagfx_hold_note_dur(LAGFX_HOLD_PIPE_BUILD, 5 * MS, 0, 1000000000ull);
    lagfx_hold_note_dur(LAGFX_HOLD_PIPE_FAIL, 5 * MS, 0, 1000000000ull);
    lagfx_perf_snapshot_t s;
    assert(lagfx_device_perf_snapshot(NULL, NULL) == -1);
    memset(&s, 0xAA, sizeof s); s.struct_size = 8;
    assert(lagfx_device_perf_snapshot(NULL, &s) == -1 && ((unsigned char *)&s)[12] == 0xAA);   /* too small: nothing written */
    memset(&s, 0xAA, sizeof s); s.struct_size = sizeof s;
    assert(lagfx_device_perf_snapshot(NULL, &s) == 0);
    assert(s.struct_size == sizeof s && s.version == LAGFX_PERF_SNAPSHOT_VERSION);
    assert((s.valid & LAGFX_PERF_V_HOLD) && (s.valid & LAGFX_PERF_V_SUB));
    assert(!(s.valid & (LAGFX_PERF_V_WB | LAGFX_PERF_V_WB_MODE | LAGFX_PERF_V_WB_PREDICTED | LAGFX_PERF_V_FB)));   /* no device: flagged unknown, not guessed */
    assert(s.wb_count == 0 && s.fb_created == 0);
    assert(s.phase_n[LAGFX_PERF_PH_DRAIN] == 1 && s.phase_ns[LAGFX_PERF_PH_DRAIN] == 7 * MS);
    assert(s.phase_ns[LAGFX_PERF_PH_X_WAIT] == 3 * MS && s.phase_n[LAGFX_PERF_PH_X_SUBMIT] == 1 && s.phase_ns[LAGFX_PERF_PH_X_SUBMIT] == 1 * MS);
    assert(s.phase_n[LAGFX_PERF_PH_F_WB] == 1 && s.phase_bytes[LAGFX_PERF_PH_F_WB] == 4096);
    assert(s.pipe_create_n == 1 && s.pipe_fail_n == 1);
    /* a caller with an older, smaller struct (header + phase_n only) gets exactly that many bytes and nothing is written past them */
    struct { lagfx_perf_snapshot_t s; unsigned char guard[16]; } big;
    memset(&big, 0x5A, sizeof big);
    const uint32_t small = (uint32_t)offsetof(lagfx_perf_snapshot_t, phase_ns);
    big.s.struct_size = small; big.s.version = 0x5A5A5A5Au;
    assert(lagfx_device_perf_snapshot(NULL, &big.s) == 0 && big.s.struct_size == small && big.s.version == LAGFX_PERF_SNAPSHOT_VERSION);
    assert(big.s.phase_n[LAGFX_PERF_PH_DRAIN] == 1 && ((unsigned char *)&big.s)[small] == 0x5A && big.guard[0] == 0x5A);
    /* a caller with a LARGER struct (a newer header): the library's part is filled, the tail is zero */
    struct { lagfx_perf_snapshot_t s; uint64_t tail[4]; } nw;
    memset(&nw, 0xFF, sizeof nw); nw.s.struct_size = sizeof nw;
    assert(lagfx_device_perf_snapshot(NULL, &nw.s) == 0 && nw.s.struct_size == sizeof(lagfx_perf_snapshot_t) && nw.tail[0] == 0 && nw.tail[3] == 0 && nw.s.phase_n[LAGFX_PERF_PH_DRAIN] == 1);
    puts("PASS: snapshot sizing / version / valid flags (older and newer caller structs, no device = write-back and framebuffer fields flagged unknown)");
}

static void test_wb_flags_with_device(void) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(0, 0, &t);
    void *ps = g_dev->protocol_state; g_dev->protocol_state = p;   /* the test's hand-built protocol is not the device's: borrow it for the device-level call */
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    R->mapped_written_back = 3; R->mapped_bytes_down = 3000; R->wbd_down_equiv = 10000; R->wbd_down_actual = 3000; R->wbd_rows_equiv = 100; R->wbd_rows_actual = 40;
    lagfx_perf_snapshot_t s;
    const char *modes[] = { "0", "1", "2" };
    for (int m = 0; m < 3; m++) {
        setenv("LAGFX_WB_DIRTY", modes[m], 1);
        memset(&s, 0, sizeof s); s.struct_size = sizeof s;
        assert(lagfx_device_perf_snapshot(g_dev, &s) == 0);
        assert((s.valid & LAGFX_PERF_V_WB) && (s.valid & LAGFX_PERF_V_WB_MODE) && s.wb_dirty_mode == (uint64_t)m);
        assert(s.wb_count == 3 && s.wb_bytes_actual == 3000 && s.wb_bytes_full_equiv == 10000);
        assert(!!(s.valid & LAGFX_PERF_V_WB_ROWS) == (m != 0));
        assert(!!(s.valid & LAGFX_PERF_V_WB_PREDICTED) == (m == 2));   /* only mode 2 has a prediction, never an "actual" one */
        assert(s.wb_bytes_predicted == (m == 2 ? 3000u : 0u));
        if (m) assert(s.wb_rows_full_equiv == 100 && s.wb_rows_target == 40); else assert(s.wb_rows_target == 0);
    }
    unsetenv("LAGFX_WB_DIRTY");
    g_dev->protocol_state = ps;
    finish(p);
    puts("PASS: write-back fields: mode flag, rows only in mode 1/2, predicted bytes only in mode 2 (flagged)");
}

typedef struct { lagfx_protocol_t *p; volatile uint64_t t0, t1; } dr_t;
static void *drain_thread(void *a) { dr_t *d = a; d->t0 = now_ms(); channel_compute_dispatcher_drain(d->p, 1); d->t1 = now_ms(); return NULL; }

/* the drain sits inside a 600 ms compile that holds the exec lock: snapshots from this thread must not wait for it */
static void test_snapshot_does_not_wait_for_a_held_drain(void) {
    unsetenv("LAGFX_PIPE_CHAN_HOLD");
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(600, 0, &t);
    unsetenv("LAGFX_PIPE_ASYNC");
    void *ps = g_dev->protocol_state; g_dev->protocol_state = p;   /* so the write-back fields are read from the protocol that is draining */
    lagfx_pipe_test_sync_builder = slow_builder;
    g_stage_only = true;
    draw_ch(p, 1, 2, 2, (double[4]){0, 0, 0, 1}, 1);
    g_stage_only = false;
    dr_t a = { p, 0, 0 }; pthread_t ta;
    pthread_create(&ta, NULL, drain_thread, &a);
    usleep(150000);
    assert(a.t0 != 0 && a.t1 == 0);   /* the drain is in progress, blocked in the compile */
    uint64_t worst = 0; int n = 0;
    lagfx_perf_snapshot_t s;
    while (a.t1 == 0 && n < 200) {
        uint64_t b = now_ms();
        memset(&s, 0, sizeof s); s.struct_size = sizeof s;
        assert(lagfx_device_perf_snapshot(g_dev, &s) == 0);
        uint64_t d = now_ms() - b; if (d > worst) worst = d; n++;
        usleep(5000);
    }
    assert(n >= 10);                         /* many snapshots fitted inside the one held drain */
    assert(worst < 50);                      /* none waited for it (a lock wait would be ~450 ms) */
    pthread_join(ta, NULL);
    assert(a.t1 - a.t0 >= 550);              /* and the drain really was held for the whole compile */
    memset(&s, 0, sizeof s); s.struct_size = sizeof s;
    assert(lagfx_device_perf_snapshot(g_dev, &s) == 0 && s.phase_n[LAGFX_PERF_PH_DRAIN] >= 1 && s.phase_ns[LAGFX_PERF_PH_DRAIN] >= 550 * MS);
    lagfx_pipe_test_sync_builder = NULL;
    g_dev->protocol_state = ps;
    finish(p);
    printf("PASS: %d snapshots (worst %llu ms) while a drain was held for %llu ms\n", n, (unsigned long long)worst, (unsigned long long)(a.t1 - a.t0));
}

int main(void) {
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    lagfx_pipe_async_test_builder = slow_builder;
    RUN_TEST(test_sizing_and_flags);
    RUN_TEST(test_wb_flags_with_device);
    RUN_TEST(test_snapshot_does_not_wait_for_a_held_drain);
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
