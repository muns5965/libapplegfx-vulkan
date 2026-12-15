/*
 * libapplegfx-vulkan — lagfx_spv_feat_scan / lagfx_spv_feat_format on REAL translator output (the .spv files in tests/data/y700-fail-spv, restored from a Y700 log)
 * tests/spv-feat-unit.c   usage: spv-feat-unit <dir>
 *
 * The expected numbers of the two Y700 vertex / fragment modules were counted with spirv-dis (an independent reader) when the test was written. The unread-Location-input count
 * is additionally compared with what the production rewrite lagfx_spv_variant_drop_unused_inputs removes on EVERY fixture, so the log column and the fallback agree by construction.
 * SPDX-License-Identifier: MIT
 */
#include "vulkan/spv_feat.h"
#include "vulkan/spv_variants.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t *load(const char *dir, const char *name, size_t *bytes) {
    char p[1024]; snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    uint32_t *b = malloc((size_t)n); if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    fclose(f); *bytes = (size_t)n; return b;
}
static int has_cap(const struct lagfx_spv_feat *f, uint32_t c) { for (uint32_t i = 0; i < f->ncap; i++) if (f->caps[i] == c) return 1; return 0; }

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: spv-feat-unit <dir>\n"); return 77; }
    static const char *const names[] = { "vs_bff42686ad34ddb5.spv", "vs_e8bd67312dd9d2e5.spv", "fs_87ecc05959232c29.spv", "fs_cb01ecf38e0f8940.spv", "fs_ce94ad43192955eb.spv", "fs_e200afa26426ecaa.spv", "fs_fbe1cbf1443830a3.spv" };
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++) {
        size_t bytes = 0; uint32_t *m = load(argv[1], names[i], &bytes);
        CHECK(m != NULL, "cannot read %s", names[i]); if (!m) continue;
        struct lagfx_spv_feat f; lagfx_spv_feat_scan(m, bytes, &f);
        CHECK(f.valid && f.bad == 0 && f.version == 0x00010400u, "%s: valid=%d bad=%u version=0x%x", names[i], f.valid, f.bad, f.version);
        CHECK(f.words == bytes / 4u, "%s: words %u != %zu", names[i], f.words, bytes / 4u);
        /* the production rewrite is the reference for "unread Location input" */
        uint32_t *out = NULL; size_t on = 0; char info[200] = ""; unsigned removed = 0;
        int rc = lagfx_spv_variant_drop_unused_inputs(m, bytes / 4u, &out, &on, info, sizeof info);
        if (rc > 0) {   /* info text: "... (<n> unused Location input(s))" - the number in front of the phrase */
            const char *p = strstr(info, "unused Location input"), *s0 = p;
            while (s0 && s0 > info && s0[-1] == ' ') s0--;
            while (s0 && s0 > info && s0[-1] >= '0' && s0[-1] <= '9') s0--;
            if (p) removed = (unsigned)strtoul(s0, NULL, 10);
        }
        free(out);
        CHECK(f.in_loc_unread == removed, "%s: in_loc_unread=%u but drop_unused_inputs removed %u (%s)", names[i], f.in_loc_unread, removed, info);
        char line[800]; size_t ln = lagfx_spv_feat_format(&f, line, sizeof line);
        CHECK(ln > 40u && strstr(line, "in_loc_unread=") && strstr(line, "loops=") && strstr(line, "caps=["), "%s: format line '%s'", names[i], line);
        if (i == 0) {   /* Y700 vertex module of the pipelines that fail with -13: four Location inputs, two of them (Location 1, 2) never loaded; Float16 only for the FConvert pair */
            CHECK(f.functions == 1 && f.blocks == 1 && f.calls == 0 && f.loops == 0, "vs bff4: shape %u/%u/%u/%u", f.functions, f.blocks, f.calls, f.loops);
            CHECK(f.in_loc_vars == 4 && f.in_loc_unread == 2 && f.in_builtin_vars == 0 && f.out_vars == 3, "vs bff4: inputs %u unread %u builtin %u out %u", f.in_loc_vars, f.in_loc_unread, f.in_builtin_vars, f.out_vars);
            CHECK(f.fconvert == 2 && f.ncap == 2 && has_cap(&f, 9) && has_cap(&f, 1), "vs bff4: fconvert %u ncap %u", f.fconvert, f.ncap);
            CHECK(f.entry_points == 1 && f.entry_iface == 8, "vs bff4: entry interface %u", f.entry_iface);
            CHECK(f.n_in_loc == 4 && f.n_unread_loc == 2 && strstr(line, "unread_locs=[") != NULL, "vs bff4: Location numbers listed (%u in, %u unread) '%s'", f.n_in_loc, f.n_unread_loc, line);   /* the two unread inputs are Locations 1 and 2 (see above) */
            CHECK(((f.unread_loc_no[0] == 1u && f.unread_loc_no[1] == 2u) || (f.unread_loc_no[0] == 2u && f.unread_loc_no[1] == 1u)), "vs bff4: unread Location numbers %u,%u (expected 1 and 2)", f.unread_loc_no[0], f.unread_loc_no[1]);
        }
        if (i == 1) {   /* the other vertex module: VertexIndex only, one loop, one switch */
            CHECK(f.blocks == 18 && f.loops == 1 && f.switches == 1 && f.in_loc_vars == 0 && f.in_builtin_vars == 1 && f.out_vars == 8, "vs e8bd: blocks %u loops %u switch %u in %u/%u out %u", f.blocks, f.loops, f.switches, f.in_loc_vars, f.in_builtin_vars, f.out_vars);
        }
        if (i == 2) {   /* the 1272 B fragment module that fails together with vs bff4: straight line, FConvert round trip, SSBO 8/16-bit capabilities */
            CHECK(f.blocks == 1 && f.loops == 0 && f.fconvert == 2 && f.in_loc_vars == 1 && f.in_loc_unread == 0 && f.in_builtin_vars == 1 && f.out_vars == 1, "fs 87ec: blocks %u loops %u fconvert %u in %u unread %u out %u", f.blocks, f.loops, f.fconvert, f.in_loc_vars, f.in_loc_unread, f.out_vars);
            CHECK(has_cap(&f, 4433) && has_cap(&f, 4448) && has_cap(&f, 9) && has_cap(&f, 39) && !has_cap(&f, 40), "fs 87ec: capabilities");
        }
        if (i == 3) CHECK(f.image_read_write == 1 && has_cap(&f, 40), "fs cb01: input attachment read %u", f.image_read_write);
        free(m);
    }
    {   /* not a module / odd size / truncated stream */
        struct lagfx_spv_feat f; uint32_t junk[8] = { 0x12345678u, 0, 0, 0, 0, 0, 0, 0 };
        lagfx_spv_feat_scan(junk, sizeof junk, &f); CHECK(!f.valid, "junk accepted");
        lagfx_spv_feat_scan(junk, 7, &f); CHECK(!f.valid, "odd size accepted");
        lagfx_spv_feat_scan(NULL, 0, &f); CHECK(!f.valid, "NULL accepted");
        uint32_t t[8] = { 0x07230203u, 0x00010400u, 0, 16u, 0, (9u << 16) | 54u, 0, 0 };   /* an OpFunction whose word count runs past the end */
        lagfx_spv_feat_scan(t, sizeof t, &f); CHECK(f.valid && f.bad == 1, "truncated stream: valid=%d bad=%u", f.valid, f.bad);
        char tiny[8]; size_t ln = lagfx_spv_feat_format(&f, tiny, sizeof tiny); CHECK(tiny[7] == 0 && ln > 0, "small buffer not terminated");
    }
    if (g_fail) { printf("spv-feat-unit: %d FAILED\n", g_fail); return 1; }
    printf("spv-feat-unit: OK\n");
    return 0;
}
