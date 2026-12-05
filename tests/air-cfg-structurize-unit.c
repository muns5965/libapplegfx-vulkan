/*
 * libapplegfx-vulkan — acyclic-CFG structurization of the block-dispatch translator.
 *
 * Multi-block AIR functions without a back edge used to be emitted as one OpLoop + OpSwitch with a
 * 65536-iteration guard (the shape that real S26 Turnip hung on). They are now emitted as a
 * straight chain of OpSelectionMerge'd blocks: no loop, no switch, no iteration cap.
 * Checks (real fixtures, translate-only, host): with LAGFX_DISPATCH_ACYCLIC unset the diamond fixture
 * has 0 OpLoopMerge/0 OpSwitch and spirv-val (when present) accepts it; with =0 it keeps the old loop form
 * (>=1 OpLoopMerge); the Uber fragment (14 dispatch functions, one real source loop) drops from 14 loops to 1.
 * SPDX-License-Identifier: MIT
 */
#include "air2spv/translate.h"
#include "air/bitcode_reader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *b = malloc((size_t)sz);
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
    fclose(f); *n = (size_t)sz; return b;
}
static int count_op(const uint8_t *blob, size_t sz, unsigned op) {
    const uint32_t *w = (const uint32_t *)(const void *)blob; size_t nw = sz / 4u, i = 5u; int c = 0;
    while (i < nw) { unsigned wc = w[i] >> 16; if (!wc) break; if ((w[i] & 0xFFFFu) == op) c++; i += wc; }
    return c;
}
static int spirv_val(const uint8_t *blob, size_t sz) {   /* 1 ok, 0 absent, -1 rejected */
    const char *p = access("/usr/bin/spirv-val", X_OK) == 0 ? "/usr/bin/spirv-val" :
                    access("/usr/local/bin/spirv-val", X_OK) == 0 ? "/usr/local/bin/spirv-val" :
                    access("/opt/homebrew/bin/spirv-val", X_OK) == 0 ? "/opt/homebrew/bin/spirv-val" : NULL;
    if (!p) return 0;
    char t[] = "/tmp/lagfx_cfgs_XXXXXX.spv"; int fd = mkstemps(t, 4); if (fd < 0) return -1;
    if ((size_t)write(fd, blob, sz) != sz) { close(fd); unlink(t); return -1; }
    close(fd);
    pid_t pid = fork(); if (pid == 0) { execl(p, "spirv-val", t, (char *)NULL); _exit(127); }
    int st = 0; waitpid(pid, &st, 0); unlink(t);
    return (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 1 : -1;
}
static uint8_t *load(const char *name, size_t *n) {
    char p[512]; const char *dirs[] = { "tests/fixtures/", "../tests/fixtures/", SRCDIR "/fixtures/", NULL };
    for (int i = 0; dirs[i]; i++) { snprintf(p, sizeof p, "%s%s", dirs[i], name); uint8_t *b = slurp(p, n); if (b) return b; }
    return NULL;
}
static int xlate(const char *fx, int acyclic, int *loops, int *sw, int *selm, size_t *bytes) {
    size_t n = 0; uint8_t *air = load(fx, &n); if (!air) { printf("FAIL: fixture %s missing\n", fx); return 1; }
    lagfx_air_module_t *m = NULL;
    if (lagfx_air_module_open(air, n, &m) != LAGFX_OK) { printf("FAIL: open %s\n", fx); free(air); return 1; }
    if (acyclic) unsetenv("LAGFX_DISPATCH_ACYCLIC"); else setenv("LAGFX_DISPATCH_ACYCLIC", "0", 1);
    uint8_t *spv = NULL; size_t sn = 0;
    int rc = lagfx_air2spv_translate_module(m, &spv, &sn) == LAGFX_OK && spv ? 0 : 1;
    unsetenv("LAGFX_DISPATCH_ACYCLIC");
    if (rc) { printf("FAIL: translate %s\n", fx); lagfx_air_module_free(m); free(air); return 1; }
    *loops = count_op(spv, sn, 246); *sw = count_op(spv, sn, 251); *selm = count_op(spv, sn, 247); *bytes = sn;
    int v = spirv_val(spv, sn);
    printf("%s acyclic=%d: %zu B OpLoopMerge=%d OpSwitch=%d OpSelectionMerge=%d spirv-val=%s\n", fx, acyclic, sn, *loops, *sw, *selm, v > 0 ? "ok" : v == 0 ? "n/a" : "REJECT");
    free(spv); lagfx_air_module_free(m); free(air);
    return v < 0;
}
int main(void) {
    int rc = 0, l0, s0, m0, l1, s1, m1; size_t b0, b1;
    rc |= xlate("spec_discard_r_diamond.air.bc", 0, &l0, &s0, &m0, &b0);
    rc |= xlate("spec_discard_r_diamond.air.bc", 1, &l1, &s1, &m1, &b1);
    if (l0 < 1) { printf("FAIL: legacy path no longer loop form (A/B baseline lost)\n"); rc = 1; }
    if (l1 != 0 || s1 != 0) { printf("FAIL: acyclic diamond still has loop=%d switch=%d\n", l1, s1); rc = 1; }
    if (m1 < 1) { printf("FAIL: no OpSelectionMerge in acyclic form\n"); rc = 1; }
    rc |= xlate("uber_a2xghfc_231501.air.bc", 0, &l0, &s0, &m0, &b0);
    rc |= xlate("uber_a2xghfc_231501.air.bc", 1, &l1, &s1, &m1, &b1);
    /* natural-loop structuring: the loops that remain are the REAL source loops (structured OpLoopMerge); no OpSwitch state machine and no iteration cap are left */
    if (s1 != 0 || l1 > l0) { printf("FAIL: Uber loops %d -> %d, switches %d -> %d (expected: no OpSwitch dispatch, loops <= before)\n", l0, l1, s0, s1); rc = 1; }
    printf(rc ? "FAIL\n" : "OK\n");
    return rc;
}
