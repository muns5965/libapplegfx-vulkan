/*
 * libapplegfx-vulkan — shader-BODY diagnostic variants (M17..M21): flatten aggregates, half round trip -> OpQuantizeToF16, unused global cascade, splat -> VectorTimesScalar.
 * tests/spv-body-variants-unit.c
 *
 * Fixture: the decoded 1628-byte MVP vertex shader of the failing Qualcomm pipelines (vs bff42686ad34ddb5: return-struct Insert/Extract chain, float->half->float, 4 splat shuffles, SSBO matrix).
 * Every rewritten module goes through spirv-val (vulkan1.1 / SPIR-V 1.4) when installed.
 *
 * SPDX-License-Identifier: MIT
 */
#include "vulkan/spv_variants.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static const uint32_t k_vs[] = {
    0x07230203,0x00010400,0x00000000,0x0000006d,0x00000000,0x00020011,0x00000001,0x00020011,
    0x00000009,0x0006000b,0x00000001,0x4c534c47,0x6474732e,0x3035342e,0x00000000,0x0003000e,
    0x00000000,0x00000001,0x000d000f,0x00000000,0x00000002,0x6e69616d,0x00000000,0x00000004,
    0x00000005,0x00000006,0x00000007,0x00000008,0x00000009,0x0000000a,0x0000000b,0x00070005,
    0x00000005,0x6667616c,0x69762e78,0x306f2e6e,0x3631732e,0x0031622e,0x00050005,0x00000006,
    0x6667616c,0x69762e78,0x00752e6e,0x00050005,0x00000007,0x6667616c,0x69762e78,0x00752e6e,
    0x00070005,0x00000008,0x6667616c,0x69762e78,0x336f2e6e,0x38732e32,0x0031622e,0x00040047,
    0x00000009,0x00000022,0x00000000,0x00040047,0x00000009,0x00000021,0x00000000,0x00040047,
    0x00000004,0x0000000b,0x00000000,0x00040047,0x00000005,0x0000001e,0x00000000,0x00040047,
    0x00000006,0x0000001e,0x00000001,0x00040047,0x00000007,0x0000001e,0x00000002,0x00040047,
    0x00000008,0x0000001e,0x00000003,0x00040047,0x0000000a,0x0000001e,0x00000000,0x00040047,
    0x0000000b,0x0000001e,0x00000001,0x00030047,0x0000003e,0x00000002,0x00050048,0x0000003e,
    0x00000000,0x00000023,0x00000000,0x00040047,0x0000003d,0x00000006,0x00000010,0x00040015,
    0x0000000c,0x00000020,0x00000000,0x00030016,0x0000002d,0x00000020,0x00040017,0x0000002e,
    0x0000002d,0x00000004,0x00030001,0x0000002e,0x0000002f,0x00030016,0x00000030,0x00000010,
    0x00040017,0x00000031,0x00000030,0x00000004,0x0004001e,0x00000032,0x0000002e,0x00000031,
    0x00030001,0x00000032,0x00000033,0x00040020,0x00000034,0x00000003,0x0000002e,0x0004003b,
    0x00000034,0x00000004,0x00000003,0x00040020,0x00000035,0x00000003,0x0000002e,0x0004003b,
    0x00000035,0x0000000a,0x00000003,0x00040020,0x00000036,0x00000003,0x0000002e,0x0004003b,
    0x00000036,0x0000000b,0x00000003,0x00040020,0x00000037,0x00000001,0x0000002e,0x0004003b,
    0x00000037,0x00000005,0x00000001,0x00040017,0x00000038,0x0000002d,0x00000002,0x00040020,
    0x00000039,0x00000001,0x00000038,0x0004003b,0x00000039,0x00000006,0x00000001,0x00040020,
    0x0000003a,0x00000001,0x00000038,0x0004003b,0x0000003a,0x00000007,0x00000001,0x00040020,
    0x0000003b,0x00000001,0x0000002e,0x0004003b,0x0000003b,0x00000008,0x00000001,0x0004002b,
    0x0000000c,0x0000003c,0x00000004,0x0004001c,0x0000003d,0x0000002e,0x0000003c,0x0003001e,
    0x0000003e,0x0000003d,0x00040020,0x00000040,0x0000000c,0x0000002e,0x00040020,0x00000041,
    0x0000000c,0x0000003e,0x0004003b,0x00000041,0x00000009,0x0000000c,0x00020013,0x00000044,
    0x0004002b,0x0000000c,0x00000046,0x00000000,0x00030021,0x0000004b,0x00000044,0x0004002b,
    0x0000000c,0x00000054,0x00000001,0x0004002b,0x0000000c,0x00000057,0x00000002,0x0004002b,
    0x0000000c,0x0000005a,0x00000003,0x00050036,0x00000044,0x00000002,0x00000000,0x0000004b,
    0x000200f8,0x00000003,0x0004003d,0x0000002e,0x0000004c,0x00000005,0x0004003d,0x0000002e,
    0x0000004f,0x00000008,0x00040073,0x00000031,0x00000050,0x0000004f,0x00060041,0x00000040,
    0x00000051,0x00000009,0x00000046,0x00000046,0x0004003d,0x0000002e,0x00000052,0x00000051,
    0x00060041,0x00000040,0x00000053,0x00000009,0x00000046,0x00000054,0x0004003d,0x0000002e,
    0x00000055,0x00000053,0x00060041,0x00000040,0x00000056,0x00000009,0x00000046,0x00000057,
    0x0004003d,0x0000002e,0x00000058,0x00000056,0x00060041,0x00000040,0x00000059,0x00000009,
    0x00000046,0x0000005a,0x0004003d,0x0000002e,0x0000005b,0x00000059,0x0009004f,0x0000002e,
    0x0000005c,0x0000004c,0x0000002f,0x00000000,0x00000000,0x00000000,0x00000000,0x00050085,
    0x0000002e,0x0000005d,0x00000052,0x0000005c,0x0009004f,0x0000002e,0x0000005e,0x0000004c,
    0x0000002f,0x00000001,0x00000001,0x00000001,0x00000001,0x00050085,0x0000002e,0x0000005f,
    0x00000055,0x0000005e,0x00050081,0x0000002e,0x00000060,0x0000005f,0x0000005d,0x0009004f,
    0x0000002e,0x00000061,0x0000004c,0x0000002f,0x00000002,0x00000002,0x00000002,0x00000002,
    0x00050085,0x0000002e,0x00000062,0x00000058,0x00000061,0x00050081,0x0000002e,0x00000063,
    0x00000060,0x00000062,0x0009004f,0x0000002e,0x00000064,0x0000004c,0x0000002f,0x00000003,
    0x00000003,0x00000003,0x00000003,0x00050085,0x0000002e,0x00000065,0x0000005b,0x00000064,
    0x00050081,0x0000002e,0x00000066,0x00000063,0x00000065,0x00060052,0x00000032,0x00000067,
    0x00000066,0x00000033,0x00000000,0x00060052,0x00000032,0x00000068,0x00000050,0x00000067,
    0x00000001,0x00050051,0x0000002e,0x00000069,0x00000068,0x00000000,0x0003003e,0x00000004,
    0x00000069,0x00050051,0x0000002e,0x0000006a,0x00000068,0x00000000,0x0003003e,0x0000000a,
    0x0000006a,0x00050051,0x00000031,0x0000006b,0x00000068,0x00000001,0x00040073,0x0000002e,
    0x0000006c,0x0000006b,0x0003003e,0x0000000b,0x0000006c,0x000100fd,0x00010038,
};

