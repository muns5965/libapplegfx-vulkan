/*
 * libapplegfx-vulkan — the large fragment "UberShader" (AIR fs.bc, ~75 KB, 723 blocks) translated offline the way the Y700 sees it.
 * tests/uber-offline-unit.c   usage: uber-offline-unit <fs.bc>   (or env LAGFX_UBER_AIR); exit 77 (meson skip) when no AIR is given.
 * The AIR is Apple-derived and is NOT stored in this repo. Checks, on the real module:
 *   - translated WITHOUT Int64 narrowing it keeps OpCapability Int64 (S26/S8 shape); WITH narrowing (a device without shaderInt64, Y700) no Int64 type/capability is left
 *   - both are valid under spirv-val (vulkan1.1spv1.4), and so is the M17..M22 chain, and the SPIR-V 1.3 chain (M23) under plain vulkan1.1
 *   - the structural counts (blocks, branches, samples) are identical between the two shapes (same function, different lowering)
 * SPDX-License-Identifier: MIT
 */
#include "air/bitcode_reader.h"
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "vulkan/spv_variants.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef int (*fn_t)(const uint32_t *, size_t, uint32_t **, size_t *, char *, size_t);
static size_t count_op(const uint32_t *m, size_t n, uint32_t op) { size_t c = 0; for (size_t w = 5; w < n; w += m[w] >> 16) c += (m[w] & 0xffffu) == op; return c; }
static int has_cap(const uint32_t *m, size_t n, uint32_t cap) { for (size_t w = 5; w < n; w += m[w] >> 16) if ((m[w] & 0xffffu) == 17 && m[w + 1] == cap) return 1; return 0; }
static int has_int64(const uint32_t *m, size_t n) { for (size_t w = 5; w < n; w += m[w] >> 16) if ((m[w] & 0xffffu) == 21 && m[w + 2] == 64) return 1; return 0; }
static int val(const uint32_t *w, size_t n, const char *env) {
    char path[] = "/tmp/uber-XXXXXX";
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
static int chain(uint32_t *w, size_t n, int v13, const char *tag, size_t *out_n) {
    fn_t steps[] = { lagfx_spv_variant_flatten_agg, lagfx_spv_variant_half_roundtrip, lagfx_spv_variant_splat_scalar, lagfx_spv_variant_drop_unused_inputs, lagfx_spv_variant_dce_globals, lagfx_spv_variant_strip_caps };
    const char *env = v13 ? "vulkan1.1" : "vulkan1.1spv1.4";
    uint32_t *cur = malloc(n * 4);
    memcpy(cur, w, n * 4);
    size_t cn = n;
    if (v13) {
        uint32_t *o = NULL; size_t on = 0; char info[200] = "";
        int r = lagfx_spv_variant_downgrade13(cur, cn, &o, &on, info, sizeof info);
        if (r < 0 || (r > 0 && !o)) { printf("FAIL: %s downgrade13 error\n", tag); return 1; }
        if (r > 0) { free(cur); cur = o; cn = on; if (val(cur, cn, env)) { printf("FAIL: %s invalid after downgrade13 (%s)\n", tag, info); return 1; } }
    }
    for (int i = 0; i < 6; i++) {
        uint32_t *o = NULL; size_t m = 0; char info[200] = "";
        int r = steps[i](cur, cn, &o, &m, info, sizeof info);
        if (r < 0) { printf("FAIL: %s step %d error\n", tag, i); return 1; }
        if (r > 0 && o) { free(cur); cur = o; cn = m; if (val(cur, cn, env)) { printf("FAIL: %s invalid after step %d (%s)\n", tag, i, info); return 1; } }
    }
    if (cn > n) { printf("FAIL: %s chain grew the module (%zu -> %zu)\n", tag, n, cn); return 1; }
    printf("  %-22s chain %zu -> %zu words (%s)\n", tag, n, cn, env);
    if (out_n) *out_n = cn;
    free(cur);
    return 0;
}
int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : getenv("LAGFX_UBER_AIR");
    if (!path || !path[0]) { printf("note: no AIR given (LAGFX_UBER_AIR), skipped\n"); return 77; }
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) {
        if (getenv("LAGFX_REQUIRE_SPIRV_VAL")) { printf("FAIL: spirv-val missing and LAGFX_REQUIRE_SPIRV_VAL set\n"); return 1; }
        printf("note: spirv-val not installed, skipped\n"); return 77;
    }
    FILE *f = fopen(path, "rb");
    if (!f) { printf("FAIL: cannot open %s\n", path); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
    uint8_t *bc = malloc(sz);
    if (fread(bc, 1, sz, f) != (size_t)sz) { printf("FAIL: read %s\n", path); return 1; }
    fclose(f);
    lagfx_air_module_t *m = NULL;
    if (lagfx_air_module_open(bc, sz, &m) != LAGFX_OK || !m) { printf("FAIL: not an AIR module\n"); return 1; }
    size_t nbytes[2] = { 0, 0 }, blocks[2] = { 0, 0 }, br[2] = { 0, 0 }, smp[2] = { 0, 0 };
    for (int narrow = 0; narrow < 2; narrow++) {
        uint8_t *blob = NULL; size_t bytes = 0;
        lagfx_air2spv_set_narrow_int64(narrow);
        if (lagfx_air2spv_translate_module_ex(m, NULL, &blob, &bytes) != LAGFX_OK || !blob) { printf("FAIL: translate (narrow=%d) refused: %s\n", narrow, lagfx_air2spv_last_narrow_refusal()); return 1; }
        const uint32_t *w = (const uint32_t *)blob; size_t n = bytes / 4;
        const char *tag = narrow ? "narrowed (Y700)" : "int64 kept (S26/S8)";
        if (val(w, n, "vulkan1.1spv1.4")) { printf("FAIL: %s translation invalid\n", tag); return 1; }
        int i64 = has_cap(w, n, 11) || has_int64(w, n);
        if (narrow && i64) { printf("FAIL: narrowed module still has Int64\n"); return 1; }
        if (!narrow && !has_cap(w, n, 11)) { printf("FAIL: un-narrowed module lost OpCapability Int64\n"); return 1; }
        nbytes[narrow] = bytes;
        blocks[narrow] = count_op(w, n, 248); br[narrow] = count_op(w, n, 249) + count_op(w, n, 250); smp[narrow] = count_op(w, n, 86);
        printf("%-22s %zu bytes, blocks=%zu branches=%zu sampled_images=%zu int64=%d\n", tag, bytes, blocks[narrow], br[narrow], smp[narrow], i64);
        if (chain((uint32_t *)w, n, 0, tag, NULL) || chain((uint32_t *)w, n, 1, tag, NULL)) return 1;
        free(blob);
    }
    if (blocks[0] != blocks[1] || br[0] != br[1] || smp[0] != smp[1]) { printf("FAIL: structure differs between the two lowerings\n"); return 1; }
    if (nbytes[1] * 100 > nbytes[0] * 110) { printf("FAIL: Int64 lowering grew the module %.1f%% (limit 10%%; was +61%% before constant folding + the per-block guard memo)\n", 100.0 * ((double)nbytes[1] / (double)nbytes[0] - 1.0)); return 1; }
    printf("Int64 lowering growth: %.1f%%\n", 100.0 * ((double)nbytes[1] / (double)nbytes[0] - 1.0));
    lagfx_air_module_free(m);
    printf("uber offline: ok\n");
    return 0;
}
