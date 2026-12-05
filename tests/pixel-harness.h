/* Shared host harness for the lavapipe pixel tests (attachment-preserve-lavapipe, mixed-format-mrt-lavapipe): a W x H image per attachment lives across TWO passes
 * (pass 1 CLEAR + optional draw + STORE, pass 2 LOAD or CLEAR + optional draw + STORE) in one command buffer, on the legacy VkRenderPass path or dynamic rendering, and
 * is read back byte-exact. Blending is always explicitly OFF (blend_set=1, blend_enable=0). DontCare is never used and never asserted.
 * SPDX-License-Identifier: MIT */
#ifndef PIXEL_HARNESS_H
#define PIXEL_HARNESS_H
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include <vulkan/vulkan.h>
#include "arm64-exec-run-shaders.h"
#include "fs-two-output-spv.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#define W 16
#define H 16
#define MEM 4096
static uint8_t g_mem[MEM];
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static struct lagfx_vk_state *g_vk;

static lagfx_device_t *ph_open(void) {
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.opaque = (void *)0xfeedu; dd.shell.create_task = cb_create_task; dd.shell.destroy_task = cb_destroy_task; dd.shell.map_memory = cb_map; dd.shell.unmap_memory = cb_unmap;
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 1;
    char *err = NULL; lagfx_device_t *dv = lagfx_device_new(&dd, &err);
    if (!dv || !dv->vk || !dv->vk->initialized) return NULL;
    g_vk = dv->vk; return dv;
}
static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_vk->phys_device, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    assert(!"no memory type"); return 0;
}
static void mkbuf(VkDeviceSize n, VkBufferUsageFlags u, VkBuffer *b, VkDeviceMemory *m, void **map) {
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u };
    assert(vkCreateBuffer(g_vk->device, &bi, NULL, b) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_vk->device, *b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    assert(vkAllocateMemory(g_vk->device, &ai, NULL, m) == VK_SUCCESS);
    assert(vkBindBufferMemory(g_vk->device, *b, *m, 0) == VK_SUCCESS);
    assert(vkMapMemory(g_vk->device, *m, 0, VK_WHOLE_SIZE, 0, map) == VK_SUCCESS);
}

typedef struct { int natt; VkFormat fmt[2]; unsigned bpp[2]; } ph_cfg_t;
typedef struct { VkAttachmentLoadOp load; VkClearColorValue clear[2]; VkPipeline draw; } ph_pass_t;   /* draw NULL = empty pass */

static VkPipeline ph_pipe(const ph_cfg_t *c, bool legacy, VkRenderPass rp, const uint32_t *fs_spv, size_t fs_bytes) {
    VkDevice dev = g_vk->device; VkShaderModule vs, fs;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_spv, .pCode = k_vs_spv };
    assert(vkCreateShaderModule(dev, &ci, NULL, &vs) == VK_SUCCESS); ci.codeSize = fs_bytes, ci.pCode = fs_spv; assert(vkCreateShaderModule(dev, &ci, NULL, &fs) == VK_SUCCESS);
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    d.vertex_shader = vs, d.fragment_shader = fs, d.layout = g_vk->empty_layout, d.color_format = c->fmt[0];
    d.vertex_spv = k_vs_spv, d.vertex_spv_bytes = sizeof k_vs_spv, d.fragment_spv = fs_spv, d.fragment_spv_bytes = fs_bytes, d.caps_enabled = g_vk->caps_enabled;
    d.n_vtx_inputs = 1, d.vtx_in_loc[0] = 0, d.vtx_in_comp[0] = 2, d.vtx_stride = 8; d.vertex_entry_point = d.fragment_entry_point = "main";
    d.n_color = (uint8_t)c->natt, d.independent_blend = g_vk->have_independent_blend ? 1 : 0, d.masks_valid = 1;
    for (int k = 0; k < c->natt; k++) d.color_formats[k] = c->fmt[k], d.color_write_masks[k] = 0xf;
    d.color_write_mask = 0xf;
    d.blend_set = 1, d.blend_enable = 0;                       /* explicit blend OFF: the pure overwrite / preserve semantics are under test */
    if (legacy) d.render_pass = (uint64_t)(uintptr_t)rp, d.subpass = 0;
    VkPipeline p = VK_NULL_HANDLE; assert(lagfx_pipeline_build(dev, &d, &p) == LAGFX_OK && p); return p;
}
static VkRenderPass ph_rp(const ph_cfg_t *c, VkAttachmentLoadOp load, VkImageLayout initial, VkImageLayout final_) {
    VkAttachmentDescription ad[2]; VkAttachmentReference ar[2];
    for (int k = 0; k < c->natt; k++) { ad[k] = (VkAttachmentDescription){ .format = c->fmt[k], .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = load, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = initial, .finalLayout = final_ }; ar[k] = (VkAttachmentReference){ (uint32_t)k, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }; }
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = (uint32_t)c->natt, .pColorAttachments = ar };
    VkSubpassDependency dep = { .srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT };
    VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = (uint32_t)c->natt, .pAttachments = ad, .subpassCount = 1, .pSubpasses = &sp, .dependencyCount = 1, .pDependencies = &dep };
    VkRenderPass rp; assert(vkCreateRenderPass(g_vk->device, &rpi, NULL, &rp) == VK_SUCCESS); return rp;
}

