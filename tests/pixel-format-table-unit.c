/* Full Metal MTLPixelFormat -> Vulkan table (src/vulkan/pixfmt.c): every row against an independently written expectation, the sorted / unique / sized invariants, the
 * per-device probe and fallback logic with an INJECTED device that says "no", the unsupported / unknown refusals (no silent BGRA8), block / aspect / size helpers, and a lavapipe
 * (or any ICD) section that creates an image for every row the device offers and round-trips bytes through buffer<->image copies sized by the helpers. Self-skips the device part
 * without a Vulkan ICD. SPDX-License-Identifier: MIT */
#include "vulkan/pixfmt.h"
#include "vulkan/iosurface.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail, g_pass;
#define CHECK(c, ...) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* expected: mtl, vk, block w, h, bytes, aspect(1 color, 2 depth, 4 stencil as VK bits via ASP) */
typedef struct { uint32_t m; VkFormat vk; unsigned bw, bh, by; VkImageAspectFlags asp; const char *name; } exp_t;
#define CO VK_IMAGE_ASPECT_COLOR_BIT
#define E(m, n, vk, by) { m, VK_FORMAT_##vk, 1, 1, by, CO, n }
#define EB(m, n, vk, by) { m, VK_FORMAT_##vk, 4, 4, by, CO, n }
#define EA(m, n, sz, sfx, w, h) { m, VK_FORMAT_ASTC_##sz##_##sfx##_BLOCK, w, h, 16, CO, n }
static const exp_t k_exp[] = {
    E(1, "A8Unorm", R8_UNORM, 1), E(10, "R8Unorm", R8_UNORM, 1), E(11, "R8Unorm_sRGB", R8_SRGB, 1), E(12, "R8Snorm", R8_SNORM, 1), E(13, "R8Uint", R8_UINT, 1), E(14, "R8Sint", R8_SINT, 1),
    E(20, "R16Unorm", R16_UNORM, 2), E(22, "R16Snorm", R16_SNORM, 2), E(23, "R16Uint", R16_UINT, 2), E(24, "R16Sint", R16_SINT, 2), E(25, "R16Float", R16_SFLOAT, 2),
    E(30, "RG8Unorm", R8G8_UNORM, 2), E(31, "RG8Unorm_sRGB", R8G8_SRGB, 2), E(32, "RG8Snorm", R8G8_SNORM, 2), E(33, "RG8Uint", R8G8_UINT, 2), E(34, "RG8Sint", R8G8_SINT, 2),
    E(40, "B5G6R5Unorm", R5G6B5_UNORM_PACK16, 2), E(41, "A1BGR5Unorm", R5G5B5A1_UNORM_PACK16, 2), E(42, "ABGR4Unorm", R4G4B4A4_UNORM_PACK16, 2), E(43, "BGR5A1Unorm", A1R5G5B5_UNORM_PACK16, 2),
    E(53, "R32Uint", R32_UINT, 4), E(54, "R32Sint", R32_SINT, 4), E(55, "R32Float", R32_SFLOAT, 4),
    E(60, "RG16Unorm", R16G16_UNORM, 4), E(62, "RG16Snorm", R16G16_SNORM, 4), E(63, "RG16Uint", R16G16_UINT, 4), E(64, "RG16Sint", R16G16_SINT, 4), E(65, "RG16Float", R16G16_SFLOAT, 4),
    E(70, "RGBA8Unorm", R8G8B8A8_UNORM, 4), E(71, "RGBA8Unorm_sRGB", R8G8B8A8_SRGB, 4), E(72, "RGBA8Snorm", R8G8B8A8_SNORM, 4), E(73, "RGBA8Uint", R8G8B8A8_UINT, 4), E(74, "RGBA8Sint", R8G8B8A8_SINT, 4),
    E(80, "BGRA8Unorm", B8G8R8A8_UNORM, 4), E(81, "BGRA8Unorm_sRGB", B8G8R8A8_SRGB, 4),
    E(90, "RGB10A2Unorm", A2B10G10R10_UNORM_PACK32, 4), E(91, "RGB10A2Uint", A2B10G10R10_UINT_PACK32, 4), E(92, "RG11B10Float", B10G11R11_UFLOAT_PACK32, 4), E(93, "RGB9E5Float", E5B9G9R9_UFLOAT_PACK32, 4),
    E(94, "BGR10A2Unorm", A2R10G10B10_UNORM_PACK32, 4),
    E(103, "RG32Uint", R32G32_UINT, 8), E(104, "RG32Sint", R32G32_SINT, 8), E(105, "RG32Float", R32G32_SFLOAT, 8),
    E(110, "RGBA16Unorm", R16G16B16A16_UNORM, 8), E(112, "RGBA16Snorm", R16G16B16A16_SNORM, 8), E(113, "RGBA16Uint", R16G16B16A16_UINT, 8), E(114, "RGBA16Sint", R16G16B16A16_SINT, 8), E(115, "RGBA16Float", R16G16B16A16_SFLOAT, 8),
    E(123, "RGBA32Uint", R32G32B32A32_UINT, 16), E(124, "RGBA32Sint", R32G32B32A32_SINT, 16), E(125, "RGBA32Float", R32G32B32A32_SFLOAT, 16),
    EB(130, "BC1_RGBA", BC1_RGBA_UNORM_BLOCK, 8), EB(131, "BC1_RGBA_sRGB", BC1_RGBA_SRGB_BLOCK, 8), EB(132, "BC2_RGBA", BC2_UNORM_BLOCK, 16), EB(133, "BC2_RGBA_sRGB", BC2_SRGB_BLOCK, 16),
    EB(134, "BC3_RGBA", BC3_UNORM_BLOCK, 16), EB(135, "BC3_RGBA_sRGB", BC3_SRGB_BLOCK, 16), EB(140, "BC4_RUnorm", BC4_UNORM_BLOCK, 8), EB(141, "BC4_RSnorm", BC4_SNORM_BLOCK, 8),
    EB(142, "BC5_RGUnorm", BC5_UNORM_BLOCK, 16), EB(143, "BC5_RGSnorm", BC5_SNORM_BLOCK, 16), EB(150, "BC6H_RGBFloat", BC6H_SFLOAT_BLOCK, 16), EB(151, "BC6H_RGBUfloat", BC6H_UFLOAT_BLOCK, 16),
    EB(152, "BC7_RGBAUnorm", BC7_UNORM_BLOCK, 16), EB(153, "BC7_RGBAUnorm_sRGB", BC7_SRGB_BLOCK, 16),
    EB(170, "EAC_R11Unorm", EAC_R11_UNORM_BLOCK, 8), EB(172, "EAC_R11Snorm", EAC_R11_SNORM_BLOCK, 8), EB(174, "EAC_RG11Unorm", EAC_R11G11_UNORM_BLOCK, 16), EB(176, "EAC_RG11Snorm", EAC_R11G11_SNORM_BLOCK, 16),
    EB(178, "EAC_RGBA8", ETC2_R8G8B8A8_UNORM_BLOCK, 16), EB(179, "EAC_RGBA8_sRGB", ETC2_R8G8B8A8_SRGB_BLOCK, 16), EB(180, "ETC2_RGB8", ETC2_R8G8B8_UNORM_BLOCK, 8), EB(181, "ETC2_RGB8_sRGB", ETC2_R8G8B8_SRGB_BLOCK, 8),
    EB(182, "ETC2_RGB8A1", ETC2_R8G8B8A1_UNORM_BLOCK, 8), EB(183, "ETC2_RGB8A1_sRGB", ETC2_R8G8B8A1_SRGB_BLOCK, 8),
    /* ASTC sRGB (186..) */
    EA(186, "ASTC_4x4_sRGB", 4x4, SRGB, 4, 4), EA(187, "ASTC_5x4_sRGB", 5x4, SRGB, 5, 4), EA(188, "ASTC_5x5_sRGB", 5x5, SRGB, 5, 5), EA(189, "ASTC_6x5_sRGB", 6x5, SRGB, 6, 5), EA(190, "ASTC_6x6_sRGB", 6x6, SRGB, 6, 6),
    EA(192, "ASTC_8x5_sRGB", 8x5, SRGB, 8, 5), EA(193, "ASTC_8x6_sRGB", 8x6, SRGB, 8, 6), EA(194, "ASTC_8x8_sRGB", 8x8, SRGB, 8, 8), EA(195, "ASTC_10x5_sRGB", 10x5, SRGB, 10, 5), EA(196, "ASTC_10x6_sRGB", 10x6, SRGB, 10, 6),
    EA(197, "ASTC_10x8_sRGB", 10x8, SRGB, 10, 8), EA(198, "ASTC_10x10_sRGB", 10x10, SRGB, 10, 10), EA(199, "ASTC_12x10_sRGB", 12x10, SRGB, 12, 10), EA(200, "ASTC_12x12_sRGB", 12x12, SRGB, 12, 12),
    /* ASTC LDR (204..) */
    EA(204, "ASTC_4x4_LDR", 4x4, UNORM, 4, 4), EA(205, "ASTC_5x4_LDR", 5x4, UNORM, 5, 4), EA(206, "ASTC_5x5_LDR", 5x5, UNORM, 5, 5), EA(207, "ASTC_6x5_LDR", 6x5, UNORM, 6, 5), EA(208, "ASTC_6x6_LDR", 6x6, UNORM, 6, 6),
    EA(210, "ASTC_8x5_LDR", 8x5, UNORM, 8, 5), EA(211, "ASTC_8x6_LDR", 8x6, UNORM, 8, 6), EA(212, "ASTC_8x8_LDR", 8x8, UNORM, 8, 8), EA(213, "ASTC_10x5_LDR", 10x5, UNORM, 10, 5), EA(214, "ASTC_10x6_LDR", 10x6, UNORM, 10, 6),
    EA(215, "ASTC_10x8_LDR", 10x8, UNORM, 10, 8), EA(216, "ASTC_10x10_LDR", 10x10, UNORM, 10, 10), EA(217, "ASTC_12x10_LDR", 12x10, UNORM, 12, 10), EA(218, "ASTC_12x12_LDR", 12x12, UNORM, 12, 12),
    /* ASTC HDR (222..) */
    EA(222, "ASTC_4x4_HDR", 4x4, SFLOAT, 4, 4), EA(223, "ASTC_5x4_HDR", 5x4, SFLOAT, 5, 4), EA(224, "ASTC_5x5_HDR", 5x5, SFLOAT, 5, 5), EA(225, "ASTC_6x5_HDR", 6x5, SFLOAT, 6, 5), EA(226, "ASTC_6x6_HDR", 6x6, SFLOAT, 6, 6),
    EA(228, "ASTC_8x5_HDR", 8x5, SFLOAT, 8, 5), EA(229, "ASTC_8x6_HDR", 8x6, SFLOAT, 8, 6), EA(230, "ASTC_8x8_HDR", 8x8, SFLOAT, 8, 8), EA(231, "ASTC_10x5_HDR", 10x5, SFLOAT, 10, 5), EA(232, "ASTC_10x6_HDR", 10x6, SFLOAT, 10, 6),
    EA(233, "ASTC_10x8_HDR", 10x8, SFLOAT, 10, 8), EA(234, "ASTC_10x10_HDR", 10x10, SFLOAT, 10, 10), EA(235, "ASTC_12x10_HDR", 12x10, SFLOAT, 12, 10), EA(236, "ASTC_12x12_HDR", 12x12, SFLOAT, 12, 12),
    { 240, VK_FORMAT_G8B8G8R8_422_UNORM, 2, 1, 4, CO, "GBGR422" }, { 241, VK_FORMAT_B8G8R8G8_422_UNORM, 2, 1, 4, CO, "BGRG422" },
    { 250, VK_FORMAT_D16_UNORM, 1, 1, 2, VK_IMAGE_ASPECT_DEPTH_BIT, "Depth16Unorm" }, { 252, VK_FORMAT_D32_SFLOAT, 1, 1, 4, VK_IMAGE_ASPECT_DEPTH_BIT, "Depth32Float" },
    { 253, VK_FORMAT_S8_UINT, 1, 1, 1, VK_IMAGE_ASPECT_STENCIL_BIT, "Stencil8" },
    { 255, VK_FORMAT_D24_UNORM_S8_UINT, 1, 1, 4, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, "Depth24Unorm_Stencil8" },
    { 260, VK_FORMAT_D32_SFLOAT_S8_UINT, 1, 1, 8, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, "Depth32Float_Stencil8" },
    { 261, VK_FORMAT_D32_SFLOAT_S8_UINT, 1, 1, 1, VK_IMAGE_ASPECT_STENCIL_BIT, "X32_Stencil8" }, { 262, VK_FORMAT_D24_UNORM_S8_UINT, 1, 1, 1, VK_IMAGE_ASPECT_STENCIL_BIT, "X24_Stencil8" },
};
static const uint32_t k_unsupported[] = { 160, 161, 162, 163, 164, 165, 166, 167, 552, 553, 554, 555 };
/* values of the Metal enum gaps / non-values that must be UNKNOWN (never a row) */
static const uint32_t k_unknown[] = { 0, 2, 9, 15, 21, 26, 29, 35, 44, 61, 111, 100, 126, 136, 144, 154, 155, 168, 169, 171, 173, 184, 185, 191, 201, 202, 203, 209, 219, 220, 221, 227, 237, 242, 251, 254, 256, 263, 541, 999, 0xffffffffu };

