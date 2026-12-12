/* lagfx_guest_surface_xfer_rows: contiguous-run coalescing is byte-for-byte, stat-for-stat equivalent to the one-shell-call-per-chunk loop it replaced.
 * REF below is that loop, copied verbatim from the pre-change surface_writeback.c. Randomised layouts (contiguous / permuted / mixed page lists, padded rows,
 * first_offset, row ranges, missing pages, a shell that refuses spans crossing a region edge or touching a bad range, to-guest and from-guest) must give the same
 * guest RAM, the same buffer, the same stats and the same status. `--bench` reports shell calls and wall time of REF vs the library for a 1080p RGhA surface
 * (lavapipe-independent: CPU only, the shell is a memcpy into a malloc'd "guest RAM"; NOT device data). SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "vulkan/surface_writeback.h"
#include "common/le.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint8_t *g_mem; static uint64_t g_memsz, g_region, g_badlo, g_badhi; static uint64_t g_calls;
static bool rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; g_calls++; if (g + l > g_memsz) return false; if (g_region && g / g_region != (g + l - 1) / g_region) return false; if (g < g_badhi && g + l > g_badlo) return false; memcpy(d, g_mem + g, l); return true; }
static bool wr(void *o, uint64_t g, uint64_t l, const void *s) { (void)o; g_calls++; if (g + l > g_memsz) return false; if (g_region && g / g_region != (g + l - 1) / g_region) return false; if (g < g_badhi && g + l > g_badlo) return false; memcpy(g_mem + g, s, l); return true; }

/* REF: the former loop */
static lagfx_status_t ref_xfer_rows(const lagfx_shell_callbacks_t *shell, const lagfx_guest_surface_t *s, uint8_t *buf, uint32_t w, uint32_t h, size_t stride,
                                    uint32_t y0, uint32_t y1, bool to_guest, lagfx_guest_surface_xfer_stats_t *st) {
    if (!shell || !shell->read_memory || (to_guest && !shell->write_memory) || !s || !buf || !w || !h || !s->npages || s->npages > 4096u || (s->bpp != 1u && s->bpp != 2u && s->bpp != 4u && s->bpp != 8u) || stride < (size_t)w * s->bpp) return LAGFX_ERR_INVALID_ARG;
    if (w > s->width) w = s->width;
    if (h > s->height) h = s->height;
    if (y1 > h) y1 = h;
    if (y0 >= y1) return LAGFX_OK;
    uint32_t *pages = malloc((size_t)s->npages * 4u);
    uint8_t *bad = calloc(s->npages, 1);
    lagfx_status_t res = LAGFX_ERR_BACKEND;
    if (!shell->read_memory(shell->opaque, s->page_list_gpa, (uint64_t)s->npages * 4u, pages)) goto out;
    const uint64_t total = (uint64_t)s->npages << LAGFX_SURF_PAGE_SHIFT;
    for (uint32_t y = y0; y < y1; y++) {
        uint64_t off = (uint64_t)s->first_offset + (uint64_t)y * s->row_bytes, n = (uint64_t)w * s->bpp;
        uint8_t *p = buf + (size_t)y * stride;
        while (n) {
            uint64_t pg = off >> LAGFX_SURF_PAGE_SHIFT, o = off & 0x3fffu, c = 0x4000u - o;
            if (c > n) c = n;
            bool ok = off < total && off + c <= total && pg < s->npages;
            uint32_t ent = ok ? lagfx_le32((const uint8_t *)&pages[pg]) : 0;
            ok = ok && (ent & 1u);
            if (ok) { uint64_t gpa = ((uint64_t)(ent & ~1u) << 12) + o; ok = to_guest ? shell->write_memory(shell->opaque, gpa, c, p) : shell->read_memory(shell->opaque, gpa, c, p); }
            if (ok) st->bytes += c;
            else { if (!to_guest) memset(p, 0, (size_t)c); st->chunks_skipped++; if (pg < s->npages && !bad[pg]) bad[pg] = 1, st->pages_skipped++; else if (pg >= s->npages) st->pages_skipped++; }
            p += c; off += c; n -= c;
        }
    }
    res = LAGFX_OK;
out:
    free(pages); free(bad);
    return res;
}

