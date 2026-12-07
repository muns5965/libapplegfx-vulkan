/* Independent CPU reference for the specialised A2Xghfc fragment modules (tools/spec-config): the module is drawn on the host Vulkan device (lavapipe) into a
 * BGRA8 RT0 + RGBA16F RT1 pair with both attachments also bound as input attachments (the framebuffer-fetch dest_0 / dest_1 of the Apple shader), and every
 * pixel is compared with a reference computed here from the PUBLIC definition of the operation (premultiplied source-over, Metal Shading Language spec:
 * out.rgb = src.rgb + (1 - src.a) * dest.rgb, alpha saturated, RT1 untouched), not from the module under test. The reference is also checked against the
 * disassembled AIR (docs: tools/spec-config/README.md, "AIR <-> SPIR-V correspondence"). Host only: this proves the SPIR-V does what the AIR says on lavapipe;
 * it does NOT prove the AIR -> SPIR-V translator in general and says nothing about Adreno.
 * SPDX-License-Identifier: MIT */
#include <vulkan/vulkan.h>
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "air-ref-shaders.h"

/* RT0 format: default BGRA8 UNORM (the PSO40 shape). -DRT0_FLOAT: RGBA16F (the PSO38 shape, RT0 + RT1 both RGBA16F): extended-range / negative dest_0 are
 * representable and the alpha saturate is observable. -DMUT_NO_SAT / -DMUT_IGNORE_PREVIOUS are test-sensitivity mutations of the REFERENCE. */
#ifdef RT0_FLOAT
#define RT0_FMT VK_FORMAT_R16G16B16A16_SFLOAT
#define RT0_BPP 8
#else
#define RT0_FMT VK_FORMAT_B8G8R8A8_UNORM
#define RT0_BPP 4
#endif

#define N 4
#define NP (N * N)
typedef struct { float v[4]; } f4;

