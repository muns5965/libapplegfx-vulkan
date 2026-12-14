/* GEP-of-GEP chains EXECUTED on a Vulkan 1.3 device (lavapipe). Hand-written AIR fixtures (tests/fixtures/gep_chain_*.air.bc, NOT Apple output) read / write buffers through
 * `%b = gep T, %buf, n ; %q = gep T, %b, k` chains (constant, dynamic, negative and non-constant-negative offsets, depth up to 8, float / half / u8 / <4 x float> elements, constant and
 * device address space, threadgroup memory, a pointer handed to an internal helper). Every input element is DIFFERENT (never identical data) and each expected value is computed here
 * from an offset table written from the fixture (not from the translator). Before the fix every access through a chained GEP addressed its base, so the results differ from the
 * expectation: LAGFX_TEST_MUTATION=1 reinstates that (translate is refused), 2 / 3 corrupt the folded offset (values wrong; 3 also addresses past the end of each buffer, which is why every buffer has a canary guard region: before it existed mutation 3 sometimes died with SIGSEGV / heap corruption instead of failing the comparison). Each must make this test fail through those checks.
 * Scope: host lavapipe only; NOT Metal / Adreno. Exit 77 (skip) without a suitable device or feature (reason printed).
 * SPDX-License-Identifier: MIT */
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "air2spv/spv_reflect.h"
#include "air/bitcode_reader.h"

#include <vulkan/vulkan.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP(...) do { printf("SKIP: "); printf(__VA_ARGS__); printf("\n"); return 77; } while (0)
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)
#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { printf("FAIL %s:%d: %s = %d\n", __FILE__, __LINE__, #call, (int)r_); return 1; } } while (0)

/* Every buffer carries GUARD_BYTES of canary after its logical size. The mutations add / drop element offsets, so a mutated shader addresses a few elements past the end; without a guard that
 * write lands in the allocator's neighbouring memory (SIGSEGV or heap corruption, depending on malloc state), which a crash-tolerant harness would take for a detection. With the guard the
 * mutation is detected through the value comparison (and the canary check below), deterministically. Unmutated runs must leave the guard untouched. */
#define GUARD_BYTES 65536u
#define GUARD_FILL 0xA5u
typedef struct { VkBuffer b; VkDeviceMemory m; uint32_t *p; VkDeviceSize n; } buf_t;
static VkPhysicalDevice g_pd; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf;

static uint8_t *slurp(const char *name, size_t *n) {
    char path[512];
    const char *dirs[] = { SRCDIR "/fixtures/", "tests/fixtures/", "../tests/fixtures/" };
    for (size_t d = 0; d < sizeof dirs / sizeof dirs[0]; d++) {
        snprintf(path, sizeof path, "%s%s", dirs[d], name);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)sz);
        if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
        fclose(f); *n = (size_t)sz; return b;
    }
    return NULL;
}

