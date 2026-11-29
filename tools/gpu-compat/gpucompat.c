/* gpucompat - driver-independent end-to-end GPU compat probe (no lagfx code involved, so a failure is the driver / device, not our translation).
 * Each case: record -> vkQueueSubmit -> bounded fence wait -> readback -> pixel compare. A case ends as exactly one of
 *   PASS | FAIL(pixels differ) | FENCE_TIMEOUT | DEVICE_LOST | UNSUPPORTED | ERROR.
 * Cases: basic (draw), fbfetch_rp (render-pass input attachment + self-dependency, 2 ordered draws), fbfetch_lr (dynamic rendering local read,
 * VK_KHR_dynamic_rendering_local_read, 2 ordered draws), sg_fs / sg_fs_pin32 (fragment shader subgroup size / ballot / shuffle / add, optionally pinned to 32).
 * usage: gpucompat [-d device_index] [-t fence_timeout_ms] [-v]     exit 0 = no FAIL/TIMEOUT/LOST/ERROR (UNSUPPORTED is not a failure)
 * ICD is chosen by the loader (VK_ICD_FILENAMES / VK_DRIVER_FILES); on Android it links the system libvulkan.  SPDX-License-Identifier: MIT */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "spv.h"

/* VK_KHR_dynamic_rendering_local_read / Vulkan 1.4 declared locally with their registry values, so this builds against older vulkan headers (NDK, distro) */
#define GC_ST_LR_FEATURES   ((VkStructureType)1000232000)
#define GC_ST_LR_INDEX_INFO ((VkStructureType)1000232002)
#define GC_LAYOUT_LOCAL_READ ((VkImageLayout)1000232000)
typedef struct { VkStructureType sType; void *pNext; VkBool32 dynamicRenderingLocalRead; } GcLrFeatures;
typedef struct { VkStructureType sType; const void *pNext; uint32_t colorAttachmentCount; const uint32_t *pColorAttachmentInputIndices; const uint32_t *pDepthInputAttachmentIndex; const uint32_t *pStencilInputAttachmentIndex; } GcLrIndexInfo;

#define W 64
#define H 64
static VkInstance inst; static VkPhysicalDevice phys; static VkDevice dev; static VkQueue q; static uint32_t qfi;
static VkCommandPool pool; static int verbose; static uint64_t tmo_ns = 5000000000ull;
static uint32_t api; static int have_lr, have_dr, have_sgc;
static VkPhysicalDeviceSubgroupSizeControlProperties sgcp;
static VkPhysicalDeviceSubgroupProperties sgp;
static int nfail;

typedef struct { VkImage img; VkDeviceMemory imem; VkImageView view; VkBuffer buf; VkDeviceMemory bmem; uint8_t *map; } Tgt;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
static int mk_tgt(Tgt *t, VkImageUsageFlags extra) {
    VkImageCreateInfo ic = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, { W, H, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | extra, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED };
    if (vkCreateImage(dev, &ic, 0, &t->img) != VK_SUCCESS) return -1;
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, t->img, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(dev, &ai, 0, &t->imem) != VK_SUCCESS || vkBindImageMemory(dev, t->img, t->imem, 0) != VK_SUCCESS) return -1;
    VkImageViewCreateInfo vc = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, t->img, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {0}, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    if (vkCreateImageView(dev, &vc, 0, &t->view) != VK_SUCCESS) return -1;
    VkBufferCreateInfo bc = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(dev, &bc, 0, &t->buf) != VK_SUCCESS) return -1;
    vkGetBufferMemoryRequirements(dev, t->buf, &mr);
    ai.allocationSize = mr.size; ai.memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(dev, &ai, 0, &t->bmem) != VK_SUCCESS || vkBindBufferMemory(dev, t->buf, t->bmem, 0) != VK_SUCCESS) return -1;
    if (vkMapMemory(dev, t->bmem, 0, VK_WHOLE_SIZE, 0, (void **)&t->map) != VK_SUCCESS) return -1;
    memset(t->map, 0xEE, W * H * 4);   /* sentinel: a draw that never ran leaves 0xEE */
    return 0;
}
static void rm_tgt(Tgt *t) {
    if (t->view) vkDestroyImageView(dev, t->view, 0); if (t->img) vkDestroyImage(dev, t->img, 0); if (t->imem) vkFreeMemory(dev, t->imem, 0);
    if (t->buf) vkDestroyBuffer(dev, t->buf, 0); if (t->bmem) vkFreeMemory(dev, t->bmem, 0); memset(t, 0, sizeof *t);
}
static VkShaderModule mod(const uint32_t *c, size_t bytes) {
    VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, bytes, c }; VkShaderModule m = 0;
    return vkCreateShaderModule(dev, &mi, 0, &m) == VK_SUCCESS ? m : 0;
}
#define MOD(a) mod(a, sizeof a)