/* spirv-as fixtures (hand-written, not Apple output): k_neg = float32->float64->float32 and float16->float32->float16 (must NOT be rewritten) next to two real float32->float16->float32 pairs;
 * k_shuf = splat shuffles that pick from the SECOND operand (index 5 of a 4+4 pair, index 3 of a 2+4 pair) and from the first (index 2); k_fs = unused 8-bit SSBO + Float16 round trip with Int8 / 8-16 bit storage capabilities (SPIR-V 1.4, interface lists the SSBO) */
static const uint32_t k_neg[] = {
    0x07230203,0x00010300,0x00070000,0x00000020,0x00000000,0x00020011,0x00000001,0x00020011,
    0x00000009,0x00020011,0x0000000a,0x0003000e,0x00000000,0x00000001,0x000a000f,0x00000000,
    0x00000001,0x6e69616d,0x00000000,0x00000002,0x00000003,0x00000004,0x00000005,0x00000006,
    0x00040047,0x00000002,0x0000000b,0x00000000,0x00040047,0x00000003,0x0000001e,0x00000000,
    0x00040047,0x00000004,0x0000001e,0x00000001,0x00040047,0x00000005,0x0000001e,0x00000000,
    0x00040047,0x00000006,0x0000001e,0x00000001,0x00020013,0x00000007,0x00030021,0x00000008,
    0x00000007,0x00030016,0x00000009,0x00000020,0x00030016,0x0000000a,0x00000010,0x00030016,
    0x0000000b,0x00000040,0x00040017,0x0000000c,0x00000009,0x00000002,0x00040017,0x0000000d,
    0x00000009,0x00000004,0x00040017,0x0000000e,0x0000000a,0x00000004,0x00040017,0x0000000f,
    0x0000000b,0x00000004,0x00040020,0x00000010,0x00000003,0x0000000d,0x00040020,0x00000011,
    0x00000001,0x0000000d,0x0004003b,0x00000010,0x00000002,0x00000003,0x0004003b,0x00000010,
    0x00000005,0x00000003,0x0004003b,0x00000010,0x00000006,0x00000003,0x0004003b,0x00000011,
    0x00000003,0x00000001,0x0004003b,0x00000011,0x00000004,0x00000001,0x0004002b,0x0000000a,
    0x00000012,0x00003c00,0x0007002c,0x0000000e,0x00000013,0x00000012,0x00000012,0x00000012,
    0x00000012,0x00050036,0x00000007,0x00000001,0x00000000,0x00000008,0x000200f8,0x00000014,
    0x0004003d,0x0000000d,0x00000015,0x00000003,0x0004003d,0x0000000d,0x00000016,0x00000004,
    0x00040073,0x0000000f,0x00000017,0x00000015,0x00040073,0x0000000d,0x00000018,0x00000017,
    0x00040073,0x0000000e,0x00000019,0x00000015,0x00040073,0x0000000d,0x0000001a,0x00000019,
    0x00040073,0x0000000d,0x0000001b,0x00000013,0x00040073,0x0000000e,0x0000001c,0x0000001b,
    0x00040073,0x0000000d,0x0000001d,0x0000001c,0x00050081,0x0000000d,0x0000001e,0x00000018,
    0x0000001a,0x00050081,0x0000000d,0x0000001f,0x0000001e,0x0000001d,0x0003003e,0x00000002,
    0x0000001f,0x0003003e,0x00000005,0x0000001e,0x0003003e,0x00000006,0x0000001d,0x000100fd,
    0x00010038,
};
static const uint32_t k_shuf[] = {
    0x07230203,0x00010300,0x00070000,0x00000018,0x00000000,0x00020011,0x00000001,0x0003000e,
    0x00000000,0x00000001,0x0009000f,0x00000000,0x00000001,0x6e69616d,0x00000000,0x00000002,
    0x00000003,0x00000004,0x00000005,0x00040047,0x00000002,0x0000000b,0x00000000,0x00040047,
    0x00000003,0x0000001e,0x00000000,0x00040047,0x00000004,0x0000001e,0x00000001,0x00040047,
    0x00000005,0x0000001e,0x00000002,0x00020013,0x00000006,0x00030021,0x00000007,0x00000006,
    0x00030016,0x00000008,0x00000020,0x00040017,0x00000009,0x00000008,0x00000002,0x00040017,
    0x0000000a,0x00000008,0x00000004,0x00040020,0x0000000b,0x00000003,0x0000000a,0x00040020,
    0x0000000c,0x00000001,0x0000000a,0x00040020,0x0000000d,0x00000001,0x00000009,0x0004003b,
    0x0000000b,0x00000002,0x00000003,0x0004003b,0x0000000c,0x00000003,0x00000001,0x0004003b,
    0x0000000c,0x00000004,0x00000001,0x0004003b,0x0000000d,0x00000005,0x00000001,0x00050036,
    0x00000006,0x00000001,0x00000000,0x00000007,0x000200f8,0x0000000e,0x0004003d,0x0000000a,
    0x0000000f,0x00000003,0x0004003d,0x0000000a,0x00000010,0x00000004,0x0004003d,0x00000009,
    0x00000011,0x00000005,0x0009004f,0x0000000a,0x00000012,0x0000000f,0x00000010,0x00000005,
    0x00000005,0x00000005,0x00000005,0x00050085,0x0000000a,0x00000013,0x0000000f,0x00000012,
    0x0009004f,0x0000000a,0x00000014,0x0000000f,0x00000010,0x00000002,0x00000002,0x00000002,
    0x00000002,0x00050085,0x0000000a,0x00000015,0x00000014,0x00000013,0x0009004f,0x0000000a,
    0x00000016,0x00000011,0x00000010,0x00000003,0x00000003,0x00000003,0x00000003,0x00050085,
    0x0000000a,0x00000017,0x00000015,0x00000016,0x0003003e,0x00000002,0x00000017,0x000100fd,
    0x00010038,
};
static const uint32_t k_fs[] = {
    0x07230203,0x00010400,0x00070000,0x00000015,0x00000000,0x00020011,0x00000001,0x00020011,
    0x00000009,0x00020011,0x00000027,0x00020011,0x00001160,0x00020011,0x00001151,0x0007000a,
    0x5f565053,0x5f52484b,0x74696238,0x6f74735f,0x65676172,0x00000000,0x0007000a,0x5f565053,
    0x5f52484b,0x69623631,0x74735f74,0x6761726f,0x00000065,0x0003000e,0x00000000,0x00000001,
    0x0008000f,0x00000004,0x00000001,0x6e69616d,0x00000000,0x00000002,0x00000003,0x00000004,
    0x00030010,0x00000001,0x00000007,0x00040047,0x00000002,0x0000001e,0x00000000,0x00040047,
    0x00000003,0x0000001e,0x00000000,0x00030047,0x00000005,0x00000002,0x00050048,0x00000005,
    0x00000000,0x00000023,0x00000000,0x00040047,0x00000006,0x00000006,0x00000001,0x00040047,
    0x00000004,0x00000022,0x00000000,0x00040047,0x00000004,0x00000021,0x00000003,0x00020013,
    0x00000007,0x00030021,0x00000008,0x00000007,0x00030016,0x00000009,0x00000020,0x00030016,
    0x0000000a,0x00000010,0x00040017,0x0000000b,0x00000009,0x00000004,0x00040017,0x0000000c,
    0x0000000a,0x00000004,0x00040015,0x0000000d,0x00000008,0x00000000,0x0003001d,0x00000006,
    0x0000000d,0x0003001e,0x00000005,0x00000006,0x00040020,0x0000000e,0x0000000c,0x00000005,
    0x0004003b,0x0000000e,0x00000004,0x0000000c,0x00040020,0x0000000f,0x00000003,0x0000000b,
    0x00040020,0x00000010,0x00000001,0x0000000b,0x0004003b,0x0000000f,0x00000003,0x00000003,
    0x0004003b,0x00000010,0x00000002,0x00000001,0x00050036,0x00000007,0x00000001,0x00000000,
    0x00000008,0x000200f8,0x00000011,0x0004003d,0x0000000b,0x00000012,0x00000002,0x00040073,
    0x0000000c,0x00000013,0x00000012,0x00040073,0x0000000b,0x00000014,0x00000013,0x0003003e,
    0x00000003,0x00000014,0x000100fd,0x00010038,
};

