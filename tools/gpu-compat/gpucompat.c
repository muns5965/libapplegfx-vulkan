/* gpucompat - driver-independent end-to-end GPU compat probe (no lagfx code involved, so a failure is the driver / device, not our translation).
 * Each case: record -> vkQueueSubmit -> bounded fence wait -> readback -> pixel compare. A case ends as exactly one of
 *   PASS | FAIL(pixels differ) | FENCE_TIMEOUT | DEVICE_LOST | UNSUPPORTED | ERROR.
 * Cases: basic (draw), fbfetch_rp (render-pass input attachment + self-dependency, 2 ordered draws), fbfetch_lr (dynamic rendering local read,
 * VK_KHR_dynamic_rendering_local_read, 2 ordered draws), sg_fs / sg_fs_pin32 (fragment shader subgroup size / ballot / shuffle / add, optionally pinned to 32),
 *   fbfetch_none_ref        the fbfetch picture WITHOUT reading the attachment: the fetch shader with its read replaced by 0 (strip.frag) + additive blending, same 2 ordered draws
 *   basic_indexed_instanced vkCmdDrawIndexed from a vertex buffer: 4 instances (per-instance offset + colour), non-zero firstIndex / vertexOffset / firstInstance, every pixel compared
 *   msaa4_resolve_rp        4x colour attachment resolved by the render pass (VkSubpassDescription::pResolveAttachments), a triangle over a clear colour
 *   msaa4_resolve_dr        the same with dynamic rendering (VkRenderingAttachmentInfo::resolveMode AVERAGE / resolveImageView); UNSUPPORTED without dynamicRendering
 *   msaa4_cmdresolve        4x image rendered and stored, then vkCmdResolveImage into a 1x image
 *   MSAA check (all three): every pixel against a CPU classification of the triangle - fully inside = triangle colour, fully outside = clear colour, on an edge = one of the k/4 blends
 *   of the two (the values an equal-weight 4-sample resolve can produce, +-1), and at least one edge pixel strictly between the two colours (0 < k < 4: multisampling really happened).
 *   A sample count the format / framebuffer limits do not offer -> UNSUPPORTED.
 * After the per-case lines (added lines; the per-case lines and the final RESULT line are unchanged and RESULT stays the last line):
 *   gpucompat-cross: <a>==<b>: yes|no|n-a [maxdiff=N differing=N/4096]   for fbfetch_rp / fbfetch_lr / fbfetch_none_ref (yes = no channel differs by more than 1; n-a = a side has no readback)
 *   gpucompat-summary: pass=N fail=N timeout=N lost=N unsupported=N error=N cases=<name:RESULT,...>
 * usage: gpucompat [-d device_index] [-t fence_timeout_ms] [-v]     exit 0 = no FAIL/TIMEOUT/LOST/ERROR (UNSUPPORTED is not a failure)
 * ICD is chosen by the loader (VK_ICD_FILENAMES / VK_DRIVER_FILES); on Android it links the system libvulkan.  SPDX-License-Identifier: MIT */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "spv.h"
#include "p1half_spv.h"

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
static VkPhysicalDeviceLimits limits;
#define GC_MAX_CASES 32
static struct { const char *name; const char *out; } results[GC_MAX_CASES]; static int nresults;
/* readbacks kept for the cross comparison: 0 fbfetch_rp, 1 fbfetch_lr, 2 fbfetch_none_ref */
static uint8_t keep_px[3][W * H * 4]; static int keep_have[3];
static const char *const keep_name[3] = { "fbfetch_rp", "fbfetch_lr", "fbfetch_none_ref" };

typedef struct { VkImage img; VkDeviceMemory imem; VkImageView view; VkBuffer buf; VkDeviceMemory bmem; uint8_t *map; } Tgt;
typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; } Img;      /* an attachment without a readback buffer (the multisampled one) */
typedef struct { VkBuffer buf; VkDeviceMemory mem; uint8_t *map; } Buf;         /* host-visible vertex / index data */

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
static int mk_img(Img *m, VkSampleCountFlagBits samples, VkImageUsageFlags usage) {
    VkImageCreateInfo ic = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, { W, H, 1 }, 1, 1, samples, VK_IMAGE_TILING_OPTIMAL, usage, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED };
    if (vkCreateImage(dev, &ic, 0, &m->img) != VK_SUCCESS) return -1;
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, m->img, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(dev, &ai, 0, &m->mem) != VK_SUCCESS || vkBindImageMemory(dev, m->img, m->mem, 0) != VK_SUCCESS) return -1;
    VkImageViewCreateInfo vc = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, m->img, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {0}, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    return vkCreateImageView(dev, &vc, 0, &m->view) == VK_SUCCESS ? 0 : -1;
}
static void rm_img(Img *m) {
    if (m->view) vkDestroyImageView(dev, m->view, 0);
    if (m->img) vkDestroyImage(dev, m->img, 0);
    if (m->mem) vkFreeMemory(dev, m->mem, 0);
    memset(m, 0, sizeof *m);
}
static int mk_buf(Buf *b, VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo bc = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, size, usage, VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(dev, &bc, 0, &b->buf) != VK_SUCCESS) return -1;
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, b->buf, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(dev, &ai, 0, &b->mem) != VK_SUCCESS || vkBindBufferMemory(dev, b->buf, b->mem, 0) != VK_SUCCESS) return -1;
    return vkMapMemory(dev, b->mem, 0, VK_WHOLE_SIZE, 0, (void **)&b->map) == VK_SUCCESS ? 0 : -1;
}
static void rm_buf(Buf *b) {
    if (b->buf) vkDestroyBuffer(dev, b->buf, 0);
    if (b->mem) vkFreeMemory(dev, b->mem, 0);   /* freeing unmaps */
    memset(b, 0, sizeof *b);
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
    if (nresults < GC_MAX_CASES) { results[nresults].name = name; results[nresults].out = out[0] ? out : "PASS"; nresults++; }
}
static void keep(int slot, const Tgt *t) { memcpy(keep_px[slot], t->map, W * H * 4); keep_have[slot] = 1; }
static int px_check(Tgt *t, int x, int y, int er, int eg, int eb, int ea, char *d, size_t dn) {
    const uint8_t *p = t->map + (y * W + x) * 4; int ok = 1;
    int e[4] = { er, eg, eb, ea };
    for (int i = 0; i < 4; i++) if (e[i] >= 0 && abs(p[i] - e[i]) > 1) ok = 0;
    snprintf(d, dn, "px(%d,%d)=%u,%u,%u,%u expect %d,%d,%d,%d", x, y, p[0], p[1], p[2], p[3], er, eg, eb, ea);
    return ok;
}

