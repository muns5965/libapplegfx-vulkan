/* pipeline-repro --list-capture-draws: CAPLIST / CAPDRAW / CAPAUTO lines from a synthetic Render Replay capture (no GPU). SPDX-License-Identifier: MIT */
#include "vulkan/repro_replay.h"
#ifndef LAGFX_HAVE_VULKAN
int main(void) { return 77; }
#else
#include "arm64-exec-run-shaders.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL line %d: ", __LINE__); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); fails++; } } while (0)
static char g_dir[64];
typedef struct { char buf[32768]; } lines_t;
static void emit(void *u, const char *l) { lines_t *s = u; size_t n = strlen(s->buf); snprintf(s->buf + n, sizeof s->buf - n, "%s\n", l); }
static void wfile(const char *name, const void *p, size_t n) { char path[200]; snprintf(path, sizeof path, "%s/%s", g_dir, name); FILE *f = fopen(path, "wb"); if (f) { fwrite(p, 1, n, f); fclose(f); } }
static void draw(FILE *f, unsigned n, unsigned pass, unsigned ref, unsigned vs, unsigned fs, const char *skip, int nbind) {
    fprintf(f, "cap_draw n=%u seq=%u skip=%s pass=%u task=1 tag=0 prim=3 indexed=0 count=6 instances=2 first_vertex=0 base_vertex=0 base_instance=0 index_start=0 index_type=0 index_off=0 index_buf=0 pipe_ref=%u pipe_hash=1 vs_spv=%u fs_spv=%u "
               "vtx_buf_slot=0 vtx_buf=0 vtx_off=0 vtx_stride=8 vp=0,0,1920,1080,0,1 sc=0,0,0,0 cull=0 winding=1 nbind=%d\n", n, n + 1, skip, pass, ref, vs, fs, nbind);
    if (nbind) fprintf(f, "cap_bind draw=%u binding=3 kind=input stage=fs idx=0 writable=0 buf=0 off=0 range=0 img=0 samp=0\n", n);
}
static bool has(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }

