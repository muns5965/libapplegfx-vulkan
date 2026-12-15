/* VTMTS YCbCr -> RGB colour math of the REAL VTMTSComputeFunction over a grid of (Y, Cb, Cr) code values, against an INDEPENDENT expected-value model
 * (docs/vtmts-ycbcr-grid-check.md). Same harness as arm64-compute-vtmts-margin-unit.c (included below, its main renamed): the kernel is dispatched through the ARM64 compute
 * segment executor on lavapipe, its source is a uniform RGBA16Float 16x16 texture, its destination the 16x16 RGBA32Uint 4:1 view of a BGRA8 mapped surface, extents = the whole view,
 * the S26-style sampler table (tag 204, normalized / linear / clamp to edge). Host CPU-model check on lavapipe: NOT Apple GPU evidence, no Metal oracle.
 *
 * Input convention (read from the AIR of the kernel: v0 = g, v1 = b - .5, v2 = r - .5 feed the Y, Cb and Cr terms): the source texel is (r, g, b) = (Cr, Y, Cb) / 255, each rounded
 * to half (round to nearest even). The kernel itself is not consulted for the expected values.
 *
 * Expected model (written from the BT.601 full-range equations; NOT copied from the kernel or from the margin test's ref_pack):
 *   R = Y + 1.402 (Cr - 128),  G = Y - 0.344136 (Cb - 128) - 0.714136 (Cr - 128),  B = Y + 1.772 (Cb - 128),  clamp to [0, 255], round to nearest.
 * Diagnostic models (used only to ATTRIBUTE a difference, never as the expectation):
 *   half-input: the same equations on the half-rounded normalised inputs (times 255, no integer rounding of the inputs): isolates the half-precision of the source texel;
 *   centre 127.5: the same equations with the chroma centre 127.5 (the value the kernel's .5 offset implies on 8-bit codes).
 *
 * Tolerance: |kernel - model| <= 1 per channel and per byte of every one of the 1024 pixels of the view (all pixels must equal each other, must all be written, alpha 255).
 * Named expectations, EXACT: (Y,Cb,Cr) = (0,0,0) -> (R,G,B) = (0,135,0); (0,128,128) -> (0,0,0).
 * SPDX-License-Identifier: MIT */
#undef NDEBUG
#define main ycbcr_margin_main_unused
#include "arm64-compute-vtmts-margin-unit.c"
#undef main
#ifdef LAGFX_HAVE_VULKAN

#define YCC_TOL 1

static const unsigned k_grid_y[] = { 0, 16, 64, 128, 235, 255 };
static const unsigned k_grid_c[] = { 0, 16, 64, 128, 192, 240, 255 };

/* round to nearest even (IEEE binary16 via the compiler's _Float16) */
static float ycc_half(float x) { return (float)(_Float16)x; }

/* BT.601 full range on 8-bit code values; centre = 128 (the model) or 127.5 (diagnostic). out = R, G, B, clamped to [0, 255], rounded to nearest. */
static void ycc_model(double y, double cb, double cr, double centre, int out[3]) {
    const double r = y + 1.402 * (cr - centre);
    const double g = y - 0.344136 * (cb - centre) - 0.714136 * (cr - centre);
    const double b = y + 1.772 * (cb - centre);
    const double v[3] = { r, g, b };
    for (int i = 0; i < 3; i++) {
        double c = v[i] < 0.0 ? 0.0 : v[i] > 255.0 ? 255.0 : v[i];
        out[i] = (int)(c + 0.5);
    }
}

/* the same equations on the half-rounded normalised inputs (the texel the kernel really samples), no integer rounding of the inputs */
static void ycc_model_half(unsigned y, unsigned cb, unsigned cr, int out[3]) {
    const double yh = (double)ycc_half((float)y / 255.0f) * 255.0;
    const double cbh = (double)ycc_half((float)cb / 255.0f) * 255.0;
    const double crh = (double)ycc_half((float)cr / 255.0f) * 255.0;
    ycc_model(yh, cbh, crh, 128.0, out);
}

typedef struct { int r, g, b; unsigned pixels, uniform, written, alpha255; uint64_t dispatches, mv_binds, copy_in, copy_out, skip_tex, table_binds; } ycc_out_t;