/* samples: rasterization samples; geom: vertex buffers of geom.vert (binding 0 per vertex: vec2 position; binding 1 per instance: vec2 offset + vec4 colour); add_blend: ONE + ONE colour and alpha */
typedef struct { VkSampleCountFlagBits samples; int geom; int add_blend; uint32_t pin_fs; } PipeOpt;
#define GEOM_VSTRIDE 8u
#define GEOM_ISTRIDE 24u
static VkPipeline mk_pipe_ex(VkPipelineLayout pl, VkRenderPass rp, const void *dyn_pnext, VkShaderModule vs, VkShaderModule fs, const PipeOpt *o) {
    const uint32_t pin_fs = o->pin_fs;
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO, 0, pin_fs };
    VkPipelineShaderStageCreateInfo st[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main" },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, pin_fs ? &rs : 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main" } };
    VkVertexInputBindingDescription vb[2] = { { 0, GEOM_VSTRIDE, VK_VERTEX_INPUT_RATE_VERTEX }, { 1, GEOM_ISTRIDE, VK_VERTEX_INPUT_RATE_INSTANCE } };
    VkVertexInputAttributeDescription va[3] = { { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 }, { 1, 1, VK_FORMAT_R32G32_SFLOAT, 0 }, { 2, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 8 } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, 0, 0, o->geom ? 2u : 0u, vb, o->geom ? 3u : 0u, va };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { { 0, 0 }, { W, H } };
    VkPipelineViewportStateCreateInfo vs_ = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, &vp, 1, &sc };
    VkPipelineRasterizationStateCreateInfo rz = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, 0, 0, 0, 0, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, 0, 0, 0, 0, 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, o->samples };
    VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 0xF };
    if (o->add_blend) { ba.blendEnable = VK_TRUE; ba.srcColorBlendFactor = ba.dstColorBlendFactor = ba.srcAlphaBlendFactor = ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE; ba.colorBlendOp = ba.alphaBlendOp = VK_BLEND_OP_ADD; }
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, 0, 0, 1, &ba };
    VkGraphicsPipelineCreateInfo gi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, dyn_pnext, 0, 2, st, &vi, &ia, 0, &vs_, &rz, &ms, 0, &cb, 0, pl, rp, 0 };
    VkPipeline p = 0; return vkCreateGraphicsPipelines(dev, 0, 1, &gi, 0, &p) == VK_SUCCESS ? p : 0;
}
static VkPipeline mk_pipe(VkPipelineLayout pl, VkRenderPass rp, const void *dyn_pnext, VkShaderModule vs, VkShaderModule fs, uint32_t pin_fs) {
    PipeOpt o = { VK_SAMPLE_COUNT_1_BIT, 0, 0, pin_fs }; return mk_pipe_ex(pl, rp, dyn_pnext, vs, fs, &o);
}

/* --- render-pass variants: kind 0 basic / 1 fbfetch_rp / 2 sg / 3 fbfetch_none_ref ---
 * kind 3 is the reference for "framebuffer fetch removed": the same clear and the same 2 ordered draws as fbfetch_rp / fbfetch_lr, but nothing reads the attachment. Its fragment shader is fetch.frag
 * with the read replaced by the constant 0 - the rewrite the library's fetch-strip variant applies to a module (lagfx_pipeline_build_fallback variant 2, LAGFX_PIPE_FALLBACK_FETCH_STRIP=1,
 * LAGFX_CAUSE_FETCH_ZERO_DROP) - and the destination term the read supplied comes back through fixed-function ONE + ONE blending. The LIBRARY DOES NOT ADD THAT BLEND: its stripped pipeline is
 * equal to the original only while the attachment reads 0. So "fbfetch_rp==fbfetch_none_ref: yes" says this driver renders the fetch formulation and the fetch-free formulation of one picture
 * alike; it does not say the library's stripped variant is equivalent on content that is not 0. (LAGFX_PIPE_FALLBACK_SINK_INPUT keeps the fetch and only moves loads: nothing to mirror here.) */
