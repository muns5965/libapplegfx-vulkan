/* '422f' surface planes as guest-surface transfers (CPU only): lagfx_guest_surface_decode_422f_plane + lagfx_guest_surface_xfer on a page-shuffled guest surface. The reference
 * layout (Y plane, CbCr plane right after it with the same pitch) is the ASSUMED one of surface_writeback.h; what is checked is that the decoder, the plane geometry and the
 * transfer agree with it, that the two planes are independent, that row padding is never touched, and that shapes which do not fit are refused.
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "vulkan/surface_writeback.h"
#include "vulkan/planar422.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *g_mem; static uint64_t g_sz;
static bool rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; if (g + l > g_sz) return false; memcpy(d, g_mem + g, l); return true; }
static bool wr(void *o, uint64_t g, uint64_t l, const void *s) { (void)o; if (g + l > g_sz) return false; memcpy(g_mem + g, s, l); return true; }
#define LIST_GPA 0x10000ull
#define PAGES_GPA 0x100000ull
static uint64_t page_gpa(uint32_t i, uint32_t np) { return PAGES_GPA + (uint64_t)(((uint64_t)i * 7919ull) % np) * 16384ull; }
static void mkdesc(uint8_t *d, uint32_t fourcc, uint32_t w, uint32_t h, uint64_t row, uint64_t alloc, uint32_t first) {
    memset(d, 0, LAGFX_SURF_DESC_BYTES);
    uint32_t l = (uint32_t)(LIST_GPA >> 12) | 1u; memcpy(d, &l, 4); memcpy(d + 4, &fourcc, 4);
    memcpy(d + 0x18, &alloc, 8); uint64_t v = w; memcpy(d + 0x20, &v, 8); v = h; memcpy(d + 0x28, &v, 8); memcpy(d + 0x30, &row, 8); memcpy(d + 0x60, &first, 4);
}
static uint8_t *sb(uint32_t np, uint64_t off) { return g_mem + page_gpa((uint32_t)(off >> 14), np) + (off & 0x3fff); }

static void run(uint32_t w, uint32_t h, uint64_t row, uint32_t first) {
    const uint32_t cw = (w + 1u) / 2u;
    const uint64_t alloc = row * h * 2u;   /* Y rows then CbCr rows, same pitch */
    const uint64_t length = (alloc + first + 0x3fffull) & ~0x3fffull;
    const uint32_t np = (uint32_t)(length >> 14);
    g_sz = PAGES_GPA + (uint64_t)np * 16384ull; g_mem = malloc(g_sz); assert(g_mem);
    memset(g_mem, 0xEE, g_sz);
    uint32_t *list = (uint32_t *)(g_mem + LIST_GPA);
    for (uint32_t i = 0; i < np; i++) list[i] = (uint32_t)(page_gpa(i, np) >> 12) | 1u;
    uint8_t d[LAGFX_SURF_DESC_BYTES]; mkdesc(d, LAGFX_FOURCC_422F, w, h, row, alloc, first);
    lagfx_guest_surface_t y, c;
    assert(lagfx_guest_surface_decode_422f_plane(d, sizeof d, 1, &y) == LAGFX_OK && lagfx_guest_surface_decode_422f_plane(d, sizeof d, 2, &c) == LAGFX_OK);
    assert(y.plane == 1 && y.bpp == 1 && y.width == w && y.height == h && y.first_offset == first && y.row_bytes == row);
    assert(c.plane == 2 && c.bpp == 2 && c.width == cw && c.height == h && c.first_offset == first + row * h && c.row_bytes == row && c.fourcc == LAGFX_FOURCC_422F);
    /* the whole-surface decoders still refuse it (it is not BGRA / RGhA) */
    lagfx_guest_surface_t whole;
    assert(lagfx_guest_surface_decode_any(d, sizeof d, &whole) != LAGFX_OK);
    /* guest content, written through the reference layout */
    const uint64_t yo = first, co = first + row * h;
    for (uint32_t r = 0; r < h; r++) {
        for (uint32_t x = 0; x < w; x++) *sb(np, yo + r * row + x) = (uint8_t)(x * 7 + r * 3 + 1);
        for (uint32_t x = 0; x < cw; x++) { *sb(np, co + r * row + 2u * x) = (uint8_t)(x * 5 + r + 100); *sb(np, co + r * row + 2u * x + 1) = (uint8_t)(x + r * 11 + 50); }
    }
    uint8_t *yb = calloc(w, h), *cb = calloc(2u * cw, h);
    lagfx_shell_callbacks_t sh; memset(&sh, 0, sizeof sh); sh.read_memory = rd; sh.write_memory = wr;
    lagfx_guest_surface_xfer_stats_t st; memset(&st, 0, sizeof st);
    assert(lagfx_guest_surface_xfer(&sh, &y, yb, w, h, w, false, &st) == LAGFX_OK && st.pages_skipped == 0);
    assert(lagfx_guest_surface_xfer(&sh, &c, cb, cw, h, 2u * cw, false, &st) == LAGFX_OK && st.pages_skipped == 0);
    for (uint32_t r = 0; r < h; r++) {
        for (uint32_t x = 0; x < w; x++) assert(yb[(size_t)r * w + x] == (uint8_t)(x * 7 + r * 3 + 1));
        for (uint32_t x = 0; x < cw; x++) { assert(cb[(size_t)r * 2u * cw + 2u * x] == (uint8_t)(x * 5 + r + 100)); assert(cb[(size_t)r * 2u * cw + 2u * x + 1] == (uint8_t)(x + r * 11 + 50)); }
    }
    /* GPU -> guest of the Y plane only: Y bytes change, CbCr and every row's padding are untouched */
    for (size_t i = 0; i < (size_t)w * h; i++) yb[i] ^= 0xff;
    assert(lagfx_guest_surface_xfer(&sh, &y, yb, w, h, w, true, &st) == LAGFX_OK);
    for (uint32_t r = 0; r < h; r++) {
        for (uint32_t x = 0; x < w; x++) assert(*sb(np, yo + r * row + x) == (uint8_t)((x * 7 + r * 3 + 1) ^ 0xff));
        for (uint32_t x = 0; x < cw; x++) assert(*sb(np, co + r * row + 2u * x) == (uint8_t)(x * 5 + r + 100));
        if (row > w) assert(*sb(np, yo + r * row + w) == 0xEE);
        if (row > 2u * cw) assert(*sb(np, co + r * row + 2u * cw) == 0xEE);
    }
    /* R8 / RG8 with a PADDED buffer stride (the staging row pitch differs from the payload width): reads land at buffer row * stride, the pad bytes of the buffer are untouched,
     * and a write-back from the padded buffer reproduces the guest bytes exactly */
    {
        const size_t ys = (size_t)w + 13u, cs = 2u * cw + 7u;
        uint8_t *yp = malloc(ys * h), *cp = malloc(cs * h); assert(yp && cp); memset(yp, 0x77, ys * h); memset(cp, 0x66, cs * h);
        assert(lagfx_guest_surface_xfer(&sh, &y, yp, w, h, ys, false, &st) == LAGFX_OK && lagfx_guest_surface_xfer(&sh, &c, cp, cw, h, cs, false, &st) == LAGFX_OK);
        for (uint32_t r = 0; r < h; r++) {
            for (uint32_t x = 0; x < w; x++) assert(yp[r * ys + x] == (uint8_t)(((x * 7 + r * 3 + 1) ^ 0xff) & 0xff));   /* Y was inverted by the write above */
            for (size_t x = w; x < ys; x++) assert(yp[r * ys + x] == 0x77);
            for (uint32_t x = 0; x < cw; x++) { assert(cp[r * cs + 2u * x] == (uint8_t)(x * 5 + r + 100)); assert(cp[r * cs + 2u * x + 1] == (uint8_t)(x + r * 11 + 50)); }
            for (size_t x = 2u * cw; x < cs; x++) assert(cp[r * cs + x] == 0x66);
        }
        for (uint32_t r = 0; r < h; r++) for (uint32_t x = 0; x < cw; x++) cp[r * cs + 2u * x] ^= 0x5a;
        assert(lagfx_guest_surface_xfer(&sh, &c, cp, cw, h, cs, true, &st) == LAGFX_OK);
        for (uint32_t r = 0; r < h; r++) for (uint32_t x = 0; x < cw; x++) {
            assert(*sb(np, co + r * row + 2u * x) == (uint8_t)((x * 5 + r + 100) ^ 0x5a)); assert(*sb(np, co + r * row + 2u * x + 1) == (uint8_t)(x + r * 11 + 50)); }
        assert(lagfx_guest_surface_xfer(&sh, &c, cp, cw, h, 2u * cw - 1u, false, &st) != LAGFX_OK);   /* stride below the payload width is refused */
        free(yp); free(cp);
    }
    printf("ok: 422f %ux%u row %llu first %u (%u pages)\n", w, h, (unsigned long long)row, first, np);
    free(yb); free(cb); free(g_mem);
}

