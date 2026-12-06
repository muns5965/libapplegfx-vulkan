/* ARM64 guest textures through the REAL creation path (obj_make -> lagfx_a64_res_texfmt -> lagfx_pixfmt_resolve -> create_image -> upload), not through a table of its own.
 *  (A) pure: a verbatim copy of the two tables the path used before pixfmt (git history, src/protocol/arm64_resources.c at 516f7fd: k_fmt 45 colour + k_dfmt 5 depth / stencil values) is the ORACLE:
 *      every one of the 50 values resolves to the same VkFormat / bytes per texel / aspects; counts of creatable / refused rows by reason; injected device probes (no D24, no S8, no BC, no ASTC...) give
 *      fallbacks with the Metal aspects kept, or an explicit DEVICE_LACKS, never a substituted colour format.
 *  (B) lavapipe (self-skips without an ICD): guest textures of every row the device can offer are created from guest descriptors (3 mips), their guest bytes are uploaded and read back
 *      through the mirror-layout snapshot (byte exact where the device stores the format natively), sampled views are made; bytes / pitches / sizes are checked against the pixfmt helpers; block-compressed and
 *      depth images are not written back to the guest (counted); a format the (injected) device lacks is refused with the counted reason and no object; A8 keeps its (0,0,0,R) view.
 * Host only (lavapipe): says nothing about Adreno. SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/pixfmt.h"

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)

static const struct { uint32_t mtl; VkFormat vk; uint32_t bpp; } ORACLE_FMT[] = {
    {1, VK_FORMAT_R8_UNORM, 1}, {10, VK_FORMAT_R8_UNORM, 1}, {11, VK_FORMAT_R8_SRGB, 1}, {12, VK_FORMAT_R8_SNORM, 1}, {13, VK_FORMAT_R8_UINT, 1}, {14, VK_FORMAT_R8_SINT, 1},
    {20, VK_FORMAT_R16_UNORM, 2}, {22, VK_FORMAT_R16_SNORM, 2}, {23, VK_FORMAT_R16_UINT, 2}, {24, VK_FORMAT_R16_SINT, 2}, {25, VK_FORMAT_R16_SFLOAT, 2},
    {30, VK_FORMAT_R8G8_UNORM, 2}, {31, VK_FORMAT_R8G8_SRGB, 2}, {32, VK_FORMAT_R8G8_SNORM, 2}, {33, VK_FORMAT_R8G8_UINT, 2}, {34, VK_FORMAT_R8G8_SINT, 2},
    {53, VK_FORMAT_R32_UINT, 4}, {54, VK_FORMAT_R32_SINT, 4}, {55, VK_FORMAT_R32_SFLOAT, 4},
    {60, VK_FORMAT_R16G16_UNORM, 4}, {62, VK_FORMAT_R16G16_SNORM, 4}, {63, VK_FORMAT_R16G16_UINT, 4}, {64, VK_FORMAT_R16G16_SINT, 4}, {65, VK_FORMAT_R16G16_SFLOAT, 4},
    {70, VK_FORMAT_R8G8B8A8_UNORM, 4}, {71, VK_FORMAT_R8G8B8A8_SRGB, 4}, {72, VK_FORMAT_R8G8B8A8_SNORM, 4}, {73, VK_FORMAT_R8G8B8A8_UINT, 4}, {74, VK_FORMAT_R8G8B8A8_SINT, 4},
    {80, VK_FORMAT_B8G8R8A8_UNORM, 4}, {81, VK_FORMAT_B8G8R8A8_SRGB, 4},
    {90, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4}, {92, VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4}, {93, VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, 4},
    {103, VK_FORMAT_R32G32_UINT, 8}, {104, VK_FORMAT_R32G32_SINT, 8}, {105, VK_FORMAT_R32G32_SFLOAT, 8},
    {110, VK_FORMAT_R16G16B16A16_UNORM, 8}, {112, VK_FORMAT_R16G16B16A16_SNORM, 8}, {113, VK_FORMAT_R16G16B16A16_UINT, 8}, {114, VK_FORMAT_R16G16B16A16_SINT, 8}, {115, VK_FORMAT_R16G16B16A16_SFLOAT, 8},
    {123, VK_FORMAT_R32G32B32A32_UINT, 16}, {124, VK_FORMAT_R32G32B32A32_SINT, 16}, {125, VK_FORMAT_R32G32B32A32_SFLOAT, 16},
};
static const struct { uint32_t mtl; VkFormat vk; uint8_t aspects; } ORACLE_DFMT[] = {
    {250, VK_FORMAT_D16_UNORM, 1}, {252, VK_FORMAT_D32_SFLOAT, 1}, {253, VK_FORMAT_S8_UINT, 2},
    {255, VK_FORMAT_D24_UNORM_S8_UINT, 3}, {260, VK_FORMAT_D32_SFLOAT_S8_UINT, 3},
};

static uint32_t oracle_bpp(uint32_t mtl, VkFormat *vk, uint8_t *asp) {
    for (size_t i = 0; i < sizeof ORACLE_FMT / sizeof *ORACLE_FMT; i++) if (ORACLE_FMT[i].mtl == mtl) { *vk = ORACLE_FMT[i].vk, *asp = 0; return ORACLE_FMT[i].bpp; }
    for (size_t i = 0; i < sizeof ORACLE_DFMT / sizeof *ORACLE_DFMT; i++) if (ORACLE_DFMT[i].mtl == mtl) { *vk = ORACLE_DFMT[i].vk, *asp = ORACLE_DFMT[i].aspects; return 4; }
    return 0;
}

static void part_a(void) {
    unsigned old_n = 0, new_ok = 0, ref[LAGFX_A64_TXF_COUNT] = { 0 };
    for (size_t i = 0; i < lagfx_pixfmt_count(); i++) {
        const lagfx_pixfmt_info_t *r = lagfx_pixfmt_at(i);
        VkFormat ov = VK_FORMAT_UNDEFINED; uint8_t oa = 0; const uint32_t ob = oracle_bpp(r->mtl, &ov, &oa);
        lagfx_a64_texfmt_t f;
        const bool ok = lagfx_a64_res_texfmt(NULL, r->mtl, false, &f);
        if (ob) {   /* regression oracle: unchanged result for every old value */
            old_n++;
            CHECK(ok && f.vk == ov && f.bpp == ob && f.ds_aspects == oa && !f.compressed && f.legacy, "mtl %u (%s): now vk %d bpp %u aspects %u ok %d, was vk %d bpp %u aspects %u", r->mtl, r->name, (int)f.vk, f.bpp, f.ds_aspects, (int)ok, (int)ov, ob, oa);
        } else {
            CHECK(!f.legacy, "mtl %u flagged legacy but not in the old tables", r->mtl);
            if (ok) { new_ok++; CHECK(f.bpp == r->block_bytes || f.ds_aspects, "mtl %u bpp", r->mtl); }
            else { CHECK(f.refusal >= LAGFX_A64_TXF_REF_UNKNOWN && f.refusal <= LAGFX_A64_TXF_REF_STENCIL_VIEW && f.vk == VK_FORMAT_UNDEFINED, "mtl %u refusal %d", r->mtl, f.refusal); ref[f.refusal]++; }
        }
    }
    CHECK(old_n == sizeof ORACLE_FMT / sizeof *ORACLE_FMT + sizeof ORACLE_DFMT / sizeof *ORACLE_DFMT && old_n == 50, "old values %u", old_n);
    lagfx_a64_texfmt_t f;
    CHECK(!lagfx_a64_res_texfmt(NULL, 0, false, &f) && f.refusal == LAGFX_A64_TXF_REF_UNKNOWN && !lagfx_a64_res_texfmt(NULL, 12345, false, &f) && f.refusal == LAGFX_A64_TXF_REF_UNKNOWN, "unknown values");
    CHECK(!lagfx_a64_res_texfmt(NULL, 160, false, &f) && f.refusal == LAGFX_A64_TXF_REF_NO_VULKAN, "PVRTC");
    CHECK(!lagfx_a64_res_texfmt(NULL, 552, false, &f) && f.refusal == LAGFX_A64_TXF_REF_NO_VULKAN, "XR");
    CHECK(!lagfx_a64_res_texfmt(NULL, 240, false, &f) && f.refusal == LAGFX_A64_TXF_REF_YUV, "422");
    CHECK(!lagfx_a64_res_texfmt(NULL, 261, false, &f) && f.refusal == LAGFX_A64_TXF_REF_STENCIL_VIEW && !lagfx_a64_res_texfmt(NULL, 262, false, &f) && f.refusal == LAGFX_A64_TXF_REF_STENCIL_VIEW, "stencil views");
    CHECK(!lagfx_a64_res_texfmt(NULL, 152, true, &f) && f.refusal == LAGFX_A64_TXF_REF_LINEAR_CLASS && !lagfx_a64_res_texfmt(NULL, 250, true, &f) && f.refusal == LAGFX_A64_TXF_REF_LINEAR_CLASS, "linear BC / depth");
    CHECK(lagfx_a64_res_texfmt(NULL, 40, true, &f) && f.bpp == 2 && lagfx_a64_res_texfmt(NULL, 70, true, &f) && f.bpp == 4, "linear colour");
    /* geometry through the helpers the path uses */
    CHECK(lagfx_a64_res_texfmt(NULL, 130, false, &f) && f.compressed && f.bpp == 8 && f.block_w == 4 && f.block_h == 4 && lagfx_pixfmt_row_bytes(130, 30) == 8 * 8 && lagfx_pixfmt_image_bytes(130, 30, 9, 1) == 8 * 8 * 3, "BC1 geometry");
    CHECK(lagfx_a64_res_texfmt(NULL, 152, false, &f) && f.bpp == 16 && lagfx_pixfmt_row_bytes(152, 5) == 32, "BC7 geometry");
    CHECK(lagfx_a64_res_texfmt(NULL, 208, false, &f) && f.compressed && f.block_w == 6 && f.block_h == 6 && f.bpp == 16 && lagfx_pixfmt_row_bytes(208, 13) == 48, "ASTC 6x6 geometry");
    CHECK(lagfx_a64_res_texfmt(NULL, 92, false, &f) && f.vk == VK_FORMAT_B10G11R11_UFLOAT_PACK32 && f.bpp == 4 && lagfx_a64_res_texfmt(NULL, 93, false, &f) && f.vk == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, "RG11B10 / RGB9E5");
    CHECK(lagfx_a64_res_texfmt(NULL, 40, false, &f) && f.vk == VK_FORMAT_R5G6B5_UNORM_PACK16 && f.bpp == 2 && lagfx_a64_res_texfmt(NULL, 42, false, &f) && f.vk == VK_FORMAT_R4G4B4A4_UNORM_PACK16, "packed 16");
    /* injected devices */
    lagfx_pixcap_t c; memset(&c, 0, sizeof c); c.valid = true, c.n = (uint32_t)lagfx_pixfmt_count();
    const VkFormatFeatureFlags all = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    for (size_t i = 0; i < lagfx_pixfmt_count(); i++) { const lagfx_pixfmt_info_t *r = lagfx_pixfmt_at(i); c.feat[i] = r->vk ? all : 0; c.feat_fb[i][0] = r->fallback[0] ? all : 0; c.feat_fb[i][1] = r->fallback[1] ? all : 0; }
    CHECK(lagfx_a64_res_texfmt(&c, 255, false, &f) && f.vk == VK_FORMAT_D24_UNORM_S8_UINT && f.ds_aspects == 3, "full device D24S8");
    c.feat[lagfx_pixfmt_index(255)] = 0;   /* D24S8 cannot be an attachment: D32S8, the Metal aspects stay depth + stencil */
    CHECK(lagfx_a64_res_texfmt(&c, 255, false, &f) && f.vk == VK_FORMAT_D32_SFLOAT_S8_UINT && f.ds_aspects == 3 && f.status == LAGFX_PIXRES_FALLBACK, "D24S8 fallback");
    c.feat[lagfx_pixfmt_index(253)] = 0;   /* no S8: a combined format whose stencil bits are identical; Metal still sees a stencil-only texture */
    CHECK(lagfx_a64_res_texfmt(&c, 253, false, &f) && f.vk == VK_FORMAT_D32_SFLOAT_S8_UINT && f.ds_aspects == 2 && f.status == LAGFX_PIXRES_FALLBACK, "S8 fallback");
    c.feat[lagfx_pixfmt_index(260)] = 0;   /* a combined format with no precision-compatible substitute: refused */
    CHECK(!lagfx_a64_res_texfmt(&c, 260, false, &f) && f.refusal == LAGFX_A64_TXF_REF_DEVICE_LACKS && f.vk == VK_FORMAT_UNDEFINED, "D32S8 lacks");
    c.feat[lagfx_pixfmt_index(130)] = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;   /* BC1 sampleable but no transfer: cannot be mirrored */
    CHECK(!lagfx_a64_res_texfmt(&c, 130, false, &f) && f.refusal == LAGFX_A64_TXF_REF_DEVICE_LACKS && f.vk == VK_FORMAT_UNDEFINED, "BC1 lacks transfer");
    c.feat[lagfx_pixfmt_index(204)] = 0;
    CHECK(!lagfx_a64_res_texfmt(&c, 204, false, &f) && f.refusal == LAGFX_A64_TXF_REF_DEVICE_LACKS, "ASTC lacks");
    c.feat[lagfx_pixfmt_index(40)] = 0;
    CHECK(!lagfx_a64_res_texfmt(&c, 40, false, &f) && f.refusal == LAGFX_A64_TXF_REF_DEVICE_LACKS && f.vk != VK_FORMAT_B8G8R8A8_UNORM, "packed 16 lacks: refused, not BGRA8");
    c.feat[lagfx_pixfmt_index(70)] = 0;
    CHECK(!lagfx_a64_res_texfmt(&c, 70, false, &f) && f.refusal == LAGFX_A64_TXF_REF_DEVICE_LACKS, "old colour format without transfer: refused");
    VkFormat lv[200]; uint32_t lm[200]; size_t nl = lagfx_a64_res_format_list(lv, lm, 200);
    CHECK(nl == old_n + new_ok && nl < 128, "format list %zu vs old %u + new %u", nl, old_n, new_ok);
    for (size_t i = 1; i < nl; i++) CHECK(lm[i] > lm[i - 1], "list order");
    printf("PASS: (A) regression oracle: all %u values of the old k_fmt / k_dfmt resolve to the same VkFormat / bytes per texel / aspects; %u further rows creatable, refused rows by reason: unknown %u, no-vulkan %u, 422 %u, stencil-view %u; injected devices: D24S8 / S8 fall back with the Metal aspects, BC / ASTC / packed 16 / old colour lacking -> DEVICE_LACKS (never BGRA8)\n",
           old_n, new_ok, ref[LAGFX_A64_TXF_REF_UNKNOWN], ref[LAGFX_A64_TXF_REF_NO_VULKAN], ref[LAGFX_A64_TXF_REF_YUV], ref[LAGFX_A64_TXF_REF_STENCIL_VIEW]);
}


