/* Boundary behaviour that a 1-pixel ring at a window corner could depend on, run on the host Vulkan device (lavapipe) and compared with what METAL DOCUMENTS (nothing here
 * is an Adreno measurement):
 *
 *  A  sampler, texture coordinates OUTSIDE [0,1] (the path Shadow*Fragment's constexpr sampler 0x807bff0000088a00 = clamp_to_zero, linear, pixel coords takes). The sampler
 *     VkSamplerCreateInfo comes from the REAL decoder lagfx_a64_sampler_decode_ex (runtime sampler word, address mode 4 = clamp_to_zero, 5 = clamp_to_border_color with
 *     border colour field 0 / 1), the image is a real VkImage; a compute shader (hand assembled, corner-boundary-sample-vk.h) samples points inside / outside / on the edge.
 *     Metal definition (MTLSamplerAddressMode.clampToZero): out-of-range coordinates return (0,0,0,0) for an image WITH an alpha channel and (0,0,0,1) for one WITHOUT;
 *     clampToBorderColor returns the sampler's border colour (transparentBlack (0,0,0,0) / opaqueBlack (0,0,0,1)). A linear tap that falls outside the image contributes
 *     that value, so a sample ON the image edge blends texel and border 50/50.
 *     Formats: RGBA8 (alpha), R8 (no alpha), RG8 (no alpha), and R8 viewed as A8 (component swizzle 0,0,0,R as the executor builds it: alpha channel present).
 *  B  rasteriser ties, with the REAL recording function lagfx_vk_cmd_set_region (flipped viewport): a quad whose edges lie exactly through pixel CENTRES (x 2.5..6.5, y 3.5..7.5).
 *     Vulkan's rule is top-left (left and top edges inclusive); the expectation printed for Metal is NOT documented by Apple [unproven], so this case only pins what the host does
 *     and checks the property that matters for a seam: the shared diagonal of the two triangles leaves NO gap. Also: viewport + scissor recorded once survive a
 *     vkCmdPipelineBarrier inside the render pass (what the framebuffer-fetch sub-draw split relies on) and a quad drawn after it is still clipped by that scissor.
 * Exit 77 (skip) without a device. SPDX-License-Identifier: MIT */
#include <vulkan/vulkan.h>
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "protocol/arm64_sampler.h"
#include "vulkan/draw_record.h"
#include "viewport-scissor-pixels-vk.h"
#include "corner-boundary-sample-vk.h"

static VkPhysicalDevice pd; static VkDevice dev; static VkQueue q; static VkCommandPool pool; static VkPhysicalDeviceMemoryProperties mp; static bool g_mirror;
static int g_fail;
#define EXPECT(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    assert(!"no memory type"); return 0;
}
typedef struct { VkBuffer b; VkDeviceMemory m; void *p; } hbuf_t;
static hbuf_t hbuf(size_t n, VkBufferUsageFlags u) {
    hbuf_t h; VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u };
    assert(vkCreateBuffer(dev, &bi, NULL, &h.b) == VK_SUCCESS); VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, h.b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    assert(vkAllocateMemory(dev, &ai, NULL, &h.m) == VK_SUCCESS); assert(vkBindBufferMemory(dev, h.b, h.m, 0) == VK_SUCCESS); assert(vkMapMemory(dev, h.m, 0, VK_WHOLE_SIZE, 0, &h.p) == VK_SUCCESS);
    return h;
}
static void hfree(hbuf_t *h) { vkDestroyBuffer(dev, h->b, NULL); vkFreeMemory(dev, h->m, NULL); }
static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer c; assert(vkAllocateCommandBuffers(dev, &ai, &c) == VK_SUCCESS);
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; assert(vkBeginCommandBuffer(c, &bi) == VK_SUCCESS); return c;
}
static void submit(VkCommandBuffer c) {
    assert(vkEndCommandBuffer(c) == VK_SUCCESS); VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &c };
    assert(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS); assert(vkQueueWaitIdle(q) == VK_SUCCESS); vkFreeCommandBuffers(dev, pool, 1, &c);
}

