/* air.read_texture_2d operand layouts (docs/air-real-apple-first-run-triage-2026-12.md finding 3).
 *
 * Two layouts exist in real Apple AIR:
 *   iOS style   (tex, <N x iN> coord, i32 lod, i32 flags)                                  -- s3_sample.ios (text AIR of run 49084560897)
 *   macOS style (tex, sampler, <N x iN> coord, <N x i32> offset, i32 lod, i32 flags)        -- s3_sample.macos, default.metallib BlitInRGB/BlitOutRGB_2P_XR10_A8
 *               with the sampler being the result of `call ptr addrspace(2) @air.get_read_sampler()`.
 * Checks (translation + spirv-val + structure, NOT pixels; pixels: air2spv-texture-sample-lavapipe readtex_run_* cases):
 *   1. hand-written fixtures tests/fixtures/metalref-air-repro/readtex_{s3s,blit}_{macos,ios}*.air.bc translate, validate, and every OpImageFetch takes a non-OpUndef coordinate;
 *   2. the REAL Apple default.metallib kernels BlitInRGB_2P_XR10_A8 / BlitOutRGB_2P_XR10_A8 do the same;
 *   3. readtex_badlayout.air.bc (arg 1 is a float vector: neither sampler nor integer coordinate) is REFUSED, never translated with an undef coordinate.
 * Fixtures are HAND-WRITTEN (llvm-as), not Apple output, except default.metallib. Exit 77 when spirv-val is not installed.
 * SPDX-License-Identifier: MIT */
#include "air2spv/translate.h"
#include "air/bitcode_reader.h"
#include "air2spirv/metallib_extract.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int bad;
#define EXPECT(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); bad++; } } while (0)

static uint8_t *slurp(const char *name, size_t *n) {
    char path[512];
    const char *dirs[] = { SRCDIR "/fixtures/", "tests/fixtures/", "../tests/fixtures/" };
    for (size_t d = 0; d < sizeof dirs / sizeof dirs[0]; d++) {
        snprintf(path, sizeof path, "%s%s", dirs[d], name);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)sz);
        if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
        fclose(f); *n = (size_t)sz; return b;
    }
    return NULL;
}

static int spirv_val(const uint8_t *spv, size_t n, char *msg, size_t cap) {
    char path[] = "/tmp/air-readtex-XXXXXX";
    int fd = mkstemp(path); if (fd < 0) return -1;
    if (write(fd, spv, n) != (ssize_t)n) { close(fd); unlink(path); return -1; }
    close(fd);
    char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s 2>&1", path);
    FILE *p = popen(cmd, "r"); if (!p) { unlink(path); return -1; }
    size_t k = 0; int ch; while ((ch = fgetc(p)) != EOF && k + 1 < cap) msg[k++] = (char)ch; msg[k] = 0;
    int rc = pclose(p); unlink(path);
    return rc == 0 ? 0 : 1;
}

/* every OpImageFetch (95: type result image coordinate ...) must take a coordinate that is not defined by OpUndef (1); returns the number of fetches seen (-1: undef coordinate) */
static int fetch_coords_ok(const uint8_t *spv, size_t n) {
    const uint32_t *w = (const uint32_t *)(const void *)spv; size_t nw = n / 4u; uint32_t bound = w[3];
    uint8_t *is_undef = calloc(bound + 1u, 1u); int fetches = 0; if (!is_undef) return -1;
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break; if (op == 1u && wc >= 3u && w[i + 2] <= bound) is_undef[w[i + 2]] = 1; i += wc; }
    for (size_t i = 5; i < nw;) {
        uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break;
        if (op == 95u && wc >= 5u) { fetches++; if (w[i + 4] <= bound && is_undef[w[i + 4]]) { free(is_undef); return -1; } }
        i += wc;
    }
    free(is_undef); return fetches;
}

