/* libapplegfx-vulkan — vertex-attribute format support of a device (see vtx_caps.h) */
#include "vtx_caps.h"
#include <stdio.h>

#define N(x) { VK_FORMAT_##x, #x }
/* every VkFormat the Metal vertex-format table (lagfx_mtl_vfmt_info) and the class adaptation (lagfx_vtxcap_scaled) can produce; bit i of the per-device mask = k_fmt[i] has VERTEX_BUFFER_BIT.
 * The 3-component SCALED formats are not listed: a float input reading UChar3 / UShort3 etc. always takes the shader-side conversion. */
static const struct { VkFormat f; const char *name; } k_fmt[LAGFX_VTXCAP_NFMT] = {
    N(R32_SFLOAT), N(R32G32_SFLOAT), N(R32G32B32_SFLOAT), N(R32G32B32A32_SFLOAT),
    N(R16_SFLOAT), N(R16G16_SFLOAT), N(R16G16B16_SFLOAT), N(R16G16B16A16_SFLOAT),
    N(R32_UINT), N(R32G32_UINT), N(R32G32B32_UINT), N(R32G32B32A32_UINT),
    N(R32_SINT), N(R32G32_SINT), N(R32G32B32_SINT), N(R32G32B32A32_SINT),
    N(R16_UINT), N(R16G16_UINT), N(R16G16B16_UINT), N(R16G16B16A16_UINT),
    N(R16_SINT), N(R16G16_SINT), N(R16G16B16_SINT), N(R16G16B16A16_SINT),
    N(R16_UNORM), N(R16G16_UNORM), N(R16G16B16_UNORM), N(R16G16B16A16_UNORM),
    N(R16_SNORM), N(R16G16_SNORM), N(R16G16B16_SNORM), N(R16G16B16A16_SNORM),
    N(R8_UINT), N(R8G8_UINT), N(R8G8B8_UINT), N(R8G8B8A8_UINT),
    N(R8_SINT), N(R8G8_SINT), N(R8G8B8_SINT), N(R8G8B8A8_SINT),
    N(R8_UNORM), N(R8G8_UNORM), N(R8G8B8_UNORM), N(R8G8B8A8_UNORM),
    N(R8_SNORM), N(R8G8_SNORM), N(R8G8B8_SNORM), N(R8G8B8A8_SNORM),
    N(B8G8R8A8_UNORM), N(A2B10G10R10_UNORM_PACK32), N(A2B10G10R10_SNORM_PACK32),
    N(R8_USCALED), N(R8G8_USCALED), N(R8G8B8A8_USCALED), N(R8_SSCALED), N(R8G8_SSCALED), N(R8G8B8A8_SSCALED),
    N(R16_USCALED), N(R16G16_USCALED), N(R16G16B16A16_USCALED), N(R16_SSCALED), N(R16G16_SSCALED), N(R16G16B16A16_SSCALED),
};
#undef N
_Atomic uint64_t lagfx_vtxcap_uscaled_rewrites, lagfx_vtxcap_uscaled_bailouts, lagfx_vtxcap_uscaled_inputs;

VkFormat lagfx_vtxcap_format(unsigned i) { return i < LAGFX_VTXCAP_NFMT ? k_fmt[i].f : VK_FORMAT_UNDEFINED; }
int lagfx_vtxcap_index(VkFormat f) { for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT; i++) if (k_fmt[i].f == f) return (int)i; return -1; }
uint64_t lagfx_vtxcap_probe(VkPhysicalDevice phys) {
    uint64_t m = 0u;
    for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT; i++) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(phys, k_fmt[i].f, &fp);
        if (fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) m |= (uint64_t)1u << i;
    }
    return m;
}
bool lagfx_vtxcap_ok(uint64_t mask, bool valid, VkFormat f) {
    int i = lagfx_vtxcap_index(f);
    if (i < 0) return false;
    return !valid || ((mask >> i) & 1u);
}
unsigned lagfx_vtxcap_describe(uint64_t mask, bool valid, const char *dev_name, char *out, size_t n) {
    if (!out || !n) return 0;
    if (!dev_name) dev_name = "?";
    if (!valid) { snprintf(out, n, "vtxfmt[%s]: not probed (every listed format accepted)", dev_name); return 0; }
    unsigned bad = 0; size_t o = (size_t)snprintf(out, n, "vtxfmt[%s]: unsupported=[", dev_name);
    for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT && o < n; i++) if (!((mask >> i) & 1u)) { o += (size_t)snprintf(out + o, n - o, "%s%s", bad ? " " : "", k_fmt[i].name); bad++; }
    if (o < n) snprintf(out + o, n - o, "] of %u probed", (unsigned)LAGFX_VTXCAP_NFMT);
    return bad;
}