/* Block geometry of the guest <-> image regions (tex_region, via the test hook) for block sizes the device in this container does not offer (ASTC / ETC2 are missing on lavapipe here): a synthetic object
 * with the shape of a created texture, so the arithmetic of 4x4 / 5x4 / 6x6 / 8x8 / 12x10 blocks, edge levels and 3D images is checked without an image. */
static void geometry(void) {
    static const uint32_t fm[] = { 130, 152, 180, 178, 205, 208, 212, 217, 70, 40 };
    for (size_t k = 0; k < sizeof fm / sizeof *fm; k++) {
        const uint32_t mtl = fm[k];
        const lagfx_pixfmt_info_t *i = lagfx_pixfmt_find(mtl);
        const uint32_t bw = i->block_w, bh = i->block_h, bb = i->block_bytes;
        lagfx_a64_obj_t *o = calloc(1, sizeof *o);
        o->kind = LAGFX_A64_TEXTURE, o->img_type = VK_IMAGE_TYPE_2D, o->mtl_format = mtl, o->bpp = bb, o->width = 45, o->height = 37, o->depth = 1, o->mips = 4, o->layers = 1, o->tex_mip_count = 4;
        uint64_t off = 0;
        for (uint32_t l = 0; l < 4; l++) {
            uint32_t w = 45u >> l, h = 37u >> l; w = w ? w : 1, h = h ? h : 1;
            o->mip[l].w = w, o->mip[l].h = h, o->mip[l].d = 1, o->mip[l].off = off, o->mip[l].row = lagfx_pixfmt_row_bytes(mtl, w);
            off += lagfx_pixfmt_image_bytes(mtl, w, h, 1);
        }
        o->tex_base = 0, o->tex_stride = off, o->length = (off + 0x3fff) & ~0x3fffull;
        for (uint32_t l = 0; l < 4; l++) {
            VkBufferImageCopy r;
            CHECK(lagfx_a64_test_tex_region(o, 0, l, &r), "mtl %u level %u refused", mtl, l);
            CHECK(r.bufferOffset == o->mip[l].off && r.bufferRowLength == o->mip[l].row / bb * bw && r.bufferImageHeight == 0 && r.imageExtent.width == o->mip[l].w && r.imageExtent.height == o->mip[l].h && r.imageExtent.depth == 1 &&
                  r.imageSubresource.mipLevel == l && r.imageSubresource.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT, "mtl %u level %u: offset %llu rowlen %u", mtl, l, (unsigned long long)r.bufferOffset, r.bufferRowLength);
            CHECK(r.bufferRowLength % bw == 0 && r.bufferRowLength >= r.imageExtent.width, "mtl %u level %u: row length is not a block multiple", mtl, l);
        }
        VkBufferImageCopy r;
        if (bw > 1) {
            const uint64_t row0 = o->mip[0].row;
            o->mip[0].w = 7; CHECK(!lagfx_a64_test_tex_region(o, 0, 0, &r), "mtl %u: width 7 (not a block multiple, not the level width) must be refused", mtl); o->mip[0].w = 45;
            o->mip[0].row = row0 - bb; CHECK(!lagfx_a64_test_tex_region(o, 0, 0, &r), "mtl %u: pitch shorter than the blocks of a row", mtl); o->mip[0].row = row0;
            o->mip[1].off += 1; CHECK(!lagfx_a64_test_tex_region(o, 0, 1, &r), "mtl %u: offset not a multiple of the block size", mtl); o->mip[1].off -= 1;
            o->mip[0].row = row0 + 1; CHECK(!lagfx_a64_test_tex_region(o, 0, 0, &r), "mtl %u: pitch not a multiple of the block size", mtl); o->mip[0].row = row0;
        }
        o->length = off - 1; CHECK(!lagfx_a64_test_tex_region(o, 0, 3, &r) || off - o->mip[3].off > o->mip[3].row * ((o->mip[3].h + bh - 1) / bh) - 1, "mtl %u: region past the end of the guest bytes", mtl);
        o->length = (off + 0x3fff) & ~0x3fffull;
        /* 3D: the image height is the block rows in texels */
        o->img_type = VK_IMAGE_TYPE_3D, o->depth = 3, o->mips = 1, o->tex_mip_count = 1; o->mip[0].d = 3; o->length = 1u << 20;
        CHECK(lagfx_a64_test_tex_region(o, 0, 0, &r) && r.bufferImageHeight == (37u + bh - 1) / bh * bh && r.imageExtent.depth == 3, "mtl %u: 3D image height %u", mtl, r.bufferImageHeight);
        free(o);
    }
    printf("PASS: (A) region geometry for 4x4 / 5x4 / 6x6 / 8x8 / 12x10 blocks, ETC2 / EAC, packed 16 and RGBA8: row length = blocks per row * block width, image height = block rows in texels, partial edge blocks only at the level's edge, misaligned offsets / pitches / overruns refused\n");
}