static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs % n); }
#define LIST_GPA 0x10000ull
#define PAGES_GPA 0x100000ull
#define PG 16384ull

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

typedef struct { lagfx_guest_surface_t gs; uint32_t w, h; size_t stride; } lay_t;

/* page list: mode 0 contiguous, 1 permuted, 2 runs of random length shuffled, 3 contiguous with ~8 % missing entries */
static void make_layout(lay_t *l, uint32_t w, uint32_t h, uint32_t bpp, uint64_t row, uint64_t first, int mode, size_t stride) {
    memset(l, 0, sizeof *l);
    uint64_t alloc = row * h, length = (alloc + first + 0x3fffull) & ~0x3fffull; uint32_t np = (uint32_t)(length >> 14);
    g_memsz = PAGES_GPA + (uint64_t)(np + 4) * PG; free(g_mem); g_mem = malloc(g_memsz); assert(g_mem);
    for (uint64_t i = 0; i < g_memsz; i++) g_mem[i] = (uint8_t)(i * 2654435761u >> 13);
    uint32_t *list = (uint32_t *)(g_mem + LIST_GPA); uint32_t *slot = malloc(np * 4u);
    for (uint32_t i = 0; i < np; i++) slot[i] = i;
    if (mode == 1) for (uint32_t i = np; i > 1; i--) { uint32_t j = rnd(i), t = slot[i - 1]; slot[i - 1] = slot[j]; slot[j] = t; }
    if (mode == 2) { uint32_t i = 0; while (i < np) { uint32_t len = 1 + rnd(40); if (i + len > np) len = np - i; if (rnd(2)) for (uint32_t k = 0; k < len; k++) slot[i + k] = (i + len - 1 - k) * 0 + slot[i + k]; i += len; }
                     for (uint32_t r = 0; r < np / 8; r++) { uint32_t a = rnd(np), b = rnd(np), t = slot[a]; slot[a] = slot[b]; slot[b] = t; } }
    for (uint32_t i = 0; i < np; i++) list[i] = (uint32_t)((PAGES_GPA + (uint64_t)slot[i] * PG) >> 12) | ((mode == 3 && rnd(12) == 0) ? 0u : 1u);
    free(slot);
    l->gs.fourcc = bpp == 8 ? LAGFX_FOURCC_RGHA : LAGFX_FOURCC_BGRA; l->gs.width = w; l->gs.height = h; l->gs.first_offset = (uint32_t)first; l->gs.npages = np; l->gs.bpp = bpp;
    l->gs.row_bytes = row; l->gs.alloc = alloc; l->gs.page_list_gpa = LIST_GPA; l->w = w; l->h = h; l->stride = stride;
}

