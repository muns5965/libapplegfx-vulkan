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
static img_t mkimg2(VkFormat f, VkFormat vf, VkImageCreateFlags fl, uint32_t w, uint32_t h, VkImageUsageFlags u, VkImageUsageFlags viewusage) {
    img_t r = { 0 };
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, fl, VK_IMAGE_TYPE_2D, f, { w, h, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, u, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED };
    VK(vkCreateImage(dev, &ci, 0, &r.i));
    VkMemoryRequirements rq; vkGetImageMemoryRequirements(dev, r.i, &rq);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, rq.size, memtype(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VK(vkAllocateMemory(dev, &ai, 0, &r.m)); VK(vkBindImageMemory(dev, r.i, r.m, 0));
    VkImageViewUsageCreateInfo vu = { VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, 0, viewusage };
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, viewusage ? &vu : 0, 0, r.i, VK_IMAGE_VIEW_TYPE_2D, vf, { 0, 0, 0, 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VK(vkCreateImageView(dev, &vi, 0, &r.v)); return r;
}
static img_t mkimg(VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags u) { return mkimg2(f, f, 0, w, h, u, 0); }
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

#define SW 512
#define SH 512   /* source: up to 512x512 R32 words (4x8 groups, identity) */
#define DW 128
#define DH 512   /* destination: up to 128x512 RGBA32_UINT texels = 512x512 pixels */
#define SRC_IDX 1
#define DST_IDX 2
static int g_pat_color = 0;   /* LAGFX_M2V_PATTERN=color: the old 8-bit-per-channel pattern (repeats every 256 px in x and y); default coord: unique per (x,y) in 512x512 */
static uint32_t src_word(uint32_t x, uint32_t y) {
    if (x >= SW || y >= SH) return 0u;
    if (g_pat_color) return ((3u * x + 1u) & 255u) | (((5u * y + 2u) & 255u) << 8) | (((x + y) & 255u) << 16) | 0xFF000000u;
    return 0xFF000000u | (y << 9) | x;
}

static unsigned g_oob_reads;   /* model reads with x>=SW or y>=SH: the SPIR-V of both translators has only a LOWER clamp (SMax), so these depend on Vulkan out-of-bounds image read behaviour */
typedef struct { const char *name; float m[6]; uint32_t ox, oy; float ext[4]; uint32_t gx, gy; } pcase_t;   /* gx,gy = dispatched 32x32 workgroups */

/* CPU model of the integer consumer (same arithmetic as tests/arm64-compute-intread-uintview-unit.c run_pixels), applied IN PLACE on the destination words;
 * writes[] counts how often each texel word set is written by this step (duplicate-write detection inside one dispatch). */
static void model_apply(const pcase_t *c, uint32_t *out, uint8_t *writes) {
    for (uint32_t ty = 0; ty < 32 * c->gy; ty++) for (uint32_t tx = 0; tx < 32 * c->gx; tx++) {
        const float fx = (float)tx * 4.0f, fy = (float)ty * 2.0f;
        const int sx = (int)(fx * c->m[0] + fy * c->m[2] + c->m[4]), sy = (int)(fx * c->m[1] + fy * c->m[3] + c->m[5]);
        for (int r = 0; r < 2; r++) {
            const int dx = (int)(c->ox / 4u) + (int)tx, dy = (int)c->oy + 2 * (int)ty + r;
            if (dx < (int)(uint32_t)c->ext[0] || dx > (int)(uint32_t)c->ext[2] || dy < (int)(uint32_t)c->ext[1] || dy > (int)(uint32_t)c->ext[3]) continue;
            if (dx >= DW || dy >= DH) { fprintf(stderr, "model: destination (%d,%d) outside the %dx%d image: case is invalid\n", dx, dy, DW, DH); exit(9); }
            int x0 = sx + (r ? (int)c->m[2] : 0), y0 = sy + (r ? (int)c->m[3] : 0);
            for (int k = 0; k < 4; k++) { int xx = x0 + k * (int)c->m[0], yy = y0 + k * (int)c->m[1]; if (xx < 0) xx = 0; if (yy < 0) yy = 0; if (xx >= SW || yy >= SH) g_oob_reads++; out[((size_t)dy * DW + dx) * 4 + k] = src_word((uint32_t)xx, (uint32_t)yy); }
            if (writes && writes[(size_t)dy * DW + dx] < 255) writes[(size_t)dy * DW + dx]++;
        }
    }
}
typedef struct { const char *name; unsigned nstep; pcase_t st[2]; int expect_overlap; long expect_oob; } scen_t;   /* expect_oob: model reads beyond the source that this scenario is DEFINED to make (0 for every counted scenario, >0 only for the declared INFO scenario) */   /* expect_overlap: texels written by BOTH steps (-1: single step) */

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
    /* LAGFX_M2V_MIRROR=1: the source is a B8G8R8A8_UNORM image (mutable format) read through an R32_UINT VIEW, as the product's fmt 53 path does; default = a plain R32_UINT image */
    g_pat_color = getenv("LAGFX_M2V_PATTERN") && !strcmp(getenv("LAGFX_M2V_PATTERN"), "color");
    const int mirror = getenv("LAGFX_M2V_MIRROR") && getenv("LAGFX_M2V_MIRROR")[0] == '1';
    img_t src = mirror ? mkimg2(VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R32_UINT, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, SW, SH, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_USAGE_SAMPLED_BIT)
                       : mkimg(VK_FORMAT_R32_UINT, SW, SH, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    printf("source image: %s\n", mirror ? "B8G8R8A8_UNORM mirror + R32_UINT view" : "plain R32_UINT");
    img_t dst = mkimg(VK_FORMAT_R32G32B32A32_UINT, DW, DH, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    buf_t stg = mkbuf(SW * SH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT), rb = mkbuf(DW * DH * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    buf_t b0 = mkbuf(512, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), b1 = mkbuf(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), b2 = mkbuf(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), b1c = mkbuf(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), b0c = mkbuf(512, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), b3 = mkbuf(128, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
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
    /* SRC_IDX / DST_IDX: element 0 of an array is the null element in metal2vulkan's convention; real ones start at 1 */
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

#define IDM { 1, 0, 0, 1, 0, 0 }
    /* scenarios: 1 or 2 dispatches each; dst texel extents are inclusive. Tile geometry follows the 3840x2160 split: 512x512 full tile = 4x8 groups, right 256x512 = 2x8,
     * bottom 512x112 = 4x2 (112 rows valid, 16 rows of the last groups must stay unwritten), corner 256x112 = 2x2. */
    const scen_t scen[] = {
        { "small 1x1: identity+offset+extent", 1, { { "", { 1, 0, 0, 1, 3, 1 }, 8, 2, { 2, 2, 13, 13 }, 1, 1 } }, -1 , 0 },
        { "small 1x1: x-step 2", 1, { { "", { 2, 0, 0, 1, 0, 0 }, 0, 0, { 0, 0, 7, 15 }, 1, 1 } }, -1 , 0 },
        { "small 1x1: swapped axes", 1, { { "", { 0, 1, 1, 0, 0, 0 }, 0, 0, { 0, 0, 3, 15 }, 1, 1 } }, -1 , 0 },
        { "small 1x1: fractional scale 1.5 + translation", 1, { { "", { 1.5f, 0, 0, 1.5f, 2, 1 }, 0, 0, { 0, 0, 9, 9 }, 1, 1 } }, -1 , 0 },
        { "small 1x1: scale 0.5 (tap step 0)", 1, { { "", { 0.5f, 0, 0, 1, 0, 0 }, 0, 0, { 0, 0, 7, 7 }, 1, 1 } }, -1 , 0 },
        { "small 1x1: negative translation", 1, { { "", { 1, 0, 0, 1, -5, -3 }, 0, 0, { 0, 0, 7, 7 }, 1, 1 } }, -1 , 0 },
        { "small 1x1: x offset 12, y offset 3", 1, { { "", { 1, 0, 0, 1, 0, 0 }, 12, 3, { 3, 3, 12, 12 }, 1, 1 } }, -1 , 0 },
        { "small 1x1: full 32x64 identity", 1, { { "", IDM, 0, 0, { 0, 0, 31, 63 }, 1, 1 } }, -1 , 0 },
        { "full tile 4x8 (512x512 px -> 128x512 texels)", 1, { { "", IDM, 0, 0, { 0, 0, 127, 511 }, 4, 8 } }, -1 , 0 },
        { "right tile 2x8 (256x512 px -> 64x512 texels)", 1, { { "", IDM, 0, 0, { 0, 0, 63, 511 }, 2, 8 } }, -1 , 0 },
        { "bottom tile 4x2, 112 valid rows (16 rows unwritten)", 1, { { "", IDM, 0, 0, { 0, 0, 127, 111 }, 4, 2 } }, -1 , 0 },
        { "corner tile 2x2, 256x112 (64x112 texels)", 1, { { "", IDM, 0, 0, { 0, 0, 63, 111 }, 2, 2 } }, -1 , 0 },
        { "4x8 with offset + translation + partial extents", 1, { { "", { 1, 0, 0, 1, 5, 7 }, 16, 3, { 16, 3, 100, 400 }, 4, 8 } }, -1 , 0 },
        { "4x8 large negative translation (explicit lower clamp, in range)", 1, { { "", { 1, 0, 0, 1, -300, -200 }, 0, 0, { 0, 0, 127, 511 }, 4, 8 } }, -1 , 0 },
        /* upper out-of-range reads: both SPIR-V modules have only a lower clamp, so the result depends on Vulkan out-of-bounds read behaviour; reported as INFO, not counted */
        { "4x8 swapped axes + x-step 2 (reads beyond 512: INFO)", 1, { { "", { 0, 2, 1, 0, 1, 0 }, 0, 0, { 0, 0, 127, 300 }, 4, 8 } }, -1 , 77056 },
        /* consecutive dispatches into the same destination with B0/B1 rewritten between them (left half, then right half shifted by 64 texels / 256 source words) */
        { "sequence: left 64 cols then right 64 cols (B0/B1 rewritten)", 2, { { "", IDM, 0, 0, { 0, 0, 63, 511 }, 2, 8 }, { "", { 1, 0, 0, 1, 256, 0 }, 256, 0, { 64, 0, 127, 511 }, 2, 8 } }, 0 , 0 },
        /* a later dispatch with different extents overwrites part of an earlier one: result must follow the program order; overlap = 64 x 112 texels */
        { "sequence: full 4x8 then 2x2 overwrite with other translation", 2, { { "", IDM, 0, 0, { 0, 0, 127, 511 }, 4, 8 }, { "", { 1, 0, 0, 1, 40, 20 }, 0, 0, { 0, 0, 63, 111 }, 2, 2 } }, 64 * 112 , 0 },
    };
    /* LAGFX_M2V_CONTROL: unset = normal run. Negative controls perturb ONLY the m2v run's constants (valid separate copies of B0 / B1) and the CPU model predicts the difference:
     *   1 or all = extents 2/3 reduced by one on every step; first / last = only that step; shift = source translation x 256 -> 0 on every step that has it. */
    const char *cm = getenv("LAGFX_M2V_CONTROL"); const int ctl = cm && cm[0];
    const int m_all = ctl && (!strcmp(cm, "1") || !strcmp(cm, "all")), m_first = ctl && !strcmp(cm, "first"), m_last = ctl && !strcmp(cm, "last"), m_shift = ctl && !strcmp(cm, "shift");
    if (ctl && !(m_all || m_first || m_last || m_shift)) { fprintf(stderr, "unknown LAGFX_M2V_CONTROL=%s (1|all|first|last|shift)\n", cm); return 2; }
    if (ctl) printf("control mode: %s\n", m_shift ? "shift (source x translation 256 -> 0)" : m_first ? "extents, first step only" : m_last ? "extents, last step only" : "extents, all steps");
    const size_t NW = (size_t)DW * DH * 4;
    uint32_t *md = malloc(NW * 4), *mc = malloc(NW * 4), *out[2] = { malloc(NW * 4), malloc(NW * 4) }; uint8_t *wr[2] = { malloc((size_t)DW * DH), malloc((size_t)DW * DH) };
    int n_counted = 0, oob_bad = 0, bad_total = 0, ctl_fail = 0, ctl_noinfo = 0, ctl_valid = 0, dup_total = 0, ovl_bad = 0, n_info = 0; unsigned diff_ab_total = 0;
    for (unsigned si = 0; si < sizeof scen / sizeof scen[0]; si++) {
        const scen_t *sc = &scen[si];
        for (size_t i = 0; i < NW; i++) md[i] = 0x5A5A5A5Au;
        g_oob_reads = 0; unsigned dup_in = 0, ovl = 0;
        for (unsigned k = 0; k < sc->nstep; k++) { memset(wr[k], 0, (size_t)DW * DH); model_apply(&sc->st[k], md, wr[k]); }
        const int info = sc->expect_oob > 0;   /* INFO only when the scenario DECLARES it; an unexpected out-of-range read in any other scenario is a FAIL */
        const int oob_wrong = (long)g_oob_reads != sc->expect_oob;
        for (size_t i = 0; i < (size_t)DW * DH; i++) { for (unsigned k = 0; k < sc->nstep; k++) dup_in += wr[k][i] > 1; if (sc->nstep == 2) ovl += wr[0][i] && wr[1][i]; }
        int pert[2] = { 0, 0 };
        for (unsigned k = 0; k < sc->nstep; k++) pert[k] = m_all || (m_first && k == 0) || (m_last && k == sc->nstep - 1) || (m_shift && sc->st[k].m[4] == 256.0f);
        unsigned pred_diff = 0;
        if (ctl) {
            for (size_t i = 0; i < NW; i++) mc[i] = 0x5A5A5A5Au;
            for (unsigned k = 0; k < sc->nstep; k++) { pcase_t c2 = sc->st[k]; if (pert[k]) { if (m_shift) c2.m[4] = 0; else { c2.ext[2] -= 1.0f; c2.ext[3] -= 1.0f; } } model_apply(&c2, mc, 0); }
            for (size_t i = 0; i < NW; i++) pred_diff += md[i] != mc[i];
        }
        for (int which = 0; which < 2; which++) {
            VkCommandBuffer cb = begin();
            VkClearColorValue cc; for (int k = 0; k < 4; k++) cc.uint32[k] = 0x5A5A5A5Au; VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cb, dst.i, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &sr);
            barrier(cb, dst.i, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
            submit(cb);
            for (unsigned k = 0; k < sc->nstep; k++) {
                const pcase_t *c = &sc->st[k];
                memset(b0.p, 0, 512); memset(b1.p, 0, 64);
                memcpy((char *)b0.p + 8, &c->ox, 4); memcpy((char *)b0.p + 12, &c->oy, 4); memcpy((char *)b0.p + 32, c->m, 24); memcpy((char *)b1.p + 16, c->ext, 16);
                if (ctl && pert[k]) {   /* valid separate copies, intended difference only */
                    memcpy(b0c.p, b0.p, 512); memcpy(b1c.p, b1.p, 64);
                    if (m_shift) { float m4 = 0.0f; memcpy((char *)b0c.p + 32 + 16, &m4, 4); } else { float e2[4]; memcpy(e2, c->ext, 16); e2[2] -= 1.0f; e2[3] -= 1.0f; memcpy((char *)b1c.p + 16, e2, 16); }
                }
                cb = begin();
                if (which == 0) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pa); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pla, 0, 1, &sa, 0, 0); }
                else {
                    /* push block (96 bytes): 0..15 dispatch region element 0 (first threadgroup 0 0 0, w = packed size-1, 10 bits each), 16..31 element 1 = grid in threads (unused by this kernel);
                     * 32/40 buffer slot 0/1 base = device address - 2^31; 48/56 texture IDs (index | word<<32); 64 integer channel word 0; 92 tail 0 */
                    uint8_t pc[96] = { 0 }; uint32_t reg[8] = { 0, 0, 0, (31u) | (31u << 10) | (0u << 20), 32 * c->gx, 32 * c->gy, 1, 0 }; memcpy(pc, reg, 32);
                    const int p = ctl && pert[k];
                    uint64_t a0 = ((p && m_shift) ? b0c.a : b0.a) - 0x80000000ull, a1 = ((p && !m_shift) ? b1c.a : b1.a) - 0x80000000ull, t0 = SRC_IDX, t1 = DST_IDX; memcpy(pc + 32, &a0, 8); memcpy(pc + 40, &a1, 8); memcpy(pc + 48, &t0, 8); memcpy(pc + 56, &t1, 8);
                    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pb); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, plb, 1, 1, &sb, 0, 0);
                    vkCmdPushConstants(cb, plb, VK_SHADER_STAGE_COMPUTE_BIT, 0, 96, pc);
                }
                vkCmdDispatch(cb, c->gx, c->gy, 1);
                submit(cb);
            }
            cb = begin();
            barrier(cb, dst.i, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { DW, DH, 1 } }; vkCmdCopyImageToBuffer(cb, dst.i, VK_IMAGE_LAYOUT_GENERAL, rb.b, 1, &bc);
            submit(cb); memcpy(out[which], rb.p, NW * 4);
        }
        if (oob_wrong) { oob_bad++; printf("%-66s OOB MISMATCH: model reads beyond the source = %u, scenario declares %ld\n", sc->name, g_oob_reads, sc->expect_oob); }
        if (ctl) {   /* verdict: m2v == model(perturbed), lagfx == model(original), differing word set == predicted set. A case with predicted 0 must STILL match exactly (no silent pass); INFO cases are listed, not counted */
            unsigned dm = 0, dl = 0, dset = 0, dpos = 0;
            for (size_t i = 0; i < NW; i++) { const uint32_t a = md[i], b = mc[i]; dl += out[0][i] != a; dm += out[1][i] != b; dset += out[0][i] != out[1][i]; dpos += (out[0][i] != out[1][i]) != (a != b); }
            const int fail = (dset != pred_diff || dpos || dl || dm);
            printf("%-66s CONTROL predicted %6u | actual lagfx!=m2v %6u  pos-mismatch %u  lagfx!=model(orig) %u  m2v!=model(pert) %u%s%s%s\n", sc->name, pred_diff, dset, dpos, dl, dm, pred_diff ? "" : "  [no perturbation applies: must equal model]", info ? "  [INFO, not counted]" : "", (fail && !info) ? "  FAIL" : "");
            if (info) { n_info++; continue; }
            n_counted++; if (fail) ctl_fail++; if (!pred_diff) ctl_noinfo++; else ctl_valid++;
            continue;
        }
        unsigned dab = 0, dam = 0, dbm = 0, wa = 0, wb = 0, touched = 0;
        for (size_t i = 0; i < NW; i++) { dab += out[0][i] != out[1][i]; dam += out[0][i] != md[i]; dbm += out[1][i] != md[i]; wa += out[0][i] != 0x5A5A5A5Au; wb += out[1][i] != 0x5A5A5A5Au; }
        for (size_t i = 0; i < (size_t)DW * DH; i++) touched += (wr[0][i] || wr[1][i]);
        const int ovl_wrong = (sc->expect_overlap >= 0 && (int)ovl != sc->expect_overlap);
        printf("%-66s words written: lagfx %6u m2v %6u | lagfx!=m2v %u  lagfx!=model %u  m2v!=model %u | model: texels %u, dup-in-step %u, overlap-between-steps %u%s%s\n", sc->name, wa, wb, dab, dam, dbm, touched, dup_in, ovl,
               ovl_wrong ? "  OVERLAP MISMATCH (expected " : "", ovl_wrong ? (sc->expect_overlap ? "nonzero)" : "0)") : "");
        if (ovl_wrong) printf("   expected overlap %d texels\n", sc->expect_overlap);
        if (!info) n_counted++;
        if (info) { n_info++; printf("   INFO: %u model reads beyond the %dx%d source (implementation-defined in Vulkan without robust image access): not counted in the verdict\n", g_oob_reads, SW, SH); continue; }
        if (dab || dam || dbm) { unsigned shown = 0; for (size_t i = 0; i < NW && shown < 4; i++) if (out[0][i] != out[1][i] || out[1][i] != md[i]) { shown++; printf("   first diff word %zu (texel x=%zu y=%zu k=%zu): lagfx %08x m2v %08x model %08x\n", i, (i / 4) % DW, (i / 4) / DW, i % 4, out[0][i], out[1][i], md[i]); } }
        bad_total += dam + dbm; diff_ab_total += dab; dup_total += dup_in; ovl_bad += ovl_wrong;
    }
    printf("validation errors: %u\n", g_valerr);
    if (ctl) { const int ok = !ctl_fail && !g_valerr && ctl_valid > 0 && !oob_bad && n_counted == 16 && n_info == 1; printf("CONTROL: %s (%d informative cases, %d failed the prediction, %d with no perturbation, %d INFO not counted%s)\n", ok ? "PASS" : "FAIL", ctl_valid, ctl_fail, ctl_noinfo, n_info, ctl_valid ? "" : "; NO valid negative control"); return ok ? 0 : 1; }
    const int fail = diff_ab_total || bad_total || g_valerr || dup_total || ovl_bad || oob_bad || n_counted != 16 || n_info != 1;   /* 16 counted + exactly 1 declared INFO scenario must have run */
    printf("%s: %u words differ lagfx vs metal2vulkan, %d words differ from the model, %d texels written twice inside one step, %d overlap mismatches, %d out-of-range mismatches; %d counted + %d declared INFO scenarios\n", fail ? "DIFFERENCES" : "MATCH", diff_ab_total, bad_total, dup_total, ovl_bad, oob_bad, n_counted, n_info);
    return fail ? 1 : 0;
}
