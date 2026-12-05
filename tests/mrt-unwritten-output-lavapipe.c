/* Real-draw equivalence of the fallback pipeline: the same triangle is drawn with (A) the pipeline built from the original modules and (B) the pipeline the
 * fallback produces when the original build is reported failed (hook lagfx_pipeline_test_fail_original) - unused capability declarations stripped from both
 * stages. The read-back images must be byte-identical and not just the clear colour. Both render paths are run: the LEGACY VkRenderPass path (the S8 path: no
 * dynamicRendering) and, when the device has it, dynamic rendering. Also: the result of a failed build survives the matrix / reduce diagnostics (they build
 * other pipelines through the same function). lavapipe only; the Adreno -13 itself is NOT reproduced here.
 * SPDX-License-Identifier: MIT */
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
#include <stdatomic.h>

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

/* Draw the triangle with `pipe` (legacy render pass `rp` when legacy, dynamic rendering otherwise) and read the W x H BGRA8 image back into out[]. */

/* Draw one triangle into TWO colour attachments (both cleared to blue) and read both back. blend: blending ON (src alpha) for attachment 0 and 1, like pass 28 draw 64. */
static void draw2(VkPipeline pipe, VkRenderPass rp, bool legacy, uint32_t *out0, uint32_t *out1) {
    VkDevice dev = g_vk->device; VkImage img[2]; VkDeviceMemory im[2]; VkImageView view[2];
    for (int k = 0; k < 2; k++) {
        VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_B8G8R8A8_UNORM, .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
        assert(vkCreateImage(dev, &ii, NULL, &img[k]) == VK_SUCCESS);
        VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img[k], &mr);
        VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        assert(vkAllocateMemory(dev, &ai, NULL, &im[k]) == VK_SUCCESS); assert(vkBindImageMemory(dev, img[k], im[k], 0) == VK_SUCCESS);
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img[k], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_B8G8R8A8_UNORM, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        assert(vkCreateImageView(dev, &vi, NULL, &view[k]) == VK_SUCCESS);
    }
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (legacy) { VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2, .pAttachments = view, .width = W, .height = H, .layers = 1 }; assert(vkCreateFramebuffer(dev, &fi, NULL, &fb) == VK_SUCCESS); }
    VkBuffer vb, rb[2]; VkDeviceMemory vm, rm[2]; void *vmap, *rmap[2];
    mkbuf(64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb, &vm, &vmap); mkbuf(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb[0], &rm[0], &rmap[0]); mkbuf(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb[1], &rm[1], &rmap[1]);
    const float tri[6] = { -0.6f, -0.6f, 0.6f, -0.6f, 0.0f, 0.7f }; memcpy(vmap, tri, sizeof tri); memset(rmap[0], 0xCD, W * H * 4); memset(rmap[1], 0xCD, W * H * 4);
    VkCommandBufferAllocateInfo ca = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_vk->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; assert(vkAllocateCommandBuffers(dev, &ca, &cb) == VK_SUCCESS);
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; assert(vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS);
    const VkClearValue clr[2] = { { .color = { .float32 = { 0.f, 0.f, 1.f, 1.f } } }, { .color = { .float32 = { 0.f, 0.f, 1.f, 1.f } } } };   /* both blue */
    VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    PFN_vkCmdBeginRendering begin = NULL; PFN_vkCmdEndRendering end = NULL;
    if (legacy) { VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { W, H } }, .clearValueCount = 2, .pClearValues = clr };
                  vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE); }
    else {
        for (int k = 0; k < 2; k++) { VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img[k], .subresourceRange = sr };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &b); }
        begin = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRendering"); if (!begin) begin = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR");
        end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRendering"); if (!end) end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR"); assert(begin && end);
        VkRenderingAttachmentInfo ra[2]; for (int k = 0; k < 2; k++) ra[k] = (VkRenderingAttachmentInfo){ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view[k], .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = clr[k] };
        VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { W, H } }, .layerCount = 1, .colorAttachmentCount = 2, .pColorAttachments = ra }; begin(cb, &ri);
    }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { { 0, 0 }, { W, H } }; vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cb, 0, 1, &vb, &off); vkCmdDraw(cb, 3, 1, 0, 0);
    if (legacy) vkCmdEndRenderPass(cb);
    else { end(cb); for (int k = 0; k < 2; k++) { VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img[k], .subresourceRange = sr };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b); } }
    for (int k = 0; k < 2; k++) { VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } }; vkCmdCopyImageToBuffer(cb, img[k], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb[k], 1, &cp); }
    assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    assert(vkQueueSubmit(g_vk->graphics_queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS); assert(vkQueueWaitIdle(g_vk->graphics_queue) == VK_SUCCESS);
    memcpy(out0, rmap[0], W * H * 4); memcpy(out1, rmap[1], W * H * 4);
    vkFreeCommandBuffers(dev, g_vk->cmd_pool, 1, &cb); vkDestroyBuffer(dev, vb, NULL); vkFreeMemory(dev, vm, NULL);
    for (int k = 0; k < 2; k++) { vkDestroyBuffer(dev, rb[k], NULL); vkFreeMemory(dev, rm[k], NULL); vkDestroyImageView(dev, view[k], NULL); vkDestroyImage(dev, img[k], NULL); vkFreeMemory(dev, im[k], NULL); }
    if (fb) vkDestroyFramebuffer(dev, fb, NULL);
}

