/* Metal pixel format 541 (RGB8_422_2P) over a '422f' surface: INDEPENDENT expected values for the opt-in materialisation (LAGFX_422F_RGB541=1, default OFF), host only, no Vulkan.
 *
 * What a guest kernel does with a 541 texture (AIR re-read, docs/s26-vtmts-margin-and-skip-tex.md section 3): VTMTSComputeFunction samples a texture2d<half> (one half4 per pixel),
 * forms v = (s.g, s.b - 0.5, s.r - 0.5) and applies the FULL-RANGE BT.601 dots (1,0,1.4023) (1,-.3438,-.7139) (1,1.7725,0): R = v0 + 1.4023 v2, G = v0 - .3438 v1 - .7139 v2, B = v0 + 1.7725 v1,
 * packed with unorm rounding. So the KERNEL does the YCbCr -> RGB conversion itself and expects (r, g, b) = (Cr, Y, Cb) from the sample (the channel layout of the public GBGR422
 * format: green = luma, blue = Cb, red = Cr). The opt-in path instead materialises CONVERTED RGB (planar422.h ASSUMPTION "a sample of 541 is RGB"). This file models both:
 *   hypothesis R (raw):          sample(x) = (Cr, Y, Cb) / 255               [inferred from the kernel's own math; NOT verified against a device]
 *   hypothesis M (materialised): sample(x) = lagfx_p422_convert_rows(...)    [what the opt-in path really stores in its B8G8R8A8 image, read through the real function]
 * and what the kernel makes of each, for black / white / grey, and for the four sampler address modes at the plane edge. Nothing here is a Metal oracle.
 * The checks that pass assert FACTS OF THE MODEL (including that the two hypotheses DISAGREE on black and white: the opt-in path is not consistent with the kernel under R).
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "vulkan/surface_writeback.h"
#include "vulkan/planar422.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

/* ---- the independent model ---- */
static float half_q(float x) {   /* round to the nearest IEEE half (normal range only: the model never leaves it except 0) */
    if (x == 0.0f) return 0.0f;
    int e; float m = frexpf(fabsf(x), &e);
    m = roundf(m * 2048.0f) / 2048.0f;
    return copysignf(ldexpf(m, e), x);
}
typedef struct { float r, g, b; } smp_t;   /* what texture2d<half>::sample returns (alpha unused by the kernel) */
typedef struct { int r, g, b; } rgb_t;
static rgb_t kernel_vtmts(smp_t s) {   /* the AIR of VTMTSComputeFunction: v = (g, b - .5, r - .5), BT.601 full range dots, unorm8 pack */
    const float v0 = half_q(s.g), v1 = half_q(half_q(s.b) - 0.5f), v2 = half_q(half_q(s.r) - 0.5f);
    const float c[3] = { v0 + 1.4023f * v2, v0 - 0.3438f * v1 - 0.7139f * v2, v0 + 1.7725f * v1 };
    rgb_t o; int *p[3] = { &o.r, &o.g, &o.b };
    for (int i = 0; i < 3; i++) { float q = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i]; *p[i] = (int)(q * 255.0f + 0.5f); }
    return o;
}
static smp_t sample_raw(int y, int cb, int cr) { return (smp_t){ cr / 255.0f, y / 255.0f, cb / 255.0f }; }
static int clamp8(double v) { v = floor(v + 0.5); return v < 0 ? 0 : v > 255 ? 255 : (int)v; }
static rgb_t textbook601(int y, int cb, int cr) { return (rgb_t){ clamp8(y + 1.402 * (cr - 128)), clamp8(y - 0.344136 * (cb - 128) - 0.714136 * (cr - 128)), clamp8(y + 1.772 * (cb - 128)) }; }
/* the opt-in path for ONE pixel pair: a 2x1 surface, the REAL lagfx_p422_convert_rows with the env defaults (BT.601 full, nearest, BGRA bytes) */
static smp_t sample_materialised(int y, int cb, int cr) {
    uint8_t Y[2] = { (uint8_t)y, (uint8_t)y }, C[2] = { (uint8_t)cb, (uint8_t)cr }, out[8];
    const lagfx_p422_csc_t c = { LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL };
    if (!lagfx_p422_convert_rows(&c, LAGFX_P422_CHROMA_NEAREST, 2, 1, Y, 2, C, 2, true, out, 8)) { g_fail++; return (smp_t){ -1, -1, -1 }; }
    return (smp_t){ out[2] / 255.0f, out[1] / 255.0f, out[0] / 255.0f };   /* B8G8R8A8_UNORM image: bytes B G R A -> r = byte 2 */
}
static int near3(rgb_t a, int r, int g, int b, int tol) { return abs(a.r - r) <= tol && abs(a.g - g) <= tol && abs(a.b - b) <= tol; }
static void put_le32(uint8_t *d, size_t o, uint32_t v) { for (int i = 0; i < 4; i++) d[o + i] = (uint8_t)(v >> (8 * i)); }
static void put_le64(uint8_t *d, size_t o, uint64_t v) { for (int i = 0; i < 8; i++) d[o + i] = (uint8_t)(v >> (8 * i)); }