static void case_rp(const char *name, int kind, uint32_t pin) {
    char d[160] = ""; const char *out = "";
    Tgt t = {0}; VkRenderPass rp = 0; VkDescriptorSetLayout dl = 0; VkPipelineLayout pl = 0; VkDescriptorPool dp = 0; VkFramebuffer fb = 0; VkPipeline pipe = 0;
    VkShaderModule vs = MOD(spv_vert_vert), fs = kind == 0 ? MOD(spv_basic_frag) : kind == 1 ? MOD(spv_fetch_frag) : kind == 3 ? MOD(spv_strip_frag) : MOD(spv_sg_frag);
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
    { PipeOpt po = { VK_SAMPLE_COUNT_1_BIT, 0, kind == 3, pin }; pipe = mk_pipe_ex(pl, rp, 0, vs, fs, &po); }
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
    if (kind == 3) vkCmdDraw(cb, 3, 1, 0, 0);   /* second ordered draw: blends onto the first, no attachment read, no barrier */
    vkCmdEndRenderPass(cb);
    VkBufferImageCopy r = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
    vkCmdCopyImageToBuffer(cb, t.img, VK_IMAGE_LAYOUT_GENERAL, t.buf, 1, &r);
    VkBufferMemoryBarrier hb = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t.buf, 0, VK_WHOLE_SIZE };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, 0, 1, &hb, 0, 0);
    vkEndCommandBuffer(cb);
    out = run(cb);
    if (out[0]) { report(name, out, "no readback"); if (strcmp(out, "FENCE_TIMEOUT")) goto done; return; }   /* timeout: leave everything alive (GPU may still use it) */
    if (kind == 0) { int ok = px_check(&t, 7, 9, 64, 128, 191, 255, d, sizeof d) && px_check(&t, 60, 3, 64, 128, 191, 255, d, sizeof d); report(name, ok ? "" : "FAIL", d); }
    else if (kind == 1 || kind == 3) { keep(kind == 1 ? 0 : 2, &t); int ok = px_check(&t, 7, 9, 191, 64, 0, 255, d, sizeof d) && px_check(&t, 32, 5, 191, 64, 0, 255, d, sizeof d); report(name, ok ? "" : "FAIL", d); }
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
    { keep(1, &t); int ok = px_check(&t, 7, 9, 191, 64, 0, 255, d, sizeof d) && px_check(&t, 32, 5, 191, 64, 0, 255, d, sizeof d); report(name, ok ? "" : "FAIL", d); }
done:
    if (pipe) vkDestroyPipeline(dev, pipe, 0); if (pl) vkDestroyPipelineLayout(dev, pl, 0); if (dl) vkDestroyDescriptorSetLayout(dev, dl, 0); if (dp) vkDestroyDescriptorPool(dev, dp, 0);
    rm_tgt(&t); if (vs) vkDestroyShaderModule(dev, vs, 0); if (fs) vkDestroyShaderModule(dev, fs, 0);
}

/* fresh one-time-submit command buffer (freed by the case unless its fence timed out) */
static VkCommandBuffer cb_begin(void) {
    VkCommandBuffer cb = 0; VkCommandBufferAllocateInfo ca = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    if (vkAllocateCommandBuffers(dev, &ca, &cb) != VK_SUCCESS) return 0;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    if (vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) { vkFreeCommandBuffers(dev, pool, 1, &cb); return 0; }
    return cb;
}
static void put_f(uint8_t *at, const float *v, int n) { memcpy(at, v, (size_t)n * sizeof(float)); }
#define NDC(px) ((float)(px) / (float)(W / 2) - 1.0f)   /* pixel coordinate -> NDC (W == H); exact for integers, so the rasterizer's fixed-point snap moves nothing */

/* --- basic_indexed_instanced: the draw form of the real workload (indexed + instanced from a vertex buffer). One 16x16 px quad drawn as 4 instances, each with its own offset and colour.
 * firstIndex 2, vertexOffset 1 and firstInstance 1 skip deliberately wrong leading entries: a driver that drops one of the three bases draws the wrong picture. Every pixel is compared. --- */