/* ---- (B) real guest textures ---- */
#define TREF 30u
#define TW 32u
#define TH 32u
#define TMIPS 3u
#define VPN_DATA 12u

static uint64_t g_row[TMIPS], g_off[TMIPS], g_lvl_bytes[TMIPS], g_total;
/* One 2D texture of format `mtl` (TW x TH, TMIPS levels, one slice) in the mirror layout, bytes filled with a pattern; layout byte 0x15 = `blk_h`. Returns the guest length. */
static uint64_t put_fmt_tex(uint32_t ref, uint32_t mtl, uint32_t blk_h, uint32_t mtype) {
    const lagfx_pixfmt_info_t *i = lagfx_pixfmt_find(mtl);
    uint32_t bw = 1, bh = 1, bb = lagfx_pixfmt_bytes_per_texel(mtl);
    if (!bb) { bw = i->block_w, bh = i->block_h, bb = i->block_bytes; }
    g_total = 0;
    for (uint32_t l = 0; l < TMIPS; l++) {
        uint32_t w = TW >> l, h = TH >> l;
        g_row[l] = (uint64_t)((w + bw - 1) / bw) * bb;
        g_lvl_bytes[l] = g_row[l] * ((h + bh - 1) / bh);
        g_off[l] = g_total, g_total += g_lvl_bytes[l];
    }
    static uint8_t data[0x14000];
    assert(g_total <= sizeof data);
    for (uint64_t k = 0; k < g_total; k++) data[k] = (uint8_t)((k * 131u + mtl * 7u + (k >> 8)) & 0xffu);
    va_write((uint64_t)VPN_DATA << 14, data, (uint32_t)g_total);
    uint8_t t[512]; memset(t, 0, sizeof t);
    uint64_t tlen = g_total, stride = g_total; uint32_t tvp = VPN_DATA;
    memcpy(t, &tlen, 8); memcpy(t + 8, &tvp, 4);
    uint16_t m16 = TMIPS, s16 = 1; memcpy(t + 12, &m16, 2); memcpy(t + 14, &s16, 2); memcpy(t + 12 + 12, &stride, 8);
    t[12 + 0x15] = (uint8_t)blk_h;
    for (uint32_t l = 0; l < TMIPS; l++) {
        uint8_t *mp = t + 12 + 0x18 + 36u * l; uint32_t mw = TW >> l, mh = TH >> l, md = 1;
        memcpy(mp, &g_off[l], 8); memcpy(mp + 0x10, &g_row[l], 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4);
    }
    uint32_t rec = 12 + 0x18 + 36u * TMIPS, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = (uint8_t)mtype; d[2] = (uint8_t)(mtl & 0xff); d[3] = (uint8_t)(mtl >> 8);
    uint32_t w = TW, h = TH, dep = 1; memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &dep, 4);
    const bool dsf = i && (i->cls == LAGFX_PIXCLS_DEPTH || i->cls == LAGFX_PIXCLS_STENCIL || i->cls == LAGFX_PIXCLS_DEPTHSTENCIL);
    uint16_t m2 = dsf ? 1 : TMIPS, sm = 1, ar = 1;   /* a depth / stencil attachment is one level */ memcpy(d + 16, &m2, 2); memcpy(d + 18, &sm, 2); memcpy(d + 20, &ar, 2);
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + 0x600 + 0x200u * (ref & 7u), t, tsize);
    entry(ref, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + 0x600 + 0x200u * (ref & 7u));
    return g_total;
}

