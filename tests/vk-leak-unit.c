/* Create-run-destroy loops of the cursor-afterimage harness: Vulkan objects (counted by tests/vk-count-shim.h through symbol interposition: no validation layer needed) and RSS must not grow per iteration. lavapipe only.
 *
 * Finding this test pins (the "E2 leaks ~10 MB per injected run" report): the harness' end_run() (tests/wb-dirty-unit.c) only called lagfx_a64_res_destroy (mirror images / buffers) and never lagfx_a64_exec_free, so every run left
 * its exec state's pipelines (about 1 per run of cursor-afterimage-unit, ~1700 in remap-guest-write-unit) behind: a TEST-HARNESS leak (lavapipe JIT code is what made them cost memory). The product path is lagfx_protocol_free -> lagfx_a64_exec_free,
 * which is what cx_free() in cursor-afterimage-unit.c now calls. Nothing in src/ leaked: parts C and A below assert it (device + protocol round trips return to the baseline), part B is the negative control.
 *   C: N full round trips lagfx_device_new_v2 -> protocol runs -> lagfx_protocol/exec free -> lagfx_device_free: live objects after each == before (the wb-dirty resolver's 2 shader modules are destroyed with their device by dev_free()).
 *   A: N protocol runs on one device, torn down with cx_free (product teardown): live objects and RSS flat after the first (warm-up) iteration.
 *   B: negative control: the same runs torn down like the old harness (end_run: mirror only): the pipelines MUST grow by >= 1 per iteration (else this detector would not see the old bug).
 * SPDX-License-Identifier: MIT */
#include "vk-count-shim.h"
#define CAI_NO_MAIN
#include "cursor-afterimage-unit.c"

static uint64_t rss_kb(void) { FILE *f = fopen("/proc/self/statm", "r"); unsigned long a = 0, b = 0; if (f) { if (fscanf(f, "%lu %lu", &a, &b) != 2) b = 0; fclose(f); } return (uint64_t)b * (uint64_t)(sysconf(_SC_PAGESIZE) / 1024); }

static void one_run(bool old_teardown, int i) {
    cx_t *c = s8_new(i % 3, WB_FLAG4, 5000u + (uint64_t)i);
    pass_t q = mkpass(0, 1, K_RED, 1); q.q[0][0] = 2, q.q[0][1] = 2, q.q[0][2] = 10, q.q[0][3] = 10;
    exec_passes(c, &q, 1); swap(c);
    if (!old_teardown) { s8_done(c); return; }
    assert(CNT(c->p).wbd_violations == 0); set_list(0); g_unread = 0;
    end_run(c->p); free(c);   /* the pre-fix harness teardown */
}
static bool dev_new(void) {
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { lagfx_device_free(g_dev); g_dev = NULL; return false; }
    unsetenv("LAGFX_WB_DIRTY"); unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");   /* the previous iteration's setup_run() left them set; calibrate() runs with the defaults, like main() of cursor-afterimage-unit.c */
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    static bool calibrated;
    if (!calibrated) calibrate(0), calibrated = true;   /* once: the y flip is a property of the driver, not of the device instance */
    g_fmt = 0;
    return true;
}
/* the wb-dirty resolver caches its two shader modules in process statics (g_vs / g_fs) for ONE device: a second device in the process must not reuse handles of a destroyed device (on lavapipe + LAGFX_VK_VALIDATION=1 the draw
 * of device #2 was silently skipped, no_pipeline=1: the other half of the "leak" report, a harness defect). Destroyed with their device here, which also removes the 2-module allowance. */
static void dev_free(void) {
    if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL), g_vs = VK_NULL_HANDLE;
    if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL), g_fs = VK_NULL_HANDLE;
    lagfx_device_free(g_dev); g_dev = NULL;
}
static void assert_flat(const char *what, const int64_t *base, bool allow_sm) {
    int64_t now[VKC_N]; vkc_snapshot(now);
    for (int i = 0; i < VKC_N; i++) {
        int64_t d = now[i] - base[i];
        if (i == VKC_ShaderModule && allow_sm) { assert(d >= 0 && d <= 2); continue; }
        if (d) printf("FAIL %s: %+lld live %s object(s) vs the baseline\n", what, (long long)d, vkc_name[i]);
        assert(d == 0);
    }
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    const int N = 4;
    int64_t base[VKC_N]; vkc_snapshot(base);

    /* C: whole device round trips */
    for (int it = 0; it < N; it++) {
        if (!dev_new()) { puts("SKIP: no Vulkan device"); free(g_mem); return 77; }
        for (int r = 0; r < 3; r++) one_run(false, r);
        dev_free();
        assert_flat("C device round trip", base, false);
    }
    printf("PASS C: %d x (device new, 3 protocol runs, device free): live Vulkan objects back to the baseline after every round trip, RSS %llu MiB\n", N, (unsigned long long)(rss_kb() >> 10));

    /* A: protocol runs on one device, product teardown */
    assert(dev_new());
    int64_t dbase[VKC_N]; vkc_snapshot(dbase);
    one_run(false, 0);   /* warm-up: lavapipe / harness statics */
    int64_t warm[VKC_N]; vkc_snapshot(warm);
    const uint64_t rss0 = rss_kb();
    const int M = 12;
    for (int i = 1; i <= M; i++) one_run(false, i);
    const uint64_t rss1 = rss_kb();
    assert_flat("A repeated protocol runs", warm, false);
    printf("PASS A: %d protocol runs with the product teardown: live objects flat (0 growth of every kind), RSS %llu -> %llu MiB\n", M, (unsigned long long)(rss0 >> 10), (unsigned long long)(rss1 >> 10));
    assert(rss1 < rss0 + 64u * 1024u);   /* generous: the allocator may keep arenas; the leak this guards against was ~0.3 MB per run on lavapipe pipelines alone */
    assert_flat("A vs device baseline", dbase, true);   /* the resolver's modules (created by the first run of this device) are the only allowance */

    /* B: negative control */
    int64_t pre[VKC_N]; vkc_snapshot(pre);
    const int K = 4;
    for (int i = 0; i < K; i++) one_run(true, 100 + i);
    int64_t post[VKC_N]; vkc_snapshot(post);
    const int64_t leaked = post[VKC_Pipeline] - pre[VKC_Pipeline];
    printf("PASS B (negative control): %d runs with the pre-fix harness teardown leaked %lld pipelines (the detector sees the old bug)\n", K, (long long)leaked);
    assert(leaked >= K);
    dev_free(); free(g_mem);
    puts("PASS: vk-leak-unit (lavapipe)");
    return 0;
}
