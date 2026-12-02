/*
 * libapplegfx-vulkan — the M17..M22 rewrite chain on REAL translator output (tests/data/y700-fail-spv/*.spv, restored from a Y700 log)
 * tests/spv-real-modules-unit.c   usage: spv-real-modules-unit <dir>
 * Every module: chain valid under spirv-val (vulkan1.1spv1.4), never larger than the original, same entry-point count, same Output variable count.
 * SPDX-License-Identifier: MIT
 */
#include "vulkan/spv_variants.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef int (*fn_t)(const uint32_t *, size_t, uint32_t **, size_t *, char *, size_t);
static size_t count_op(const uint32_t *m, size_t n, uint32_t op) { size_t c = 0; for (size_t w = 5; w < n; w += m[w] >> 16) c += (m[w] & 0xffffu) == op; return c; }
static size_t count_out(const uint32_t *m, size_t n) { size_t c = 0; for (size_t w = 5; w < n; w += m[w] >> 16) c += (m[w] & 0xffffu) == 59 && m[w + 3] == 3; return c; }
static int val(const uint32_t *w, size_t n) {
    char path[] = "/tmp/spvreal-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return 1;
    FILE *f = fdopen(fd, "wb");
    fwrite(w, 4, n, f); fclose(f);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.1spv1.4 %s", path);
    int rc = system(cmd);
    unlink(path);
    return rc;
}
int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: %s <dir>\n", argv[0]); return 1; }
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) {
        if (getenv("LAGFX_REQUIRE_SPIRV_VAL")) { printf("FAIL: spirv-val missing and LAGFX_REQUIRE_SPIRV_VAL set\n"); return 1; }
        printf("note: spirv-val not installed, skipped\n"); return 0;
    }
    fn_t steps[] = { lagfx_spv_variant_flatten_agg, lagfx_spv_variant_half_roundtrip, lagfx_spv_variant_splat_scalar, lagfx_spv_variant_drop_unused_inputs, lagfx_spv_variant_dce_globals, lagfx_spv_variant_strip_caps };
    DIR *d = opendir(argv[1]);
    if (!d) { printf("FAIL: cannot open %s\n", argv[1]); return 1; }
    struct dirent *e;
    int n = 0;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".spv")) continue;
        char p[600];
        snprintf(p, sizeof p, "%s/%s", argv[1], e->d_name);
        FILE *f = fopen(p, "rb");
        if (!f) { printf("FAIL: open %s\n", p); return 1; }
        fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
        uint32_t *w = malloc(sz);
        if (fread(w, 1, sz, f) != (size_t)sz) { printf("FAIL: read %s\n", p); return 1; }
        fclose(f);
        size_t cn = sz / 4, on = cn, oouts = count_out(w, cn), oeps = count_op(w, cn, 15);
        if (val(w, cn)) { printf("FAIL: original %s invalid\n", e->d_name); return 1; }
        uint32_t *cur = malloc(sz);
        memcpy(cur, w, sz);
        for (int i = 0; i < 6; i++) {
            uint32_t *o = NULL;
            size_t m = 0;
            char info[200] = "";
            int r = steps[i](cur, cn, &o, &m, info, sizeof info);
            if (r < 0) { printf("FAIL: %s step %d error\n", e->d_name, i); return 1; }
            if (r > 0 && o) { free(cur); cur = o; cn = m; }
        }
        if (val(cur, cn)) { printf("FAIL: %s chain output invalid\n", e->d_name); return 1; }
        if (cn > on || count_out(cur, cn) != oouts || count_op(cur, cn, 15) != oeps) { printf("FAIL: %s shape (words %zu -> %zu, outputs %zu -> %zu)\n", e->d_name, on, cn, oouts, count_out(cur, cn)); return 1; }
        printf("%-34s %5zu -> %5zu words, caps %zu -> %zu\n", e->d_name, on, cn, count_op(w, on, 17), count_op(cur, cn, 17));
        free(w); free(cur);
        n++;
    }
    closedir(d);
    if (n < 7) { printf("FAIL: expected 7 modules, found %d\n", n); return 1; }
    printf("spv real modules: ok (%d)\n", n);
    return 0;
}
