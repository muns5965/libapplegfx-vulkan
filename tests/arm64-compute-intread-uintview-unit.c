/* The S26 fmt 53 consumer: the REAL integer VTMTS kernel (lib c77834ba..., texture2d<uint, read> -> texture2d<uint, write>, fixture real_vtmts_intread_s26.metallib) run on lavapipe with
 * validation, source = a mapped BGRA8 surface described as Metal 53 (R32Uint), destination = Metal 123 over a second BGRA8 surface.
 * Phase A (LAGFX_FMT53_UINTVIEW unset): the source is bound with its ordinary BGRA8 UNORM view while the module's image type is unsigned integer -> the validation layer is EXPECTED to complain (informational count,
 *   not asserted: it is the control showing why the view matters; a driver without the layer prints 0).
 * Phase B (LAGFX_FMT53_UINTVIEW=1): the source gets an R32_UINT view -> the dispatch runs (dispatches 1, nothing skipped) with NO validation message, and exactly one R32_UINT view is made.
 * The kernel's parameter buffers are zero filled (the real layout of VTMTSScaleAndOffset is not modelled), so the PIXELS written are NOT asserted: this test shows type/view compatibility and execution only.
 * Host test, lavapipe, no Apple GPU. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define E2E_NO_MAIN 1
#include "arm64-compute-vtmts-541-e2e-unit.c"
#ifdef LAGFX_HAVE_VULKAN

extern void (*lagfx_vk_validation_hook)(const char *msg);
static char g_firstmsg[1200];
static int g_saw_07753;
static void vhook(const char *m) { if (!g_firstmsg[0]) snprintf(g_firstmsg, sizeof g_firstmsg, "%s", m); if (strstr(m, "VUID-vkCmdDispatch-format-07753")) g_saw_07753++; }

extern int lagfx_a64_test_img_fail_stage;
extern int lagfx_a64_test_fmt53_view_fail;
static int run_phase(const uint8_t *lib, size_t ln, int uintview, uint64_t *msgs, unsigned long long *views, int refuse) {   /* refuse: 0 normal, 1 first vkCreateImage fails, 2 the fmt 53 vkCreateImageView fails */
    int rcode = 0;
    if (uintview) setenv("LAGFX_FMT53_UINTVIEW", uintview == 2 ? "auto" : "1", 1); else unsetenv("LAGFX_FMT53_UINTVIEW");
    g_surf[0] = (surf_t){ MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 };   /* source surface (BGRA8 64x16), read as Metal 53 */
    g_s3 = (surf_t){ MAP_DST2, 64, 16, 320, 40, 64, 65, 1, 0 };         /* destination surface */
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_mapped(REF_SRC2, 0x600, MAP_DST1, 53, 1, 64, 16);      /* the source: R32Uint description over the BGRA8 surface */
    put_mapped(REF_DSTV2, 0x680, MAP_DST2, 123, 2, 16, 16);    /* the destination: RGBA32Uint view (4 pixels per texel) */
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
      va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
    { uint8_t *src = g_mem + ((uint64_t)g_surf[0].pg_pfn0 << 14) + g_surf[0].first;   /* a distinct 32-bit word per texel */
      for (uint32_t y = 0; y < 16; y++) for (uint32_t x = 0; x < 64; x++) { uint8_t *t = src + (size_t)y * g_surf[0].row + 4u * x; t[0] = (uint8_t)(x * 3 + 1); t[1] = (uint8_t)(y * 5 + 2); t[2] = (uint8_t)(x + y); t[3] = 0xFF; } }
    dst_init(&g_s3);
    uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);
    g_firstmsg[0] = 0; g_saw_07753 = 0; lagfx_vk_validation_hook = vhook;
    const uint64_t v0 = lagfx_vk_validation_msg_count;
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    if (refuse == 1) lagfx_a64_test_img_fail_stage = 1;
    if (refuse == 2) lagfx_a64_test_fmt53_view_fail = 1;   /* one-shot: the first vkCreateImage (the mutable-format source mirror) fails -> plain image, no R32_UINT view possible */
    stage_exec(p, REF_SRC2, REF_DSTV2, 1);
    lagfx_a64_test_img_fail_stage = 0; lagfx_a64_test_fmt53_view_fail = 0;
    *msgs = lagfx_vk_validation_msg_count - v0;
    if (!uintview) {   /* GPU-004: an integer consumer over the UNORM (switch-off) view is now REFUSED up front (f53_type_refused), so the validation error the old control reproduced can no longer be reached */
        CHECK(*msgs == 0 && g_saw_07753 == 0, "phase A: %llu validation messages (VUID-07753 x%d) -- the integer shader reached the UNORM view", (unsigned long long)*msgs, g_saw_07753);
        CHECK(C->f53_type_refused == 1 && C->dispatches == 0, "phase A: expected 1 type refusal and no dispatch (refused %llu dispatches %llu)", (unsigned long long)C->f53_type_refused, (unsigned long long)C->dispatches);
    } *views = C->f53_views;
    printf("  phase %s: dispatches %llu skip_tex %llu, R32_UINT/half views made %llu, validation messages %llu\n", uintview == 2 ? "E (UINTVIEW=auto)" : uintview ? "B (UINTVIEW=1)" : "A (control, UINTVIEW unset)",
           (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex, *views, (unsigned long long)*msgs);
    if (!refuse) { if (uintview) CHECK(C->dispatches == 1 && C->skip_tex == 0, "phase %c: the integer consumer did not run (dispatches %llu skip_tex %llu)", uintview ? 'B' : 'A', (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex);
        if (uintview == 2) { uint64_t rs = 0; for (int w = 1; w < LAGFX_F53_WHY_COUNT; w++) rs += C->f53_auto_refuse[w]; CHECK(C->f53_auto_uint == 1 && C->f53_auto_float == 0 && rs == 0 && C->f53_type_refused == 0, "auto: uint=%llu float=%llu refused=%llu type_refused=%llu", (unsigned long long)C->f53_auto_uint, (unsigned long long)C->f53_auto_float, (unsigned long long)rs, (unsigned long long)C->f53_type_refused); } }
    else {   /* the view could not be made: the binding is REFUSED (no dispatch, skip counted), never bound through the BGRA8 UNORM view (no VUID-vkCmdDispatch-format-07753) */
        CHECK(C->dispatches == 0 && C->skip_tex == 1 && *msgs == 0 && (C->f53_refused >= 1 || C->f53_auto_refuse[refuse == 1 ? LAGFX_F53_M16_OFF : LAGFX_F53_VIEW_FAILED] == 1), "phase C/D: expected a refused dispatch without validation messages (dispatches %llu skip_tex %llu msgs %llu)", (unsigned long long)C->dispatches, (unsigned long long)C->skip_tex, (unsigned long long)*msgs);
        if (refuse == 2) CHECK(C->f53_view_fail == 1, "phase D: vkCreateImageView failure not counted (%llu)", (unsigned long long)C->f53_view_fail);
        printf("  phase %c (UINTVIEW=%s, %s): dispatch refused (skip_tex %llu, bindings_refused %llu, view_create_failed %llu), no BGRA8 fallback\n", refuse == 1 ? 'C' : 'D', uintview == 2 ? "auto" : "1", refuse == 1 ? "vkCreateImage failed: no mutable image" : "vkCreateImageView(R32_UINT) failed", (unsigned long long)C->skip_tex, (unsigned long long)C->f53_refused, (unsigned long long)C->f53_view_fail);
    }
    pfree(p);
    return rcode;
}

/* PIXEL end-to-end of the integer consumer. Layout read off the real kernel's SPIR-V (docs/s26-green-l-tile-geometry.md section 13), per thread gid=(x,y):
 *   B0 (binding 2): u32 dstOffset.x @8, dstOffset.y @12; 6 floats m0..m5 @32 (array stride 60, element 0)
 *   B1 (binding 3): float4 element 1 @16 = (ext0, ext1, ext2, ext3): a texel is written only when ext0 <= dst.x <= ext2 and ext1 <= dst.y <= ext3 (all (uint)floats)
 *   src start s0 = ((int)(4x*m0 + 2y*m2 + m4), (int)(4x*m1 + 2y*m3 + m5)); tap i (0..3) reads word (s0 + i*((int)m0,(int)m1)) clamped >= 0;
 *   row pass 0: dst = (offset.x/4 + x, offset.y + 2y), taps from s0;  row pass 1: dst.y + 1, taps from s0 + ((int)m2,(int)m3)
 *   the written RGBA32Uint texel = (tap0, tap1, tap2, tap3) (the four R32Uint words).
 * This is a model of OUR translated kernel's arithmetic read from its code, NOT an Apple reference; it checks coordinates, word order, row pairing and extent handling on real data. */
typedef struct { float m[6]; uint32_t ox, oy; float ext[4]; const char *name; } pcase_t;
static uint32_t src_word(uint32_t x, uint32_t y) { return (x < 64u && y < 16u) ? ((3u * x + 1u) & 255u) | (((5u * y + 2u) & 255u) << 8) | (((x + y) & 255u) << 16) | 0xFF000000u : 0u; }
static const char *g_pixmode = "1"; static uint32_t g_pixwords[1024];   /* LAGFX_FMT53_UINTVIEW value of the pixel run / the 16x16 RGBA32Uint words it wrote */
static int run_pixels(const uint8_t *lib, size_t ln, const pcase_t *c) {
    int rcode = 0;
    if (getenv("PIX_NOVIEW")) unsetenv("LAGFX_FMT53_UINTVIEW"); else setenv("LAGFX_FMT53_UINTVIEW", g_pixmode, 1);
    g_surf[0] = (surf_t){ MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 };
    g_s3 = (surf_t){ MAP_DST2, 64, 16, 320, 40, 64, 65, 1, 0 };
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_mapped(REF_SRC2, 0x600, MAP_DST1, 53, 1, 64, 16);
    put_mapped(REF_DSTV2, 0x680, MAP_DST2, 123, 2, 16, 16);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
      va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
    for (uint32_t i = 0; i < g_surf[0].npages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)g_surf[0].list_pfn << 14)))[i] = ((g_surf[0].pg_pfn0 + i) << 2) | 1u;   /* the source surface's page list (the plain run_phase leaves it empty: its source reads as zeros, which is fine there) */
    { uint8_t *src = g_mem + ((uint64_t)g_surf[0].pg_pfn0 << 14) + g_surf[0].first;
      for (uint32_t y = 0; y < 16; y++) for (uint32_t x = 0; x < 64; x++) { const uint32_t w = src_word(x, y); memcpy(src + (size_t)y * g_surf[0].row + 4u * x, &w, 4); } }
    dst_init(&g_s3);
    uint8_t b0[512] = {0}, b1[64] = {0}, b3[128] = {0};
    w32(b0 + 8, c->ox); w32(b0 + 12, c->oy); for (int i = 0; i < 6; i++) wf(b0 + 32 + 4 * i, c->m[i]);
    for (int i = 0; i < 4; i++) wf(b1 + 16 + 4 * i, c->ext[i]);
    va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);
    stage_exec(p, REF_SRC2, REF_DSTV2, 1);
    CHECK(p->diag2.exec.cmp.dispatches == 1 && p->diag2.exec.cmp.skip_tex == 0, "pixel case %s: dispatch did not run", c->name);
    uint32_t exp[16][16][4]; for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) for (int q = 0; q < 4; q++) exp[y][x][q] = 0x5A5A5A5Au;
    for (int gy = 0; gy < 32; gy++) for (int gx = 0; gx < 32; gx++) {
        const float fx = (float)gx * 4.0f, fy = (float)gy * 2.0f;
        int sx = (int)(fx * c->m[0] + fy * c->m[2] + c->m[4]), sy = (int)(fx * c->m[1] + fy * c->m[3] + c->m[5]);
        for (int r = 0; r < 2; r++) {
            const int dx = (int)(c->ox / 4u) + gx, dy = (int)c->oy + 2 * gy + r;
            const int tx = (int)c->m[0], ty = (int)c->m[1];
            int x0 = sx + (r ? (int)c->m[2] : 0), y0 = sy + (r ? (int)c->m[3] : 0);
            if (dx < (int)(uint32_t)c->ext[0] || dx > (int)(uint32_t)c->ext[2] || dy < (int)(uint32_t)c->ext[1] || dy > (int)(uint32_t)c->ext[3]) continue;
            for (int q = 0; q < 4; q++) { int xx = x0 + q * tx, yy = y0 + q * ty; if (xx < 0) xx = 0; if (yy < 0) yy = 0; exp[dy][dx][q] = src_word((uint32_t)xx, (uint32_t)yy); }
        }
    }
    const uint8_t *got = g_mem + ((uint64_t)g_s3.pg_pfn0 << 14);
    unsigned bad = 0, written = 0; int fx = -1, fy = -1;
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) for (int q = 0; q < 4; q++) {
        uint32_t w; memcpy(&w, got + g_s3.first + (size_t)y * g_s3.row + 16u * x + 4u * q, 4);
        if (w != 0x5A5A5A5Au) written++;
        g_pixwords[(y * 16 + x) * 4 + q] = w;
        if (w != exp[y][x][q]) { if (!bad) fx = x, fy = y; bad++; }
    }
    CHECK(bad == 0, "pixel case %s: %u of 1024 words differ from the model (first texel x=%d y=%d: got %08x want %08x)", c->name, bad, fx, fy,
          bad ? ({ uint32_t w; memcpy(&w, got + g_s3.first + (size_t)fy * g_s3.row + 16u * fx, 4); w; }) : 0u, bad ? exp[fy][fx][0] : 0u);
    if (getenv("PIX_DUMP")) for (int q = 0; q < 4; q++) { uint32_t w; memcpy(&w, got + g_s3.first + (size_t)2 * g_s3.row + 16u * 2 + 4u * q, 4); printf("   dbg texel(2,2) word%d got %08x want %08x\n", q, w, exp[2][2][q]); }
    printf("  pixel case %s: %u words written, 0 differ from the model\n", c->name, written);
    CHECK(written > 0, "pixel case %s wrote nothing", c->name);
    pfree(p);
    return rcode;
}

