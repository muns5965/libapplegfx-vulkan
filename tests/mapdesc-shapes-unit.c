/* Which guest surface descriptor shapes the mapped-texture decoder takes and which it refuses today (CPU only, no Vulkan). Table driven: every row names the shape, the
 * decoder entry point the mapped-texture path uses for it (lagfx_guest_surface_decode_any for a whole surface, ..._decode_422f_plane for a '422f' plane) and the expected
 * result. The refusals are the shapes behind mapped_unsupported site 0 (g7-mapdesc-undecoded); a refusal here is a DOCUMENTED limit, not an implemented format. The
 * only non-BGRA / RGhA shape with evidence in the repo is the S8-log '422f' surface (512x512, row 512, alloc 524288); its plane layout is the ASSUMED one.
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "vulkan/surface_writeback.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void mk(uint8_t *d, uint32_t list, uint32_t fourcc, uint64_t w, uint64_t h, uint64_t row, uint64_t alloc, uint32_t first) {
    memset(d, 0, LAGFX_SURF_DESC_BYTES);
    memcpy(d, &list, 4); memcpy(d + 4, &fourcc, 4); memcpy(d + 0x18, &alloc, 8); memcpy(d + 0x20, &w, 8); memcpy(d + 0x28, &h, 8); memcpy(d + 0x30, &row, 8); memcpy(d + 0x60, &first, 4);
}
typedef struct { const char *name; uint32_t list, fourcc; uint64_t w, h, row, alloc; uint32_t first; int plane; bool ok; } shape_t;   /* plane 0: decode_any; 1 / 2: the 422f plane decoder */
#define L 0x1001u   /* page list bit 0 set */
#define F_BGRA LAGFX_FOURCC_BGRA
#define F_RGHA LAGFX_FOURCC_RGHA
#define F_422F LAGFX_FOURCC_422F

int main(void) {
    static const shape_t t[] = {
        /* accepted whole surfaces */
        { "BGRA 64x80 padded row",                       L, F_BGRA, 64, 80, 320, 320 * 80, 0x100, 0, true },
        { "BGRA 4K tight",                               L, F_BGRA, 3840, 2160, 15360, 15360ull * 2160, 0, 0, true },
        { "RGhA 64x80 padded row",                       L, F_RGHA, 64, 80, 640, 640 * 80, 0x100, 0, true },
        /* accepted 422f planes (assumed contiguous layout) */
        { "422f Y   512x512 row 512 alloc 524288 (S8 log)", L, F_422F, 512, 512, 512, 524288, 0, 1, true },
        { "422f CbCr 512x512 row 512 alloc 524288 (S8 log)", L, F_422F, 512, 512, 512, 524288, 0, 2, true },
        { "422f CbCr odd width 7x5 row 16 first 0x40",   L, F_422F, 7, 5, 16, 160, 0x40, 2, true },
        { "422f Y 1080p row 2048",                       L, F_422F, 1920, 1080, 2048, 2048ull * 1080 * 2, 0x100, 1, true },
        /* refused: another fourcc (no layout evidence in the repo) */
        { "'420f' 4:2:0 bi-planar",          L, 0x34323066u, 512, 512, 512, 393216, 0, 0, false },
        { "'420v' video range",                          L, 0x34323076u, 512, 512, 512, 393216, 0, 0, false },
        { "'l10r' 10-bit RGB",                           L, 0x6c313072u, 64, 64, 256, 16384, 0, 0, false },
        { "'RGBA' byte order variant",         L, 0x52474241u, 64, 64, 256, 16384, 0, 0, false },
        { "'L008' 8-bit luma",                           L, 0x4c303038u, 64, 64, 64, 4096, 0, 0, false },
        /* refused: a 422f surface asked as a WHOLE texture (BGRA8 etc.), it is not a plane view */
        { "422f whole-surface request (decode_any)",     L, F_422F, 512, 512, 512, 524288, 0, 0, false },
        /* refused: the assumed 422f layout does not fit */
        { "422f alloc one row short for CbCr (Y request)", L, F_422F, 512, 512, 512, 524288 - 512, 0, 1, false },
        { "422f pitch below the Y payload row",          L, F_422F, 512, 512, 256, 524288, 0, 1, false },
        { "422f plane 0 / 3 are not planes",             L, F_422F, 512, 512, 512, 524288, 0, 3, false },
        { "422f alloc beyond 64 MiB",                    L, F_422F, 8192, 8192, 8192, 8192ull * 8192 * 2, 0, 1, false },
        /* refused: geometry / list bounds shared by every format */
        { "BGRA page-list bit clear",                    0x1000u, F_BGRA, 64, 80, 320, 320 * 80, 0, 0, false },
        { "BGRA width 0",                                L, F_BGRA, 0, 80, 320, 320 * 80, 0, 0, false },
        { "BGRA row below width * 4",                    L, F_BGRA, 64, 80, 255, 255 * 80, 0, 0, false },
        { "BGRA row above 0x10000",                      L, F_BGRA, 64, 80, 0x10010, 0x10010ull * 80, 0, 0, false },
        { "BGRA alloc leaves the last pixel outside the pages", L, F_BGRA, 64, 80, 320, 16384, 0, 0, false },
        { "BGRA alloc above 64 MiB",                     L, F_BGRA, 64, 80, 320, 65ull << 20, 0, 0, false },
        { "RGhA row below width * 8",                    L, F_RGHA, 64, 80, 320, 320 * 80, 0, 0, false },
    };
    unsigned nok = 0, nrej = 0;
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
        uint8_t d[LAGFX_SURF_DESC_BYTES]; lagfx_guest_surface_t o; memset(&o, 0xa5, sizeof o);
        mk(d, t[i].list, t[i].fourcc, t[i].w, t[i].h, t[i].row, t[i].alloc, t[i].first);
        const int rc = t[i].plane ? (int)lagfx_guest_surface_decode_422f_plane(d, sizeof d, (uint32_t)t[i].plane, &o) : (int)lagfx_guest_surface_decode_any(d, sizeof d, &o);
        if ((rc == (int)LAGFX_OK) != t[i].ok) { fprintf(stderr, "FAIL shape '%s': decode rc %d, expected %s\n", t[i].name, rc, t[i].ok ? "accept" : "refuse"); return 1; }
        if (rc == (int)LAGFX_OK) {   /* the decoded plane geometry equals the CPU reference */
            nok++;
            if (t[i].plane == 1) assert(o.width == t[i].w && o.height == t[i].h && o.bpp == 1 && o.first_offset == t[i].first && o.row_bytes == t[i].row && o.plane == 1);
            else if (t[i].plane == 2) assert(o.width == (t[i].w + 1) / 2 && o.height == t[i].h && o.bpp == 2 && o.first_offset == t[i].first + t[i].row * t[i].h && o.row_bytes == t[i].row && o.plane == 2);
            else assert(o.width == t[i].w && o.height == t[i].h && o.bpp == (t[i].fourcc == F_RGHA ? 8u : 4u) && o.first_offset == t[i].first && o.plane == 0);
        } else nrej++;
        printf("%s: %s\n", rc == (int)LAGFX_OK ? "accepted" : "refused ", t[i].name);
    }
    printf("PASS: descriptor shape table (%u accepted, %u refused as documented)\n", nok, nrej);
    return 0;
}
