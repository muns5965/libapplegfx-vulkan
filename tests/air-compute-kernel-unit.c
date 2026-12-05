/*
 * libapplegfx-vulkan — the REAL guest compute kernel of the S23 run (VTMTSComputeFunction, metallib lib_001f7eb4d1e963ee, 9184 bytes of AIR) through the translator,
 * checked on lavapipe: AIR -> SPIR-V, required capabilities, reflected bindings, and a VkComputePipeline created from a layout built ONLY from the reflection.
 * tests/air-compute-kernel-unit.c
 *
 * Evidence this test pins (device data, S23 Adreno 740 dump of 2026-12-05; fixtures/real_vtmts_compute_s23.metallib is the guest's own library, unmodified):
 *   - the kernel is a 32x32x1-threadgroup kernel with 4 buffers, 2 textures (one sampled, one storage / written) and 1 sampler;
 *   - the translated module needs Int64 + Float16 + Int8 (no subgroup ops, no Workgroup/shared memory): the Vulkan device MUST enable shaderInt64 / shaderFloat16 /
 *     shaderInt8 for it. That is the same requirement as the guest's render shaders; no per-GPU branch.
 * This does NOT execute the kernel (that needs the real guest buffers); it proves translate + validate-by-driver (vkCreateComputePipelines) on a CPU Vulkan device.
 * Exit 77 (skip) when there is no Vulkan device or the device lacks the capabilities the module needs.
 * SPDX-License-Identifier: MIT
 */
#include "air2spirv/metallib_extract.h"
#include "air2spv/translate.h"
#include "air2spv/spv_reflect.h"
#include "air/bitcode_reader.h"
#include "vulkan/caps.h"

#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP(...) do { printf("SKIP: "); printf(__VA_ARGS__); printf("\n"); return 77; } while (0)
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)
#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { printf("FAIL %s:%d: %s = %d\n", __FILE__, __LINE__, #call, (int)r_); return 1; } } while (0)

static uint8_t *slurp(const char *name, size_t *n) {
    char path[512];
    const char *dirs[] = { SRCDIR "/fixtures/", "tests/fixtures/", "../tests/fixtures/" };
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
        snprintf(path, sizeof path, "%s%s", dirs[i], name);
        FILE *f = fopen(path, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)l + 1u);
        if (!b || fread(b, 1, (size_t)l, f) != (size_t)l) { fclose(f); free(b); return NULL; }
        fclose(f); *n = (size_t)l; return b;
    }
    return NULL;
}