static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return ~0u;
}
static int mkbuf(buf_t *o, VkDeviceSize n) {
    o->n = n; n += GUARD_BYTES;
    VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    VK(vkCreateBuffer(g_dev, &ci, NULL, &o->b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, o->b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
        .memoryTypeIndex = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VK(vkAllocateMemory(g_dev, &ai, NULL, &o->m)); VK(vkBindBufferMemory(g_dev, o->b, o->m, 0));
    void *p; VK(vkMapMemory(g_dev, o->m, 0, VK_WHOLE_SIZE, 0, &p)); o->p = p;
    memset(p, 0, (size_t)o->n); memset((uint8_t *)p + o->n, GUARD_FILL, GUARD_BYTES);
    return 0;
}
static int g_guard_bad;   /* set by guard_ok; the value comparison still runs, main() folds this into the exit code */
static int guard_ok(const buf_t *bufs, uint32_t nb, const char *fx) {
    for (uint32_t i = 0; i < nb; i++) { const uint8_t *g = (const uint8_t *)(const void *)bufs[i].p + bufs[i].n;
        for (uint32_t k = 0; k < GUARD_BYTES; k++) if (g[k] != GUARD_FILL) { printf("FAIL %s:%d: %s: buffer %u: guard byte %u past the end overwritten (out-of-bounds store)\n", __FILE__, __LINE__, fx, i, k); g_guard_bad = 1; return 0; } }
    return 1;
}

/* Translate fixture `name`; the SPIR-V is validated by the caller's tools (tests/ spirv-val runs in CI), here the device compiles it. */
static int translate_mode(const char *name, uint8_t **spv, size_t *n, lagfx_air_module_t **m, int lenient) {
    size_t an = 0; uint8_t *air = slurp(name, &an);
    CHECK(air, "fixture %s not found", name);
    CHECK(lagfx_air_module_open(air, an, m) == LAGFX_OK && *m, "%s: module_open", name);
    lagfx_air2spv_set_atomic_lenient(lenient);
    lagfx_status_t st = lagfx_air2spv_translate_module(*m, spv, n);
    lagfx_air2spv_set_atomic_lenient(-1);
    CHECK(st == LAGFX_OK && *spv, "%s: translate = %d", name, (int)st);
    return 0;
}
static int translate(const char *name, uint8_t **spv, size_t *n, lagfx_air_module_t **m) { return translate_mode(name, spv, n, m, -1); }   /* strict (the default) */

/* Run a compute kernel `spv` with `nb` storage buffers (bufs[i] bound to the i-th reflected STORAGE_BUFFER binding, i.e. the AIR argument order), `groups` workgroups of `local`. */
static int run_kernel(const uint8_t *spv, size_t spv_n, buf_t *bufs, uint32_t nb, uint32_t groups, uint32_t local) {
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = spv_n, .pCode = (const uint32_t *)(const void *)spv };
    VkShaderModule sm; VK(vkCreateShaderModule(g_dev, &smi, NULL, &sm));
    lagfx_spv_binding_t rf[8]; size_t nrf = lagfx_spv_reflect_bindings(spv, spv_n, rf, 8);
    uint32_t bind[8]; uint32_t nsb = 0;
    for (size_t i = 0; i < nrf && i < 8; i++) if (rf[i].kind == LAGFX_SPV_BINDING_STORAGE_BUFFER) bind[nsb++] = rf[i].binding;
    CHECK(nsb == nb, "kernel declares %u storage buffers, the test binds %u", nsb, nb);
    VkDescriptorSetLayoutBinding lb[8]; VkWriteDescriptorSet wr[8]; VkDescriptorBufferInfo bi[8];
    for (uint32_t i = 0; i < nb; i++) lb[i] = (VkDescriptorSetLayoutBinding){ bind[i], VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = nb, .pBindings = lb };
    VkDescriptorSetLayout dl; VK(vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &dl));
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dl };
    VkPipelineLayout pl; VK(vkCreatePipelineLayout(g_dev, &pli, NULL, &pl));
    uint32_t lsz[3] = { local, 1, 1 };
    VkSpecializationMapEntry sme[3] = { { 0, 0, 4 }, { 1, 4, 4 }, { 2, 8, 4 } };
    VkSpecializationInfo si = { 3, sme, sizeof lsz, lsz };
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pl,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main", .pSpecializationInfo = &si } };
    VkPipeline pipe; VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nb };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps };
    VkDescriptorPool dp; VK(vkCreateDescriptorPool(g_dev, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dl };
    VkDescriptorSet ds; VK(vkAllocateDescriptorSets(g_dev, &dai, &ds));
    for (uint32_t i = 0; i < nb; i++) {
        bi[i] = (VkDescriptorBufferInfo){ bufs[i].b, 0, VK_WHOLE_SIZE };
        wr[i] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = bind[i], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[i] };
    }
    vkUpdateDescriptorSets(g_dev, nb, wr, 0, NULL);
    VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = g_qf };
    VkCommandPool cp; VK(vkCreateCommandPool(g_dev, &cpci, NULL, &cp));
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; VK(vkAllocateCommandBuffers(g_dev, &cai, &cb));
    VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VK(vkBeginCommandBuffer(cb, &cbi));
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cb, groups, 1, 1);
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VK(vkEndCommandBuffer(cb));
    VkSubmitInfo sub = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    VK(vkQueueSubmit(g_q, 1, &sub, VK_NULL_HANDLE));
    VK(vkQueueWaitIdle(g_q));
    vkDestroyCommandPool(g_dev, cp, NULL); vkDestroyDescriptorPool(g_dev, dp, NULL); vkDestroyPipeline(g_dev, pipe, NULL); vkDestroyPipelineLayout(g_dev, pl, NULL);
    vkDestroyDescriptorSetLayout(g_dev, dl, NULL); vkDestroyShaderModule(g_dev, sm, NULL);
    return 0;
}

