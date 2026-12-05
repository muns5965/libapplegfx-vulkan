/* SPDX-License-Identifier: MIT */
/* Legacy VkRenderPass framebuffer fetch: PIXEL accuracy against a CPU reference (lavapipe; the legacy backend is forced, as it is the default on a device with dynamicRendering
 * but no local read (Adreno 740) and the only path on the Adreno 730 devices).
 *
 * One pass, two colour attachments, a fetch_mask exactly as the ARM64 path computes it (lagfx_legacy_fetch_mask), a fragment shader that reads input attachment F and writes
 * o0 = o1 = vec4(prev.rgb * 0.5 + 0.125, 1); the colour write mask of the NON-fetch slot is 0 (it must keep its clear). Two draws separated by the same-pixel barrier lagfx records
 * between draws, so draw 2 must see draw 1's write (read-after-write through the self-dependency):
 *     fetch slot clear (0.5, 0.25, 1.0) -> draw 1 (0.375, 0.25, 0.625) -> draw 2 (0.3125, 0.25, 0.4375);   other slot stays (0.25, 0.75, 0.5).
 * Matrix: format BGRA8 / RGBA16F  x  fetch slot 0 / 1 (a fetch of a NON-ZERO render target)  x  load CLEAR / LOAD (a previous pass left the value)  x  depth attachment absent / present.
 * Tolerances: BGRA8 +-2/255 (UNORM rounding of the model), RGBA16F +-1/512.
 *
 * NOT proven here: that Adreno's driver orders the draws (the barrier is the contract; lavapipe executes in order anyway), the dynamic-rendering local-read path (different shader
 * interface; it has its own tests), multisampled fetch (refused on legacy, see vulkan-render-desc-unit), DontCare contents (undefined by definition, never asserted). */
#include "vulkan/instance.h"
#include "vulkan/render_pass.h"
#include "vulkan/command.h"
#include "validation-control.h"
#include "libapplegfx-vulkan.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "legacy-fetch-shaders.h"           /* k_vs_fbf_spv: fullscreen triangle from gl_VertexIndex */
#include "legacy-fetch-accuracy-shaders.h"  /* k_fs_acc0_spv / k_fs_acc1_spv */

static int g_fail;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s (line %d)\n", m, __LINE__); g_fail++; } } while (0)

#ifdef LAGFX_HAVE_VULKAN
#define N 16
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; } img_t;
typedef struct { VkFormat fmt; unsigned bpp; int fslot; bool load_variant; bool depth; } cfg_t;

