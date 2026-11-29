/* Guest display surfaces at 1920x1080 and 3840x2160 (no Vulkan device): the descriptor decoder's limits and the page-shuffled row transfer
 * (lagfx_guest_surface_xfer) for BGRA8 and RGBA16Float with row padding. The reference layout (surface byte -> guest page -> GPA) is computed here
 * independently of the library. Findings pinned by this test: 4K BGRA / RGhA fit the decoder; a 4K RGhA row padded to 32 KiB exceeds the 64 MiB alloc cap.
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "vulkan/surface_writeback.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *g_mem; static uint64_t g_memsz;
static bool rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; if (g + l > g_memsz) return false; memcpy(d, g_mem + g, l); return true; }
static bool wr(void *o, uint64_t g, uint64_t l, const void *s) { (void)o; if (g + l > g_memsz) return false; memcpy(g_mem + g, s, l); return true; }
#define LIST_GPA 0x10000ull
#define PAGES_GPA 0x100000ull
#define PG 16384ull

typedef struct { uint32_t w, h, bpp, fourcc; uint64_t row, first, alloc; uint32_t npages; } cfg_t;

static uint64_t page_gpa(uint32_t i, uint32_t npages) { return PAGES_GPA + (uint64_t)(((uint64_t)i * 7919ull) % npages) * PG; }   /* a permutation: 7919 is prime and > no npages used here share it */
static void mkdesc(uint8_t *d, const cfg_t *c) {
    memset(d, 0, LAGFX_SURF_DESC_BYTES);
    uint32_t l = (uint32_t)(LIST_GPA >> 12) | 1u; memcpy(d, &l, 4); memcpy(d + 4, &c->fourcc, 4);
    memcpy(d + 0x18, &c->alloc, 8); uint64_t v = c->w; memcpy(d + 0x20, &v, 8); v = c->h; memcpy(d + 0x28, &v, 8); memcpy(d + 0x30, &c->row, 8);
    uint32_t f = (uint32_t)c->first; memcpy(d + 0x60, &f, 4);
}
static uint8_t *surf_byte(const cfg_t *c, uint64_t off) { return g_mem + page_gpa((uint32_t)(off >> 14), c->npages) + (off & 0x3fff); }
static void pix(uint32_t x, uint32_t y, uint32_t bpp, uint8_t *o) { for (uint32_t k = 0; k < bpp; k++) o[k] = (uint8_t)(x * 31u + y * 17u + k * 5u + (x >> 8) + (y >> 7)); }

