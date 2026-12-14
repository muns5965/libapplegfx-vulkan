/* Struct-returning helpers EXECUTED on a Vulkan 1.3 device (lavapipe): every thread calls the helper(s) of a hand-written AIR kernel (tests/fixtures/struct_ret_*.air.bc, NOT Apple output)
 * and stores the returned struct's members (<4 x float>, 2 x <2 x float>, 2 x float) to a device buffer; each value is compared with an INDEPENDENT expectation written here from the
 * fixture's arithmetic (not from the translator): v4 = (t, t+1, 2t, 7); a = (t/2, t+3); b = (t-1, 4); s3 = t*t; s4 = t+0.25 (fixtures named / anon); the chain fixture scales every member
 * by 2 through a helper that takes the struct BY VALUE. Negative control: the unsupported-struct fixture (pointer member) stores a translator-generated undef: the test only checks that
 * it does NOT equal the real value for all threads is NOT asserted (an undef has no defined value); it checks the accounting instead (air2spv-struct-ret-unit). Scope: host lavapipe;
 * Metal / Adreno correctness NOT verified. Exit 77 (skip) without a Vulkan 1.3 device. Mutation: LAGFX_TEST_MUTATION=1..4 (see air2spv-struct-ret-unit.c; 1 = values differ, 2 / 3 = the driver rejects the module, the test then prints spirv-val's reason, 4 = translate fails) must make it fail; tests/mutation-expect.sh checks the message per mutation.
 * SPDX-License-Identifier: MIT */
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "air2spv/spv_reflect.h"
#include "air/bitcode_reader.h"

#include <vulkan/vulkan.h>
#include <math.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

#define SKIP(...) do { printf("SKIP: "); printf(__VA_ARGS__); printf("\n"); return 77; } while (0)
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)
#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { printf("FAIL %s:%d: %s = %d\n", __FILE__, __LINE__, #call, (int)r_); return 1; } } while (0)
extern int lagfx_air2spv_test_helper_struct_mode;

typedef struct { VkBuffer b; VkDeviceMemory m; uint32_t *p; } buf_t;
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
    VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    VK(vkCreateBuffer(g_dev, &ci, NULL, &o->b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, o->b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
        .memoryTypeIndex = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VK(vkAllocateMemory(g_dev, &ai, NULL, &o->m)); VK(vkBindBufferMemory(g_dev, o->b, o->m, 0));
    void *p; VK(vkMapMemory(g_dev, o->m, 0, VK_WHOLE_SIZE, 0, &p)); o->p = p;
    memset(p, 0, (size_t)n);
    return 0;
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

/* The driver only reports VK_ERROR_UNKNOWN for a rejected module. To tell the mutations that produce an invalid module apart (and to make the failure message say WHY), write the module to a
 * temporary file and let spirv-val (when installed) print the reason; the result is part of the FAIL output that the mutation harness matches on. */
static void spv_explain_rejection(const uint8_t *spv, size_t n) {
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) { printf("  (spirv-val not installed: no explanation)\n"); return; }
    char path[] = "/tmp/lagfx-struct-ret-vk-XXXXXX"; int fd = mkstemp(path); if (fd < 0) return;
    FILE *f = fdopen(fd, "wb"); if (!f) { close(fd); return; }
    fwrite(spv, 1, n, f); fclose(f);
    char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s >%s.log 2>&1; r=$?; sed 's/^/  spirv-val: /' %s.log; rm -f %s.log; exit $r", path, path, path, path);
    int rc = system(cmd); if (rc == 0) printf("  spirv-val: module is VALID (rejection is not a validation failure)\n");
    unlink(path);
}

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
    VkPipeline pipe; VkResult pr_ = vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe);
    if (pr_ != VK_SUCCESS) { spv_explain_rejection(spv, spv_n); printf("FAIL %s:%d: vkCreateComputePipelines = %d (driver rejected the translated module)\n", __FILE__, __LINE__, (int)pr_); return 1; }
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