VkFormat lagfx_vtxcap_scaled(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8_UINT: return VK_FORMAT_R8_USCALED;           case VK_FORMAT_R8_SINT: return VK_FORMAT_R8_SSCALED;
    case VK_FORMAT_R8G8_UINT: return VK_FORMAT_R8G8_USCALED;       case VK_FORMAT_R8G8_SINT: return VK_FORMAT_R8G8_SSCALED;
    case VK_FORMAT_R8G8B8A8_UINT: return VK_FORMAT_R8G8B8A8_USCALED; case VK_FORMAT_R8G8B8A8_SINT: return VK_FORMAT_R8G8B8A8_SSCALED;
    case VK_FORMAT_R16_UINT: return VK_FORMAT_R16_USCALED;         case VK_FORMAT_R16_SINT: return VK_FORMAT_R16_SSCALED;
    case VK_FORMAT_R16G16_UINT: return VK_FORMAT_R16G16_USCALED;   case VK_FORMAT_R16G16_SINT: return VK_FORMAT_R16G16_SSCALED;
    case VK_FORMAT_R16G16B16A16_UINT: return VK_FORMAT_R16G16B16A16_USCALED; case VK_FORMAT_R16G16B16A16_SINT: return VK_FORMAT_R16G16B16A16_SSCALED;
    default: return VK_FORMAT_UNDEFINED;   /* 32-bit integers and 3-component formats have no (listed) scaled format */
    }
}
int lagfx_vtxcap_int_kind(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8_UINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8B8_UINT: case VK_FORMAT_R8G8B8A8_UINT:
    case VK_FORMAT_R16_UINT: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16B16_UINT: case VK_FORMAT_R16G16B16A16_UINT:
    case VK_FORMAT_R32_UINT: case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32B32_UINT: case VK_FORMAT_R32G32B32A32_UINT: return 1;
    case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8_SINT: case VK_FORMAT_R8G8B8A8_SINT:
    case VK_FORMAT_R16_SINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16B16_SINT: case VK_FORMAT_R16G16B16A16_SINT:
    case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32_SINT: case VK_FORMAT_R32G32B32A32_SINT: return 2;
    default: return 0;
    }
}
/* Metal MTLVertexFormat (public enum) -> Vulkan. Components / byte size are the Metal ones. */
bool lagfx_mtl_vfmt_info(uint32_t m, lagfx_mtl_vfmt_t *o) {
    static const VkFormat u8[5] = { 0, VK_FORMAT_R8_UINT, VK_FORMAT_R8G8_UINT, VK_FORMAT_R8G8B8_UINT, VK_FORMAT_R8G8B8A8_UINT };
    static const VkFormat s8[5] = { 0, VK_FORMAT_R8_SINT, VK_FORMAT_R8G8_SINT, VK_FORMAT_R8G8B8_SINT, VK_FORMAT_R8G8B8A8_SINT };
    static const VkFormat un8[5] = { 0, VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM };
    static const VkFormat sn8[5] = { 0, VK_FORMAT_R8_SNORM, VK_FORMAT_R8G8_SNORM, VK_FORMAT_R8G8B8_SNORM, VK_FORMAT_R8G8B8A8_SNORM };
    static const VkFormat u16[5] = { 0, VK_FORMAT_R16_UINT, VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16B16_UINT, VK_FORMAT_R16G16B16A16_UINT };
    static const VkFormat s16[5] = { 0, VK_FORMAT_R16_SINT, VK_FORMAT_R16G16_SINT, VK_FORMAT_R16G16B16_SINT, VK_FORMAT_R16G16B16A16_SINT };
    static const VkFormat un16[5] = { 0, VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16A16_UNORM };
    static const VkFormat sn16[5] = { 0, VK_FORMAT_R16_SNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16B16_SNORM, VK_FORMAT_R16G16B16A16_SNORM };
    static const VkFormat h16[5] = { 0, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT };
    static const VkFormat f32[5] = { 0, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT };
    static const VkFormat i32[5] = { 0, VK_FORMAT_R32_SINT, VK_FORMAT_R32G32_SINT, VK_FORMAT_R32G32B32_SINT, VK_FORMAT_R32G32B32A32_SINT };
    static const VkFormat ui32[5] = { 0, VK_FORMAT_R32_UINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32A32_UINT };
    const VkFormat *t = NULL; unsigned n = 0, bits = 0;
    if (m >= 1u && m <= 3u)        t = u8,   n = m + 1u,       bits = 8;    /* UChar2..4 */
    else if (m >= 4u && m <= 6u)   t = s8,   n = m - 2u,      bits = 8;    /* Char2..4 */
    else if (m >= 7u && m <= 9u)   t = un8,  n = m - 5u,      bits = 8;    /* UChar2..4Normalized */
    else if (m >= 10u && m <= 12u) t = sn8,  n = m - 8u,      bits = 8;    /* Char2..4Normalized */
    else if (m >= 13u && m <= 15u) t = u16,  n = m - 11u,     bits = 16;   /* UShort2..4 */
    else if (m >= 16u && m <= 18u) t = s16,  n = m - 14u,     bits = 16;   /* Short2..4 */
    else if (m >= 19u && m <= 21u) t = un16, n = m - 17u,     bits = 16;   /* UShort2..4Normalized */
    else if (m >= 22u && m <= 24u) t = sn16, n = m - 20u,     bits = 16;   /* Short2..4Normalized */
    else if (m >= 25u && m <= 27u) t = h16,  n = m - 23u,     bits = 16;   /* Half2..4 */
    else if (m >= 28u && m <= 31u) t = f32,  n = m - 27u,     bits = 32;   /* Float..Float4 */
    else if (m >= 32u && m <= 35u) t = i32,  n = m - 31u,     bits = 32;   /* Int..Int4 */
    else if (m >= 36u && m <= 39u) t = ui32, n = m - 35u,     bits = 32;   /* UInt..UInt4 */
    else if (m >= 45u && m <= 53u) {   /* single-component: UChar Char UCharNormalized CharNormalized UShort Short UShortNormalized ShortNormalized Half */
        static const VkFormat *const tt[9] = { u8, s8, un8, sn8, u16, s16, un16, sn16, h16 };
        t = tt[m - 45u], n = 1u, bits = (m - 45u) < 4u ? 8u : 16u;
    }
    if (t) { o->vk = t[n]; o->ncomp = (uint8_t)n; o->bytes = (uint8_t)(n * bits / 8u); return true; }
    switch (m) {
    case 40: o->vk = VK_FORMAT_A2B10G10R10_SNORM_PACK32; o->ncomp = 4u; o->bytes = 4u; return true;   /* Int1010102Normalized */
    case 41: o->vk = VK_FORMAT_A2B10G10R10_UNORM_PACK32; o->ncomp = 4u; o->bytes = 4u; return true;   /* UInt1010102Normalized */
    case 42: o->vk = VK_FORMAT_B8G8R8A8_UNORM;           o->ncomp = 4u; o->bytes = 4u; return true;   /* UChar4Normalized_BGRA */
    default: return false;   /* 0 Invalid, 43/44 unused, 54 FloatRG11B10 / 55 FloatRGB9E5 (shared-exponent: no vertex fetch, needs a CPU/shader expansion: not implemented) */
    }
}