/* ---- injected device ---- */
typedef struct { VkFormat missing[160]; unsigned nmissing; VkFormatFeatureFlags all; VkFormatFeatureFlags only_sampled_for_compressed; } fake_t;
static void fake_query(void *c, VkFormat f, VkFormatFeatureFlags *out) {
    fake_t *d = c; *out = d->all;
    for (unsigned i = 0; i < d->nmissing; i++) if (d->missing[i] == f) *out = 0;
}
static const VkFormatFeatureFlags ALLF = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;

static void test_table(void) {
    const size_t n = lagfx_pixfmt_count();
    size_t implemented = 0;
    for (size_t i = 0; i < n; i++) {
        const lagfx_pixfmt_info_t *r = lagfx_pixfmt_at(i);
        if (i) CHECK(lagfx_pixfmt_at(i - 1)->mtl < r->mtl, "table sorted and unique at row %zu (%s)", i, r->name);
        CHECK(lagfx_pixfmt_index(r->mtl) == (int)i && lagfx_pixfmt_find(r->mtl) == r, "find(%u) returns row %zu", r->mtl, i);
        if (r->vk != VK_FORMAT_UNDEFINED) implemented++;
    }
    CHECK(lagfx_pixfmt_at(n) == NULL, "at() past the end is NULL");
    CHECK(n <= LAGFX_PIXCAP_MAX, "probe storage fits the table");
    const size_t ne = sizeof k_exp / sizeof *k_exp, nu = sizeof k_unsupported / sizeof *k_unsupported;
    CHECK(n == ne + nu, "table has %zu rows, expectations cover %zu + %zu unsupported", n, ne, nu);
    for (size_t i = 0; i < ne; i++) {
        const exp_t *e = &k_exp[i];
        const lagfx_pixfmt_info_t *r = lagfx_pixfmt_find(e->m);
        CHECK(r != NULL, "pixel %u (%s) has a row", e->m, e->name);
        if (!r) continue;
        CHECK(r->vk == e->vk, "pixel %u (%s): vk %d want %d", e->m, e->name, (int)r->vk, (int)e->vk);
        CHECK(r->block_w == e->bw && r->block_h == e->bh && r->block_bytes == e->by, "pixel %u (%s): block %ux%u/%u want %ux%u/%u", e->m, e->name, r->block_w, r->block_h, r->block_bytes, e->bw, e->bh, e->by);
        CHECK(r->aspect == e->asp, "pixel %u (%s): aspect 0x%x want 0x%x", e->m, e->name, (unsigned)r->aspect, (unsigned)e->asp);
        CHECK(!strcmp(r->name, e->name), "pixel %u name %s want %s", e->m, r->name, e->name);
        CHECK(lagfx_pixfmt_native_vk(e->m) == e->vk && lagfx_metal_pixel_format_to_vk(e->m) == e->vk, "pixel %u (%s): native / legacy entry point", e->m, e->name);
        CHECK(lagfx_pixfmt_aspect(e->m) == e->asp, "pixel %u aspect helper", e->m);
        CHECK(lagfx_pixfmt_row_bytes(e->m, 37) == (uint64_t)((37 + e->bw - 1) / e->bw) * e->by, "pixel %u row bytes for width 37", e->m);
        CHECK(lagfx_pixfmt_image_bytes(e->m, 37, 19, 3) == (uint64_t)((37 + e->bw - 1) / e->bw) * ((19 + e->bh - 1) / e->bh) * e->by * 3u, "pixel %u image bytes 37x19x3", e->m);
        CHECK(lagfx_pixfmt_bytes_per_texel(e->m) == (e->bw == 1 && e->bh == 1 ? e->by : 0u), "pixel %u bytes per texel", e->m);
        /* class / size consistency: colour-class uncompressed formats are never assumed 4 bytes */
        if (r->cls == LAGFX_PIXCLS_BC || r->cls == LAGFX_PIXCLS_ETC2) CHECK(r->block_w == 4 && r->block_h == 4 && (r->block_bytes == 8 || r->block_bytes == 16), "pixel %u 4x4 block", e->m);
        if (r->cls == LAGFX_PIXCLS_ASTC) CHECK(r->block_bytes == 16 && (r->flags & LAGFX_PIXF_PROBE), "pixel %u astc 128-bit block + probe", e->m);
        if (r->flags & LAGFX_PIXF_SRGB) CHECK(strstr(r->name, "sRGB") != NULL, "pixel %u sRGB flag matches name", e->m);
    }
    for (size_t i = 0; i < nu; i++) {
        const uint32_t m = k_unsupported[i];
        const lagfx_pixfmt_info_t *r = lagfx_pixfmt_find(m);
        CHECK(r && r->vk == VK_FORMAT_UNDEFINED && r->cls == LAGFX_PIXCLS_UNSUPPORTED && r->why && r->why[0], "pixel %u has an explicit unsupported row with a reason", m);
        CHECK(lagfx_metal_pixel_format_to_vk(m) == VK_FORMAT_UNDEFINED && lagfx_pixfmt_row_bytes(m, 16) == 0 && lagfx_pixfmt_image_bytes(m, 4, 4, 1) == 0 && lagfx_pixfmt_bytes_per_texel(m) == 0, "pixel %u unsupported: UNDEFINED and no sizes", m);
        lagfx_pixfmt_res_t res; CHECK(!lagfx_pixfmt_resolve(NULL, m, 0, &res) && res.status == LAGFX_PIXRES_UNSUPPORTED && res.vk == VK_FORMAT_UNDEFINED && res.info == r, "pixel %u resolves as UNSUPPORTED", m);
    }
    for (size_t i = 0; i < sizeof k_unknown / sizeof *k_unknown; i++) {
        const uint32_t m = k_unknown[i];
        CHECK(lagfx_pixfmt_find(m) == NULL && lagfx_pixfmt_index(m) == -1, "value %u is not a row", m);
        CHECK(lagfx_metal_pixel_format_to_vk(m) == VK_FORMAT_UNDEFINED, "value %u: UNDEFINED, not BGRA8", m);
        lagfx_pixfmt_res_t res; CHECK(!lagfx_pixfmt_resolve(NULL, m, 0, &res) && res.status == LAGFX_PIXRES_UNKNOWN && res.vk == VK_FORMAT_UNDEFINED && res.info == NULL, "value %u resolves as UNKNOWN", m);
        CHECK(lagfx_pixfmt_row_bytes(m, 8) == 0 && lagfx_pixfmt_aspect(m) == 0, "value %u: no sizes", m);
    }
    printf("table: %zu rows surveyed, %zu with a Vulkan format, %zu explicitly unsupported\n", n, implemented, n - implemented);
    CHECK(implemented == ne, "implemented count %zu == expected %zu", implemented, ne);
    /* nothing in the table maps two different Metal formats of different byte size to one VkFormat (A8 / R8 and the depth-stencil views excepted, same size / aspect-only) */
    for (size_t i = 0; i < n; i++) for (size_t j = i + 1; j < n; j++) {
        const lagfx_pixfmt_info_t *a = lagfx_pixfmt_at(i), *b = lagfx_pixfmt_at(j);
        if (a->vk != VK_FORMAT_UNDEFINED && a->vk == b->vk && a->aspect == b->aspect) CHECK(a->block_bytes == b->block_bytes, "%s / %s share a VkFormat with different sizes", a->name, b->name);
    }
    /* the public iosurface wire mapping keeps the compositor's formats and the FourCCs */
    CHECK(lagfx_iosurface_wire_format_to_vk(0x42475241u) == VK_FORMAT_B8G8R8A8_UNORM && lagfx_iosurface_wire_format_to_vk(80) == VK_FORMAT_B8G8R8A8_UNORM, "wire: 'BGRA' and 80");
    CHECK(lagfx_iosurface_wire_format_to_vk(0x52476841u) == VK_FORMAT_R16G16B16A16_SFLOAT && lagfx_iosurface_wire_format_to_vk(0x4c303038u) == VK_FORMAT_R8_UNORM && lagfx_iosurface_wire_format_to_vk(0x52474241u) == VK_FORMAT_R8G8B8A8_UNORM, "wire: RGhA / L008 / RGBA");
    CHECK(lagfx_iosurface_wire_format_to_vk(0xdeadbeefu) == VK_FORMAT_UNDEFINED && lagfx_iosurface_wire_format_to_vk(0) == VK_FORMAT_UNDEFINED, "wire: unknown stays UNDEFINED");
}