static int check_case(unsigned id) {
    uint32_t bpp = 1u << rnd(4), w = 1 + rnd(1500), h = 1 + rnd(60);
    uint64_t row = (uint64_t)w * bpp + (rnd(3) == 0 ? rnd(300) : 0), first = rnd(3) == 0 ? rnd(40000) : 0;
    if (row > 0x10000) row = (uint64_t)w * bpp;
    size_t stride = (size_t)w * bpp + (rnd(4) == 0 ? rnd(64) : 0);
    lay_t l; make_layout(&l, w, h, bpp, row, first, (int)rnd(4), stride);
    g_region = rnd(3) == 0 ? PG * (1 + rnd(9)) : 0;
    g_badlo = g_badhi = 0; if (rnd(3) == 0) { g_badlo = PAGES_GPA + (uint64_t)rnd(l.gs.npages) * PG + rnd(PG); g_badhi = g_badlo + 1 + rnd(3 * PG); }
    uint32_t y0 = rnd(h), y1 = y0 + rnd(h - y0 + 1); bool to = rnd(2);
    uint8_t *mem0 = malloc(g_memsz); memcpy(mem0, g_mem, g_memsz);
    uint8_t *b1 = malloc(stride * h), *b2 = malloc(stride * h);
    for (size_t i = 0; i < stride * h; i++) b1[i] = b2[i] = (uint8_t)(i * 7 + 3);
    lagfx_shell_callbacks_t sh; memset(&sh, 0, sizeof sh); sh.read_memory = rd; sh.write_memory = wr;
    lagfx_guest_surface_xfer_stats_t s1 = {0}, s2 = {0};
    lagfx_status_t r1 = ref_xfer_rows(&sh, &l.gs, b1, w, h, stride, y0, y1, to, &s1);
    uint8_t *m1 = malloc(g_memsz); memcpy(m1, g_mem, g_memsz); memcpy(g_mem, mem0, g_memsz);
    lagfx_status_t r2 = lagfx_guest_surface_xfer_rows(&sh, &l.gs, b2, w, h, stride, y0, y1, to, &s2);
    int bad = r1 != r2 || memcmp(m1, g_mem, g_memsz) || memcmp(b1, b2, stride * h) || s1.bytes != s2.bytes || s1.pages_skipped != s2.pages_skipped || s1.chunks_skipped != s2.chunks_skipped;
    if (bad) printf("MISMATCH case %u: bpp %u %ux%u row %llu first %llu np %u region %llu bad [%llx,%llx) rows [%u,%u) to=%d r %d/%d bytes %llu/%llu pskip %llu/%llu cskip %llu/%llu\n", id, bpp, w, h, (unsigned long long)row, (unsigned long long)first, l.gs.npages,
        (unsigned long long)g_region, (unsigned long long)g_badlo, (unsigned long long)g_badhi, y0, y1, to, r1, r2, (unsigned long long)s1.bytes, (unsigned long long)s2.bytes, (unsigned long long)s1.pages_skipped, (unsigned long long)s2.pages_skipped, (unsigned long long)s1.chunks_skipped, (unsigned long long)s2.chunks_skipped);
    free(mem0); free(m1); free(b1); free(b2);
    return bad;
}

static void bench(void) {
    lay_t l; make_layout(&l, 1920, 1080, 8, 15360, 0, 0, 15360);
    g_region = 0; g_badlo = g_badhi = 0;
    lagfx_shell_callbacks_t sh; memset(&sh, 0, sizeof sh); sh.read_memory = rd; sh.write_memory = wr;
    uint8_t *buf = malloc(15360u * 1080u); memset(buf, 0x5a, 15360u * 1080u);
    for (int mode = 0; mode < 2; mode++) {
        if (mode) { make_layout(&l, 1920, 1080, 8, 15360, 0, 2, 15360); memset(buf, 0x5a, 15360u * 1080u); }
        for (int to = 1; to >= 0; to--) {
            uint64_t best[2] = { ~0ull, ~0ull }, calls[2] = { 0, 0 };
            for (int rep = 0; rep < 15; rep++) for (int impl = 0; impl < 2; impl++) {
                lagfx_guest_surface_xfer_stats_t st = {0}; g_calls = 0; uint64_t t0 = now_ns();
                if (impl == 0) ref_xfer_rows(&sh, &l.gs, buf, 1920, 1080, 15360, 0, 1080, to, &st); else lagfx_guest_surface_xfer_rows(&sh, &l.gs, buf, 1920, 1080, 15360, 0, 1080, to, &st);
                uint64_t dt = now_ns() - t0; if (dt < best[impl]) best[impl] = dt; calls[impl] = g_calls;
            }
            printf("bench %s pages=%s 16.6 MB: old %llu calls %.3f ms | new %llu calls %.3f ms (best of 15)\n", to ? "to-guest" : "from-guest", mode ? "shuffled-runs" : "contiguous", (unsigned long long)calls[0], best[0] / 1e6, (unsigned long long)calls[1], best[1] / 1e6);
        }
    }
    free(buf);
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--bench")) { bench(); return 0; }
    unsigned bad = 0, n = 3000;
    for (unsigned i = 0; i < n; i++) bad += (unsigned)check_case(i);
    printf("%s: %u random layouts, %u mismatches\n", bad ? "FAIL" : "ok", n, bad);
    return bad ? 1 : 0;
}
