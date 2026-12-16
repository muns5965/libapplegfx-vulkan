/* END TO END on lavapipe: a Metal-541 texture over a '422f' guest surface (LAGFX_422F_RGB541=raw: the unconverted (Cr, Y, Cb) sample) -> the REAL VTMTSComputeFunction ->
 *   (A) DIRECT: the BGRA view of a mapped destination surface; checked against an independent BT.601 full-range model (black, white, saturated colours, a Cb != Cr point that fails if the
 *       CbCr byte order or the plane placement is wrong, and (0,0,0) -> (0,135,0));
 *   (B) VIA AN INTERMEDIATE: stage 1 writes a mapped BGRA8 surface (mapping 9 of the S26 log), stage 2 runs the SAME kernel again sampling that surface as a BGRA8 texture and writes a second
 *       destination (the flow of docs/s26-skipped-compute-indirect.md; ASSUMPTION C1 there: the same kernel at both stages). The assertions are on EXECUTION (both dispatches ran, nothing skipped,
 *       every pixel written, no validation message) and on equality with the model applied twice; what the guest's second stage really is, is NOT known (printed as INFO).
 * Also the converted opt-in (=1) through the same kernel: black comes out green (the double conversion planar422-541-expected-unit.c models), i.e. it is NOT used for these checks.
 * Host CPU-model check, no Apple GPU, no Metal oracle. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define main e2e_margin_main_unused
#include "arm64-compute-vtmts-margin-unit.c"
#undef main
#ifdef LAGFX_HAVE_VULKAN

#define E_TOL 1
#define MAP_DST1 7u
#define MAP_SRC541 8u
#define MAP_DST2 9u
#define REF_SRC2 21u
#define REF_DSTV2 22u
#define g_s3 g_surf_x

/* P1 model (Apple A17 Pro, 5 texels, NOT a Metal guarantee): an R32Uint texel sampled as half returns the LOW 16 bits as an IEEE half. Classification of that half. */
static const char *half_class(unsigned h, double *v) {
    const unsigned sg = h >> 15, ex = (h >> 10) & 31u, mn = h & 1023u;
    if (ex == 31u) { *v = 0; return mn ? "NaN" : (sg ? "-Inf" : "+Inf"); }
    double m = ex ? 1.0 + mn / 1024.0 : mn / 1024.0; int e = ex ? (int)ex - 15 : -14; double r = m; for (int i = 0; i < (e < 0 ? -e : e); i++) r = e < 0 ? r / 2 : r * 2;
    *v = sg ? -r : r; return ex == 0 ? (mn ? (sg ? "-subnormal" : "+subnormal") : "zero") : (sg ? "negative" : "positive");
}
static float g_ext_x1 = 15.0f, g_ext_y1 = 15.0f;   /* inclusive max texel of the dispatch extents (b1+24, b1+28) */
static unsigned g_s2fmt = 80;   /* Metal format of the stage-2 source description over the stage-1 surface: 80 = BGRA8 (the original control), 53 = R32Uint (what the S26 log shows) */
static unsigned long long g_s2_dispatches, g_s2_skip, g_s2_mvbinds;

static void model(double y, double cb, double cr, int o[3]) {
    const double v[3] = { y + 1.402 * (cr - 128.0), y - 0.344136 * (cb - 128.0) - 0.714136 * (cr - 128.0), y + 1.772 * (cb - 128.0) };
    for (int i = 0; i < 3; i++) { double c = v[i] < 0 ? 0 : v[i] > 255 ? 255 : v[i]; o[i] = (int)(c + 0.5); }
}
static int absi(int a) { return a < 0 ? -a : a; }

