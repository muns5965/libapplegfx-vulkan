/* Rendered behaviour of the fragment arguments [[front_facing]] (BuiltIn FrontFacing) and [[sample_id]] (BuiltIn SampleId + Capability SampleRateShading) on a Vulkan device (lavapipe).
 * Fragment shaders: hand-written AIR (llvm-as, NOT Apple output) translated by the product translator with the paired keys of the vertex fixture; the vertex shaders are assembled SPIR-V
 * (fixtures/face_vs_*.spvasm). The AIR spellings air.front_facing / air.sample_id are documented only by air2ir3 (MIT); no guest module uses them. UNVERIFIED against Metal.
 *
 * A) front_facing. A 16 x 16 RGBA8 target is cleared to (0,0,1,1); one draw of two triangles with the fragment function returning (front_facing ? 1 : 0, 0, 0, 0):
 *      triangle A (left half)  (4,1) (1,13) (7,13): screen-counter-clockwise (y down), B (right half) (12,1) (15,13) (9,13): screen-clockwise.
 *    Independent expectation (Vulkan 1.3 rasterization, "Basic Polygon Rasterization": a = -1/2 sum(x_i y_{i+1} - x_{i+1} y_i) in framebuffer coordinates; frontFace COUNTER_CLOCKWISE:
 *    front-facing iff a > 0): a(A) = +36, a(B) = -36. Hence with cull none
 *      frontFace CCW : A -> front = (255,0,0,0), B -> back = (0,0,0,0);   frontFace CW : the other way round;
 *      cullMode BACK + CCW : A drawn, B left at the clear colour;   cullMode FRONT + CCW : A left at the clear colour, B drawn.
 *    Every pixel whose centre is strictly inside a triangle (barycentric margin 0.02) must have the expected colour, every pixel strictly outside every triangle must keep the clear colour
 *    (pixels on an edge are not asserted: the fill rule decides them). The expected colours come from the table above, not from the translator.
 * B) sample_id. A 4x multisampled RGBA16F target, resolved into a single-sample RGBA16F image (resolve = average of the samples), one triangle covering the target, the fragment function
 *    returning (sid, sid * sid, 0, 0). If and only if the shader is run once PER SAMPLE with the ids 0 1 2 3, every pixel resolves to R = (0+1+2+3)/4 = 1.5, G = (0+1+4+9)/4 = 3.5
 *    (half 0x3E00 / 0x4300). A once-per-pixel invocation cannot give both (it would give id * 1 for all four samples). Run with sampleShadingEnable = FALSE (Vulkan: a SampleId input
 *    implies sample shading with minSampleShading 1.0, so the pipeline builder need not set it) and with TRUE; where the device has no 4x RGBA16F colour attachment / resolve or no
 *    sampleRateShading, part B prints SKIP-B "host-unverifiable" and the test still passes on part A.
 * C) sample_mask INPUT (BuiltIn SampleMask, `air.sample_mask`, spelling INFERRED): the same 4x MSAA RGBA16F target, one covering triangle, fragment function returning (float(mask), 0, 0, 0).
 *    Independent expectation (Vulkan SPIR-V environment, BuiltIn SampleMask: bit i is set iff sample i is covered): with sampleShadingEnable = FALSE one invocation per pixel sees all four
 *    samples covered, mask = 0xF = 15 on every sample, so every resolved pixel is R = 15 (half 0x4B80). With sampleShadingEnable = TRUE (minSampleShading 1.0) the invocation of sample i sees
 *    only its own bit (Vulkan: "the SampleMask input ... for the samples being shaded", [INFER from the OpenGL ARB_sample_shading text, same as GLSL gl_SampleMaskIn]) -> masks 1, 2, 4, 8, resolved
 *    R = 3.75 (half 0x4380). Only the rendered meaning on lavapipe is checked; the numbering of samples on Apple hardware is not.
* Scope: source + host lavapipe; nothing here is Adreno / Apple GPU evidence. SPDX-License-Identifier: MIT */
#include <vulkan/vulkan.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "air/bitcode_reader.h"
#include "air2spv/translate.h"
#include "air2spv-face-sample-vs.h"