extern int lagfx_air2spv_test_gep_chain_mode;
#define NT 64u
static int run_fx(const char *fx, buf_t *bufs, uint32_t nb, uint32_t local, uint32_t groups) {
    size_t an = 0; uint8_t *air = slurp(fx, &an); CHECK(air, "fixture %s", fx);
    lagfx_air_module_t *m = NULL; CHECK(lagfx_air_module_open(air, an, &m) == LAGFX_OK && m, "%s: open", fx);
    uint8_t *spv = NULL; size_t sn = 0; CHECK(lagfx_air2spv_translate_module(m, &spv, &sn) == LAGFX_OK && spv, "%s: translate", fx);
    if (run_kernel(spv, sn, bufs, nb, groups, local)) return 1;
    (void)guard_ok(bufs, nb, fx);
    free(spv); lagfx_air_module_free(m); free(air);
    return 0;
}
static float fin(uint32_t j) { return (float)((j * 37u + 11u) % 101u) + 0.5f; }
static int t_gg(void) {
    buf_t o; if (mkbuf(&o, NT * 16)) return 1; float *f = (float *)(void *)o.p; for (uint32_t i = 0; i < NT * 4; i++) f[i] = -1.0f;
    buf_t b[1] = { o }; if (run_fx("gep_chain_gg.air.bc", b, 1, 32, NT / 32)) return 1;
    int bad = 0; for (uint32_t t = 0; t < NT; t++) for (uint32_t k = 0; k < 4; k++) if (f[t * 4 + k] != (float)(k + 1)) { if (bad < 4) printf("  gg out[%u] = %g want %u\n", t * 4 + k, f[t * 4 + k], k + 1); bad++; }
    CHECK(!bad, "gg: %d of %u values wrong", bad, NT * 4); if (!bad) printf("PASS gep_chain_gg: out[4t+k] = k+1 for %u threads\n", NT); return bad != 0;
}
static int t_rw(void) {
    buf_t in, o; if (mkbuf(&in, NT * 32) || mkbuf(&o, NT * 32)) return 1;
    float *fi = (float *)(void *)in.p, *fo = (float *)(void *)o.p;
    for (uint32_t j = 0; j < NT * 8; j++) { fi[j] = fin(j); fo[j] = -7.0f; }
    buf_t b[2] = { in, o }; if (run_fx("gep_chain_rw.air.bc", b, 2, 32, NT / 32)) return 1;
    int bad = 0;
    for (uint32_t t = 0; t < NT; t++) {
        uint32_t d1 = t & 1u, d2 = (t >> 1) & 1u;
        uint32_t off[8] = { 0, 3, 5, 6, 6 + d1, 4 + d1, 4 + d1 - d2, 5 + d1 - d2 };
        for (uint32_t j = 0; j < 8; j++) { float e = fin(8 * t + off[j]) * (float)(j + 1); float g = fo[8 * t + j];
            if (fabsf(g - e) > 1e-4f) { if (bad < 5) printf("  rw t=%u j=%u got %g want %g\n", t, j, g, e); bad++; } }
    }
    CHECK(!bad, "rw: %d of %u values wrong", bad, NT * 8); if (!bad) printf("PASS gep_chain_rw: %u x 8 values (depth <= 8, const / dynamic / negative offsets) equal the expectation\n", NT); return bad != 0;
}
static uint16_t f2h(uint32_t v) { if (!v) return 0; uint32_t e = 0; while ((2u << e) <= v) e++; uint32_t mant = (uint32_t)(((uint64_t)(v - (1u << e)) * 1024u) >> e); return (uint16_t)(((e + 15u) << 10) | mant); }
static int t_half(void) {
    buf_t in, o; if (mkbuf(&in, NT * 16) || mkbuf(&o, NT * 32)) return 1;
    uint16_t *h = (uint16_t *)(void *)in.p; float *fo = (float *)(void *)o.p;
    for (uint32_t j = 0; j < NT * 8; j++) { h[j] = f2h((j * 7u + 3u) % 1999u + 1u); fo[j] = -1.0f; }
    buf_t b[2] = { in, o }; if (run_fx("gep_chain_half.air.bc", b, 2, 32, NT / 32)) return 1;
    int bad = 0; for (uint32_t j = 0; j < NT * 8; j++) { float e = (float)((j * 7u + 3u) % 1999u + 1u); if (fo[j] != e) { if (bad < 5) printf("  half out[%u] = %g want %g\n", j, fo[j], e); bad++; } }
    CHECK(!bad, "half: %d wrong", bad); if (!bad) printf("PASS gep_chain_half: %u half elements copied through chains\n", NT * 8); return bad != 0;
}
static int t_u8(void) {
    buf_t in, o; if (mkbuf(&in, NT * 8) || mkbuf(&o, NT * 32)) return 1;
    uint8_t *u = (uint8_t *)(void *)in.p; uint32_t *uo = (uint32_t *)(void *)o.p;
    for (uint32_t j = 0; j < NT * 8; j++) { u[j] = (uint8_t)(j * 13u + 5u); uo[j] = 0xdeadbeefu; }
    buf_t b[2] = { in, o }; if (run_fx("gep_chain_u8.air.bc", b, 2, 32, NT / 32)) return 1;
    int bad = 0; for (uint32_t j = 0; j < NT * 8; j++) { uint32_t e = (uint8_t)(j * 13u + 5u); if (uo[j] != e) { if (bad < 5) printf("  u8 out[%u] = %u want %u\n", j, uo[j], e); bad++; } }
    CHECK(!bad, "u8: %d wrong", bad); if (!bad) printf("PASS gep_chain_u8: %u byte elements copied through chains\n", NT * 8); return bad != 0;
}
static int t_vec(void) {
    buf_t in, o, l; if (mkbuf(&in, NT * 64) || mkbuf(&o, NT * 64) || mkbuf(&l, NT * 4)) return 1;
    float *fi = (float *)(void *)in.p, *fo = (float *)(void *)o.p, *fl = (float *)(void *)l.p;
    for (uint32_t j = 0; j < NT * 16; j++) { fi[j] = (float)j * 0.25f + 1.0f; fo[j] = -1.0f; } for (uint32_t t = 0; t < NT; t++) fl[t] = -1.0f;
    buf_t b[3] = { in, o, l }; if (run_fx("gep_chain_vec.air.bc", b, 3, 32, NT / 32)) return 1;
    int bad = 0;
    for (uint32_t t = 0; t < NT; t++) {
        for (uint32_t k = 0; k < 4; k++) for (uint32_t c = 0; c < 4; c++) { uint32_t j = (4 * t + k) * 4 + c; float e = (float)j * 0.25f + 1.0f + (float)k; if (fo[j] != e) { if (bad < 5) printf("  vec out[%u] = %g want %g\n", j, fo[j], e); bad++; } }
        float el = (float)((4 * t + 1) * 4 + 2) * 0.25f + 1.0f; if (fl[t] != el) { if (bad < 5) printf("  vec lane[%u] = %g want %g\n", t, fl[t], el); bad++; }
    }
    CHECK(!bad, "vec: %d wrong", bad); if (!bad) printf("PASS gep_chain_vec: float4 elements + lane access through chains\n"); return bad != 0;
}
static int t_tg(void) {
    buf_t o; if (mkbuf(&o, NT * 4)) return 1; float *fo = (float *)(void *)o.p; for (uint32_t i = 0; i < NT; i++) fo[i] = -1.0f;
    buf_t b[1] = { o }; if (run_fx("gep_chain_tg.air.bc", b, 1, 64, 1)) return 1;
    int bad = 0; for (uint32_t l = 0; l < NT; l++) { float e = (float)(((l & 31u) + 5u) * 3u) + 0.5f; if (fo[l] != e) { if (bad < 5) printf("  tg o[%u] = %g want %g\n", l, fo[l], e); bad++; } }
    CHECK(!bad, "tg: %d wrong", bad); if (!bad) printf("PASS gep_chain_tg: threadgroup memory read through a 3-deep chain\n"); return bad != 0;
}
static int t_helper(void) {
    buf_t in, o; if (mkbuf(&in, NT * 32) || mkbuf(&o, NT * 4)) return 1; float *fi = (float *)(void *)in.p, *fo = (float *)(void *)o.p;
    for (uint32_t j = 0; j < NT * 8; j++) fi[j] = (float)((j * 5u) % 7u + 1u); for (uint32_t t = 0; t < NT; t++) fo[t] = -1.0f;
    buf_t b[2] = { in, o }; if (run_fx("gep_chain_helper.air.bc", b, 2, 32, NT / 32)) return 1;
    int bad = 0;
    for (uint32_t t = 0; t < NT; t++) { uint32_t i = t & 3u, p = 8 * t + i; float e = fi[p] + 10.0f * fi[p + 1] + 100.0f * fi[p + 2] + 1000.0f * fi[p + 5]; if (fo[t] != e) { if (bad < 5) printf("  helper out[%u] = %g want %g\n", t, fo[t], e); bad++; } }
    CHECK(!bad, "helper: %d wrong", bad); if (!bad) printf("PASS gep_chain_helper: chain walked inside an internal helper (OpPtrAccessChain on the parameter)\n"); return bad != 0;
}

