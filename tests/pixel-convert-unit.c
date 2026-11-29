/* Pixel conversion + readback sizing (src/vulkan/pixel_convert.c), CPU only. Checks against INDEPENDENT references computed here in double precision:
 *  - half -> u8 for ALL 65536 binary16 values (round to nearest of clamp(v,0,1)*255; NaN / negative / -0 -> 0; +inf -> 255),
 *  - u8 -> half equals the nearest binary16 to v/255 (brute-force search over all halves) for all 256 values, and u8 -> half -> u8 is the identity,
 *  - RGhA <-> BGRA8 channel order, strides, alpha, on 4K-sized images,
 *  - lagfx_texel_bytes and the overflow-checked lagfx_readback_size (4K RGBA16F, 32-bit-overflowing extents).
 * SPDX-License-Identifier: MIT */
#include "vulkan/pixel_convert.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double half_val(uint16_t h) {   /* exact value; NaN for NaN, +-inf for inf */
    int s = h >> 15, e = (h >> 10) & 31, m = h & 1023; double v;
    if (e == 31) v = m ? NAN : INFINITY; else if (!e) v = ldexp((double)m, -24); else v = ldexp((double)(m + 1024), e - 25);
    return s ? -v : v;
}
static uint8_t ref_u8(uint16_t h) {
    double v = half_val(h);
    if (isnan(v) || v <= 0.0) return 0;
    if (v >= 1.0) return 255;
    return (uint8_t)floor(v * 255.0 + 0.5);
}