static void check_module(const char *tag, lagfx_air_module_t *m, int want_fetches) {
    uint8_t *spv = NULL; size_t sn = 0;
    lagfx_status_t st = lagfx_air2spv_translate_module(m, &spv, &sn);
    EXPECT(st == LAGFX_OK && spv, "%s: translate = %d", tag, (int)st);
    if (st != LAGFX_OK || !spv) return;
    char msg[600]; int vr = spirv_val(spv, sn, msg, sizeof msg);
    EXPECT(vr == 0, "%s: spirv-val rejected: %s", tag, msg);
    int nf = fetch_coords_ok(spv, sn);
    EXPECT(nf == want_fetches, "%s: OpImageFetch count/undef-coordinate check = %d (want %d fetches, none with an OpUndef coordinate)", tag, nf, want_fetches);
    if (vr == 0 && nf == want_fetches) printf("  %-44s translate OK, spirv-val valid, %d OpImageFetch, coordinates not undef\n", tag, nf);
    free(spv);
}

int main(void) {
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) { printf("SKIP: spirv-val not found\n"); return 77; }
    static const struct { const char *f; int fetches; } fx[] = {
        { "metalref-air-repro/readtex_s3s_macos.air.bc", 1 }, { "metalref-air-repro/readtex_s3s_ios.air.bc", 1 },
        { "metalref-air-repro/readtex_blit_macos_f16.air.bc", 1 }, { "metalref-air-repro/readtex_blit_ios_f16.air.bc", 1 },
        { "metalref-air-repro/readtex_run_macos.air.bc", 1 }, { "metalref-air-repro/readtex_run_ios.air.bc", 1 },
    };
    for (size_t i = 0; i < sizeof fx / sizeof fx[0]; i++) {
        size_t n = 0; uint8_t *b = slurp(fx[i].f, &n); EXPECT(b, "fixture %s not found", fx[i].f); if (!b) continue;
        lagfx_air_module_t *m = NULL; EXPECT(lagfx_air_module_open(b, n, &m) == LAGFX_OK && m, "%s: open", fx[i].f);
        if (m) { check_module(fx[i].f, m, fx[i].fetches); lagfx_air_module_free(m); }
        free(b);
    }
    {   /* REAL Apple AIR (air64_v28, macOS 26.3 SDK): translation + validity only; no claim about pixels */
        size_t n = 0; uint8_t *d = slurp("default.metallib", &n); EXPECT(d, "default.metallib not found");
        if (d) {
            lagfx_metallib_function_t fn[64]; size_t nf = 0;
            EXPECT(lagfx_metallib_extract_functions(d, n, fn, 64, &nf) == LAGFX_OK, "metallib extract");
            int seen = 0;
            for (size_t k = 0; k < nf && k < 64; k++) {
                if (strcmp(fn[k].name, "BlitInRGB_2P_XR10_A8") && strcmp(fn[k].name, "BlitOutRGB_2P_XR10_A8")) continue;
                seen++;
                lagfx_air_module_t *m = NULL; EXPECT(lagfx_air_module_open(fn[k].bitcode, fn[k].bitcode_len, &m) == LAGFX_OK && m, "%s: open", fn[k].name);
                char tag[160]; snprintf(tag, sizeof tag, "default.metallib:%s", fn[k].name);
                if (m) { check_module(tag, m, !strcmp(fn[k].name, "BlitInRGB_2P_XR10_A8") ? 2 : 1); lagfx_air_module_free(m); }
            }
            EXPECT(seen == 2, "expected both Blit*_2P_XR10_A8 kernels in default.metallib, found %d", seen);
            free(d);
        }
    }
    {   /* unrecognised layout: refused */
        size_t n = 0; uint8_t *b = slurp("metalref-air-repro/readtex_badlayout.air.bc", &n); EXPECT(b, "badlayout fixture not found");
        if (b) {
            lagfx_air_module_t *m = NULL; EXPECT(lagfx_air_module_open(b, n, &m) == LAGFX_OK && m, "badlayout: open");
            if (m) {
                uint8_t *spv = NULL; size_t sn = 0; lagfx_status_t st = lagfx_air2spv_translate_module(m, &spv, &sn);
                EXPECT(st != LAGFX_OK && !spv, "badlayout: translate = %d (must be refused, never an invalid / undef-coordinate module)", (int)st);
                printf("  %-44s refused (status %d)\n", "readtex_badlayout", (int)st);
                free(spv); lagfx_air_module_free(m);
            }
            free(b);
        }
    }
    if (bad) { printf("FAIL air2spv-readtex-layout-unit (%d)\n", bad); return 1; }
    printf("PASS air2spv-readtex-layout-unit\n");
    return 0;
}
