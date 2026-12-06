/* libapplegfx-vulkan — Metal MTLPixelFormat -> Vulkan table, per-device probe (see pixfmt.h). SPDX-License-Identifier: MIT */
#include "pixfmt.h"
#include "common/log.h"

#include <stdio.h>
#include <string.h>

#define U VK_FORMAT_UNDEFINED
#define CA VK_IMAGE_ASPECT_COLOR_BIT
#define DA VK_IMAGE_ASPECT_DEPTH_BIT
#define SA VK_IMAGE_ASPECT_STENCIL_BIT
#define F(x) VK_FORMAT_##x
#define P LAGFX_PIXF_PROBE
/* uncompressed colour: mtl, name, vk, bytes, flags */
#define C(m, n, vk, by, fl) { m, n, F(vk), { U, U }, CA, LAGFX_PIXCLS_COLOR, (fl), 1, 1, by, NULL }
#define K16(m, n, vk) { m, n, F(vk), { U, U }, CA, LAGFX_PIXCLS_PACKED16, P, 1, 1, 2, NULL }
#define BCR(m, n, vk, bytes, fl) { m, n, F(vk), { U, U }, CA, LAGFX_PIXCLS_BC, P | (fl), 4, 4, bytes, NULL }
#define ER(m, n, vk, bytes, fl) { m, n, F(vk), { U, U }, CA, LAGFX_PIXCLS_ETC2, P | (fl), 4, 4, bytes, NULL }
#define AR(m, n, vk, w, h, fl) { m, n, F(vk), { U, U }, CA, LAGFX_PIXCLS_ASTC, P | (fl), w, h, 16, NULL }
#define UNS(m, n, bw, bh, by, why_) { m, n, U, { U, U }, CA, LAGFX_PIXCLS_UNSUPPORTED, 0, bw, bh, by, why_ }

/* Sorted by value (checked by the unit test). The pairs of Vulkan format and Metal format are those of MoltenVK's MVKPixelFormats.mm (Apache-2.0 reference table). The ASTC
 * rows are listed per block size in the Metal order sRGB, LDR, HDR; their numeric values are the ones of MTLPixelFormat.h (186.. sRGB, 204.. LDR, 222.. HDR; no 7th / 9th-slot sizes). */