/* Run pass 1 (always CLEAR + STORE) then pass 2 on the same images; read every attachment back into out[k] (W*H*bpp[k] bytes). The pipelines in p1/p2.draw must have been built for
 * `rp_for_pipes` (legacy) - any pass of the same shape is compatible. */
static void ph_run(const ph_cfg_t *c, bool legacy, const ph_pass_t *p1, const ph_pass_t *p2, VkRenderPass rp_for_pipes, uint8_t *out[2]) {
    VkDevice dev = g_vk->device; VkImage img[2]; VkDeviceMemory im[2]; VkImageView view[2];
    for (int k = 0; k < c->natt; k++) {
        VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = c->fmt[k], .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
        assert(vkCreateImage(dev, &ii, NULL, &img[k]) == VK_SUCCESS);
        VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img[k], &mr);
        VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        assert(vkAllocateMemory(dev, &ai, NULL, &im[k]) == VK_SUCCESS); assert(vkBindImageMemory(dev, img[k], im[k], 0) == VK_SUCCESS);
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img[k], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = c->fmt[k], .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        assert(vkCreateImageView(dev, &vi, NULL, &view[k]) == VK_SUCCESS);
    }
    VkRenderPass rp1 = VK_NULL_HANDLE, rp2 = VK_NULL_HANDLE; VkFramebuffer fb = VK_NULL_HANDLE;
    if (legacy) {
        rp1 = ph_rp(c, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        rp2 = ph_rp(c, p2->load, p2->load == VK_ATTACHMENT_LOAD_OP_LOAD ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp1, .attachmentCount = (uint32_t)c->natt, .pAttachments = view, .width = W, .height = H, .layers = 1 };
        assert(vkCreateFramebuffer(dev, &fi, NULL, &fb) == VK_SUCCESS);
    }
    (void)rp_for_pipes;
    VkBuffer vb, rb[2]; VkDeviceMemory vm, rm[2]; void *vmap, *rmap[2];
    mkbuf(64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb, &vm, &vmap);
    for (int k = 0; k < c->natt; k++) { mkbuf((VkDeviceSize)W * H * c->bpp[k], VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb[k], &rm[k], &rmap[k]); memset(rmap[k], 0xCD, (size_t)W * H * c->bpp[k]); }
    const float tri[6] = { -0.6f, -0.6f, 0.6f, -0.6f, 0.0f, 0.7f }; memcpy(vmap, tri, sizeof tri);
    VkCommandBufferAllocateInfo ca = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_vk->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; assert(vkAllocateCommandBuffers(dev, &ca, &cb) == VK_SUCCESS);
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; assert(vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS);
    VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    PFN_vkCmdBeginRendering begin = NULL; PFN_vkCmdEndRendering end = NULL;
    if (!legacy) {
        begin = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRendering"); if (!begin) begin = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR");
        end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRendering"); if (!end) end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR"); assert(begin && end);
        for (int k = 0; k < c->natt; k++) { VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img[k], .subresourceRange = sr };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &b); }
    }
    const ph_pass_t *ps[2] = { p1, p2 };
    for (int pi = 0; pi < 2; pi++) {
        const ph_pass_t *p = ps[pi]; VkAttachmentLoadOp lop = pi == 0 ? VK_ATTACHMENT_LOAD_OP_CLEAR : p->load;
        if (legacy) {
            VkClearValue cv[2]; for (int k = 0; k < 2; k++) cv[k].color = p->clear[k];
            VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pi == 0 ? rp1 : rp2, .framebuffer = fb, .renderArea = { { 0, 0 }, { W, H } }, .clearValueCount = 2, .pClearValues = cv };
            vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
        } else {
            VkRenderingAttachmentInfo ra[2]; for (int k = 0; k < c->natt; k++) { ra[k] = (VkRenderingAttachmentInfo){ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view[k], .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = lop, .storeOp = VK_ATTACHMENT_STORE_OP_STORE }; ra[k].clearValue.color = p->clear[k]; }
            VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { W, H } }, .layerCount = 1, .colorAttachmentCount = (uint32_t)c->natt, .pColorAttachments = ra }; begin(cb, &ri);
        }
        if (p->draw) {
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p->draw);
            VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { { 0, 0 }, { W, H } }; vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
            VkDeviceSize off = 0; vkCmdBindVertexBuffers(cb, 0, 1, &vb, &off); vkCmdDraw(cb, 3, 1, 0, 0);
        }
        if (legacy) vkCmdEndRenderPass(cb);
        else {
            end(cb);
            VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT };
            if (pi == 0) vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        }
    }
    if (!legacy) for (int k = 0; k < c->natt; k++) { VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img[k], .subresourceRange = sr };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b); }
    for (int k = 0; k < c->natt; k++) { VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } }; vkCmdCopyImageToBuffer(cb, img[k], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb[k], 1, &cp); }
    assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    assert(vkQueueSubmit(g_vk->graphics_queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS); assert(vkQueueWaitIdle(g_vk->graphics_queue) == VK_SUCCESS);
    for (int k = 0; k < c->natt; k++) memcpy(out[k], rmap[k], (size_t)W * H * c->bpp[k]);
    vkFreeCommandBuffers(dev, g_vk->cmd_pool, 1, &cb); vkDestroyBuffer(dev, vb, NULL); vkFreeMemory(dev, vm, NULL);
    for (int k = 0; k < c->natt; k++) { vkDestroyBuffer(dev, rb[k], NULL); vkFreeMemory(dev, rm[k], NULL); vkDestroyImageView(dev, view[k], NULL); vkDestroyImage(dev, img[k], NULL); vkFreeMemory(dev, im[k], NULL); }
    if (fb) vkDestroyFramebuffer(dev, fb, NULL);
    if (rp1) vkDestroyRenderPass(dev, rp1, NULL);
    if (rp2) vkDestroyRenderPass(dev, rp2, NULL);
}
static uint32_t ph_count_eq(const uint8_t *a, const uint8_t *v, unsigned bpp) { uint32_t n = 0; for (int i = 0; i < W * H; i++) n += !memcmp(a + (size_t)i * bpp, v, bpp); return n; }

/* explicit pixel bytes (little endian): colour (0,0,1,1) "blue", (1,0,0,1) "red", (0,1,0,1) "green" */
static const uint8_t BGRA8_BLUE[4] = { 0xff, 0x00, 0x00, 0xff }, BGRA8_RED[4] = { 0x00, 0x00, 0xff, 0xff }, BGRA8_GREEN[4] = { 0x00, 0xff, 0x00, 0xff };
static const uint8_t F16_BLUE[8] = { 0, 0, 0, 0, 0x00, 0x3c, 0x00, 0x3c }, F16_RED[8] = { 0x00, 0x3c, 0, 0, 0, 0, 0x00, 0x3c }, F16_GREEN[8] = { 0, 0, 0x00, 0x3c, 0, 0, 0x00, 0x3c };
#endif