static void copy_out(VkCommandBuffer cb, Tgt *t, VkImageLayout from, VkAccessFlags srcacc, VkPipelineStageFlags srcst) {
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, srcacc, VK_ACCESS_TRANSFER_READ_BIT, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->img, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, srcst, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b);
    VkBufferImageCopy r = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
    vkCmdCopyImageToBuffer(cb, t->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->buf, 1, &r);
    VkBufferMemoryBarrier hb = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t->buf, 0, VK_WHOLE_SIZE };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, 0, 1, &hb, 0, 0);
}
/* submit + bounded fence wait; returns "" on success else the outcome word */
static const char *run(VkCommandBuffer cb) {
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; VkFence f;
    if (vkCreateFence(dev, &fi, 0, &f) != VK_SUCCESS) return "ERROR";
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &cb };
    VkResult r = vkQueueSubmit(q, 1, &si, f);
    if (r == VK_ERROR_DEVICE_LOST) { vkDestroyFence(dev, f, 0); return "DEVICE_LOST"; }
    if (r != VK_SUCCESS) { vkDestroyFence(dev, f, 0); return "ERROR"; }
    r = vkWaitForFences(dev, 1, &f, VK_TRUE, tmo_ns);
    const char *o = r == VK_SUCCESS ? "" : r == VK_TIMEOUT ? "FENCE_TIMEOUT" : r == VK_ERROR_DEVICE_LOST ? "DEVICE_LOST" : "ERROR";
    if (r == VK_SUCCESS) vkDestroyFence(dev, f, 0);   /* a timed-out fence is leaked on purpose: destroying a pending one is invalid */
    return o;
}
static void report(const char *name, const char *out, const char *detail) {
    int bad = out[0] && strcmp(out, "UNSUPPORTED");
    printf("%-14s %-13s %s\n", name, out[0] ? out : "PASS", detail ? detail : ""); fflush(stdout); nfail += bad;
}
static int px_check(Tgt *t, int x, int y, int er, int eg, int eb, int ea, char *d, size_t dn) {
    const uint8_t *p = t->map + (y * W + x) * 4; int ok = 1;
    int e[4] = { er, eg, eb, ea };
    for (int i = 0; i < 4; i++) if (e[i] >= 0 && abs(p[i] - e[i]) > 1) ok = 0;
    snprintf(d, dn, "px(%d,%d)=%u,%u,%u,%u expect %d,%d,%d,%d", x, y, p[0], p[1], p[2], p[3], er, eg, eb, ea);
    return ok;
}

static VkPipeline mk_pipe(VkPipelineLayout pl, VkRenderPass rp, const void *dyn_pnext, VkShaderModule vs, VkShaderModule fs, uint32_t pin_fs) {
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO, 0, pin_fs };
    VkPipelineShaderStageCreateInfo st[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main" },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, pin_fs ? &rs : 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main" } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { { 0, 0 }, { W, H } };
    VkPipelineViewportStateCreateInfo vs_ = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, &vp, 1, &sc };
    VkPipelineRasterizationStateCreateInfo rz = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, 0, 0, 0, 0, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, 0, 0, 0, 0, 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, 0, 0, 1, &ba };
    VkGraphicsPipelineCreateInfo gi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, dyn_pnext, 0, 2, st, &vi, &ia, 0, &vs_, &rz, &ms, 0, &cb, 0, pl, rp, 0 };
    VkPipeline p = 0; return vkCreateGraphicsPipelines(dev, 0, 1, &gi, 0, &p) == VK_SUCCESS ? p : 0;
}