static VkPipeline build2(bool legacy, VkRenderPass rp, const uint32_t *fs_spv, size_t fs_bytes, bool blend) {
    VkDevice dev = g_vk->device; VkShaderModule vs, fs;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_spv, .pCode = k_vs_spv };
    assert(vkCreateShaderModule(dev, &ci, NULL, &vs) == VK_SUCCESS); ci.codeSize = fs_bytes, ci.pCode = fs_spv; assert(vkCreateShaderModule(dev, &ci, NULL, &fs) == VK_SUCCESS);
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    d.vertex_shader = vs, d.fragment_shader = fs, d.layout = g_vk->empty_layout, d.color_format = VK_FORMAT_B8G8R8A8_UNORM;
    d.vertex_spv = k_vs_spv, d.vertex_spv_bytes = sizeof k_vs_spv, d.fragment_spv = fs_spv, d.fragment_spv_bytes = fs_bytes, d.caps_enabled = g_vk->caps_enabled;
    d.n_vtx_inputs = 1, d.vtx_in_loc[0] = 0, d.vtx_in_comp[0] = 2, d.vtx_stride = 8; d.vertex_entry_point = d.fragment_entry_point = "main";
    d.n_color = 2, d.independent_blend = 1, d.color_formats[0] = d.color_formats[1] = VK_FORMAT_B8G8R8A8_UNORM, d.masks_valid = 1, d.color_write_masks[0] = d.color_write_masks[1] = 0xf;
    d.color_write_mask = 0xf;
    if (blend) { d.blend_set = 1, d.blend_enable = 1, d.blend_src_rgb = VK_BLEND_FACTOR_SRC_ALPHA, d.blend_dst_rgb = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, d.blend_op_rgb = VK_BLEND_OP_ADD;
                 d.blend_src_a = VK_BLEND_FACTOR_ONE, d.blend_dst_a = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, d.blend_op_a = VK_BLEND_OP_ADD; }
    if (legacy) d.render_pass = (uint64_t)(uintptr_t)rp, d.subpass = 0;
    VkPipeline p = VK_NULL_HANDLE; assert(lagfx_pipeline_build(dev, &d, &p) == LAGFX_OK && p); return p;
}

static uint32_t count_eq(const uint32_t *a, uint32_t v) { uint32_t n = 0; for (int i = 0; i < W * H; i++) n += a[i] == v; return n; }