static const lagfx_pixfmt_info_t k_tab[] = {
    C(1, "A8Unorm", R8_UNORM, 1, LAGFX_PIXF_SWIZZLE),
    C(10, "R8Unorm", R8_UNORM, 1, 0), C(11, "R8Unorm_sRGB", R8_SRGB, 1, LAGFX_PIXF_SRGB), C(12, "R8Snorm", R8_SNORM, 1, 0), C(13, "R8Uint", R8_UINT, 1, 0), C(14, "R8Sint", R8_SINT, 1, 0),
    C(20, "R16Unorm", R16_UNORM, 2, P), C(22, "R16Snorm", R16_SNORM, 2, P), C(23, "R16Uint", R16_UINT, 2, 0), C(24, "R16Sint", R16_SINT, 2, 0), C(25, "R16Float", R16_SFLOAT, 2, 0),
    C(30, "RG8Unorm", R8G8_UNORM, 2, 0), C(31, "RG8Unorm_sRGB", R8G8_SRGB, 2, LAGFX_PIXF_SRGB), C(32, "RG8Snorm", R8G8_SNORM, 2, 0), C(33, "RG8Uint", R8G8_UINT, 2, 0), C(34, "RG8Sint", R8G8_SINT, 2, 0),
    K16(40, "B5G6R5Unorm", R5G6B5_UNORM_PACK16), K16(41, "A1BGR5Unorm", R5G5B5A1_UNORM_PACK16), K16(42, "ABGR4Unorm", R4G4B4A4_UNORM_PACK16), K16(43, "BGR5A1Unorm", A1R5G5B5_UNORM_PACK16),
    C(53, "R32Uint", R32_UINT, 4, 0), C(54, "R32Sint", R32_SINT, 4, 0), C(55, "R32Float", R32_SFLOAT, 4, 0),
    C(60, "RG16Unorm", R16G16_UNORM, 4, P), C(62, "RG16Snorm", R16G16_SNORM, 4, P), C(63, "RG16Uint", R16G16_UINT, 4, 0), C(64, "RG16Sint", R16G16_SINT, 4, 0), C(65, "RG16Float", R16G16_SFLOAT, 4, 0),
    C(70, "RGBA8Unorm", R8G8B8A8_UNORM, 4, 0), C(71, "RGBA8Unorm_sRGB", R8G8B8A8_SRGB, 4, LAGFX_PIXF_SRGB), C(72, "RGBA8Snorm", R8G8B8A8_SNORM, 4, 0), C(73, "RGBA8Uint", R8G8B8A8_UINT, 4, 0), C(74, "RGBA8Sint", R8G8B8A8_SINT, 4, 0),
    C(80, "BGRA8Unorm", B8G8R8A8_UNORM, 4, 0), C(81, "BGRA8Unorm_sRGB", B8G8R8A8_SRGB, 4, LAGFX_PIXF_SRGB),
    C(90, "RGB10A2Unorm", A2B10G10R10_UNORM_PACK32, 4, 0), C(91, "RGB10A2Uint", A2B10G10R10_UINT_PACK32, 4, 0), C(92, "RG11B10Float", B10G11R11_UFLOAT_PACK32, 4, 0),
    C(93, "RGB9E5Float", E5B9G9R9_UFLOAT_PACK32, 4, 0), C(94, "BGR10A2Unorm", A2R10G10B10_UNORM_PACK32, 4, P),
    C(103, "RG32Uint", R32G32_UINT, 8, 0), C(104, "RG32Sint", R32G32_SINT, 8, 0), C(105, "RG32Float", R32G32_SFLOAT, 8, 0),
    C(110, "RGBA16Unorm", R16G16B16A16_UNORM, 8, P), C(112, "RGBA16Snorm", R16G16B16A16_SNORM, 8, P), C(113, "RGBA16Uint", R16G16B16A16_UINT, 8, 0), C(114, "RGBA16Sint", R16G16B16A16_SINT, 8, 0), C(115, "RGBA16Float", R16G16B16A16_SFLOAT, 8, 0),
    C(123, "RGBA32Uint", R32G32B32A32_UINT, 16, 0), C(124, "RGBA32Sint", R32G32B32A32_SINT, 16, 0), C(125, "RGBA32Float", R32G32B32A32_SFLOAT, 16, 0),
    BCR(130, "BC1_RGBA", BC1_RGBA_UNORM_BLOCK, 8, 0), BCR(131, "BC1_RGBA_sRGB", BC1_RGBA_SRGB_BLOCK, 8, LAGFX_PIXF_SRGB),
    BCR(132, "BC2_RGBA", BC2_UNORM_BLOCK, 16, 0), BCR(133, "BC2_RGBA_sRGB", BC2_SRGB_BLOCK, 16, LAGFX_PIXF_SRGB),
    BCR(134, "BC3_RGBA", BC3_UNORM_BLOCK, 16, 0), BCR(135, "BC3_RGBA_sRGB", BC3_SRGB_BLOCK, 16, LAGFX_PIXF_SRGB),
    BCR(140, "BC4_RUnorm", BC4_UNORM_BLOCK, 8, 0), BCR(141, "BC4_RSnorm", BC4_SNORM_BLOCK, 8, 0), BCR(142, "BC5_RGUnorm", BC5_UNORM_BLOCK, 16, 0), BCR(143, "BC5_RGSnorm", BC5_SNORM_BLOCK, 16, 0),
    BCR(150, "BC6H_RGBFloat", BC6H_SFLOAT_BLOCK, 16, LAGFX_PIXF_HDR), BCR(151, "BC6H_RGBUfloat", BC6H_UFLOAT_BLOCK, 16, LAGFX_PIXF_HDR),
    BCR(152, "BC7_RGBAUnorm", BC7_UNORM_BLOCK, 16, 0), BCR(153, "BC7_RGBAUnorm_sRGB", BC7_SRGB_BLOCK, 16, LAGFX_PIXF_SRGB),
    UNS(160, "PVRTC_RGB_2BPP", 8, 4, 8, "PVRTC: iOS-only Metal format, no Vulkan core / Khronos format (VK_IMG_format_pvrtc is PowerVR-only)"),
    UNS(161, "PVRTC_RGB_2BPP_sRGB", 8, 4, 8, "PVRTC: iOS-only, no Vulkan equivalent"), UNS(162, "PVRTC_RGB_4BPP", 4, 4, 8, "PVRTC: iOS-only, no Vulkan equivalent"),
    UNS(163, "PVRTC_RGB_4BPP_sRGB", 4, 4, 8, "PVRTC: iOS-only, no Vulkan equivalent"), UNS(164, "PVRTC_RGBA_2BPP", 8, 4, 8, "PVRTC: iOS-only, no Vulkan equivalent"),
    UNS(165, "PVRTC_RGBA_2BPP_sRGB", 8, 4, 8, "PVRTC: iOS-only, no Vulkan equivalent"), UNS(166, "PVRTC_RGBA_4BPP", 4, 4, 8, "PVRTC: iOS-only, no Vulkan equivalent"),
    UNS(167, "PVRTC_RGBA_4BPP_sRGB", 4, 4, 8, "PVRTC: iOS-only, no Vulkan equivalent"),
    ER(170, "EAC_R11Unorm", EAC_R11_UNORM_BLOCK, 8, 0), ER(172, "EAC_R11Snorm", EAC_R11_SNORM_BLOCK, 8, 0),
    ER(174, "EAC_RG11Unorm", EAC_R11G11_UNORM_BLOCK, 16, 0), ER(176, "EAC_RG11Snorm", EAC_R11G11_SNORM_BLOCK, 16, 0),
    ER(178, "EAC_RGBA8", ETC2_R8G8B8A8_UNORM_BLOCK, 16, 0), ER(179, "EAC_RGBA8_sRGB", ETC2_R8G8B8A8_SRGB_BLOCK, 16, LAGFX_PIXF_SRGB),
    ER(180, "ETC2_RGB8", ETC2_R8G8B8_UNORM_BLOCK, 8, 0), ER(181, "ETC2_RGB8_sRGB", ETC2_R8G8B8_SRGB_BLOCK, 8, LAGFX_PIXF_SRGB),
    ER(182, "ETC2_RGB8A1", ETC2_R8G8B8A1_UNORM_BLOCK, 8, 0), ER(183, "ETC2_RGB8A1_sRGB", ETC2_R8G8B8A1_SRGB_BLOCK, 8, LAGFX_PIXF_SRGB),
    AR(186, "ASTC_4x4_sRGB", ASTC_4x4_SRGB_BLOCK, 4, 4, LAGFX_PIXF_SRGB), AR(187, "ASTC_5x4_sRGB", ASTC_5x4_SRGB_BLOCK, 5, 4, LAGFX_PIXF_SRGB),
    AR(188, "ASTC_5x5_sRGB", ASTC_5x5_SRGB_BLOCK, 5, 5, LAGFX_PIXF_SRGB), AR(189, "ASTC_6x5_sRGB", ASTC_6x5_SRGB_BLOCK, 6, 5, LAGFX_PIXF_SRGB),
    AR(190, "ASTC_6x6_sRGB", ASTC_6x6_SRGB_BLOCK, 6, 6, LAGFX_PIXF_SRGB), AR(192, "ASTC_8x5_sRGB", ASTC_8x5_SRGB_BLOCK, 8, 5, LAGFX_PIXF_SRGB),
    AR(193, "ASTC_8x6_sRGB", ASTC_8x6_SRGB_BLOCK, 8, 6, LAGFX_PIXF_SRGB), AR(194, "ASTC_8x8_sRGB", ASTC_8x8_SRGB_BLOCK, 8, 8, LAGFX_PIXF_SRGB),
    AR(195, "ASTC_10x5_sRGB", ASTC_10x5_SRGB_BLOCK, 10, 5, LAGFX_PIXF_SRGB), AR(196, "ASTC_10x6_sRGB", ASTC_10x6_SRGB_BLOCK, 10, 6, LAGFX_PIXF_SRGB),
    AR(197, "ASTC_10x8_sRGB", ASTC_10x8_SRGB_BLOCK, 10, 8, LAGFX_PIXF_SRGB), AR(198, "ASTC_10x10_sRGB", ASTC_10x10_SRGB_BLOCK, 10, 10, LAGFX_PIXF_SRGB),
    AR(199, "ASTC_12x10_sRGB", ASTC_12x10_SRGB_BLOCK, 12, 10, LAGFX_PIXF_SRGB), AR(200, "ASTC_12x12_sRGB", ASTC_12x12_SRGB_BLOCK, 12, 12, LAGFX_PIXF_SRGB),
    AR(204, "ASTC_4x4_LDR", ASTC_4x4_UNORM_BLOCK, 4, 4, 0), AR(205, "ASTC_5x4_LDR", ASTC_5x4_UNORM_BLOCK, 5, 4, 0), AR(206, "ASTC_5x5_LDR", ASTC_5x5_UNORM_BLOCK, 5, 5, 0),
    AR(207, "ASTC_6x5_LDR", ASTC_6x5_UNORM_BLOCK, 6, 5, 0), AR(208, "ASTC_6x6_LDR", ASTC_6x6_UNORM_BLOCK, 6, 6, 0), AR(210, "ASTC_8x5_LDR", ASTC_8x5_UNORM_BLOCK, 8, 5, 0),
    AR(211, "ASTC_8x6_LDR", ASTC_8x6_UNORM_BLOCK, 8, 6, 0), AR(212, "ASTC_8x8_LDR", ASTC_8x8_UNORM_BLOCK, 8, 8, 0), AR(213, "ASTC_10x5_LDR", ASTC_10x5_UNORM_BLOCK, 10, 5, 0),
    AR(214, "ASTC_10x6_LDR", ASTC_10x6_UNORM_BLOCK, 10, 6, 0), AR(215, "ASTC_10x8_LDR", ASTC_10x8_UNORM_BLOCK, 10, 8, 0), AR(216, "ASTC_10x10_LDR", ASTC_10x10_UNORM_BLOCK, 10, 10, 0),
    AR(217, "ASTC_12x10_LDR", ASTC_12x10_UNORM_BLOCK, 12, 10, 0), AR(218, "ASTC_12x12_LDR", ASTC_12x12_UNORM_BLOCK, 12, 12, 0),
    AR(222, "ASTC_4x4_HDR", ASTC_4x4_SFLOAT_BLOCK, 4, 4, LAGFX_PIXF_HDR), AR(223, "ASTC_5x4_HDR", ASTC_5x4_SFLOAT_BLOCK, 5, 4, LAGFX_PIXF_HDR),
    AR(224, "ASTC_5x5_HDR", ASTC_5x5_SFLOAT_BLOCK, 5, 5, LAGFX_PIXF_HDR), AR(225, "ASTC_6x5_HDR", ASTC_6x5_SFLOAT_BLOCK, 6, 5, LAGFX_PIXF_HDR),
    AR(226, "ASTC_6x6_HDR", ASTC_6x6_SFLOAT_BLOCK, 6, 6, LAGFX_PIXF_HDR), AR(228, "ASTC_8x5_HDR", ASTC_8x5_SFLOAT_BLOCK, 8, 5, LAGFX_PIXF_HDR),
    AR(229, "ASTC_8x6_HDR", ASTC_8x6_SFLOAT_BLOCK, 8, 6, LAGFX_PIXF_HDR), AR(230, "ASTC_8x8_HDR", ASTC_8x8_SFLOAT_BLOCK, 8, 8, LAGFX_PIXF_HDR),
    AR(231, "ASTC_10x5_HDR", ASTC_10x5_SFLOAT_BLOCK, 10, 5, LAGFX_PIXF_HDR), AR(232, "ASTC_10x6_HDR", ASTC_10x6_SFLOAT_BLOCK, 10, 6, LAGFX_PIXF_HDR),
    AR(233, "ASTC_10x8_HDR", ASTC_10x8_SFLOAT_BLOCK, 10, 8, LAGFX_PIXF_HDR), AR(234, "ASTC_10x10_HDR", ASTC_10x10_SFLOAT_BLOCK, 10, 10, LAGFX_PIXF_HDR),
    AR(235, "ASTC_12x10_HDR", ASTC_12x10_SFLOAT_BLOCK, 12, 10, LAGFX_PIXF_HDR), AR(236, "ASTC_12x12_HDR", ASTC_12x12_SFLOAT_BLOCK, 12, 12, LAGFX_PIXF_HDR),
    { 240, "GBGR422", F(G8B8G8R8_422_UNORM), { U, U }, CA, LAGFX_PIXCLS_YUV, P, 2, 1, 4, NULL },
    { 241, "BGRG422", F(B8G8R8G8_422_UNORM), { U, U }, CA, LAGFX_PIXCLS_YUV, P, 2, 1, 4, NULL },
    { 250, "Depth16Unorm", F(D16_UNORM), { U, U }, DA, LAGFX_PIXCLS_DEPTH, 0, 1, 1, 2, NULL },
    { 252, "Depth32Float", F(D32_SFLOAT), { U, U }, DA, LAGFX_PIXCLS_DEPTH, 0, 1, 1, 4, NULL },
    { 253, "Stencil8", F(S8_UINT), { F(D32_SFLOAT_S8_UINT), F(D24_UNORM_S8_UINT) }, SA, LAGFX_PIXCLS_STENCIL, P, 1, 1, 1, NULL },
    { 255, "Depth24Unorm_Stencil8", F(D24_UNORM_S8_UINT), { F(D32_SFLOAT_S8_UINT), U }, DA | SA, LAGFX_PIXCLS_DEPTHSTENCIL, P | LAGFX_PIXF_MACOS_ONLY, 1, 1, 4, NULL },
    { 260, "Depth32Float_Stencil8", F(D32_SFLOAT_S8_UINT), { U, U }, DA | SA, LAGFX_PIXCLS_DEPTHSTENCIL, P, 1, 1, 8, NULL },
    { 261, "X32_Stencil8", F(D32_SFLOAT_S8_UINT), { F(D24_UNORM_S8_UINT), U }, SA, LAGFX_PIXCLS_STENCIL_VIEW, P, 1, 1, 1, NULL },
    { 262, "X24_Stencil8", F(D24_UNORM_S8_UINT), { F(D32_SFLOAT_S8_UINT), U }, SA, LAGFX_PIXCLS_STENCIL_VIEW, P | LAGFX_PIXF_MACOS_ONLY, 1, 1, 1, NULL },
    UNS(552, "BGRA10_XR", 1, 1, 8, "XR extended-range: iOS-only Metal format, no Vulkan equivalent"), UNS(553, "BGRA10_XR_sRGB", 1, 1, 8, "XR extended-range: iOS-only, no Vulkan equivalent"),
    UNS(554, "BGR10_XR", 1, 1, 8, "XR extended-range: iOS-only, no Vulkan equivalent"), UNS(555, "BGR10_XR_sRGB", 1, 1, 8, "XR extended-range: iOS-only, no Vulkan equivalent"),
};
#define NROWS (sizeof k_tab / sizeof k_tab[0])
_Static_assert(NROWS <= LAGFX_PIXCAP_MAX, "LAGFX_PIXCAP_MAX too small for the pixel format table");