/* --- render-pass variants: basic / fbfetch_rp / sg --- */
static void case_rp(const char *name, int kind, uint32_t pin) {
    char d[160] = ""; const char *out = "";
    Tgt t = {0}; VkRenderPass rp = 0; VkDescriptorSetLayout dl = 0; VkPipelineLayout pl = 0; VkDescriptorPool dp = 0; VkFramebuffer fb = 0; VkPipeline pipe = 0;
    VkShaderModule vs = MOD(spv_vert_vert), fs = kind == 0 ? MOD(spv_basic_frag) : kind == 1 ? MOD(spv_fetch_frag) : MOD(spv_sg_frag);
    if (!vs || !fs) { report(name, "ERROR", "shader module rejected"); goto done; }
    if (kind == 2) {
        if (!(sgp.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT) || !(sgp.supportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT) ||
            !(sgp.supportedOperations & VK_SUBGROUP_FEATURE_SHUFFLE_BIT) || !(sgp.supportedOperations & VK_SUBGROUP_FEATURE_ARITHMETIC_BIT)) {
            snprintf(d, sizeof d, "fragment subgroup ops stages=0x%x ops=0x%x", sgp.supportedStages, sgp.supportedOperations); report(name, "UNSUPPORTED", d); goto done; }
        if (pin && !(have_sgc && (sgcp.requiredSubgroupSizeStages & VK_SHADER_STAGE_FRAGMENT_BIT) && sgcp.minSubgroupSize <= pin && sgcp.maxSubgroupSize >= pin)) {
            snprintf(d, sizeof d, "cannot pin FS to %u (min %u max %u requiredStages 0x%x)", pin, have_sgc ? sgcp.minSubgroupSize : 0, have_sgc ? sgcp.maxSubgroupSize : 0, have_sgc ? sgcp.requiredSubgroupSizeStages : 0);
            report(name, "UNSUPPORTED", d); goto done; }
    }
    if (mk_tgt(&t, 0)) { report(name, "ERROR", "target alloc"); goto done; }
    VkAttachmentDescription ad = { 0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL };
    VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_GENERAL };
    VkSubpassDescription sp = { 0, VK_PIPELINE_BIND_POINT_GRAPHICS, kind == 1, &ar, 1, &ar };
    VkSubpassDependency dep[2] = {
        { 0, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT },
        { 0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0 } };
    VkRenderPassCreateInfo rc = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, 1, &ad, 1, &sp, kind == 1 ? 2u : 1u, kind == 1 ? dep : &dep[1] };
    if (vkCreateRenderPass(dev, &rc, 0, &rp) != VK_SUCCESS) { report(name, "ERROR", "render pass"); goto done; }
    VkDescriptorSetLayoutBinding lb = { 0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT };
    VkDescriptorSetLayoutCreateInfo dc = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, kind == 1, &lb };
    vkCreateDescriptorSetLayout(dev, &dc, 0, &dl);
    VkPipelineLayoutCreateInfo lc = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &dl };
    vkCreatePipelineLayout(dev, &lc, 0, &pl);
    VkFramebufferCreateInfo fc = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, rp, 1, &t.view, W, H, 1 };
    vkCreateFramebuffer(dev, &fc, 0, &fb);
    pipe = mk_pipe(pl, rp, 0, vs, fs, pin);
    if (!pipe) { report(name, "ERROR", "pipeline create failed"); goto done; }
    VkDescriptorSet ds = 0;
    if (kind == 1) {
        VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1 };
        VkDescriptorPoolCreateInfo pc = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 1, 1, &ps };
        vkCreateDescriptorPool(dev, &pc, 0, &dp);
        VkDescriptorSetAllocateInfo da = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dp, 1, &dl }; vkAllocateDescriptorSets(dev, &da, &ds);
        VkDescriptorImageInfo ii = { 0, t.view, VK_IMAGE_LAYOUT_GENERAL };
        VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &ii };
        vkUpdateDescriptorSets(dev, 1, &w, 0, 0);
    }
    VkCommandBuffer cb; VkCommandBufferAllocateInfo ca = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    vkAllocateCommandBuffers(dev, &ca, &cb);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; vkBeginCommandBuffer(cb, &bi);
    VkClearValue cv = { .color = { { 0.5f, 0.25f, 0.0f, 1.0f } } };
    VkRenderPassBeginInfo rb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, rp, fb, { { 0, 0 }, { W, H } }, 1, &cv };
    vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    if (ds) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, 0);
    vkCmdDraw(cb, 3, 1, 0, 0);
    if (kind == 1) {
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1, &mb, 0, 0, 0, 0);
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
    vkCmdEndRenderPass(cb);
    VkBufferImageCopy r = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
    vkCmdCopyImageToBuffer(cb, t.img, VK_IMAGE_LAYOUT_GENERAL, t.buf, 1, &r);
    VkBufferMemoryBarrier hb = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t.buf, 0, VK_WHOLE_SIZE };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, 0, 1, &hb, 0, 0);
    vkEndCommandBuffer(cb);
    out = run(cb);
    if (out[0]) { report(name, out, "no readback"); if (strcmp(out, "FENCE_TIMEOUT")) goto done; return; }   /* timeout: leave everything alive (GPU may still use it) */
    if (kind == 0) { int ok = px_check(&t, 7, 9, 64, 128, 191, 255, d, sizeof d) && px_check(&t, 60, 3, 64, 128, 191, 255, d, sizeof d); report(name, ok ? "" : "FAIL", d); }
    else if (kind == 1) { int ok = px_check(&t, 7, 9, 191, 64, 0, 255, d, sizeof d) && px_check(&t, 32, 5, 191, 64, 0, 255, d, sizeof d); report(name, ok ? "" : "FAIL", d); }
    else {   /* subgroup: r = gl_SubgroupSize, g = active lanes, b: 255 = shuffle(0)==0 and add==active in every pixel */
        unsigned hist[256] = {0}, size_min = 255, size_max = 0, bad_b = 0, act_gt = 0, n = 0;
        for (int i = 0; i < W * H; i++) { const uint8_t *p = t.map + i * 4; unsigned sz = p[0]; hist[sz]++; n++; if (sz < size_min) size_min = sz; if (sz > size_max) size_max = sz; if (p[2] < 254) bad_b++; if (p[1] > sz) act_gt++; }
        snprintf(d, sizeof d, "FS gl_SubgroupSize %u..%u (pin=%u) shuffle/add mismatches=%u active>size=%u of %u px", size_min, size_max, pin, bad_b, act_gt, n);
        report(name, (!bad_b && !act_gt && size_min == size_max && size_min != 0xEE && (!pin || size_min == pin)) ? "" : "FAIL", d);
    }