#ifndef SRCDIR
#define SRCDIR "."
#endif
#define W 16
#define H 16
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); g_fail++; } else { printf("ok:   " __VA_ARGS__); printf("\n"); } } while (0)
#define VKC(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { printf("FAIL %s:%d: %s = %d\n", __FILE__, __LINE__, #call, (int)r_); return 1; } } while (0)
static int g_fail;
static VkInstance g_inst; static VkPhysicalDevice g_pd; static VkDevice g_dev; static VkQueue g_q; static VkCommandPool g_pool;

static uint8_t *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb"); if (!f) return NULL; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *b = malloc((size_t)sz); if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; } fclose(f); *n = (size_t)sz; return b;
}
static lagfx_air_module_t *open_fix(const char *rel) {
    char path[600]; snprintf(path, sizeof path, SRCDIR "/fixtures/%s", rel);
    size_t n = 0; uint8_t *air = slurp(path, &n); if (!air) { printf("missing fixture %s\n", path); exit(1); }
    lagfx_air_module_t *m = NULL; if (lagfx_air_module_open(air, n, &m) != LAGFX_OK || !m) { printf("fixture %s does not parse\n", rel); exit(1); }
    return m;
}
static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return ~0u;
}
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; } img_t;
static int mkimg(img_t *o, VkFormat f, VkSampleCountFlagBits s, VkImageUsageFlags u) {
    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = s,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VKC(vkCreateImage(g_dev, &ii, NULL, &o->img));
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, o->img, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VKC(vkAllocateMemory(g_dev, &ai, NULL, &o->mem)); VKC(vkBindImageMemory(g_dev, o->img, o->mem, 0));
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VKC(vkCreateImageView(g_dev, &vi, NULL, &o->view)); return 0;
}
static void rmimg(img_t *o) { vkDestroyImageView(g_dev, o->view, NULL); vkDestroyImage(g_dev, o->img, NULL); vkFreeMemory(g_dev, o->mem, NULL); }

