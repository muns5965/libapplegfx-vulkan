/* Opt-in -13 retry ladder of lagfx_pipeline_build_fallback (LAGFX_PIPE_RETRY=1) on lavapipe with an injected -13 (lagfx_pipeline_test_fail_original + lagfx_pipe_retry_test_rung_vr).
 * Cases: default OFF = no change; ladder order + first success cached per key (no re-walk, the failing original is not compiled again); exhausted key not re-walked;
 * DEVICE_LOST stops the ladder (and, through the async worker, the sticky latch is set); other non -13 results stop it; rung / time bounds; approximate rungs gated. */
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include "vulkan/pipeline_async.h"
#include "vulkan/command.h"
#include <vulkan/vulkan.h>
#include "arm64-exec-run-shaders.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdatomic.h>

static uint8_t g_mem[4096];
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > sizeof g_mem) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > sizeof g_mem) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }

static char g_calls[16][16]; static int g_ncalls;   /* rung ids the hook saw, in order */
static int32_t g_inj[8];                             /* per rung index: VkResult to inject (0 = really build) */
static int g_sleep_ms;
static int32_t hook(const char *id, unsigned idx) {
    if (g_ncalls < 16) snprintf(g_calls[g_ncalls], sizeof g_calls[0], "%s", id);
    g_ncalls++;
    if (g_sleep_ms) usleep((useconds_t)g_sleep_ms * 1000u);
    return g_inj[idx];
}
static void reset_case(void) { g_ncalls = 0; memset(g_inj, 0, sizeof g_inj); g_sleep_ms = 0; }
static void inj_all(int32_t v) { for (int i = 0; i < 8; i++) g_inj[i] = v; }

/* fs = k_fs_spv as SPIR-V 1.4 with one dead OpUndef (vec4) inserted before the first OpFunction: S2 (dce) removes it, S4 (1.4 -> 1.3) applies, S1 / S3 change nothing. */
static uint32_t g_fs14[sizeof k_fs_spv / 4 + 3];
static size_t g_fs14_n;
static void mk_fs14(void) {
    size_t n = sizeof k_fs_spv / 4, i = 5, o = 0;
    for (; i < n; ) { if ((k_fs_spv[i] & 0xffffu) == 54u) break; i += k_fs_spv[i] >> 16; }
    assert(i < n);
    memcpy(g_fs14, k_fs_spv, i * 4); o = i;
    g_fs14[o++] = 0x00030001u; g_fs14[o++] = 7u; g_fs14[o++] = k_fs_spv[3];   /* OpUndef %v4float %<bound> */
    memcpy(g_fs14 + o, k_fs_spv + i, (n - i) * 4); o += n - i;
    g_fs14[1] = 0x00010400u; g_fs14[3] = k_fs_spv[3] + 1u;
    g_fs14_n = o;
}

static lagfx_pipeline_desc_t mkdesc(struct lagfx_vk_state *vk, VkFormat fmt) {
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    d.layout = vk->empty_layout, d.color_format = fmt, d.caps_enabled = vk->caps_enabled;
    d.vertex_spv = k_vs_spv, d.vertex_spv_bytes = sizeof k_vs_spv, d.fragment_spv = g_fs14, d.fragment_spv_bytes = g_fs14_n * 4u;
    d.n_vtx_inputs = 1, d.vtx_in_loc[0] = 0, d.vtx_in_comp[0] = 2, d.vtx_stride = 8; d.vertex_entry_point = d.fragment_entry_point = "main";
    return d;
}
#define ST lagfx_pipe_retry_stats
#define N(f) ((unsigned long long)atomic_load(&ST.f))