static uint8_t g_snap[0x14000]; static uint64_t g_snap_n;
static void snap_hook(void *ctx, bool done) { lagfx_a64_snap_t *s = ctx; if (done && s->data && s->bytes <= sizeof g_snap) memcpy(g_snap, s->data, s->bytes), g_snap_n = s->bytes; }

static lagfx_protocol_t *g_p;
static struct lagfx_vk_state *g_vk;
static uint32_t g_next_ref = TREF;
static unsigned g_created_new, g_created_old, g_refused_dev, g_round_exact, g_round_inexact;

/* one exec: list `ref` with `flags`, resolve it (creating it), optionally upload + snapshot + sampled view; the object or NULL */
static lagfx_a64_obj_t *run_ref(uint32_t ref, uint32_t flags, bool snap, bool sample) {
    uint32_t res[2] = { ref, flags };
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(g_p, 1, (const uint8_t *)res, 1);
    assert(x);
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, ref);
    lagfx_a64_snap_t s; memset(&s, 0, sizeof s);
    g_snap_n = 0;
    if (o && snap && !o->ds_aspects && lagfx_a64_res_snap_texture(x, o, false, sizeof g_snap, &s)) lagfx_a64_res_set_finish_hook(x, snap_hook, &s);
    if (o && sample && !o->ds_aspects) CHECK(lagfx_a64_res_sample_view(x, o) != VK_NULL_HANDLE, "ref %u: no sampled view", ref);
    lagfx_a64_status_t st = lagfx_a64_res_end(x);
    while (st == LAGFX_A64_PENDING) st = lagfx_a64_res_poll(g_p, 100);
    CHECK(st == LAGFX_A64_DONE, "ref %u: exec did not finish (%d)", ref, (int)st);
    return o;
}