done:
    if (fb) vkDestroyFramebuffer(dev, fb, 0); if (pipe) vkDestroyPipeline(dev, pipe, 0); if (pl) vkDestroyPipelineLayout(dev, pl, 0); if (dl) vkDestroyDescriptorSetLayout(dev, dl, 0);
    if (dp) vkDestroyDescriptorPool(dev, dp, 0); if (rp) vkDestroyRenderPass(dev, rp, 0); rm_tgt(&t); if (vs) vkDestroyShaderModule(dev, vs, 0); if (fs) vkDestroyShaderModule(dev, fs, 0);
}

/* --- dynamic rendering + local read --- */
static void case_lr(void) {
    const char *name = "fbfetch_lr"; char d[160] = ""; const char *out = "";
    if (!have_lr || !have_dr) { report(name, "UNSUPPORTED", "dynamic_rendering_local_read not enabled/supported"); return; }
    PFN_vkCmdBeginRendering beg = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRendering"); if (!beg) beg = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR");
    PFN_vkCmdEndRendering end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRendering"); if (!end) end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR");
    if (!beg || !end) { report(name, "ERROR", "vkCmdBeginRendering missing"); return; }
    Tgt t = {0}; VkDescriptorSetLayout dl = 0; VkPipelineLayout pl = 0; VkDescriptorPool dp = 0; VkPipeline pipe = 0;
    VkShaderModule vs = MOD(spv_vert_vert), fs = MOD(spv_fetch_frag);
    if (mk_tgt(&t, 0)) { report(name, "ERROR", "target alloc"); goto done; }
    VkDescriptorSetLayoutBinding lb = { 0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT };
    VkDescriptorSetLayoutCreateInfo dc = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 1, &lb }; vkCreateDescriptorSetLayout(dev, &dc, 0, &dl);
    VkPipelineLayoutCreateInfo lc = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &dl }; vkCreatePipelineLayout(dev, &lc, 0, &pl);
    VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM; uint32_t idx0 = 0;
    GcLrIndexInfo ia = { GC_ST_LR_INDEX_INFO, 0, 1, &idx0 };
    VkPipelineRenderingCreateInfo pr = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, &ia, 0, 1, &fmt };
    pipe = mk_pipe(pl, 0, &pr, vs, fs, 0);
    if (!pipe) { report(name, "ERROR", "pipeline create failed"); goto done; }
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1 };
    VkDescriptorPoolCreateInfo pc = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 1, 1, &ps }; vkCreateDescriptorPool(dev, &pc, 0, &dp);
    VkDescriptorSet ds; VkDescriptorSetAllocateInfo da = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dp, 1, &dl }; vkAllocateDescriptorSets(dev, &da, &ds);
    VkDescriptorImageInfo ii = { 0, t.view, GC_LAYOUT_LOCAL_READ };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &ii }; vkUpdateDescriptorSets(dev, 1, &w, 0, 0);
    VkCommandBuffer cb; VkCommandBufferAllocateInfo ca = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; vkAllocateCommandBuffers(dev, &ca, &cb);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; vkBeginCommandBuffer(cb, &bi);
    VkImageMemoryBarrier b0 = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GC_LAYOUT_LOCAL_READ, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t.img, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, 0, 0, 0, 1, &b0);
    VkRenderingAttachmentInfo att = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, 0, t.view, GC_LAYOUT_LOCAL_READ, 0, 0, 0, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, { .color = { { 0.5f, 0.25f, 0.0f, 1.0f } } } };
    VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, 0, 0, { { 0, 0 }, { W, H } }, 1, 0, 1, &att };
    beg(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, 0);
    vkCmdDraw(cb, 3, 1, 0, 0);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1, &mb, 0, 0, 0, 0);
    vkCmdDraw(cb, 3, 1, 0, 0);
    end(cb);
    copy_out(cb, &t, GC_LAYOUT_LOCAL_READ, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    vkEndCommandBuffer(cb);
    out = run(cb);
    if (out[0]) { report(name, out, "no readback"); if (strcmp(out, "FENCE_TIMEOUT")) goto done; return; }
    { int ok = px_check(&t, 7, 9, 191, 64, 0, 255, d, sizeof d) && px_check(&t, 32, 5, 191, 64, 0, 255, d, sizeof d); report(name, ok ? "" : "FAIL", d); }
done:
    if (pipe) vkDestroyPipeline(dev, pipe, 0); if (pl) vkDestroyPipelineLayout(dev, pl, 0); if (dl) vkDestroyDescriptorSetLayout(dev, dl, 0); if (dp) vkDestroyDescriptorPool(dev, dp, 0);
    rm_tgt(&t); if (vs) vkDestroyShaderModule(dev, vs, 0); if (fs) vkDestroyShaderModule(dev, fs, 0);
}