int main(void) {
    /* 1: half -> u8, exhaustive */
    unsigned diff = 0;
    for (uint32_t h = 0; h < 65536; h++) if (lagfx_half_to_unorm8((uint16_t)h) != ref_u8((uint16_t)h)) { if (diff++ < 5) printf("half %04x: got %u want %u\n", h, lagfx_half_to_unorm8((uint16_t)h), ref_u8((uint16_t)h)); }
    assert(!diff);
    assert(lagfx_half_to_unorm8(0x3c00) == 255 && lagfx_half_to_unorm8(0x3800) == 128 /* 0.5 * 255 = 127.5 -> 128 */ && lagfx_half_to_unorm8(0x7e00) == 0 && lagfx_half_to_unorm8(0x7c00) == 255 && lagfx_half_to_unorm8(0xfc00) == 0 && lagfx_half_to_unorm8(0x8000) == 0);

    /* 2: u8 -> half: nearest binary16 (ties to even mantissa) by brute force over halves in [0, 1] */
    for (uint32_t b = 0; b < 256; b++) {
        double want = b / 255.0, best = 1e9; uint16_t bh = 0;
        for (uint32_t h = 0; h <= 0x3c00; h++) { double d = fabs(half_val((uint16_t)h) - want); if (d < best || (d == best && !(h & 1u))) best = d, bh = (uint16_t)h; }
        uint16_t got = lagfx_unorm8_to_half((uint8_t)b);
        if (got != bh) { printf("u8 %u: half %04x want %04x\n", b, got, bh); return 1; }
        assert(lagfx_half_to_unorm8(got) == b);
    }

    /* 3: image conversions at 3840x2160 with padded strides, against per-pixel reference */
    const uint32_t W = 3840, H = 2160; const size_t ss = (size_t)W * 8 + 96, ds = (size_t)W * 4 + 32;
    uint8_t *rgha = malloc(ss * H), *bgra = malloc(ds * H), *back = malloc(ss * H); assert(rgha && bgra && back);
    memset(rgha, 0xAB, ss * H); memset(bgra, 0xCD, ds * H);
    uint32_t seed = 12345;
    for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) {
        uint8_t *p = rgha + (size_t)y * ss + (size_t)x * 8;
        for (int c = 0; c < 4; c++) { seed = seed * 1664525u + 1013904223u; uint16_t h = (seed >> 8) % 11 == 0 ? (uint16_t)(seed >> 16) : lagfx_unorm8_to_half((uint8_t)(seed >> 24)); p[2 * c] = (uint8_t)h; p[2 * c + 1] = (uint8_t)(h >> 8); }
    }
    assert(lagfx_rgha_to_bgra8(rgha, ss, bgra, ds, W, H));
    for (uint32_t y = 0; y < H; y++) {
        const uint8_t *s = rgha + (size_t)y * ss, *d = bgra + (size_t)y * ds;
        for (uint32_t x = 0; x < W; x++) {
            uint16_t r = (uint16_t)(s[8*x] | s[8*x+1] << 8), g = (uint16_t)(s[8*x+2] | s[8*x+3] << 8), b = (uint16_t)(s[8*x+4] | s[8*x+5] << 8), a = (uint16_t)(s[8*x+6] | s[8*x+7] << 8);
            assert(d[4*x] == ref_u8(b) && d[4*x+1] == ref_u8(g) && d[4*x+2] == ref_u8(r) && d[4*x+3] == ref_u8(a));
        }
        for (size_t k = (size_t)W * 4; k < ds; k++) assert(d[k] == 0xCD);   /* destination padding untouched */
    }
    memset(back, 0x11, ss * H);
    assert(lagfx_bgra8_to_rgha(bgra, ds, back, ss, W, H));
    /* BGRA8 -> RGhA -> BGRA8 is the identity for every pixel */
    uint8_t *bgra2 = malloc(ds * H); assert(bgra2); memset(bgra2, 0xCD, ds * H);
    assert(lagfx_rgha_to_bgra8(back, ss, bgra2, ds, W, H));
    for (uint32_t y = 0; y < H; y++) assert(!memcmp(bgra + (size_t)y * ds, bgra2 + (size_t)y * ds, (size_t)W * 4));
    for (uint32_t y = 0; y < H; y++) for (size_t k = (size_t)W * 8; k < ss; k++) assert(back[(size_t)y * ss + k] == 0x11);
    /* bad arguments */
    assert(!lagfx_rgha_to_bgra8(rgha, 8 * W - 1, bgra, ds, W, H) && !lagfx_rgha_to_bgra8(rgha, ss, bgra, 4 * W - 1, W, H) && !lagfx_rgha_to_bgra8(NULL, ss, bgra, ds, W, H) && !lagfx_bgra8_to_rgha(bgra, ds, back, 8 * W - 1, W, H));
    free(rgha); free(bgra); free(back); free(bgra2);

    /* 4: sizes */
    assert(lagfx_texel_bytes(LAGFX_VKF_R8_UNORM) == 1 && lagfx_texel_bytes(LAGFX_VKF_R8G8_UNORM) == 2 && lagfx_texel_bytes(LAGFX_VKF_R16G16B16A16_SFLOAT) == 8 &&
           lagfx_texel_bytes(LAGFX_VKF_B8G8R8A8_UNORM) == 4 && lagfx_texel_bytes(LAGFX_VKF_R8G8B8A8_UNORM) == 4 && lagfx_texel_bytes(LAGFX_VKF_R32G32B32A32_SFLOAT) == 16);
    size_t st, nd;
    assert(lagfx_readback_size(3840, 2160, 8, &st, &nd) && st == 30720 && nd == 66355200u && nd > (size_t)(1u << 25));
    assert(lagfx_readback_size(3840, 2160, 4, &st, &nd) && nd == 33177600u);
    assert(lagfx_readback_size(16384, 16384, 8, &st, &nd) && nd == 2147483648ull);   /* 2 GiB: overflows int32 / uint32 arithmetic, fine in size_t */
    assert(!lagfx_readback_size(0, 10, 4, &st, &nd) && !lagfx_readback_size(10, 0, 4, &st, &nd) && !lagfx_readback_size(10, 10, 0, &st, &nd));
    if (sizeof(size_t) == 4) assert(!lagfx_readback_size(0xFFFFFFFFu, 0xFFFFFFFFu, 16, &st, &nd));
    puts("PASS: pixel-convert (65536 halves, 256 u8, 4K RGhA<->BGRA, sizes)");
    return 0;
}
