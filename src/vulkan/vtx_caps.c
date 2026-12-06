/* libapplegfx-vulkan — vertex-attribute format support of the device (see vtx_caps.h) */
#include "vtx_caps.h"
#include <stdatomic.h>
#include <stdio.h>

static const struct { VkFormat f; const char *name; } k_fmt[LAGFX_VTXCAP_NFMT] = {
    { VK_FORMAT_R32_SFLOAT, "R32_SFLOAT" }, { VK_FORMAT_R32G32_SFLOAT, "R32G32_SFLOAT" }, { VK_FORMAT_R32G32B32_SFLOAT, "R32G32B32_SFLOAT" },
    { VK_FORMAT_R32G32B32A32_SFLOAT, "R32G32B32A32_SFLOAT" }, { VK_FORMAT_R32G32_UINT, "R32G32_UINT" }, { VK_FORMAT_R16G16B16A16_SFLOAT, "R16G16B16A16_SFLOAT" },
    { VK_FORMAT_R16_SNORM, "R16_SNORM" }, { VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM" }, { VK_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM" },
    { VK_FORMAT_R8G8B8A8_UINT, "R8G8B8A8_UINT" }, { VK_FORMAT_R8G8B8A8_USCALED, "R8G8B8A8_USCALED" },
};
static _Atomic uint32_t g_mask;
static atomic_bool g_init;

VkFormat lagfx_vtxcap_format(unsigned i) { return i < LAGFX_VTXCAP_NFMT ? k_fmt[i].f : VK_FORMAT_UNDEFINED; }
void lagfx_vtxcap_set(uint32_t mask) { atomic_store(&g_mask, mask); atomic_store(&g_init, true); }
void lagfx_vtxcap_reset(void) { atomic_store(&g_init, false); atomic_store(&g_mask, 0u); }
uint32_t lagfx_vtxcap_probe(VkPhysicalDevice phys) {
    uint32_t m = 0u;
    for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT; i++) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(phys, k_fmt[i].f, &fp);
        if (fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) m |= 1u << i;
    }
    lagfx_vtxcap_set(m);
    return m;
}
bool lagfx_vtxcap_ok(VkFormat f) {
    if (!atomic_load(&g_init)) return true;
    for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT; i++) if (k_fmt[i].f == f) return (atomic_load(&g_mask) >> i) & 1u;
    return true;
}
unsigned lagfx_vtxcap_describe(char *out, size_t n) {
    if (!out || !n) return 0;
    if (!atomic_load(&g_init)) { snprintf(out, n, "vtxfmt: not probed (every format accepted)"); return 0; }
    uint32_t m = atomic_load(&g_mask); unsigned bad = 0; size_t o = (size_t)snprintf(out, n, "vtxfmt: unsupported=[");
    for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT && o < n; i++) if (!((m >> i) & 1u)) { o += (size_t)snprintf(out + o, n - o, "%s%s", bad ? " " : "", k_fmt[i].name); bad++; }
    if (o < n) snprintf(out + o, n - o, "] of %u probed", (unsigned)LAGFX_VTXCAP_NFMT);
    return bad;
}