#define QUAD 16
static const int inst_px[4][2] = { { 4, 4 }, { 40, 6 }, { 8, 42 }, { 44, 44 } };
static const uint8_t inst_col[4][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 255, 255, 0, 255 } };
static void case_inst(void) {
    const char *name = "basic_indexed_instanced"; char d[200] = ""; const char *out = "";
    Tgt t = {0}; Buf b = {0}; VkRenderPass rp = 0; VkPipelineLayout pl = 0; VkFramebuffer fb = 0; VkPipeline pipe = 0; VkCommandBuffer cb = 0;
    VkShaderModule vs = MOD(spv_geom_vert), fs = MOD(spv_col_frag);
    if (!vs || !fs) { report(name, "ERROR", "shader module rejected"); goto done; }
    enum { VOFF = 0, IOFF = 40, NOFF = 64, TOTAL = NOFF + 5 * GEOM_ISTRIDE };   /* 5 vertices | 8 uint16 indices | 5 instances */
    if (mk_tgt(&t, 0) || mk_buf(&b, TOTAL, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) { report(name, "ERROR", "target / buffer alloc"); goto done; }
    const float q1 = NDC(QUAD);
    const float verts[5][2] = { { 0.9f, 0.9f } /* skipped by vertexOffset */, { -1, -1 }, { q1, -1 }, { -1, q1 }, { q1, q1 } };
    const uint16_t idx[8] = { 0, 0 /* skipped by firstIndex */, 0, 1, 2, 2, 1, 3 };
    memset(b.map, 0, TOTAL); memcpy(b.map + VOFF, verts, sizeof verts); memcpy(b.map + IOFF, idx, sizeof idx);
    { const float junk[6] = { 0.25f, 0.25f, 1, 1, 1, 1 }; put_f(b.map + NOFF, junk, 6); }   /* instance 0, skipped by firstInstance: a white quad if it is not */
    for (int i = 0; i < 4; i++) {
        const float in[6] = { (float)inst_px[i][0] / (W / 2), (float)inst_px[i][1] / (H / 2), inst_col[i][0] / 255.0f, inst_col[i][1] / 255.0f, inst_col[i][2] / 255.0f, 1.0f };
        put_f(b.map + NOFF + (i + 1) * GEOM_ISTRIDE, in, 6);
    }
    VkAttachmentDescription ad = { 0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, 1, &ar };
    VkRenderPassCreateInfo rc = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, 1, &ad, 1, &sp };
    VkPipelineLayoutCreateInfo lc = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    if (vkCreateRenderPass(dev, &rc, 0, &rp) != VK_SUCCESS || vkCreatePipelineLayout(dev, &lc, 0, &pl) != VK_SUCCESS) { report(name, "ERROR", "render pass / layout"); goto done; }
    VkFramebufferCreateInfo fc = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, rp, 1, &t.view, W, H, 1 };
    if (vkCreateFramebuffer(dev, &fc, 0, &fb) != VK_SUCCESS) { report(name, "ERROR", "framebuffer"); goto done; }
    { PipeOpt po = { VK_SAMPLE_COUNT_1_BIT, 1, 0, 0 }; pipe = mk_pipe_ex(pl, rp, 0, vs, fs, &po); }
    if (!pipe) { report(name, "ERROR", "pipeline create failed"); goto done; }
    if (!(cb = cb_begin())) { report(name, "ERROR", "command buffer"); goto done; }
    VkClearValue cv = { .color = { { 0.0f, 0.0f, 0.0f, 1.0f } } };
    VkRenderPassBeginInfo rb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, rp, fb, { { 0, 0 }, { W, H } }, 1, &cv };
    vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkBuffer bufs[2] = { b.buf, b.buf }; VkDeviceSize offs[2] = { VOFF, NOFF };
    vkCmdBindVertexBuffers(cb, 0, 2, bufs, offs);
    vkCmdBindIndexBuffer(cb, b.buf, IOFF, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(cb, 6, 4, 2, 1, 1);
    vkCmdEndRenderPass(cb);
    copy_out(cb, &t, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    vkEndCommandBuffer(cb);
    out = run(cb);
    if (out[0]) { report(name, out, "no readback"); if (strcmp(out, "FENCE_TIMEOUT")) goto done; return; }   /* timeout: leave everything alive (GPU may still use it) */
    {
        unsigned bad = 0, quadpx = 0; int fx = -1, fy = -1;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            uint8_t e[4] = { 0, 0, 0, 255 };
            for (int i = 0; i < 4; i++) if (x >= inst_px[i][0] && x < inst_px[i][0] + QUAD && y >= inst_px[i][1] && y < inst_px[i][1] + QUAD) { memcpy(e, inst_col[i], 4); quadpx++; }
            const uint8_t *p = t.map + (y * W + x) * 4;
            for (int c = 0; c < 4; c++) if (abs(p[c] - e[c]) > 1) { if (!bad) fx = x, fy = y; bad++; break; }
        }
        if (bad) { const uint8_t *p = t.map + (fy * W + fx) * 4; snprintf(d, sizeof d, "%u of %d px differ from the 4-instance reference, first px(%d,%d)=%u,%u,%u,%u", bad, W * H, fx, fy, p[0], p[1], p[2], p[3]); }
        else snprintf(d, sizeof d, "4 instances x 6 indices (firstIndex 2, vertexOffset 1, firstInstance 1): all %d px match (%u quad px)", W * H, quadpx);
        report(name, bad ? "FAIL" : "", d);
    }
done:
    if (cb) vkFreeCommandBuffers(dev, pool, 1, &cb);
    if (fb) vkDestroyFramebuffer(dev, fb, 0);
    if (pipe) vkDestroyPipeline(dev, pipe, 0);
    if (pl) vkDestroyPipelineLayout(dev, pl, 0);
    if (rp) vkDestroyRenderPass(dev, rp, 0);
    rm_buf(&b); rm_tgt(&t);
    if (vs) vkDestroyShaderModule(dev, vs, 0);
    if (fs) vkDestroyShaderModule(dev, fs, 0);
}

/* --- MSAA resolve: a red triangle (integer pixel vertices, three slanted edges) over a blue clear, rendered at `samples` and resolved to 1x; mode picks who resolves:
 *   0 msaa4_resolve_rp   the render pass: VkSubpassDescription::pResolveAttachments, multisampled attachment storeOp DONT_CARE.
 *   1 msaa4_resolve_dr   dynamic rendering: VkRenderingAttachmentInfo::resolveMode = AVERAGE + resolveImageView, storeOp DONT_CARE.
 *   2 msaa4_cmdresolve   the multisampled image is stored, then vkCmdResolveImage after the pass.
 * WHICH ONE THE LIBRARY USES: it resolves INSIDE the pass through resolve attachments (src/vulkan/msaa.c lagfx_msaa_store_map / lagfx_msaa_color_attachment, src/vulkan/render_pass.c).
 * Its default (dynamic rendering) backend is what msaa4_resolve_dr mirrors; its legacy VkRenderPass backend (LAGFX_VK_LEGACY_RENDERPASS_GPU=1, the only one on a driver without
 * dynamicRendering) is what msaa4_resolve_rp mirrors. The storeOp DONT_CARE here is the library's mapping of MTLStoreActionMultisampleResolve. vkCmdResolveImage
 * (lagfx_msaa_cmd_resolve_image) exists in the library as the outside-the-pass helper / test reference and has no caller on the render path, so msaa4_cmdresolve is a comparison point only.
 * samples == 1 (not called from main) renders straight into the 1x target: the mutation check that the "intermediate edge value" rule fails without multisampling. --- */