/* ---------------- A: sampler outside the image ---------------- */
#define TS 4   /* texture is TS x TS, every texel equal */
typedef struct { const char *name; VkFormat fmt; int ncomp; bool swz_a8; bool has_alpha; uint8_t texel[4]; } fmt_t;
static const fmt_t FM[] = {
    { "RGBA8",      VK_FORMAT_R8G8B8A8_UNORM, 4, false, true,  { 255, 128, 64, 255 } },
    { "R8",         VK_FORMAT_R8_UNORM,       1, false, false, { 255, 0, 0, 0 } },
    { "RG8",        VK_FORMAT_R8G8_UNORM,     2, false, false, { 255, 128, 0, 0 } },
    { "A8 (R8,0001-swz)", VK_FORMAT_R8_UNORM, 1, true,  true,  { 255, 0, 0, 0 } },
};
/* texel value as the SHADER sees it for the format: missing components 0, alpha 1 when the format has none; A8 view = (0,0,0,R) */
static void texel_rgba(const fmt_t *f, float o[4]) {
    float r = f->texel[0] / 255.f, g = f->ncomp > 1 ? f->texel[1] / 255.f : 0, b = f->ncomp > 2 ? f->texel[2] / 255.f : 0, a = f->ncomp > 3 ? f->texel[3] / 255.f : 1;
    if (f->swz_a8) { o[0] = o[1] = o[2] = 0; o[3] = r; } else { o[0] = r; o[1] = g; o[2] = b; o[3] = a; }
}
/* Metal value of an out-of-range tap. mode 4 = clampToZero, 5 = clampToBorderColor with colour 0 (transparentBlack) or 1 (opaqueBlack). */
static void metal_outside(const fmt_t *f, int mode, int bcol, float o[4]) {
    o[0] = o[1] = o[2] = 0;
    if (mode == 4) o[3] = f->has_alpha ? 0.f : 1.f; else o[3] = bcol == 1 ? 1.f : 0.f;
}
static void ref_sample(const fmt_t *f, int mode, int bcol, bool linear, float u, float v, float out[4]) {
    float in[4], outv[4]; texel_rgba(f, in); metal_outside(f, mode, bcol, outv);
    const float c[2] = { u * TS, v * TS };
    float acc[4] = { 0, 0, 0, 0 };
    if (!linear) { const int x = (int)floorf(c[0]), y = (int)floorf(c[1]); const bool inside = x >= 0 && x < TS && y >= 0 && y < TS; for (int k = 0; k < 4; k++) acc[k] = inside ? in[k] : outv[k]; }
    else {
        const float fx = c[0] - 0.5f, fy = c[1] - 0.5f; const int x0 = (int)floorf(fx), y0 = (int)floorf(fy); const float ax = fx - x0, ay = fy - y0;
        for (int dy = 0; dy < 2; dy++) for (int dx = 0; dx < 2; dx++) {
            const int x = x0 + dx, y = y0 + dy; const float w = (dx ? ax : 1 - ax) * (dy ? ay : 1 - ay); const bool inside = x >= 0 && x < TS && y >= 0 && y < TS;
            for (int k = 0; k < 4; k++) acc[k] += w * (inside ? in[k] : outv[k]);
        }
    }
    memcpy(out, acc, sizeof acc);
}
static const float PT[][2] = {   /* in texture-normalized units; texels are 0.25 wide */
    { 0.5f, 0.5f },         /* inside */
    { -0.375f, 0.5f },      /* 1.5 texels left of the image: all linear taps outside */
    { 1.375f, 0.5f },       /* 1.5 texels right */
    { 0.5f, -0.375f },      /* above */
    { 0.5f, 1.375f },       /* below */
    { -0.375f, -0.375f },   /* diagonal corner region (the L's corner) */
    { 1.375f, 1.375f },
    { -5.0f, 7.0f },        /* far away */
    { 0.0f, 0.5f },         /* exactly on the left edge: linear = 50/50 texel/outside */
    { 1.0f, 1.0f },         /* exactly on the bottom-right corner: 25% texel */
};
#define NPT ((int)(sizeof PT / sizeof PT[0]))