static int has_ext(VkExtensionProperties *e, uint32_t n, const char *s) { for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].extensionName, s)) return 1; return 0; }

int main(int argc, char **argv) {
    unsigned di = 0; setvbuf(stdout, 0, _IOLBF, 0);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d") && i + 1 < argc) di = (unsigned)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) tmo_ns = (uint64_t)atoll(argv[++i]) * 1000000ull;
        else if (!strcmp(argv[i], "-v")) verbose = 1;
        else { fprintf(stderr, "usage: %s [-d device] [-t fence_timeout_ms] [-v]\n", argv[0]); return 2; }
    }
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "gpucompat", 1, "none", 1, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ic = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &app };
    if (vkCreateInstance(&ic, 0, &inst) != VK_SUCCESS) { fprintf(stderr, "vkCreateInstance failed\n"); return 2; }
    uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, 0);
    if (di >= n) { fprintf(stderr, "no device %u (have %u)\n", di, n); return 2; }
    VkPhysicalDevice *pd = calloc(n, sizeof *pd); vkEnumeratePhysicalDevices(inst, &n, pd); phys = pd[di]; free(pd);
    VkPhysicalDeviceDriverProperties drv = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
    VkPhysicalDeviceProperties2 pp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &drv };
    vkGetPhysicalDeviceProperties2(phys, &pp); api = pp.properties.apiVersion;
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(phys, 0, &ne, 0); VkExtensionProperties *ex = calloc(ne, sizeof *ex); vkEnumerateDeviceExtensionProperties(phys, 0, &ne, ex);
    int ext_lr = has_ext(ex, ne, "VK_KHR_dynamic_rendering_local_read"), ext_dr = has_ext(ex, ne, "VK_KHR_dynamic_rendering"), ext_sgc = has_ext(ex, ne, "VK_EXT_subgroup_size_control");
    printf("device %u: %s | api %u.%u.%u | driver %s %s | ext local_read=%d dyn_rendering=%d subgroup_size_control=%d\n", di, pp.properties.deviceName, VK_API_VERSION_MAJOR(api), VK_API_VERSION_MINOR(api),
           VK_API_VERSION_PATCH(api), drv.driverName, drv.driverInfo, ext_lr, ext_dr, ext_sgc);
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    GcLrFeatures flr = { GC_ST_LR_FEATURES };
    VkPhysicalDeviceSubgroupSizeControlFeatures fsg = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES };
    VkPhysicalDeviceFeatures2 ff = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    const char *en[4]; uint32_t nen = 0;
    int core13 = api >= VK_API_VERSION_1_3;
    if (core13) { ff.pNext = &f13; } else { ff.pNext = ext_sgc ? (void *)&fsg : 0; }
    if (ext_lr) { if (core13) { flr.pNext = ff.pNext; ff.pNext = &flr; } else { flr.pNext = ff.pNext; ff.pNext = &flr; } }
    VkPhysicalDeviceDynamicRenderingFeatures fdr = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES };
    if (!core13 && ext_dr) { fdr.pNext = ff.pNext; ff.pNext = &fdr; }
    vkGetPhysicalDeviceFeatures2(phys, &ff);
    have_dr = core13 ? f13.dynamicRendering : (ext_dr && fdr.dynamicRendering);
    have_lr = ext_lr && flr.dynamicRenderingLocalRead;
    have_sgc = core13 ? f13.subgroupSizeControl : (ext_sgc && fsg.subgroupSizeControl);
    if (ext_lr && have_lr) en[nen++] = "VK_KHR_dynamic_rendering_local_read";
    if (!core13 && ext_dr && have_dr) en[nen++] = "VK_KHR_dynamic_rendering";
    if (!core13 && ext_sgc && have_sgc) en[nen++] = "VK_EXT_subgroup_size_control";
    if (have_lr && !core13 && ext_dr) { /* local_read depends on dynamic_rendering, already listed */ }
    uint32_t qn = 0; vkGetPhysicalDeviceQueueFamilyProperties(phys, &qn, 0); VkQueueFamilyProperties *qp = calloc(qn, sizeof *qp); vkGetPhysicalDeviceQueueFamilyProperties(phys, &qn, qp);
    for (qfi = 0; qfi < qn; qfi++) if (qp[qfi].queueFlags & VK_QUEUE_GRAPHICS_BIT) break;
    free(qp); if (qfi == qn) { fprintf(stderr, "no graphics queue\n"); return 2; }
    float pr = 1.0f; VkDeviceQueueCreateInfo qc = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, qfi, 1, &pr };
    VkDeviceCreateInfo dc = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, ff.pNext, 0, 1, &qc, 0, 0, nen, en };   /* enable exactly the feature structs we queried (all supported ones set) */
    VkResult r = vkCreateDevice(phys, &dc, 0, &dev);
    if (r != VK_SUCCESS) { fprintf(stderr, "vkCreateDevice failed %d\n", (int)r); return 2; }
    vkGetDeviceQueue(dev, qfi, 0, &q);
    VkCommandPoolCreateInfo cp = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, 0, qfi }; vkCreateCommandPool(dev, &cp, 0, &pool);
    sgcp.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES; sgp.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES; sgp.pNext = have_sgc ? &sgcp : 0;
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &sgp }; vkGetPhysicalDeviceProperties2(phys, &p2);
    printf("subgroup: size=%u stages=0x%x ops=0x%x | size_control=%d min=%u max=%u requiredStages=0x%x\n", sgp.subgroupSize, sgp.supportedStages, sgp.supportedOperations, have_sgc,
           have_sgc ? sgcp.minSubgroupSize : 0, have_sgc ? sgcp.maxSubgroupSize : 0, have_sgc ? sgcp.requiredSubgroupSizeStages : 0);
    case_rp("basic", 0, 0);
    case_rp("fbfetch_rp", 1, 0);
    case_lr();
    case_rp("sg_fs", 2, 0);
    case_rp("sg_fs_pin32", 2, 32);
    printf("RESULT %s (%d failing)\n", nfail ? "FAIL" : "OK", nfail);
    (void)verbose;
    return nfail ? 1 : 0;   /* resources are left to process exit: a timed-out case may still own GPU work */
}