static uint32_t memtype(VkPhysicalDevice pd, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
static bool img_make(struct lagfx_vk_state *vk, VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags asp, img_t *o) {
    memset(o, 0, sizeof *o);
    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt, .extent = { N, N, 1 }, .mipLevels = 1, .arrayLayers = 1,
                             .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    if (vkCreateImage(vk->device, &ii, NULL, &o->img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(vk->device, o->img, &mr);
    uint32_t mt = memtype(vk->phys_device, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT); if (mt == UINT32_MAX) mt = memtype(vk->phys_device, mr.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = { asp, 0, 1, 0, 1 } };
    return mt != UINT32_MAX && vkAllocateMemory(vk->device, &ai, NULL, &o->mem) == VK_SUCCESS && vkBindImageMemory(vk->device, o->img, o->mem, 0) == VK_SUCCESS
        && vkCreateImageView(vk->device, &vi, NULL, &o->view) == VK_SUCCESS;
}
static void img_free(struct lagfx_vk_state *vk, img_t *o) {
    if (o->view) vkDestroyImageView(vk->device, o->view, NULL);
    if (o->img) vkDestroyImage(vk->device, o->img, NULL);
    if (o->mem) vkFreeMemory(vk->device, o->mem, NULL);
}
static bool buf_make(struct lagfx_vk_state *vk, VkDeviceSize n, VkBuffer *b, VkDeviceMemory *m, void **map) {
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    if (vkCreateBuffer(vk->device, &bi, NULL, b) != VK_SUCCESS) return false;
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(vk->device, *b, &mr);
    uint32_t mt = memtype(vk->phys_device, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
    return mt != UINT32_MAX && vkAllocateMemory(vk->device, &ai, NULL, m) == VK_SUCCESS && vkBindBufferMemory(vk->device, *b, *m, 0) == VK_SUCCESS
        && vkMapMemory(vk->device, *m, 0, VK_WHOLE_SIZE, 0, map) == VK_SUCCESS;
}

static bool one_shot(struct lagfx_vk_state *vk, bool (*fn)(struct lagfx_vk_state *, VkCommandBuffer, void *), void *arg) {
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (lagfx_vk_cmdbuf_alloc(vk, &cb) != LAGFX_OK) return false;
    bool ok = false; VkFence f = VK_NULL_HANDLE;
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) goto out;
    if (!fn(vk, cb, arg)) { vkEndCommandBuffer(cb); goto out; }
    if (vkEndCommandBuffer(cb) != VK_SUCCESS) goto out;
    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(vk->device, &fci, NULL, &f) != VK_SUCCESS) goto out;
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    if (vkQueueSubmit(vk->graphics_queue, 1, &si, f) != VK_SUCCESS) goto out;
    ok = vkWaitForFences(vk->device, 1, &f, VK_TRUE, 5000000000ull) == VK_SUCCESS;
    if (!ok && vkDeviceWaitIdle(vk->device) != VK_SUCCESS) return false;   /* leak on purpose when the device cannot be shown idle */
out:
    if (f) vkDestroyFence(vk->device, f, NULL);
    lagfx_vk_cmdbuf_free(vk, cb);
    return ok;
}

typedef struct {
    const cfg_t *c; img_t a[2], dep; VkPipeline pipe; VkPipelineLayout pl; VkDescriptorSet set; VkBuffer rb[2]; lagfx_render_desc_t cd;
} run_t;

static void fill_desc(const run_t *g, lagfx_render_desc_t *d, VkAttachmentLoadOp load, const float cf[4], const float co[4]) {
    memset(d, 0, sizeof *d);
    d->width = N; d->height = N; d->color_count = 2; d->fetch_mask = lagfx_legacy_fetch_mask(&g->cd);
    for (int i = 0; i < 2; i++) {
        const float *cl = i == g->c->fslot ? cf : co;
        d->color[i] = (lagfx_render_attachment_t){ .view = g->a[i].view, .format = g->c->fmt, .samples = VK_SAMPLE_COUNT_1_BIT, .layout = VK_IMAGE_LAYOUT_GENERAL,
                       .load = load, .store = VK_ATTACHMENT_STORE_OP_STORE, .clear = { .color = { .float32 = { cl[0], cl[1], cl[2], cl[3] } } } };
    }
    if (g->c->depth) {
        d->has_depth_stencil = true;
        d->depth_stencil = (lagfx_render_attachment_t){ .view = g->dep.view, .format = VK_FORMAT_D32_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT, .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .load = VK_ATTACHMENT_LOAD_OP_CLEAR, .store = VK_ATTACHMENT_STORE_OP_DONT_CARE, .stencil_load = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencil_store = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .clear = { .depthStencil = { 1.0f, 0 } } };
    }
}

static const float k_cf[4] = { 0.5f, 0.25f, 1.0f, 1.0f }, k_co[4] = { 0.25f, 0.75f, 0.5f, 1.0f };

static bool rec_run(struct lagfx_vk_state *vk, VkCommandBuffer cb, void *arg) {
    run_t *g = arg; const cfg_t *c = g->c;
    VkImageMemoryBarrier ib[3]; uint32_t nb = 0;
    for (int i = 0; i < 2; i++)
        ib[nb++] = (VkImageMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = g->a[i].img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    if (c->depth)
        ib[nb++] = (VkImageMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = g->dep.img, .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, NULL, 0, NULL, nb, ib);
    lagfx_render_desc_t d;
    if (c->load_variant) {   /* pass 1 leaves the clear values in the images; pass 2 LOADs them */
        fill_desc(g, &d, VK_ATTACHMENT_LOAD_OP_CLEAR, k_cf, k_co);
        d.fetch_mask = 0;   /* a pass without fetch: plain GENERAL colour attachments, no input attachments */
        if (lagfx_vk_render_begin_desc(vk, cb, &d) != LAGFX_OK) return false;
        lagfx_vk_render_end(vk, cb);
    }
    fill_desc(g, &d, c->load_variant ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR, k_cf, k_co);
    if (lagfx_vk_render_begin_desc(vk, cb, &d) != LAGFX_OK) return false;
    VkViewport vp = { 0, 0, N, N, 0, 1 }; VkRect2D sc = { { 0, 0 }, { N, N } };
    vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g->pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g->pl, 0, 1, &g->set, 0, NULL);
    vkCmdDraw(cb, 3, 1, 0, 0);
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_DEPENDENCY_BY_REGION_BIT, 1, &mb, 0, NULL, 0, NULL);
    vkCmdDraw(cb, 3, 1, 0, 0);
    lagfx_vk_render_end(vk, cb);
    for (int i = 0; i < 2; i++) {
        VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { N, N, 1 } };
        vkCmdCopyImageToBuffer(cb, g->a[i].img, VK_IMAGE_LAYOUT_GENERAL, g->rb[i], 1, &cp);
    }
    return true;
}