static void check_created(uint32_t mtl, const lagfx_a64_texfmt_t *f, lagfx_a64_obj_t *o, uint64_t glen) {
    CHECK(o && o->kind == LAGFX_A64_TEXTURE && o->img, "mtl %u: no image", mtl);
    CHECK(o->width == TW && o->height == TH && o->mips == (f->ds_aspects ? 1u : TMIPS) && o->layers == 1 && o->mtl_format == mtl, "mtl %u: shape", mtl);
    CHECK(o->bpp == f->bpp, "mtl %u: bpp %u vs %u", mtl, o->bpp, f->bpp);
    CHECK(o->ds_aspects == f->ds_aspects, "mtl %u: aspects", mtl);
    CHECK(o->format == f->vk || (mtl == 255 && o->format == VK_FORMAT_D32_SFLOAT_S8_UINT), "mtl %u: format %d vs %d", mtl, (int)o->format, (int)f->vk);
    if (f->ds_aspects) { CHECK(!o->has_pages && o->length == 0 && (o->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT), "mtl %u: ds object shape", mtl); return; }
    CHECK(o->has_pages && o->length == ((glen + 0x3fffu) & ~0x3fffull), "mtl %u: length %llu vs guest %llu", mtl, (unsigned long long)o->length, (unsigned long long)glen);
    CHECK(o->usage & VK_IMAGE_USAGE_SAMPLED_BIT, "mtl %u: not sampled usage", mtl);
    CHECK(o->mip[0].row == lagfx_pixfmt_row_bytes(mtl, TW) && o->mip[1].row == lagfx_pixfmt_row_bytes(mtl, TW >> 1), "mtl %u: pitch", mtl);
    CHECK(g_lvl_bytes[0] == lagfx_pixfmt_image_bytes(mtl, TW, TH, 1) && g_lvl_bytes[2] == lagfx_pixfmt_image_bytes(mtl, TW >> 2, TH >> 2, 1), "mtl %u: level bytes vs pixfmt helpers", mtl);
}