static const int tri_px[3][2] = { { 4, 4 }, { 60, 12 }, { 10, 58 } };
/* 1 = the whole pixel square is inside the triangle, -1 = the whole square is outside one edge, 0 = an edge (or corner) pixel */
static int tri_class(int x, int y) {
    const double m = 0.01; double area2 = 0; int inside = 1, outside = 0;
    for (int e = 0; e < 3; e++) { const int *a = tri_px[e], *b = tri_px[(e + 1) % 3]; area2 += (double)a[0] * b[1] - (double)b[0] * a[1]; }
    const double sgn = area2 < 0 ? -1.0 : 1.0;
    for (int e = 0; e < 3; e++) {
        const int *a = tri_px[e], *b = tri_px[(e + 1) % 3];
        const double ex = b[0] - a[0], ey = b[1] - a[1]; double len = 1.0, mn = 1e9, mx = -1e9;
        { double l2 = ex * ex + ey * ey, g = l2 > 1 ? l2 / 2 : 1; for (int i = 0; i < 40; i++) g = 0.5 * (g + l2 / g); len = g; }   /* sqrt without libm */
        for (int c = 0; c < 4; c++) { const double px = x + (c & 1), py = y + (c >> 1), dist = sgn * (ex * (py - a[1]) - ey * (px - a[0])) / len; if (dist < mn) mn = dist; if (dist > mx) mx = dist; }
        if (mn < m) inside = 0;
        if (mx <= -m) outside = 1;
    }
    return inside ? 1 : outside ? -1 : 0;
}
/* k (covered samples of n) when the pixel is the k/n blend of clear (0,0,1,1) and triangle (1,0,0,1) within +-1, else -1 */
static int blend_k(const uint8_t *p, int n) {
    if (p[1] > 1 || p[3] < 254) return -1;
    for (int k = 0; k <= n; k++) { const int r = (255 * k * 2 + n) / (2 * n), bl = (255 * (n - k) * 2 + n) / (2 * n); if (abs(p[0] - r) <= 1 && abs(p[2] - bl) <= 1) return k; }
    return -1;
}
static void case_msaa(const char *name, int mode, uint32_t samples) {
    char d[240] = ""; const char *out = "";
    Tgt t = {0}; Img ms = {0}; Buf b = {0}; VkRenderPass rp = 0; VkPipelineLayout pl = 0; VkFramebuffer fb = 0; VkPipeline pipe = 0; VkCommandBuffer cb = 0; VkShaderModule vs = 0, fs = 0;
    const int multi = samples > 1;
    const VkImageUsageFlags ms_usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (mode == 2 ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
    PFN_vkCmdBeginRendering beg = 0; PFN_vkCmdEndRendering end = 0;
    if (mode == 1) {
        if (!have_dr) { report(name, "UNSUPPORTED", "dynamicRendering not supported"); return; }
        beg = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRendering"); if (!beg) beg = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR");
        end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRendering"); if (!end) end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR");
        if (!beg || !end) { report(name, "ERROR", "vkCmdBeginRendering missing"); return; }
    }
    if (multi) {   /* the count must be offered for this format + usage and by the framebuffer limit; otherwise the case does not apply to this device */
        VkImageFormatProperties ifp; memset(&ifp, 0, sizeof ifp);
        VkResult fr = vkGetPhysicalDeviceImageFormatProperties(phys, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, ms_usage, 0, &ifp);
        if (fr != VK_SUCCESS || !(ifp.sampleCounts & samples) || !(limits.framebufferColorSampleCounts & samples)) {
            snprintf(d, sizeof d, "%ux R8G8B8A8_UNORM not offered: format query %d sampleCounts=0x%x framebufferColorSampleCounts=0x%x", samples, (int)fr, fr == VK_SUCCESS ? ifp.sampleCounts : 0, limits.framebufferColorSampleCounts);
            report(name, "UNSUPPORTED", d); return;
        }
    }
    vs = MOD(spv_geom_vert); fs = MOD(spv_col_frag);
    if (!vs || !fs) { report(name, "ERROR", "shader module rejected"); goto done; }
    enum { NOFF = 3 * GEOM_VSTRIDE, TOTAL = NOFF + GEOM_ISTRIDE };
    if (mk_tgt(&t, mode == 2 ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0) || (multi && mk_img(&ms, (VkSampleCountFlagBits)samples, ms_usage)) || mk_buf(&b, TOTAL, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) { report(name, "ERROR", "target / buffer alloc"); goto done; }
    { const float v[6] = { NDC(tri_px[0][0]), NDC(tri_px[0][1]), NDC(tri_px[1][0]), NDC(tri_px[1][1]), NDC(tri_px[2][0]), NDC(tri_px[2][1]) }, in[6] = { 0, 0, 1, 0, 0, 1 };
      put_f(b.map, v, 6); put_f(b.map + NOFF, in, 6); }
    VkPipelineLayoutCreateInfo lc = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    if (vkCreatePipelineLayout(dev, &lc, 0, &pl) != VK_SUCCESS) { report(name, "ERROR", "pipeline layout"); goto done; }
    const VkImageView draw_view = multi ? ms.view : t.view;   /* what the triangle is rasterized into */
    const PipeOpt po = { (VkSampleCountFlagBits)samples, 1, 0, 0 };
    const VkClearValue cv = { .color = { { 0.0f, 0.0f, 1.0f, 1.0f } } };
    const VkImageLayout CAO = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const int in_pass_resolve = multi && mode != 2;
    if (mode == 1) {
        VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
        VkPipelineRenderingCreateInfo pr = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, 0, 0, 1, &fmt };
        pipe = mk_pipe_ex(pl, 0, &pr, vs, fs, &po);
    } else {
        /* attachment 0: what is drawn into (kept only when vkCmdResolveImage or the direct readback needs it); attachment 1: the 1x resolve target of the in-pass resolve */
        VkAttachmentDescription ad[2] = {
            { 0, VK_FORMAT_R8G8B8A8_UNORM, (VkSampleCountFlagBits)samples, VK_ATTACHMENT_LOAD_OP_CLEAR, in_pass_resolve ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED, CAO },
            { 0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED, CAO } };
        VkAttachmentReference ar = { 0, CAO }, rr = { 1, CAO };
        VkSubpassDescription sp = { 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, 1, &ar, in_pass_resolve ? &rr : 0 };
        VkRenderPassCreateInfo rc = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, in_pass_resolve ? 2u : 1u, ad, 1, &sp };
        if (vkCreateRenderPass(dev, &rc, 0, &rp) != VK_SUCCESS) { report(name, "ERROR", "render pass"); goto done; }
        VkImageView views[2] = { draw_view, t.view };
        VkFramebufferCreateInfo fc = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, rp, in_pass_resolve ? 2u : 1u, views, W, H, 1 };
        if (vkCreateFramebuffer(dev, &fc, 0, &fb) != VK_SUCCESS) { report(name, "ERROR", "framebuffer"); goto done; }
        pipe = mk_pipe_ex(pl, rp, 0, vs, fs, &po);
    }
    if (!pipe) { report(name, "ERROR", "pipeline create failed"); goto done; }
    if (!(cb = cb_begin())) { report(name, "ERROR", "command buffer"); goto done; }
    const VkImageSubresourceRange whole = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    if (mode == 1) {
        VkImageMemoryBarrier b0[2] = {
            { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, CAO, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t.img, whole },
            { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, CAO, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, ms.img, whole } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, 0, 0, 0, multi ? 2u : 1u, b0);
        VkRenderingAttachmentInfo att = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, 0, draw_view, CAO, 0, 0, 0, VK_ATTACHMENT_LOAD_OP_CLEAR, multi ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE, cv };
        if (multi) { att.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT; att.resolveImageView = t.view; att.resolveImageLayout = CAO; }
        VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, 0, 0, { { 0, 0 }, { W, H } }, 1, 0, 1, &att };
        beg(cb, &ri);
    } else {
        VkRenderPassBeginInfo rb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, rp, fb, { { 0, 0 }, { W, H } }, 1, &cv };   /* attachment 1 is DONT_CARE: it takes no clear value */
        vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    { VkBuffer bufs[2] = { b.buf, b.buf }; VkDeviceSize offs[2] = { 0, NOFF }; vkCmdBindVertexBuffers(cb, 0, 2, bufs, offs); }
    vkCmdDraw(cb, 3, 1, 0, 0);
    if (mode == 1) end(cb); else vkCmdEndRenderPass(cb);
    if (multi && mode == 2) {
        VkImageMemoryBarrier rb2[2] = {
            { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, CAO, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, ms.img, whole },
            { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t.img, whole } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 2, rb2);
        VkImageResolve rr = { { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
        vkCmdResolveImage(cb, ms.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rr);
        copy_out(cb, &t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    } else copy_out(cb, &t, CAO, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    vkEndCommandBuffer(cb);
    out = run(cb);
    if (out[0]) { report(name, out, "no readback"); if (strcmp(out, "FENCE_TIMEOUT")) goto done; return; }   /* timeout: leave everything alive (GPU may still use it) */
    {
        unsigned bad_in = 0, bad_out = 0, bad_edge = 0, n_in = 0, n_edge = 0, mid = 0, hist[17] = {0}; int fx = -1, fy = -1; const int n = (int)samples;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            const uint8_t *p = t.map + (y * W + x) * 4; const int cls = tri_class(x, y), k = blend_k(p, n); int bad = 0;
            if (cls > 0) { n_in++; if (k != n) bad_in++, bad = 1; }
            else if (cls < 0) { if (k != 0) bad_out++, bad = 1; }
            else { n_edge++; if (k < 0) bad_edge++, bad = 1; else { hist[k]++; if (k > 0 && k < n) mid++; } }
            if (bad && fx < 0) fx = x, fy = y;
        }
        int w = snprintf(d, sizeof d, "%ux: interior %u px wrong=%u, outside wrong=%u, edge %u px not-k/%d=%u, intermediate=%u (k:", samples, n_in, bad_in, bad_out, n_edge, n, bad_edge, mid);
        for (int k = 0; k <= n && w > 0 && (size_t)w < sizeof d; k++) w += snprintf(d + w, sizeof d - (size_t)w, " %d=%u", k, hist[k]);
        if (w > 0 && (size_t)w < sizeof d) w += snprintf(d + w, sizeof d - (size_t)w, ")");
        if (fx >= 0 && w > 0 && (size_t)w < sizeof d) { const uint8_t *p = t.map + (fy * W + fx) * 4; snprintf(d + w, sizeof d - (size_t)w, " first wrong px(%d,%d)=%u,%u,%u,%u", fx, fy, p[0], p[1], p[2], p[3]); }
        else if (!mid && w > 0 && (size_t)w < sizeof d) snprintf(d + w, sizeof d - (size_t)w, " no edge pixel between the two colours: not multisampled");
        report(name, (bad_in || bad_out || bad_edge || !mid) ? "FAIL" : "", d);
    }
done:
    if (cb) vkFreeCommandBuffers(dev, pool, 1, &cb);
    if (fb) vkDestroyFramebuffer(dev, fb, 0);
    if (pipe) vkDestroyPipeline(dev, pipe, 0);
    if (pl) vkDestroyPipelineLayout(dev, pl, 0);
    if (rp) vkDestroyRenderPass(dev, rp, 0);
    rm_buf(&b); rm_img(&ms); rm_tgt(&t);
    if (vs) vkDestroyShaderModule(dev, vs, 0);
    if (fs) vkDestroyShaderModule(dev, fs, 0);
}

/* gpucompat-cross: do two of the fbfetch pictures agree? yes = no channel of any pixel differs by more than 1 (the tool's readback tolerance); n-a = one side produced no readback */
static void cross(int a, int b) {
    if (!keep_have[a] || !keep_have[b]) { printf("gpucompat-cross: %s==%s: n-a\n", keep_name[a], keep_name[b]); return; }
    int maxd = 0; unsigned diffpx = 0;
    for (int i = 0; i < W * H; i++) { int pd = 0; for (int c = 0; c < 4; c++) { int v = abs(keep_px[a][i * 4 + c] - keep_px[b][i * 4 + c]); if (v > pd) pd = v; } if (pd) diffpx++; if (pd > maxd) maxd = pd; }
    printf("gpucompat-cross: %s==%s: %s maxdiff=%d differing=%u/%d\n", keep_name[a], keep_name[b], maxd <= 1 ? "yes" : "no", maxd, diffpx, W * H);
}
/* one machine-readable line; returns the number of timed-out cases */

/* --- P1 same-input measurement (no pass/fail): a 4x4 R32_UINT image, texel k = (0x3800+k)<<16 | (0x3c00+k), is sampled (nearest, clamp to edge) by the SPIR-V that the real lagfx translator makes
 * from hand-written AIR declaring texture2d<half>, into an 8x8 RGBA32F target (each texel covers 2x2 pixels). The raw output bits are printed and compared with the Apple A17 Pro observation
 * (r = low 16 bits as half 0x3c00+k, g = b = 0, a = half 0x0001). R32_UINT sampled through a float-typed shader is not defined by Vulkan: what is printed is what THIS driver does. */
static void case_p1half(void) {
    const char *out = ""; char d[200] = "";
    VkImage timg = 0, rimg = 0; VkDeviceMemory tmem = 0, rmem = 0; VkImageView tview = 0, rview = 0; VkSampler samp = 0; Buf stg = {0}, rb = {0};
    VkRenderPass rp = 0; VkFramebuffer fb = 0; VkDescriptorSetLayout dl = 0; VkPipelineLayout pl = 0; VkDescriptorPool dp = 0; VkPipeline pipe = 0; VkShaderModule vs = 0, fs = 0;
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(phys, VK_FORMAT_R32_UINT, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) { report("p1_r32uint_half", "UNSUPPORTED", "R32_UINT is not sampleable"); return; }
    VkImageCreateInfo ti = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R32_UINT, { 4, 4, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED };
    VkImageCreateInfo ri = ti; ri.format = VK_FORMAT_R32G32B32A32_SFLOAT; ri.extent.width = 8; ri.extent.height = 8; ri.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkMemoryRequirements mr;
    if (vkCreateImage(dev, &ti, 0, &timg) || vkCreateImage(dev, &ri, 0, &rimg)) { report("p1_r32uint_half", "ERROR", "image create"); return; }
    vkGetImageMemoryRequirements(dev, timg, &mr); VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(dev, &ai, 0, &tmem) || vkBindImageMemory(dev, timg, tmem, 0)) { report("p1_r32uint_half", "ERROR", "texture memory"); return; }
    vkGetImageMemoryRequirements(dev, rimg, &mr); ai.allocationSize = mr.size; ai.memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(dev, &ai, 0, &rmem) || vkBindImageMemory(dev, rimg, rmem, 0)) { report("p1_r32uint_half", "ERROR", "target memory"); return; }
    VkImageViewCreateInfo vc = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, timg, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R32_UINT, {0}, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkImageViewCreateInfo vr = vc; vr.image = rimg; vr.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    VkSamplerCreateInfo sc = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO }; sc.magFilter = sc.minFilter = VK_FILTER_NEAREST; sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateImageView(dev, &vc, 0, &tview) || vkCreateImageView(dev, &vr, 0, &rview) || vkCreateSampler(dev, &sc, 0, &samp)) { report("p1_r32uint_half", "ERROR", "view or sampler"); return; }
    if (mk_buf(&stg, 64, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) || mk_buf(&rb, 8 * 8 * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT)) { report("p1_r32uint_half", "ERROR", "buffers"); return; }
    for (uint32_t k = 0; k < 16; k++) ((uint32_t *)stg.map)[k] = ((0x3800u + k) << 16) | (0x3c00u + k);
    memset(rb.map, 0xEE, 8 * 8 * 16);
    VkAttachmentDescription ad = { 0, VK_FORMAT_R32G32B32A32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
    VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, 1, &ar };
    VkRenderPassCreateInfo rc = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, 1, &ad, 1, &sp };
    VkFramebufferCreateInfo fc = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, 0, 1, &rview, 8, 8, 1 };
    VkDescriptorSetLayoutBinding lb[3] = { { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, 0 }, { 1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, 0 }, { 2, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, 0 } };
    VkDescriptorSetLayoutCreateInfo dc = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 3, lb };
    if (vkCreateRenderPass(dev, &rc, 0, &rp) || (fc.renderPass = rp, vkCreateFramebuffer(dev, &fc, 0, &fb)) || vkCreateDescriptorSetLayout(dev, &dc, 0, &dl)) { report("p1_r32uint_half", "ERROR", "pass or layout"); return; }
    VkPipelineLayoutCreateInfo pc = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &dl };
    VkDescriptorPoolSize dps[2] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 2 } };
    VkDescriptorPoolCreateInfo dpc = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 1, 2, dps };
    VkDescriptorSet ds;
    if (vkCreatePipelineLayout(dev, &pc, 0, &pl) || vkCreateDescriptorPool(dev, &dpc, 0, &dp)) { report("p1_r32uint_half", "ERROR", "pipeline layout or pool"); return; }
    VkDescriptorSetAllocateInfo da = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dp, 1, &dl };
    if (vkAllocateDescriptorSets(dev, &da, &ds)) { report("p1_r32uint_half", "ERROR", "descriptor set"); return; }
    VkDescriptorImageInfo di[3] = { { 0, tview, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, { samp, 0, 0 }, { samp, 0, 0 } };
    VkWriteDescriptorSet wr[3] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &di[0] }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &di[1] },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, ds, 2, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &di[2] } };
    vkUpdateDescriptorSets(dev, 3, wr, 0, 0);
    vs = MOD(p1_vert); fs = MOD(p1_frag);
    if (!vs || !fs) { report("p1_r32uint_half", "ERROR", "shader module"); return; }
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main" }, { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main" } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport vp = { 0, 0, 8, 8, 0, 1 }; VkRect2D sr = { { 0, 0 }, { 8, 8 } };
    VkPipelineViewportStateCreateInfo vsi = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, &vp, 1, &sr };
    VkPipelineRasterizationStateCreateInfo rz = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, 0, 0, 0, 0, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, 0, 0, 0, 0, 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 0xF };
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, 0, 0, 1, &ba };
    VkGraphicsPipelineCreateInfo gi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, 0, 0, 2, st, &vi, &ia, 0, &vsi, &rz, &ms, 0, &cb, 0, pl, rp, 0 };
    if (vkCreateGraphicsPipelines(dev, 0, 1, &gi, 0, &pipe) != VK_SUCCESS) { report("p1_r32uint_half", "ERROR", "pipeline create (the driver refused the shader/image pairing)"); return; }
    VkCommandBufferAllocateInfo ca = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VkCommandBuffer cb1; vkAllocateCommandBuffers(dev, &ca, &cb1);
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO }; vkBeginCommandBuffer(cb1, &bi);
    VkImageMemoryBarrier b1 = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, timg, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb1, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b1);
    VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { 4, 4, 1 } };
    vkCmdCopyBufferToImage(cb1, stg.buf, timg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
    VkImageMemoryBarrier b2 = b1; b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT; b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cb1, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, 0, 0, 0, 1, &b2);
    VkClearValue cv = { .color = { .float32 = { 0.5f, 0.5f, 0.5f, 0.5f } } };
    VkRenderPassBeginInfo rbi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, rp, fb, { { 0, 0 }, { 8, 8 } }, 1, &cv };
    vkCmdBeginRenderPass(cb1, &rbi, VK_SUBPASS_CONTENTS_INLINE); vkCmdBindPipeline(cb1, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cb1, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, 0); vkCmdDraw(cb1, 3, 1, 0, 0); vkCmdEndRenderPass(cb1);
    VkBufferImageCopy rcp = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { 8, 8, 1 } };
    VkImageMemoryBarrier b3 = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, rimg, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb1, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b3);
    vkCmdCopyImageToBuffer(cb1, rimg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.buf, 1, &rcp);
    VkBufferMemoryBarrier hb = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, rb.buf, 0, VK_WHOLE_SIZE };
    vkCmdPipelineBarrier(cb1, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, 0, 1, &hb, 0, 0);
    vkEndCommandBuffer(cb1);
    out = run(cb1);
    if (out[0]) { report("p1_r32uint_half", out, "draw did not complete"); return; }
    const uint32_t *px = (const uint32_t *)rb.map; static const int pts[5] = { 0, 1, 6, 15, 10 }; int same = 0;
    for (int t = 0; t < 16; t++) { const uint32_t *b = px + ((t / 4) * 2 * 8 + (t % 4) * 2) * 4; printf("p1 texel %2d: raw bits r=%08x g=%08x b=%08x a=%08x\n", t, b[0], b[1], b[2], b[3]); }
    for (int i = 0; i < 5; i++) {
        int k = pts[i]; const uint32_t *b = px + ((k / 4) * 2 * 8 + (k % 4) * 2) * 4;
        float rf = ldexpf(1.0f + (float)(k & 1023) / 1024.0f, 0);   /* half 0x3c00+k = 1 + k/1024 for k < 16 */
        uint32_t want_r; memcpy(&want_r, &rf, 4);
        int ok = b[0] == want_r && b[1] == 0 && b[2] == 0 && b[3] == 0x33800000u;   /* half 0x0001 = 2^-24 as float */
        same += ok; printf("p1 apple-point texel %2d: %s\n", k, ok ? "SAME as the Apple A17 Pro observation" : "DIFF from the Apple A17 Pro observation");
    }
    snprintf(d, sizeof d, "measurement: %d of 5 Apple points identical (raw bits above); no pass/fail", same);
    report("p1_r32uint_half", "", d);
}

