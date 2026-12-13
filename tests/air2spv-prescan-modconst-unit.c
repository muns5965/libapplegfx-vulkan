/* A struct buffer argument whose GEP first index is a MODULE-level integer constant (fixtures/prescan_modconst_gep.ll: `ext[1].a`, the `i32 1` is shared with the llvm.module.flags metadata, so it
 * is not in the function-local constant block). The body prescan (prescan_const_int) must see it as non-zero and make the argument a struct array ({ E[] } Block). Before the fix the lookup
 * indexed the module constants with value_id - module_val_count (the argument range), found nothing, the argument stayed a plain struct and the translation of the module failed.
 * Expected values come from the fixture (written by hand): the read is ext[1].a, i.e. one OpAccessChain over the arrayed Block with indices (0, 1, 0), where the middle one is the constant 1.
 * Scope: host, SPIR-V text level; no device. spirv-val (vulkan1.3) is run when installed. HAND-WRITTEN AIR, NOT Apple output.
 * SPDX-License-Identifier: MIT */
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "air/bitcode_reader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static uint8_t *slurp(const char *name, size_t *n) {
    char path[512]; const char *dirs[] = { SRCDIR "/fixtures/", "tests/fixtures/", "" };
    for (int d = 0; d < 3; d++) {
        snprintf(path, sizeof path, "%s%s", dirs[d], name);
        FILE *f = fopen(path, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)sz);
        if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
        fclose(f); *n = (size_t)sz; return b;
    }
    return NULL;
}
static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_fail = 1; } } while (0)

int main(void) {
    const char *fx = "prescan_modconst_gep.air.bc";
    size_t an = 0; uint8_t *air = slurp(fx, &an);
    if (!air) { printf("FAIL: fixture %s not found\n", fx); return 1; }
    lagfx_air_module_t *m = NULL; uint8_t *spv = NULL; size_t sn = 0;
    if (lagfx_air_module_open(air, an, &m) != LAGFX_OK || !m) { printf("FAIL: %s open\n", fx); return 1; }
    lagfx_status_t st = lagfx_air2spv_translate_module(m, &spv, &sn);
    CHECK(st == LAGFX_OK && spv, "%s: translate failed (status %d): a module-level non-zero first GEP index must make the struct argument an array", fx, (int)st);
    if (st == LAGFX_OK && spv) {
        const uint32_t *w = (const uint32_t *)(const void *)spv; size_t n = sn / 4;
        int chains3 = 0, mid_is_one = 0;
        for (size_t i = 5; i < n; i += w[i] >> 16) {
            uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu;
            if (!wc) break;
            if (op == 65 && wc == 7u) {   /* OpAccessChain %type %res %base %i0 %i1 %i2 */
                chains3++;
                uint32_t mid = w[i + 5];
                for (size_t j = 5; j < n; j += w[j] >> 16) { if (!(w[j] >> 16)) break; if ((w[j] & 0xffffu) == 43 && w[j + 2] == mid && w[j + 3] == 1u) { mid_is_one = 1; break; } }
            }
        }
        CHECK(chains3 >= 1, "%s: no 3-index OpAccessChain (Block member 0, element, field): the argument was not made a struct array", fx);
        CHECK(mid_is_one, "%s: the element index of ext[1].a is not the constant 1", fx);
        if (system("command -v spirv-val >/dev/null 2>&1") == 0) {
            char path[] = "/tmp/prescan-modconst-XXXXXX"; int fd = mkstemp(path);
            if (fd >= 0) {
                FILE *f = fdopen(fd, "wb"); fwrite(w, 4, n, f); fclose(f);
                char cmd[300]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s >/dev/null 2>&1", path);
                int rc = system(cmd); unlink(path);
                CHECK(rc == 0, "%s: spirv-val rejects the translation", fx);
            }
        } else printf("  spirv-val not installed -- NOT validated\n");
        if (!g_fail) printf("PASS %s: ext[1].a is a 3-index access chain over the arrayed Block\n", fx);
    }
    free(spv); lagfx_air_module_free(m); free(air);
    return g_fail;
}