size_t lagfx_pixfmt_count(void) { return NROWS; }
const lagfx_pixfmt_info_t *lagfx_pixfmt_at(size_t i) { return i < NROWS ? &k_tab[i] : NULL; }
int lagfx_pixfmt_index(uint32_t mtl) {
    size_t lo = 0, hi = NROWS;   /* the table is sorted by value */
    while (lo < hi) { size_t m = (lo + hi) / 2; if (k_tab[m].mtl < mtl) lo = m + 1; else hi = m; }
    return lo < NROWS && k_tab[lo].mtl == mtl ? (int)lo : -1;
}
const lagfx_pixfmt_info_t *lagfx_pixfmt_find(uint32_t mtl) { int i = lagfx_pixfmt_index(mtl); return i < 0 ? NULL : &k_tab[i]; }

uint64_t lagfx_pixfmt_row_bytes(uint32_t mtl, uint32_t width) {
    const lagfx_pixfmt_info_t *r = lagfx_pixfmt_find(mtl);
    if (!r || r->vk == VK_FORMAT_UNDEFINED) return 0;
    return ((uint64_t)width + r->block_w - 1u) / r->block_w * r->block_bytes;
}
uint64_t lagfx_pixfmt_image_bytes(uint32_t mtl, uint32_t width, uint32_t height, uint32_t depth) {
    const lagfx_pixfmt_info_t *r = lagfx_pixfmt_find(mtl);
    if (!r || r->vk == VK_FORMAT_UNDEFINED) return 0;
    return lagfx_pixfmt_row_bytes(mtl, width) * (((uint64_t)height + r->block_h - 1u) / r->block_h) * (depth ? depth : 1u);
}
uint32_t lagfx_pixfmt_bytes_per_texel(uint32_t mtl) {
    const lagfx_pixfmt_info_t *r = lagfx_pixfmt_find(mtl);
    if (!r || r->vk == VK_FORMAT_UNDEFINED || r->block_w != 1u || r->block_h != 1u) return 0;
    return r->block_bytes;
}
VkImageAspectFlags lagfx_pixfmt_aspect(uint32_t mtl) { const lagfx_pixfmt_info_t *r = lagfx_pixfmt_find(mtl); return r ? r->aspect : 0; }