int main(void) {
    run(512, 512, 512, 0);        /* the S8 log's surface: 512x512, row 512, alloc 524288 */
    run(7, 5, 16, 0x40);          /* odd width, padded rows, a first-page offset */
    run(1920, 1080, 2048, 0x100);
    /* CbCr plane offset hypotheses (planar422.h): the S8 surface cannot discriminate (every candidate coincides), 1280x720 can */
    {
        uint32_t m = 0; uint64_t o;
        o = lagfx_p422_cbcr_offset(LAGFX_P422_CBCR_PACKED, 0, 512, 512, 512, 524288, &m);
        assert(o == 262144 && m == 7u);                                        /* 512x512: packed = align4k = align16k, all end exactly at the surface end */
        assert(lagfx_p422_cbcr_offset(LAGFX_P422_CBCR_EXACT, 0, 512, 512, 512, 524288, NULL) == 262144);
        /* 1280x720, row 1280: Y = 921600 (4 KiB multiple, not a 16 KiB one) */
        assert(lagfx_p422_cbcr_offset(LAGFX_P422_CBCR_PACKED, 0, 1280, 1280, 720, 1843200, &m) == 921600 && m == 3u);   /* packed + align4k fit exactly, align16k (933888) does not */
        assert(lagfx_p422_cbcr_offset(LAGFX_P422_CBCR_PACKED, 0, 1280, 1280, 720, 1855488, &m) == 921600 && m == 4u);   /* a 16 KiB-aligned surface end: only align16k is exact */
        assert(lagfx_p422_cbcr_offset(LAGFX_P422_CBCR_EXACT, 0, 1280, 1280, 720, 1855488, NULL) == 933888);              /* exact picks it; packed stays the default */
        assert(lagfx_p422_cbcr_offset(LAGFX_P422_CBCR_ALIGN16K, 0, 1280, 1280, 720, 1843200, NULL) == 933888);
        assert(lagfx_p422_cbcr_offset(LAGFX_P422_CBCR_EXACT, 0, 1280, 1280, 720, 999, NULL) == 921600);                   /* nothing fits exactly: packed */
        /* through the descriptor decoder: default unchanged, env selects, a plane that does not fit is still refused */
        uint8_t d2[LAGFX_SURF_DESC_BYTES]; lagfx_guest_surface_t c2;
        unsetenv("LAGFX_422F_CBCR_OFFSET");
        mkdesc(d2, LAGFX_FOURCC_422F, 1280, 720, 1280, 1855488, 0);
        assert(lagfx_guest_surface_decode_422f_plane(d2, sizeof d2, 2, &c2) == LAGFX_OK && c2.first_offset == 921600);
        setenv("LAGFX_422F_CBCR_OFFSET", "exact", 1);
        assert(lagfx_guest_surface_decode_422f_plane(d2, sizeof d2, 2, &c2) == LAGFX_OK && c2.first_offset == 933888);
        setenv("LAGFX_422F_CBCR_OFFSET", "align16k", 1);
        mkdesc(d2, LAGFX_FOURCC_422F, 1280, 720, 1280, 1843200, 0);       /* alloc too small for the aligned CbCr plane: refused, not clipped */
        assert(lagfx_guest_surface_decode_422f_plane(d2, sizeof d2, 2, &c2) != LAGFX_OK);
        unsetenv("LAGFX_422F_CBCR_OFFSET");
        puts("ok: CbCr offset candidates (512x512 cannot discriminate; 1280x720 can; default packed unchanged)");
    }
    /* refusals */
    uint8_t d[LAGFX_SURF_DESC_BYTES]; lagfx_guest_surface_t o;
    mkdesc(d, LAGFX_FOURCC_422F, 512, 512, 512, 524288 - 512, 0);     /* alloc one row short: the CbCr plane does not fit */
    assert(lagfx_guest_surface_decode_422f_plane(d, sizeof d, 2, &o) != LAGFX_OK);
    mkdesc(d, LAGFX_FOURCC_422F, 512, 512, 256, 524288, 0);           /* pitch below the payload row */
    assert(lagfx_guest_surface_decode_422f_plane(d, sizeof d, 1, &o) != LAGFX_OK);
    mkdesc(d, LAGFX_FOURCC_BGRA, 512, 512, 2048, 4u << 20, 0);        /* not a 422f surface */
    assert(lagfx_guest_surface_decode_422f_plane(d, sizeof d, 1, &o) != LAGFX_OK);
    mkdesc(d, LAGFX_FOURCC_422F, 512, 512, 512, 524288, 0);
    assert(lagfx_guest_surface_decode_422f_plane(d, sizeof d, 0, &o) != LAGFX_OK && lagfx_guest_surface_decode_422f_plane(d, sizeof d, 3, &o) != LAGFX_OK);
    assert(lagfx_guest_surface_fourcc(d, sizeof d) == LAGFX_FOURCC_422F && lagfx_guest_surface_fourcc(d, 8) == 0);
    puts("ok: refusals");
    return 0;
}