static void test_probe_resolve(void) {
    lagfx_pixfmt_res_t r;
    /* unprobed: native accepted for every supported row */
    for (size_t i = 0; i < sizeof k_exp / sizeof *k_exp; i++) { CHECK(lagfx_pixfmt_resolve(NULL, k_exp[i].m, ALLF, &r) && r.status == LAGFX_PIXRES_OK && r.vk == k_exp[i].vk, "unprobed %s native", k_exp[i].name);
        CHECK(r.block_w == k_exp[i].bw && r.block_h == k_exp[i].bh && r.block_bytes == k_exp[i].by, "res block of %s", k_exp[i].name); }
    lagfx_pixcap_t caps0; memset(&caps0, 0, sizeof caps0);
    CHECK(lagfx_pixfmt_resolve(&caps0, 80, ALLF, &r) && r.status == LAGFX_PIXRES_OK, "valid == false behaves as unprobed");

    /* a device with everything */
    fake_t full = { .nmissing = 0, .all = ALLF };
    lagfx_pixcap_t caps; lagfx_pixcap_probe_with(&caps, fake_query, &full);
    CHECK(caps.valid && caps.n == lagfx_pixfmt_count(), "probe fills every row");
    for (size_t i = 0; i < sizeof k_exp / sizeof *k_exp; i++) { CHECK(lagfx_pixfmt_resolve(&caps, k_exp[i].m, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r) && r.status == LAGFX_PIXRES_OK && r.vk == k_exp[i].vk, "full device: %s native", k_exp[i].name); }
    CHECK(lagfx_pixfmt_resolve(&caps, 255, 0, &r) && r.vk == VK_FORMAT_D24_UNORM_S8_UINT && r.image_aspect == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT), "D24S8 native aspects");
    char line[400]; CHECK(lagfx_pixcap_describe(&caps, "full", line, sizeof line) == 0 && strstr(line, "0 missing"), "describe: nothing missing (%s)", line);

    /* a device without D24S8, S8, BC, ASTC, ETC2 and the 16-bit packed formats (typical mobile/desktop gaps) */
    fake_t d = { .all = ALLF };
    #define MISS(f) d.missing[d.nmissing++] = VK_FORMAT_##f
    MISS(D24_UNORM_S8_UINT); MISS(S8_UINT); MISS(BC1_RGBA_UNORM_BLOCK); MISS(BC7_UNORM_BLOCK); MISS(ASTC_4x4_UNORM_BLOCK); MISS(ASTC_4x4_SFLOAT_BLOCK); MISS(ETC2_R8G8B8_UNORM_BLOCK);
    MISS(R4G4B4A4_UNORM_PACK16); MISS(R16G16_UNORM); MISS(G8B8G8R8_422_UNORM);
    lagfx_pixcap_probe_with(&caps, fake_query, &d);
    CHECK(lagfx_pixfmt_resolve(&caps, 255, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT, &r) && r.status == LAGFX_PIXRES_FALLBACK && r.vk == VK_FORMAT_D32_SFLOAT_S8_UINT && r.image_aspect == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) && r.view_aspect == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT), "D24S8 -> D32S8 fallback");
    CHECK(lagfx_pixfmt_resolve(&caps, 253, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT, &r) && r.status == LAGFX_PIXRES_FALLBACK && r.vk == VK_FORMAT_D32_SFLOAT_S8_UINT && r.view_aspect == VK_IMAGE_ASPECT_STENCIL_BIT && (r.image_aspect & VK_IMAGE_ASPECT_DEPTH_BIT), "Stencil8 -> D32S8, stencil-only view over a combined image");
    CHECK(lagfx_pixfmt_resolve(&caps, 262, 0, &r) && r.status == LAGFX_PIXRES_FALLBACK && r.vk == VK_FORMAT_D32_SFLOAT_S8_UINT && r.view_aspect == VK_IMAGE_ASPECT_STENCIL_BIT, "X24_Stencil8 -> D32S8");
    CHECK(lagfx_pixfmt_resolve(&caps, 261, 0, &r) && r.status == LAGFX_PIXRES_OK && r.vk == VK_FORMAT_D32_SFLOAT_S8_UINT, "X32_Stencil8 native");
    CHECK(!lagfx_pixfmt_resolve(&caps, 130, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r) && r.status == LAGFX_PIXRES_DEVICE_LACKS && r.vk == VK_FORMAT_UNDEFINED, "BC1 missing: DEVICE_LACKS, no software decode, no guess");
    CHECK(!lagfx_pixfmt_resolve(&caps, 152, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r) && r.status == LAGFX_PIXRES_DEVICE_LACKS, "BC7 missing");
    CHECK(lagfx_pixfmt_resolve(&caps, 132, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r) && r.status == LAGFX_PIXRES_OK, "BC2 present");
    CHECK(!lagfx_pixfmt_resolve(&caps, 204, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r) && !lagfx_pixfmt_resolve(&caps, 222, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r) && lagfx_pixfmt_resolve(&caps, 205, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r), "ASTC 4x4 LDR / HDR missing, 5x4 present");
    CHECK(!lagfx_pixfmt_resolve(&caps, 180, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r) && r.status == LAGFX_PIXRES_DEVICE_LACKS, "ETC2 RGB8 missing");
    CHECK(!lagfx_pixfmt_resolve(&caps, 42, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r) && r.status == LAGFX_PIXRES_DEVICE_LACKS, "ABGR4 missing: no repack to RGBA8");
    CHECK(!lagfx_pixfmt_resolve(&caps, 60, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT, &r) && r.status == LAGFX_PIXRES_DEVICE_LACKS && lagfx_pixfmt_resolve(&caps, 62, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT, &r), "RG16Unorm missing, RG16Snorm present");
    CHECK(!lagfx_pixfmt_resolve(&caps, 240, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r), "GBGR422 missing");
    unsigned miss = lagfx_pixcap_describe(&caps, "gappy", line, sizeof line);
    CHECK(miss == 8 && strstr(line, "BC1_RGBA") && strstr(line, "via fallback"), "describe lists the missing formats (%u): %s", miss, line);
    /* a required feature the format has not: a fallback that has it is used, otherwise DEVICE_LACKS */
    fake_t partial = { .all = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT };
    lagfx_pixcap_probe_with(&caps, fake_query, &partial);
    CHECK(lagfx_pixfmt_resolve(&caps, 130, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r) && !lagfx_pixfmt_resolve(&caps, 130, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT, &r) && r.status == LAGFX_PIXRES_DEVICE_LACKS, "feature-specific: sampled yes, attachment no");
    /* a device with ONLY D24S8: Depth32Float_Stencil8 has no fallback (never silently lossy), stencil views use the other combined format */
    fake_t only24 = { .all = ALLF }; only24.missing[only24.nmissing++] = VK_FORMAT_D32_SFLOAT_S8_UINT; only24.missing[only24.nmissing++] = VK_FORMAT_S8_UINT;
    lagfx_pixcap_probe_with(&caps, fake_query, &only24);
    CHECK(!lagfx_pixfmt_resolve(&caps, 260, 0, &r) && r.status == LAGFX_PIXRES_DEVICE_LACKS, "D32S8 absent: no lossy D24S8 substitution");
    CHECK(lagfx_pixfmt_resolve(&caps, 253, 0, &r) && r.vk == VK_FORMAT_D24_UNORM_S8_UINT && r.status == LAGFX_PIXRES_FALLBACK, "S8 -> D24S8 when only that exists");
    CHECK(lagfx_pixfmt_resolve(&caps, 261, 0, &r) && r.vk == VK_FORMAT_D24_UNORM_S8_UINT, "X32 stencil view -> D24S8 when only that exists");
    CHECK(strcmp(lagfx_pixres_name(LAGFX_PIXRES_DEVICE_LACKS), "device-lacks") == 0 && strcmp(lagfx_pixres_name(99), "?") == 0, "status names");
}

