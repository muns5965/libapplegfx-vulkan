/* Metal pixel format 541 over a '422f' surface, CPU part (planar422.h, lagfx_p422_convert_rows): the row-wise YCbCr 4:2:2 -> RGB conversion against a reference computed HERE from the
 * textbook definition (R = Y + 2(1 - Kr) Cr', B = Y + 2(1 - Kb) Cb', G from Kr R + Kg G + Kb B = Y; BT.601 Kr 0.299 Kb 0.114, BT.709 Kr 0.2126 Kb 0.0722; full range, and video range
 * as Y 16..235 / C 16..240), not from the library's constants. Synthetic surface: odd width, row padding in both planes (sentinel bytes that must never reach the output), a grey ramp,
 * the primaries, pseudo-random rows. Tolerance 1 per channel; grey is exact in full range. Also every (Y, Cb, Cr) triple (16.7 M) for both matrices, nearest vs the older per-pixel
 * lagfx_p422_convert_rgba8, the linear chroma rule, the env selectors, and the conversion time of one 3840x2160 surface (printed).
 * This proves the arithmetic only. That format 541 MEANS "one RGB texture over both planes" is an assumption no test here can check.
 * SPDX-License-Identifier: MIT */
#include "vulkan/planar422.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static int clampi(double v) { v = floor(v + 0.5); return v < 0 ? 0 : v > 255 ? 255 : (int)v; }
/* the reference: real-valued, straight from Kr / Kb */
static void ref_rgb(int m709, int video, int y, int cb, int cr, int rgb[3]) {
    const double kr = m709 ? 0.2126 : 0.299, kb = m709 ? 0.0722 : 0.114, kg = 1.0 - kr - kb;
    double fy = y, fcb = cb - 128.0, fcr = cr - 128.0;
    if (video) fy = (fy - 16.0) * 255.0 / 219.0, fcb *= 255.0 / 224.0, fcr *= 255.0 / 224.0;
    const double r = fy + 2.0 * (1.0 - kr) * fcr, b = fy + 2.0 * (1.0 - kb) * fcb, g = (fy - kr * r - kb * b) / kg;
    rgb[0] = clampi(r), rgb[1] = clampi(g), rgb[2] = clampi(b);
}
/* forward (full range), to place the primaries on the surface */
static void fwd(int m709, int r, int g, int b, uint8_t *y, uint8_t *cb, uint8_t *cr) {
    const double kr = m709 ? 0.2126 : 0.299, kb = m709 ? 0.0722 : 0.114, kg = 1.0 - kr - kb;
    const double fy = kr * r + kg * g + kb * b;
    *y = (uint8_t)clampi(fy), *cb = (uint8_t)clampi(128.0 + (b - fy) / (2.0 * (1.0 - kb))), *cr = (uint8_t)clampi(128.0 + (r - fy) / (2.0 * (1.0 - kr)));
}
static uint32_t g_rng = 0x1234567u;
static uint8_t rnd(void) { g_rng = g_rng * 1664525u + 1013904223u; return (uint8_t)(g_rng >> 24); }

#define W 67u            /* odd: the last pixel has a chroma sample of its own */
#define H 12u
#define YP 80u           /* Y pitch: 13 bytes of padding */
#define CP 77u           /* CbCr pitch: 2 * 34 = 68 payload bytes + 9 of padding (and odd: nothing may assume alignment) */
#define CW ((W + 1u) / 2u)
#define SENT 0xEEu