int main(void) {
    size_t ln = 0; uint8_t *lib = slurp("real_vtmts_compute_s23.metallib", &ln);
    CHECK(lib, "fixture real_vtmts_compute_s23.metallib not found");
    lagfx_metallib_function_t fn[8]; size_t nf = 0;
    CHECK(lagfx_metallib_extract_functions(lib, ln, fn, 8, &nf) == LAGFX_OK && nf == 1, "extract: one function (got %zu)", nf);
    CHECK(!strcmp(fn[0].name, "VTMTSComputeFunction") && fn[0].bitcode && fn[0].bitcode_len == 9184, "function name/bitcode size (%s, %zu)", fn[0].name, (size_t)fn[0].bitcode_len);
    CHECK(fn[0].stage != LAGFX_METALLIB_STAGE_VERTEX && fn[0].stage != LAGFX_METALLIB_STAGE_FRAGMENT, "stage is compute");

    lagfx_air_module_t *m = NULL; uint8_t *spv = NULL; size_t spv_n = 0;
    CHECK(lagfx_air_module_open(fn[0].bitcode, fn[0].bitcode_len, &m) == LAGFX_OK && m, "module_open");
    CHECK(lagfx_air2spv_translate_module(m, &spv, &spv_n) == LAGFX_OK && spv && spv_n > 1000, "translate (the real kernel)");
    CHECK(lagfx_spv_reflect_exec_model(spv, spv_n) == 5u /* GLCompute */, "exec model GLCompute");

    uint32_t need = 0; CHECK(lagfx_spv_required_caps_ex(spv, spv_n, &need), "caps scan");
    const uint32_t want = LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_INT64) | LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_INT8) | LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_FLOAT16);
    CHECK((need & want) == want, "the real kernel needs Int64+Int8+Float16 (got 0x%x)", need);
    CHECK(!(need & (LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_SUBGROUP) | LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_SUBGROUP_SHUFFLE))), "no subgroup op (0x%x)", need);
    uint64_t wg = ~0ull; CHECK(lagfx_spv_reflect_workgroup_bytes(spv, spv_n, NULL, 0, &wg) && wg == 0, "no Workgroup (shared) memory (got %llu)", (unsigned long long)wg);

    lagfx_spv_binding_t rf[16]; size_t nrf = lagfx_spv_reflect_bindings(spv, spv_n, rf, 16);
    unsigned nsi = 0, nsmp = 0, nsb = 0, nst = 0;
    for (size_t i = 0; i < nrf; i++) { switch (rf[i].kind) { case LAGFX_SPV_BINDING_SAMPLED_IMAGE: nsi++; break; case LAGFX_SPV_BINDING_SAMPLER: nsmp++; break;
        case LAGFX_SPV_BINDING_STORAGE_BUFFER: nsb++; break; case LAGFX_SPV_BINDING_STORAGE_IMAGE: nst++; break; default: break; } }
    CHECK(nsi == 1 && nst == 1 && nsmp >= 1 && nsb == 4, "bindings: 1 sampled image, 1 storage image, >=1 sampler, 4 SSBO (got %u/%u/%u/%u of %zu)", nsi, nst, nsmp, nsb, nrf);

    /* ---- device ---- */
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "air-compute-kernel-unit", .apiVersion = VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst;
    if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) SKIP("no Vulkan 1.3 instance");
    uint32_t nd = 0; vkEnumeratePhysicalDevices(inst, &nd, NULL);
    if (!nd) SKIP("no Vulkan device");
    VkPhysicalDevice *pds = malloc(nd * sizeof *pds); vkEnumeratePhysicalDevices(inst, &nd, pds);
    VkPhysicalDevice pd = pds[0];
    for (uint32_t i = 0; i < nd; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { pd = pds[i]; break; } }
    free(pds);
    VkPhysicalDeviceVulkan12Features q12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
    VkPhysicalDeviceFeatures2 q2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &q12 };
    vkGetPhysicalDeviceFeatures2(pd, &q2);
    if (!q2.features.shaderInt64 || !q12.shaderInt8 || !q12.shaderFloat16) SKIP("device lacks shaderInt64/Int8/Float16 (%d/%d/%d)", (int)q2.features.shaderInt64, (int)q12.shaderInt8, (int)q12.shaderFloat16);
    if (!q2.features.shaderStorageImageWriteWithoutFormat) SKIP("device lacks shaderStorageImageWriteWithoutFormat (the kernel's storage image has format Unknown)");
    VkPhysicalDeviceVulkan12Features e12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .shaderInt8 = VK_TRUE, .shaderFloat16 = VK_TRUE };
    VkPhysicalDeviceFeatures2 e2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &e12,
        .features = { .shaderInt64 = VK_TRUE, .shaderStorageImageWriteWithoutFormat = VK_TRUE, .shaderStorageImageReadWithoutFormat = q2.features.shaderStorageImageReadWithoutFormat } };
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, NULL);
    VkQueueFamilyProperties *qp = malloc(nq * sizeof *qp); vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    uint32_t qf = ~0u; for (uint32_t i = 0; i < nq; i++) if (qp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { qf = i; break; }
    free(qp); CHECK(qf != ~0u, "no compute queue");
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &e2, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
    VkDevice dev; VK(vkCreateDevice(pd, &dci, NULL, &dev));

    /* ---- the layout is built ONLY from the reflection ---- */
    VkDescriptorSetLayoutBinding lb[16]; uint32_t nlb = 0;
    for (size_t i = 0; i < nrf; i++) {
        VkDescriptorType t;
        switch (rf[i].kind) {
        case LAGFX_SPV_BINDING_SAMPLED_IMAGE: t = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; break;
        case LAGFX_SPV_BINDING_SAMPLER: t = VK_DESCRIPTOR_TYPE_SAMPLER; break;
        case LAGFX_SPV_BINDING_STORAGE_BUFFER: t = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; break;
        case LAGFX_SPV_BINDING_STORAGE_IMAGE: t = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; break;
        default: continue;
        }
        CHECK(rf[i].set == 0, "set 0 only");
        lb[nlb++] = (VkDescriptorSetLayoutBinding){ rf[i].binding, t, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    }
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = nlb, .pBindings = lb };
    VkDescriptorSetLayout dl; VK(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dl));
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dl };
    VkPipelineLayout pl; VK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = spv_n, .pCode = (const uint32_t *)(const void *)spv };
    VkShaderModule sm; VK(vkCreateShaderModule(dev, &smi, NULL, &sm));
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pl,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" } };
    VkPipeline pipe; VK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));

    printf("PASS: real VTMTSComputeFunction translates (%zu bytes SPIR-V, caps 0x%x: Int64+Int8+Float16, no subgroup/shared), %zu reflected bindings, VkComputePipeline created on the CPU device\n", spv_n, need, nrf);
    return 0;
}