/* ---------------- ICD section ---------------- */
static VkDevice g_dev; static VkPhysicalDevice g_pd; static VkQueue g_q; static VkCommandPool g_pool;
static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
static bool setup_device(void) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    VkInstance inst; if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) return false;
    uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, NULL); if (!n) return false;
    VkPhysicalDevice *pds = calloc(n, sizeof *pds); vkEnumeratePhysicalDevices(inst, &n, pds); g_pd = pds[0]; free(pds);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, NULL);
    VkQueueFamilyProperties *qp = calloc(nq, sizeof *qp); vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, qp);
    uint32_t qf = UINT32_MAX; for (uint32_t i = 0; i < nq; i++) if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { qf = i; break; }
    free(qp); if (qf == UINT32_MAX) return false;
    float prio = 1.0f; VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkPhysicalDeviceFeatures f; vkGetPhysicalDeviceFeatures(g_pd, &f);
    VkPhysicalDeviceFeatures want = { 0 }; want.textureCompressionBC = f.textureCompressionBC; want.textureCompressionETC2 = f.textureCompressionETC2; want.textureCompressionASTC_LDR = f.textureCompressionASTC_LDR;   /* formats of a compressed class need their feature enabled to create an image */
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci, .pEnabledFeatures = &want };
    if (vkCreateDevice(g_pd, &dci, NULL, &g_dev) != VK_SUCCESS) return false;
    vkGetDeviceQueue(g_dev, qf, 0, &g_q);
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qf, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    return vkCreateCommandPool(g_dev, &cpi, NULL, &g_pool) == VK_SUCCESS;
}
static bool make_buf(VkDeviceSize sz, VkBuffer *b, VkDeviceMemory *m, void **map) {
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(g_dev, &bi, NULL, b) != VK_SUCCESS) return false;
    VkMemoryRequirements rq; vkGetBufferMemoryRequirements(g_dev, *b, &rq);
    VkMemoryAllocateInfo ma = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size, .memoryTypeIndex = memtype(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    return vkAllocateMemory(g_dev, &ma, NULL, m) == VK_SUCCESS && vkBindBufferMemory(g_dev, *b, *m, 0) == VK_SUCCESS && vkMapMemory(g_dev, *m, 0, VK_WHOLE_SIZE, 0, map) == VK_SUCCESS;
}
static void barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags asp, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = { asp, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static void test_icd(void) {
    if (!setup_device()) { printf("SKIP: no Vulkan ICD / device, device section not run\n"); return; }
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(g_pd, &pp);
    lagfx_pixcap_t caps; lagfx_pixcap_probe(&caps, g_pd);
    char line[400]; unsigned miss = lagfx_pixcap_describe(&caps, pp.deviceName, line, sizeof line);
    printf("device: %s\n", line);
    unsigned created = 0, roundtrips = 0, rows_ok = 0, rows_total = 0;
    const VkFormatFeatureFlags NEED = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    for (size_t i = 0; i < lagfx_pixfmt_count(); i++) {
        const lagfx_pixfmt_info_t *row = lagfx_pixfmt_at(i);
        if (row->vk == VK_FORMAT_UNDEFINED) continue;
        rows_total++;
        lagfx_pixfmt_res_t r;
        const VkFormatFeatureFlags need = (row->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : NEED;
        bool ok = lagfx_pixfmt_resolve(&caps, row->mtl, need, &r);
        /* the probe agrees with the driver's own answer for the native format */
        VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(g_pd, row->vk, &fp);
        CHECK(((fp.optimalTilingFeatures & need) == need) == (ok && r.status == LAGFX_PIXRES_OK), "probe vs driver for %s on %s", row->name, pp.deviceName);
        if (!ok) { CHECK(r.vk == VK_FORMAT_UNDEFINED, "%s: refused rows carry no format", row->name); continue; }
        rows_ok++;
        const uint32_t W = 8 * row->block_w, H = 8 * row->block_h;
        const VkImageAspectFlags depthstencil = r.image_aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
        VkImageCreateInfo ic = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = r.vk, .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = depthstencil ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT : VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
        VkImage img; VkResult vr = vkCreateImage(g_dev, &ic, NULL, &img);
        CHECK(vr == VK_SUCCESS, "vkCreateImage(%s -> VkFormat %d) = %d", row->name, (int)r.vk, (int)vr);
        if (vr != VK_SUCCESS) continue;
        created++;
        if (!depthstencil) {
            /* byte round trip sized ONLY by the helpers: buffer -> image -> buffer */
            const VkDeviceSize sz = lagfx_pixfmt_image_bytes(row->mtl, W, H, 1);
            CHECK(sz > 0 && sz == (VkDeviceSize)(W / row->block_w) * (H / row->block_h) * row->block_bytes, "%s image bytes %llu", row->name, (unsigned long long)sz);
            VkMemoryRequirements rq; vkGetImageMemoryRequirements(g_dev, img, &rq);
            VkMemoryAllocateInfo ma = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size, .memoryTypeIndex = memtype(rq.memoryTypeBits, 0) };
            VkDeviceMemory im; VkBuffer sb, rb; VkDeviceMemory sm, rm; void *sp = NULL, *rp = NULL;
            if (vkAllocateMemory(g_dev, &ma, NULL, &im) == VK_SUCCESS && vkBindImageMemory(g_dev, img, im, 0) == VK_SUCCESS && make_buf(sz, &sb, &sm, &sp) && make_buf(sz, &rb, &rm, &rp)) {
                for (VkDeviceSize k = 0; k < sz; k++) ((uint8_t *)sp)[k] = (uint8_t)((k * 131u + row->mtl * 7u + 3u) & 0xffu);
                memset(rp, 0xEE, sz);
                VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
                VkCommandBuffer cb; vkAllocateCommandBuffers(g_dev, &cai, &cb);
                VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
                vkBeginCommandBuffer(cb, &bi);
                VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
                barrier(cb, img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                vkCmdCopyBufferToImage(cb, sb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
                barrier(cb, img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
                vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &cp);
                vkEndCommandBuffer(cb);
                VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
                vr = vkQueueSubmit(g_q, 1, &si, VK_NULL_HANDLE); if (vr == VK_SUCCESS) vkQueueWaitIdle(g_q);
                bool same = vr == VK_SUCCESS && memcmp(sp, rp, sz) == 0;
                /* formats whose texel bits are not preserved exactly by a driver are legitimate only for: shared exponent / float NaN patterns (random bytes), where compare as before still holds on CPU ICDs */
                CHECK(same, "%s: %llu bytes buffer->image->buffer round trip (VkResult %d)", row->name, (unsigned long long)sz, (int)vr);
                if (same) roundtrips++;
                vkFreeCommandBuffers(g_dev, g_pool, 1, &cb);
                vkDestroyBuffer(g_dev, sb, NULL); vkFreeMemory(g_dev, sm, NULL); vkDestroyBuffer(g_dev, rb, NULL); vkFreeMemory(g_dev, rm, NULL);
            } else CHECK(0, "%s: could not allocate / bind for the round trip", row->name);
            vkFreeMemory(g_dev, im, NULL);
        }
        vkDestroyImage(g_dev, img, NULL);
    }
    printf("device: %u of %u implemented rows usable here (%u missing in describe), %u images created, %u byte round trips bit-exact\n", rows_ok, rows_total, miss, created, roundtrips);
    CHECK(created == rows_ok, "every resolved row creates an image");
    CHECK(rows_ok >= 40, "the device offers at least the basic colour set (%u)", rows_ok);
}

int main(void) {
    test_table();
    test_probe_resolve();
    test_icd();
    printf("%s pixel-format-table-unit: %d checks passed, %d failed\n", g_fail ? "FAIL" : "PASS", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