static uint32_t sampler_word(int minmag_linear, int mode, int bcol) {
    return (uint32_t)(minmag_linear ? 1 : 0) | (uint32_t)(minmag_linear ? 1 : 0) << 2 | (uint32_t)mode << 8 | (uint32_t)mode << 12 | (uint32_t)mode << 16 | (uint32_t)bcol << 20 | 1u << 31;
}
static VkSampler make_sampler(uint32_t state, VkBorderColor *bc_out) {
    uint8_t d[36]; memset(d, 0, sizeof d); uint32_t tag = 3, size = 36, lo = 0, hi = 0x7f7fffffu;
    memcpy(d, &tag, 4); memcpy(d + 4, &size, 4); memcpy(d + 12, &state, 4); memcpy(d + 20, &lo, 4); memcpy(d + 24, &hi, 4);
    VkSamplerCreateInfo ci; (void)lagfx_a64_sampler_decode_ex(d, sizeof d, false, 1.0f, g_mirror, &ci);
    *bc_out = ci.borderColor; VkSampler s; return vkCreateSampler(dev, &ci, NULL, &s) == VK_SUCCESS ? s : VK_NULL_HANDLE;
}

static void run_sampler_tests(void) {
    VkDescriptorSetLayoutBinding lb[3] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL }, { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL }, { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = lb }; VkDescriptorSetLayout dl; assert(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dl) == VK_SUCCESS);
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dl }; VkPipelineLayout pl; assert(vkCreatePipelineLayout(dev, &pli, NULL, &pl) == VK_SUCCESS);
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_cb_sample_spv, .pCode = k_cb_sample_spv }; VkShaderModule sm; assert(vkCreateShaderModule(dev, &smi, NULL, &sm) == VK_SUCCESS);
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" }, .layout = pl };
    VkPipeline pipe; assert(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe) == VK_SUCCESS);
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 } };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps };
    VkDescriptorPool dp; assert(vkCreateDescriptorPool(dev, &dpi, NULL, &dp) == VK_SUCCESS);
    hbuf_t cb = hbuf(sizeof PT, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), ob = hbuf(NPT * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), st = hbuf(64, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    memcpy(cb.p, PT, sizeof PT);
    int cases = 0, matched = 0, differed = 0;
    for (size_t fi = 0; fi < sizeof FM / sizeof FM[0]; fi++) {
        const fmt_t *f = &FM[fi];
        VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f->fmt, .extent = { TS, TS, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
        VkImage img; assert(vkCreateImage(dev, &ii, NULL, &img) == VK_SUCCESS); VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr);
        VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        VkDeviceMemory im; assert(vkAllocateMemory(dev, &mai, NULL, &im) == VK_SUCCESS); assert(vkBindImageMemory(dev, img, im, 0) == VK_SUCCESS);
        for (int i = 0; i < TS * TS; i++) memcpy((uint8_t *)st.p + i * f->ncomp, f->texel, f->ncomp);
        VkCommandBuffer c = begin();
        VkImageMemoryBarrier b1 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
        VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { TS, TS, 1 } };
        vkCmdCopyBufferToImage(c, st.b, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
        VkImageMemoryBarrier b2 = b1; b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT; b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b2);
        submit(c);
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f->fmt, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        if (f->swz_a8) vi.components = (VkComponentMapping){ VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R };
        VkImageView view; assert(vkCreateImageView(dev, &vi, NULL, &view) == VK_SUCCESS);
        static const struct { int mode, bcol; const char *n; } MODES[] = { { 4, 0, "clamp_to_zero" }, { 5, 0, "clamp_to_border(transparentBlack)" }, { 5, 1, "clamp_to_border(opaqueBlack)" } };
        for (int mi = 0; mi < 3; mi++) for (int lin = 0; lin < 2; lin++) {
            VkBorderColor bc; VkSampler s = make_sampler(sampler_word(lin, MODES[mi].mode, MODES[mi].bcol), &bc); assert(s);
            VkDescriptorSetAllocateInfo dsa = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dl }; VkDescriptorSet ds; assert(vkAllocateDescriptorSets(dev, &dsa, &ds) == VK_SUCCESS);
            VkDescriptorImageInfo dii = { s, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }; VkDescriptorBufferInfo b_c = { cb.b, 0, VK_WHOLE_SIZE }, b_o = { ob.b, 0, VK_WHOLE_SIZE };
            VkWriteDescriptorSet w[3] = { { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii },
                { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b_c },
                { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b_o } };
            vkUpdateDescriptorSets(dev, 3, w, 0, NULL);
            c = begin(); vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, pipe); vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL); vkCmdDispatch(c, NPT, 1, 1); submit(c);
            const float *got = ob.p; int bad = 0;
            for (int p = 0; p < NPT; p++) {
                float want[4]; ref_sample(f, MODES[mi].mode, MODES[mi].bcol, lin, PT[p][0], PT[p][1], want); cases++;
                bool ok = true; for (int k = 0; k < 4; k++) if (fabsf(got[p * 4 + k] - want[k]) > 1.5e-2f) ok = false;
                if (ok) matched++; else {
                    differed++; bad++;
                    printf("  DIFFER %-17s %-34s %-7s pt(%.3f,%.3f): host (%.3f %.3f %.3f %.3f) Metal-doc (%.3f %.3f %.3f %.3f) borderColor=%d\n", f->name, MODES[mi].n, lin ? "linear" : "nearest", PT[p][0], PT[p][1],
                        got[p*4], got[p*4+1], got[p*4+2], got[p*4+3], want[0], want[1], want[2], want[3], (int)bc);
                }
            }
            printf("sampler %-17s %-34s %-7s borderColor=%d: %s\n", f->name, MODES[mi].n, lin ? "linear" : "nearest", (int)bc, bad ? "differs from the Metal definition (see DIFFER lines)" : "matches the Metal definition");
            /* The cases the shadow / window composite can reach (RGBA-like formats, clamp_to_zero / transparent border) MUST match; the others are reported, not asserted. */
            if (f->has_alpha && !f->swz_a8 && MODES[mi].bcol == 0) EXPECT(!bad, "%s %s must match the Metal definition", f->name, MODES[mi].n);
            if (MODES[mi].mode == 4) EXPECT(!bad || !f->has_alpha, "clamp_to_zero on a format with alpha differs: %s", f->name);
            vkFreeDescriptorSets(dev, dp, 1, &ds); vkDestroySampler(dev, s, NULL);
        }
        vkDestroyImageView(dev, view, NULL); vkDestroyImage(dev, img, NULL); vkFreeMemory(dev, im, NULL);
    }
    printf("sampler boundary: %d sample points, %d match the Metal definition, %d differ\n", cases, matched, differed);
    hfree(&cb); hfree(&ob); hfree(&st); vkDestroyDescriptorPool(dev, dp, NULL); vkDestroyPipeline(dev, pipe, NULL); vkDestroyShaderModule(dev, sm, NULL); vkDestroyPipelineLayout(dev, pl, NULL); vkDestroyDescriptorSetLayout(dev, dl, NULL);
}

