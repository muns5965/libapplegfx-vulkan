/* P06: an unknown Metal vertex format affects only its own attribute and fails the pipeline build with a defined status; it no longer re-packs every attribute as
 * float. Hardening only (no unknown format occurs in the device dumps). SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "vulkan/pipeline_build.h"
#include "air2spv/spv_reflect.h"
#include "vulkan/vtx_caps.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef LAGFX_HAVE_VULKAN
int main(void) { return 77; }
#else
void lagfx_log_impl(const char *fmt, ...)   { (void)fmt; }
void lagfx_warn_impl(const char *fmt, ...)  { (void)fmt; }
void lagfx_err_impl(const char *fmt, ...)   { (void)fmt; }
void lagfx_trace_impl(const char *fmt, ...) { (void)fmt; }

static int bad;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL: %s\n", what); bad++; } } while (0)

static lagfx_pipeline_desc_t base(void) {
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    d.n_vtx_inputs = 3;
    for (int i = 0; i < 3; i++) d.vtx_in_loc[i] = (uint8_t)i, d.vtx_in_comp[i] = 4;
    d.pso_attr_fmt[0] = 31; d.pso_attr_off[0] = 0;    /* Float4 */
    d.pso_attr_fmt[1] = 29; d.pso_attr_off[1] = 16;   /* Float2 */
    d.pso_attr_fmt[2] = 9;  d.pso_attr_off[2] = 24;   /* UChar4Normalized */
    d.n_pso_attrs = 3; d.vtx_stride = 48; d.pso_attrs_serialized = 1;
    return d;
}

