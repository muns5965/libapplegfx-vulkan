/* libapplegfx-vulkan — vertex-attribute format support of a device (see vtx_caps.h) */
#include "vtx_caps.h"
#include <stdio.h>

static const struct { VkFormat f; const char *name; } k_fmt[LAGFX_VTXCAP_NFMT] = {
    { VK_FORMAT_R32_SFLOAT, "R32_SFLOAT" }, { VK_FORMAT_R32G32_SFLOAT, "R32G32_SFLOAT" }, { VK_FORMAT_R32G32B32_SFLOAT, "R32G32B32_SFLOAT" },
    { VK_FORMAT_R32G32B32A32_SFLOAT, "R32G32B32A32_SFLOAT" }, { VK_FORMAT_R32G32_UINT, "R32G32_UINT" }, { VK_FORMAT_R16G16B16A16_SFLOAT, "R16G16B16A16_SFLOAT" },
    { VK_FORMAT_R16_SNORM, "R16_SNORM" }, { VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM" }, { VK_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM" },
    { VK_FORMAT_R8G8B8A8_UINT, "R8G8B8A8_UINT" }, { VK_FORMAT_R8G8B8A8_USCALED, "R8G8B8A8_USCALED" },
};
_Atomic uint64_t lagfx_vtxcap_uscaled_rewrites, lagfx_vtxcap_uscaled_bailouts, lagfx_vtxcap_uscaled_inputs;

VkFormat lagfx_vtxcap_format(unsigned i) { return i < LAGFX_VTXCAP_NFMT ? k_fmt[i].f : VK_FORMAT_UNDEFINED; }
int lagfx_vtxcap_index(VkFormat f) { for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT; i++) if (k_fmt[i].f == f) return (int)i; return -1; }
uint32_t lagfx_vtxcap_probe(VkPhysicalDevice phys) {
    uint32_t m = 0u;
    for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT; i++) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(phys, k_fmt[i].f, &fp);
        if (fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) m |= 1u << i;
    }
    return m;
}
bool lagfx_vtxcap_ok(uint32_t mask, bool valid, VkFormat f) {
    int i = lagfx_vtxcap_index(f);
    if (i < 0) return false;
    return !valid || ((mask >> i) & 1u);
}
unsigned lagfx_vtxcap_describe(uint32_t mask, bool valid, const char *dev_name, char *out, size_t n) {
    if (!out || !n) return 0;
    if (!dev_name) dev_name = "?";
    if (!valid) { snprintf(out, n, "vtxfmt[%s]: not probed (every listed format accepted)", dev_name); return 0; }
    unsigned bad = 0; size_t o = (size_t)snprintf(out, n, "vtxfmt[%s]: unsupported=[", dev_name);
    for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT && o < n; i++) if (!((mask >> i) & 1u)) { o += (size_t)snprintf(out + o, n - o, "%s%s", bad ? " " : "", k_fmt[i].name); bad++; }
    if (o < n) snprintf(out + o, n - o, "] of %u probed", (unsigned)LAGFX_VTXCAP_NFMT);
    return bad;
}
