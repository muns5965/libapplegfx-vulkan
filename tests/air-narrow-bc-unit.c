/*
 * libapplegfx-vulkan — Int64 narrowing of ONE AIR module given by LAGFX_TEST_NARROW_BC (optional real capture, e.g. an Uber fs.bc from a pipefail bundle). Without the variable the test passes
 * (nothing to do). Prints the refusal reason; with LAGFX_TEST_NARROW_EXPECT=ok it fails when the module is refused.
 * SPDX-License-Identifier: MIT
 */
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    const char *p = getenv("LAGFX_TEST_NARROW_BC");
    if (!p || !p[0]) { printf("no LAGFX_TEST_NARROW_BC: nothing to do\n"); return 0; }
    FILE *f = fopen(p, "rb");
    if (!f) { printf("FAIL cannot open %s\n", p); return 1; }
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)l);
    if (!b || fread(b, 1, (size_t)l, f) != (size_t)l) { printf("FAIL read\n"); return 1; }
    fclose(f);
    lagfx_air_module_t *m = NULL;
    if (lagfx_air_module_open(b, (size_t)l, &m) != LAGFX_OK) { printf("FAIL not an AIR module\n"); return 1; }
    uint8_t *s0 = NULL, *s1 = NULL; size_t n0 = 0, n1 = 0;
    lagfx_air2spv_set_narrow_int64(0); int r0 = lagfx_air2spv_translate_module(m, &s0, &n0);
    lagfx_air2spv_set_narrow_int64(1); int r1 = lagfx_air2spv_translate_module(m, &s1, &n1);
    lagfx_air2spv_set_narrow_int64(0);
    printf("wide: r=%d %zu B | narrowed: r=%d %zu B reason='%s'\n", r0, n0, r1, n1, lagfx_air2spv_last_narrow_refusal());
    const char *ex = getenv("LAGFX_TEST_NARROW_EXPECT");
    int rc = (ex && !strcmp(ex, "ok") && r1 != 0) ? 1 : 0;
    if (s1 && getenv("LAGFX_TEST_NARROW_OUT")) { FILE *o = fopen(getenv("LAGFX_TEST_NARROW_OUT"), "wb"); if (o) { fwrite(s1, 1, n1, o); fclose(o); } }
    free(s0); free(s1); lagfx_air_module_free(m); free(b);
    if (rc) printf("FAIL: narrowed translation refused\n");
    return rc;
}
