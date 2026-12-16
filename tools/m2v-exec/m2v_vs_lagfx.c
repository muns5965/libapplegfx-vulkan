/* Execution comparison of the integer VTMTS consumer (lib c77834ba...): the SPIR-V produced by lagfx (our translator) and the SPIR-V produced by the metal2vulkan CLI from the SAME AIR
 * are run on one Vulkan device (lavapipe) with the SAME inputs, and their output words are compared with each other and with a CPU model.
 *
 * Own code, written against the PUBLIC documents of metal2vulkan (docs/API.md, docs/RESOURCE-ID.md: identity domains, push window, resource IDs) and the metadata JSON / SPIR-V its CLI
 * generated; no metal2vulkan source is copied, linked or read here. The metal2vulkan side needs its calling convention reproduced by the host (physical-storage-buffer base addresses,
 * set 1 image arrays, a 96-byte push block); that convention (push offsets 0 dispatch region, 32/40 buffer slots, 48/56 texture IDs, 64 integer channels, 92 tail) was read off the generated
 * module and the meta JSON, and every value pushed is listed in main().
 *
 * Build: gcc -O1 -o m2v_vs_lagfx m2v_vs_lagfx.c -lvulkan      Run: ./m2v_vs_lagfx <lagfx.spv> <m2v.spv>      (VK_ICD_FILENAMES / VK_LAYER_* as usual; LAGFX_M2V_VALIDATE=1 enables the validation layer)
 * SPDX-License-Identifier: MIT */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define VK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s:%d %s -> %d\n", __FILE__, __LINE__, #x, (int)r_); exit(2); } } while (0)
static VkInstance inst; static VkPhysicalDevice pd; static VkDevice dev; static VkQueue q; static uint32_t qf; static VkCommandPool pool;
static VkPhysicalDeviceMemoryProperties mp;
static unsigned g_valerr;

static VKAPI_ATTR VkBool32 VKAPI_CALL dbg(VkDebugUtilsMessageSeverityFlagBitsEXT s, VkDebugUtilsMessageTypeFlagsEXT t, const VkDebugUtilsMessengerCallbackDataEXT *d, void *u) {
    (void)t; (void)u; if (s & (VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)) { g_valerr++; fprintf(stderr, "VALIDATION ERROR: %.400s\n", d->pMessage); } return VK_FALSE;
}
static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if (bits & (1u << i)) return i;
    exit(3);
}
typedef struct { VkBuffer b; VkDeviceMemory m; void *p; VkDeviceAddress a; VkDeviceSize n; } buf_t;
static buf_t mkbuf(VkDeviceSize n, VkBufferUsageFlags u) {
    buf_t r = { 0 }; r.n = n;
    VkBufferCreateInfo ci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, n, u | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_SHARING_MODE_EXCLUSIVE };
    VK(vkCreateBuffer(dev, &ci, 0, &r.b));
    VkMemoryRequirements rq; vkGetBufferMemoryRequirements(dev, r.b, &rq);
    VkMemoryAllocateFlagsInfo fi = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, 0, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0 };
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &fi, rq.size, memtype(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VK(vkAllocateMemory(dev, &ai, 0, &r.m)); VK(vkBindBufferMemory(dev, r.b, r.m, 0)); VK(vkMapMemory(dev, r.m, 0, VK_WHOLE_SIZE, 0, &r.p));
    VkBufferDeviceAddressInfo da = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, 0, r.b }; r.a = vkGetBufferDeviceAddress(dev, &da);
    memset(r.p, 0, n); return r;
}
typedef struct { VkImage i; VkDeviceMemory m; VkImageView v; } img_t;
static img_t mkimg(VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags u) {
    img_t r = { 0 };
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D, f, { w, h, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, u, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED };
    VK(vkCreateImage(dev, &ci, 0, &r.i));
    VkMemoryRequirements rq; vkGetImageMemoryRequirements(dev, r.i, &rq);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, rq.size, memtype(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VK(vkAllocateMemory(dev, &ai, 0, &r.m)); VK(vkBindImageMemory(dev, r.i, r.m, 0));
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, r.i, VK_IMAGE_VIEW_TYPE_2D, f, { 0, 0, 0, 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VK(vkCreateImageView(dev, &vi, 0, &r.v)); return r;
}
static VkShaderModule load(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(4); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET); uint32_t *w = malloc((size_t)n); if (fread(w, 1, (size_t)n, f) != (size_t)n) exit(4); fclose(f);
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, (size_t)n, w }; VkShaderModule m; VK(vkCreateShaderModule(dev, &ci, 0, &m)); free(w); return m;
}
static void barrier(VkCommandBuffer cb, VkImage im, VkImageLayout a, VkImageLayout b, VkAccessFlags sa, VkAccessFlags da, VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
    VkImageMemoryBarrier br = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, sa, da, a, b, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, ss, ds, 0, 0, 0, 0, 0, 1, &br);
}
static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VkCommandBuffer cb; VK(vkAllocateCommandBuffers(dev, &ai, &cb));
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; VK(vkBeginCommandBuffer(cb, &bi)); return cb;
}
static void submit(VkCommandBuffer cb) { VK(vkEndCommandBuffer(cb)); VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &cb }; VK(vkQueueSubmit(q, 1, &si, 0)); VK(vkQueueWaitIdle(q)); }