int main(void) {
    VkVertexInputBindingDescription vb; VkVertexInputAttributeDescription va[8]; uint32_t n = 0, badi = 99;

    lagfx_pipeline_desc_t d = base();
    CHECK(lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi), "all-known formats succeed");
    CHECK(n == 3 && va[0].format == VK_FORMAT_R32G32B32A32_SFLOAT && va[1].format == VK_FORMAT_R32G32_SFLOAT && va[2].format == VK_FORMAT_B8G8R8A8_UNORM, "known formats map");
    CHECK(va[1].offset == 16 && va[2].offset == 24 && vb.stride == 48, "known offsets and stride kept");

    /* middle attribute unknown: only it is affected, the others keep their format and offset */
    d = base(); d.pso_attr_fmt[1] = 999;
    badi = 99;
    CHECK(!lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi), "unknown format is reported");
    CHECK(badi == 1, "the unknown attribute's index is reported");
    CHECK(va[1].format == VK_FORMAT_UNDEFINED, "the unknown attribute is not guessed");
    CHECK(va[0].format == VK_FORMAT_R32G32B32A32_SFLOAT && va[0].offset == 0, "attribute 0 untouched");
    CHECK(va[2].format == VK_FORMAT_B8G8R8A8_UNORM && va[2].offset == 24, "attribute 2 keeps its format (old code re-packed it as R32G32B32A32_SFLOAT @8)");

    /* the first of two unknown attributes is the one reported */
    d = base(); d.pso_attr_fmt[0] = 0; d.pso_attr_fmt[2] = 777; badi = 99;
    CHECK(!lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi) && badi == 0, "first unknown attribute reported");

    /* PSO attributes not decoded and not a serialized descriptor (x86 path): reflected tight-pack, unchanged */
    d = base(); d.pso_attrs_serialized = 0; d.n_pso_attrs = 0; d.pso_attr_fmt[1] = 999;
    CHECK(lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi) && va[1].format == VK_FORMAT_R32G32B32A32_SFLOAT && va[1].offset == 16, "undecoded PSO keeps the tight float pack");

    /* x86 path (not serialized), fewer attributes than inputs: the original all-or-nothing tight float pack, also with an unknown format among the decoded ones */
    d = base(); d.pso_attrs_serialized = 0; d.n_pso_attrs = 2; d.pso_attr_fmt[1] = 999;
    CHECK(lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi) && va[0].format == VK_FORMAT_R32G32B32A32_SFLOAT && va[1].offset == 16 && va[2].offset == 32, "x86 undercount keeps the tight float pack");
    /* serialized descriptor: input 2 has no decoded attribute -> only that input fails; the build returns LAGFX_ERR_PROTOCOL */
    d = base(); d.n_pso_attrs = 2; badi = 99;
    CHECK(!lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi) && badi == 2 && va[2].format == VK_FORMAT_UNDEFINED, "serialized undercount: the uncovered input is reported");
    CHECK(va[0].format == VK_FORMAT_R32G32B32A32_SFLOAT && va[1].format == VK_FORMAT_R32G32_SFLOAT && va[1].offset == 16, "serialized undercount: covered inputs keep their decoded formats");
    d.vertex_shader = (VkShaderModule)(uintptr_t)1; d.fragment_shader = (VkShaderModule)(uintptr_t)1; d.layout = (VkPipelineLayout)(uintptr_t)1;
    { VkPipeline q = (VkPipeline)(uintptr_t)7; CHECK(lagfx_pipeline_build((VkDevice)(uintptr_t)1, &d, &q) == LAGFX_ERR_PROTOCOL, "serialized undercount: pipeline build fails with LAGFX_ERR_PROTOCOL"); }
    d = base(); d.n_pso_attrs = 0; badi = 99;
    CHECK(!lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi) && badi == 0, "serialized, 0 decoded: fails at input 0");

    /* the builder fails the PSO with a defined status before touching the device (dummy handles: the old code went on to call into Vulkan) */
    d = base(); d.pso_attr_fmt[2] = 999;
    d.vertex_shader = (VkShaderModule)(uintptr_t)1; d.fragment_shader = (VkShaderModule)(uintptr_t)1; d.layout = (VkPipelineLayout)(uintptr_t)1;
    VkPipeline p = (VkPipeline)(uintptr_t)7;
    CHECK(lagfx_pipeline_build((VkDevice)(uintptr_t)1, &d, &p) == LAGFX_ERR_PROTOCOL, "pipeline build fails with LAGFX_ERR_PROTOCOL");

    /* Metal converts a fetched attribute to the type the shader DECLARES. UChar4 (3) read by a float4 input must give 1.0,2.0.. (scaled), not an integer-class format (Vulkan: undefined for a float input);
     * a uint input keeps the integer format; an unknown class changes nothing; the normalized format (9) is never touched. */
    d = base(); d.n_vtx_inputs = 1; d.n_pso_attrs = 1; d.pso_attr_fmt[0] = 3; d.pso_attr_off[0] = 0; d.vtx_stride = 4; d.vtx_in_comp[0] = 4;
    d.vtx_in_class[0] = 1; CHECK(lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi) && va[0].format == VK_FORMAT_R8G8B8A8_USCALED, "UChar4 + float input -> R8G8B8A8_USCALED");
    d.vtx_in_class[0] = 2; CHECK(lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi) && va[0].format == VK_FORMAT_R8G8B8A8_UINT, "UChar4 + uint input -> R8G8B8A8_UINT");
    d.vtx_in_class[0] = 0; CHECK(lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi) && va[0].format == VK_FORMAT_R8G8B8A8_UINT, "UChar4 + unknown class -> unchanged");
    d.pso_attr_fmt[0] = 9; d.vtx_in_class[0] = 1; CHECK(lagfx_pipeline_vertex_input(&d, &vb, va, &n, &badi) && va[0].format == VK_FORMAT_B8G8R8A8_UNORM, "UChar4Normalized + float input stays as the table says");

    /* the device cannot fetch R8G8B8A8_USCALED (optional in Vulkan): the attribute is refused explicitly, nothing is converted; an uninitialised / supporting device is unchanged */
    {
        lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
        d.n_vtx_inputs = 1, d.vtx_in_comp[0] = 4, d.vtx_stride = 4, d.n_pso_attrs = 1, d.pso_attr_fmt[0] = 3, d.pso_attr_off[0] = 0, d.pso_attrs_serialized = 1, d.vtx_in_class[0] = 1;
        VkVertexInputBindingDescription vb; VkVertexInputAttributeDescription va[8]; uint32_t n = 0, badi = 9; int why = -1;
        CHECK(lagfx_pipeline_vertex_input_ex(&d, &vb, va, &n, &badi, &why) && va[0].format == VK_FORMAT_R8G8B8A8_USCALED, "no probe (vtx_fmt_valid 0): USCALED accepted (old behaviour)");
        uint64_t all = (1ull << LAGFX_VTXCAP_NFMT) - 1ull, no_us = all; for (unsigned i = 0; i < LAGFX_VTXCAP_NFMT; i++) if (lagfx_vtxcap_format(i) == VK_FORMAT_R8G8B8A8_USCALED) no_us &= ~(1ull << i);
        d.vtx_fmt_valid = 1, lagfx_pdesc_set_vtxmask(&d, all);
        CHECK(lagfx_pipeline_vertex_input_ex(&d, &vb, va, &n, &badi, &why) && va[0].format == VK_FORMAT_R8G8B8A8_USCALED, "device supports USCALED: accepted");
        lagfx_pipeline_desc_t d2 = d; lagfx_pdesc_set_vtxmask(&d2, no_us); why = -1;   /* another device's descriptor: the first one is untouched (no process-global state) */
        CHECK(!lagfx_pipeline_vertex_input_ex(&d2, &vb, va, &n, &badi, &why) && why == LAGFX_VIN_FMT_UNSUPPORTED && badi == 0u, "device without USCALED: refused with LAGFX_VIN_FMT_UNSUPPORTED on attribute 0");
        CHECK(lagfx_pipeline_vertex_input_ex(&d, &vb, va, &n, &badi, &why) && va[0].format == VK_FORMAT_R8G8B8A8_USCALED, "two devices: the one that supports USCALED is not affected by the other");
        d2.vtx_in_class[0] = 2; why = -1;   /* class uint: the UINT format is kept, which that device does support */
        CHECK(lagfx_pipeline_vertex_input_ex(&d2, &vb, va, &n, &badi, &why) && va[0].format == VK_FORMAT_R8G8B8A8_UINT, "same device, uint input: UINT kept and accepted");
        char dl[200]; unsigned nb = lagfx_vtxcap_describe(no_us, true, "TestGPU", dl, sizeof dl);
        CHECK(nb == 1 && strstr(dl, "R8G8B8A8_USCALED") && strstr(dl, "[TestGPU]"), "the device-log line names the device and the unsupported format");
        CHECK(lagfx_vtxcap_ok(0, false, VK_FORMAT_R8G8B8A8_USCALED) && !lagfx_vtxcap_ok(0, false, VK_FORMAT_R8G8B8_SRGB) && !lagfx_vtxcap_ok(all, true, VK_FORMAT_R8G8B8_SRGB), "an unlisted format is never accepted, probed or not");
    }

    /* the reflection reports the declared scalar class: float4 / uint4 / int2 / scalar uint inputs */
    {
        uint32_t m[128]; size_t k = 0; const size_t mcap = sizeof m / sizeof m[0];
        #define PUSH(x) do { if (k < mcap) m[k] = (uint32_t)(x); k++; } while (0)   /* bounded: an overflow is counted, never written */
        #define O(wc, op) (((uint32_t)(wc) << 16) | (uint32_t)(op))
        PUSH(0x07230203u); PUSH(0x10000u); PUSH(0u); PUSH(40u); PUSH(0u);
        PUSH(O(3, 22)); PUSH(1); PUSH(32);                    /* %1 float */
        PUSH(O(4, 21)); PUSH(2); PUSH(32); PUSH(0);        /* %2 uint */
        PUSH(O(4, 21)); PUSH(3); PUSH(32); PUSH(1);        /* %3 int */
        PUSH(O(4, 23)); PUSH(4); PUSH(1); PUSH(4);         /* %4 vec4 */
        PUSH(O(4, 23)); PUSH(5); PUSH(2); PUSH(4);         /* %5 uvec4 */
        PUSH(O(4, 23)); PUSH(6); PUSH(3); PUSH(2);         /* %6 ivec2 */
        const uint32_t ty[4] = { 4, 5, 6, 2 };                          /* pointee types of inputs 0..3 */
        for (uint32_t i = 0; i < 4; i++) {
            PUSH(O(4, 32)); PUSH(10 + i); PUSH(1); PUSH(ty[i]);             /* ptr Input */
            PUSH(O(4, 59)); PUSH(10 + i); PUSH(20 + i); PUSH(1);           /* var Input */
            PUSH(O(4, 71)); PUSH(20 + i); PUSH(30); PUSH(i);                /* Location i */
        }
        #undef O
        #undef PUSH
        CHECK(k <= mcap, "the synthetic SPIR-V fits its buffer");
        lagfx_spv_vertex_input_t vin[8]; memset(vin, 0, sizeof vin);
        size_t nv = k <= mcap ? lagfx_spv_reflect_vertex_inputs((const uint8_t *)m, k * 4u, vin, 8) : 0;
        CHECK(nv == 4, "reflection finds the four inputs");
        if (nv == 4) {
            CHECK(vin[0].components == 4 && vin[0].scalar_class == 1, "float4 input: 4 components, class float");
            CHECK(vin[1].components == 4 && vin[1].scalar_class == 2, "uint4 input: class uint");
            CHECK(vin[2].components == 2 && vin[2].scalar_class == 3, "int2 input: 2 components, class sint");
            CHECK(vin[3].components == 1 && vin[3].scalar_class == 2, "scalar uint input: 1 component, class uint (was defaulted to 4 components)");
        }
    }

    printf("%s vertex-input-unknown-fmt-unit\n", bad ? "FAIL" : "PASS");
    return bad ? 1 : 0;
}
#endif
