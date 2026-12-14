/* Per-callee reach of unlowered non-void air.* calls (diagnostic LAGFX_LOG_UNLOWERED=1, summary line "g7-xlate-unlowered-sum").
 *  - without the variable nothing is printed (default behaviour unchanged);
 *  - with it, one line per callee: module tag, entry, call name, call sites, and which outputs the callee's result undefs MAY reach in the finished SPIR-V:
 *      air.get_read_sampler (sampler operand of a lowered air.read_texture_2d, which does not read it)     -> reach=[none]
 *      air.sample_texture_1d_array on a non-array texture argument (typed undef stored to the colour output) -> reach=[colour]
 *      air.no_such_intrinsic.f32 steering a select (LAGFX_ALLOW_UNDEF_CONTROL=1 lets the module through)       -> reach=[control]
 * Fixtures are the repo's hand-written AIR (not Apple output). The reach column is a property of the produced SPIR-V (def-use walk), not a Metal result.
 * SPDX-License-Identifier: MIT */
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "air/bitcode_reader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static uint8_t *slurp(const char *name, size_t *n) {
    char p[512]; const char *d[] = { SRCDIR "/fixtures/", "tests/fixtures/" };
    for (int i = 0; i < 2; i++) { snprintf(p, sizeof p, "%s%s", d[i], name); FILE *f = fopen(p, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET); uint8_t *b = malloc((size_t)l);
        if (!b || fread(b, 1, (size_t)l, f) != (size_t)l) { fclose(f); free(b); return NULL; } fclose(f); *n = (size_t)l; return b; }
    return NULL;
}
/* translate `fix` with stderr redirected into `log` (the translator prints with fprintf(stderr)) */
static lagfx_status_t tr(const char *fix, char *log, size_t logn, size_t *spv_len) {
    size_t bn = 0; uint8_t *bc = slurp(fix, &bn); if (!bc) return LAGFX_ERR_INVALID_ARG;
    lagfx_air_module_t *m = NULL; if (lagfx_air_module_open(bc, bn, &m) != LAGFX_OK) { free(bc); return LAGFX_ERR_INVALID_ARG; }
    char tmpl[] = "/tmp/lagfx-unlrch-XXXXXX"; int fd = mkstemp(tmpl); if (fd < 0) return LAGFX_ERR_INTERNAL;
    fflush(stderr); int save = dup(2); dup2(fd, 2);
    uint8_t *spv = NULL; size_t sz = 0; lagfx_status_t s = lagfx_air2spv_translate_module(m, &spv, &sz);
    fflush(stderr); dup2(save, 2); close(save);
    lseek(fd, 0, SEEK_SET); ssize_t r = read(fd, log, logn - 1u); log[r > 0 ? r : 0] = 0; close(fd); unlink(tmpl);
    if (spv_len) *spv_len = sz;
    free(spv); lagfx_air_module_free(m); free(bc); return s;
}
static int has(const char *log, const char *needle) { return strstr(log, needle) != NULL; }
int main(void) {
    char log[65536]; size_t sz_off = 0, sz_on = 0;
    unsetenv("LAGFX_LOG_UNLOWERED"); unsetenv("LAGFX_STRICT_INTRINSICS"); unsetenv("LAGFX_ALLOW_UNDEF_CONTROL");
    /* default: no diagnostic output, the translation succeeds (default policy unchanged) */
    CHECK(tr("arr1d_plain.air.bc", log, sizeof log, &sz_off) == LAGFX_OK, "arr1d_plain must translate by default");
    CHECK(!has(log, "unlowered-sum") && !has(log, "g7-xlate-unlowered"), "no diagnostic line without LAGFX_LOG_UNLOWERED (got: %s)", log);
    /* diagnostic: colour reach */
    setenv("LAGFX_LOG_UNLOWERED", "1", 1);
    CHECK(tr("arr1d_plain.air.bc", log, sizeof log, &sz_on) == LAGFX_OK, "arr1d_plain must still translate with the diagnostic");
    CHECK(has(log, "call=air.sample_texture_1d_array.v4f32 sites=1 reach=[colour]"), "colour reach expected, log:\n%s", log);
    CHECK(has(log, "entry=Arr "), "entry name expected, log:\n%s", log);
    CHECK(has(log, "g7-xlate-unlowered: air.sample_texture_1d_array.v4f32 (non-void: typed undef)"), "per-site line expected");
    /* diagnostic: result of a non-void call that reaches nothing */
    CHECK(tr("metalref-air-repro/readtex_run_macos.air.bc", log, sizeof log, NULL) == LAGFX_OK, "readtex_run_macos must translate");
    CHECK(has(log, "call=air.get_read_sampler sites=1 reach=[none]"), "reach=[none] expected, log:\n%s", log);
    /* diagnostic: control-flow reach (the undef-control guard is relaxed so that the module is produced) */
    setenv("LAGFX_ALLOW_UNDEF_CONTROL", "1", 1);
    CHECK(tr("undefctl_fragment.air.bc", log, sizeof log, NULL) == LAGFX_OK, "undefctl must translate with LAGFX_ALLOW_UNDEF_CONTROL=1");
    CHECK(has(log, "call=air.no_such_intrinsic.f32 sites=1 reach=[control]"), "control reach expected, log:\n%s", log);
    unsetenv("LAGFX_ALLOW_UNDEF_CONTROL");
    /* strict mode still refuses (the diagnostic does not change the policy) */
    setenv("LAGFX_STRICT_INTRINSICS", "1", 1);
    CHECK(tr("arr1d_plain.air.bc", log, sizeof log, NULL) != LAGFX_OK, "strict mode must still refuse with the diagnostic on");
    unsetenv("LAGFX_STRICT_INTRINSICS"); unsetenv("LAGFX_LOG_UNLOWERED");
    /* air.fast_<op> / air.precise_<op> spellings of the extended-float rows (rint log10 exp10 fmod copysign fdim median3 faceforward length_squared) were typed undefs; now lowered (values: air2spv-oracle-lavapipe) */
    { static const char *const mods[] = { "oracle/oracle_14.air.bc", "oracle/oracle_15.air.bc", "oracle/oracle_16.air.bc" };
      lagfx_air2spv_unlowered_reset();
      for (unsigned i = 0; i < 3; i++) CHECK(tr(mods[i], log, sizeof log, NULL) == LAGFX_OK, "%s must translate", mods[i]);
      lagfx_unlowered_call_t r[256]; size_t n = lagfx_air2spv_unlowered_calls(r, 256);
      for (size_t i = 0; i < n && i < 256; i++) CHECK(r[i].is_void, "oracle fast_/precise_ probe left a non-void call unlowered: %s (%llu sites)", r[i].name, (unsigned long long)r[i].sites); }
    printf("PASS air2spv-unlowered-reach-unit\n");
    return 0;
}
