/* Regression test of the output judgement of `pipeline-repro --draw` (lagfx_repro_count_off_clear): unchanged, changed, tolerance of the clear conversion, the second attachment,
 * and a format that is not checked. No GPU. SPDX-License-Identifier: MIT */
#include "vulkan/repro_draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, msg) do { if (!(c)) { fprintf(stderr, "FAIL: %s\n", msg); fails++; } } while (0)

#define N 64u
int main(void) {
    int known;
    uint8_t *bg = malloc(N * N * 4u), *h = malloc(N * N * 8u);
    for (unsigned i = 0; i < N * N; i++) { static const uint8_t c[4] = { 191, 128, 64, 255 }; memcpy(bg + i * 4, c, 4); }
    CHECK(lagfx_repro_count_off_clear(bg, N * N, VK_FORMAT_B8G8R8A8_UNORM, &known) == 0 && known, "BGRA8: untouched clear colour is 0 pixels off");
    bg[10 * 4 + 1] = 127;   /* 0.5 converted to 127 by another driver */
    bg[11 * 4 + 2] = 65;
    CHECK(lagfx_repro_count_off_clear(bg, N * N, VK_FORMAT_B8G8R8A8_UNORM, &known) == 0, "BGRA8: +-1 rounding of the clear conversion is not a change");
    bg[12 * 4 + 0] = 0;
    bg[13 * 4 + 3] = 0;
    CHECK(lagfx_repro_count_off_clear(bg, N * N, VK_FORMAT_B8G8R8A8_UNORM, &known) == 2, "BGRA8: two really different pixels are counted");
    CHECK(lagfx_repro_count_off_clear(bg, N * N, VK_FORMAT_R8G8B8A8_UNORM, &known) > 2 && known, "RGBA8 uses its own channel order (BGRA bytes look different)");
    for (unsigned i = 0; i < N * N; i++) { static const uint16_t c[4] = { 0x3400, 0x3800, 0x3a00, 0x3c00 }; memcpy(h + i * 8, c, 8); }
    CHECK(lagfx_repro_count_off_clear(h, N * N, VK_FORMAT_R16G16B16A16_SFLOAT, &known) == 0 && known, "RGBA16F: untouched is 0 pixels off");
    { uint16_t v = 0x3c00; memcpy(h + 5 * 8, &v, 2); }
    CHECK(lagfx_repro_count_off_clear(h, N * N, VK_FORMAT_R16G16B16A16_SFLOAT, &known) == 1, "RGBA16F: a written pixel is counted");
    CHECK(lagfx_repro_count_off_clear(h, N * N, VK_FORMAT_R32G32B32A32_SFLOAT, &known) == 0 && !known, "an unchecked format reports known = 0, never 'changed'");
    /* second attachment only: attachment 0 untouched, attachment 1 written */
    uint8_t *two = malloc((size_t)N * N * 16u * 2u);
    memset(two, 0, (size_t)N * N * 16u * 2u);
    for (unsigned i = 0; i < N * N; i++) { static const uint8_t c[4] = { 191, 128, 64, 255 }; memcpy(two + i * 4, c, 4); memcpy(two + (size_t)N * N * 16u + i * 4, c, 4); }
    two[(size_t)N * N * 16u + 100 * 4] = 7;
    CHECK(lagfx_repro_count_off_clear(two, N * N, VK_FORMAT_B8G8R8A8_UNORM, &known) == 0, "attachment 0 alone is unchanged");
    CHECK(lagfx_repro_count_off_clear(two + (size_t)N * N * 16u, N * N, VK_FORMAT_B8G8R8A8_UNORM, &known) == 1, "attachment 1 alone is changed (strided by RT_W*RT_H*16)");
    free(bg); free(h); free(two);
    if (fails) { fprintf(stderr, "%d check(s) failed\n", fails); return 1; }
    puts("repro-draw verdict unit: all checks passed");
    return 0;
}