static void run(const cfg_t *c) {
    uint64_t length = (c->alloc + c->first + 0x3fffull) & ~0x3fffull;
    uint32_t np = (uint32_t)(length >> 14);
    cfg_t k = *c; k.npages = np;
    g_memsz = PAGES_GPA + (uint64_t)np * PG; g_mem = malloc(g_memsz); assert(g_mem);
    memset(g_mem, 0xEE, g_memsz);
    uint32_t *list = (uint32_t *)(g_mem + LIST_GPA);
    for (uint32_t i = 0; i < np; i++) list[i] = (uint32_t)(page_gpa(i, np) >> 12) | 1u;
    lagfx_shell_callbacks_t sh; memset(&sh, 0, sizeof sh); sh.read_memory = rd; sh.write_memory = wr;
    uint8_t d[LAGFX_SURF_DESC_BYTES]; mkdesc(d, &k);
    lagfx_guest_surface_t gs;
    assert(lagfx_guest_surface_decode_any(d, sizeof d, &gs) == LAGFX_OK);
    assert(gs.width == k.w && gs.height == k.h && gs.bpp == k.bpp && gs.row_bytes == k.row && gs.npages == np);

    /* the guest's pixels, written through the reference layout */
    uint8_t px_b[8];
    for (uint32_t y = 0; y < k.h; y++) for (uint32_t x = 0; x < k.w; x++) { pix(x, y, k.bpp, px_b); uint64_t off = k.first + (uint64_t)y * k.row + (uint64_t)x * k.bpp;
        for (uint32_t b = 0; b < k.bpp; b++) *surf_byte(&k, off + b) = px_b[b]; }
    size_t stride = (size_t)k.w * k.bpp + 64;   /* the mirror's staging buffer is wider than a row */
    uint8_t *buf = calloc(stride, k.h); assert(buf);
    lagfx_guest_surface_xfer_stats_t st;
    memset(&st, 0, sizeof st);
    assert(lagfx_guest_surface_xfer(&sh, &gs, buf, k.w, k.h, stride, false, &st) == LAGFX_OK);
    assert(st.pages_skipped == 0 && st.bytes == (uint64_t)k.w * k.h * k.bpp);
    uint8_t *want = malloc((size_t)k.w * k.bpp);
    for (uint32_t y = 0; y < k.h; y++) { for (uint32_t x = 0; x < k.w; x++) pix(x, y, k.bpp, want + (size_t)x * k.bpp); assert(!memcmp(buf + (size_t)y * stride, want, (size_t)k.w * k.bpp)); }

    /* GPU -> guest: invert every byte of the buffer, write back, then check payload bytes changed and the row padding / first-offset gap did not */
    for (uint32_t y = 0; y < k.h; y++) for (size_t b = 0; b < (size_t)k.w * k.bpp; b++) buf[(size_t)y * stride + b] ^= 0xff;
    memset(&st, 0, sizeof st);
    assert(lagfx_guest_surface_xfer(&sh, &gs, buf, k.w, k.h, stride, true, &st) == LAGFX_OK && st.pages_skipped == 0);
    for (uint32_t y = 0; y < k.h; y++) {
        uint64_t rs = k.first + (uint64_t)y * k.row;
        for (uint32_t x = 0; x < k.w; x += (x + 97 < k.w ? 97 : 1)) { pix(x, y, k.bpp, px_b); for (uint32_t b = 0; b < k.bpp; b++) assert(*surf_byte(&k, rs + (uint64_t)x * k.bpp + b) == (uint8_t)(px_b[b] ^ 0xff)); }
        if (k.row > (uint64_t)k.w * k.bpp) assert(*surf_byte(&k, rs + (uint64_t)k.w * k.bpp) == 0xEE && *surf_byte(&k, rs + k.row - 1) == 0xEE);   /* row padding untouched */
    }
    if (k.first) assert(*surf_byte(&k, 0) == 0xEE && *surf_byte(&k, k.first - 1) == 0xEE);
    printf("ok: %ux%u fourcc %08x bpp %u row %llu first %llu npages %u (%.1f MiB)\n", k.w, k.h, k.fourcc, k.bpp, (unsigned long long)k.row, (unsigned long long)k.first, np, (double)length / 1048576.0);
    free(want); free(buf); free(g_mem);
}

int main(void) {
    const cfg_t cases[] = {
        { 1920, 1080, 4, LAGFX_FOURCC_BGRA, 7680 + 128, 0x100, 0, 0 },
        { 1920, 1080, 8, LAGFX_FOURCC_RGHA, 15360, 0, 0, 0 },
        { 3840, 2160, 4, LAGFX_FOURCC_BGRA, 16384, 0x100, 0, 0 },     /* row padded to 16 KiB */
        { 3840, 2160, 8, LAGFX_FOURCC_RGHA, 30720, 0x4000, 0, 0 },    /* the tightest 4K RGhA: 63.3 MiB of the 64 MiB cap */
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) { cfg_t c = cases[i]; c.alloc = c.row * c.h; run(&c); }
    {   /* limits: a 4K RGhA surface with its rows padded to 32 KiB is 67.5 MiB and is refused by the decoder (alloc cap 64 MiB) - pinned so a change is noticed */
        cfg_t c = { 3840, 2160, 8, LAGFX_FOURCC_RGHA, 32768, 0, 0, 0 }; c.alloc = c.row * c.h;
        uint8_t d[LAGFX_SURF_DESC_BYTES]; mkdesc(d, &c); lagfx_guest_surface_t gs;
        assert(lagfx_guest_surface_decode_any(d, sizeof d, &gs) != LAGFX_OK);
        puts("ok: 4K RGhA with 32 KiB rows is refused (alloc > 64 MiB)");
    }
    return 0;
}