/* ---- guest memory: a flat byte array ---- */
static uint8_t g_mem[4096];
static bool rw(void *ctx, uint64_t off, uint64_t len, void *buf, bool to_guest) { (void)ctx; if (off + len > sizeof g_mem) return false; if (to_guest) memcpy(g_mem + off, buf, len); else memcpy(buf, g_mem + off, len); return true; }

int main(void) {
    unsetenv("LAGFX_422F_RGB541"); unsetenv("LAGFX_422F_MATRIX"); unsetenv("LAGFX_422F_RANGE"); unsetenv("LAGFX_422F_CHROMA"); unsetenv("LAGFX_422F_LAYOUT"); unsetenv("LAGFX_422F_CBCR_OFFSET");
    CHECK(!lagfx_p422_rgb541_enabled(), "the opt-in must be OFF when LAGFX_422F_RGB541 is unset (default unchanged)");
    setenv("LAGFX_422F_RGB541", "0", 1); CHECK(!lagfx_p422_rgb541_enabled(), "LAGFX_422F_RGB541=0 is off");
    unsetenv("LAGFX_422F_RGB541");

    /* 1. what the guest descriptor says: the device's surface descriptor of mapping 1 (log: first32 'bd 38 0e 00 66 32 32 34 ..., alloc 0x080000 at +0x18'; texture description row=512, first=0).
     *    Field positions are the ones lagfx_guest_surface_decode_422f_plane reads: +0 page list | 1, +4 fourcc, +0x18 alloc, +0x20 w, +0x28 h, +0x30 row, +0x60 first. */
    uint8_t d[0x64]; memset(d, 0, sizeof d);
    put_le32(d, 0, 0x000e38bdu); put_le32(d, 4, LAGFX_P422_FOURCC); put_le64(d, 0x18, 524288); put_le64(d, 0x20, 512); put_le64(d, 0x28, 512); put_le64(d, 0x30, 512); put_le32(d, 0x60, 0);
    lagfx_guest_surface_t gy, gc;
    CHECK(lagfx_guest_surface_decode_422f_plane(d, sizeof d, 1, &gy) == LAGFX_OK && lagfx_guest_surface_decode_422f_plane(d, sizeof d, 2, &gc) == LAGFX_OK, "the device-shaped descriptor decodes");
    CHECK(gy.width == 512 && gy.height == 512 && gy.bpp == 1 && gy.first_offset == 0 && gy.row_bytes == 512, "Y plane: 512x512, 1 B, offset 0, row 512 (got %ux%u bpp %u off %u row %llu)", gy.width, gy.height, gy.bpp, gy.first_offset, (unsigned long long)gy.row_bytes);
    CHECK(gc.width == 256 && gc.height == 512 && gc.bpp == 2 && gc.first_offset == 262144 && gc.row_bytes == 512, "CbCr plane: 256x512 samples, 2 B, offset 262144 (= Y packed), row 512 (got %ux%u bpp %u off %u row %llu)", gc.width, gc.height, gc.bpp, gc.first_offset, (unsigned long long)gc.row_bytes);
    /* the descriptor bytes between +0x38 and +0x5f are NOT interpreted (row is a u64 at +0x30): filling them with noise must not move the planes (so a real plane-offset field there would be IGNORED by the host: unknown) */
    uint8_t dn[0x64]; memcpy(dn, d, sizeof d); for (int i = 0x38; i < 0x60; i++) dn[i] = (uint8_t)(0x5a + i * 7);
    lagfx_guest_surface_t gy2, gc2;
    CHECK(lagfx_guest_surface_decode_422f_plane(dn, sizeof dn, 1, &gy2) == LAGFX_OK && lagfx_guest_surface_decode_422f_plane(dn, sizeof dn, 2, &gc2) == LAGFX_OK && gc2.first_offset == gc.first_offset && gy2.first_offset == gy.first_offset,
          "bytes +0x38..+0x5f do not influence the decoded layout (the plane-offset field, if any, is not read)");

    /* 2. a tiny synthetic 8x4 surface (row 8, alloc 64: Y bytes 0..31, CbCr bytes 32..63, the layout the 512x512 surface fits): byte-exact placement, then the opt-in conversion of it */
    static const int T[8][3] = { {0,128,128}, {0,0,0}, {255,128,128}, {128,128,128}, {76,85,255}, {16,128,128}, {235,128,128}, {255,255,255} };   /* (Y, Cb, Cr): black, Y0 Cb0 Cr0, white, grey, red, video black, video white, all-255 */
    memset(g_mem, 0xEE, sizeof g_mem);
    for (int row = 0; row < 4; row++) for (int k = 0; k < 4; k++) {   /* 4 pixel pairs per row; pair k of row 0 / 1 = T[k] / T[k+4]; rows 2, 3 repeat */
        const int *t = T[(row & 1) * 4 + k];
        g_mem[row * 8 + 2 * k] = g_mem[row * 8 + 2 * k + 1] = (uint8_t)t[0];                 /* Y plane: byte row * 8 + x */
        g_mem[32 + row * 8 + 2 * k] = (uint8_t)t[1]; g_mem[32 + row * 8 + 2 * k + 1] = (uint8_t)t[2];   /* CbCr plane: byte 32 + row * 8 + 2 * (x / 2), Cb then Cr */
    }
    lagfx_p422_layout_t lay;
    CHECK(lagfx_p422_layout_build(LAGFX_P422_LAYOUT_CONSISTENT, 8, 4, 0, 8, 64, &lay) && lay.y_off == 0 && lay.c_off == 32 && lay.c_pitch == 8, "consistent layout of 8x4 / row 8 / alloc 64: Y at 0, CbCr at 32");
    uint8_t ty[8 * 4], tc[8 * 4], px[8 * 4 * 4];
    CHECK(lagfx_p422_xfer_plane(rw, NULL, &lay, LAGFX_P422_Y, ty, false) && lagfx_p422_xfer_plane(rw, NULL, &lay, LAGFX_P422_CBCR, tc, false), "planes read");
    const lagfx_p422_csc_t csc = { LAGFX_P422_BT601, LAGFX_P422_RANGE_FULL };
    CHECK(lagfx_p422_convert_rows(&csc, LAGFX_P422_CHROMA_NEAREST, 8, 4, ty, 8, tc, 8, true, px, 32), "convert");
    int worst = 0;
    for (int row = 0; row < 4; row++) for (int x = 0; x < 8; x++) {
        const int *t = T[(row & 1) * 4 + x / 2]; const rgb_t e = textbook601(t[0], t[1], t[2]); const uint8_t *o = &px[(row * 8 + x) * 4];   /* B G R A */
        const int dr = abs(o[2] - e.r), dg = abs(o[1] - e.g), db = abs(o[0] - e.b); if (dr > worst) worst = dr; if (dg > worst) worst = dg; if (db > worst) worst = db;
        CHECK(o[3] == 255, "alpha 255 at (%d,%d)", x, row);
    }
    CHECK(worst <= 1, "opt-in conversion of the synthetic surface vs the textbook BT.601 full-range formula: worst channel difference %d (want <= 1)", worst);
    CHECK(px[0] == 0 && px[1] == 0 && px[2] == 0, "Y=0, Cb=Cr=0x80 materialises to RGB(0,0,0) (got %u,%u,%u)", px[2], px[1], px[0]);
    CHECK(px[(0 * 8 + 2) * 4 + 2] == 0 && px[(0 * 8 + 2) * 4 + 1] == 135 && px[(0 * 8 + 2) * 4 + 0] == 0, "Y=0, Cb=Cr=0 materialises to RGB(0,135,0) (got %u,%u,%u)", px[(0 * 8 + 2) * 4 + 2], px[(0 * 8 + 2) * 4 + 1], px[(0 * 8 + 2) * 4 + 0]);
    /* the placement assumption is what the bytes mean: swap Cb and Cr in memory -> the red primitive changes (sensitivity of the model to the channel order, documented, not a claim about the guest) */
    { uint8_t sw[8 * 4]; memcpy(sw, tc, sizeof sw); for (int i = 0; i < 32; i += 2) { uint8_t t = sw[i]; sw[i] = sw[i + 1]; sw[i + 1] = t; }
      uint8_t p2[8 * 4 * 4]; lagfx_p422_convert_rows(&csc, LAGFX_P422_CHROMA_NEAREST, 8, 4, ty, 8, sw, 8, true, p2, 32);
      CHECK(memcmp(px + (1 * 8 + 0) * 4, p2 + (1 * 8 + 0) * 4, 4) != 0, "a Cb/Cr swap in memory changes the red pixel (the interleave order Cb,Cr is an assumption that decides the colour)"); }

    /* 3. what the KERNEL makes of a sample, under hypothesis R (raw) and M (materialised): the table */
    printf("INFO: texel (Y,Cb,Cr) -> kernel RGB under R (sample = Cr,Y,Cb raw)  |  under M (sample = opt-in RGB)\n");
    rgb_t kr[8], km[8];
    for (int i = 0; i < 8; i++) {
        kr[i] = kernel_vtmts(sample_raw(T[i][0], T[i][1], T[i][2])); km[i] = kernel_vtmts(sample_materialised(T[i][0], T[i][1], T[i][2]));
        printf("INFO: (%3d,%3d,%3d) -> R:(%3d,%3d,%3d)  M:(%3d,%3d,%3d)   textbook:(%3d,%3d,%3d)\n", T[i][0], T[i][1], T[i][2], kr[i].r, kr[i].g, kr[i].b, km[i].r, km[i].g, km[i].b,
               textbook601(T[i][0], T[i][1], T[i][2]).r, textbook601(T[i][0], T[i][1], T[i][2]).g, textbook601(T[i][0], T[i][1], T[i][2]).b);
        const rgb_t tb = textbook601(T[i][0], T[i][1], T[i][2]);
        CHECK(near3(kr[i], tb.r, tb.g, tb.b, 2), "under R the kernel reproduces the textbook conversion of row %d (the kernel IS a full-range BT.601 converter): got %d,%d,%d want %d,%d,%d", i, kr[i].r, kr[i].g, kr[i].b, tb.r, tb.g, tb.b);
    }
    CHECK(near3(kr[0], 0, 0, 0, 1), "R: black (0,128,128) -> kernel RGB ~(0,0,0) (+-1: 128/255 - 0.5 = 0.002 x 1.77 x 255 = 0.9 rounds to B=1): got %d,%d,%d", kr[0].r, kr[0].g, kr[0].b);
    CHECK(near3(kr[1], 0, 135, 0, 1), "R: (0,0,0) -> kernel RGB (0,135,0) (the S26 green): got %d,%d,%d", kr[1].r, kr[1].g, kr[1].b);
    CHECK(near3(km[0], 0, 135, 0, 1), "M: materialised black RGB(0,0,0) goes through the kernel's second conversion -> (0,135,0), GREEN: got %d,%d,%d", km[0].r, km[0].g, km[0].b);
    CHECK(near3(km[2], 255, 120, 255, 1), "M: materialised white RGB(255,255,255) -> kernel (255,120,255), MAGENTA: got %d,%d,%d", km[2].r, km[2].g, km[2].b);
    CHECK(near3(kr[2], 255, 255, 255, 1), "R: white (255,128,128) -> kernel (255,255,255): got %d,%d,%d", kr[2].r, kr[2].g, kr[2].b);
    CHECK(abs(km[3].r - kr[3].r) <= 2 && abs(km[3].g - kr[3].g) <= 2 && abs(km[3].b - kr[3].b) <= 2, "R and M agree on mid grey (+-2): R %d,%d,%d M %d,%d,%d", kr[3].r, kr[3].g, kr[3].b, km[3].r, km[3].g, km[3].b);
    CHECK(abs(km[0].g - kr[0].g) > 100 && abs(km[2].g - kr[2].g) > 100, "R and M DISAGREE by > 100 on black and white: the opt-in path is NOT consistent with the kernel under hypothesis R");

    /* 4. sampler address modes at the plane edge: the value a sample OUTSIDE [0,1) returns, and what the kernel makes of it. Source content: black video (Y=0, Cb=Cr=0x80) and white (255,128,128).
     *    Metal: clamp_to_edge -> the edge texel; clamp_to_zero -> (0,0,0,0) (alpha 1 for alpha-less formats: only rgb matters here); clamp-to-border-colour -> the border colour
     *    (transparent / opaque black rgb 0, opaque white rgb 1). Vulkan side (src/vulkan/sampler_map.c): clamp_to_zero -> CLAMP_TO_BORDER + transparent black. rgb is what the kernel reads. */
    struct { const char *mode; float v; int edge; } modes[] = { { "clamp_to_edge", -1, 1 }, { "clamp_to_zero", 0, 0 }, { "border transparent black", 0, 0 }, { "border opaque black", 0, 0 }, { "border opaque white", 1, 0 } };
    printf("INFO: out-of-range sample by address mode (source = black video 0,128,128 | white 255,128,128), kernel RGB under R and under M\n");
    for (unsigned m = 0; m < sizeof modes / sizeof modes[0]; m++) for (int src = 0; src < 2; src++) {
        const int y = src ? 255 : 0, cb = 128, cr = 128;
        smp_t sr = modes[m].edge ? sample_raw(y, cb, cr) : (smp_t){ modes[m].v, modes[m].v, modes[m].v };
        smp_t sm = modes[m].edge ? sample_materialised(y, cb, cr) : (smp_t){ modes[m].v, modes[m].v, modes[m].v };
        const rgb_t a = kernel_vtmts(sr), b = kernel_vtmts(sm);
        printf("INFO: %-26s src=%s  sample R=(%.3f,%.3f,%.3f) M=(%.3f,%.3f,%.3f) -> kernel R:(%3d,%3d,%3d) M:(%3d,%3d,%3d)\n", modes[m].mode, src ? "white" : "black", sr.r, sr.g, sr.b, sm.r, sm.g, sm.b, a.r, a.g, a.b, b.r, b.g, b.b);
        if (m == 0 && src == 0) CHECK(near3(a, 0, 0, 0, 1) && near3(b, 0, 135, 0, 1), "clamp_to_edge, black: R -> black (+-1), M -> green");
        if (m == 0 && src == 1) CHECK(near3(a, 255, 255, 255, 1) && near3(b, 255, 120, 255, 1), "clamp_to_edge, white: R -> white, M -> magenta");
        if (m >= 1 && m <= 3) CHECK(near3(a, 0, 135, 0, 1) && near3(b, 0, 135, 0, 1), "%s: out-of-range rgb 0 -> kernel (0,135,0) green under BOTH hypotheses", modes[m].mode);
        if (m == 4) CHECK(near3(a, 255, 120, 255, 1) && near3(b, 255, 120, 255, 1), "border opaque white: rgb 1 -> kernel (255,120,255) under BOTH hypotheses");
    }
    if (g_fail) { printf("FAILED: %d check(s)\n", g_fail); return 1; }
    puts("OK: planar422-541-expected (model: opt-in conversion correct vs textbook; kernel(M) != kernel(R) on black / white; zero / black border -> (0,135,0))");
    return 0;
}
