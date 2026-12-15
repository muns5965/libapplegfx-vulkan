/* Independent expected values for what the REAL VTMTSComputeFunction returns for samples OUTSIDE the source texture, per sampler address mode, through the executor's compute path
 * (lavapipe; same harness as arm64-compute-vtmts-margin-unit.c, whose source is included). Diagnostic evidence for docs/vtmts-capture-analysis-plan.md hypothesis H1: it changes NO
 * behaviour and enables nothing - it only pins down what the shipped sampler decode / default sampler produce.
 *
 * Source: uniform RGBA16F 16x16 texel (r,g,b) = (0.75, 0.625, 0.375), a = 1. Destination: 64x16 BGRA pixels (the 16x16 RGBA32Uint 4:1 view), extents = the whole view. Pixel (X, Y) of the
 * destination samples the source at u = X*a + Y*c + tx, v = X*b + Y*d + ty (INFERRED cbuf-0 layout: floats at byte 32 = a, b, c, d, tx, ty; THIS TEST makes it asymmetric, so it verifies the
 * assignment of a, b, c, d, tx, ty: a wrong assignment moves the in / out boundary and the test fails).
 * Expected value of a pixel (independent CPU model, kernel colour math from the AIR, +-3 per byte):
 *   - sample fully inside the texture (texel coordinate 0..15, no neighbour outside): the kernel output of the source colour,
 *   - sample fully outside (texel coordinate <= -1 or >= 16): clamp_to_edge / repeat -> the source colour again (uniform image); clamp_to_zero / border colour transparent or opaque black ->
 *     kernel output of sample (0,0,0) = (B,G,R,A) (0,135,0,255), the S26 "green L" value; border colour opaque white -> kernel output of (1,1,1),
 *   - pixels whose bilinear footprint straddles the edge are not checked (partial blend).
 * No table (default sampler = LINEAR, CLAMP_TO_EDGE, arm64_compute.c) is a case of its own. Counts of checked in / out pixels are asserted so the test cannot pass vacuously.
 * SPDX-License-Identifier: MIT */
#undef NDEBUG
#define main margin_main_unused
#include "arm64-compute-vtmts-margin-unit.c"
#undef main
#ifdef LAGFX_HAVE_VULKAN

typedef enum { M_EDGE = 0, M_REPEAT = 2, M_ZERO = 4, M_BORDER = 5 } smode_t;   /* Metal address mode numbers of the guest sampler word (arm64_sampler.h, INFER) */
typedef struct {
    const char *name; bool table; smode_t mode; uint32_t border;   /* border: descriptor border colour 0 transparent black, 1 opaque black, 2 opaque white */
    float a, b, c, d, tx, ty;
    int exp_out;                                                    /* 0: out-of-range samples give the source colour, 1: black sample, 2: white sample */
    uint32_t min_in, min_out;                                       /* minimum number of checked in / out pixels (non-vacuous) */
} scase_t;

