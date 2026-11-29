/* SPDX-License-Identifier: MIT */
/* Pixel format helpers: see pixel_convert.h. */
#include "pixel_convert.h"

#include <string.h>

uint32_t lagfx_texel_bytes(uint32_t f) {
    switch (f) {
    case LAGFX_VKF_R8_UNORM: return 1u;
    case LAGFX_VKF_R8G8_UNORM: case LAGFX_VKF_R16_SFLOAT: return 2u;
    case 91u: case 97u: case 103u: return 8u;   /* R16G16B16A16_UNORM, _SFLOAT, R32G32_SFLOAT */
    case LAGFX_VKF_R32G32B32A32_SFLOAT: return 16u;
    default: return 4u;
    }
}

bool lagfx_readback_size(uint32_t w, uint32_t h, uint32_t bpp, size_t *stride, size_t *need) {
    if (!w || !h || !bpp) return false;
    uint64_t s = (uint64_t)w * bpp, n = s * h;   /* <= 2^32 * 16 * 2^32 would overflow: guard by the division */
    if (s / bpp != w || n / h != s || s > (uint64_t)SIZE_MAX || n > (uint64_t)SIZE_MAX) return false;
    if (stride) *stride = (size_t)s;
    if (need) *need = (size_t)n;
    return true;
}

static float h2f(uint16_t h) {
    uint32_t e = (h >> 10) & 31u, m = h & 1023u;
    float f;
    if (!e) f = (float)m * (1.0f / 16777216.0f);                       /* subnormal: m * 2^-24 */
    else if (e == 31u) return m ? 0.0f / 0.0f : (h & 0x8000u ? -1e30f : 1e30f);
    else { f = (float)(m | 1024u); int x = (int)e - 25; while (x > 0) { f *= 2.0f; x--; } while (x < 0) { f *= 0.5f; x++; } }
    return h & 0x8000u ? -f : f;
}

uint8_t lagfx_half_to_unorm8(uint16_t h) {
    float v = h2f(h);
    if (!(v > 0.0f)) return 0;   /* NaN, negative, zero */
    if (v >= 1.0f) return 255;
    return (uint8_t)(v * 255.0f + 0.5f);
}

uint16_t lagfx_unorm8_to_half(uint8_t b) {
    if (!b) return 0;
    if (b == 255u) return 0x3c00u;   /* 1.0 */
    /* exact: v = b / 255 in (0, 1); find e, m with v ~ (1 + m/1024) * 2^e, round to nearest even on the exact rational */
    uint32_t num = b, den = 255u;
    int e = 0;
    while (num * 2u < den) { num *= 2u; e--; }   /* now num / den in [0.5, 1) */
    /* mant = num / den * 2 in [1, 2): m10 = (mant - 1) * 1024 = (2 * num - den) * 1024 / den, rounded nearest even */
    uint64_t top = (uint64_t)(2u * num - den) * 1024u, q = top / den, r = top % den;
    if (r * 2u > den || (r * 2u == den && (q & 1u))) q++;
    int exp = e - 1 + 15;   /* 2^(e-1) */
    if (q == 1024u) q = 0, exp++;
    return (uint16_t)((uint32_t)exp << 10 | (uint32_t)q);
}

bool lagfx_rgha_to_bgra8(const uint8_t *src, size_t ss, uint8_t *dst, size_t ds, uint32_t w, uint32_t h) {
    if (!src || !dst || !w || !h || ss < (size_t)w * 8u || ds < (size_t)w * 4u) return false;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)y * ss; uint8_t *d = dst + (size_t)y * ds;
        for (uint32_t x = 0; x < w; x++, s += 8, d += 4) {
            d[2] = lagfx_half_to_unorm8((uint16_t)(s[0] | s[1] << 8));
            d[1] = lagfx_half_to_unorm8((uint16_t)(s[2] | s[3] << 8));
            d[0] = lagfx_half_to_unorm8((uint16_t)(s[4] | s[5] << 8));
            d[3] = lagfx_half_to_unorm8((uint16_t)(s[6] | s[7] << 8));
        }
    }
    return true;
}

bool lagfx_bgra8_to_rgha(const uint8_t *src, size_t ss, uint8_t *dst, size_t ds, uint32_t w, uint32_t h) {
    if (!src || !dst || !w || !h || ss < (size_t)w * 4u || ds < (size_t)w * 8u) return false;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)y * ss; uint8_t *d = dst + (size_t)y * ds;
        for (uint32_t x = 0; x < w; x++, s += 4, d += 8) {
            const uint8_t c[4] = { s[2], s[1], s[0], s[3] };   /* R, G, B, A */
            for (int k = 0; k < 4; k++) { uint16_t hv = lagfx_unorm8_to_half(c[k]); d[2 * k] = (uint8_t)hv; d[2 * k + 1] = (uint8_t)(hv >> 8); }
        }
    }
    return true;
}