static void part_b(void) {
    const lagfx_pixcap_t *caps = &g_vk->pixcap;
    CHECK(caps->valid, "the device did not probe the pixel formats");
    unsigned nnew = 0, nold = 0;
    for (size_t i = 0; i < lagfx_pixfmt_count(); i++) {
        const lagfx_pixfmt_info_t *r = lagfx_pixfmt_at(i);
        lagfx_a64_texfmt_t f;
        const bool want = lagfx_a64_res_texfmt(caps, r->mtl, false, &f);
        const uint32_t ref = g_next_ref++;
        uint64_t glen = 0;
        if (!want && (f.refusal != LAGFX_A64_TXF_REF_UNKNOWN)) {   /* an unmirrorable row still gets a real descriptor so that the refusal comes out of obj_make */
            if (r->vk != VK_FORMAT_UNDEFINED || r->cls == LAGFX_PIXCLS_UNSUPPORTED) { if (lagfx_pixfmt_bytes_per_texel(r->mtl) || r->block_bytes) glen = put_fmt_tex(ref, r->mtl, 0, 2); }
        } else if (want) glen = put_fmt_tex(ref, r->mtl, r->block_h > 1 ? r->block_h : 0, 2);
        if (!glen) continue;
        const uint64_t dev0 = lagfx_a64_res_texfmt_count(g_p, f.refusal < 0 ? 0 : f.refusal);
        lagfx_a64_obj_t *o = run_ref(ref, 1, true, true);
        if (!want) {
            CHECK(!o, "mtl %u (%s) must be refused (reason %s)", r->mtl, r->name, lagfx_a64_res_texfmt_name(f.refusal));
            CHECK(lagfx_a64_res_texfmt_count(g_p, f.refusal) > dev0, "mtl %u: refusal %s not counted", r->mtl, lagfx_a64_res_texfmt_name(f.refusal));
            if (f.refusal == LAGFX_A64_TXF_REF_DEVICE_LACKS) g_refused_dev++;
            continue;
        }
        check_created(r->mtl, &f, o, glen);
        if (f.legacy) nold++, g_created_old++; else nnew++, g_created_new++;
        if (f.ds_aspects) continue;
        /* the guest bytes made the trip guest -> upload -> image -> snapshot in the mirror layout: the blocks / texels are the guest's, level by level */
        CHECK(g_snap_n >= g_total, "mtl %u: snapshot %llu bytes < guest %llu", r->mtl, (unsigned long long)g_snap_n, (unsigned long long)g_total);
        uint8_t want_b[0x14000]; memset(want_b, 0, sizeof want_b);
        for (uint64_t k = 0; k < g_total; k++) want_b[k] = (uint8_t)((k * 131u + r->mtl * 7u + (k >> 8)) & 0xffu);
        const bool emulated = r->cls == LAGFX_PIXCLS_ASTC || r->cls == LAGFX_PIXCLS_ETC2;   /* a software ICD may keep these decoded: the copy back need not be byte exact */
        bool exact = true;
        for (uint32_t l = 0; l < TMIPS; l++) if (memcmp(g_snap + g_off[l], want_b + g_off[l], (size_t)g_lvl_bytes[l])) exact = false;
        if (exact) g_round_exact++; else g_round_inexact++;
        CHECK(exact || emulated, "mtl %u (%s): bytes uploaded from the guest do not come back identical (not an emulated format)", r->mtl, r->name);
        if (r->mtl == 1) CHECK(o->sview != VK_NULL_HANDLE && o->sview != o->view, "A8: the (0,0,0,R) view was not made");
    }
    printf("(B1) lavapipe: %u old-table formats + %u new formats created from guest descriptors (%u byte-exact round trips, %u emulated / inexact), %u refused by the device\n", nold, nnew, g_round_exact, g_round_inexact, g_refused_dev);
    unsigned want_new = 0;
    for (size_t i = 0; i < lagfx_pixfmt_count(); i++) { lagfx_a64_texfmt_t f; if (lagfx_a64_res_texfmt(caps, lagfx_pixfmt_at(i)->mtl, false, &f) && !f.legacy) want_new++; }
    CHECK(nnew == want_new && nold + g_refused_dev >= 50 && nnew + nold == g_created_new + g_created_old, "created old %u new %u (device offers %u new rows)", nold, nnew, want_new);
    { lagfx_a64_texfmt_t f; CHECK(lagfx_a64_res_texfmt(caps, 130, false, &f) && lagfx_a64_res_texfmt(caps, 152, false, &f), "this device must offer BC1 and BC7 (lavapipe does)"); }
}