void lagfx_pixcap_probe_with(lagfx_pixcap_t *caps, lagfx_pixcap_query_fn query, void *ctx) {
    memset(caps, 0, sizeof *caps);
    caps->n = (uint32_t)NROWS;
    for (size_t i = 0; i < NROWS; i++) {
        if (k_tab[i].vk != VK_FORMAT_UNDEFINED) query(ctx, k_tab[i].vk, &caps->feat[i]);
        for (int j = 0; j < 2; j++) if (k_tab[i].fallback[j] != VK_FORMAT_UNDEFINED) query(ctx, k_tab[i].fallback[j], &caps->feat_fb[i][j]);
    }
    caps->valid = true;
}
static void phys_query(void *ctx, VkFormat f, VkFormatFeatureFlags *out) {
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties((VkPhysicalDevice)ctx, f, &fp);
    *out = fp.optimalTilingFeatures;
}
void lagfx_pixcap_probe(lagfx_pixcap_t *caps, VkPhysicalDevice phys) { lagfx_pixcap_probe_with(caps, phys_query, phys); }

const char *lagfx_pixres_name(int s) {
    switch (s) {
    case LAGFX_PIXRES_OK: return "ok"; case LAGFX_PIXRES_FALLBACK: return "fallback"; case LAGFX_PIXRES_UNKNOWN: return "unknown-format";
    case LAGFX_PIXRES_UNSUPPORTED: return "unsupported"; case LAGFX_PIXRES_DEVICE_LACKS: return "device-lacks"; default: return "?";
    }
}

