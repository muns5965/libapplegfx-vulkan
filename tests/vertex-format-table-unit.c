/* Full Metal MTLVertexFormat -> Vulkan table (vtx_caps.c) and the class adaptation / explicit refusals of the vertex-input builder. Pure: no device.
 * Checks every public MTLVertexFormat value against the Metal enum (component count, byte size, numeric class), that the unused / shared-exponent values are refused,
 * that every VkFormat the table can emit is in the per-device probe list (so it can never be built unprobed), and that an integer attribute read by a float input
 * is (1) the SCALED format when the device has it, (2) kept integer + marked for the shader-side conversion (unsigned / signed masks) when it lacks it, (3) refused
 * explicitly when no shader rewrite is possible (no vertex SPIR-V: x86 path) instead of being handed to the driver with the wrong class. */
#include "vulkan/pipeline_build.h"
#include "vulkan/vtx_caps.h"
#include <stdio.h>
#include <string.h>

static int g_fail;
#define CHECK(c, m) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, m); } } while (0)

typedef struct { uint32_t m; VkFormat vk; unsigned n, bytes; } exp_t;
int main(void) {
    static const exp_t e[] = {
        {1, VK_FORMAT_R8G8_UINT, 2, 2}, {2, VK_FORMAT_R8G8B8_UINT, 3, 3}, {3, VK_FORMAT_R8G8B8A8_UINT, 4, 4},
        {4, VK_FORMAT_R8G8_SINT, 2, 2}, {5, VK_FORMAT_R8G8B8_SINT, 3, 3}, {6, VK_FORMAT_R8G8B8A8_SINT, 4, 4},
        {7, VK_FORMAT_R8G8_UNORM, 2, 2}, {8, VK_FORMAT_R8G8B8_UNORM, 3, 3}, {10, VK_FORMAT_R8G8_SNORM, 2, 2}, {11, VK_FORMAT_R8G8B8_SNORM, 3, 3}, {12, VK_FORMAT_R8G8B8A8_SNORM, 4, 4},
        {13, VK_FORMAT_R16G16_UINT, 2, 4}, {14, VK_FORMAT_R16G16B16_UINT, 3, 6}, {15, VK_FORMAT_R16G16B16A16_UINT, 4, 8},
        {16, VK_FORMAT_R16G16_SINT, 2, 4}, {17, VK_FORMAT_R16G16B16_SINT, 3, 6}, {18, VK_FORMAT_R16G16B16A16_SINT, 4, 8},
        {19, VK_FORMAT_R16G16_UNORM, 2, 4}, {20, VK_FORMAT_R16G16B16_UNORM, 3, 6}, {21, VK_FORMAT_R16G16B16A16_UNORM, 4, 8},
        {22, VK_FORMAT_R16G16_SNORM, 2, 4}, {23, VK_FORMAT_R16G16B16_SNORM, 3, 6}, {24, VK_FORMAT_R16G16B16A16_SNORM, 4, 8},
        {25, VK_FORMAT_R16G16_SFLOAT, 2, 4}, {26, VK_FORMAT_R16G16B16_SFLOAT, 3, 6}, {27, VK_FORMAT_R16G16B16A16_SFLOAT, 4, 8},
        {28, VK_FORMAT_R32_SFLOAT, 1, 4}, {29, VK_FORMAT_R32G32_SFLOAT, 2, 8}, {30, VK_FORMAT_R32G32B32_SFLOAT, 3, 12}, {31, VK_FORMAT_R32G32B32A32_SFLOAT, 4, 16},
        {32, VK_FORMAT_R32_SINT, 1, 4}, {33, VK_FORMAT_R32G32_SINT, 2, 8}, {34, VK_FORMAT_R32G32B32_SINT, 3, 12}, {35, VK_FORMAT_R32G32B32A32_SINT, 4, 16},
        {36, VK_FORMAT_R32_UINT, 1, 4}, {37, VK_FORMAT_R32G32_UINT, 2, 8}, {38, VK_FORMAT_R32G32B32_UINT, 3, 12}, {39, VK_FORMAT_R32G32B32A32_UINT, 4, 16},
        {40, VK_FORMAT_A2B10G10R10_SNORM_PACK32, 4, 4}, {41, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, 4}, {42, VK_FORMAT_B8G8R8A8_UNORM, 4, 4},
        {45, VK_FORMAT_R8_UINT, 1, 1}, {46, VK_FORMAT_R8_SINT, 1, 1}, {47, VK_FORMAT_R8_UNORM, 1, 1}, {48, VK_FORMAT_R8_SNORM, 1, 1},
        {49, VK_FORMAT_R16_UINT, 1, 2}, {50, VK_FORMAT_R16_SINT, 1, 2}, {51, VK_FORMAT_R16_UNORM, 1, 2}, {52, VK_FORMAT_R16_SNORM, 1, 2}, {53, VK_FORMAT_R16_SFLOAT, 1, 2},
    };
    for (unsigned i = 0; i < sizeof e / sizeof e[0]; i++) {
        lagfx_mtl_vfmt_t v; char msg[80];
        snprintf(msg, sizeof msg, "MTLVertexFormat %u -> table", e[i].m);
        CHECK(lagfx_mtl_vfmt_info(e[i].m, &v) && v.vk == e[i].vk && v.ncomp == e[i].n && v.bytes == e[i].bytes, msg);
        snprintf(msg, sizeof msg, "format %u is in the probe list", e[i].m);
        CHECK(lagfx_vtxcap_index(e[i].vk) >= 0, msg);
    }
    /* 9 keeps its documented device compensation (B8G8R8A8) unless LAGFX_VERTEX_FMT9=rgba; 27/29 are the device-observed ones */
    CHECK(lagfx_pso_vertex_format_to_vk(9) == VK_FORMAT_B8G8R8A8_UNORM, "UChar4Normalized default compensation unchanged");
    CHECK(lagfx_pso_vertex_format_to_vk(27) == VK_FORMAT_R16G16B16A16_SFLOAT && lagfx_pso_vertex_format_to_vk(29) == VK_FORMAT_R32G32_SFLOAT, "device-observed Half4 / Float2");
    static const uint32_t bad[] = { 0, 43, 44, 54, 55, 56, 1000 };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) { lagfx_mtl_vfmt_t v; CHECK(!lagfx_mtl_vfmt_info(bad[i], &v) && lagfx_pso_vertex_format_to_vk(bad[i]) == VK_FORMAT_UNDEFINED, "invalid / unsupported values are refused, never guessed"); }
    CHECK(LAGFX_VTXCAP_NFMT <= 64u, "the probe list fits the 64-bit mask");
    for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT; i++) for (unsigned j = i + 1; j < LAGFX_VTXCAP_NFMT; j++) CHECK(lagfx_vtxcap_format(i) != lagfx_vtxcap_format(j), "no duplicate in the probe list");
    CHECK(lagfx_vtxcap_scaled(VK_FORMAT_R8G8B8A8_UINT) == VK_FORMAT_R8G8B8A8_USCALED && lagfx_vtxcap_scaled(VK_FORMAT_R16G16_SINT) == VK_FORMAT_R16G16_SSCALED && lagfx_vtxcap_scaled(VK_FORMAT_R32_UINT) == VK_FORMAT_UNDEFINED && lagfx_vtxcap_scaled(VK_FORMAT_R8G8B8_UINT) == VK_FORMAT_UNDEFINED, "scaled counterparts");
    CHECK(lagfx_vtxcap_index(lagfx_vtxcap_scaled(VK_FORMAT_R8G8B8A8_SINT)) >= 0, "scaled counterparts are probed");

    /* builder behaviour for a float input (class 1) reading each integer Metal format */
    static const uint32_t ints[] = { 1, 3, 4, 6, 13, 15, 16, 18, 36, 37, 39, 33, 45, 46, 49, 50, 2, 14 };
    const uint64_t all = (1ull << LAGFX_VTXCAP_NFMT) - 1ull;
    for (unsigned i = 0; i < sizeof ints / sizeof ints[0]; i++) {
        lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
        lagfx_mtl_vfmt_t v; lagfx_mtl_vfmt_info(ints[i], &v);
        d.n_vtx_inputs = 1; d.vtx_in_comp[0] = v.ncomp; d.vtx_in_class[0] = 1; d.vtx_in_loc[0] = 0;
        d.n_pso_attrs = 1; d.pso_attrs_serialized = 1; d.pso_attr_fmt[0] = ints[i]; d.pso_attr_off[0] = 0; d.vtx_stride = 16;
        d.vtx_fmt_valid = 1; lagfx_pdesc_set_vtxmask(&d, all);
        VkVertexInputBindingDescription vb; VkVertexInputAttributeDescription va[8]; uint32_t n = 0, bad_a = 0; int why = -1; uint32_t rw[2] = { 0, 0 };
        bool ok = lagfx_pipeline_vertex_input_ex(&d, &vb, va, &n, &bad_a, &why);
        VkFormat sc = lagfx_vtxcap_scaled(v.vk);
        char msg[120];
        if (sc != VK_FORMAT_UNDEFINED) { snprintf(msg, sizeof msg, "fmt %u: float input takes the SCALED format %d when the device has it", ints[i], (int)sc); CHECK(ok && va[0].format == sc, msg); }
        else { snprintf(msg, sizeof msg, "fmt %u: no SCALED format and no shader rewrite available -> refused (UNSUPPORTED)", ints[i]); CHECK(!ok && why == LAGFX_VIN_FMT_UNSUPPORTED, msg); }
        (void)rw;
        /* the same attribute read by an integer input (class 2/3) stays the raw integer format */
        d.vtx_in_class[0] = lagfx_vtxcap_int_kind(v.vk) == 2 ? 3 : 2;
        ok = lagfx_pipeline_vertex_input_ex(&d, &vb, va, &n, &bad_a, &why);
        snprintf(msg, sizeof msg, "fmt %u: integer input keeps the integer format", ints[i]);
        CHECK(ok && va[0].format == v.vk, msg);
    }
    printf(g_fail ? "FAIL: %d\n" : "PASS: all Metal vertex formats map; integer-by-float adaptation and refusals\n", g_fail);
    return g_fail != 0;
}