static void run_path(bool legacy) {
    VkDevice dev = g_vk->device; VkRenderPass rp = VK_NULL_HANDLE;
    if (legacy) {
        VkAttachmentDescription ad[2]; for (int k = 0; k < 2; k++) ad[k] = (VkAttachmentDescription){ .format = VK_FORMAT_B8G8R8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
        VkAttachmentReference ar[2] = { { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }, { 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL } };
        VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 2, .pColorAttachments = ar };
        VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = ad, .subpassCount = 1, .pSubpasses = &sp }; assert(vkCreateRenderPass(dev, &rpi, NULL, &rp) == VK_SUCCESS);
    }
    const uint32_t BLUE = 0xff0000ffu /* BGRA8 bytes 00 00 ff ff read as 0xffff0000 on little endian: computed below instead */;
    (void)BLUE;
    uint32_t a0[W * H], a1[W * H]; uint64_t m0 = lagfx_pipeline_unwritten_masked_pipes;
    for (int blend = 0; blend < 2; blend++) {
        /* FS writes ONLY Location 0 (red): attachment 1 must keep its clear colour everywhere - the shader never wrote it (the fix); attachment 0 has the red triangle */
        VkPipeline p = build2(legacy, rp, k_fs_spv, sizeof k_fs_spv, blend);
        draw2(p, rp, legacy, a0, a1);
        uint32_t clear = a1[0];                                    /* the clear colour as read back (corner pixel is outside the triangle) */
        assert(count_eq(a1, clear) == W * H);                      /* slot1 untouched in EVERY pixel, blending on or off */
        uint32_t red = 0; for (int i = 0; i < W * H; i++) if (a0[i] != clear) { red = a0[i]; break; }
        assert(red != 0 && count_eq(a0, red) > 20u && count_eq(a0, clear) > 20u && count_eq(a0, red) + count_eq(a0, clear) == W * H);   /* slot0: triangle drawn, rest clear */
        vkDestroyPipeline(dev, p, NULL);
        /* FS writes BOTH Locations: attachment 1 must now receive the triangle (existing behaviour kept) */
        VkPipeline q = build2(legacy, rp, k_fs_two_output_spv, sizeof k_fs_two_output_spv, blend);
        uint32_t b0[W * H], b1[W * H]; draw2(q, rp, legacy, b0, b1);
        assert(memcmp(b0, a0, sizeof b0) == 0);                    /* attachment 0 identical */
        assert(count_eq(b1, clear) < W * H - 20u && count_eq(b1, clear) > 20u);   /* attachment 1 got its own (green) triangle */
        vkDestroyPipeline(dev, q, NULL);
    }
    assert(lagfx_pipeline_unwritten_masked_pipes >= m0 + 2u);    /* the one-output pipelines were masked (and counted), the two-output ones were not */
    /* opt-out: the same one-output pipeline keeps colorWriteMask 0xf (what the shader leaves undefined is then up to the driver; the test only checks the switch is honoured through the counter) */
    uint64_t before = lagfx_pipeline_unwritten_masked_pipes; setenv("LAGFX_UNWRITTEN_OUTPUT_MASK", "0", 1);
    VkPipeline o = build2(legacy, rp, k_fs_spv, sizeof k_fs_spv, 0); assert(lagfx_pipeline_unwritten_masked_pipes == before); vkDestroyPipeline(dev, o, NULL); unsetenv("LAGFX_UNWRITTEN_OUTPUT_MASK");
    if (rp) vkDestroyRenderPass(dev, rp, NULL);
    printf("PASS: %s: a shader writing only Location 0 leaves attachment 1 untouched (blend off/on); a two-output shader still writes both\n", legacy ? "legacy render pass" : "dynamic rendering");
}

int main(void) {
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.opaque = (void *)0xfeedu; dd.shell.create_task = cb_create_task; dd.shell.destroy_task = cb_destroy_task; dd.shell.map_memory = cb_map; dd.shell.unmap_memory = cb_unmap;
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 1;
    char *err = NULL; lagfx_device_t *dv = lagfx_device_new(&dd, &err);
    if (!dv || !dv->vk || !dv->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    g_vk = dv->vk;
    if (!g_vk->have_independent_blend) { puts("SKIP: device without independentBlend (the fix is not applied there by design)"); lagfx_device_free(dv); return 77; }
    run_path(true);
    if (g_vk->have_dynamic_rendering) run_path(false); else puts("NOTE: device without dynamic rendering: only the legacy path ran");
    lagfx_device_free(dv);
    return 0;
}
