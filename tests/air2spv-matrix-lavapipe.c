#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "air2spv/spv_reflect.h"
#include "air/bitcode_reader.h"

#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SKIP(...) do { printf("SKIP: "); printf(__VA_ARGS__); printf("\n"); return 77; } while (0)
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)
#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { printf("FAIL %s:%d: %s = %d\n", __FILE__, __LINE__, #call, (int)r_); return 1; } } while (0)

static VkPhysicalDevice g_pd; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf; static uint32_t g_have_caps; static int g_run_f32, g_run_f32_shared;

static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return ~0u;
}
typedef struct { VkBuffer b; VkDeviceMemory m; uint32_t *p; } buf_t;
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


/* Run a compute kernel `spv` with `nb` storage buffers (bufs[i] bound to the i-th reflected STORAGE_BUFFER binding, i.e. the AIR argument order), `groups` workgroups of `local`. */
static int run_kernel(const uint8_t *spv, size_t spv_n, buf_t *bufs, uint32_t nb, uint32_t groups, uint32_t local) {
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = spv_n, .pCode = (const uint32_t *)(const void *)spv };
    VkShaderModule sm; VK(vkCreateShaderModule(g_dev, &smi, NULL, &sm));
    lagfx_spv_binding_t rf[8]; size_t nrf = lagfx_spv_reflect_bindings(spv, spv_n, rf, 8);
    uint32_t bind[8]; uint32_t nsb = 0;
    for (size_t i = 0; i < nrf && i < 8; i++) if (rf[i].kind == LAGFX_SPV_BINDING_STORAGE_BUFFER) bind[nsb++] = rf[i].binding;
    if (nsb < nb) nb = nsb; if (nsb > nb) { printf(" NB_MISMATCH %u\n", nsb); return 1; }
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
static int translate_file(const char *path, uint8_t **spv, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return 1; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)sz); if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); return 1; } fclose(f);
    lagfx_air_module_t *m = NULL;
    if (lagfx_air_module_open(b, (size_t)sz, &m) != LAGFX_OK) return 2;
    if (lagfx_air2spv_translate_module(m, spv, n) != LAGFX_OK) return 3;
    return 0;
}

/* Executes every matrix_<family> fixture (tests/fixtures/gen-matrix-probes.py --family) on a Vulkan device (lavapipe) and compares the 64 output words with
 * tests/fixtures/matrix_golden.txt, which was produced by compiling the SAME LLVM IR with clang for the host CPU (an LLVM oracle independent of this translator).
 * Per-thread inputs: tid + k style values built inside the kernel; the scratch buffer c is initialised as in gen-matrix-probes.py. Skips (77) without a device. */
int main(void) {
    char path[512]; snprintf(path, sizeof path, "%s/fixtures/matrix_golden.txt", SRCDIR);
    FILE *gf = fopen(path, "r"); CHECK(gf, "cannot open %s", path);
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "matrix", .apiVersion = VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst; if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) SKIP("no instance");
    uint32_t nd = 0; vkEnumeratePhysicalDevices(inst, &nd, NULL); if (!nd) SKIP("no device");
    VkPhysicalDevice *pds = malloc(nd * sizeof *pds); vkEnumeratePhysicalDevices(inst, &nd, pds);
    g_pd = pds[0];
    for (uint32_t i = 0; i < nd; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { g_pd = pds[i]; break; } }
    VkPhysicalDeviceVulkan12Features e12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .shaderBufferInt64Atomics = 1, .shaderSharedInt64Atomics = 1, .shaderFloat16 = 1, .shaderInt8 = 1, .storageBuffer8BitAccess = 1, .uniformAndStorageBuffer8BitAccess = 1, .vulkanMemoryModel = 0 };
    VkPhysicalDeviceVulkan11Features e11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .storageBuffer16BitAccess = 1, .uniformAndStorageBuffer16BitAccess = 1, .pNext = &e12 };
    VkPhysicalDeviceFeatures2 e2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &e11, .features = { .shaderInt64 = 1, .shaderInt16 = 1, .shaderFloat64 = 1 } };
    float prio = 1.0f; g_qf = 0;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &e2, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
    VK(vkCreateDevice(g_pd, &dci, NULL, &g_dev)); vkGetDeviceQueue(g_dev, 0, 0, &g_q);
    char *line = malloc(1 << 16); unsigned ran = 0, bad = 0;
    while (fgets(line, 1 << 16, gf)) {
        char stem[200]; int off = 0;
        if (sscanf(line, "%199s%n", stem, &off) != 1) continue;
        unsigned want[64]; const char *p = line + off; int ok = 1;
        for (int i = 0; i < 64; i++) { char *e; want[i] = (unsigned)strtoul(p, &e, 16); if (e == p) { ok = 0; break; } p = e; }
        CHECK(ok, "%s: malformed golden line", stem);
        char fx[600]; snprintf(fx, sizeof fx, "%s/fixtures/%s.air.bc", SRCDIR, stem);
        uint8_t *spv = NULL; size_t sn = 0;
        int rc = translate_file(fx, &spv, &sn);
        if (rc) { printf("FAIL: %s: translation failed (%d)\n", stem, rc); bad++; continue; }
        buf_t o, c; mkbuf(&o, 64 * 4); mkbuf(&c, 4096);
        for (uint32_t i = 0; i < 1024; i++) c.p[i] = (i & 1) ? i + 1 : 1000 + i;
        buf_t bufs[2] = { o, c };
        if (run_kernel(spv, sn, bufs, 2, 1, 64)) { printf("FAIL: %s: run failed\n", stem); bad++; continue; }
        ran++;
        for (int i = 0; i < 64; i++) if (o.p[i] != want[i]) { printf("FAIL: %s: word %d = %x, host LLVM oracle = %x\n", stem, i, o.p[i], want[i]); bad++; break; }
    }
    CHECK(ran >= 20, "only %u fixtures ran", ran);
    if (bad) return 1;
    printf("PASS: %u matrix fixtures (LLVM instructions, atomics on function storage, i64 atomics, overflow / saturating intrinsics) equal the host LLVM oracle on the Vulkan device\n", ran);
    return 0;
}
