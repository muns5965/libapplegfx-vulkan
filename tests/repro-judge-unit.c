/*
 * pipeline-repro automatic verdict (examples/repro-judge.c): PASS / FAIL with a reason, from the report's machine lines, a readback dump and an expectation file.
 * tests/repro-judge-unit.c
 *
 *  1. PURE (no GPU): synthetic report lines + synthetic dump files: every key passes when it holds and FAILS (with the reason naming the observed value) when it does not;
 *     bad expectation text / missing draw / format that cannot be compared give a reason, never a silent PASS.
 *  2. lavapipe, end to end: a real bundle on disk (constant-red shader pair, written by lagfx_pipeline_bundle_write) -> lagfx_pipeline_repro_run with the DRAW flag and
 *     LAGFX_REPRO_DRAW_DUMP -> the judge. The expected image is the golden PPM written by lagfx_repro_judge_write_ppm from an independent known pattern; negative controls
 *     (wrong colour, one wrong pixel beyond the allowance, wrong size, output_changed=none, reproduced=0) must come out FAIL.
 * What this does and does not prove: the verdict logic and the plumbing report -> judge are tested on lavapipe's output of a SYNTHETIC draw. It says nothing about Adreno.
 * SPDX-License-Identifier: MIT
 */
#include "libapplegfx-vulkan.h"
#include "repro-judge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); fails++; } } while (0)

static void put(const char *path, const void *d, size_t n) { FILE *f = fopen(path, "wb"); if (f) { fwrite(d, 1, n, f); fclose(f); } }
static int judge(const char *rep, const char *ex, const char *dir, char *why, size_t wn) { return lagfx_repro_judge(rep, ex, dir, why, wn); }

static const char *REP =
    "recorded: ...\nREPRO-OBS-BUILD: reproduced=1 recorded=-13 vk=-13 consistent=1\nsomething\n"
    "REPRO-OBS-DRAW: verdict=1 build=0 submit=0 known=0x1 changed=0x1 w=4 h=2 ncol=1 off=8,0,0,0 fmt=44,0,0,0\n";