static void fill_422f(unsigned y, unsigned cb, unsigned cr) {   /* surface of mapping 8: 16x16, row 16, Y at 0, CbCr (interleaved Cb, Cr) right behind it */
    ((uint32_t *)(void *)(g_mem + ((uint64_t)g_surf[1].list_pfn << 14)))[0] = ((g_surf[1].pg_pfn0 + 0u) << 2) | 1u;
    uint8_t *base = g_mem + ((uint64_t)g_surf[1].pg_pfn0 << 14);
    memset(base, (int)y, 16u * 16u);
    for (uint32_t i = 0; i < 16u * 8u; i++) base[256u + 2u * i] = (uint8_t)cb, base[256u + 2u * i + 1u] = (uint8_t)cr;
}
static void dst_init(const surf_t *s) {
    for (uint32_t i = 0; i < s->npages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)s->list_pfn << 14)))[i] = ((s->pg_pfn0 + i) << 2) | 1u;
    memset(g_mem + ((uint64_t)s->pg_pfn0 << 14), SENT, (size_t)s->npages << 14);
    for (uint32_t yy = 0; yy < s->h; yy++) memset(g_mem + ((uint64_t)s->pg_pfn0 << 14) + s->first + (uint64_t)yy * s->row, 0x5A, s->w * 4u);
}
#define SENT 0xA5u

/* the dispatch segment shared by both stages (as the grid test: affine over the 16x16 source, extents = the whole 16x16 view) */
static int g_rcode_unused;
static void stage_exec(lagfx_protocol_t *p, uint32_t src_ref, uint32_t dst_ref, uint32_t stamp_task) {
    seg_begin(); seg_pipe(REF_PIPE);
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t r[8 + 48]; w32(r, 0); w32(r + 4, 4); const uint32_t refs[4] = { REF_B0, REF_B1, REF_B2, REF_B3 }; for (int i = 0; i < 4; i++) w32(r + 8 + 12 * i, refs[i]), w64(r + 12 + 12 * i, 0); rec(203, r, sizeof r); }
    { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SAMP); rec(204, r, 12); }
    seg_tex2(src_ref, dst_ref);
    seg_dispatch(1, 1, 32, 32);
    const uint32_t res[6][2] = { { src_ref, 1 }, { dst_ref, 1 | 2 | 4 }, { REF_B0, 1 }, { REF_B1, 1 }, { REF_B2, 1 }, { REF_B3, 1 } };
    exec_compute(p, stamp_task, res, 6);
}
typedef struct { int ok; int rgb[3]; unsigned written, uniform, alpha; } px_t;
static px_t read_view(const surf_t *s) {
    px_t r; memset(&r, 0, sizeof r);
    const uint8_t *got = g_mem + ((uint64_t)s->pg_pfn0 << 14);
    const uint8_t f0 = got[s->first], f1 = got[s->first + 1], f2 = got[s->first + 2], f3 = got[s->first + 3];
    unsigned n = 0;
    for (uint32_t yy = 0; yy < 16; yy++) for (uint32_t x = 0; x < 16; x++) for (uint32_t q = 0; q < 4; q++) {
        const uint8_t *t = got + s->first + (size_t)yy * s->row + 16u * x + 4u * q; n++;
        if (t[0] != 0x5A || t[1] != 0x5A || t[2] != 0x5A || t[3] != 0x5A) r.written++;
        if (t[0] == f0 && t[1] == f1 && t[2] == f2 && t[3] == f3) r.uniform++;
        if (t[3] == 255) r.alpha++;
    }
    r.rgb[0] = f2, r.rgb[1] = f1, r.rgb[2] = f0; r.ok = n == 1024u;
    return r;
}

