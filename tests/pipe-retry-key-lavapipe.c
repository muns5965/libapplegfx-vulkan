/* Regression test: the opt-in -13 retry ladder (LAGFX_PIPE_RETRY=1) caches its first successful rung per pipeline key (pr_key). The key must separate every desc field that
 * changes the VkPipeline, otherwise a pipeline whose ORIGINAL modules build is sent to a cached (possibly APPROXIMATE) rung that another pipeline needed, and an exhausted key
 * hides a pipeline that would build.
 *
 * Scope: HOST (Mesa lavapipe), injected -13 (lagfx_pipeline_test_fail_original + lagfx_pipe_retry_test_rung_vr). Not an Adreno result.
 * PSO provenance: the blend pairs are taken from the real S26 descriptors (run 20261208-080244-526, /tmp/ex2/dump/pso_2_*.bin): colour attachment 0 = MTLPixelFormat 80 (BGRA8Unorm)
 * with {blendingEnabled 1, dstRGB 5, dstAlpha 5} (pso 125/129/130/134/136/30/32/47) versus {pixelFormat 80 only} = blend off, mask 0xf (pso 142, 27). Sample counts other than 1,
 * the alpha-to-coverage bit and the vertex stride pair are NOT PSO-verified: no real descriptor carries a root tag for them (all 64 dumped descriptors have root tags {0,1,2,3,8}).
 * The shader pair is the unit-test pair of tests/arm64-exec-run-shaders.h (fs rewritten to SPIR-V 1.4 with a dead OpUndef so rung S2/S4 apply), not a real guest pair.
 * Expected values are fixed by the spec of the cache (same key -> cached rung, different pipeline state -> original build), computed independently of pr_key.
 * SPDX-License-Identifier: MIT */
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include <vulkan/vulkan.h>
#include "arm64-exec-run-shaders.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;
#define CHECK(c, ...) do { if (!(c)) { g_bad++; printf("FAIL: " __VA_ARGS__); printf("  [%s:%d]\n", __FILE__, __LINE__); } } while (0)

static uint8_t g_mem[4096];
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > sizeof g_mem) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > sizeof g_mem) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }

static int g_ncalls;
static int32_t g_inj[8];
static int32_t hook(const char *id, unsigned idx) { (void)id; g_ncalls++; return g_inj[idx]; }

static uint32_t g_fs14[sizeof k_fs_spv / 4 + 3];
static size_t g_fs14_n;
static void mk_fs14(void) {   /* fs as SPIR-V 1.4 with one dead OpUndef before the first OpFunction: S2 removes it, S4 downgrades to 1.3 */
    size_t n = sizeof k_fs_spv / 4, i = 5, o = 0;
    for (; i < n; ) { if ((k_fs_spv[i] & 0xffffu) == 54u) break; i += k_fs_spv[i] >> 16; }
    memcpy(g_fs14, k_fs_spv, i * 4); o = i;
    g_fs14[o++] = 0x00030001u; g_fs14[o++] = 7u; g_fs14[o++] = k_fs_spv[3];
    memcpy(g_fs14 + o, k_fs_spv + i, (n - i) * 4); o += n - i;
    g_fs14[1] = 0x00010400u; g_fs14[3] = k_fs_spv[3] + 1u;
    g_fs14_n = o;
}
static VkShaderModule g_vm, g_fm;   /* the ORIGINAL modules (the ladder makes its own rewritten ones) */
static lagfx_pipeline_desc_t mkdesc(struct lagfx_vk_state *vk) {   /* BGRA8Unorm attachment 0 (MTLPixelFormat 80 of the real dumps) */
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    d.vertex_shader = g_vm, d.fragment_shader = g_fm;
    d.layout = vk->empty_layout, d.color_format = VK_FORMAT_B8G8R8A8_UNORM, d.caps_enabled = vk->caps_enabled;
    d.vertex_spv = k_vs_spv, d.vertex_spv_bytes = sizeof k_vs_spv, d.fragment_spv = g_fs14, d.fragment_spv_bytes = g_fs14_n * 4u;
    d.n_vtx_inputs = 1, d.vtx_in_loc[0] = 0, d.vtx_in_comp[0] = 2, d.vtx_stride = 8; d.vertex_entry_point = d.fragment_entry_point = "main";
    d.blend_set = 1, d.blend_enable = 1, d.blend_src_rgb = d.blend_src_a = VK_BLEND_FACTOR_ONE, d.blend_dst_rgb = d.blend_dst_a = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;   /* real pso 125: enabled, dst 5/5 */
    d.color_write_mask = 0xfu; d.masks_valid = 1;
    return d;
}
typedef void (*mut_fn)(lagfx_pipeline_desc_t *);
static void m_blend_off(lagfx_pipeline_desc_t *d) { d->blend_enable = 0; d->blend_src_rgb = d->blend_src_a = VK_BLEND_FACTOR_ONE; d->blend_dst_rgb = d->blend_dst_a = VK_BLEND_FACTOR_ZERO; }   /* real pso 142 (blend off) */
static void m_mask_rgb(lagfx_pipeline_desc_t *d) { d->color_write_mask = 0x7u; }
static void m_samples4(lagfx_pipeline_desc_t *d) { d->raster_samples = 4u; }          /* not PSO-verified */
static void m_a2c(lagfx_pipeline_desc_t *d) { d->alpha_to_coverage = 1u; }             /* not PSO-verified */
static void m_stride(lagfx_pipeline_desc_t *d) { d->vtx_stride = 16u; }                /* not PSO-verified (layout of the unit shader) */
static void m_constblend(lagfx_pipeline_desc_t *d) { d->blend_src_rgb = VK_BLEND_FACTOR_CONSTANT_COLOR; d->blend_const_dyn = 1; }   /* not PSO-verified */