static VkImageAspectFlags vk_aspect(VkFormat f) {
    switch (f) {
    case VK_FORMAT_D16_UNORM: case VK_FORMAT_D32_SFLOAT: case VK_FORMAT_X8_D24_UNORM_PACK32: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_D16_UNORM_S8_UINT: case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

bool lagfx_pixfmt_resolve(const lagfx_pixcap_t *caps, uint32_t mtl, VkFormatFeatureFlags need, lagfx_pixfmt_res_t *out) {
    memset(out, 0, sizeof *out);
    out->vk = VK_FORMAT_UNDEFINED;
    int i = lagfx_pixfmt_index(mtl);
    if (i < 0) { out->status = LAGFX_PIXRES_UNKNOWN; return false; }
    const lagfx_pixfmt_info_t *r = &k_tab[i];
    out->info = r, out->block_w = r->block_w, out->block_h = r->block_h, out->block_bytes = r->block_bytes, out->view_aspect = r->aspect;
    if (r->vk == VK_FORMAT_UNDEFINED) { out->status = LAGFX_PIXRES_UNSUPPORTED; return false; }
    const bool probed = caps && caps->valid && caps->n == NROWS;
    if (!probed || (caps->feat[i] && (caps->feat[i] & need) == need)) { out->status = LAGFX_PIXRES_OK, out->vk = r->vk, out->image_aspect = vk_aspect(r->vk); return true; }
    for (int j = 0; j < 2; j++)
        if (r->fallback[j] != VK_FORMAT_UNDEFINED && caps->feat_fb[i][j] && (caps->feat_fb[i][j] & need) == need) {
            out->status = LAGFX_PIXRES_FALLBACK, out->vk = r->fallback[j], out->image_aspect = vk_aspect(r->fallback[j]);
            return true;
        }
    out->status = LAGFX_PIXRES_DEVICE_LACKS;
    return false;
}

unsigned lagfx_pixcap_describe(const lagfx_pixcap_t *caps, const char *dev_name, char *out, size_t n) {
    if (!out || !n) return 0;
    if (!caps || !caps->valid) { snprintf(out, n, "pixfmt[%s]: not probed", dev_name ? dev_name : "?"); return 0; }
    unsigned nat = 0, fb = 0, none = 0, unsup = 0, shown = 0; size_t o = 0; char list[256] = "";
    for (size_t i = 0; i < NROWS; i++) {
        if (k_tab[i].vk == VK_FORMAT_UNDEFINED) { unsup++; continue; }
        lagfx_pixfmt_res_t r; lagfx_pixfmt_resolve(caps, k_tab[i].mtl, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, &r);
        if (r.status == LAGFX_PIXRES_OK) nat++; else if (r.status == LAGFX_PIXRES_FALLBACK) fb++;
        else { none++; if (shown < 8 && o < sizeof list - 24) { int w = snprintf(list + o, sizeof list - o, "%s%s", shown ? " " : "", k_tab[i].name); if (w > 0) o += (size_t)w; shown++; } }
    }
    snprintf(out, n, "pixfmt[%s]: %u of %zu Metal pixel formats sampled natively, %u via fallback, %u missing on device%s%s%s, %u have no Vulkan equivalent", dev_name ? dev_name : "?", nat, NROWS, fb, none,
             none ? " [" : "", list, none ? (none > shown ? " ...]" : "]") : "", unsup);
    return none;
}

VkFormat lagfx_pixfmt_native_vk(uint32_t mtl) {
    const lagfx_pixfmt_info_t *r = lagfx_pixfmt_find(mtl);
    if (r && r->vk != VK_FORMAT_UNDEFINED) return r->vk;
    static unsigned reported;
    if (reported++ < 32u) {
        if (r) LAGFX_WARN("pixfmt: Metal pixel format %u (%s) is unsupported: %s", (unsigned)mtl, r->name, r->why ? r->why : "no Vulkan equivalent");
        else LAGFX_WARN("pixfmt: %u is not a known MTLPixelFormat value (no silent BGRA8 substitution)", (unsigned)mtl);
    }
    return VK_FORMAT_UNDEFINED;
}