static void pure_tests(void) {
    char why[1000]; char dir[] = "/tmp/repro-judge-unit-XXXXXX";
    CHECK(mkdtemp(dir), "mkdtemp");
    CHECK(judge(REP, "reproduced=1\nbuild_result=-13\ndraw=completed\noutput_changed=0\nmin_changed_px0=8\nmax_changed_px0=8\n", dir, why, sizeof why) == 1, "all hold: %s", why);
    CHECK(judge(REP, "reproduced=0\n", dir, why, sizeof why) == 0 && strstr(why, "reproduced=1 expected 0"), "reproduced mismatch: %s", why);
    CHECK(judge(REP, "build_result=0\n", dir, why, sizeof why) == 0 && strstr(why, "-13 expected 0"), "build_result mismatch: %s", why);
    CHECK(judge(REP, "draw=device_lost\n", dir, why, sizeof why) == 0 && strstr(why, "completed expected device_lost"), "draw mismatch: %s", why);
    CHECK(judge(REP, "output_changed=none\n", dir, why, sizeof why) == 0 && strstr(why, "mask 0x1"), "output_changed none vs changed: %s", why);
    CHECK(judge(REP, "output_changed=any\n", dir, why, sizeof why) == 1, "output_changed any");
    CHECK(judge(REP, "output_changed=0,1\n", dir, why, sizeof why) == 0, "exact set");
    CHECK(judge(REP, "min_changed_px0=9\n", dir, why, sizeof why) == 0 && strstr(why, "8 changed pixels"), "min bound: %s", why);
    CHECK(judge(REP, "max_changed_px0=7\n", dir, why, sizeof why) == 0, "max bound: %s", why);
    CHECK(judge(REP, "# only a comment\n", dir, why, sizeof why) == -1 && strstr(why, "nothing to judge"), "empty expectation is an ERROR, not PASS: %s", why);
    CHECK(judge(REP, "bogus=1\n", dir, why, sizeof why) == -1 && strstr(why, "unknown expectation key"), "unknown key: %s", why);
    CHECK(judge(REP, "draw=weird\n", dir, why, sizeof why) == -1, "unknown draw value");
    CHECK(judge("no machine lines here\n", "reproduced=1\n", dir, why, sizeof why) == 0 && strstr(why, "no rebuild result"), "missing build line: %s", why);
    CHECK(judge("REPRO-OBS-BUILD: reproduced=1 recorded=0 vk=0 consistent=1\n", "draw=completed\n", dir, why, sizeof why) == 0 && strstr(why, "did not run"), "draw not run: %s", why);
    CHECK(judge("REPRO-OBS-BUILD: reproduced=1 recorded=0 vk=0 consistent=1\nREPRO-OBS-DRAW: verdict=5 build=0 submit=0 known=0x0 changed=0x0 w=0 h=0 ncol=0 off=0,0,0,0 fmt=0,0,0,0\n", "output_changed=any\n", dir, why, sizeof why) == 0 && strstr(why, "fence_timeout"), "no completed draw: %s", why);
    CHECK(judge("REPRO-OBS-BUILD: reproduced=1 recorded=0 vk=0 consistent=1\nREPRO-OBS-DRAW: verdict=1 build=0 submit=0 known=0x0 changed=0x0 w=4 h=2 ncol=1 off=0,0,0,0 fmt=109,0,0,0\n", "output_changed=none\n", dir, why, sizeof why) == 0 && strstr(why, "not checked"), "unchecked format is never judged as 'none changed': %s", why);

    /* images: 4x2 BGRA8 attachment: 8 pixels (B,G,R,A) = (0,0,255,255) red */
    uint8_t px[4 * 2 * 4]; for (int i = 0; i < 8; i++) { px[i * 4] = 0; px[i * 4 + 1] = 0; px[i * 4 + 2] = 255; px[i * 4 + 3] = 255; }
    char p[1200];
    snprintf(p, sizeof p, "%s/colour0.raw", dir); put(p, px, sizeof px);
    snprintf(p, sizeof p, "%s/colour0.txt", dir); put(p, "4 2 44 4\n", 9);
    char ppm[1200], ex[1500]; snprintf(ppm, sizeof ppm, "%s/red.ppm", dir);
    uint8_t rgb[8 * 3]; for (int i = 0; i < 8; i++) rgb[i * 3] = 255, rgb[i * 3 + 1] = 0, rgb[i * 3 + 2] = 0;
    { FILE *f = fopen(ppm, "wb"); fputs("P6\n4 2\n255\n", f); fwrite(rgb, 1, sizeof rgb, f); fclose(f); }
    snprintf(ex, sizeof ex, "image0=%s\n", ppm);
    CHECK(judge(REP, ex, dir, why, sizeof why) == 1, "image equal (BGRA vs RGB PPM, channel order handled): %s", why);
    rgb[3 * 3 + 1] = 2;   /* one pixel off by 2 in green */
    { FILE *f = fopen(ppm, "wb"); fputs("P6\n4 2\n255\n", f); fwrite(rgb, 1, sizeof rgb, f); fclose(f); }
    CHECK(judge(REP, ex, dir, why, sizeof why) == 0 && strstr(why, "1 of 8 pixels differ") && strstr(why, "x=3 y=0"), "one pixel beyond the default tolerance 1: %s", why);
    snprintf(ex, sizeof ex, "image0=%s\nimage0_tol=2\n", ppm);
    CHECK(judge(REP, ex, dir, why, sizeof why) == 1, "tolerance 2 allows it: %s", why);
    snprintf(ex, sizeof ex, "image0=%s\nimage0_max_diff_px=1\n", ppm);
    CHECK(judge(REP, ex, dir, why, sizeof why) == 1, "one differing pixel allowed by max_diff_px: %s", why);
    { FILE *f = fopen(ppm, "wb"); fputs("P6\n2 2\n255\n", f); fwrite(rgb, 1, 12, f); fclose(f); }
    snprintf(ex, sizeof ex, "image0=%s\n", ppm);
    CHECK(judge(REP, ex, dir, why, sizeof why) == 0 && strstr(why, "size 4x2, expected 2x2"), "size mismatch: %s", why);
    CHECK(judge(REP, "image0=/nonexistent/x.ppm\n", dir, why, sizeof why) == -1 && strstr(why, "cannot read expected"), "missing expected image is ERROR: %s", why);
    CHECK(judge(REP, ex, NULL, why, sizeof why) == -1 && strstr(why, "no draw dump"), "no dump dir: %s", why);
    /* raw expectation: the dump itself passes, a changed byte fails */
    char raw[1200]; snprintf(raw, sizeof raw, "%s/colour0.raw", dir); snprintf(ex, sizeof ex, "image0=%s\n", raw);
    CHECK(judge(REP, ex, dir, why, sizeof why) == 1, "raw vs itself: %s", why);
    uint8_t bad[sizeof px]; memcpy(bad, px, sizeof px); bad[5 * 4] = 40;
    snprintf(p, sizeof p, "%s/exp.raw", dir); put(p, bad, sizeof bad);
    snprintf(ex, sizeof ex, "image0=%s\n", p);
    CHECK(judge(REP, ex, dir, why, sizeof why) == 0 && strstr(why, "1 of 8"), "raw differs: %s", why);
    /* golden writer round trip */
    snprintf(p, sizeof p, "%s/golden.ppm", dir);
    CHECK(lagfx_repro_judge_write_ppm(dir, 0, p) == 0, "write ppm");
    snprintf(ex, sizeof ex, "image0=%s\nimage0_tol=0\n", p);
    CHECK(judge(REP, ex, dir, why, sizeof why) == 1, "golden written from the dump matches it exactly: %s", why);
    printf("pure judge tests done (%d failure(s) so far)\n", fails);
}