/* TILE sweep, scaled analogue of the S26 3840x2160 case (NOT real size: the harness memory is 2 MiB). The destination region is W x H RGBA32Uint texels, covered by several dispatches of tiles Tw x Th (texels x rows) with REMAINDER tiles; each dispatch sets
 *   B0 offset = (4*tx0, ty0), m = (1,0,0,1, 4*tx0, ty0), B1 extents = (tx0, ty0, tx0+tw-1, ty0+th-1) with tw/th clipped at the region edge (inclusive bounds),
 * so the union must equal the identity copy of the source words (dst texel (x,y) word k = src word (4x+k, y)), and everything outside W x H must keep the 0x5A fill. A missing remainder tile, an off-by-one extent or a wrong row pairing shows as a texel that is still 0x5A or holds another word. */
static int run_tiles(const uint8_t *lib, size_t ln, int W, int H, int Tw, int Th, const char *name) {
    int rcode = 0;
    setenv("LAGFX_FMT53_UINTVIEW", "1", 1);
    g_surf[0] = (surf_t){ MAP_DST1, 64, 16, 320, 40, 60, 61, 1, 0 };
    g_s3 = (surf_t){ MAP_DST2, 64, 16, 320, 40, 64, 65, 1, 0 };
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_mapped(REF_SRC2, 0x600, MAP_DST1, 53, 1, 64, 16);
    put_mapped(REF_DSTV2, 0x680, MAP_DST2, 123, 2, 16, 16);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
      va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
    for (uint32_t i = 0; i < g_surf[0].npages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)g_surf[0].list_pfn << 14)))[i] = ((g_surf[0].pg_pfn0 + i) << 2) | 1u;
    { uint8_t *src = g_mem + ((uint64_t)g_surf[0].pg_pfn0 << 14) + g_surf[0].first;
      for (uint32_t y = 0; y < 16; y++) for (uint32_t x = 0; x < 64; x++) { const uint32_t w = src_word(x, y); memcpy(src + (size_t)y * g_surf[0].row + 4u * x, &w, 4); } }
    dst_init(&g_s3);
    uint8_t b3[128] = {0}; va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);
    unsigned n = 0;
    for (int ty0 = 0; ty0 < H; ty0 += Th) for (int tx0 = 0; tx0 < W; tx0 += Tw) {
        const int tw = (W - tx0 < Tw) ? W - tx0 : Tw, th = (H - ty0 < Th) ? H - ty0 : Th;
        uint8_t b0[512] = {0}, b1[64] = {0};
        w32(b0 + 8, 4u * (uint32_t)tx0); w32(b0 + 12, (uint32_t)ty0);
        wf(b0 + 32, 1); wf(b0 + 36, 0); wf(b0 + 40, 0); wf(b0 + 44, 1); wf(b0 + 48, (float)(4 * tx0)); wf(b0 + 52, (float)ty0);
        wf(b1 + 16, (float)tx0); wf(b1 + 20, (float)ty0); wf(b1 + 24, (float)(tx0 + tw - 1)); wf(b1 + 28, (float)(ty0 + th - 1));
        va_write((uint64_t)VPN_B0 << 14, b0, sizeof b0); va_write((uint64_t)VPN_B1 << 14, b1, sizeof b1);
        stage_exec(p, REF_SRC2, REF_DSTV2, 1); n++;
    }
    CHECK(p->diag2.exec.cmp.dispatches == n && p->diag2.exec.cmp.skip_tex == 0, "tile sweep %s: %llu of %u dispatches ran (skip_tex %llu)", name, (unsigned long long)p->diag2.exec.cmp.dispatches, n, (unsigned long long)p->diag2.exec.cmp.skip_tex);
    const uint8_t *got = g_mem + ((uint64_t)g_s3.pg_pfn0 << 14);
    unsigned missing = 0, wrong = 0, outside = 0; int fx = -1, fy = -1;
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) for (int q = 0; q < 4; q++) {
        uint32_t w; memcpy(&w, got + g_s3.first + (size_t)y * g_s3.row + 16u * x + 4u * q, 4);
        const int in = x < W && y < H; const uint32_t want = in ? src_word((uint32_t)(4 * x + q), (uint32_t)y) : 0x5A5A5A5Au;
        if (w != want) { if (!in) outside++; else if (w == 0x5A5A5A5Au) missing++; else wrong++; if (fx < 0) fx = x, fy = y; }
    }
    CHECK(missing == 0 && wrong == 0 && outside == 0, "tile sweep %s (region %dx%d texels, tile %dx%d, %u dispatches): %u words never written, %u wrong, %u written outside the region (first bad texel x=%d y=%d)", name, W, H, Tw, Th, n, missing, wrong, outside, fx, fy);
    printf("  tile sweep %s: region %dx%d tiles %dx%d -> %u dispatches, union == identity copy, nothing outside\n", name, W, H, Tw, Th, n);
    pfree(p);
    return rcode;
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE); g_422f_alloc_x2 = 1;
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1); setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    unsetenv("LAGFX_FMT53_RAWHALF");
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t ln = 0; uint8_t *lib = slurp("real_vtmts_intread_s26.metallib", &ln);
    if (!lib) { puts("SKIP: fixture real_vtmts_intread_s26.metallib missing"); return 77; }
    uint64_t ma = 0, mb = 0; unsigned long long va = 0, vb = 0;
    int rcode = run_phase(lib, ln, 0, &ma, &va, 0);
    rcode |= run_phase(lib, ln, 1, &mb, &vb, 0);
    uint64_t mc = 0; unsigned long long vc = 0;
    rcode |= run_phase(lib, ln, 1, &mc, &vc, 1);
    rcode |= run_phase(lib, ln, 1, &mc, &vc, 2);
    uint64_t me = 0; unsigned long long ve = 0;
    rcode |= run_phase(lib, ln, 2, &me, &ve, 0);   /* E: auto, the integer kernel -> R32_UINT view, runs, 0 validation messages, 1 view */
    rcode |= run_phase(lib, ln, 2, &mc, &vc, 1);   /* auto without a mutable image -> refused (m16_off), no BGRA8 fallback */
    rcode |= run_phase(lib, ln, 2, &mc, &vc, 2);   /* auto, view creation fails -> refused (view_create_failed) */
    CHECK(ve == 1 && me == 0, "phase E: auto made %llu R32_UINT views (want 1), %llu validation messages", ve, (unsigned long long)me);
    { const pcase_t cs[] = {
        { { 1, 0, 0, 1, 3, 1 }, 8, 2, { 2, 2, 13, 13 }, "identity+offset+extent" },
        { { 2, 0, 0, 1, 0, 0 }, 0, 0, { 0, 0, 7, 15 }, "x-step 2" },
        { { 0, 1, 1, 0, 0, 0 }, 0, 0, { 0, 0, 3, 15 }, "swapped axes" },
        { { 1.5f, 0, 0, 1.5f, 0.7f, 0.9f }, 0, 0, { 0, 0, 5, 7 }, "fractional scale 1.5 + fractional translation (float->int truncation)" },
        { { 0.5f, 0, 0, 1, 0, 0 }, 0, 0, { 0, 0, 7, 7 }, "scale 0.5 (tap step truncates to 0)" },
        { { 1, 0, 0, 1, -5, -3 }, 0, 0, { 0, 0, 7, 7 }, "negative translation (clamped at 0 per tap)" },
        { { 1, 0, 0, 1, 0, 0 }, 12, 3, { 3, 3, 12, 12 }, "x offset 12 (3 texels), odd y offset 3" } };
      for (unsigned i = 0; i < sizeof cs / sizeof cs[0]; i++) {
          static uint32_t forced[1024];
          g_pixmode = "1"; rcode |= run_pixels(lib, ln, &cs[i]); memcpy(forced, g_pixwords, sizeof forced);
          g_pixmode = "auto"; rcode |= run_pixels(lib, ln, &cs[i]);   /* auto must write exactly what the forced R32_UINT view writes */
          CHECK(!memcmp(forced, g_pixwords, sizeof forced), "pixel case %s: auto output differs from UINTVIEW=1 output", cs[i].name);
      }
      g_pixmode = "1"; }
    rcode |= run_tiles(lib, ln, 12, 12, 4, 6, "exact fit (no remainder)");
    rcode |= run_tiles(lib, ln, 14, 12, 4, 6, "x remainder");
    rcode |= run_tiles(lib, ln, 12, 14, 4, 6, "y remainder");
    rcode |= run_tiles(lib, ln, 14, 14, 4, 6, "x+y remainder (the 3840x2160 analogue)");
    rcode |= run_tiles(lib, ln, 15, 13, 4, 5, "odd region, odd tile height");
    CHECK(va == 0, "phase A made %llu fmt-53 views with the switch off", va);
    CHECK(vb == 1, "phase B made %llu R32_UINT views (want exactly 1)", vb);
    CHECK(mb == 0, "phase B: %llu validation messages with the R32_UINT view", (unsigned long long)mb);
    free(lib);
    if (!rcode) printf("PASS: integer VTMTS consumer runs with an R32_UINT view of a Metal-53 BGRA8 surface, 0 validation messages (UINTVIEW off: integer consumer refused by the type check, %llu messages)\n", (unsigned long long)ma);
    return rcode;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