int main(void) {
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.opaque = (void *)0xfeedu; dd.shell.create_task = cb_create_task; dd.shell.destroy_task = cb_destroy_task; dd.shell.map_memory = cb_map; dd.shell.unmap_memory = cb_unmap;
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 1;
    char *err = NULL; lagfx_device_t *dv = lagfx_device_new(&dd, &err);
    if (!dv || !dv->vk || !dv->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    struct lagfx_vk_state *vk = dv->vk; VkDevice dev = vk->device;
    mk_fs14();
    {
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_spv, .pCode = k_vs_spv };
        CHECK(vkCreateShaderModule(dev, &ci, NULL, &g_vm) == VK_SUCCESS, "vertex module");
        ci.codeSize = g_fs14_n * 4u, ci.pCode = g_fs14;
        CHECK(vkCreateShaderModule(dev, &ci, NULL, &g_fm) == VK_SUCCESS, "fragment module (SPIR-V 1.4 + dead OpUndef)");
    }
    setenv("LAGFX_PIPE_FALLBACK_UNUSED_IN", "0", 1); setenv("LAGFX_PIPE_RETRY", "1", 1);
    unsetenv("LAGFX_PIPE_RETRY_APPROX"); unsetenv("LAGFX_PIPE_RETRY_MAX"); unsetenv("LAGFX_PIPE_RETRY_BUDGET_MS");
    lagfx_pipe_retry_test_rung_vr = hook;

    static const struct { const char *name; mut_fn m; int verified; } cases[] = {
        { "blend on -> off (real pso 125 vs 142)", m_blend_off, 1 }, { "write mask 0xf -> 0x7", m_mask_rgb, 0 }, { "rasterSampleCount 1 -> 4", m_samples4, 0 },
        { "alphaToCoverage 0 -> 1", m_a2c, 0 }, { "vertex stride 8 -> 16", m_stride, 0 }, { "blend factor ONE -> CONSTANT_COLOR (+dynamic blend constants)", m_constblend, 0 },
    };
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        VkPipeline pl = VK_NULL_HANDLE; uint32_t var = 99;
        lagfx_pipe_retry_reset();
        /* A: the original fails with -13, rung S2 fails with -13, S4 builds: S4 is cached under A's key */
        memset(g_inj, 0, sizeof g_inj); g_inj[1] = VK_ERROR_UNKNOWN; g_ncalls = 0;
        lagfx_pipeline_desc_t a = mkdesc(vk);
        lagfx_pipeline_test_fail_original = 1;
        lagfx_status_t s = lagfx_pipeline_build_fallback(dev, &a, &pl, &var);
        lagfx_pipeline_test_fail_original = 0;
        CHECK(s == LAGFX_OK && pl && var == 3, "%s: pipeline A did not build through the ladder (s=%d var=%u)", cases[c].name, (int)s, var);
        if (pl) vkDestroyPipeline(dev, pl, NULL);
        pl = VK_NULL_HANDLE;
        /* control: the identical descriptor must take the cached rung (S4 only), proving the cache is live */
        memset(g_inj, 0, sizeof g_inj); g_ncalls = 0; var = 99;
        s = lagfx_pipeline_build_fallback(dev, &a, &pl, &var);
        CHECK(s == LAGFX_OK && pl && var == 3 && g_ncalls == 1 && atomic_load(&lagfx_pipe_retry_stats.cache_hits) == 1, "%s: control (same desc) did not use the cached rung (var=%u calls=%d hits=%llu)", cases[c].name, var, g_ncalls, (unsigned long long)atomic_load(&lagfx_pipe_retry_stats.cache_hits));
        if (pl) vkDestroyPipeline(dev, pl, NULL);
        pl = VK_NULL_HANDLE;
        /* B: one state field differs, the shaders / formats are the same. Its ORIGINAL build succeeds on lavapipe, so it must be built as the original (variant 0) and never through A's rung */
        lagfx_pipeline_desc_t b = mkdesc(vk); cases[c].m(&b);
        memset(g_inj, 0, sizeof g_inj); g_ncalls = 0; var = 99;
        s = lagfx_pipeline_build_fallback(dev, &b, &pl, &var);
        CHECK(s == LAGFX_OK && pl && var == 0 && g_ncalls == 0, "%s%s: state-differing pipeline B was sent to the cached rung of A (var=%u rung calls=%d; expected the original build var=0 calls=0)", cases[c].name, cases[c].verified ? "" : " [not PSO-verified]", var, g_ncalls);
        if (pl) vkDestroyPipeline(dev, pl, NULL);
        /* exhausted key must not hide B either: A' (same key as A) exhausted, B' must still get its original build */
        pl = VK_NULL_HANDLE; lagfx_pipe_retry_reset();
        for (int i = 0; i < 8; i++) g_inj[i] = VK_ERROR_UNKNOWN;
        g_ncalls = 0;
        lagfx_pipeline_test_fail_original = 1;
        s = lagfx_pipeline_build_fallback(dev, &a, &pl, &var);
        lagfx_pipeline_test_fail_original = 0;
        CHECK(s != LAGFX_OK && !pl && atomic_load(&lagfx_pipe_retry_stats.exhausted) == 1, "%s: A did not exhaust the ladder", cases[c].name);
        memset(g_inj, 0, sizeof g_inj); g_ncalls = 0; var = 99;
        s = lagfx_pipeline_build_fallback(dev, &b, &pl, &var);
        CHECK(s == LAGFX_OK && pl && var == 0, "%s%s: B (original builds) was affected by A's exhausted key (s=%d var=%u)", cases[c].name, cases[c].verified ? "" : " [not PSO-verified]", (int)s, var);
        if (pl) vkDestroyPipeline(dev, pl, NULL);
        printf("case %zu done: %s\n", c, cases[c].name);
    }
    lagfx_pipe_retry_test_rung_vr = NULL; lagfx_pipeline_test_fail_original = 0;
    vkDestroyShaderModule(dev, g_vm, NULL); vkDestroyShaderModule(dev, g_fm, NULL);
    lagfx_device_free(dv);
    if (g_bad) { printf("%d FAILED\n", g_bad); return 1; }
    printf("OK: retry-ladder cache key separates blend / mask / samples / A2C / vertex layout / blend constants (%zu cases x 3 checks, host lavapipe)\n", sizeof cases / sizeof cases[0]);
    return 0;
}