#ifdef LAGFX_HAVE_VULKAN
#include "protocol/arm64_pipeline.h"
#include "vulkan/descriptor_layout.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include "vulkan/pipeline_bundle.h"
#include "air2spv/spv_reflect.h"
#include "arm64-exec-run-shaders.h"

static int make_bundle(struct lagfx_vk_state *vk, const char *base, char *bundle, size_t bcap, VkFormat fmt) {
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    const uint8_t *vs = (const uint8_t *)k_vs_spv, *fs = (const uint8_t *)k_fs_spv; const size_t vsn = sizeof k_vs_spv, fsn = sizeof k_fs_spv;
    lagfx_spv_vertex_input_t vin[8]; size_t nvi = lagfx_spv_reflect_vertex_inputs(vs, vsn, vin, 8);
    for (size_t i = 0; i < nvi && i < 8; i++) d.vtx_in_loc[i] = (uint8_t)vin[i].location, d.vtx_in_comp[i] = (uint8_t)vin[i].components;
    d.n_vtx_inputs = (uint8_t)nvi;
    d.n_pso_attrs = 1, d.pso_attr_fmt[0] = 29 /* Float2 */, d.pso_attr_off[0] = 0, d.vtx_stride = 16;
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vsn, .pCode = (const uint32_t *)vs };
    if (vkCreateShaderModule(vk->device, &ci, NULL, &vm) != VK_SUCCESS) return 1;
    ci.codeSize = fsn, ci.pCode = (const uint32_t *)fs;
    if (vkCreateShaderModule(vk->device, &ci, NULL, &fm) != VK_SUCCESS) return 1;
    lagfx_pipeline_diag_t dg = { .vk = vk, .origin = "unit: repro-judge" };
    d.vertex_shader = vm, d.fragment_shader = fm, d.layout = vk->empty_layout, d.color_format = fmt, d.caps_enabled = vk->caps_enabled, d.diag = &dg;
    d.vertex_spv = (const uint32_t *)vs, d.vertex_spv_bytes = vsn, d.fragment_spv = (const uint32_t *)fs, d.fragment_spv_bytes = fsn;
    setenv("LAGFX_PIPEFAIL_BUNDLE_DIR", base, 1);
    lagfx_pipeline_bundle_reset();
    int ok = lagfx_pipeline_bundle_write(&d, VK_SUCCESS, "# repro-judge test bundle", bundle, bcap);
    vkDestroyShaderModule(vk->device, vm, NULL), vkDestroyShaderModule(vk->device, fm, NULL);
    return ok ? 0 : 1;
}

/* `repro-judge-unit --make-bundle <existing dir>`: writes the constant-red test bundle there and prints its path (used by tests/repro-judge-cli-test.sh). */
static int make_bundle_main(const char *base) {
    struct lagfx_vk_state *vk = NULL; lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) return 77;
    char bundle[1400] = "";
    int rc = make_bundle(vk, base, bundle, sizeof bundle, VK_FORMAT_B8G8R8A8_UNORM);
    lagfx_vk_shutdown(vk);
    if (rc) return 1;
    printf("%s\n", bundle);
    return 0;
}