/* ---------------- B: rasteriser ties, scissor persistence over a barrier ---------------- */
#define W 16
#define H 16
static void run_raster_tests(void) {
    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VkImage img; assert(vkCreateImage(dev, &ii, NULL, &img) == VK_SUCCESS); VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VkDeviceMemory im; assert(vkAllocateMemory(dev, &mai, NULL, &im) == VK_SUCCESS); assert(vkBindImageMemory(dev, img, im, 0) == VK_SUCCESS);
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkImageView view; assert(vkCreateImageView(dev, &vi, NULL, &view) == VK_SUCCESS);
    hbuf_t rb = hbuf(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkAttachmentDescription ad = { .format = ii.format, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
    VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ar };
    VkSubpassDependency dep = { 0, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_DEPENDENCY_BY_REGION_BIT };
    VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ad, .subpassCount = 1, .pSubpasses = &sp, .dependencyCount = 1, .pDependencies = &dep };
    VkRenderPass rp; assert(vkCreateRenderPass(dev, &rpi, NULL, &rp) == VK_SUCCESS);
    VkFramebufferCreateInfo fbi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &view, .width = W, .height = H, .layers = 1 };
    VkFramebuffer fb; assert(vkCreateFramebuffer(dev, &fbi, NULL, &fb) == VK_SUCCESS);
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vp_vs_spv, .pCode = k_vp_vs_spv }; VkShaderModule vs, fs;
    assert(vkCreateShaderModule(dev, &smi, NULL, &vs) == VK_SUCCESS); smi.codeSize = sizeof k_vp_fs_spv, smi.pCode = k_vp_fs_spv; assert(vkCreateShaderModule(dev, &smi, NULL, &fs) == VK_SUCCESS);
    VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 16 };
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr }; VkPipelineLayout pl; assert(vkCreatePipelineLayout(dev, &pli, NULL, &pl) == VK_SUCCESS);
    VkPipelineShaderStageCreateInfo stg[2] = { { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" } };
    VkPipelineVertexInputStateCreateInfo vin = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_CLOCKWISE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR }; VkPipelineDynamicStateCreateInfo dsi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn };
    VkGraphicsPipelineCreateInfo gpi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stg, .pVertexInputState = &vin, .pInputAssemblyState = &ia, .pViewportState = &vps,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cbs, .pDynamicState = &dsi, .layout = pl, .renderPass = rp };
    VkPipeline pipe; assert(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe) == VK_SUCCESS);

    /* window pixel rect -> NDC rect for the default metal viewport (0,0,W,H): ndc x = 2x/W - 1, ndc y = 1 - 2y/H (top edge = larger ndc y) */
    #define NDCX(px) ((px) * 2.0f / W - 1.0f)
    #define NDCY(py) (1.0f - (py) * 2.0f / H)
    for (int scene = 0; scene < 2; scene++) {
        lagfx_draw_region_t g; memset(&g, 0, sizeof g); g.metal = true; g.m_vp_set = true; g.m_vp[0] = 0; g.m_vp[1] = 0; g.m_vp[2] = W; g.m_vp[3] = H;
        if (scene == 1) { g.m_sc_set = true; g.m_sc[0] = 4; g.m_sc[1] = 4; g.m_sc[2] = 6; g.m_sc[3] = 6; }
        lagfx_vk_render_target_t ext; memset(&ext, 0, sizeof ext); ext.width = W; ext.height = H;
        VkCommandBuffer c = begin(); VkClearValue cv; memset(&cv, 0, sizeof cv);
        VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { W, H } }, .clearValueCount = 1, .pClearValues = &cv };
        vkCmdBeginRenderPass(c, &rbi, VK_SUBPASS_CONTENTS_INLINE); vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        (void)lagfx_vk_cmd_set_region(c, &ext, &g);   /* ONCE: the second draw below must still see it after the barrier */
        const float tie[4] = { NDCX(2.5f), NDCY(7.5f), NDCX(6.5f), NDCY(3.5f) };          /* x 2.5..6.5, y 3.5..7.5: every edge through pixel centres */
        vkCmdPushConstants(c, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 16, tie); vkCmdDraw(c, 6, 1, 0, 0);
        VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT };
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1, &mb, 0, NULL, 0, NULL);   /* the fbfetch sub-draw split barrier */
        const float full[4] = { -1, -1, 1, 1 };                                            /* a full-viewport quad, recorded AFTER the barrier with NO set_region */
        if (scene == 1) { vkCmdPushConstants(c, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 16, full); vkCmdDraw(c, 6, 1, 0, 0); }
        vkCmdEndRenderPass(c);
        VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
        vkCmdCopyImageToBuffer(c, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.b, 1, &bic); submit(c);
        const uint8_t *px = rb.p;
        if (scene == 0) {
            int drawn = 0, gaps = 0, outside = 0; char rows[H][W + 1];
            for (int j = 0; j < H; j++) { for (int i = 0; i < W; i++) { const bool d = px[(j * W + i) * 4] == 255; rows[j][i] = d ? '#' : '.'; if (d) drawn++;
                const bool in_closed = i >= 2 && i <= 6 && j >= 3 && j <= 7; if (!in_closed && d) outside++;
                if (i >= 3 && i <= 5 && j >= 4 && j <= 6 && !d) gaps++; }   /* strictly interior pixels (incl. the diagonal's centres (3,4),(4,5),(5,6)... on the shared edge) */
                rows[j][W] = 0; }
            printf("tie quad (x 2.5..6.5, y 3.5..7.5, edges through pixel centres), Vulkan result:\n");
            for (int j = 2; j < 9; j++) printf("    row %d  %s\n", j, rows[j]);
            const bool left_in = px[(5 * W + 2) * 4] == 255, right_in = px[(5 * W + 6) * 4] == 255, top_in = px[(3 * W + 4) * 4] == 255, bot_in = px[(7 * W + 4) * 4] == 255;
            printf("tie result [host-reproduced]: left edge col 2 %s, right edge col 6 %s, top edge row 3 %s, bottom edge row 7 %s; Metal rule is not documented [unproven]\n",
                   left_in ? "drawn" : "not drawn", right_in ? "drawn" : "not drawn", top_in ? "drawn" : "not drawn", bot_in ? "drawn" : "not drawn");
            EXPECT(gaps == 0, "gap on the shared diagonal / interior of the tie quad (%d)", gaps);
            EXPECT(outside == 0, "pixels drawn outside the closed tie rectangle (%d)", outside);
            EXPECT(left_in && !right_in && top_in && !bot_in, "top-left rule expected on the host (left/top inclusive, right/bottom exclusive)");
            EXPECT(drawn == 4 * 4, "tie quad covers %d px, want 16 (4 x 4)", drawn);
        } else {
            int bad = 0;
            for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
                const bool in_sc = i >= 4 && i < 10 && j >= 4 && j < 10; const bool d = px[(j * W + i) * 4] == 255; if (d != in_sc) bad++; }
            printf("scissor (4,4,6x6) recorded once, tie quad then barrier then full-viewport quad (no set_region): %s\n", bad ? "FAIL" : "scissor persists across vkCmdPipelineBarrier, every pixel as expected");
            EXPECT(!bad, "scissor / viewport did not persist across the in-pass barrier: %d wrong pixels", bad);
        }
    }
    hfree(&rb); vkDestroyPipeline(dev, pipe, NULL); vkDestroyPipelineLayout(dev, pl, NULL); vkDestroyShaderModule(dev, vs, NULL); vkDestroyShaderModule(dev, fs, NULL);
    vkDestroyFramebuffer(dev, fb, NULL); vkDestroyRenderPass(dev, rp, NULL); vkDestroyImageView(dev, view, NULL); vkDestroyImage(dev, img, NULL); vkFreeMemory(dev, im, NULL);
}

