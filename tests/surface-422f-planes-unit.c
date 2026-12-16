/* '422f' descriptor PLANE FIELDS (macOS 15 layout, Henge make_iosurface) and the 0x400-byte slot; raw (Cr, Y, Cb) rows vs the kernel model. Host only, no Vulkan.
 * Asserts FACTS OF THE DECODER (what is read from which offset, what is refused). Whether a real guest fills these fields consistently is device-only (the g7-422f-planes log line shows it).
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "vulkan/surface_writeback.h"
#include "vulkan/planar422.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void p32(uint8_t *d, size_t o, uint32_t v) { for (int i = 0; i < 4; i++) d[o + i] = (uint8_t)(v >> (8 * i)); }
static void p64(uint8_t *d, size_t o, uint64_t v) { for (int i = 0; i < 8; i++) d[o + i] = (uint8_t)(v >> (8 * i)); }
static void plane(uint8_t *d, int i, uint64_t off, uint64_t size, uint64_t w, uint64_t h, uint64_t row, uint16_t bpe) {
    uint8_t *pl = d + 0x80 + 0x80 * i; p64(pl, 8, off); p64(pl, 0x18, size); p64(pl, 0x20, w); p64(pl, 0x28, h); p64(pl, 0x30, row); pl[0x38] = (uint8_t)bpe; pl[0x39] = (uint8_t)(bpe >> 8);
}
static void head(uint8_t *d, uint64_t w, uint64_t h, uint64_t row, uint32_t first, uint64_t alloc, uint8_t planes) {
    memset(d, 0, 0x400); p32(d, 0, 0x000e38bdu); p32(d, 4, LAGFX_P422_FOURCC); p64(d, 0x18, alloc); p64(d, 0x20, w); p64(d, 0x28, h); p64(d, 0x30, row); d[0x3e] = planes; p32(d, 0x60, first);
}

int main(void) {
    unsetenv("LAGFX_422F_LAYOUT"); unsetenv("LAGFX_422F_CBCR_OFFSET");
    uint8_t d[0x400]; lagfx_surf_plane_t a, b; lagfx_guest_surface_t gy, gc;
    /* field positions */
    head(d, 512, 512, 512, 0, 524288, 2); plane(d, 0, 0, 262144, 512, 512, 512, 1); plane(d, 1, 262144, 262144, 256, 512, 512, 2);
    assert(lagfx_guest_surface_plane_field(d, 0x400, 0, &a) && lagfx_guest_surface_plane_field(d, 0x400, 1, &b));
    assert(a.off == 0 && a.size == 262144 && a.w == 512 && a.h == 512 && a.row == 512 && a.bpe == 1 && b.off == 262144 && b.w == 256 && b.bpe == 2);
    /* the 256-byte copy the library used to take holds plane 0 only: plane 1 is NOT readable from it (the defect this change removes) */
    assert(lagfx_guest_surface_plane_field(d, 256, 0, &a) && !lagfx_guest_surface_plane_field(d, 256, 1, &b));
    assert(!lagfx_guest_surface_plane_field(d, 0x400, 2, &b));   /* count 2 */
    puts("PASS: plane fields read at 0x80 / 0x100 (offset +8, size +0x18, w +0x20, h +0x28, row +0x30, bpe +0x38); a 256-byte copy cannot hold plane 1");

    /* the layout comes from the fields: a CbCr plane that is NOT packed behind Y (padded: offset 0x48000 instead of 0x40000, pitch 640) is placed where the descriptor says */
    head(d, 512, 512, 512, 0x100, 0x100000, 2); plane(d, 0, 0, 262144, 512, 512, 512, 1); plane(d, 1, 0x48000, 640u * 512u, 256, 512, 640, 2);
    assert(lagfx_guest_surface_decode_422f_plane(d, 0x400, 1, &gy) == LAGFX_OK && lagfx_guest_surface_decode_422f_plane(d, 0x400, 2, &gc) == LAGFX_OK);
    assert(gy.first_offset == 0x100 && gy.row_bytes == 512 && gy.width == 512 && gc.first_offset == 0x100 + 0x48000 && gc.row_bytes == 640 && gc.width == 256 && gc.bpp == 2);
    /* the same descriptor cut to 256 bytes falls back to the assumed layout (CbCr right behind Y, pitch = row): a DIFFERENT, wrong place */
    assert(lagfx_guest_surface_decode_422f_plane(d, 256, 2, &gc) == LAGFX_OK && gc.first_offset == 0x100 + 512u * 512u && gc.row_bytes == 512);
    puts("PASS: layout taken from the descriptor's plane fields (offset relative to first, own pitch); a 256-byte copy gives the assumed packed layout instead");

    /* inconsistent fields (plane 1 not 2 bytes per element / wrong width) are not used: the long-standing assumed layout stays, nothing new is guessed */
    head(d, 512, 512, 512, 0, 524288, 2); plane(d, 0, 0, 262144, 512, 512, 512, 1); plane(d, 1, 0x50000, 262144, 256, 512, 512, 1);
    assert(lagfx_guest_surface_decode_422f_plane(d, 0x400, 2, &gc) == LAGFX_OK && gc.first_offset == 262144);
    head(d, 512, 512, 512, 0, 524288, 1); plane(d, 0, 0, 262144, 512, 512, 512, 1);   /* one plane only */
    assert(lagfx_guest_surface_decode_422f_plane(d, 0x400, 2, &gc) == LAGFX_OK && gc.first_offset == 262144);
    /* fields that put CbCr outside the allocation: refused by the layout check, as any layout */
    head(d, 512, 512, 512, 0, 524288, 2); plane(d, 0, 0, 262144, 512, 512, 512, 1); plane(d, 1, 0x70000, 262144, 256, 512, 512, 2);
    assert(lagfx_guest_surface_decode_422f_plane(d, 0x400, 2, &gc) == LAGFX_OK && gc.first_offset == 262144);   /* offset + size beyond the allocation: fields not used, the assumed layout fits */
    head(d, 512, 512, 512, 0, 400000, 2); plane(d, 0, 0, 262144, 512, 512, 512, 1); plane(d, 1, 262144, 262144, 256, 512, 512, 2);
    assert(lagfx_guest_surface_decode_422f_plane(d, 0x400, 2, &gc) == LAGFX_ERR_INVALID_ARG);   /* neither the fields nor the assumed layout fit the allocation: refused */
    /* size field: too small for the rows / beyond the allocation / overflowing -> fields not used (assumed layout), never a wild offset */
    head(d, 512, 512, 512, 0, 524288, 2); plane(d, 0, 0, 262144, 512, 512, 512, 1); plane(d, 1, 262144, 1000, 256, 512, 512, 2);
    assert(lagfx_guest_surface_decode_422f_plane(d, 0x400, 2, &gc) == LAGFX_OK && gc.first_offset == 262144 && gc.row_bytes == 512);   /* 262144 is also the assumed value: use a padded pitch to tell them apart */
    head(d, 512, 512, 512, 0, 0x100000, 2); plane(d, 0, 0, 262144, 512, 512, 512, 1); plane(d, 1, 0x48000, 100, 256, 512, 640, 2);
    assert(lagfx_guest_surface_decode_422f_plane(d, 0x400, 2, &gc) == LAGFX_OK && gc.first_offset == 512u * 512u && gc.row_bytes == 512);   /* size 100 < rows: assumed */
    head(d, 512, 512, 512, 0, 0x100000, 2); plane(d, 0, 0, 262144, 512, 512, 512, 1); plane(d, 1, 0xfffffffffff00000ull, 0x200000, 256, 512, 640, 2);
    assert(lagfx_guest_surface_decode_422f_plane(d, 0x400, 2, &gc) == LAGFX_OK && gc.first_offset == 512u * 512u);                      /* huge offset: assumed, no wrap */
    head(d, 512, 512, 512, 0, 0x100000, 2); plane(d, 0, 0, 262144, 512, 512, 512, 1); plane(d, 1, 0x80000, 640u * 512u, 256, 512, 640, 2);
    assert(lagfx_guest_surface_decode_422f_plane(d, 0x400, 2, &gc) == LAGFX_OK && gc.first_offset == 0x80000 && gc.row_bytes == 640);   /* consistent size: used */
    puts("PASS: inconsistent / absent fields keep the assumed layout; fields that leave the allocation are refused; size field too small / out of range / overflowing is not used"); 

    /* raw rows: (Cr, Y, Cb) unconverted, the guest kernel's own input; odd width + padded strides + linear chroma */
    { uint8_t Y[3 * 2] = { 10, 20, 30, 40, 50, 60 }, C[4 * 2] = { 100, 200, 110, 210, 120, 220, 7, 7 }, out[3 * 4 * 2];   /* y stride 3, chroma: 2 samples (4 B) per row, stride 4 */
      assert(lagfx_p422_raw_rows(LAGFX_P422_CHROMA_NEAREST, 3, 2, Y, 3, C, 4, true, out, 12));
      assert(out[0] == 100 && out[1] == 10 && out[2] == 200 && out[3] == 255);                        /* B=Cb, G=Y, R=Cr */
      assert(out[4] == 100 && out[5] == 20 && out[6] == 200);                                         /* pixel 1 shares sample 0 */
      assert(out[8] == 110 && out[9] == 30 && out[10] == 210);                                        /* the odd last pixel sits on sample 1 */
      assert(out[12] == 120 && out[13] == 40 && out[14] == 220);                                      /* row 1 */
      assert(lagfx_p422_raw_rows(LAGFX_P422_CHROMA_LINEAR, 3, 2, Y, 3, C, 4, true, out, 12));
      assert(out[4] == 105 && out[5] == 20 && out[6] == 205);                                         /* mean of samples 0 and 1, rounded up */
      assert(!lagfx_p422_raw_rows(LAGFX_P422_CHROMA_NEAREST, 3, 2, Y, 2, C, 4, true, out, 12));       /* stride shorter than the row */
      setenv("LAGFX_422F_RGB541", "raw", 1); assert(lagfx_p422_rgb541_mode() == 2 && lagfx_p422_rgb541_enabled());
      setenv("LAGFX_422F_RGB541", "1", 1);   assert(lagfx_p422_rgb541_mode() == 1);
      setenv("LAGFX_422F_RGB541", "yes", 1); assert(lagfx_p422_rgb541_mode() == 0 && !lagfx_p422_rgb541_enabled());
      unsetenv("LAGFX_422F_RGB541");         assert(lagfx_p422_rgb541_mode() == 0);
      puts("PASS: raw rows = (Cb,Y,Cr) bytes unconverted (nearest / linear chroma, odd width, strides); LAGFX_422F_RGB541: unset/other = off, 1 = converted, raw = raw"); }
    return 0;
}