typedef struct { VkFormat fmt; VkSampleCountFlagBits samples; int resolve; } rp_cfg_t;
static VkRenderPass mkrp(const rp_cfg_t *c) {
    VkAttachmentDescription ad[2] = {
        { .format = c->fmt, .samples = c->samples, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = c->resolve ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
          .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = c->resolve ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
        { .format = c->fmt, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
          .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL } };
    VkAttachmentReference cr = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }, rr = { 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &cr, .pResolveAttachments = c->resolve ? &rr : NULL };
    VkRenderPassCreateInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = c->resolve ? 2u : 1u, .pAttachments = ad, .subpassCount = 1, .pSubpasses = &sp };
    VkRenderPass rp = VK_NULL_HANDLE; if (vkCreateRenderPass(g_dev, &ri, NULL, &rp) != VK_SUCCESS) return VK_NULL_HANDLE; return rp;
}
typedef struct { VkCullModeFlags cull; VkFrontFace front; VkSampleCountFlagBits samples; VkBool32 shading; } pipe_cfg_t;
static VkPipeline mkpipe(VkRenderPass rp, VkPipelineLayout pl, const uint32_t *vs, size_t vs_bytes, const void *fs, size_t fs_bytes, const pipe_cfg_t *pc) {
    VkShaderModule m[2]; VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vs_bytes, .pCode = vs };
    if (vkCreateShaderModule(g_dev, &ci, NULL, &m[0]) != VK_SUCCESS) return VK_NULL_HANDLE;
    ci.codeSize = fs_bytes; ci.pCode = fs; if (vkCreateShaderModule(g_dev, &ci, NULL, &m[1]) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo st[2] = { { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = m[0], .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = m[1], .pName = "main" } };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { { 0, 0 }, { W, H } };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = pc->cull, .frontFace = pc->front, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = pc->samples, .sampleShadingEnable = pc->shading, .minSampleShading = pc->shading ? 1.0f : 0.0f };
    VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba };
    VkGraphicsPipelineCreateInfo gi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl, .renderPass = rp, .subpass = 0 };
    VkPipeline p = VK_NULL_HANDLE; VkResult r = vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &gi, NULL, &p);
    vkDestroyShaderModule(g_dev, m[0], NULL); vkDestroyShaderModule(g_dev, m[1], NULL);
    if (r != VK_SUCCESS) { printf("note: vkCreateGraphicsPipelines = %d\n", (int)r); return VK_NULL_HANDLE; }
    return p;
}
/* one render pass: clear to `clear`, draw `nverts` vertices with `pipe`, copy the final single-sample image (`out_img`) to `out` (W*H*bpp bytes) */
static int render(VkRenderPass rp, VkPipeline pipe, uint32_t nverts, const float clear[4], img_t *color, img_t *resolve, VkImage out_img, unsigned bpp, uint8_t *out) {
    VkImageView views[2] = { color->view, resolve ? resolve->view : VK_NULL_HANDLE };
    VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = resolve ? 2u : 1u, .pAttachments = views, .width = W, .height = H, .layers = 1 };
    VkFramebuffer fb; VKC(vkCreateFramebuffer(g_dev, &fi, NULL, &fb));
    VkBuffer rb; VkDeviceMemory rm; void *map;
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)W * H * bpp, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    VKC(vkCreateBuffer(g_dev, &bi, NULL, &rb)); VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, rb, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VKC(vkAllocateMemory(g_dev, &ai, NULL, &rm)); VKC(vkBindBufferMemory(g_dev, rb, rm, 0)); VKC(vkMapMemory(g_dev, rm, 0, VK_WHOLE_SIZE, 0, &map)); memset(map, 0xCD, (size_t)W * H * bpp);
    VkCommandBufferAllocateInfo ca = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; VKC(vkAllocateCommandBuffers(g_dev, &ca, &cb));
    VkCommandBufferBeginInfo bgi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; VKC(vkBeginCommandBuffer(cb, &bgi));
    VkClearValue cv[2]; memset(cv, 0, sizeof cv); memcpy(cv[0].color.float32, clear, 16);
    VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { W, H } }, .clearValueCount = 2, .pClearValues = cv };
    vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE); vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); vkCmdDraw(cb, nverts, 1, 0, 0); vkCmdEndRenderPass(cb);
    VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
    vkCmdCopyImageToBuffer(cb, out_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &cp);
    VKC(vkEndCommandBuffer(cb));
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    VKC(vkQueueSubmit(g_q, 1, &si, VK_NULL_HANDLE)); VKC(vkQueueWaitIdle(g_q));
    memcpy(out, map, (size_t)W * H * bpp);
    vkFreeCommandBuffers(g_dev, g_pool, 1, &cb); vkDestroyBuffer(g_dev, rb, NULL); vkFreeMemory(g_dev, rm, NULL); vkDestroyFramebuffer(g_dev, fb, NULL);
    return 0;
}
/* barycentric position of the pixel centre against a triangle (window coordinates): +1 strictly inside (margin), -1 strictly outside, 0 near an edge */
static int where(const float t[3][2], int px, int py) {
    float x = px + 0.5f, y = py + 0.5f;
    float d = (t[1][1] - t[2][1]) * (t[0][0] - t[2][0]) + (t[2][0] - t[1][0]) * (t[0][1] - t[2][1]);
    float l0 = ((t[1][1] - t[2][1]) * (x - t[2][0]) + (t[2][0] - t[1][0]) * (y - t[2][1])) / d, l1 = ((t[2][1] - t[0][1]) * (x - t[2][0]) + (t[0][0] - t[2][0]) * (y - t[2][1])) / d, l2 = 1.0f - l0 - l1;
    float mn = fminf(l0, fminf(l1, l2)); return mn > 0.02f ? 1 : mn < -0.02f ? -1 : 0;
}
static float area(const float t[3][2]) { double s = 0; for (int i = 0; i < 3; i++) { int j = (i + 1) % 3; s += (double)t[i][0] * t[j][1] - (double)t[j][0] * t[i][1]; } return (float)(-0.5 * s); }

