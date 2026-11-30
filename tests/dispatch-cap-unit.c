/*
 * libapplegfx-vulkan — LAGFX_DISPATCH_MAX_ITERS (diagnostic knob of the block-dispatch termination guard) on the real UberShader fragment fixture
 * tests/dispatch-cap-unit.c
 *
 * SPDX-License-Identifier: MIT
 *
 * The 14 dispatch loops of A2Xghfc each test `iter + 1 < 65536`. With LAGFX_DISPATCH_MAX_ITERS=N every one of them tests N instead, nothing else in the module changes (same size,
 * same instruction count), and the module still passes spirv-val. Out-of-range / non-numeric values keep 65536. Host only; spirv-val missing = that check is reported skipped.
 */
#include "air/bitcode_reader.h"
#include "air2spv/translate.h"
#include "libapplegfx-vulkan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static uint8_t *slurp(const char *name, size_t *n) {
    const char *dirs[] = { SRCDIR "/fixtures/", "tests/fixtures/", "fixtures/", NULL };
    for (int i = 0; dirs[i]; i++) {
        char path[600]; snprintf(path, sizeof path, "%s%s", dirs[i], name);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)sz);
        if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
        fclose(f); *n = (size_t)sz; return b;
    }
    return NULL;
}
static uint32_t *translate(size_t *words) {
    size_t n = 0; uint8_t *bc = slurp("uber_a2xghfc_231501.air.bc", &n);
    if (!bc) return NULL;
    lagfx_air_module_t *m = NULL; uint8_t *out = NULL; size_t on = 0;
    if (lagfx_air_module_open(bc, n, &m) != LAGFX_OK || lagfx_air2spv_translate_module(m, &out, &on) != LAGFX_OK) return NULL;
    uint32_t *w = malloc(on); memcpy(w, out, on); *words = on / 4; free(bc);
    return w;
}
/* number of OpULessThan (opcode 176) whose second operand is an OpConstant (opcode 43) %uint of value `val`; also the count of such OpConstant ids */
static unsigned guards_with(const uint32_t *w, size_t n, uint32_t val, unsigned *nconst) {
    uint32_t ids[8]; unsigned ni = 0; *nconst = 0;
    for (size_t i = 5; i < n; ) {
        uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        if (!wc) break;
        if (op == 43 && wc == 4 && w[i + 3] == val && ni < 8) ids[ni++] = w[i + 2];   /* OpConstant %type %id value (32-bit) */
        i += wc;
    }
    *nconst = ni;
    unsigned hits = 0;
    for (size_t i = 5; i < n; ) {
        uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        if (!wc) break;
        if (op == 176 && wc == 5) for (unsigned k = 0; k < ni; k++) if (w[i + 4] == ids[k]) hits++;
        i += wc;
    }
    return hits;
}
static int spirv_val(const uint32_t *w, size_t n) {
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) return 77;
    char path[] = "/tmp/lagfx-dcap-XXXXXX"; int fd = mkstemp(path);
    if (fd < 0) return 1;
    if (write(fd, w, n * 4) != (ssize_t)(n * 4)) { close(fd); unlink(path); return 1; }
    close(fd);
    char cmd[300]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.2 %s >/dev/null 2>&1", path);
    int rc = system(cmd); unlink(path);
    return rc == 0 ? 0 : 1;
}

int main(void) {
    unsetenv("LAGFX_DISPATCH_MAX_ITERS");
    size_t nd = 0, nc = 0, nb = 0; unsigned k;
    uint32_t *def = translate(&nd);
    CHECK(def, "fixture did not translate");
    unsigned g_def = guards_with(def, nd, 65536u, &k);
    CHECK(g_def >= 14u && k == 1u, "default: %u guard compares against one 65536 constant (want >= 14, 1 constant; got %u constants)", g_def, k);
    setenv("LAGFX_DISPATCH_MAX_ITERS", "512", 1);
    uint32_t *cap = translate(&nc);
    CHECK(cap, "capped fixture did not translate");
    unsigned g_cap = guards_with(cap, nc, 512u, &k);
    CHECK(g_cap == g_def && k == 1u, "cap 512: %u guard compares against 512 (want %u), %u constants", g_cap, g_def, k);
    unsigned left = guards_with(cap, nc, 65536u, &k);
    CHECK(left == 0u, "cap 512: %u compares still use 65536", left);
    CHECK(nc == nd, "module size changed (%zu -> %zu words)", nd, nc);
    int v = spirv_val(cap, nc);
    CHECK(v != 1, "capped module fails spirv-val");
    for (const char *bad[] = { "0", "65537", "abc", "12x", "" , NULL }, **b = bad; *b; b++) {
        setenv("LAGFX_DISPATCH_MAX_ITERS", *b, 1);
        uint32_t *w = translate(&nb);
        CHECK(w && guards_with(w, nb, 65536u, &k) == g_def, "value '%s' must keep the default", *b);
        free(w);
    }
    unsetenv("LAGFX_DISPATCH_MAX_ITERS");
    printf("dispatch cap OK: %u guard compares, default 65536 -> 512, module size unchanged (%zu words), spirv-val %s\n", g_def, nd, v == 77 ? "SKIPPED (not installed)" : "ok");
    free(def); free(cap);
    return 0;
}