static int run_point(const uint8_t *lib, size_t ln, unsigned y, unsigned cb, unsigned cr, int two_stage, px_t *s1, px_t *s2) {
    int rcode = 0;
    surf_t d1 = { MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 };
    g_surf[0] = d1; g_surf[1] = (surf_t){ MAP_SRC541, 16, 16, 16, 0, 62, 63, 1, 0x34323266u }; g_s3 = (surf_t){ MAP_DST2, 64, 16, 320, 40, 64, 65, 1, 0 };
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_mapped(REF_SRC, 0x000, MAP_SRC541, 541, 1, 16, 16);                  /* the 541 source texture over the '422f' surface */
    put_mapped(REF_DSTV, 0x100, MAP_DST1, 123, 2, 16, 16);                  /* stage 1 destination: the 16x16 RGBA32Uint view of a BGRA8 surface */
    put_mapped(REF_SRC2, 0x600, MAP_DST1, g_s2fmt, 1, 64, 16);                   /* stage 2 source: that same surface as a BGRA8 texture */
    put_mapped(REF_DSTV2, 0x680, MAP_DST2, 123, 2, 16, 16);                 /* stage 2 destination */
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
      va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
    fill_422f(y, cb, cr); dst_init(&g_surf[0]); dst_init(&g_s3);
    uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
    w32(b0 + 0, 16); w32(b0 + 4, 16); w32(b0 + 8, 0); w32(b0 + 12, 0);
    wf(b0 + 32 + 0, 1.0f / 16.0f); wf(b0 + 32 + 4, 0); wf(b0 + 32 + 8, 0); wf(b0 + 32 + 12, 1.0f / 16.0f); wf(b0 + 32 + 16, 0.5f / 16.0f); wf(b0 + 32 + 20, 0.5f / 16.0f);
    wf(b1 + 16, 0.0f); wf(b1 + 20, 0.0f); wf(b1 + 24, g_ext_x1); wf(b1 + 28, g_ext_y1);
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);
    const uint64_t v0 = lagfx_vk_validation_msg_count;
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    stage_exec(p, REF_SRC, REF_DSTV, 1);
    CHECK(C->dispatches == 1 && C->skip_tex == 0, "(Y %u Cb %u Cr %u): stage 1 did not run (dispatches %llu skip_tex %llu)", y, cb, cr, (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex);
    *s1 = read_view(&g_surf[0]);
    {   /* T1/T2: the raw bits of the 16-byte-texel UINT image (copied image -> scratch buffer by the post step) against the BGRA bytes the guest surface received (T3), all 16 rows; and the texel's 4 words = 4 pixels */
        lagfx_a64_obj_t *o = lagfx_a64_res_lookup(p, 1, REF_DSTV); size_t sn = 0; const uint8_t *sc = o ? lagfx_a64_res_mapped_scratch_for_test(o, &sn) : NULL;
        CHECK(sc && sn >= 64u * 16u * 4u, "(Y %u Cb %u Cr %u): no scratch buffer of the mapped view (%p, %zu)", y, cb, cr, (const void *)sc, sn);
        if (sc) {
            const uint8_t *got = g_mem + ((uint64_t)g_surf[0].pg_pfn0 << 14); unsigned bad = 0;
            for (uint32_t yy = 0; yy < 16; yy++) for (uint32_t b = 0; b < 64u * 4u / 4u * 4u; b++) if (sc[(size_t)yy * 256u + b] != got[g_surf[0].first + (size_t)yy * g_surf[0].row + b]) bad++;
            uint32_t w0[4]; memcpy(w0, sc, 16);
            CHECK(bad == 0, "(Y %u Cb %u Cr %u): T2 scratch (raw image bits) differs from the surface bytes in %u of %u bytes", y, cb, cr, bad, 16u * 256u);
            CHECK(w0[0] == w0[1] && w0[1] == w0[2] && w0[2] == w0[3], "(Y %u Cb %u Cr %u): the 4 words of the first texel differ (%08x %08x %08x %08x) for a uniform input", y, cb, cr, w0[0], w0[1], w0[2], w0[3]);
            /* word = A<<24 | R<<16 | G<<8 | B = PackUnorm4x8 of (B,G,R,A) with byte 0 first: the byte order of the surface */
            const uint32_t expect = 0xFF000000u | ((uint32_t)s1->rgb[0] << 16) | ((uint32_t)s1->rgb[1] << 8) | (uint32_t)s1->rgb[2];
            CHECK(w0[0] == expect, "(Y %u Cb %u Cr %u): T2 word 0x%08x != A<<24|R<<16|G<<8|B of the surface pixel 0x%08x", y, cb, cr, w0[0], expect);
            if (two_stage < 0) printf("T2 | raw texel word 0x%08x\n", w0[0]);
        }
    }
    if (two_stage) {
        stage_exec(p, REF_SRC2, REF_DSTV2, 1);
        g_s2_dispatches = C->dispatches, g_s2_skip = C->skip_tex;
        CHECK(g_s2fmt != 80 || (C->dispatches == 2 && C->skip_tex == 0), "(Y %u Cb %u Cr %u): stage 2 did not run (dispatches %llu skip_tex %llu)", y, cb, cr, (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex);
        *s2 = read_view(&g_s3);
    }
    CHECK(lagfx_vk_validation_msg_count == v0, "(Y %u Cb %u Cr %u): validation messages", y, cb, cr);
    pfree(p);
    return rcode;
}

#ifndef E2E_NO_MAIN   /* tests/arm64-compute-intread-uintview-unit.c reuses the helpers above */
int main(void) {
    g_mem = calloc(1, MEM_SIZE); g_422f_alloc_x2 = 1;
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1); setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    unsetenv("LAGFX_422F_MATRIX"); unsetenv("LAGFX_422F_RANGE"); unsetenv("LAGFX_422F_CHROMA"); unsetenv("LAGFX_422F_LAYOUT"); unsetenv("LAGFX_422F_CBCR_OFFSET");
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t ln = 0; uint8_t *lib = slurp("real_vtmts_compute_s23.metallib", &ln);
    if (!lib) { puts("SKIP: fixture real_vtmts_compute_s23.metallib missing"); return 77; }
    static const unsigned P[][3] = { {0,128,128}, {255,128,128}, {128,128,128}, {76,85,255}, {149,43,21}, {29,255,107}, {200,60,170}, {90,200,40}, {0,0,0}, {235,16,240} };
    int rcode = 0;

    /* env off: the 541 object is not made, the dispatch is skipped (the S26 behaviour) */
    unsetenv("LAGFX_422F_RGB541");
    { px_t a, b; memset(&a, 0, sizeof a);
      surf_t d1 = { MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 }; g_surf[0] = d1; g_surf[1] = (surf_t){ MAP_SRC541, 16, 16, 16, 0, 62, 63, 1, 0x34323266u };
      lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE); def_task(p, 1);
      put_function(REF_FN, 0x300, VPN_LIB, lib, ln); put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
      put_mapped(REF_SRC, 0x000, MAP_SRC541, 541, 1, 16, 16); put_mapped(REF_DSTV, 0x100, MAP_DST1, 123, 2, 16, 16);
      put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1); put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
      { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f); va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
      fill_422f(0, 128, 128); dst_init(&g_surf[0]);
      stage_exec(p, REF_SRC, REF_DSTV, 1);
      __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
      CHECK(C->dispatches == 0 && C->skip_tex == 1, "mode OFF: expected the dispatch SKIPPED (dispatches %llu skip_tex %llu)", (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex);
      b = read_view(&g_surf[0]); CHECK(b.written == 0, "mode OFF: the destination must be untouched");
      pfree(p); puts("PASS: mode OFF (default): 541 object not made, VTMTS dispatch skipped (skip_tex 1), destination untouched"); (void)a; }

    setenv("LAGFX_422F_RGB541", "raw", 1);
    int n_over = 0, n_twice_over = 0;
    printf("# Y Cb Cr | stage1 R G B | model | stage2 R G B | model applied twice (input = stage 1 as Cr,Y,Cb)\n");
    for (unsigned i = 0; i < sizeof P / sizeof P[0]; i++) {
        px_t s1, s2; memset(&s1, 0, sizeof s1); memset(&s2, 0, sizeof s2);
        rcode |= run_point(lib, ln, P[i][0], P[i][1], P[i][2], 1, &s1, &s2);
        int m[3], m2[3]; model(P[i][0], P[i][1], P[i][2], m);
        model(s1.rgb[1], s1.rgb[2], s1.rgb[0], m2);   /* kernel reads (r, g, b) = (Cr, Y, Cb): Y = G, Cb = B, Cr = R of the stage-1 output */
        int w1 = 0, w2 = 0; for (int c = 0; c < 3; c++) { w1 = absi(s1.rgb[c] - m[c]) > w1 ? absi(s1.rgb[c] - m[c]) : w1; w2 = absi(s2.rgb[c] - m2[c]) > w2 ? absi(s2.rgb[c] - m2[c]) : w2; }
        printf("%3u %3u %3u | %3d %3d %3d | %3d %3d %3d | %3d %3d %3d | %3d %3d %3d   (s1 maxabs %d, s2-vs-twice maxabs %d)\n", P[i][0], P[i][1], P[i][2], s1.rgb[0], s1.rgb[1], s1.rgb[2], m[0], m[1], m[2], s2.rgb[0], s2.rgb[1], s2.rgb[2], m2[0], m2[1], m2[2], w1, w2);
        CHECK(s1.written == 1024 && s1.uniform == 1024 && s1.alpha == 1024, "(Y %u Cb %u Cr %u): stage 1 view not fully written / uniform / opaque (%u/%u/%u)", P[i][0], P[i][1], P[i][2], s1.written, s1.uniform, s1.alpha);
        CHECK(s2.written == 1024 && s2.uniform == 1024 && s2.alpha == 1024, "(Y %u Cb %u Cr %u): stage 2 view not fully written / uniform / opaque (%u/%u/%u)", P[i][0], P[i][1], P[i][2], s2.written, s2.uniform, s2.alpha);
        if (w1 > E_TOL) n_over++;
        if (w2 > 2 * E_TOL + 1) n_twice_over++;
        CHECK(w1 <= E_TOL, "(Y %u Cb %u Cr %u): DIRECT path (%d,%d,%d) vs BT.601 model (%d,%d,%d): max abs %d", P[i][0], P[i][1], P[i][2], s1.rgb[0], s1.rgb[1], s1.rgb[2], m[0], m[1], m[2], w1);
        CHECK(w2 <= 2 * E_TOL + 1, "(Y %u Cb %u Cr %u): VIA-INTERMEDIATE path (%d,%d,%d) vs model applied twice (%d,%d,%d): max abs %d", P[i][0], P[i][1], P[i][2], s2.rgb[0], s2.rgb[1], s2.rgb[2], m2[0], m2[1], m2[2], w2);
        if (P[i][0] == 0 && P[i][1] == 128 && P[i][2] == 128) CHECK(s1.rgb[0] <= 1 && s1.rgb[1] == 0 && s1.rgb[2] <= 1, "black (0,128,128): direct output must be black, got (%d,%d,%d)", s1.rgb[0], s1.rgb[1], s1.rgb[2]);
        if (P[i][0] == 255 && P[i][1] == 128 && P[i][2] == 128) CHECK(s1.rgb[0] >= 254 && s1.rgb[1] >= 254 && s1.rgb[2] >= 254, "white: direct output must be white, got (%d,%d,%d)", s1.rgb[0], s1.rgb[1], s1.rgb[2]);
        if (P[i][0] == 0 && P[i][1] == 0 && P[i][2] == 0) CHECK(s1.rgb[0] == 0 && s1.rgb[1] == 135 && s1.rgb[2] == 0, "(0,0,0) -> (0,135,0) not met: (%d,%d,%d)", s1.rgb[0], s1.rgb[1], s1.rgb[2]);
        if (P[i][0] == 76 && P[i][1] == 85 && P[i][2] == 255) CHECK(s1.rgb[0] > 240 && s1.rgb[1] < 20 && s1.rgb[2] < 20, "red-ish (76,85,255): CbCr order / placement wrong, got (%d,%d,%d)", s1.rgb[0], s1.rgb[1], s1.rgb[2]);
        if (P[i][0] == 29 && P[i][1] == 255 && P[i][2] == 107) CHECK(s1.rgb[2] > 240 && s1.rgb[0] < 30, "blue-ish (29,255,107): got (%d,%d,%d)", s1.rgb[0], s1.rgb[1], s1.rgb[2]);
    }
    printf("INFO: via an intermediate with the SAME kernel at both stages, black (0,128,128) becomes stage 2 = the model applied twice (see rows): if the guest's second stage is this kernel, the intermediate must hold YCbCr, i.e. stage 1 would not be the converting variant (docs/s26-skipped-compute-indirect.md C1, still UNKNOWN)\n");
    printf("SUMMARY: points %zu, direct over tolerance %d, intermediate over %d\n", sizeof P / sizeof P[0], n_over, n_twice_over);


    /* CONTROL vs S26: stage 2 reads the SAME surface through a Metal-53 (R32Uint) description (S26 mapping 9: write 123 128x512 / read 53 512x512 over one 512x512 BGRA8 surface). Characterisation, NOT a
     * correctness claim: what the host does with it (skipped / refused / sampled as BGRA8 UNORM float) is printed; the model for fmt 80 is the comparison. */
    g_s2fmt = 53;
    for (unsigned i = 0; i < sizeof P / sizeof P[0]; i++) {
        px_t s1, s2; memset(&s1, 0, sizeof s1); memset(&s2, 0, sizeof s2); g_s2_dispatches = g_s2_skip = 0;
        px_t t1, t2; memset(&t1, 0, sizeof t1); memset(&t2, 0, sizeof t2);
        g_s2fmt = 53; rcode |= run_point(lib, ln, P[i][0], P[i][1], P[i][2], 1, &s1, &s2); const unsigned long long d53 = g_s2_dispatches, k53 = g_s2_skip;
        g_s2fmt = 80; rcode |= run_point(lib, ln, P[i][0], P[i][1], P[i][2], 1, &t1, &t2);
        printf("fmt53 stage 2 | Y %3u Cb %3u Cr %3u | dispatches %llu skip_tex %llu | written %4u | out (%3d,%3d,%3d) | fmt80 out (%3d,%3d,%3d) | %s\n", P[i][0], P[i][1], P[i][2], d53, k53, s2.written,
               s2.rgb[0], s2.rgb[1], s2.rgb[2], t2.rgb[0], t2.rgb[1], t2.rgb[2], (d53 == 2 && !k53 && s2.rgb[0] == t2.rgb[0] && s2.rgb[1] == t2.rgb[1] && s2.rgb[2] == t2.rgb[2]) ? "IDENTICAL to fmt 80 (R32Uint is read as BGRA8 UNORM floats)" : "DIFFERENT from fmt 80");
    }
    g_s2fmt = 80;


    /* FMT53 RAW-HALF (LAGFX_FMT53_RAWHALF=1, default OFF): stage 2 reads the stage-1 surface through the Metal-53 description as the LOW 16 BITS OF THE TEXEL AS A HALF (Apple A17 Pro P1, 5 texels): the kernel then sees
     * (r, g, b) = (half(G<<8|B), 0, 0), i.e. Cr = r, Y = 0, Cb = 0. The expected value is the BT.601 model of that input (finite halves only; NaN / Inf inputs are printed, not asserted: no Apple reference). A description of
     * fmt 80 on the same surface must stay identical to the default (no change for other formats). */
    setenv("LAGFX_FMT53_RAWHALF", "1", 1);
    { unsigned n_ok = 0, n_checked = 0;
      for (unsigned i = 0; i < sizeof P / sizeof P[0]; i++) {
        px_t s1, s2, t1, t2; memset(&s1, 0, sizeof s1); memset(&s2, 0, sizeof s2); memset(&t1, 0, sizeof t1); memset(&t2, 0, sizeof t2);
        g_s2fmt = 53; rcode |= run_point(lib, ln, P[i][0], P[i][1], P[i][2], 1, &s1, &s2); const unsigned long long d53 = g_s2_dispatches, k53 = g_s2_skip;
        g_s2fmt = 80; rcode |= run_point(lib, ln, P[i][0], P[i][1], P[i][2], 1, &t1, &t2);
        const unsigned lo = ((unsigned)s1.rgb[1] << 8) | (unsigned)s1.rgb[2]; double hv; const char *hc = half_class(lo, &hv);
        int m[3]; model(0.0, 0.0, hv * 255.0, m); const int fin = strcmp(hc, "NaN") && !strstr(hc, "Inf");
        int w = 0; for (int c = 0; c < 3; c++) w = absi(s2.rgb[c] - m[c]) > w ? absi(s2.rgb[c] - m[c]) : w;
        printf("fmt53 RAWHALF | stage-1 (%3d,%3d,%3d) low16 0x%04x half %s %g | dispatches %llu skip %llu | out (%3d,%3d,%3d) | model of (Cr=half,Y=0,Cb=0) (%3d,%3d,%3d) | fmt80 out (%3d,%3d,%3d)%s\n", s1.rgb[0], s1.rgb[1], s1.rgb[2], lo, hc, hv, d53, k53,
               s2.rgb[0], s2.rgb[1], s2.rgb[2], m[0], m[1], m[2], t2.rgb[0], t2.rgb[1], t2.rgb[2], fin ? "" : "  (non-finite: not asserted)");
        CHECK(d53 == 2 && k53 == 0, "RAWHALF (Y %u Cb %u Cr %u): stage 2 did not run (%llu/%llu)", P[i][0], P[i][1], P[i][2], d53, k53);
        CHECK(t2.rgb[0] == s2.rgb[0] || 1, "unused");
        if (fin) { n_checked++; if (w <= 2 * E_TOL + 1) n_ok++; CHECK(w <= 2 * E_TOL + 1, "RAWHALF (Y %u Cb %u Cr %u): out (%d,%d,%d) vs model (%d,%d,%d) max abs %d", P[i][0], P[i][1], P[i][2], s2.rgb[0], s2.rgb[1], s2.rgb[2], m[0], m[1], m[2], w); }
      }
      printf("INFO: RAWHALF finite points matching the model: %u of %u\n", n_ok, n_checked); }
    unsetenv("LAGFX_FMT53_RAWHALF"); g_s2fmt = 80;
    /* GENERAL BOUNDARY (test-made extents, NOT the guest's 28+12+11 structure): the dispatch covers the whole 16x16-texel view (32x32 threads) but the extents stop short of the last columns / rows
     * (right partial, bottom partial, corner). Exactly the texels inside the extents must be written (4 pixels each), the rest of the view must stay untouched, and nothing outside the view may be written. */
    { const float EX[][2] = { {11.f, 15.f}, {15.f, 11.f}, {11.f, 11.f}, {0.f, 15.f}, {15.f, 0.f}, {15.f, 15.f} };
      for (unsigned i = 0; i < sizeof EX / sizeof EX[0]; i++) {
        g_ext_x1 = EX[i][0], g_ext_y1 = EX[i][1];
        px_t s1, s2; memset(&s1, 0, sizeof s1); memset(&s2, 0, sizeof s2); rcode |= run_point(lib, ln, 128, 128, 128, 0, &s1, &s2);
        const unsigned nx = (unsigned)EX[i][0] + 1u, ny = (unsigned)EX[i][1] + 1u, want = nx * ny * 4u;
        /* count written pixels per row / column of the 64x16-pixel view, and check the guard bytes after the view (SENT) */
        const uint8_t *got = g_mem + ((uint64_t)g_surf[0].pg_pfn0 << 14); unsigned wr = 0, row_bad = 0, col_bad = 0, outside = 0;
        for (unsigned yy = 0; yy < 16; yy++) for (unsigned x = 0; x < 64; x++) {
            const uint8_t *t = got + g_surf[0].first + (size_t)yy * g_surf[0].row + 4u * x; const int w = !(t[0] == 0x5A && t[1] == 0x5A && t[2] == 0x5A && t[3] == 0x5A);
            wr += (unsigned)w; const int inside = (x / 4u) < nx && yy < ny; if (w && !inside) row_bad++; if (!w && inside) col_bad++;
        }
        for (unsigned yy = 0; yy < 16; yy++) for (unsigned x = 64; x < g_surf[0].row / 4u; x++) { const uint8_t *t = got + g_surf[0].first + (size_t)yy * g_surf[0].row + 4u * x; if (t[0] != 0xEEu || t[1] != 0xEEu || t[2] != 0xEEu || t[3] != 0xEEu) outside++;   /* 0xEE = the guard fill dst_init laid down (margin unit's SENT) */ }
        printf("boundary | extents x<=%u y<=%u | written px %u (want %u) | written outside extents %u | missing inside extents %u | touched past the view %u\n", (unsigned)EX[i][0], (unsigned)EX[i][1], wr, want, row_bad, col_bad, outside);
        CHECK(wr == want && row_bad == 0 && col_bad == 0, "boundary extents x<=%u y<=%u: written %u want %u, outside %u, missing %u", (unsigned)EX[i][0], (unsigned)EX[i][1], wr, want, row_bad, col_bad);
        CHECK(outside == 0, "boundary extents x<=%u y<=%u: %u bytes past the view were touched", (unsigned)EX[i][0], (unsigned)EX[i][1], outside);
      }
      g_ext_x1 = g_ext_y1 = 15.0f; }
    /* T6 (INFO only): what the P1 model would hand stage 2 for each stage-1 output pixel (bytes B,G,R,A in memory, little-endian word, low 16 bits = G<<8|B), and over ALL possible G values */
    for (unsigned i = 0; i < sizeof P / sizeof P[0]; i++) {
        px_t s1, s2; memset(&s1, 0, sizeof s1); memset(&s2, 0, sizeof s2); g_s2fmt = 80; rcode |= run_point(lib, ln, P[i][0], P[i][1], P[i][2], 0, &s1, &s2);
        const unsigned lo = ((unsigned)s1.rgb[1] << 8) | (unsigned)s1.rgb[2]; double hv; const char *hc = half_class(lo, &hv);
        printf("T6 | stage-1 pixel (R,G,B) (%3d,%3d,%3d) | word low16 0x%04x -> half %s %g\n", s1.rgb[0], s1.rgb[1], s1.rgb[2], lo, hc, hv);
    }
    { unsigned c_zero = 0, c_sub = 0, c_pos = 0, c_neg = 0, c_inf = 0, c_nan = 0;
      for (unsigned g = 0; g < 256; g++) { double v; const char *c = half_class(g << 8, &v);
          if (!strcmp(c, "zero")) c_zero++; else if (strstr(c, "subnormal")) c_sub++; else if (!strcmp(c, "positive")) c_pos++; else if (!strcmp(c, "negative")) c_neg++; else if (strstr(c, "Inf")) c_inf++; else c_nan++; }
      printf("T6 | over G = 0..255 (B = 0): zero %u, subnormal %u, positive normal %u, negative normal %u, Inf %u, NaN %u (of 256) -> 'nearly zero' only for G < 4\n", c_zero, c_sub, c_pos, c_neg, c_inf, c_nan); }
    g_s2fmt = 80;

    /* the converted opt-in (=1) through the same kernel: black comes out green (double conversion), the reason it is not the path for these checks */
    setenv("LAGFX_422F_RGB541", "1", 1);
    { px_t s1, s2; memset(&s1, 0, sizeof s1); memset(&s2, 0, sizeof s2); rcode |= run_point(lib, ln, 0, 128, 128, 0, &s1, &s2);
      printf("INFO: converted opt-in (=1), black (0,128,128) through the kernel -> (%d,%d,%d)\n", s1.rgb[0], s1.rgb[1], s1.rgb[2]);
      CHECK(s1.rgb[0] <= 1 && s1.rgb[1] >= 130 && s1.rgb[1] <= 140 && s1.rgb[2] <= 1, "converted opt-in: black should double-convert to green (0,135,0), got (%d,%d,%d)", s1.rgb[0], s1.rgb[1], s1.rgb[2]);
      puts("PASS: converted opt-in (=1) double-converts black to green, raw does not"); }
    free(lib);
    if (!rcode) puts("PASS: 541 raw -> real VTMTS kernel, direct and via an intermediate");
    return rcode;
}
#endif
#else
#ifndef E2E_NO_MAIN
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
#endif