static int validate(const char *what, const uint32_t *w, size_t n) {
    static int have = -1;
    if (have < 0) have = system("command -v spirv-val >/dev/null 2>&1") == 0;
    if (!have && getenv("LAGFX_REQUIRE_SPIRV_VAL")) { printf("FAIL: spirv-val not installed but LAGFX_REQUIRE_SPIRV_VAL is set (%s)\n", what); return 1; }
    if (!have) { printf("note: spirv-val not installed, %s not validated\n", what); return 0; }
    char path[] = "/tmp/spvbody-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0, "mkstemp");
    FILE *f = fdopen(fd, "wb");
    fwrite(w, 4, n, f); fclose(f);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.1spv1.4 %s", path);
    int rc = system(cmd);
    unlink(path);
    CHECK(rc == 0, "spirv-val rejects the %s variant", what);
    return 0;
}
static size_t count_op(const uint32_t *m, size_t n, uint32_t op) { size_t c = 0; for (size_t w = 5; w < n; w += m[w] >> 16) c += (m[w] & 0xffffu) == op; return c; }
static size_t count_cap(const uint32_t *m, size_t n, uint32_t cap) { size_t c = 0; for (size_t w = 5; w < n; w += m[w] >> 16) c += (m[w] & 0xffffu) == 17 && m[w + 1] == cap; return c; }