static int summary(void) {
    int np = 0, nf = 0, nt = 0, nl = 0, nu = 0, ne = 0;
    for (int i = 0; i < nresults; i++) { const char *o = results[i].out;
        if (!strcmp(o, "PASS")) np++; else if (!strcmp(o, "FAIL")) nf++; else if (!strcmp(o, "FENCE_TIMEOUT")) nt++; else if (!strcmp(o, "DEVICE_LOST")) nl++; else if (!strcmp(o, "UNSUPPORTED")) nu++; else ne++; }
    printf("gpucompat-summary: pass=%d fail=%d timeout=%d lost=%d unsupported=%d error=%d cases=", np, nf, nt, nl, nu, ne);
    for (int i = 0; i < nresults; i++) printf("%s%s:%s", i ? "," : "", results[i].name, results[i].out);
    printf("\n"); fflush(stdout);
    return nt;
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
    vkGetPhysicalDeviceProperties2(phys, &pp); api = pp.properties.apiVersion; limits = pp.properties.limits;
    uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(phys, 0, &ne, 0); VkExtensionProperties *ex = calloc(ne, sizeof *ex); vkEnumerateDeviceExtensionProperties(phys, 0, &ne, ex);
    int ext_lr = has_ext(ex, ne, "VK_KHR_dynamic_rendering_local_read"), ext_dr = has_ext(ex, ne, "VK_KHR_dynamic_rendering"), ext_sgc = has_ext(ex, ne, "VK_EXT_subgroup_size_control"); free(ex);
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
    case_rp("fbfetch_none_ref", 3, 0);
    case_inst();
    case_msaa("msaa4_resolve_rp", 0, 4);
    case_msaa("msaa4_resolve_dr", 1, 4);
    case_msaa("msaa4_cmdresolve", 2, 4);
    case_p1half();
    cross(0, 2); cross(1, 2); cross(0, 1);
    int ntmo = summary();
    printf("RESULT %s (%d failing)\n", nfail ? "FAIL" : "OK", nfail);
    (void)verbose;
    if (!ntmo) { vkDestroyCommandPool(dev, pool, 0); vkDestroyDevice(dev, 0); vkDestroyInstance(inst, 0); }   /* after a timeout everything is left to process exit: that case may still own GPU work */
    return nfail ? 1 : 0;
}
