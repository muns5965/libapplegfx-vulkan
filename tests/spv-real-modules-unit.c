/*
 * libapplegfx-vulkan — the M17..M22 rewrite chain on REAL translator output (tests/data/y700-fail-spv/*.spv, restored from a Y700 log)
 * tests/spv-real-modules-unit.c   usage: spv-real-modules-unit <dir>
 * Every module: chain valid under spirv-val (vulkan1.1spv1.4), never larger than the original, same entry-point count, same Output variable count.
 * SPDX-License-Identifier: MIT
 */
#include "vulkan/spv_variants.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef int (*fn_t)(const uint32_t *, size_t, uint32_t **, size_t *, char *, size_t);
static size_t count_op(const uint32_t *m, size_t n, uint32_t op) { size_t c = 0; for (size_t w = 5; w < n; w += m[w] >> 16) c += (m[w] & 0xffffu) == op; return c; }
static size_t count_out(const uint32_t *m, size_t n) { size_t c = 0; for (size_t w = 5; w < n; w += m[w] >> 16) c += (m[w] & 0xffffu) == 59 && m[w + 3] == 3; return c; }
/* signature of the Output interface: (variable id, pointer type id, Location or BuiltIn decoration) per Output variable, order independent; module ids are never renumbered by the rewrites */
static void out_sig(const uint32_t *m, size_t n, unsigned long long *sum, size_t *cnt) {
    *sum = 0; *cnt = 0;
    for (size_t w = 5; w < n; w += m[w] >> 16) {
        if ((m[w] & 0xffffu) != 59 || m[w + 3] != 3) continue;
        uint32_t id = m[w + 2], ty = m[w + 1], loc = 0xfffffu, bi = 0xfffffu;
        for (size_t d = 5; d < n; d += m[d] >> 16)
            if ((m[d] & 0xffffu) == 71 && (m[d] >> 16) >= 4 && m[d + 1] == id) { if (m[d + 2] == 30) loc = m[d + 3]; else if (m[d + 2] == 11) bi = m[d + 3]; }
        *sum += ((unsigned long long)id * 1000003ull + ty) * 1000033ull + loc * 31ull + bi;
        (*cnt)++;
    }
}
static int sha_ok(const char *path, const char *want) {
    char cmd[700], got[80] = "";
    snprintf(cmd, sizeof cmd, "sha256sum '%s'", path);
    FILE *p = popen(cmd, "r");
    if (!p) return 0;
    if (fscanf(p, "%64s", got) != 1) got[0] = 0;
    pclose(p);
    return strcmp(got, want) == 0;
}
static int val_env(const uint32_t *w, size_t n, const char *env) {
    char path[] = "/tmp/spvreal-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return 1;
    FILE *f = fdopen(fd, "wb");
    fwrite(w, 4, n, f); fclose(f);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "spirv-val --target-env %s %s", env, path);
    int rc = system(cmd);
    unlink(path);
    return rc;
}
static int val(const uint32_t *w, size_t n) { return val_env(w, n, "vulkan1.1spv1.4"); }
int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: %s <dir>\n", argv[0]); return 1; }
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) {
        if (getenv("LAGFX_REQUIRE_SPIRV_VAL")) { printf("FAIL: spirv-val missing and LAGFX_REQUIRE_SPIRV_VAL set\n"); return 1; }
        printf("note: spirv-val not installed, skipped\n"); return 0;
    }
    fn_t steps[] = { lagfx_spv_variant_flatten_agg, lagfx_spv_variant_half_roundtrip, lagfx_spv_variant_splat_scalar, lagfx_spv_variant_drop_unused_inputs, lagfx_spv_variant_dce_globals, lagfx_spv_variant_strip_caps };
    char mp[600];
    snprintf(mp, sizeof mp, "%s/MANIFEST.sha256", argv[1]);
    FILE *mf = fopen(mp, "r");
    if (!mf) { printf("FAIL: cannot open %s\n", mp); return 1; }
    char want[80], name[200];
    int n = 0, n13 = 0;
    while (fscanf(mf, "%64s %199s", want, name) == 2) {
        char p[900];
        snprintf(p, sizeof p, "%s/%s", argv[1], name);
        if (!sha_ok(p, want)) { printf("FAIL: %s does not match its pinned SHA-256\n", name); return 1; }
        FILE *f = fopen(p, "rb");
        if (!f) { printf("FAIL: open %s\n", p); return 1; }
        fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
        uint32_t *w = malloc(sz);
        if (fread(w, 1, sz, f) != (size_t)sz) { printf("FAIL: read %s\n", p); return 1; }
        fclose(f);
        size_t cn = sz / 4, on = cn, oeps = count_op(w, cn, 15), ocnt;
        unsigned long long osig;
        out_sig(w, cn, &osig, &ocnt);
        if (val(w, cn)) { printf("FAIL: original %s invalid\n", name); return 1; }
        uint32_t *cur = malloc(sz);
        memcpy(cur, w, sz);
        for (int i = 0; i < 6; i++) {
            uint32_t *o = NULL;
            size_t m = 0;
            char info[200] = "";
            int r = steps[i](cur, cn, &o, &m, info, sizeof info);
            if (r < 0) { printf("FAIL: %s step %d error\n", name, i); return 1; }
            if (r > 0 && o) {
                free(cur); cur = o; cn = m;
                if (val(cur, cn)) { printf("FAIL: %s invalid after step %d (%s)\n", name, i, info); return 1; }
            }
        }
        unsigned long long nsig;
        size_t ncnt;
        out_sig(cur, cn, &nsig, &ncnt);
        if (cn > on || ncnt != ocnt || nsig != osig || count_op(cur, cn, 15) != oeps) { printf("FAIL: %s shape (words %zu -> %zu, outputs %zu -> %zu, output signature %s)\n", name, on, cn, ocnt, ncnt, nsig == osig ? "same" : "CHANGED"); return 1; }
        /* the SPIR-V 1.3 candidate (M23): downgrade13 first, then the same chain, every step valid under plain vulkan1.1 (SPIR-V 1.3) */
        const char *v13 = "n/a";
        {
            uint32_t *d = NULL;
            size_t dn = 0;
            char di[200] = "";
            int dr = lagfx_spv_variant_downgrade13(w, on, &d, &dn, di, sizeof di);
            if (dr < 0) { printf("FAIL: %s downgrade13 error\n", name); return 1; }
            if (dr > 0 && d) {
                if (d[1] != 0x00010300u || val_env(d, dn, "vulkan1.1")) { printf("FAIL: %s invalid as SPIR-V 1.3 after downgrade13 (%s)\n", name, di); return 1; }
                for (int i = 0; i < 6; i++) {
                    uint32_t *o = NULL;
                    size_t m = 0;
                    char info[200] = "";
                    int r = steps[i](d, dn, &o, &m, info, sizeof info);
                    if (r < 0) { printf("FAIL: %s 1.3 step %d error\n", name, i); return 1; }
                    if (r > 0 && o) { free(d); d = o; dn = m; if (d[1] != 0x00010300u || val_env(d, dn, "vulkan1.1")) { printf("FAIL: %s invalid as SPIR-V 1.3 after step %d (%s)\n", name, i, info); return 1; } }
                }
                unsigned long long dsig; size_t dcnt;
                out_sig(d, dn, &dsig, &dcnt);
                if (dcnt != ocnt || dsig != osig || count_op(d, dn, 15) != oeps) { printf("FAIL: %s 1.3 chain changed the Output interface\n", name); return 1; }
                v13 = "ok"; n13++;
                free(d);
            } else free(d);
        }
        printf("%-34s %5zu -> %5zu words, caps %zu -> %zu, spirv1.3 chain %s\n", name, on, cn, count_op(w, on, 17), count_op(cur, cn, 17), v13);
        free(w); free(cur);
        n++;
    }
    fclose(mf);
    if (n != 7) { printf("FAIL: manifest lists %d modules, expected exactly 7\n", n); return 1; }
    if (n13 < 1) { printf("FAIL: no real module exercised the SPIR-V 1.3 chain\n"); return 1; }
    printf("spv real modules: ok (%d, %d through the SPIR-V 1.3 chain)\n", n, n13);
    return 0;
}