int main(void) {
    const size_t n = sizeof k_vs / 4;
    uint32_t *o = NULL, *cur = NULL;
    size_t on = 0, cn = 0;
    char info[200];
    CHECK(validate("fixture", k_vs, n) == 0, "fixture itself valid");
    CHECK(count_op(k_vs, n, 82) == 2 && count_op(k_vs, n, 81) == 3 && count_op(k_vs, n, 79) == 4, "fixture shape (2 Insert, 3 Extract, 4 Shuffle)");

    int r = lagfx_spv_variant_flatten_agg(k_vs, n, &o, &on, info, sizeof info);
    CHECK(r == 3 && o && count_op(o, on, 82) == 0 && count_op(o, on, 81) == 0 && count_op(o, on, 1) == 1, "flatten: %d %s (undef left: %zu)", r, info, o ? count_op(o, on, 1) : 0);
    CHECK(validate("flatten", o, on) == 0, "flatten valid");
    free(o); o = NULL;

    r = lagfx_spv_variant_half_roundtrip(k_vs, n, &o, &on, info, sizeof info);
    CHECK(r == 1 && o && count_op(o, on, 116) == 1 && count_op(o, on, 115) == 1, "quant: %d %s", r, info);
    CHECK(validate("quant", o, on) == 0, "quant valid");
    free(o); o = NULL;

    r = lagfx_spv_variant_splat_scalar(k_vs, n, &o, &on, info, sizeof info);
    CHECK(r == 4 && o && count_op(o, on, 142) == 4 && count_op(o, on, 79) == 0, "splat: %d %s", r, info);
    CHECK(validate("splat", o, on) == 0, "splat valid");
    free(o); o = NULL;

    /* chained (the M21 order): no struct, no half, no Float16 capability left */
    cur = malloc(n * 4); memcpy(cur, k_vs, n * 4); cn = n;
    int (*steps[])(const uint32_t *, size_t, uint32_t **, size_t *, char *, size_t) = { lagfx_spv_variant_flatten_agg, lagfx_spv_variant_half_roundtrip, lagfx_spv_variant_splat_scalar, lagfx_spv_variant_dce_globals, lagfx_spv_variant_strip_caps };
    for (int i = 0; i < 5; i++) {
        r = steps[i](cur, cn, &o, &on, info, sizeof info);
        CHECK(r > 0 && o, "chain step %d: %d %s", i, r, info);
        free(cur); cur = o; cn = on; o = NULL;
    }
    CHECK(count_cap(cur, cn, 9) == 0 && count_op(cur, cn, 30) == count_op(k_vs, n, 30) - 1 && count_op(cur, cn, 22) == 1, "chain: Float16 cap gone, struct type gone, only the float type left (%zu)", count_op(cur, cn, 22));
    CHECK(validate("chain", cur, cn) == 0, "chain valid");

    /* M18 guard: only float32 -> float16 -> float32 is rewritten (the f64 and the reversed half pair are left alone) */
    r = lagfx_spv_variant_half_roundtrip(k_neg, sizeof k_neg / 4, &o, &on, info, sizeof info);
    CHECK(r == 2 && o && count_op(o, on, 116) == 2 && count_op(o, on, 115) == 3, "neg: only the two f32->f16->f32 pairs: %d %s (quant %zu, fconvert %zu)", r, info, o ? count_op(o, on, 116) : 0, o ? count_op(o, on, 115) : 0);
    CHECK(validate("neg", o, on) == 0, "neg valid");
    free(o); o = NULL;

    /* M20: lanes picked from the second operand */
    r = lagfx_spv_variant_splat_scalar(k_shuf, sizeof k_shuf / 4, &o, &on, info, sizeof info);
    CHECK(r == 3 && o && count_op(o, on, 142) == 3, "shuf: %d %s", r, info);
    CHECK(validate("shuf", o, on) == 0, "shuf valid");
    {
        unsigned seen[3] = { 0 }, ns = 0;
        for (size_t w = 5; w < on; w += o[w] >> 16) if ((o[w] & 0xffffu) == 81 && (o[w] >> 16) == 5 && ns < 3) seen[ns++] = o[w + 4];
        CHECK(ns == 3 && seen[0] == 1 && seen[1] == 2 && seen[2] == 1, "shuf lane indices %u %u %u (want 1 2 1: 5-4, 2, 3-2)", seen[0], seen[1], seen[2]);
    }
    free(o); o = NULL;

    /* M19 + strip on a fragment shader (unused SSBO, Float16 round trip, Int8 / 8-16 bit storage caps; SPIR-V 1.4 interface list) */
    CHECK(validate("fs fixture", k_fs, sizeof k_fs / 4) == 0, "fs fixture valid");
    uint32_t *fcur = malloc(sizeof k_fs); memcpy(fcur, k_fs, sizeof k_fs); size_t fcn = sizeof k_fs / 4;
    for (int i = 1; i < 5; i++) {
        if (i == 2) continue;   /* no splat in the fragment shader */
        r = steps[i](fcur, fcn, &o, &on, info, sizeof info);
        CHECK(r > 0 && o, "fs step %d: %d %s", i, r, info);
        free(fcur); fcur = o; fcn = on; o = NULL;
    }
    CHECK(count_op(fcur, fcn, 59) == 2 && count_cap(fcur, fcn, 39) == 0 && count_cap(fcur, fcn, 4448) == 0 && count_cap(fcur, fcn, 4433) == 0 && count_cap(fcur, fcn, 9) == 0, "fs: SSBO variable removed (2 Input/Output left), Int8 / 8bit / 16bit / Float16 caps gone");
    CHECK(validate("fs chain", fcur, fcn) == 0, "fs chain valid");
    free(fcur);

    /* a module without the patterns reports 0 and no output; the second sweep of a clean module changes nothing */
    r = lagfx_spv_variant_flatten_agg(cur, cn, &o, &on, info, sizeof info);
    CHECK(r == 0 && !o, "flatten on the flattened module: %d", r);
    r = lagfx_spv_variant_half_roundtrip(cur, cn, &o, &on, info, sizeof info);
    CHECK(r == 0 && !o, "quant on the flattened module: %d", r);
    r = lagfx_spv_variant_dce_globals(cur, cn, &o, &on, info, sizeof info);
    CHECK(r == 0 && !o, "dce on a clean module: %d", r);
    free(cur);

    uint32_t bad[6] = { 0x07230203u, 0x10600, 0, 8, 0, 0xffff0001u };
    CHECK(lagfx_spv_variant_flatten_agg(bad, 6, &o, &on, NULL, 0) == -1 && lagfx_spv_variant_dce_globals(bad, 6, &o, &on, NULL, 0) == -1 && lagfx_spv_variant_splat_scalar(bad, 6, &o, &on, NULL, 0) == -1, "malformed -> -1");
    printf("spv body variants: ok\n");
    return 0;
}