static lagfx_status_t wrap_build(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {   /* the injected -13 builder of the async path: the original fails with -13, the ladder runs for real */
    lagfx_pipeline_test_fail_original = 1;
    lagfx_status_t s = lagfx_pipeline_build_fallback(dev, d, out, var);
    lagfx_pipeline_test_fail_original = 0;
    return s;
}

int main(void) {
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.opaque = (void *)0xfeedu; dd.shell.create_task = cb_create_task; dd.shell.destroy_task = cb_destroy_task; dd.shell.map_memory = cb_map; dd.shell.unmap_memory = cb_unmap;
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 1;
    char *err = NULL; lagfx_device_t *dv = lagfx_device_new(&dd, &err);
    if (!dv || !dv->vk || !dv->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    struct lagfx_vk_state *vk = dv->vk; VkDevice dev = vk->device;
    mk_fs14();
    lagfx_pipe_retry_test_rung_vr = hook;
    VkPipeline pl = VK_NULL_HANDLE; uint32_t var = 99;
    setenv("LAGFX_PIPE_FALLBACK_UNUSED_IN", "0", 1);   /* the ladder is the subject here: the default-on unread-input variant (4) would build before it */
    unsetenv("LAGFX_PIPE_RETRY"); unsetenv("LAGFX_PIPE_RETRY_APPROX"); unsetenv("LAGFX_PIPE_RETRY_MAX"); unsetenv("LAGFX_PIPE_RETRY_BUDGET_MS");
    lagfx_pipe_retry_reset(); lagfx_pipeline_test_fail_original = 1;

    {   /* (1) default OFF: the injected -13 stays a failure, nothing is tried, no counter moves */
        reset_case(); lagfx_pipeline_desc_t d = mkdesc(vk, VK_FORMAT_B8G8R8A8_UNORM);
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK && !pl && var == 0 && g_ncalls == 0);
        assert(lagfx_pipeline_build_last_result() == VK_ERROR_UNKNOWN);
        assert(N(ladders) == 0 && N(rungs_tried) == 0 && N(rungs_na) == 0 && N(built) == 0);
        setenv("LAGFX_PIPE_RETRY", "0", 1);   /* only "1" enables */
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK && g_ncalls == 0 && N(ladders) == 0);
        printf("PASS: LAGFX_PIPE_RETRY unset / 0: no retry, no counters, last result -13\n");
    }
    setenv("LAGFX_PIPE_RETRY", "1", 1);
    {   /* (2) ladder order: S1 changes nothing (skipped), S2 injected -13, S3 skipped, S4 really builds on lavapipe; then the cache sends the same key straight to S4 */
        reset_case(); g_inj[1] = VK_ERROR_UNKNOWN;
        lagfx_pipeline_desc_t d = mkdesc(vk, VK_FORMAT_B8G8R8A8_UNORM);
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) == LAGFX_OK && pl && var == 3);
        assert(g_ncalls == 2 && !strcmp(g_calls[0], "S2-dce") && !strcmp(g_calls[1], "S4-spv13"));
        assert(N(ladders) == 1 && N(rungs_tried) == 2 && N(rungs_na) == 2 && N(built) == 1 && N(exhausted) == 0);
        vkDestroyPipeline(dev, pl, NULL); pl = VK_NULL_HANDLE;
        reset_case(); g_inj[1] = VK_ERROR_UNKNOWN;   /* S2 would fail again - it must not be tried */
        var = 99; assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) == LAGFX_OK && pl && var == 3);
        assert(g_ncalls == 1 && !strcmp(g_calls[0], "S4-spv13"));        /* the cached rung only: no re-walk, the failing original was not compiled */
        assert(N(ladders) == 1 && N(cache_hits) == 1 && N(rungs_tried) == 3);
        vkDestroyPipeline(dev, pl, NULL); pl = VK_NULL_HANDLE;
        printf("PASS: ladder S1(skip) S2(-13) S3(skip) S4(built); second build of the key goes straight to S4\n");
    }
    {   /* (3) every rung -13: exhausted, the key is not walked again, last result stays -13 */
        reset_case(); inj_all(VK_ERROR_UNKNOWN);
        lagfx_pipeline_desc_t d = mkdesc(vk, VK_FORMAT_R8G8B8A8_UNORM);
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK && !pl && var == 0 && g_ncalls == 2 && lagfx_pipeline_build_last_result() == VK_ERROR_UNKNOWN);
        assert(N(exhausted) == 1);
        const int before = g_ncalls;
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK && g_ncalls == before && N(cache_skips) == 1 && N(ladders) == 2);
        printf("PASS: exhausted ladder is cached as exhausted (no second walk)\n");
    }
    {   /* (4) DEVICE_LOST ends the ladder at once and is what the caller reads; nothing cached */
        reset_case(); g_inj[1] = VK_ERROR_DEVICE_LOST;
        lagfx_pipeline_desc_t d = mkdesc(vk, VK_FORMAT_R8G8B8A8_SRGB);
        const uint64_t lost0 = N(stop_lost), built0 = N(built);
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK && !pl && g_ncalls == 1 && lagfx_pipeline_build_last_result() == VK_ERROR_DEVICE_LOST);
        assert(N(stop_lost) == lost0 + 1 && N(built) == built0);
        { /* not cached: the next build walks again and (device "back") builds */
            reset_case(); g_inj[1] = VK_ERROR_UNKNOWN;
            assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) == LAGFX_OK && var == 3); vkDestroyPipeline(dev, pl, NULL); pl = VK_NULL_HANDLE;
        }
        /* other non -13 result (out of memory) also stops */
        reset_case(); g_inj[1] = VK_ERROR_OUT_OF_HOST_MEMORY; d = mkdesc(vk, VK_FORMAT_A2B10G10R10_UNORM_PACK32);
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK && g_ncalls == 1 && lagfx_pipeline_build_last_result() == VK_ERROR_OUT_OF_HOST_MEMORY && N(stop_other) == 1);
        printf("PASS: DEVICE_LOST / other VkResult stop the ladder and stay the reported result\n");
    }
    {   /* (5) bounds: rung count, then wall time (checked before each rung) */
        reset_case(); inj_all(VK_ERROR_UNKNOWN); setenv("LAGFX_PIPE_RETRY_MAX", "1", 1);
        lagfx_pipeline_desc_t d = mkdesc(vk, VK_FORMAT_A8B8G8R8_UNORM_PACK32);
        const uint64_t b0 = N(stop_bound);
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK && g_ncalls == 1 && N(stop_bound) == b0 + 1);
        unsetenv("LAGFX_PIPE_RETRY_MAX");
        reset_case(); inj_all(VK_ERROR_UNKNOWN); g_sleep_ms = 20; setenv("LAGFX_PIPE_RETRY_BUDGET_MS", "5", 1);
        d = mkdesc(vk, VK_FORMAT_B8G8R8A8_SRGB);
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK && g_ncalls == 1 && N(stop_bound) == b0 + 2);
        unsetenv("LAGFX_PIPE_RETRY_BUDGET_MS");
        printf("PASS: LAGFX_PIPE_RETRY_MAX and LAGFX_PIPE_RETRY_BUDGET_MS bound the ladder\n");
    }
    {   /* (6) approximate rungs only with LAGFX_PIPE_RETRY_APPROX=1 (here none of them changes this module, so they count as not applicable) */
        reset_case(); inj_all(VK_ERROR_UNKNOWN);
        lagfx_pipeline_desc_t d = mkdesc(vk, VK_FORMAT_R16G16B16A16_SFLOAT);
        const uint64_t na0 = N(rungs_na);
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK);
        const uint64_t na_exact = N(rungs_na) - na0;
        setenv("LAGFX_PIPE_RETRY_APPROX", "1", 1);
        d = mkdesc(vk, VK_FORMAT_R16G16B16A16_UNORM);
        const uint64_t na1 = N(rungs_na);
        assert(lagfx_pipeline_build_fallback(dev, &d, &pl, &var) != LAGFX_OK);
        assert(N(rungs_na) - na1 == na_exact + 3);   /* A1 / A2 / A3 considered, nothing to rewrite */
        unsetenv("LAGFX_PIPE_RETRY_APPROX");
        printf("PASS: approximate rungs are gated by LAGFX_PIPE_RETRY_APPROX\n");
    }
    {   /* (7) through the async worker with an injected -13 builder: DEVICE_LOST in the ladder latches the device from the worker (sticky), the build is reported FAILED + device_lost */
        reset_case(); g_inj[1] = VK_ERROR_DEVICE_LOST; lagfx_pipeline_test_fail_original = 0;
        lagfx_pipe_async_test_builder = wrap_build;
        lagfx_pipe_async_t *pa = lagfx_pipe_async_new(dev, 1); lagfx_pipe_async_set_vk(pa, vk);
        lagfx_pipeline_desc_t d = mkdesc(vk, VK_FORMAT_R8_UNORM); int owner; const char key[] = "retry-lost"; lagfx_pa_info_t info; VkPipeline p2 = VK_NULL_HANDLE; lagfx_pa_result_t r;
        assert(!lagfx_vk_device_lost(vk));
        while ((r = lagfx_pipe_async_request(pa, &owner, key, sizeof key, &d, &p2, &info)) == LAGFX_PA_PENDING) usleep(2000);
        assert(r == LAGFX_PA_FAILED && info.device_lost && lagfx_vk_device_lost(vk) && g_ncalls == 1);
        assert(lagfx_pipe_async_free(pa, 2000));
        lagfx_pipe_async_test_builder = NULL;
        printf("PASS: DEVICE_LOST inside the ladder (async worker): FAILED + device_lost, sticky latch set, ladder stopped\n");
    }
    lagfx_pipe_retry_test_rung_vr = NULL; lagfx_pipeline_test_fail_original = 0;
    lagfx_device_free(dv);
    return 0;
}