/* one grid point: uniform source (r, g, b) = (Cr, Y, Cb) / 255 in half; the 16x16 view of 4 pixels per texel is checked pixel by pixel */
static int run_ycc_point(const uint8_t *lib, size_t ln, unsigned y, unsigned cb, unsigned cr, ycc_out_t *o) {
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
    {   /* sampler table entry (as the S26 segments): normalized, linear, clamp to edge */
        uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
        va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500);
    }
    {   /* uniform source texel (r, g, b, a) = (Cr, Y, Cb, 1) / 255, each rounded to half */
        uint16_t px[4];
        const float src[4] = { (float)cr / 255.0f, (float)y / 255.0f, (float)cb / 255.0f, 1.0f };
        for (int i = 0; i < 4; i++) { float h = ycc_half(src[i]); uint16_t hb; { _Float16 t = (_Float16)h; memcpy(&hb, &t, 2); } px[i] = hb; }
        uint8_t sb[16 * 16 * 8];
        for (int i = 0; i < 16 * 16; i++) memcpy(sb + 8 * i, px, 8);
        va_write((uint64_t)VPN_SRC << 14, sb, sizeof sb);
    }
    /* guest surface: the texel area holds the sentinel 0x5A before the dispatch, so an unwritten pixel is visible */
    for (uint32_t i = 0; i < s.npages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)s.list_pfn << 14)))[i] = ((s.pg_pfn0 + i) << 2) | 1u;
    memset(g_mem + ((uint64_t)s.pg_pfn0 << 14), SENT, (size_t)s.npages << 14);
    for (uint32_t yy = 0; yy < s.h; yy++) memset(g_mem + ((uint64_t)s.pg_pfn0 << 14) + s.first + (uint64_t)yy * s.row, 0x5A, s.w * 4u);
    /* affine: pixel (X, Y) of the view samples the texel centre of the 16x16 source (the uniform texel, any interior sample gives the same value) */
    uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
    w32(b0 + 0, 16); w32(b0 + 4, 16); w32(b0 + 8, 0); w32(b0 + 12, 0);
    wf(b0 + 32 + 0, 1.0f / 16.0f); wf(b0 + 32 + 4, 0); wf(b0 + 32 + 8, 0); wf(b0 + 32 + 12, 1.0f / 16.0f); wf(b0 + 32 + 16, 0.5f / 16.0f); wf(b0 + 32 + 20, 0.5f / 16.0f);
    wf(b1 + 16, 0.0f); wf(b1 + 20, 0.0f); wf(b1 + 24, 15.0f); wf(b1 + 28, 15.0f);   /* extents = the whole view */
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);
    seg_begin(); seg_pipe(REF_PIPE);
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t r[8 + 48]; w32(r, 0); w32(r + 4, 4); const uint32_t refs[4] = { REF_B0, REF_B1, REF_B2, REF_B3 }; for (int i = 0; i < 4; i++) w32(r + 8 + 12 * i, refs[i]), w64(r + 12 + 12 * i, 0); rec(203, r, sizeof r); }
    { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SAMP); rec(204, r, 12); }
    seg_tex2(REF_SRC, REF_DSTV);
    seg_dispatch(1, 1, 32, 32);
    const uint32_t res[6][2] = { { REF_SRC, 1 }, { REF_DSTV, 1 | 2 | 4 }, { REF_B0, 1 }, { REF_B1, 1 }, { REF_B2, 1 }, { REF_B3, 1 } };
    lagfx_a64_cmp_sampler_stats_reset();
    uint64_t v0 = lagfx_vk_validation_msg_count;
    exec_compute(p, 1, res, 6);
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    const lagfx_a64_cmp_sampler_stats_t *S = lagfx_a64_cmp_sampler_stats();
    o->dispatches = C->dispatches; o->mv_binds = C->mv_binds; o->copy_in = C->mv_copy_in; o->copy_out = C->mv_copy_out; o->skip_tex = C->skip_tex; o->table_binds = S->table_binds;
    const uint8_t *got = g_mem + ((uint64_t)s.pg_pfn0 << 14);
    const uint8_t first_px0 = got[s.first], first_px1 = got[s.first + 1], first_px2 = got[s.first + 2], first_px3 = got[s.first + 3];
    o->pixels = 0; o->uniform = 0; o->written = 0; o->alpha255 = 0;
    for (uint32_t yy = 0; yy < 16; yy++) for (uint32_t x = 0; x < 16; x++) for (uint32_t px = 0; px < 4; px++) {
        const uint8_t *t = got + s.first + (size_t)yy * s.row + 16u * x + 4u * px;
        o->pixels++;
        if (t[0] != 0x5A || t[1] != 0x5A || t[2] != 0x5A || t[3] != 0x5A) o->written++;
        if (t[0] == first_px0 && t[1] == first_px1 && t[2] == first_px2 && t[3] == first_px3) o->uniform++;
        if (t[3] == 255) o->alpha255++;
    }
    o->b = first_px0; o->g = first_px1; o->r = first_px2;   /* memory order B G R A */
    CHECK(o->dispatches == 1 && o->mv_binds == 1 && o->copy_in == 1 && o->copy_out == 1 && o->skip_tex == 0, "(Y %u Cb %u Cr %u): the dispatch did not run as a mapped-view dispatch", y, cb, cr);
    CHECK(o->table_binds == 1u, "(Y %u Cb %u Cr %u): sampler table not bound", y, cb, cr);
    CHECK(lagfx_vk_validation_msg_count == v0, "(Y %u Cb %u Cr %u): validation messages", y, cb, cr);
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
    int rcode = 0;
    unsigned n_points = 0, n_over_tol = 0, n_over_tol_centre = 0, max_abs = 0, max_abs_centre = 0, max_abs_half = 0;
    printf("# Y Cb Cr | kernel R G B | model R G B | maxabs | differing channels | half-input model | centre-127.5 model | written uniform alpha\n");
    for (unsigned iy = 0; iy < sizeof k_grid_y / sizeof k_grid_y[0]; iy++)
    for (unsigned icb = 0; icb < sizeof k_grid_c / sizeof k_grid_c[0]; icb++)
    for (unsigned icr = 0; icr < sizeof k_grid_c / sizeof k_grid_c[0]; icr++) {
        const unsigned y = k_grid_y[iy], cb = k_grid_c[icb], cr = k_grid_c[icr];
        ycc_out_t o; memset(&o, 0, sizeof o);
        rcode |= run_ycc_point(lib, ln, y, cb, cr, &o);
        int m[3], mh[3], mc[3];
        ycc_model(y, cb, cr, 128.0, m);
        ycc_model_half(y, cb, cr, mh);
        ycc_model(y, cb, cr, 127.5, mc);
        const int kv[3] = { o.r, o.g, o.b };
        int worst = 0; char diffs[16] = ""; int dsum = 0;
        int wc = 0, wh = 0;
        for (int c = 0; c < 3; c++) {
            const int d = kv[c] - m[c], ad = d < 0 ? -d : d;
            if (ad > worst) worst = ad;
            if (d) { dsum++; strcat(diffs, c == 0 ? "R" : c == 1 ? "G" : "B"); }
            const int dc = kv[c] - mc[c]; if ((dc < 0 ? -dc : dc) > wc) wc = dc < 0 ? -dc : dc;
            const int dh = kv[c] - mh[c]; if ((dh < 0 ? -dh : dh) > wh) wh = dh < 0 ? -dh : dh;
        }
        if (!dsum) strcpy(diffs, "-");
        n_points++;
        if (worst > max_abs) max_abs = worst;
        if (worst > YCC_TOL) n_over_tol++;
        if (wc > max_abs_centre) max_abs_centre = wc;
        if (wc > YCC_TOL) n_over_tol_centre++;
        if (wh > max_abs_half) max_abs_half = wh;
        printf("%3u %3u %3u | %3d %3d %3d | %3d %3d %3d | %d | %s | %3d %3d %3d | %3d %3d %3d | %u/%u %s %u/%u\n",
               y, cb, cr, o.r, o.g, o.b, m[0], m[1], m[2], worst, diffs, mh[0], mh[1], mh[2], mc[0], mc[1], mc[2],
               o.written, o.pixels, o.uniform == o.pixels ? "uniform" : "NOT-UNIFORM", o.alpha255, o.pixels);
        CHECK(o.written == o.pixels, "(Y %u Cb %u Cr %u): %u of %u pixels not written", y, cb, cr, o.pixels - o.written, o.pixels);
        CHECK(o.uniform == o.pixels, "(Y %u Cb %u Cr %u): %u of %u pixels differ from the first pixel", y, cb, cr, o.pixels - o.uniform, o.pixels);
        CHECK(o.alpha255 == o.pixels, "(Y %u Cb %u Cr %u): alpha not 255 on all pixels", y, cb, cr);
        CHECK(worst <= YCC_TOL, "(Y %u Cb %u Cr %u): kernel (%d,%d,%d) vs BT.601 model (%d,%d,%d): max abs %d > %d", y, cb, cr, o.r, o.g, o.b, m[0], m[1], m[2], worst, YCC_TOL);
        if (y == 0 && cb == 0 && cr == 0) CHECK(o.r == 0 && o.g == 135 && o.b == 0, "named expectation (0,0,0) -> (0,135,0) not met: got (%d,%d,%d)", o.r, o.g, o.b);
        if (y == 0 && cb == 128 && cr == 128) CHECK(o.r == 0 && o.g == 0 && o.b == 0, "named expectation (0,128,128) -> (0,0,0) not met: got (%d,%d,%d)", o.r, o.g, o.b);
    }
    printf("SUMMARY: points %u; tolerance +-%d vs BT.601 model: %u points over, max abs %u; diagnostic centre-127.5 model: %u points over, max abs %u; half-input model max abs %u\n",
           n_points, YCC_TOL, n_over_tol, max_abs, n_over_tol_centre, max_abs_centre, max_abs_half);
    free(lib);
    return rcode;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