int main(void) {
    static uint8_t yp[YP * H], cp[CP * H], out[(W * 4u + 12u) * H];
    const size_t os = W * 4u + 12u;   /* padded output rows as well */
    static const int prim[8][3] = { {255,0,0}, {0,255,0}, {0,0,255}, {255,255,255}, {0,0,0}, {255,255,0}, {0,255,255}, {255,0,255} };
    int worst_all = 0;
    for (int m709 = 0; m709 < 2; m709++) for (int video = 0; video < 2; video++) for (int lin = 0; lin < 2; lin++) {
        memset(yp, SENT, sizeof yp); memset(cp, SENT, sizeof cp);
        for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) {
            uint8_t *Y = &yp[y * YP + x], *C = &cp[y * CP + 2u * (x / 2u)];
            if (y == 0) { *Y = (uint8_t)(x * 255u / (W - 1u)); C[0] = C[1] = 128; }                                   /* grey ramp 0..255 */
            else if (y == 1) { *Y = (uint8_t)(255u - x * 3u); C[0] = C[1] = 128; }                                    /* a second grey row */
            else if (y == 2 || y == 3) { const int *q = prim[(x / 2u / (y == 2 ? 4u : 1u)) % 8u]; uint8_t a, b, c; fwd(m709, q[0], q[1], q[2], &a, &b, &c); *Y = a; if (!(x & 1u)) C[0] = b, C[1] = c; }   /* primaries: wide bars / changing every chroma sample */
            else if (y == 4) { *Y = x & 1u ? 255 : 0; if (!(x & 1u)) C[0] = (uint8_t)(x * 3u), C[1] = (uint8_t)(255u - x * 3u); }    /* extremes: clamping */
            else { *Y = rnd(); if (!(x & 1u)) C[0] = rnd(), C[1] = rnd(); }
        }
        const lagfx_p422_csc_t c = { m709 ? LAGFX_P422_BT709 : LAGFX_P422_BT601, video ? LAGFX_P422_RANGE_VIDEO : LAGFX_P422_RANGE_FULL };
        for (int bgra = 0; bgra < 2; bgra++) {
            memset(out, SENT, sizeof out);
            assert(lagfx_p422_convert_rows(&c, lin ? LAGFX_P422_CHROMA_LINEAR : LAGFX_P422_CHROMA_NEAREST, W, H, yp, YP, cp, CP, bgra, out, os));
            int worst = 0;
            for (uint32_t y = 0; y < H; y++) {
                for (uint32_t x = 0; x < W; x++) {
                    const uint32_t k = x / 2u, k1 = k + 1u < CW ? k + 1u : k;
                    int cb = cp[y * CP + 2u * k], cr = cp[y * CP + 2u * k + 1u];
                    if (lin && (x & 1u)) cb = (cb + cp[y * CP + 2u * k1] + 1) >> 1, cr = (cr + cp[y * CP + 2u * k1 + 1u] + 1) >> 1;   /* the documented rule: odd pixel = rounded mean of its two neighbours' samples */
                    int ref[3]; ref_rgb(m709, video, yp[y * YP + x], cb, cr, ref);
                    const uint8_t *o = out + y * os + 4u * x;
                    const int got[3] = { o[bgra ? 2 : 0], o[1], o[bgra ? 0 : 2] };
                    for (int ch = 0; ch < 3; ch++) { const int d = abs(got[ch] - ref[ch]); if (d > worst) worst = d; assert(d <= 1); }
                    assert(o[3] == 255);
                    if (!video && y < 2) assert(got[0] == yp[y * YP + x] && got[1] == got[0] && got[2] == got[0]);   /* grey, full range: exact, R = G = B = Y */
                }
                for (size_t i = W * 4u; i < os; i++) assert(out[y * os + i] == SENT);   /* output padding untouched; a padding byte read as a pixel would also break the compare above */
            }
            if (worst > worst_all) worst_all = worst;
        }
    }
    printf("PASS: 67x12 padded surface, BT.601/709 x full/video x nearest/linear x RGBA/BGRA: max |channel - textbook| = %d (<= 1), grey rows exact, alpha 255, padding never read / written\n", worst_all);

    /* the primaries come back as primaries (full range, wide bars, nearest): within 2 of the pure colour (forward rounding + inverse rounding) */
    for (int m709 = 0; m709 < 2; m709++) {
        uint8_t y2[8 * 2], c2[8 * 2], o2[8 * 2 * 4];
        for (int i = 0; i < 8; i++) { uint8_t a, b, c; fwd(m709, prim[i][0], prim[i][1], prim[i][2], &a, &b, &c); y2[2 * i] = y2[2 * i + 1] = a; c2[2 * i] = b, c2[2 * i + 1] = c; }
        const lagfx_p422_csc_t c = { m709 ? LAGFX_P422_BT709 : LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL };
        assert(lagfx_p422_convert_rows(&c, LAGFX_P422_CHROMA_NEAREST, 16, 1, y2, 16, c2, 16, false, o2, 64));
        for (int i = 0; i < 16; i++) for (int ch = 0; ch < 3; ch++) assert(abs((int)o2[4 * i + ch] - prim[i / 2][ch]) <= 2);
    }
    puts("PASS: red / green / blue / white / black / yellow / cyan / magenta survive the round trip (within 2)");

    /* every (Y, Cb, Cr): 16.7 M pixels per matrix, full range, against the reference and against the older per-pixel function */
    {
        const uint32_t w = 512, h = 256;   /* one Y per row of 256 chroma pairs: row y = Y value, pair k = Cb, repeated for every Cr */
        uint8_t *yb = malloc(w * h), *cb = malloc(w * h), *o = malloc((size_t)w * h * 4u), *o_old = malloc((size_t)w * h * 4u);
        assert(yb && cb && o && o_old);
        for (int m709 = 0; m709 < 2; m709++) {
            const lagfx_p422_csc_t c = { m709 ? LAGFX_P422_BT709 : LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL };
            long n1 = 0, nold = 0; int worst = 0, worst_old = 0;
            for (int cr = 0; cr < 256; cr++) {
                for (uint32_t y = 0; y < h; y++) for (uint32_t k = 0; k < 256; k++) { yb[y * w + 2 * k] = yb[y * w + 2 * k + 1] = (uint8_t)y; cb[y * w + 2 * k] = (uint8_t)k; cb[y * w + 2 * k + 1] = (uint8_t)cr; }
                assert(lagfx_p422_convert_rows(&c, LAGFX_P422_CHROMA_NEAREST, w, h, yb, w, cb, w, false, o, (size_t)w * 4u));
                assert(lagfx_p422_convert_rgba8(&c, w, h, yb, cb, false, o_old));
                for (uint32_t y = 0; y < h; y++) for (uint32_t k = 0; k < 256; k++) {
                    int ref[3]; ref_rgb(m709, 0, (int)y, (int)k, cr, ref);
                    const uint8_t *q = o + ((size_t)y * w + 2 * k) * 4u, *q1 = q + 4, *qo = o_old + ((size_t)y * w + 2 * k) * 4u;
                    assert(!memcmp(q, q1, 4));
                    for (int ch = 0; ch < 3; ch++) {
                        const int d = abs((int)q[ch] - ref[ch]), d2 = abs((int)q[ch] - (int)qo[ch]);
                        n1 += d != 0; nold += d2 != 0;
                        if (d > worst) worst = d;
                        if (d2 > worst_old) worst_old = d2;
                    }
                }
            }
            assert(worst <= 1 && worst_old <= 1);
            printf("PASS: all 16777216 (Y, Cb, Cr) %s full: max diff to the textbook reference %d (%ld of 50331648 channel values differ by 1); to lagfx_p422_convert_rgba8 %d (%ld differ)\n", m709 ? "BT.709" : "BT.601", worst, n1, worst_old, nold);
        }
        free(yb); free(cb); free(o); free(o_old);
    }

    /* refusals */
    { uint8_t a[8] = {0}, b[8] = {0}, o[32]; const lagfx_p422_csc_t c = { LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL };
      assert(!lagfx_p422_convert_rows(&c, 0, 0, 1, a, 4, b, 4, false, o, 16) && !lagfx_p422_convert_rows(&c, 0, 4, 0, a, 4, b, 4, false, o, 16));
      assert(!lagfx_p422_convert_rows(&c, 0, 4, 1, NULL, 4, b, 4, false, o, 16) && !lagfx_p422_convert_rows(&c, 0, 4, 1, a, 4, NULL, 4, false, o, 16) && !lagfx_p422_convert_rows(&c, 0, 4, 1, a, 4, b, 4, false, NULL, 16));
      assert(!lagfx_p422_convert_rows(&c, 0, 4, 1, a, 3, b, 4, false, o, 16) && !lagfx_p422_convert_rows(&c, 0, 4, 1, a, 4, b, 3, false, o, 16) && !lagfx_p422_convert_rows(&c, 0, 4, 1, a, 4, b, 4, false, o, 15));
      assert(!lagfx_p422_convert_rows(&c, 0, 3, 1, a, 3, b, 3, false, o, 12));   /* odd width 3 needs 2 chroma samples = 4 bytes */
      assert(lagfx_p422_convert_rows(NULL, 0, 3, 1, a, 3, b, 4, false, o, 12)); }   /* NULL csc = BT.601 full */
    puts("PASS: zero size / NULL / short strides refused");

    /* env selectors: read at every call, anything unknown = the default */
    unsetenv("LAGFX_422F_RGB541"); unsetenv("LAGFX_422F_CHROMA");
    assert(!lagfx_p422_rgb541_enabled() && lagfx_p422_chroma_from_env() == LAGFX_P422_CHROMA_NEAREST);
    setenv("LAGFX_422F_RGB541", "1", 1); assert(lagfx_p422_rgb541_enabled());
    setenv("LAGFX_422F_RGB541", "0", 1); assert(!lagfx_p422_rgb541_enabled());
    setenv("LAGFX_422F_RGB541", "yes", 1); assert(!lagfx_p422_rgb541_enabled());
    setenv("LAGFX_422F_CHROMA", "linear", 1); assert(lagfx_p422_chroma_from_env() == LAGFX_P422_CHROMA_LINEAR);
    setenv("LAGFX_422F_CHROMA", "bicubic", 1); assert(lagfx_p422_chroma_from_env() == LAGFX_P422_CHROMA_NEAREST);
    unsetenv("LAGFX_422F_RGB541"); unsetenv("LAGFX_422F_CHROMA");
    unsetenv("LAGFX_422F_MATRIX"); unsetenv("LAGFX_422F_RANGE");
    { const lagfx_p422_csc_t c = lagfx_p422_csc_from_env(); assert(c.matrix == LAGFX_P422_BT601 && c.range == LAGFX_P422_RANGE_FULL); }
    puts("PASS: LAGFX_422F_RGB541 (only \"1\" enables) / LAGFX_422F_CHROMA (nearest unless \"linear\"); default CSC = BT.601 full");

    /* 3840x2160: time of the conversion alone (tight planes -> BGRA), best and mean of 5; printed, bounded only very generously */
    {
        const uint32_t w = 3840, h = 2160;
        uint8_t *yb = malloc((size_t)w * h), *cb = malloc((size_t)w * h), *o = malloc((size_t)w * h * 4u);
        assert(yb && cb && o);
        for (size_t i = 0; i < (size_t)w * h; i++) yb[i] = rnd(), cb[i] = rnd();
        for (int lin = 0; lin < 2; lin++) {
            const lagfx_p422_csc_t c = { LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL };
            double best = 1e9, sum = 0;
            for (int i = 0; i < 5; i++) { const double t0 = now_ms(); assert(lagfx_p422_convert_rows(&c, lin ? LAGFX_P422_CHROMA_LINEAR : LAGFX_P422_CHROMA_NEAREST, w, h, yb, w, cb, w, true, o, (size_t)w * 4u)); const double t = now_ms() - t0; sum += t; if (t < best) best = t; }
            const double t0 = now_ms(); assert(lagfx_p422_convert_rgba8(&c, w, h, yb, cb, true, o)); const double told = now_ms() - t0;
            printf("TIMING: 3840x2160 '422f' -> BGRA8, chroma %s: best %.2f ms, mean %.2f ms (5 runs, this host, one thread); the older per-pixel float lagfx_p422_convert_rgba8: %.2f ms\n", lin ? "linear" : "nearest", best, sum / 5.0, told);
            assert(best < 5000.0);
        }
        free(yb); free(cb); free(o);
    }
    puts("PASS: planar422 rgb541 conversion");
    return 0;
}