int main(void) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    VkInstance inst; if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) { printf("SKIP: no Vulkan ICD\n"); return 77; }
    uint32_t np = 0; vkEnumeratePhysicalDevices(inst, &np, NULL); if (!np) { printf("SKIP: no device\n"); return 77; }
    VkPhysicalDevice pds[8]; if (np > 8) np = 8; vkEnumeratePhysicalDevices(inst, &np, pds); pd = pds[0];
    for (uint32_t i = 0; i < np; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { pd = pds[i]; break; } }
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, NULL); VkQueueFamilyProperties qp[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    uint32_t qf; for (qf = 0; qf < nq; qf++) if ((qp[qf].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qp[qf].queueFlags & VK_QUEUE_COMPUTE_BIT)) break;
    assert(qf < nq);
    float prio = 1.0f; VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi };
    assert(vkCreateDevice(pd, &dci, NULL, &dev) == VK_SUCCESS); vkGetDeviceQueue(dev, qf, 0, &q);
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qf, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT }; assert(vkCreateCommandPool(dev, &cpi, NULL, &pool) == VK_SUCCESS);
    g_mirror = false;
    run_sampler_tests();
    run_raster_tests();
    vkDeviceWaitIdle(dev);
    printf("%s corner-boundary-lavapipe (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