static void gpu_tests(void) {
    struct lagfx_vk_state *vk = NULL; lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { printf("no usable Vulkan device: GPU part skipped\n"); return; }
    char base[] = "/tmp/repro-judge-gpu-XXXXXX", dump[] = "/tmp/repro-judge-dump-XXXXXX", bundle[1400] = "";
    CHECK(mkdtemp(base) && mkdtemp(dump), "mkdtemp");
    if (make_bundle(vk, base, bundle, sizeof bundle, VK_FORMAT_B8G8R8A8_UNORM)) { CHECK(0, "bundle"); lagfx_vk_shutdown(vk); return; }
    lagfx_vk_shutdown(vk);
    unsetenv("LAGFX_PIPEFAIL_BUNDLE_DIR");
    setenv("LAGFX_REPRO_DRAW_DUMP", dump, 1);
    lagfx_pipeline_repro_opts_t o = { .struct_size = sizeof o, .flags = LAGFX_PIPELINE_REPRO_DRAW };
    lagfx_pipeline_repro_result_t r; char *rep = NULL;
    CHECK(lagfx_pipeline_repro_run(bundle, &o, &r, &rep) == LAGFX_OK && rep, "repro with draw ran");
    CHECK(rep && strstr(rep, "REPRO-OBS-BUILD:") && strstr(rep, "REPRO-OBS-DRAW:"), "the report carries the machine lines:\n%s", rep ? rep : "(null)");
    if (!rep) return;
    /* independent golden: 64x64 pure red as PPM */
    char ppm[1200], ex[2500], why[1000], bad[1200], sz[1200];
    snprintf(ppm, sizeof ppm, "%s/red64.ppm", dump); snprintf(bad, sizeof bad, "%s/green64.ppm", dump); snprintf(sz, sizeof sz, "%s/red32.ppm", dump);
    for (int v = 0; v < 3; v++) {
        const unsigned n = v == 2 ? 32u : 64u; uint8_t *rgb = malloc((size_t)n * n * 3);
        for (size_t i = 0; i < (size_t)n * n; i++) rgb[i * 3] = v == 1 ? 0 : 255, rgb[i * 3 + 1] = v == 1 ? 255 : 0, rgb[i * 3 + 2] = 0;
        FILE *f = fopen(v == 0 ? ppm : v == 1 ? bad : sz, "wb"); fprintf(f, "P6\n%u %u\n255\n", n, n); fwrite(rgb, 1, (size_t)n * n * 3, f); fclose(f); free(rgb);
    }
    snprintf(ex, sizeof ex, "reproduced=1\nbuild_result=0\ndraw=completed\noutput_changed=0\nmin_changed_px0=4096\nimage0=%s\nimage0_tol=0\n", ppm);
    int j = judge(rep, ex, dump, why, sizeof why);
    CHECK(j == 1, "lavapipe red draw: PASS expected, got %d: %s\n%s", j, why, rep);
    printf("verdict (golden red): %s\n", why);
    snprintf(ex, sizeof ex, "image0=%s\n", bad);
    CHECK(judge(rep, ex, dump, why, sizeof why) == 0 && strstr(why, "4096 of 4096 pixels differ"), "negative: green golden -> FAIL: %s", why);
    snprintf(ex, sizeof ex, "image0=%s\n", sz);
    CHECK(judge(rep, ex, dump, why, sizeof why) == 0 && strstr(why, "expected 32x32"), "negative: wrong size -> FAIL: %s", why);
    CHECK(judge(rep, "output_changed=none\n", dump, why, sizeof why) == 0, "negative: output_changed=none on a covering triangle -> FAIL: %s", why);
    CHECK(judge(rep, "reproduced=0\n", dump, why, sizeof why) == 0, "negative: the recorded SUCCESS reproduced, expecting 0 -> FAIL: %s", why);
    CHECK(judge(rep, "build_result=-13\n", dump, why, sizeof why) == 0, "negative: build_result -13 -> FAIL: %s", why);
    /* one pixel of the real readback corrupted in the dump: a zero-tolerance golden must notice */
    char rawp[1200]; snprintf(rawp, sizeof rawp, "%s/colour0.raw", dump);
    FILE *f = fopen(rawp, "r+b"); fseek(f, (long)(100 * 4 + 2), SEEK_SET); fputc(0, f); fclose(f);
    snprintf(ex, sizeof ex, "image0=%s\nimage0_tol=0\n", ppm);
    CHECK(judge(rep, ex, dump, why, sizeof why) == 0 && strstr(why, "1 of 4096"), "negative: one corrupted pixel -> FAIL: %s", why);
    snprintf(ex, sizeof ex, "image0=%s\nimage0_tol=0\nimage0_max_diff_px=1\n", ppm);
    CHECK(judge(rep, ex, dump, why, sizeof why) == 1, "one corrupted pixel within max_diff_px=1 -> PASS: %s", why);
    lagfx_pipeline_repro_free_report(rep);
    unsetenv("LAGFX_REPRO_DRAW_DUMP");
}
#else
static void gpu_tests(void) { printf("built without Vulkan: GPU part skipped\n"); }
static int make_bundle_main(const char *base) { (void)base; return 77; }
#endif

int main(int argc, char **argv) {
    if (argc >= 3 && !strcmp(argv[1], "--make-bundle")) return make_bundle_main(argv[2]);
    pure_tests();
    gpu_tests();
    if (fails) { fprintf(stderr, "%d check(s) failed\n", fails); return 1; }
    puts("repro-judge unit: all checks passed");
    return 0;
}