static int part_a(const uint32_t *fs, size_t fs_bytes) {
    static const float TA[3][2] = { { 4, 1 }, { 1, 13 }, { 7, 13 } }, TB[3][2] = { { 12, 1 }, { 15, 13 }, { 9, 13 } };
    CHECK(area(TA) > 0 && area(TB) < 0 && fabsf(area(TA)) == 36.0f && fabsf(area(TB)) == 36.0f, "Vulkan signed areas: A = %+g (front under CCW), B = %+g (back under CCW)", area(TA), area(TB));
    rp_cfg_t rc = { VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, 0 }; VkRenderPass rp = mkrp(&rc);
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; VkPipelineLayout pl; VKC(vkCreatePipelineLayout(g_dev, &pli, NULL, &pl));
    static const struct { const char *name; VkCullModeFlags cull; VkFrontFace ff; int a_state, b_state; } cases[] = {   /* state: 0 clear colour, 1 front (255,0,0,0), 2 back (0,0,0,0) */
        { "cull none, frontFace CCW", VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, 1, 2 },
        { "cull none, frontFace CW", VK_CULL_MODE_NONE, VK_FRONT_FACE_CLOCKWISE, 2, 1 },
        { "cull BACK, frontFace CCW", VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_COUNTER_CLOCKWISE, 1, 0 },
        { "cull FRONT, frontFace CCW", VK_CULL_MODE_FRONT_BIT, VK_FRONT_FACE_COUNTER_CLOCKWISE, 0, 2 } };
    static const uint8_t COL[3][4] = { { 0, 0, 255, 255 }, { 255, 0, 0, 0 }, { 0, 0, 0, 0 } };
    const float clear[4] = { 0, 0, 1, 1 };
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        pipe_cfg_t pc = { cases[k].cull, cases[k].ff, VK_SAMPLE_COUNT_1_BIT, VK_FALSE };
        VkPipeline pipe = mkpipe(rp, pl, k_vs_tris, sizeof k_vs_tris, fs, fs_bytes, &pc); if (!pipe) { printf("FAIL: pipeline (%s)\n", cases[k].name); return 1; }
        img_t im; if (mkimg(&im, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return 1;
        uint8_t px[W * H * 4]; if (render(rp, pipe, 6, clear, &im, NULL, im.img, 4, px)) return 1;
        unsigned in_ok = 0, in_bad = 0, out_ok = 0, out_bad = 0; char first[160] = "";
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            int wa = where(TA, x, y), wb = where(TB, x, y); int want = -1;
            if (wa > 0) want = cases[k].a_state; else if (wb > 0) want = cases[k].b_state; else if (wa < 0 && wb < 0) want = 0;
            if (want < 0) continue;
            const uint8_t *p = &px[(y * W + x) * 4]; int ok = !memcmp(p, COL[want], 4);
            if (want == 0) { out_ok += ok; out_bad += !ok; } else { in_ok += ok; in_bad += !ok; }
            if (!ok && !first[0]) snprintf(first, sizeof first, "pixel (%d,%d) = %u,%u,%u,%u want state %d", x, y, p[0], p[1], p[2], p[3], want);
        }
        CHECK(in_bad == 0 && out_bad == 0 && in_ok >= 30u * ((cases[k].a_state != 0) + (cases[k].b_state != 0)), "%s: %u interior pixels as expected, %u outside pixels untouched (%u wrong inside, %u wrong outside) %s", cases[k].name, in_ok, out_ok, in_bad, out_bad, first);
        rmimg(&im); vkDestroyPipeline(g_dev, pipe, NULL);
    }
    vkDestroyPipelineLayout(g_dev, pl, NULL); vkDestroyRenderPass(g_dev, rp, NULL);
    return 0;
}
static int part_b(const uint32_t *fs, size_t fs_bytes, VkPhysicalDeviceFeatures feat) {
    if (!feat.sampleRateShading) { printf("SKIP-B: sampleRateShading not supported: per-sample ids host-unverifiable\n"); return 0; }
    VkImageFormatProperties ifp; VkFormat f = VK_FORMAT_R16G16B16A16_SFLOAT;
    if (vkGetPhysicalDeviceImageFormatProperties(g_pd, f, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, 0, &ifp) != VK_SUCCESS || !(ifp.sampleCounts & VK_SAMPLE_COUNT_4_BIT)) {
        printf("SKIP-B: no 4x RGBA16F colour attachment: per-sample ids host-unverifiable\n"); return 0; }
    rp_cfg_t rc = { f, VK_SAMPLE_COUNT_4_BIT, 1 }; VkRenderPass rp = mkrp(&rc); if (!rp) { printf("SKIP-B: no multisample resolve render pass: host-unverifiable\n"); return 0; }
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; VkPipelineLayout pl; VKC(vkCreatePipelineLayout(g_dev, &pli, NULL, &pl));
    const float clear[4] = { 0, 0, 0, 0 };
    for (int sh = 0; sh < 2; sh++) {
        pipe_cfg_t pc = { VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, VK_SAMPLE_COUNT_4_BIT, sh ? VK_TRUE : VK_FALSE };
        VkPipeline pipe = mkpipe(rp, pl, k_vs_full, sizeof k_vs_full, fs, fs_bytes, &pc); if (!pipe) { printf("FAIL: MSAA pipeline (sampleShadingEnable = %d)\n", sh); g_fail++; continue; }
        img_t msaa, res; if (mkimg(&msaa, f, VK_SAMPLE_COUNT_4_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) && 0) return 1;
        if (mkimg(&msaa, f, VK_SAMPLE_COUNT_4_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) return 1;
        if (mkimg(&res, f, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return 1;
        uint8_t px[W * H * 8]; if (render(rp, pipe, 3, clear, &msaa, &res, res.img, 8, px)) return 1;
        static const uint8_t WANT[8] = { 0x00, 0x3e, 0x00, 0x43, 0, 0, 0, 0 };   /* R = 1.5 (0x3E00), G = 3.5 (0x4300), B = A = 0 */
        unsigned good = 0; char first[120] = ""; for (int i = 0; i < W * H; i++) { if (!memcmp(&px[i * 8], WANT, 8)) good++; else if (!first[0]) snprintf(first, sizeof first, "pixel %d = %02x%02x %02x%02x %02x%02x %02x%02x", i, px[i*8+1], px[i*8], px[i*8+3], px[i*8+2], px[i*8+5], px[i*8+4], px[i*8+7], px[i*8+6]); }
        CHECK(good == (unsigned)(W * H), "4x MSAA, sampleShadingEnable = %d: %u of %d pixels resolve to R = 1.5, G = 3.5 (sample ids 0..3, each shaded once) %s", sh, good, W * H, first);
        rmimg(&msaa); rmimg(&res); vkDestroyPipeline(g_dev, pipe, NULL);
    }
    vkDestroyPipelineLayout(g_dev, pl, NULL); vkDestroyRenderPass(g_dev, rp, NULL);
    return 0;
}

static double h2f_exact(uint16_t h) {   /* half -> double (finite values only) */
    int e = (h >> 10) & 31, m = h & 1023; double v = e == 0 ? ldexp(m, -24) : ldexp(1024 + m, e - 25); return (h & 0x8000) ? -v : v;
}
static int part_c(const uint32_t *fs, size_t fs_bytes, VkPhysicalDeviceFeatures feat) {
    VkImageFormatProperties ifp; VkFormat f = VK_FORMAT_R16G16B16A16_SFLOAT;
    if (vkGetPhysicalDeviceImageFormatProperties(g_pd, f, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, 0, &ifp) != VK_SUCCESS || !(ifp.sampleCounts & VK_SAMPLE_COUNT_4_BIT)) {
        printf("SKIP-C: no 4x RGBA16F colour attachment: sample_mask rendering host-unverifiable\n"); return 0; }
    rp_cfg_t rc = { f, VK_SAMPLE_COUNT_4_BIT, 1 }; VkRenderPass rp = mkrp(&rc); if (!rp) { printf("SKIP-C: no multisample resolve render pass: host-unverifiable\n"); return 0; }
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; VkPipelineLayout pl; VKC(vkCreatePipelineLayout(g_dev, &pli, NULL, &pl));
    const float clear[4] = { 0, 0, 0, 0 };
    for (int sh = 0; sh < 2; sh++) {
        if (sh && !feat.sampleRateShading) { printf("SKIP-C: sampleRateShading not supported: the per-sample half is host-unverifiable\n"); continue; }
        pipe_cfg_t pc = { VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, VK_SAMPLE_COUNT_4_BIT, sh ? VK_TRUE : VK_FALSE };
        VkPipeline pipe = mkpipe(rp, pl, k_vs_full, sizeof k_vs_full, fs, fs_bytes, &pc); if (!pipe) { printf("FAIL: MSAA sample_mask pipeline (sampleShadingEnable = %d)\n", sh); g_fail++; continue; }
        img_t msaa, res; if (mkimg(&msaa, f, VK_SAMPLE_COUNT_4_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) return 1;
        if (mkimg(&res, f, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return 1;
        uint8_t px[W * H * 8]; if (render(rp, pipe, 3, clear, &msaa, &res, res.img, 8, px)) return 1;
        if (getenv("LAGFX_FS_DUMP")) { for (int i = 0; i < W * H; i++) printf("%04x%s", px[i*8] | (px[i*8+1] << 8), (i & 15) == 15 ? "\n" : " "); }
        /* Expected resolved R (half bits). Fully covered pixel, no sample shading: 15 (0x4B80). Sample shading: (1 + 2 + 4 + 8) / 4 = 3.75 (0x4380). The covering triangle extends past the viewport and
         * is clipped into two triangles that share a diagonal; on the pixels of that diagonal the four samples may be split between the two primitives, each fragment seeing only the mask of ITS samples.
         * Allowed values there (no sample shading): a subset S (mask m) shaded by one primitive, the rest (mask 15 - m) by the other: R = (m * |S| + (15 - m) * (4 - |S|)) / 4. Every other pixel: exactly 15. */
        unsigned good = 0, diag = 0; char first[120] = "";
        for (int i = 0; i < W * H; i++) {
            uint16_t h = (uint16_t)(px[i * 8] | (px[i * 8 + 1] << 8)); int ok = 0; int on_diag = (i / W) == (i % W);
            for (int k = 2; k < 8; k++) if (px[i * 8 + k]) ok = -1;   /* G = B = A = 0 */
            if (ok == 0) {
                if (sh) ok = h == 0x4380;
                else if (!on_diag) ok = h == 0x4b80;
                else { for (unsigned m = 0; m < 16 && !ok; m++) { unsigned n = (unsigned)__builtin_popcount(m); double v = (m * (double)n + (15 - m) * (double)(4 - n)) / 4.0; if (h2f_exact(h) == v) ok = 1; } diag += ok; }
            } else ok = 0;
            if (ok) good++; else if (!first[0]) snprintf(first, sizeof first, "pixel %d = %02x%02x %02x%02x %02x%02x %02x%02x", i, px[i*8+1], px[i*8], px[i*8+3], px[i*8+2], px[i*8+5], px[i*8+4], px[i*8+7], px[i*8+6]);
        }
        CHECK(good == (unsigned)(W * H), "4x MSAA, sampleShadingEnable = %d: %u of %d pixels resolve to R = %s (SampleMask input, %s; %u diagonal pixel(s) split between the two clipped triangles) %s", sh, good, W * H, sh ? "3.75 (masks 1 2 4 8)" : "15 (mask 0xF)", sh ? "per-sample reading INFERRED" : "fully covered pixel", diag, first);
        rmimg(&msaa); rmimg(&res); vkDestroyPipeline(g_dev, pipe, NULL);
    }
    vkDestroyPipelineLayout(g_dev, pl, NULL); vkDestroyRenderPass(g_dev, rp, NULL);
    return 0;
}

int main(void) {
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "face-sample", .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    if (vkCreateInstance(&ici, NULL, &g_inst) != VK_SUCCESS) { puts("SKIP: no Vulkan instance"); return 77; }
    uint32_t nd = 0; vkEnumeratePhysicalDevices(g_inst, &nd, NULL); if (!nd) { puts("SKIP: no Vulkan device"); return 77; }
    VkPhysicalDevice *pds = malloc(nd * sizeof *pds); vkEnumeratePhysicalDevices(g_inst, &nd, pds); g_pd = pds[0];
    for (uint32_t i = 0; i < nd; i++) { VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pds[i], &pr); if (pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { g_pd = pds[i]; break; } }
    VkPhysicalDeviceFeatures have; vkGetPhysicalDeviceFeatures(g_pd, &have);
    VkPhysicalDeviceFeatures en = { .shaderInt64 = have.shaderInt64, .sampleRateShading = have.sampleRateShading };
    if (!have.shaderInt64) { puts("SKIP: no shaderInt64 (the hand-written fixtures index with i64)"); return 77; }
    float prio = 1.0f; VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci, .pEnabledFeatures = &en };
    VKC(vkCreateDevice(g_pd, &dci, NULL, &g_dev)); vkGetDeviceQueue(g_dev, 0, 0, &g_q);
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0 }; VKC(vkCreateCommandPool(g_dev, &cpi, NULL, &g_pool));
    lagfx_stage_keys_t vk; memset(&vk, 0, sizeof vk); lagfx_air_module_t *vm = open_fix("metalref-air/s3f_vtx_prims_apple.air.bc");
    if (!lagfx_air_stage_keys(vm, true, &vk)) { printf("FAIL: no vertex keys\n"); return 1; }
    uint8_t *ff_spv = NULL, *sid_spv = NULL, *sm_spv = NULL; size_t ff_n = 0, sid_n = 0, sm_n = 0;
    CHECK(lagfx_air2spv_translate_module_ex(open_fix("msaa_front_facing_fragment.air.bc"), &vk, &ff_spv, &ff_n) == LAGFX_OK && ff_spv, "front_facing fragment translates");
    CHECK(lagfx_air2spv_translate_module_ex(open_fix("face_sample_id_pack_fragment.air.bc"), &vk, &sid_spv, &sid_n) == LAGFX_OK && sid_spv, "sample_id (sid, sid * sid) fragment translates");
    CHECK(lagfx_air2spv_translate_module_ex(open_fix("msaa_sample_mask_in_fragment.air.bc"), &vk, &sm_spv, &sm_n) == LAGFX_OK && sm_spv, "sample_mask (float(mask)) fragment translates");
    if (getenv("LAGFX_FS_SPV")) { FILE *o = fopen(getenv("LAGFX_FS_SPV"), "wb"); if (o) { fwrite(sm_spv, 1, sm_n, o); fclose(o); } }
    if (g_fail) return 1;
    if (part_a((const uint32_t *)(const void *)ff_spv, ff_n)) return 1;
    if (part_b((const uint32_t *)(const void *)sid_spv, sid_n, have)) return 1;
    if (part_c((const uint32_t *)(const void *)sm_spv, sm_n, have)) return 1;
    printf("%s (%d failure(s))\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : 0;
}