#define NT 64u
static void expect(int chain, uint32_t t, float e[10]) {
    float f = (float)t, k = chain ? 2.0f : 1.0f;
    e[0] = f * k; e[1] = (f + 1.0f) * k; e[2] = 2.0f * f * k; e[3] = 7.0f * k;
    e[4] = f * 0.5f * k; e[5] = (f + 3.0f) * k; e[6] = (f - 1.0f) * k; e[7] = 4.0f * k;
    e[8] = f * f * k; e[9] = (f + 0.25f) * k;
}
static int run_fixture(const char *fx, int chain) {
    size_t an = 0; uint8_t *air = slurp(fx, &an); CHECK(air, "fixture %s", fx);
    lagfx_air_module_t *m = NULL; CHECK(lagfx_air_module_open(air, an, &m) == LAGFX_OK && m, "%s: open", fx);
    uint8_t *spv = NULL; size_t sn = 0; CHECK(lagfx_air2spv_translate_module(m, &spv, &sn) == LAGFX_OK && spv, "%s: translate", fx);
    buf_t o; if (mkbuf(&o, NT * 12 * 4)) return 1;
    float *of = (float *)(void *)o.p; for (uint32_t i = 0; i < NT * 12; i++) of[i] = -12345.0f;
    buf_t bufs[1] = { o };
    if (run_kernel(spv, sn, bufs, 1, NT / 32u, 32u)) return 1;
    int bad = 0;
    for (uint32_t t = 0; t < NT; t++) {
        float e[10]; expect(chain, t, e);
        for (int k = 0; k < 10; k++) {
            float g = of[t * 12 + (uint32_t)k];
            if (!(fabsf(g - e[k]) <= 1e-5f * fmaxf(1.0f, fabsf(e[k])))) { if (bad < 6) printf("  %s: t=%u member-float %d = %g, expected %g\n", fx, t, k, g, e[k]); bad++; }
        }
    }
    CHECK(bad == 0, "%s: %d of %u float values differ from the independent expectation", fx, bad, NT * 10);
    printf("PASS %s: %u threads x 10 floats equal the independent expectation (lavapipe)\n", fx, NT);
    free(spv); lagfx_air_module_free(m); free(air);
    return 0;
}

/* struct-array buffer forwarded to a helper: element t gets out = (a[h] + v[h].x + v[h].y) with h = t >> 1; the input of element e is a = e + 1, v = (2e, 3e) => expected 6h + 1. */
static int run_arrayidx(void) {
    const char *fx = "struct_ret_arrayidx.air.bc";
    size_t an = 0; uint8_t *air = slurp(fx, &an); CHECK(air, "fixture %s", fx);
    lagfx_air_module_t *m = NULL; CHECK(lagfx_air_module_open(air, an, &m) == LAGFX_OK && m, "%s: open", fx);
    uint8_t *spv = NULL; size_t sn = 0; CHECK(lagfx_air2spv_translate_module(m, &spv, &sn) == LAGFX_OK && spv, "%s: translate", fx);
    buf_t b; if (mkbuf(&b, NT * 24)) return 1;
    float *f = (float *)(void *)b.p;
    for (uint32_t e = 0; e < NT; e++) { f[e * 6 + 0] = (float)(e + 1); f[e * 6 + 2] = 2.0f * (float)e; f[e * 6 + 3] = 3.0f * (float)e; f[e * 6 + 4] = -1.0f; f[e * 6 + 5] = -12345.0f; }
    buf_t bufs[1] = { b };
    if (run_kernel(spv, sn, bufs, 1, NT / 32u, 32u)) return 1;
    int bad = 0;
    for (uint32_t t = 0; t < NT; t++) { float e = 6.0f * (float)(t >> 1) + 1.0f; if (fabsf(f[t * 6 + 5] - e) > 1e-4f) { if (bad < 4) printf("  %s: out[%u] = %g expected %g\n", fx, t, f[t * 6 + 5], e); bad++; } }
    CHECK(bad == 0, "%s: %d of %u outputs differ", fx, bad, NT);
    printf("PASS %s: %u elements equal the independent expectation (lavapipe)\n", fx, NT);
    free(spv); lagfx_air_module_free(m); free(air);
    return 0;
}

int main(void) {
    const char *mu = getenv("LAGFX_TEST_MUTATION"); if (mu) lagfx_air2spv_test_helper_struct_mode = atoi(mu);
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "air2spv-struct-ret-lavapipe", .apiVersion = VK_API_VERSION_1_3 };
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
    VkPhysicalDeviceVulkan12Features e12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .shaderInt8 = VK_TRUE };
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
    rc |= run_fixture("struct_ret_named.air.bc", 0);
    rc |= run_fixture("struct_ret_anon.air.bc", 0);
    rc |= run_fixture("struct_ret_chain.air.bc", 1);
    rc |= run_arrayidx();
    if (!rc) printf("PASS air2spv-struct-ret-lavapipe\n");
    return rc;
}