static VkInstance g_inst; static VkPhysicalDevice g_pd; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf; static VkCommandPool g_pool;
static VkPhysicalDeviceMemoryProperties g_mp;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < g_mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (g_mp.memoryTypes[i].propertyFlags & want) == want) return i;
    assert(!"no memory type"); return 0;
}
static void mkbuf(VkDeviceSize n, VkBufferUsageFlags u, VkBuffer *b, VkDeviceMemory *m, void **map) {
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u };
    assert(vkCreateBuffer(g_dev, &bi, NULL, b) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, *b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
        .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    assert(vkAllocateMemory(g_dev, &ai, NULL, m) == VK_SUCCESS);
    assert(vkBindBufferMemory(g_dev, *b, *m, 0) == VK_SUCCESS);
    assert(vkMapMemory(g_dev, *m, 0, VK_WHOLE_SIZE, 0, map) == VK_SUCCESS);
    memset(*map, 0, (size_t)n);
}
static void mkimg(VkFormat f, VkImageUsageFlags u, VkImage *im, VkDeviceMemory *m, VkImageView *v) {
    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = { N, N, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    assert(vkCreateImage(g_dev, &ii, NULL, im) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, *im, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    assert(vkAllocateMemory(g_dev, &ai, NULL, m) == VK_SUCCESS);
    assert(vkBindImageMemory(g_dev, *im, *m, 0) == VK_SUCCESS);
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *im, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    assert(vkCreateImageView(g_dev, &vi, NULL, v) == VK_SUCCESS);
}
static VkCommandBuffer begin1(void) {
    VkCommandBufferAllocateInfo a = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; assert(vkAllocateCommandBuffers(g_dev, &a, &cb) == VK_SUCCESS);
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    assert(vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS); return cb;
}
static void end1(VkCommandBuffer cb) {
    assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    assert(vkQueueSubmit(g_q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS); assert(vkQueueWaitIdle(g_q) == VK_SUCCESS);
    vkFreeCommandBuffers(g_dev, g_pool, 1, &cb);
}
static void barrier(VkCommandBuffer cb, VkImage im, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = im, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

/* ---- half helpers (IEEE binary16, round to nearest even) via _Float16 ---- */
static float h(float x) { return (float)(_Float16)x; }
static uint16_t hbits(float x) { _Float16 t = (_Float16)x; uint16_t u; memcpy(&u, &t, 2); return u; }
static float hfrom(uint16_t u) { _Float16 t; memcpy(&t, &u, 2); return (float)t; }
static float sat(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

/* The test inputs: premultiplied texels, RT0 dest (stored BGRA8: only [0,1] values), RT1 dest (RGBA16F: extended range allowed). */
static const f4 TEX[6] = { {{1,0,0,1}}, {{0,0,1,1}}, {{0,0,0,0}}, {{0.5f,0,0,0.5f}}, {{0,0,0.25f,0.25f}}, {{2.0f,-0.5f,0.5f,1.5f}} };
#ifdef RT0_FLOAT
static const f4 D0[7] = { {{1,0,0,1}}, {{0,0,1,1}}, {{0,0,0,0}}, {{0.5f,0.5f,0.5f,0.5f}}, {{1,1,1,1}}, {{3.0f,-1.0f,0.25f,0.75f}}, {{-0.5f,2.0f,1.5f,1.0f}} };
#define ND0 7
#else
static const f4 D0[5] = { {{1,0,0,1}}, {{0,0,1,1}}, {{0,0,0,0}}, {{0.5f,0.5f,0.5f,0.5f}}, {{1,1,1,1}} };
#define ND0 5
#endif
static const f4 D1[4] = { {{0,0,0,0}}, {{3.0f,-1.0f,0.5f,2.0f}}, {{0.25f,0.5f,0.75f,1.0f}}, {{65504.0f,0,0,0}} };

/* Reference: Blend3 / Texture1 (specialised module d6) - clamp the coordinate to the uniform rect, nearest-sample the texture (bias 0, no mips), then
 * premultiplied source-over into RT0 with the alpha saturated, RT1 passed through. All arithmetic is binary16 like the Apple half shader. */
static void ref_d6(const f4 *tex, const f4 *d0, const f4 *d1, f4 *o0, f4 *o1) {
    float ia = h(1.0f - h(tex->v[3]));
    for (int c = 0; c < 4; c++) o0->v[c] = h(h(ia * h(d0->v[c])) + h(tex->v[c]));
#ifndef MUT_NO_SAT
    o0->v[3] = sat(o0->v[3]);
#endif
    *o1 = *d1;
    for (int c = 0; c < 4; c++) o1->v[c] = h(d1->v[c]);
}

__attribute__((unused)) static uint8_t q8(float x) { x = sat(x); return (uint8_t)floorf(x * 255.0f + 0.5f); }

int main(void) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    assert(vkCreateInstance(&ici, NULL, &g_inst) == VK_SUCCESS);
    uint32_t np = 0; vkEnumeratePhysicalDevices(g_inst, &np, NULL); assert(np > 0);
    VkPhysicalDevice pds[8]; if (np > 8) np = 8; vkEnumeratePhysicalDevices(g_inst, &np, pds);
    g_pd = pds[0];
    for (uint32_t i = 0; i < np; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { g_pd = pds[i]; break; } }
    vkGetPhysicalDeviceMemoryProperties(g_pd, &g_mp);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, NULL); VkQueueFamilyProperties qp[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, qp);
    for (g_qf = 0; g_qf < nq; g_qf++) if (qp[g_qf].queueFlags & VK_QUEUE_GRAPHICS_BIT) break;
    assert(g_qf < nq);
    VkPhysicalDeviceVulkan12Features f12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .shaderFloat16 = VK_TRUE, .storageBuffer8BitAccess = VK_TRUE, .shaderInt8 = VK_TRUE };
    VkPhysicalDeviceVulkan11Features f11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &f12, .storageBuffer16BitAccess = VK_TRUE };
    VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f11, .features = { .shaderInt64 = VK_TRUE, .fragmentStoresAndAtomics = VK_TRUE } };
    float prio = 1.0f; VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f2, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi };
    assert(vkCreateDevice(g_pd, &dci, NULL, &g_dev) == VK_SUCCESS);
    vkGetDeviceQueue(g_dev, g_qf, 0, &g_q);
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = g_qf, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    assert(vkCreateCommandPool(g_dev, &cpi, NULL, &g_pool) == VK_SUCCESS);

    /* images: texture RGBA16F (sampled), RT0 BGRA8, RT1 RGBA16F (colour + input attachments) */
    VkImage ti, r0, r1; VkDeviceMemory tm, m0, m1; VkImageView tv, v0, v1;
    mkimg(VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &ti, &tm, &tv);
    mkimg(RT0_FMT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &r0, &m0, &v0);
    mkimg(VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &r1, &m1, &v1);

    VkBuffer sb; VkDeviceMemory sm; void *smap; mkbuf(4096, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &sb, &sm, &smap);
    uint16_t *tex16 = smap;                                   /* texture: 16 texels x 4 halves at 0 */
    uint8_t *d0b = (uint8_t *)smap + 1024;                    /* RT0 dest, BGRA bytes */
    uint16_t *d1h = (uint16_t *)((uint8_t *)smap + 2048);     /* RT1 dest, 4 halves per pixel */
    f4 tx[NP], dd0[NP], dd1[NP];
    for (int k = 0; k < NP; k++) {
        tx[k] = TEX[k % 6]; dd0[k] = D0[(k / 2) % ND0]; dd1[k] = D1[k % 4];
        for (int c = 0; c < 4; c++) { tex16[k * 4 + c] = hbits(tx[k].v[c]); d1h[k * 4 + c] = hbits(dd1[k].v[c]); }
#ifdef RT0_FLOAT
        for (int c = 0; c < 4; c++) { ((uint16_t *)d0b)[k * 4 + c] = hbits(dd0[k].v[c]); dd0[k].v[c] = h(dd0[k].v[c]); }
#else
        d0b[k * 4 + 0] = q8(dd0[k].v[2]); d0b[k * 4 + 1] = q8(dd0[k].v[1]); d0b[k * 4 + 2] = q8(dd0[k].v[0]); d0b[k * 4 + 3] = q8(dd0[k].v[3]);
        for (int c = 0; c < 4; c++) dd0[k].v[c] = d0b[k * 4 + (c == 0 ? 2 : c == 2 ? 0 : c)] / 255.0f;   /* what the shader actually reads back from the UNORM8 attachment */
#endif
    }
    {
        VkCommandBuffer cb = begin1();
        barrier(cb, ti, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); barrier(cb, r0, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); barrier(cb, r1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy c = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { N, N, 1 } };
        c.bufferOffset = 0; vkCmdCopyBufferToImage(cb, sb, ti, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        c.bufferOffset = 1024; vkCmdCopyBufferToImage(cb, sb, r0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        c.bufferOffset = 2048; vkCmdCopyBufferToImage(cb, sb, r1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        barrier(cb, ti, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); barrier(cb, r0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL); barrier(cb, r1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        end1(cb);
    }

    /* uniform (224 B) with the coordinate clamp rect at byte 160, bias buffer */
    VkBuffer ub, bb; VkDeviceMemory um, bm; void *umap, *bmap; mkbuf(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &ub, &um, &umap); mkbuf(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &bb, &bm, &bmap);
    float rect[4] = { 0.0f, 0.0f, 1.0f, 1.0f }; memcpy((uint8_t *)umap + 160, rect, 16);

    VkSampler smp; VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0.0f };
    assert(vkCreateSampler(g_dev, &sci, NULL, &smp) == VK_SUCCESS);

    VkDescriptorSetLayoutBinding lb[6] = {
        { 17, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL }, { 18, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 23, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL }, { 36, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL },
        { 41, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL }, { 42, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL } };
    VkDescriptorSetLayout dsl; VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 6, .pBindings = lb };
    assert(vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &dsl) == VK_SUCCESS);
    VkPipelineLayout pl; VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    assert(vkCreatePipelineLayout(g_dev, &pli, NULL, &pl) == VK_SUCCESS);
    VkDescriptorPoolSize ps[] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 1 }, { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 2 } };
    VkDescriptorPool dp; VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 4, .pPoolSizes = ps };
    assert(vkCreateDescriptorPool(g_dev, &dpi, NULL, &dp) == VK_SUCCESS);
    VkDescriptorSet ds; VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    assert(vkAllocateDescriptorSets(g_dev, &dai, &ds) == VK_SUCCESS);
    VkDescriptorBufferInfo bi0 = { ub, 0, 256 }, bi1 = { bb, 0, 64 }; VkDescriptorImageInfo ii_t = { VK_NULL_HANDLE, tv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, ii_s = { smp, VK_NULL_HANDLE, 0 },
        ii_a0 = { VK_NULL_HANDLE, v0, VK_IMAGE_LAYOUT_GENERAL }, ii_a1 = { VK_NULL_HANDLE, v1, VK_IMAGE_LAYOUT_GENERAL };
    VkWriteDescriptorSet w[6] = {
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 17, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi0 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 18, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi1 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 23, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &ii_t },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 36, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .pImageInfo = &ii_s },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 41, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .pImageInfo = &ii_a0 },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 42, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .pImageInfo = &ii_a1 } };
    vkUpdateDescriptorSets(g_dev, 6, w, 0, NULL);

    VkAttachmentDescription ad[2] = {
        { .format = RT0_FMT, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_GENERAL, .finalLayout = VK_IMAGE_LAYOUT_GENERAL },
        { .format = VK_FORMAT_R16G16B16A16_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .initialLayout = VK_IMAGE_LAYOUT_GENERAL, .finalLayout = VK_IMAGE_LAYOUT_GENERAL } };
    VkAttachmentReference ar[2] = { { 0, VK_IMAGE_LAYOUT_GENERAL }, { 1, VK_IMAGE_LAYOUT_GENERAL } };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .inputAttachmentCount = 2, .pInputAttachments = ar, .colorAttachmentCount = 2, .pColorAttachments = ar };
    VkSubpassDependency dep = { 0, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT };
    VkRenderPass rp; VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = ad, .subpassCount = 1, .pSubpasses = &sp, .dependencyCount = 1, .pDependencies = &dep };
    assert(vkCreateRenderPass(g_dev, &rpi, NULL, &rp) == VK_SUCCESS);
    VkImageView fv[2] = { v0, v1 }; VkFramebuffer fb; VkFramebufferCreateInfo fbi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2, .pAttachments = fv, .width = N, .height = N, .layers = 1 };
    assert(vkCreateFramebuffer(g_dev, &fbi, NULL, &fb) == VK_SUCCESS);

    VkShaderModule vsm, fsm; VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_ref_vs_spv, .pCode = k_ref_vs_spv };
    assert(vkCreateShaderModule(g_dev, &smi, NULL, &vsm) == VK_SUCCESS);
    smi.codeSize = sizeof k_ref_fs_d6_spv; smi.pCode = k_ref_fs_d6_spv; assert(vkCreateShaderModule(g_dev, &smi, NULL, &fsm) == VK_SUCCESS);
    VkPipelineShaderStageCreateInfo st[2] = { { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vsm, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fsm, .pName = "main" } };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, N, N, 0, 1 }; VkRect2D sc = { { 0, 0 }, { N, N } };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba[2] = { { .colorWriteMask = 0xF }, { .colorWriteMask = 0xF } };   /* blending OFF: the shader does the source-over itself */
    VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 2, .pAttachments = cba };
    VkGraphicsPipelineCreateInfo gpi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cbs, .layout = pl, .renderPass = rp };
    VkPipeline pipe; assert(vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe) == VK_SUCCESS);

    /* Sequential framebuffer fetch: N draws of the same full-screen triangle, each reading what the previous draw wrote (dest_0 / dest_1 = the attachments),
     * either inside ONE render pass (per-draw self-dependency barrier) or as one render pass per draw (LOAD / STORE in between). The reference iterates the
     * single-draw reference N times and re-quantises RT0 to UNORM8 after every draw, exactly what the attachment holds. */
    VkBuffer rb1; VkDeviceMemory rm1; void *rmap1; mkbuf(4096, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb1, &rm1, &rmap1);
    const uint8_t *o0b = (const uint8_t *)smap + 3072; const uint16_t *o1h = rmap1;
    static const int NS[] = { 1, 2, 4, 8, 16 };
    int bad = 0, cmp = 0, exact = 0; float maxerr[10] = { 0 }, sumerr = 0;
    for (int mode = 0; mode < 2; mode++) for (unsigned ni = 0; ni < sizeof NS / sizeof NS[0]; ni++) {
        int nd = NS[ni];
        VkCommandBuffer cb = begin1();                          /* re-upload the initial attachments */
        barrier(cb, r0, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); barrier(cb, r1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy c = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { N, N, 1 } };
        c.bufferOffset = 1024; vkCmdCopyBufferToImage(cb, sb, r0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        c.bufferOffset = 2048; vkCmdCopyBufferToImage(cb, sb, r1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        barrier(cb, r0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL); barrier(cb, r1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
        VkRenderPassBeginInfo rb = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { N, N } } };
        if (mode == 0) { vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE); vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL); }
        for (int d = 0; d < nd; d++) {
            if (mode == 1) { vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE); vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL); }
            else if (d) { VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT };
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1, &mb, 0, NULL, 0, NULL); }
            vkCmdDraw(cb, 3, 1, 0, 0);
            if (mode == 1) vkCmdEndRenderPass(cb);
        }
        if (mode == 0) vkCmdEndRenderPass(cb);
        barrier(cb, r0, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); barrier(cb, r1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        c.bufferOffset = 3072; vkCmdCopyImageToBuffer(cb, r0, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb, 1, &c);
        c.bufferOffset = 0; vkCmdCopyImageToBuffer(cb, r1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb1, 1, &c);
        end1(cb);
        /* the texture lives at sb+0 and was overwritten by nothing (readback of RT1 goes to rb1) */
        for (int k = 0; k < NP; k++) {
            f4 s0 = dd0[k], s1 = dd1[k], e0 = s0, e1 = s1;
            for (int d = 0; d < nd; d++) {
                ref_d6(&tx[k], &s0, &s1, &e0, &e1);
#ifdef MUT_IGNORE_PREVIOUS
                s0 = dd0[k]; s1 = dd1[k];
#else
#ifdef RT0_FLOAT
                for (int ch = 0; ch < 4; ch++) s0.v[ch] = h(e0.v[ch]);
#else
                for (int ch = 0; ch < 4; ch++) s0.v[ch] = q8(e0.v[ch]) / 255.0f;
#endif
                s1 = e1;
#endif
            }
            for (int ch = 0; ch < 4; ch++) {
#ifdef RT0_FLOAT
                float got = hfrom(((const uint16_t *)o0b)[k * 4 + ch]), exp = h(e0.v[ch]);
                /* tolerance: 2 half-ulps (2^-10 relative to the larger of the operands) per draw - fused vs separate multiply-add and cancellation */
                float mag = fmaxf(fmaxf(fabsf(exp), fabsf(tx[k].v[ch])), fmaxf(fabsf(dd0[k].v[ch]), 0.001f));
                float err = fabsf(got - exp) / (mag / 1024.0f), tol = 2.0f * nd; int bit_exact = (got == exp);
#else
                float got = o0b[k * 4 + (ch == 0 ? 2 : ch == 2 ? 0 : ch)], exp = q8(e0.v[ch]);
                float err = fabsf(got - exp), tol = (float)nd; int bit_exact = (got == exp);   /* error in UNORM8 LSB; N LSB allowed = one rounding per draw */
#endif
                cmp += 2; if (bit_exact) exact++; if (err > maxerr[mode * 5 + (int)ni]) maxerr[mode * 5 + (int)ni] = err; sumerr += err;
                if (err > tol) { if (bad < 12) printf("mode %d N=%d RT0 pixel %d ch %d: got %g expected %g (err %g > %g)\n", mode, nd, k, ch, got, exp, err, tol); bad++; }
                float g1 = hfrom(o1h[k * 4 + ch]);
                if (g1 == e1.v[ch]) exact++;
                if (!(g1 == e1.v[ch])) { if (bad < 12) printf("mode %d N=%d RT1 pixel %d ch %d: got %g expected %g\n", mode, nd, k, ch, g1, e1.v[ch]); bad++; }
            }
        }
    }
    printf("air-ref-pixels d6 [RT0 %s]: %d channel compares (single draw + 2/4/8/16 sequential fetch, one pass and pass-per-draw), %d mismatches, %d bit-exact, RT0 mean error %.4f %s\n",
           RT0_BPP == 8 ? "RGBA16F" : "BGRA8", cmp, bad, exact, sumerr / (cmp / 2), RT0_BPP == 8 ? "(2^-10 relative units)" : "(UNORM8 LSB)");
    for (int m = 0; m < 2; m++) { printf("  %s max RT0 error by N=1/2/4/8/16:", m ? "pass-per-draw" : "one pass"); for (int i = 0; i < 5; i++) printf(" %.3f", maxerr[m * 5 + i]); printf("\n"); }
    return bad ? 1 : 0;
}