int main(void) {
    snprintf(g_dir, sizeof g_dir, "/tmp/lagfx-caplist-XXXXXX");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); return 1; }
    uint8_t other[sizeof k_fs_spv]; memcpy(other, k_fs_spv, sizeof other); other[sizeof other - 4] ^= 1;
    wfile("vs.bin", k_vs_spv, sizeof k_vs_spv), wfile("fs.bin", k_fs_spv, sizeof k_fs_spv), wfile("fs2.bin", other, sizeof other);
    char path[200]; snprintf(path, sizeof path, "%s/index.txt", g_dir);
    FILE *f = fopen(path, "w");
    fprintf(f, "cap_header version=1 byte_order=le\n");
    fprintf(f, "cap_blob id=1 file=vs.bin bytes=%zu full=%zu trunc=0 hash=0\ncap_blob id=2 file=fs.bin bytes=%zu full=%zu trunc=0 hash=0\ncap_blob id=3 file=fs2.bin bytes=%zu full=%zu trunc=0 hash=0\n",
            sizeof k_vs_spv, sizeof k_vs_spv, sizeof k_fs_spv, sizeof k_fs_spv, sizeof other, sizeof other);
    fprintf(f, "cap_pass id=1 seq=1 exec=1 task=1 w=1920 h=1080 ncolor=1 depth=0 stencil=0\ncap_pass id=2 seq=9 exec=1 task=1 w=64 h=32 ncolor=1 depth=0 stencil=0\n");
    draw(f, 0, 1, 86, 1, 3, "-", 0);          /* pipe_ref 86 but another fragment SPIR-V */
    draw(f, 1, 2, 12, 1, 2, "-", 0);          /* same SPIR-V, other pipe_ref, other pass */
    draw(f, 2, 1, 86, 1, 2, "-", 1);          /* the matching draw */
    draw(f, 3, 1, 86, 1, 2, "no_pso", 0);     /* skipped: never listed */
    draw(f, 4, 1, 86, 1, 2, "-", 0);
    for (unsigned n = 5; n < 80; n++) draw(f, n, 1, 86, 1, 2, "-", 0);
    fclose(f);
    static lagfx_bundle_t b;
    b.vs_bytes = sizeof k_vs_spv, b.fs_bytes = sizeof k_fs_spv;
    b.vs_spv = malloc(b.vs_bytes), b.fs_spv = malloc(b.fs_bytes);
    memcpy(b.vs_spv, k_vs_spv, b.vs_bytes), memcpy(b.fs_spv, k_fs_spv, b.fs_bytes);
    snprintf(b.vs_fn, sizeof b.vs_fn, "VfxXgh"), snprintf(b.fs_fn, sizeof b.fs_fn, "A2Xghfc");
    b.have_exec = true, b.exec.pipe_ref = 86, b.exec.first_draw = 4, b.exec.fetch = true;

    static lines_t L;
    CHECK(lagfx_replay_list_draws(g_dir, &b, emit, &L), "list ok");
    CHECK(has(L.buf, "CAPLIST: capture="), "summary line");
    CHECK(has(L.buf, "vs_fn=VfxXgh fs_fn=A2Xghfc pipe_ref=86 first_draw=4"), "names + pipe_ref: %.300s", L.buf);
    CHECK(has(L.buf, "draws=80 executed=79 skipped=1"), "counts: %.300s", L.buf);
    CHECK(has(L.buf, "spirv_match=78"), "spirv matches (79 executed - draw 0 other fs = 78, minus none; draw1 matches): %.400s", L.buf);
    CHECK(has(L.buf, "same_ref=78 same_ref_other_spirv=1"), "other-spirv count: %.400s", L.buf);
    CHECK(has(L.buf, "fetch_bundle=1 fetch_spirv=0"), "fetch flags");
    CHECK(has(L.buf, "auto=4"), "auto = first match at/after first_draw (4): %.400s", L.buf);
    CHECK(has(L.buf, "CAPAUTO: draw=4"), "CAPAUTO");
    CHECK(has(L.buf, "CAPDRAW n=2 pass=1 pipe_ref=86 target=1920x1080 count=6 instances=2 match=SPIRV fetch=1 ref=1 vs_fn=VfxXgh fs_fn=A2Xghfc"), "draw 2 line: %.600s", L.buf);
    CHECK(has(L.buf, "CAPDRAW n=1 pass=2 pipe_ref=12 target=64x32") && has(L.buf, "ref=0"), "other pipe_ref draw is listed with ref=0");
    CHECK(!has(L.buf, "CAPDRAW n=0 "), "other-spirv draw not listed");
    CHECK(!has(L.buf, "CAPDRAW n=3 "), "skipped draw not listed");
    CHECK(has(L.buf, "CAPDRAW (+"), "more line");
    size_t nd = 0; for (const char *p = L.buf; (p = strstr(p, "\nCAPDRAW n=")); p++) nd++;
    CHECK(nd == 64, "64 CAPDRAW lines, got %zu", nd);
    /* the load agrees with the list */
    { static lagfx_replay_t r; CHECK(lagfx_replay_load(g_dir, &b, -1, &r) && r.draw.n == 4, "load takes draw 4"); lagfx_replay_free(&r); }
    /* no exec: SPIR-V alone, ref=-1 */
    { lagfx_bundle_t b2 = b; b2.have_exec = false; static lines_t L2; lagfx_replay_list_draws(g_dir, &b2, emit, &L2); CHECK(has(L2.buf, "ref=-1") && has(L2.buf, "fetch_bundle=-1"), "no exec bundle"); }
    /* no draw has the bundle's SPIR-V */
    { lagfx_bundle_t b3 = b; uint8_t sp[sizeof k_fs_spv]; memcpy(sp, k_fs_spv, sizeof sp); sp[sizeof sp - 8] ^= 0x40; b3.fs_spv = sp; b3.exec.pipe_ref = 12; static lines_t L3; lagfx_replay_list_draws(g_dir, &b3, emit, &L3);
      CHECK(has(L3.buf, "auto=none") && has(L3.buf, "CAPAUTO: none reason=no-draw-with-the-bundle-spirv"), "none: %.300s", L3.buf); }
    { static lines_t L4; CHECK(!lagfx_replay_list_draws("/nonexistent-dir", &b, emit, &L4) && has(L4.buf, "CAPLIST: error="), "unreadable capture"); }
    free(b.vs_spv), free(b.fs_spv);
    if (fails) return 1;
    printf("repro-caplist-unit: ok\n");
    return 0;
}
#endif
