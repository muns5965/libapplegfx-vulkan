/*
 * libapplegfx-vulkan — SPIR-V dead-code elimination (unit)
 * tests/air2spv-dce-unit.c
 *
 * SPDX-License-Identifier: MIT
 *
 * k_mod was assembled with spirv-as from a hand-written module (assembly in the comment below). It has: a write-only Function variable (+ its two stores, one of them in an
 * unreachable block), a read Function variable, an unused OpFMul/OpFAdd, an uncalled function, an unused constant, a loop whose continue and merge blocks are unreachable but
 * named by OpLoopMerge, and a plain unreachable block.
 * Checks: exact removal counts, the read variable / the entry point / the interface survive, a second run is a no-op, spirv-val (when installed) accepts the result, the
 * LAGFX_NO_SPV_DCE=1 switch, malformed input is left alone. If LAGFX_DCE_SAMPLE names a SPIR-V file (e.g. the captured UberShader fragment) it is run through the pass too,
 * its size before/after is printed and, with spirv-val, validated.
 */
#include "air2spv/spv_dce.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static const uint32_t k_mod[] = {
    0x07230203, 0x00010600, 0x00070000, 0x00000021, 0x00000000, 0x00020011,
    0x00000001, 0x0006000b, 0x00000001, 0x4c534c47, 0x6474732e, 0x3035342e,
    0x00000000, 0x0003000e, 0x00000000, 0x00000001, 0x0007000f, 0x00000004,
    0x00000002, 0x6e69616d, 0x00000000, 0x00000003, 0x00000004, 0x00030010,
    0x00000002, 0x00000007, 0x00040005, 0x00000002, 0x6e69616d, 0x00000000,
    0x00050005, 0x00000005, 0x74697277, 0x6e6f5f65, 0x0000796c, 0x00050005,
    0x00000006, 0x64616572, 0x6361625f, 0x0000006b, 0x00050005, 0x00000007,
    0x61636e75, 0x64656c6c, 0x00000000, 0x00040047, 0x00000003, 0x0000001e,
    0x00000000, 0x00040047, 0x00000004, 0x0000001e, 0x00000000, 0x00020013,
    0x00000008, 0x00030021, 0x00000009, 0x00000008, 0x00030016, 0x0000000a,
    0x00000020, 0x00020014, 0x0000000b, 0x00040017, 0x0000000c, 0x0000000a,
    0x00000004, 0x00040020, 0x0000000d, 0x00000001, 0x0000000c, 0x00040020,
    0x0000000e, 0x00000003, 0x0000000c, 0x00040020, 0x0000000f, 0x00000007,
    0x0000000c, 0x0004003b, 0x0000000d, 0x00000003, 0x00000001, 0x0004003b,
    0x0000000e, 0x00000004, 0x00000003, 0x0004002b, 0x0000000a, 0x00000010,
    0x00000000, 0x0004002b, 0x0000000a, 0x00000011, 0x3f800000, 0x0004002b,
    0x0000000a, 0x00000012, 0x40e00000, 0x0004002b, 0x0000000a, 0x00000013,
    0x41100000, 0x00030029, 0x0000000b, 0x00000014, 0x00050036, 0x00000008,
    0x00000007, 0x00000000, 0x00000009, 0x000200f8, 0x00000015, 0x000100fd,
    0x00010038, 0x00050036, 0x00000008, 0x00000002, 0x00000000, 0x00000009,
    0x000200f8, 0x00000016, 0x0004003b, 0x0000000f, 0x00000005, 0x00000007,
    0x0004003b, 0x0000000f, 0x00000006, 0x00000007, 0x0004003d, 0x0000000c,
    0x00000017, 0x00000003, 0x00050085, 0x0000000c, 0x00000018, 0x00000017,
    0x00000017, 0x00050081, 0x0000000c, 0x00000019, 0x00000017, 0x00000017,
    0x0003003e, 0x00000005, 0x00000018, 0x0003003e, 0x00000006, 0x00000017,
    0x000200f9, 0x0000001a, 0x000200f8, 0x0000001a, 0x000400f6, 0x0000001b,
    0x0000001c, 0x00000000, 0x000200f9, 0x0000001d, 0x000200f8, 0x0000001d,
    0x0004003d, 0x0000000c, 0x0000001e, 0x00000006, 0x0003003e, 0x00000004,
    0x0000001e, 0x000100fd, 0x000200f8, 0x0000001c, 0x000200f9, 0x0000001a,
    0x000200f8, 0x0000001b, 0x000100fd, 0x000200f8, 0x0000001f, 0x0003003e,
    0x00000005, 0x00000017, 0x000200f9, 0x00000020, 0x000200f8, 0x00000020,
    0x000100fd, 0x00010038,
};

static int have_val(void) { return system("spirv-val --version >/dev/null 2>&1") == 0; }