#define SW 64
#define SH 16
#define DW 16
#define DH 16
static uint32_t src_word(uint32_t x, uint32_t y) { return (x < SW && y < SH) ? ((3u * x + 1u) & 255u) | (((5u * y + 2u) & 255u) << 8) | (((x + y) & 255u) << 16) | 0xFF000000u : 0u; }

typedef struct { const char *name; float m[6]; uint32_t ox, oy; float ext[4]; } pcase_t;

/* model of the integer consumer (same arithmetic as tests/arm64-compute-intread-uintview-unit.c run_pixels) */
static void model(const pcase_t *c, uint32_t out[DH][DW][4]) {
    for (int y = 0; y < DH; y++) for (int x = 0; x < DW; x++) for (int k = 0; k < 4; k++) out[y][x][k] = 0x5A5A5A5Au;
    for (int gy = 0; gy < 32; gy++) for (int gx = 0; gx < 32; gx++) {
        const float fx = (float)gx * 4.0f, fy = (float)gy * 2.0f;
        const int sx = (int)(fx * c->m[0] + fy * c->m[2] + c->m[4]), sy = (int)(fx * c->m[1] + fy * c->m[3] + c->m[5]);
        for (int r = 0; r < 2; r++) {
            const int dx = (int)(c->ox / 4u) + gx, dy = (int)c->oy + 2 * gy + r;
            if (dx < (int)(uint32_t)c->ext[0] || dx > (int)(uint32_t)c->ext[2] || dy < (int)(uint32_t)c->ext[1] || dy > (int)(uint32_t)c->ext[3]) continue;
            int x0 = sx + (r ? (int)c->m[2] : 0), y0 = sy + (r ? (int)c->m[3] : 0);
            for (int k = 0; k < 4; k++) { int xx = x0 + k * (int)c->m[0], yy = y0 + k * (int)c->m[1]; if (xx < 0) xx = 0; if (yy < 0) yy = 0; out[dy][dx][k] = src_word((uint32_t)xx, (uint32_t)yy); }
        }
    }
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s <lagfx.spv> <m2v.spv>\n", argv[0]); return 1; }
    const int validate = getenv("LAGFX_M2V_VALIDATE") && getenv("LAGFX_M2V_VALIDATE")[0] == '1';
    const char *lay[] = { "VK_LAYER_KHRONOS_validation" }; const char *iext[] = { VK_EXT_DEBUG_UTILS_EXTENSION_NAME };
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "m2v-vs-lagfx", 1, "none", 1, VK_API_VERSION_1_2 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &app, validate ? 1u : 0u, lay, validate ? 1u : 0u, iext };
    VK(vkCreateInstance(&ici, 0, &inst));
    if (validate) { PFN_vkCreateDebugUtilsMessengerEXT f = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(inst, "vkCreateDebugUtilsMessengerEXT");
        VkDebugUtilsMessengerCreateInfoEXT mi = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, 0, 0, VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT, VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT, dbg, 0 };
        VkDebugUtilsMessengerEXT m; if (f) VK(f(inst, &mi, 0, &m)); }
    uint32_t n = 1; VK(vkEnumeratePhysicalDevices(inst, &n, &pd)); if (!n) return 5;
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp); printf("device: %s (Vulkan %u.%u)\n", pp.deviceName, VK_VERSION_MAJOR(pp.apiVersion), VK_VERSION_MINOR(pp.apiVersion));
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES }; f12.bufferDeviceAddress = VK_TRUE; f12.runtimeDescriptorArray = VK_TRUE; f12.descriptorBindingPartiallyBound = VK_TRUE; f12.shaderInt8 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12 }; f2.features.shaderInt64 = VK_TRUE; f2.features.shaderSampledImageArrayDynamicIndexing = VK_TRUE; f2.features.shaderStorageImageArrayDynamicIndexing = VK_TRUE; f2.features.shaderStorageImageWriteWithoutFormat = VK_TRUE; f2.features.shaderStorageImageReadWithoutFormat = VK_TRUE;
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, 0); VkQueueFamilyProperties qp[8]; if (nq > 8) nq = 8; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    for (qf = 0; qf < nq; qf++) if (qp[qf].queueFlags & VK_QUEUE_COMPUTE_BIT) break;
    float prio = 1; VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, qf, 1, &prio };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi };
    VK(vkCreateDevice(pd, &dci, 0, &dev)); vkGetDeviceQueue(dev, qf, 0, &q);
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qf }; VK(vkCreateCommandPool(dev, &pci, 0, &pool));

    /* resources */
    img_t src = mkimg(VK_FORMAT_R32_UINT, SW, SH, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    img_t dst = mkimg(VK_FORMAT_R32G32B32A32_UINT, DW, DH, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    buf_t stg = mkbuf(SW * SH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT), rb = mkbuf(DW * DH * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    buf_t b0 = mkbuf(512, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), b1 = mkbuf(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), b2 = mkbuf(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), b1c = mkbuf(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), b3 = mkbuf(128, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) ((uint32_t *)stg.p)[y * SW + x] = src_word(x, y);
    { VkCommandBuffer cb = begin();
      barrier(cb, src.i, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
      VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { SW, SH, 1 } }; vkCmdCopyBufferToImage(cb, stg.b, src.i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
      barrier(cb, src.i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
      barrier(cb, dst.i, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
      submit(cb); }
    VkSampler smp; { VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO }; si.magFilter = si.minFilter = VK_FILTER_NEAREST; si.maxLod = 1000.0f; VK(vkCreateSampler(dev, &si, 0, &smp)); }

    /* pipeline A: lagfx module, set 0 = tex, simg, 4 storage buffers, sampler */
    VkDescriptorSetLayout la, lb0, lb1; VkPipelineLayout pla, plb; VkPipeline pa, pb;
    { VkDescriptorSetLayoutBinding b[7] = { { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT }, { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT }, { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT }, { 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT },
        { 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT }, { 6, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT } };
      VkDescriptorSetLayoutCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 7, b }; VK(vkCreateDescriptorSetLayout(dev, &ci, 0, &la));
      VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &la }; VK(vkCreatePipelineLayout(dev, &pl, 0, &pla)); }
    /* pipeline B: metal2vulkan module, set 0 empty, set 1 = sampled-image array (binding 0) + storage-image array (binding 1), 64 elements, partially bound; 96-byte push block */
    { VkDescriptorSetLayoutCreateInfo e = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 0, 0 }; VK(vkCreateDescriptorSetLayout(dev, &e, 0, &lb0));
      VkDescriptorSetLayoutBinding b[2] = { { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64, VK_SHADER_STAGE_COMPUTE_BIT }, { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64, VK_SHADER_STAGE_COMPUTE_BIT } };
      VkDescriptorBindingFlags fl[2] = { VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT, VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT };
      VkDescriptorSetLayoutBindingFlagsCreateInfo bf = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, 0, 2, fl };
      VkDescriptorSetLayoutCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &bf, 0, 2, b }; VK(vkCreateDescriptorSetLayout(dev, &ci, 0, &lb1));
      VkDescriptorSetLayout ls[2] = { lb0, lb1 }; VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 96 };
      VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 2, ls, 1, &pr }; VK(vkCreatePipelineLayout(dev, &pl, 0, &plb)); }
    /* specialization: local size 32 x 32 x 1 for both (lagfx ids 0..2; m2v ids 0..2 and 5..7; ids 3 MultiRegion and 4 DeepThreadgroup stay 0) */
    { uint32_t sv[8] = { 32, 32, 1, 0, 0, 32, 32, 1 };
      VkSpecializationMapEntry me[8]; for (uint32_t i = 0; i < 8; i++) me[i] = (VkSpecializationMapEntry){ i, i * 4, 4 };
      VkSpecializationInfo sia = { 3, me, 12, sv }, sib = { 8, me, 32, sv };
      VkShaderModule ma = load(argv[1]), mb = load(argv[2]);
      VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, 0, 0, { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_COMPUTE_BIT, ma, "main", &sia }, pla };
      VK(vkCreateComputePipelines(dev, 0, 1, &ci, 0, &pa));
      ci.stage.module = mb; ci.stage.pSpecializationInfo = &sib; ci.layout = plb; VK(vkCreateComputePipelines(dev, 0, 1, &ci, 0, &pb)); }
    VkDescriptorPool dp; { VkDescriptorPoolSize ps[4] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 80 }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 80 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 2 } };
      VkDescriptorPoolCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 2, 4, ps }; VK(vkCreateDescriptorPool(dev, &ci, 0, &dp)); }
    VkDescriptorSet sa, sb; { VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dp, 1, &la }; VK(vkAllocateDescriptorSets(dev, &ai, &sa)); ai.pSetLayouts = &lb1; VK(vkAllocateDescriptorSets(dev, &ai, &sb)); }
    const uint32_t SRC_IDX = 1, DST_IDX = 2;   /* element 0 of an array is the null element in metal2vulkan's convention; real ones start at 1 */
    { VkDescriptorImageInfo ii_s = { 0, src.v, VK_IMAGE_LAYOUT_GENERAL }, ii_d = { 0, dst.v, VK_IMAGE_LAYOUT_GENERAL }, ii_smp = { smp, 0, 0 };
      VkDescriptorBufferInfo bi[4] = { { b0.b, 0, 512 }, { b1.b, 0, 64 }, { b2.b, 0, 16 }, { b3.b, 0, 128 } };
      VkWriteDescriptorSet w[9] = { 0 };
      w[0] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii_s };
      w[1] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii_d };
      for (int i = 0; i < 4; i++) w[2 + i] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, (uint32_t)(2 + i), 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, &bi[i] };
      w[6] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, 6, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &ii_smp };
      w[7] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sb, 0, SRC_IDX, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii_s };
      w[8] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sb, 1, DST_IDX, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii_d };
      vkUpdateDescriptorSets(dev, 9, w, 0, 0); }

    const pcase_t cases[] = {
        { "identity+offset+extent", { 1, 0, 0, 1, 3, 1 }, 8, 2, { 2, 2, 13, 13 } },
        { "x-step 2", { 2, 0, 0, 1, 0, 0 }, 0, 0, { 0, 0, 7, 15 } },
        { "swapped axes", { 0, 1, 1, 0, 0, 0 }, 0, 0, { 0, 0, 3, 15 } },
        { "fractional scale 1.5 + translation", { 1.5f, 0, 0, 1.5f, 0.7f, 0.9f }, 0, 0, { 0, 0, 5, 7 } },
        { "scale 0.5 (tap step 0)", { 0.5f, 0, 0, 1, 0, 0 }, 0, 0, { 0, 0, 7, 7 } },
        { "negative translation", { 1, 0, 0, 1, -5, -3 }, 0, 0, { 0, 0, 7, 7 } },
        { "x offset 12, y offset 3", { 1, 0, 0, 1, 0, 0 }, 12, 3, { 3, 3, 12, 12 } },
        { "full 16x16 identity", { 1, 0, 0, 1, 0, 0 }, 0, 0, { 0, 0, 15, 15 } },
    };
    int bad_total = 0, ctl_fail = 0, ctl_noinfo = 0; unsigned diff_ab_total = 0;
    for (unsigned ci = 0; ci < sizeof cases / sizeof cases[0]; ci++) {
        const pcase_t *c = &cases[ci]; uint32_t md[DH][DW][4]; model(c, md);
        memset(b0.p, 0, 512); memset(b1.p, 0, 64);
        memcpy((char *)b0.p + 8, &c->ox, 4); memcpy((char *)b0.p + 12, &c->oy, 4); memcpy((char *)b0.p + 32, c->m, 24); memcpy((char *)b1.p + 16, c->ext, 16);
        /* negative control (LAGFX_M2V_CONTROL=1): the m2v run reads a SEPARATE valid 64-byte buffer = B1 with extents 2/3 reduced by one (bytes 16..31 inside the buffer), so
         * the only difference is intended; the CPU model for the changed extents predicts WHICH words differ. */
        const int ctl = getenv("LAGFX_M2V_CONTROL") && getenv("LAGFX_M2V_CONTROL")[0] == '1';
        pcase_t cc2 = *c; uint32_t mc[DH][DW][4]; unsigned pred_diff = 0;
        if (ctl) {
            cc2.ext[2] = c->ext[2] - 1.0f; cc2.ext[3] = c->ext[3] - 1.0f; model(&cc2, mc);
            memcpy(b1c.p, b1.p, 64); memcpy((char *)b1c.p + 16, cc2.ext, 16);
            for (int i = 0; i < DH * DW * 4; i++) pred_diff += ((uint32_t *)md)[i] != ((uint32_t *)mc)[i];
        }
        uint32_t out[2][DH * DW * 4];
        for (int which = 0; which < 2; which++) {
            VkCommandBuffer cb = begin();
            VkClearColorValue cc; for (int k = 0; k < 4; k++) cc.uint32[k] = 0x5A5A5A5Au; VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cb, dst.i, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &sr);
            barrier(cb, dst.i, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            if (which == 0) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pa); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pla, 0, 1, &sa, 0, 0); }
            else {
                /* push block (96 bytes), every field written here:
                 *   0..15  dispatch region element 0: first threadgroup xyz = 0 0 0, w = packed threadgroup size (MultiRegion = 0 so the specialised local size is used)   16..31 element 1: grid in threads (unused by this kernel)
                 *   32 buffer slot 0 base (u64) = device address of B0 - 2^31     40 buffer slot 1 base = address of B1 - 2^31
                 *   48 texture slot 0 resource ID (u64) = element index SRC_IDX | word << 32 (word 0)     56 texture slot 1 ID = DST_IDX     64 integer channel widths word (0 = no saturation: 32-bit channels)     92 tail word 0 */
                uint8_t pc[96] = { 0 }; uint32_t reg[8] = { 0, 0, 0, (31u) | (31u << 10) | (0u << 20), 32, 32, 1, 0 }; memcpy(pc, reg, 32);
                uint64_t a0 = b0.a - 0x80000000ull, a1 = (ctl ? b1c.a : b1.a) - 0x80000000ull, t0 = SRC_IDX, t1 = DST_IDX; memcpy(pc + 32, &a0, 8); memcpy(pc + 40, &a1, 8); memcpy(pc + 48, &t0, 8); memcpy(pc + 56, &t1, 8);
                vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pb); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, plb, 1, 1, &sb, 0, 0);
                vkCmdPushConstants(cb, plb, VK_SHADER_STAGE_COMPUTE_BIT, 0, 96, pc);
            }
            vkCmdDispatch(cb, 1, 1, 1);
            barrier(cb, dst.i, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { DW, DH, 1 } }; vkCmdCopyImageToBuffer(cb, dst.i, VK_IMAGE_LAYOUT_GENERAL, rb.b, 1, &bc);
            submit(cb); memcpy(out[which], rb.p, sizeof out[which]);
        }
        if (ctl) {   /* control verdict: m2v must equal the CPU model for the REDUCED extents, lagfx the model for the original ones; the differing word set must be exactly the predicted one */
            unsigned dm = 0, dl = 0, dset = 0, dpos = 0;
            for (int i = 0; i < DH * DW * 4; i++) { const uint32_t a = ((uint32_t *)md)[i], b = ((uint32_t *)mc)[i]; dl += out[0][i] != a; dm += out[1][i] != b; dset += out[0][i] != out[1][i]; dpos += (out[0][i] != out[1][i]) != (a != b); }
            printf("case %-36s CONTROL predicted differing words %3u | actual lagfx!=m2v %3u  position mismatches %u  lagfx!=model(orig) %u  m2v!=model(reduced) %u%s\n", c->name, pred_diff, dset, dpos, dl, dm, pred_diff ? "" : "  (uninformative case: reduction changes nothing)");
            if (pred_diff && (dset != pred_diff || dpos || dl || dm)) ctl_fail++;
            if (!pred_diff) ctl_noinfo++;
            continue;
        }
        unsigned dab = 0, dam = 0, dbm = 0, wa = 0, wb = 0;
        for (int i = 0; i < DH * DW * 4; i++) { const uint32_t m = ((uint32_t *)md)[i]; dab += out[0][i] != out[1][i]; dam += out[0][i] != m; dbm += out[1][i] != m; wa += out[0][i] != 0x5A5A5A5Au; wb += out[1][i] != 0x5A5A5A5Au; }
        printf("case %-36s words written: lagfx %3u m2v %3u | lagfx!=m2v %3u  lagfx!=model %3u  m2v!=model %3u\n", c->name, wa, wb, dab, dam, dbm);
        if (dab || dam || dbm) { for (int i = 0; i < DH * DW * 4; i++) if (out[0][i] != out[1][i] || out[1][i] != ((uint32_t *)md)[i]) { printf("   first diff word %d (texel x=%d y=%d k=%d): lagfx %08x m2v %08x model %08x\n", i, (i / 4) % DW, (i / 4) / DW, i % 4, out[0][i], out[1][i], ((uint32_t *)md)[i]); break; } }
        bad_total += dam + dbm; diff_ab_total += dab;
    }
    printf("validation errors: %u\n", g_valerr);
    if (getenv("LAGFX_M2V_CONTROL") && getenv("LAGFX_M2V_CONTROL")[0] == '1') { printf("CONTROL: %s (%d cases failed the prediction, %d uninformative)\n", (ctl_fail || g_valerr) ? "FAIL" : "PASS", ctl_fail, ctl_noinfo); return (ctl_fail || g_valerr) ? 1 : 0; }
    printf("%s: %u words differ between lagfx and metal2vulkan output, %d words differ from the model\n", (diff_ab_total || bad_total || g_valerr) ? "DIFFERENCES" : "MATCH", diff_ab_total, bad_total);
    return (diff_ab_total || bad_total || g_valerr) ? 1 : 0;
}