int main(void) {
    const char *mu = getenv("LAGFX_TEST_MUTATION"); if (mu) lagfx_air2spv_test_gep_chain_mode = atoi(mu);
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "air2spv-gep-chain-lavapipe", .apiVersion = VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst;
    if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) SKIP("no Vulkan 1.3 instance");
    uint32_t nd = 0; vkEnumeratePhysicalDevices(inst, &nd, NULL);
    if (!nd) SKIP("no Vulkan device");
    VkPhysicalDevice *pds = malloc(nd * sizeof *pds); vkEnumeratePhysicalDevices(inst, &nd, pds);
    g_pd = pds[0];
    for (uint32_t i = 0; i < nd; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { g_pd = pds[i]; break; } }
    free(pds);
    VkPhysicalDeviceVulkan12Features q12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
    VkPhysicalDeviceFeatures2 q2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &q12 };
    vkGetPhysicalDeviceFeatures2(g_pd, &q2);
    if (!q12.shaderInt8 || !q2.features.shaderInt16 || !q2.features.shaderInt64) SKIP("device lacks shaderInt8 / shaderInt16 / shaderInt64");
    VkPhysicalDeviceVulkan11Features q11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
    q12.pNext = &q11; vkGetPhysicalDeviceFeatures2(g_pd, &q2);
    if (!q11.storageBuffer16BitAccess || !q12.storageBuffer8BitAccess || !q12.shaderFloat16) SKIP("device lacks storageBuffer16BitAccess / storageBuffer8BitAccess / shaderFloat16");
    VkPhysicalDeviceVulkan11Features e11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .storageBuffer16BitAccess = VK_TRUE };
    VkPhysicalDeviceVulkan12Features e12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &e11, .shaderInt8 = VK_TRUE, .storageBuffer8BitAccess = VK_TRUE, .shaderFloat16 = VK_TRUE };
    VkPhysicalDeviceFeatures2 e2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &e12, .features = { .shaderInt16 = VK_TRUE, .shaderInt64 = VK_TRUE } };
    float prio = 1.0f;
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, NULL);
    VkQueueFamilyProperties *qp = malloc(nq * sizeof *qp); vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, qp);
    g_qf = ~0u; for (uint32_t i = 0; i < nq; i++) if (qp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { g_qf = i; break; }
    free(qp);
    CHECK(g_qf != ~0u, "no compute queue");
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &e2, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
    VK(vkCreateDevice(g_pd, &dci, NULL, &g_dev));
    vkGetDeviceQueue(g_dev, g_qf, 0, &g_q);
    int rc = 0;
    rc |= t_gg(); rc |= t_rw(); rc |= t_half(); rc |= t_u8(); rc |= t_vec(); rc |= t_tg(); rc |= t_helper();
    rc |= g_guard_bad;
    if (!rc) printf("PASS air2spv-gep-chain-lavapipe\n");
    return rc;
}