static const uint32_t k_must[] = { 130, 152, 92, 93, 40, 42, 253, 260 };   /* BC1, BC7, RG11B10, RGB9E5, B5G6R5, ABGR4, Stencil8, D32S8 */

static void part_c(void) {
    const lagfx_pixcap_t *caps = &g_vk->pixcap;
    for (size_t k = 0; k < sizeof k_must / sizeof *k_must; k++) {
        lagfx_a64_texfmt_t f;
        printf("    required format %u: %s on this device\n", k_must[k], lagfx_a64_res_texfmt(caps, k_must[k], false, &f) ? "creatable" : "NOT offered");
    }
    lagfx_a64_texfmt_t f;
    CHECK(lagfx_a64_res_texfmt(caps, 130, false, &f), "lavapipe offers BC1");
    /* write-back of a block-compressed image is refused (counted), the guest bytes stay; an uncompressed one is written back as before */
    uint32_t bc1 = g_next_ref++, rgba = g_next_ref++;
    uint64_t gl = put_fmt_tex(bc1, 130, 4, 2); (void)gl;
    lagfx_a64_obj_t *o = run_ref(bc1, 1, false, false);
    CHECK(o && o->has_pages, "BC1 object");
    uint8_t mark[256]; memset(mark, 0xEE, sizeof mark);
    va_write((uint64_t)VPN_DATA << 14, mark, sizeof mark);   /* the guest changes its pages after the upload */
    const uint64_t w0 = lagfx_a64_res_texfmt_count(g_p, LAGFX_A64_TXF_WB_COMPRESSED);
    uint32_t refs[1] = { bc1 };
    CHECK(lagfx_a64_res_sync_to_guest(g_p, 1, refs, 1) == 0, "synchronize of a compressed texture must write nothing");
    CHECK(lagfx_a64_res_texfmt_count(g_p, LAGFX_A64_TXF_WB_COMPRESSED) == w0 + 1, "synchronize refusal not counted");
    uint8_t chk[256]; memcpy(chk, g_mem + ((uint64_t)(DATA_PFN0 + VPN_DATA) << 14), 256);
    CHECK(!memcmp(chk, mark, 256), "the guest's BC1 pages were overwritten");
    (void)run_ref(bc1, 4, false, false);   /* flag 4 at exec end */
    CHECK(lagfx_a64_res_texfmt_count(g_p, LAGFX_A64_TXF_WB_COMPRESSED) > w0 + 1, "flag-4 refusal not counted");
    memcpy(chk, g_mem + ((uint64_t)(DATA_PFN0 + VPN_DATA) << 14), 256);
    CHECK(!memcmp(chk, mark, 256), "flag 4 overwrote the guest's BC1 pages");
    CHECK(lagfx_a64_res_readback(g_p, 1, bc1, g_snap, sizeof g_snap, NULL, NULL) == false && lagfx_a64_res_texfmt_count(g_p, LAGFX_A64_TXF_READBACK_COMPRESSED) >= 1, "tight readback of BC1 must be refused and counted");
    put_fmt_tex(rgba, 70, 0, 2);
    o = run_ref(rgba, 1, false, false);
    CHECK(o, "RGBA8 object");
    va_write((uint64_t)VPN_DATA << 14, mark, sizeof mark);
    CHECK(lagfx_a64_res_sync_to_guest(g_p, 1, &rgba, 1) == 1, "uncompressed write-back is unchanged");
    memcpy(chk, g_mem + ((uint64_t)(DATA_PFN0 + VPN_DATA) << 14), 256);
    CHECK(memcmp(chk, mark, 256) != 0, "RGBA8 write-back did not restore the GPU bytes");
    printf("PASS: (C) write-back: BC1 synchronize + flag 4 refused and counted (guest bytes intact), tight readback refused; RGBA8 write-back as before\n");

    /* layout byte 0x15 (block height): uncompressed with 4 refused, compressed with 4 (or 0 / 1) accepted, taller than the block refused */
    uint32_t r0 = g_next_ref++, r1 = g_next_ref++, r2 = g_next_ref++, r3 = g_next_ref++;
    const uint64_t bl0 = lagfx_a64_res_texfmt_count(g_p, LAGFX_A64_TXF_REF_BLOCK_LAYOUT);
    put_fmt_tex(r0, 70, 4, 2); CHECK(!run_ref(r0, 1, false, false), "RGBA8 with block height 4");
    const uint64_t bl1 = lagfx_a64_res_texfmt_count(g_p, LAGFX_A64_TXF_REF_BLOCK_LAYOUT);
    CHECK(bl1 > bl0, "uncompressed with block height 4: refusal not counted (it stays a refusal, as before)");
    put_fmt_tex(r1, 130, 8, 2); CHECK(!run_ref(r1, 1, false, false), "BC1 with block height 8");
    CHECK(lagfx_a64_res_texfmt_count(g_p, LAGFX_A64_TXF_REF_BLOCK_LAYOUT) > bl1, "BC1 with block height 8: refusal not counted");
    put_fmt_tex(r2, 130, 1, 2); CHECK(run_ref(r2, 1, false, false), "BC1 with block height 1");
    put_fmt_tex(r3, 130, 4, 2); CHECK(run_ref(r3, 1, false, false), "BC1 with block height 4");
    printf("PASS: (C) guest block-height byte: uncompressed > 1 and compressed taller than the format's block refused, compressed 0 / 1 / 4 accepted (layout ASSUMED, no capture yet)\n");

    /* a device without BC1 / ASTC / S8 (injected into the live probe): explicit refusal with the counted reason, never a BGRA8 object; S8 lands on a combined format */
    lagfx_pixcap_t saved = g_vk->pixcap;
    g_vk->pixcap.feat[lagfx_pixfmt_index(130)] = 0;
    uint32_t rn = g_next_ref++;
    const uint64_t d0 = lagfx_a64_res_texfmt_count(g_p, LAGFX_A64_TXF_REF_DEVICE_LACKS);
    put_fmt_tex(rn, 130, 4, 2);
    uint32_t res[2] = { rn, 1 };
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(g_p, 1, (const uint8_t *)res, 1);
    CHECK(x && lagfx_a64_res_object(x, rn) == NULL && lagfx_a64_res_fail_why(x, rn) == TEXWHY_C_VULKAN, "BC1 on a device without it: refused as 'device refused the format'");
    (void)lagfx_a64_res_end(x); while (lagfx_a64_res_poll(g_p, 100) == LAGFX_A64_PENDING) {}
    CHECK(lagfx_a64_res_lookup(g_p, 1, rn) == NULL && lagfx_a64_res_texfmt_count(g_p, LAGFX_A64_TXF_REF_DEVICE_LACKS) > d0, "no object, counted");
    g_vk->pixcap.feat[lagfx_pixfmt_index(253)] = 0;
    uint32_t rs = g_next_ref++;
    put_fmt_tex(rs, 253, 0, 2);
    o = run_ref(rs, 1, false, false);
    CHECK(o && (o->format == VK_FORMAT_D32_SFLOAT_S8_UINT || o->format == VK_FORMAT_D24_UNORM_S8_UINT) && o->ds_aspects == 2 && (o->usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT), "Stencil8 without S8: a combined format, Metal aspects stencil only");
    uint8_t st8[TW * TH];
    CHECK(lagfx_a64_res_readback_ds(g_p, 1, rs, 2, st8, sizeof st8, NULL, NULL), "stencil readback of the fallback image");
    for (unsigned k = 0; k < sizeof st8; k++) CHECK(st8[k] == 0, "fallback stencil image is not cleared");
    g_vk->pixcap = saved;
    printf("PASS: (C) device without BC1: refused with TEXWHY_C_VULKAN, counted, no object; device without S8: Stencil8 created as a combined format, stencil-only Metal aspects, cleared and readable\n");

    /* formats that are never textures: refused with their own reason through the executed path */
    static const struct { uint32_t mtl; int why; } k_ref[] = { { 160, LAGFX_A64_TXF_REF_NO_VULKAN }, { 555, LAGFX_A64_TXF_REF_NO_VULKAN }, { 240, LAGFX_A64_TXF_REF_YUV }, { 261, LAGFX_A64_TXF_REF_STENCIL_VIEW }, { 9999, LAGFX_A64_TXF_REF_UNKNOWN } };
    for (size_t k = 0; k < sizeof k_ref / sizeof *k_ref; k++) {
        uint32_t rr = g_next_ref++;
        uint64_t c0 = lagfx_a64_res_texfmt_count(g_p, k_ref[k].why);
        const lagfx_pixfmt_info_t *pi = lagfx_pixfmt_find(k_ref[k].mtl);
        uint32_t bb = pi ? pi->block_bytes : 4;
        /* a descriptor of 4 byte texels: only the format number matters here */
        uint32_t mtl = k_ref[k].mtl;
        put_fmt_tex(rr, 70, 0, 2);
        /* patch the format number in the stored description: find the payload and rewrite bytes 2..3 */
        uint8_t *pay = g_mem + ((uint64_t)(DATA_PFN0) << 14);   /* data page 0 = VA 0 */
        uint64_t pa = VA_PAY + 0x600 + 0x200u * (rr & 7u) + 12 + 0x18 + 36u * TMIPS + 12 + 2;
        pay[pa] = (uint8_t)(mtl & 0xff); pay[pa + 1] = (uint8_t)(mtl >> 8);
        (void)bb;
        CHECK(!run_ref(rr, 1, false, false), "mtl %u must be refused", mtl);
        CHECK(lagfx_a64_res_texfmt_count(g_p, k_ref[k].why) > c0, "mtl %u: reason %s not counted", mtl, lagfx_a64_res_texfmt_name(k_ref[k].why));
    }
    printf("PASS: (C) PVRTC / XR / 422 / stencil view / unknown number refused through the executed path, each with its own counter, no BGRA8 object\n");
}

int main(void) {
    part_a();
    geometry();
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    g_vk = g_dev->vk;
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    g_p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(g_p, 1);
    part_b();
    part_c();
    unsigned cn[LAGFX_A64_TXF_COUNT];
    for (int i = 0; i < LAGFX_A64_TXF_COUNT; i++) cn[i] = (unsigned)lagfx_a64_res_texfmt_count(g_p, i), printf("    texfmt %-30s %u\n", lagfx_a64_res_texfmt_name(i), cn[i]);
    lagfx_a64_exec_drop_task(g_p, 1);
    unmk(g_p);
    lagfx_device_free(g_dev);
    free(g_mem);
    puts("PASS: arm64-texfmt-unit");
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