static int run_s(const scase_t *kc, const uint8_t *lib, size_t ln) {
    int rcode = 0;
    surf_t s = { 7, 64, 16, 320, 40, 60, 61, 1, 0 };
    g_surf[0] = s; g_surf[1].w = 0;
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_texture(REF_SRC, 0x000, 16, 16, 115 /* RGBA16Float */, 8, VPN_SRC);
    put_mapped(REF_DSTV, 0x100, 7, 123, 2, 16, 16);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    if (kc->table) {
        const uint32_t am = (uint32_t)kc->mode;
        uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP);
        w32(so + 12, 0x84000000u | 1u | 1u << 2 | am << 8 | am << 12 | am << 16 | kc->border << 20); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
        va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500);
    }
    const float CR = 0.75f, CG = 0.625f, CB = 0.375f;
    { uint16_t px[4] = { f2h(CR), f2h(CG), f2h(CB), f2h(1.0f) }; uint8_t sb[16 * 16 * 8]; for (int i = 0; i < 16 * 16; i++) memcpy(sb + 8 * i, px, 8); va_write((uint64_t)VPN_SRC << 14, sb, sizeof sb); }
    for (uint32_t i = 0; i < s.npages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)s.list_pfn << 14)))[i] = ((s.pg_pfn0 + i) << 2) | 1u;
    memset(g_mem + ((uint64_t)s.pg_pfn0 << 14), SENT, (size_t)s.npages << 14);
    for (uint32_t y = 0; y < s.h; y++) memset(g_mem + ((uint64_t)s.pg_pfn0 << 14) + s.first + (uint64_t)y * s.row, 0x00, s.w * 4u);
    uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
    w32(b0 + 0, 16); w32(b0 + 4, 16);
    wf(b0 + 32 + 0, kc->a); wf(b0 + 32 + 4, kc->b); wf(b0 + 32 + 8, kc->c); wf(b0 + 32 + 12, kc->d); wf(b0 + 32 + 16, kc->tx); wf(b0 + 32 + 20, kc->ty);
    wf(b1 + 16, 0.0f); wf(b1 + 20, 0.0f); wf(b1 + 24, 15.0f); wf(b1 + 28, 15.0f);
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);
    seg_begin(); seg_pipe(REF_PIPE);
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t r[8 + 48]; w32(r, 0); w32(r + 4, 4); const uint32_t refs[4] = { REF_B0, REF_B1, REF_B2, REF_B3 }; for (int i = 0; i < 4; i++) w32(r + 8 + 12 * i, refs[i]), w64(r + 12 + 12 * i, 0); rec(203, r, sizeof r); }
    if (kc->table) { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SAMP); rec(204, r, 12); }
    seg_tex2(REF_SRC, REF_DSTV);
    seg_dispatch(1, 1, 32, 32);
    const uint32_t res[6][2] = { { REF_SRC, 1 }, { REF_DSTV, 1 | 2 | 4 }, { REF_B0, 1 }, { REF_B1, 1 }, { REF_B2, 1 }, { REF_B3, 1 } };
    lagfx_a64_cmp_sampler_stats_reset();
    uint64_t v0 = lagfx_vk_validation_msg_count;
    exec_compute(p, 1, res, 6);
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    const lagfx_a64_cmp_sampler_stats_t *S = lagfx_a64_cmp_sampler_stats();
    CHECK(C->dispatches == 1 && C->mv_binds == 1 && !C->skip_tex, "%s: the dispatch did not run (dispatches %llu skip_tex %llu)", kc->name, (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex);
    CHECK(kc->table ? (S->table_binds == 1u && S->default_unset == 1u) : (S->table_binds == 0u && S->default_unset == 2u), "%s: sampler path (table_binds %u default_unset %u)", kc->name, S->table_binds, S->default_unset);
    CHECK(lagfx_vk_validation_msg_count == v0, "%s: validation messages", kc->name);
    const uint32_t src_px = ref_pack(CR, CG, CB), blk_px = ref_pack(0, 0, 0), wht_px = ref_pack(1, 1, 1);
    const uint32_t out_px = kc->exp_out == 0 ? src_px : kc->exp_out == 1 ? blk_px : wht_px;
    const uint8_t *got = g_mem + ((uint64_t)s.pg_pfn0 << 14);
    unsigned in_n = 0, out_n = 0, bad_in = 0, bad_out = 0, shown = 0;
    for (uint32_t Y = 0; Y < 16; Y++) for (uint32_t X = 0; X < 64; X++) {
        const double u = (double)X * kc->a + (double)Y * kc->c + kc->tx, v = (double)X * kc->b + (double)Y * kc->d + kc->ty;
        const double tu = u * 16.0, tv = v * 16.0;   /* texel space; the image is 16x16 */
        const bool in = tu >= 0.5 + 0.15 && tu <= 15.5 - 0.15 && tv >= 0.5 + 0.15 && tv <= 15.5 - 0.15;       /* footprint wholly inside the texels (margin against half-float coordinate rounding) */
        const bool out = tu <= -0.5 - 0.15 || tu >= 16.5 + 0.15 || tv <= -0.5 - 0.15 || tv >= 16.5 + 0.15;   /* wholly outside */
        if (!in && !out) continue;
        const uint8_t *t = got + s.first + (size_t)Y * s.row + 4u * X;
        const uint32_t want = in ? src_px : out_px;
        bool ok = true;
        for (int c = 0; c < 4; c++) { int dlt = (int)t[c] - (int)((want >> (8 * c)) & 0xff); if (dlt < -3 || dlt > 3) ok = false; }
        if (in) { in_n++; bad_in += !ok; } else { out_n++; bad_out += !ok; }
        if (!ok && shown++ < 4) printf("  px (%u,%u) u=%.4f v=%.4f %s got B%u G%u R%u A%u want %08x\n", X, Y, u, v, in ? "IN" : "OUT", t[0], t[1], t[2], t[3], want);
    }
    printf("%s: checked %u inside / %u outside pixels, wrong %u / %u\n", kc->name, in_n, out_n, bad_in, bad_out);
    CHECK(in_n >= kc->min_in && out_n >= kc->min_out, "%s: too few checked pixels (%u in, %u out): the case would pass vacuously", kc->name, in_n, out_n);
    CHECK(!bad_in && !bad_out, "%s: %u inside / %u outside pixels differ from the model", kc->name, bad_in, bad_out);
    pfree(p);
    return rcode;
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t ln = 0; uint8_t *lib = slurp("real_vtmts_compute_s23.metallib", &ln);
    if (!lib) { puts("SKIP: fixture real_vtmts_compute_s23.metallib missing"); return 77; }
    int rc = 0;
    /* X axis, right edge: u = (X + 0.5) / 32 (X <= 30 inside, X >= 33 outside), v = (Y + 0.5) / 16 (texel centres), a != d and tx != ty on purpose */
    #define XR 1.0f / 32, 0, 0, 1.0f / 16, 0.5f / 32, 0.5f / 16
    /* X axis, left edge: u = (X - 31.5) / 32 (X <= 30 outside on the NEGATIVE side, X >= 33 inside) */
    #define XL 1.0f / 32, 0, 0, 1.0f / 16, -31.5f / 32, 0.5f / 16
    /* Y axis: u = 0.25 + X / 128 (always inside), v = (Y + 0.5) / 8 (Y <= 7 inside, Y >= 8 outside) */
    #define YB 1.0f / 128, 0, 0, 1.0f / 8, 0.25f, 0.5f / 8
    const scase_t cases[] = {
        { "A default sampler (no table: LINEAR, CLAMP_TO_EDGE), right edge",                    false, M_EDGE, 0, XR, 0, 300, 400 },
        { "B table clamp_to_edge, right edge",                                                  true,  M_EDGE, 0, XR, 0, 300, 400 },
        { "C table clamp_to_zero, right edge: out-of-range sample = 0 -> (0,135,0,255)",        true,  M_ZERO, 0, XR, 1, 300, 400 },
        { "D table clamp_to_zero, left edge (negative coordinates)",                            true,  M_ZERO, 0, XL, 1, 300, 400 },
        { "E table clamp_to_zero, bottom edge (Y axis)",                                        true,  M_ZERO, 0, YB, 1, 500, 300 },
        { "F table clamp_to_border_color opaque black",                                         true,  M_BORDER, 1, XR, 1, 300, 400 },
        { "G table clamp_to_border_color opaque white",                                         true,  M_BORDER, 2, XR, 2, 300, 400 },
        { "H table repeat: wraps to image texels, never zero",                                  true,  M_REPEAT, 0, XR, 0, 300, 400 },
        { "I clamp_to_edge, bottom edge (Y axis)",                                              true,  M_EDGE, 0, YB, 0, 500, 300 },
        /* layout probes: only c (u per row) resp. only b (v per pixel) non-zero; a wrong assignment of the cbuf floats moves the boundary */
        { "J layout: c at +40 (u += Y*c): u = (Y + 0.5) / 8, v constant, clamp_to_zero",         true,  M_ZERO, 0, 0, 0, 1.0f / 8, 0, 0.5f / 8, 0.5f, 1, 400, 400 },
        { "K layout: b at +36 (v += X*b): v = (X + 0.5) / 32, u constant, clamp_to_zero",        true,  M_ZERO, 0, 0, 1.0f / 32, 0, 0, 0.5f, 0.5f / 32, 1, 300, 400 },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) rc |= run_s(&cases[i], lib, ln);
    if (!rc) puts("PASS: real VTMTSComputeFunction: out-of-range samples return the edge texel (default / clamp_to_edge / repeat) or the border value (clamp_to_zero / border colour -> (0,135,0,255) for black) exactly as the CPU model says; cbuf-0 affine layout a,b,c,d,tx,ty confirmed");
    return rc;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