static float half_to_float(uint16_t h) {
    uint32_t s = (h >> 15) & 1u, e = (h >> 10) & 31u, m = h & 1023u;
    float v = e == 0 ? ldexpf((float)m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexpf((float)(m + 1024u), (int)e - 25);
    return s ? -v : v;
}
/* channel c (0 = r) of pixel (x, y) as a float */
static float px_chan(const cfg_t *c, const uint8_t *mem, int x, int y, int ch) {
    const uint8_t *p = mem + ((size_t)y * N + (size_t)x) * c->bpp;
    if (c->fmt == VK_FORMAT_R16G16B16A16_SFLOAT) { uint16_t h; memcpy(&h, p + 2 * ch, 2); return half_to_float(h); }
    static const int bgra[4] = { 2, 1, 0, 3 };   /* B8G8R8A8: memory order b g r a */
    return p[bgra[ch]] / 255.0f;
}
static bool px_close(const cfg_t *c, const uint8_t *mem, int x, int y, const float e[4]) {
    const float tol = c->fmt == VK_FORMAT_R16G16B16A16_SFLOAT ? 1.0f / 512.0f : 2.0f / 255.0f + 1e-4f;
    for (int ch = 0; ch < 4; ch++) { float v = px_chan(c, mem, x, y, ch); if (!(fabsf(v - e[ch]) <= tol)) return false; }
    return true;
}

static void model_step(float v[4]) { v[0] = v[0] * 0.5f + 0.125f; v[1] = v[1] * 0.5f + 0.125f; v[2] = v[2] * 0.5f + 0.125f; v[3] = 1.0f; }

static void run_case(struct lagfx_vk_state *vk, const cfg_t *c) {
    char m[200]; VkDevice dev = vk->device;
    snprintf(m, sizeof m, "%s fetch slot %d, load %s, depth %s", c->fmt == VK_FORMAT_R16G16B16A16_SFLOAT ? "RGBA16F" : "BGRA8", c->fslot, c->load_variant ? "LOAD" : "CLEAR", c->depth ? "yes" : "no");
    run_t g; memset(&g, 0, sizeof g); g.c = c;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkDescriptorPool pool = VK_NULL_HANDLE; VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
    VkDeviceMemory rmem[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE }; void *rmap[2] = { NULL, NULL }; bool made[2] = { false, false };
    bool ok = true;
    for (int i = 0; i < 2 && ok; i++) ok = img_make(vk, c->fmt, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &g.a[i]);
    if (ok && c->depth) ok = img_make(vk, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, &g.dep);
    for (int i = 0; i < 2 && ok; i++) { ok = buf_make(vk, N * N * c->bpp, &g.rb[i], &rmem[i], &rmap[i]); made[i] = ok; }
    if (ok) {
        memset(&g.cd, 0, sizeof g.cd); g.cd.color_count = 2;
        for (int i = 0; i < 2; i++) { g.cd.color[i].format = c->fmt; g.cd.color[i].samples = VK_SAMPLE_COUNT_1_BIT; }
        if (c->depth) { g.cd.has_depth_stencil = true; g.cd.depth_stencil.format = VK_FORMAT_D32_SFLOAT; g.cd.depth_stencil.samples = VK_SAMPLE_COUNT_1_BIT; }
        g.cd.fetch_mask = lagfx_legacy_fetch_mask(&g.cd);
        VkDescriptorSetLayoutBinding lb = { 0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
        VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb };
        VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1 };
        VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps };
        const uint32_t *fsw = c->fslot ? k_fs_acc1_spv : k_fs_acc0_spv; size_t fsb = c->fslot ? sizeof k_fs_acc1_spv : sizeof k_fs_acc0_spv;
        VkShaderModuleCreateInfo vsi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_fbf_spv, .pCode = k_vs_fbf_spv };
        VkShaderModuleCreateInfo fsi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = fsb, .pCode = fsw };
        VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1 };
        ok = vkCreateDescriptorSetLayout(dev, &dli, NULL, &dsl) == VK_SUCCESS;
        pli.pSetLayouts = &dsl;
        ok = ok && vkCreatePipelineLayout(dev, &pli, NULL, &g.pl) == VK_SUCCESS && vkCreateDescriptorPool(dev, &dpi, NULL, &pool) == VK_SUCCESS
                && vkCreateShaderModule(dev, &vsi, NULL, &vs) == VK_SUCCESS && vkCreateShaderModule(dev, &fsi, NULL, &fs) == VK_SUCCESS;
        if (ok) {
            VkDescriptorSetAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &dsl };
            ok = vkAllocateDescriptorSets(dev, &ai, &g.set) == VK_SUCCESS;
        }
        if (ok) {
            VkDescriptorImageInfo ii = { VK_NULL_HANDLE, g.a[c->fslot].view, VK_IMAGE_LAYOUT_GENERAL };
            VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g.set, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .pImageInfo = &ii };
            vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
            VkRenderPass rp = lagfx_vk_render_pass_compat(vk, &g.cd);
            VkPipelineShaderStageCreateInfo st[2] = {
                { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
                { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" } };
            VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
            VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
            VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
            VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
            VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
            VkPipelineDepthStencilStateCreateInfo dss = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };   /* depth test and write off: the attachment is only present */
            VkPipelineColorBlendAttachmentState cba[2] = { { .colorWriteMask = 0 }, { .colorWriteMask = 0 } };
            cba[c->fslot].colorWriteMask = 0xF;   /* the non-fetch slot is masked out and must keep its clear value */
            VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 2, .pAttachments = cba };
            VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
            VkPipelineDynamicStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn };
            VkGraphicsPipelineCreateInfo gi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
                .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &dss, .pColorBlendState = &cbs, .pDynamicState = &ds, .layout = g.pl, .renderPass = rp, .subpass = 0 };
            ok = rp != VK_NULL_HANDLE && vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gi, NULL, &g.pipe) == VK_SUCCESS;
        }
    }
    char t[420]; snprintf(t, sizeof t, "[%s] objects built", m); CHECK(ok, t);
    if (ok) {
        snprintf(t, sizeof t, "[%s] pass records and runs", m);
        bool ran = one_shot(vk, rec_run, &g); CHECK(ran, t);
        if (ran) {
            float want_f[4] = { k_cf[0], k_cf[1], k_cf[2], k_cf[3] }; model_step(want_f); model_step(want_f);   /* draw 1 then draw 2 */
            const uint8_t *fm = rmap[c->fslot], *om = rmap[1 - c->fslot];
            int xs[3] = { 8, 1, 14 }, ys[3] = { 8, 14, 1 };
            bool f_ok = true, o_ok = true;
            for (int k = 0; k < 3; k++) { f_ok = f_ok && px_close(c, fm, xs[k], ys[k], want_f); o_ok = o_ok && px_close(c, om, xs[k], ys[k], k_co); }
            if (!f_ok) printf("  got fetch-slot px(8,8) = %.4f %.4f %.4f %.4f, want %.4f %.4f %.4f %.4f\n", px_chan(c, fm, 8, 8, 0), px_chan(c, fm, 8, 8, 1), px_chan(c, fm, 8, 8, 2), px_chan(c, fm, 8, 8, 3), want_f[0], want_f[1], want_f[2], want_f[3]);
            snprintf(t, sizeof t, "[%s] draw 2 read draw 1's write: f(f(clear)) at three pixels (read-after-write through the self-dependency)", m); CHECK(f_ok, t);
            snprintf(t, sizeof t, "[%s] the masked-out slot kept its value", m); CHECK(o_ok, t);
            if (f_ok && o_ok) printf("PASS: %s\n", m);
        }
    }
    if (g.pipe) vkDestroyPipeline(dev, g.pipe, NULL);
    if (fs) vkDestroyShaderModule(dev, fs, NULL);
    if (vs) vkDestroyShaderModule(dev, vs, NULL);
    if (pool) vkDestroyDescriptorPool(dev, pool, NULL);
    if (g.pl) vkDestroyPipelineLayout(dev, g.pl, NULL);
    if (dsl) vkDestroyDescriptorSetLayout(dev, dsl, NULL);
    for (int i = 0; i < 2; i++) { if (made[i]) vkUnmapMemory(dev, rmem[i]); if (g.rb[i]) vkDestroyBuffer(dev, g.rb[i], NULL); if (rmem[i]) vkFreeMemory(dev, rmem[i], NULL); img_free(vk, &g.a[i]); }
    img_free(vk, &g.dep);
}
#endif

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    printf("no Vulkan build: skip\n"); return 77;
#else
    setenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS", "1", 1);
    struct lagfx_vk_state *vk = NULL; lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { printf("no usable Vulkan device: skip\n"); return 77; }
    CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_LEGACY, "legacy backend forced");
    if (!lagfx_vk_fetch_capable(vk)) { printf("legacy fetch not capable on this device: skip\n"); lagfx_vk_shutdown(vk); return 77; }
    const VkFormat fmts[2] = { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT };
    const unsigned bpps[2] = { 4, 8 };
    for (int f = 0; f < 2; f++) for (int s = 0; s < 2; s++) for (int l = 0; l < 2; l++) for (int d = 0; d < 2; d++) {
        cfg_t c = { fmts[f], bpps[f], s, l != 0, d != 0 };
        run_case(vk, &c);
    }
    CHECK(lagfx_test_validation_expect(vk, "legacy fetch accuracy") == 0, "validation: no unexplained messages");
    lagfx_vk_shutdown(vk);
    printf(g_fail ? "FAILED: %d\n" : "OK\n", g_fail);
    return g_fail ? 1 : 0;
#endif
}