static int validate(const uint8_t *b, size_t n, const char *tag) {
    if (!have_val()) return 0;
    char path[] = "/tmp/lagfx-dce-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return 0;
    FILE *f = fdopen(fd, "wb");
    fwrite(b, 1, n, f); fclose(f);
    char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s", path);
    int r = system(cmd);
    remove(path);
    if (r) printf("FAIL: spirv-val rejected %s\n", tag);
    return r != 0;
}

static int count_op(const uint8_t *b, size_t n, uint32_t op) {
    const uint32_t *w = (const uint32_t *)(const void *)b; int c = 0;
    for (size_t p = 5; p < n / 4; p += (w[p] >> 16)) if ((w[p] & 0xffffu) == op) c++;
    return c;
}

int main(void) {
    unsetenv("LAGFX_NO_SPV_DCE");
    size_t n = sizeof k_mod;
    uint8_t *b = malloc(n); memcpy(b, k_mod, n);
    CHECK(validate(b, n, "input") == 0, "input must validate");
    CHECK(count_op(b, n, 59) == 4, "input has 4 OpVariable (2 global + 2 Function)");

    lagfx_spv_dce_stats_t st;
    int r = lagfx_spv_dce(&b, &n, &st);
    CHECK(r == 1, "pass rewrote the module (r=%d)", r);
    CHECK(st.vars == 1 && st.stores == 1, "write-only variable + its store removed: vars=%u stores=%u", st.vars, st.stores);
    CHECK(st.pure == 2, "unused OpFMul + OpFAdd removed: %u", st.pure);
    CHECK(st.funcs == 1, "uncalled function removed: %u", st.funcs);
    CHECK(st.blocks == 2, "unreachable blocks removed: %u", st.blocks);
    CHECK(st.globals >= 1, "unused constants removed: %u", st.globals);
    CHECK(st.out_words * 4 == n && n < sizeof k_mod, "size %zu -> %zu", sizeof k_mod, n);
    CHECK(count_op(b, n, 59) == 3, "3 OpVariable left (read Function var kept)");
    CHECK(count_op(b, n, 54) == 1 && count_op(b, n, 15) == 1, "only main left, entry point kept");
    CHECK(count_op(b, n, 62) == 2, "the two live stores remain (rd, out)");
    CHECK(count_op(b, n, 133) == 0 && count_op(b, n, 129) == 0, "unused arithmetic gone");
    CHECK(validate(b, n, "output") == 0, "output must validate");

    size_t n2 = n; uint8_t *keep = malloc(n); memcpy(keep, b, n);
    r = lagfx_spv_dce(&b, &n2, &st);
    CHECK(r == 0 && n2 == n && !memcmp(b, keep, n), "second run is a no-op (r=%d)", r);

    setenv("LAGFX_NO_SPV_DCE", "1", 1);
    uint8_t *c = malloc(sizeof k_mod); memcpy(c, k_mod, sizeof k_mod); size_t cn = sizeof k_mod;
    CHECK(lagfx_spv_dce(&c, &cn, NULL) == 0 && cn == sizeof k_mod && !memcmp(c, k_mod, cn), "LAGFX_NO_SPV_DCE=1 leaves the module alone");
    unsetenv("LAGFX_NO_SPV_DCE");
    uint8_t *bad = malloc(sizeof k_mod); memcpy(bad, k_mod, sizeof k_mod); size_t bn = sizeof k_mod - 6;   /* not a multiple of 4 */
    CHECK(lagfx_spv_dce(&bad, &bn, NULL) == 0, "malformed length refused");
    bn = sizeof k_mod; ((uint32_t *)(void *)bad)[5] |= 0xff000000u;   /* absurd word count */
    CHECK(lagfx_spv_dce(&bad, &bn, NULL) == 0, "malformed word count refused");

    const char *sp = getenv("LAGFX_DCE_SAMPLE");
    if (sp && *sp) {
        FILE *f = fopen(sp, "rb");
        if (f) {
            fseek(f, 0, SEEK_END); size_t sn = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
            uint8_t *s = malloc(sn); size_t got = fread(s, 1, sn, f); fclose(f);
            CHECK(got == sn, "read sample");
            size_t s0 = sn;
            r = lagfx_spv_dce(&s, &sn, &st);
            printf("sample %s: rc=%d %zu -> %zu bytes (vars=%u stores=%u chains=%u pure=%u blocks=%u stubs=%u funcs=%u globals=%u)\n", sp, r, s0, sn, st.vars, st.stores, st.chains, st.pure, st.blocks, st.block_stubs, st.funcs, st.globals);
            CHECK(validate(s, sn, "sample output") == 0, "sample output must validate");
            size_t s2 = sn; r = lagfx_spv_dce(&s, &s2, NULL);
            CHECK(r == 0, "sample second run no-op (r=%d)", r);
            free(s);
        }
    }
    free(b); free(keep); free(c); free(bad);
    printf("air2spv-dce-unit: OK\n");
    return 0;
}
