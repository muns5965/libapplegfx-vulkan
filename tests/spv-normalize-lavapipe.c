/* SPDX-License-Identifier: MIT
 * Two real behaviour changes of wave 10 / B3 (Qualcomm stock -13 work), both executed on lavapipe and compared with a CPU reference. Neither says anything about Adreno.
 *
 * A  src/air2spv/spv_normalize.c: a fragment shader with the spirv-val-INVALID same-type / same-width OpUConvert / OpSConvert / OpFConvert (tests/fixtures/ident_conv.spvasm; scalar and vector)
 *    renders the SAME pixels before and after the normalisation (lavapipe tolerates the invalid module), the normalised module passes spirv-val (when installed), the stats count what was
 *    rewritten, a second run changes nothing, and LAGFX_NO_SPV_NORMALIZE=1 leaves the module untouched.
 * B  src/vulkan/pipeline_build.c lagfx_pipeline_build_fallback variant 2 (LAGFX_PIPE_FALLBACK_FETCH_STRIP=1, default OFF): with the original build reported failed, a framebuffer-fetch fragment
 *    module (input attachment, tests/fixtures/fetch_blend.frag: out = src + 0.5 * dst) is rebuilt with every SubpassData read replaced by 0. Equal to the original pixel for pixel when the input
 *    attachment holds 0 (cleared to transparent black); NOT equal when it holds something else (negative control: the variant is a reduction, not a fix). Knob unset: no variant is tried.
 * Exit 77 without a Vulkan device. */
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "air2spv/spv_normalize.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include <vulkan/vulkan.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "air2spv-run-vert.h"        /* VERT_SPV: full-screen triangle, Location 0 = (x + 0.5, y + 0.5, 0, 1) of an 8 x 8 target */
#include "fixtures/normalize-fixtures.h"

#define N 8
#define MEM 4096
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)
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
    CHECK(0, "no memory type"); return 0;
}
static void mkimg(VkFormat fmt, VkImageUsageFlags u, VkImage *img, VkDeviceMemory *mem, VkImageView *view) {
    VkDevice dev = g_vk->device;
    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt, .extent = { N, N, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    CHECK(vkCreateImage(dev, &ii, NULL, img) == VK_SUCCESS, "image");
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, *img, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    CHECK(vkAllocateMemory(dev, &ai, NULL, mem) == VK_SUCCESS && vkBindImageMemory(dev, *img, *mem, 0) == VK_SUCCESS, "image memory");
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    CHECK(vkCreateImageView(dev, &vi, NULL, view) == VK_SUCCESS, "view");
}

/* A render pass with colour attachment 0 (clear, ends TRANSFER_SRC) and, when `with_input`, attachment 1 (the input attachment, cleared by the pass to in_clear). Draws the full-screen triangle with `pipe`
 * (descriptor set `ds` at set 0 when non-null, layout `pl`), reads attachment 0 back into out (bpp bytes per pixel). */
static VkRenderPass mkrp(VkFormat fmt, bool with_input) {
    VkAttachmentDescription ad[2] = {
        { .format = fmt, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
          .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL },
        { .format = fmt, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
          .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL } };
    VkAttachmentReference cr = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }, ir = { 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &cr, .inputAttachmentCount = with_input ? 1u : 0u, .pInputAttachments = &ir };
    VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = with_input ? 2u : 1u, .pAttachments = ad, .subpassCount = 1, .pSubpasses = &sp };
    VkRenderPass rp; CHECK(vkCreateRenderPass(g_vk->device, &rpi, NULL, &rp) == VK_SUCCESS, "render pass");
    return rp;
}
static void render(VkPipeline pipe, VkRenderPass rp, VkPipelineLayout pl, VkFormat fmt, uint32_t bpp, bool with_input, const float in_clear[4], void *out) {
    VkDevice dev = g_vk->device;
    VkImage img[2]; VkDeviceMemory im[2]; VkImageView view[2];
    mkimg(fmt, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &img[0], &im[0], &view[0]);
    if (with_input) mkimg(fmt, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, &img[1], &im[1], &view[1]);
    VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = with_input ? 2u : 1u, .pAttachments = view, .width = N, .height = N, .layers = 1 };
    VkFramebuffer fb; CHECK(vkCreateFramebuffer(dev, &fi, NULL, &fb) == VK_SUCCESS, "framebuffer");
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkDescriptorPool dp = VK_NULL_HANDLE; VkDescriptorSet ds = VK_NULL_HANDLE;
    if (with_input) {   /* the set layout of the pipeline layout (binding 0 = INPUT_ATTACHMENT) is re-created here only to allocate the set: compatible with the one in `pl` (same single binding) */
        VkDescriptorSetLayoutBinding lb = { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb };
        CHECK(vkCreateDescriptorSetLayout(dev, &dl, NULL, &dsl) == VK_SUCCESS, "dsl");
        VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1 };
        VkDescriptorPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps };
        CHECK(vkCreateDescriptorPool(dev, &pi, NULL, &dp) == VK_SUCCESS, "pool");
        VkDescriptorSetAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
        CHECK(vkAllocateDescriptorSets(dev, &ai, &ds) == VK_SUCCESS, "set");
        VkDescriptorImageInfo ii = { .imageView = view[1], .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .pImageInfo = &ii };
        vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
    }
    VkBuffer rb; VkDeviceMemory rm; void *rmap;
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = N * N * bpp, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    CHECK(vkCreateBuffer(dev, &bi, NULL, &rb) == VK_SUCCESS, "buffer");
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, rb, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    CHECK(vkAllocateMemory(dev, &mai, NULL, &rm) == VK_SUCCESS && vkBindBufferMemory(dev, rb, rm, 0) == VK_SUCCESS && vkMapMemory(dev, rm, 0, VK_WHOLE_SIZE, 0, &rmap) == VK_SUCCESS, "readback memory");
    memset(rmap, 0xCD, N * N * bpp);
    VkCommandBufferAllocateInfo ca = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_vk->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; CHECK(vkAllocateCommandBuffers(dev, &ca, &cb) == VK_SUCCESS, "cb");
    VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cb, &cbi);
    VkClearValue clr[2] = { { .color = { .float32 = { 0, 0, 0, 0 } } }, { .color = { .float32 = { in_clear ? in_clear[0] : 0, in_clear ? in_clear[1] : 0, in_clear ? in_clear[2] : 0, in_clear ? in_clear[3] : 0 } } } };
    VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { N, N } }, .clearValueCount = 2, .pClearValues = clr };
    vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkViewport vp = { 0, 0, N, N, 0, 1 }; VkRect2D sc = { { 0, 0 }, { N, N } };
    vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
    if (ds) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRenderPass(cb);
    VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { N, N, 1 } };
    vkCmdCopyImageToBuffer(cb, img[0], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &cp);
    vkEndCommandBuffer(cb);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    CHECK(vkQueueSubmit(g_vk->graphics_queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(g_vk->graphics_queue) == VK_SUCCESS, "submit");
    memcpy(out, rmap, N * N * bpp);
    vkFreeCommandBuffers(dev, g_vk->cmd_pool, 1, &cb);
    vkDestroyBuffer(dev, rb, NULL); vkFreeMemory(dev, rm, NULL);
    if (dp) vkDestroyDescriptorPool(dev, dp, NULL);
    if (dsl) vkDestroyDescriptorSetLayout(dev, dsl, NULL);
    vkDestroyFramebuffer(dev, fb, NULL);
    for (int i = 0; i < (with_input ? 2 : 1); i++) { vkDestroyImageView(dev, view[i], NULL); vkDestroyImage(dev, img[i], NULL); vkFreeMemory(dev, im[i], NULL); }
}

static int spirv_val_ok(const void *spv, size_t bytes, int *ran) {   /* 1 = valid, 0 = invalid, *ran = 0 when spirv-val is not installed */
    *ran = 0;
    if (access("/usr/bin/spirv-val", X_OK) && access("/usr/local/bin/spirv-val", X_OK) && access("/opt/homebrew/bin/spirv-val", X_OK)) return 1;
    char path[] = "/tmp/spvnorm-XXXXXX"; int fd = mkstemp(path); if (fd < 0) return 1;
    if (write(fd, spv, bytes) != (ssize_t)bytes) { close(fd); unlink(path); return 1; }
    close(fd);
    char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s >/dev/null 2>&1", path);
    int rc = system(cmd); unlink(path); *ran = 1;
    return rc == 0;
}

static VkPipeline build_plain(const uint32_t *fs, size_t fsn, VkPipelineLayout layout, VkRenderPass rp, VkFormat fmt, bool fetch_fallback_hook, uint32_t *variant, lagfx_status_t *st_out) {
    VkDevice dev = g_vk->device;
    VkShaderModule vs, fm;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof VERT_SPV, .pCode = VERT_SPV };
    CHECK(vkCreateShaderModule(dev, &ci, NULL, &vs) == VK_SUCCESS, "vs module");
    ci.codeSize = fsn, ci.pCode = fs; CHECK(vkCreateShaderModule(dev, &ci, NULL, &fm) == VK_SUCCESS, "fs module (the lavapipe driver accepts the spirv-val-invalid module too)");
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    d.vertex_shader = vs, d.fragment_shader = fm, d.layout = layout, d.color_format = fmt, d.caps_enabled = g_vk->caps_enabled;
    d.vertex_spv = VERT_SPV, d.vertex_spv_bytes = sizeof VERT_SPV, d.fragment_spv = fs, d.fragment_spv_bytes = fsn;
    d.vertex_entry_point = d.fragment_entry_point = "main";
    d.blend_set = 1, d.blend_enable = 0, d.color_write_mask = 0xf;   /* plain overwrite: the pixels are the shader's output */
    d.render_pass = (uint64_t)(uintptr_t)rp, d.subpass = 0;
    VkPipeline p = VK_NULL_HANDLE; uint32_t var = 77;
    lagfx_pipeline_test_fail_original = fetch_fallback_hook;
    lagfx_status_t st = lagfx_pipeline_build_fallback(dev, &d, &p, &var);
    lagfx_pipeline_test_fail_original = 0;
    if (variant) *variant = var;
    if (st_out) *st_out = st;
    vkDestroyShaderModule(dev, vs, NULL); vkDestroyShaderModule(dev, fm, NULL);
    return st == LAGFX_OK ? p : VK_NULL_HANDLE;
}

/* ---- A ---- */
static void test_normalize(void) {
    const size_t bytes = sizeof IDENT_CONV_SPV;
    int ran = 0;
    CHECK(!spirv_val_ok(IDENT_CONV_SPV, bytes, &ran) || !ran, "the fixture must be spirv-val INVALID before the pass (it is the construct the Qualcomm driver rejects)");
    uint8_t *m = malloc(bytes); memcpy(m, IDENT_CONV_SPV, bytes);
    lagfx_spv_normalize_stats_t st;
    setenv("LAGFX_NO_SPV_NORMALIZE", "1", 1);
    CHECK(lagfx_spv_normalize(m, bytes, &st) == 0 && !memcmp(m, IDENT_CONV_SPV, bytes), "LAGFX_NO_SPV_NORMALIZE=1 must leave the module untouched");
    unsetenv("LAGFX_NO_SPV_NORMALIZE");
    CHECK(lagfx_spv_normalize(m, bytes, &st) == 1, "pass reports a rewrite");
    CHECK(st.same_type_int == 3 && st.same_width_int == 2 && st.same_type_float == 1, "stats: same-type int %u (want 3: u2, i2, uv2) / same-width int %u (want 2: s2, iv) / same-type float %u (want 1)", st.same_type_int, st.same_width_int, st.same_type_float);
    int ran2 = 0; CHECK(spirv_val_ok(m, bytes, &ran2), "the normalised module must pass spirv-val");
    uint8_t *m2 = malloc(bytes); memcpy(m2, m, bytes);
    CHECK(lagfx_spv_normalize(m2, bytes, &st) == 0 && !memcmp(m2, m, bytes), "idempotent: a second run changes nothing");
    free(m2);

    VkRenderPass rp = mkrp(VK_FORMAT_R32G32B32A32_SFLOAT, false);
    VkPipeline pa = build_plain(IDENT_CONV_SPV, bytes, g_vk->empty_layout, rp, VK_FORMAT_R32G32B32A32_SFLOAT, false, NULL, NULL);
    VkPipeline pb = build_plain((uint32_t *)(void *)m, bytes, g_vk->empty_layout, rp, VK_FORMAT_R32G32B32A32_SFLOAT, false, NULL, NULL);
    CHECK(pa && pb, "both modules build on lavapipe");
    static float ia[N * N * 4], ib[N * N * 4];
    render(pa, rp, g_vk->empty_layout, VK_FORMAT_R32G32B32A32_SFLOAT, 16, false, NULL, ia);
    render(pb, rp, g_vk->empty_layout, VK_FORMAT_R32G32B32A32_SFLOAT, 16, false, NULL, ib);
    int bad_ref = 0, nonzero = 0;
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        const float want[4] = { x / 8.0f, y / 8.0f, x / 8.0f, 2.0f * x / 16.0f };
        for (int c = 0; c < 4; c++) { if (fabsf(ib[(y * N + x) * 4 + c] - want[c]) > 1.0f / 1024.0f) bad_ref++; if (want[c] != 0.0f) nonzero++; }
    }
    CHECK(nonzero > 100, "the reference is not a degenerate all-zero image");
    CHECK(memcmp(ia, ib, sizeof ia) == 0, "pixels before and after the normalisation must be bit-identical");
    CHECK(!bad_ref, "%d channel values differ from the CPU reference (x/8, y/8, x/8, 2x/16)", bad_ref);
    printf("PASS: A normalisation: invalid module (3 same-type int, 2 same-width int, 1 same-type float conversions) -> spirv-val %s, idempotent, kill switch honoured; lavapipe pixels identical before / after and equal to the CPU reference\n", ran2 ? "valid" : "not run (spirv-val absent)");
    vkDestroyPipeline(g_vk->device, pa, NULL); vkDestroyPipeline(g_vk->device, pb, NULL); vkDestroyRenderPass(g_vk->device, rp, NULL);
    free(m);
}

/* ---- B ---- */
static void test_fetch_strip(void) {
    VkDevice dev = g_vk->device;
    const VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    VkDescriptorSetLayoutBinding lb = { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT };
    VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb };
    VkDescriptorSetLayout dsl; CHECK(vkCreateDescriptorSetLayout(dev, &dl, NULL, &dsl) == VK_SUCCESS, "dsl");
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    VkPipelineLayout pl; CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &pl) == VK_SUCCESS, "pipeline layout");
    VkRenderPass rp = mkrp(fmt, true);
    const size_t bytes = sizeof FETCH_BLEND_SPV;
    uint32_t var = 0; lagfx_status_t st = LAGFX_OK;

    unsetenv("LAGFX_PIPE_FALLBACK_FETCH_STRIP");
    VkPipeline po = build_plain(FETCH_BLEND_SPV, bytes, pl, rp, fmt, false, &var, &st);
    CHECK(po && var == 0, "original fetch pipeline builds on lavapipe (variant %u)", var);
    VkPipeline pn = build_plain(FETCH_BLEND_SPV, bytes, pl, rp, fmt, true, &var, &st);
    CHECK(!pn && st != LAGFX_OK && var == 0, "knob unset + original failed: NO variant is built (default OFF) - variant %u status %d", var, (int)st);
    setenv("LAGFX_PIPE_FALLBACK_FETCH_STRIP", "1", 1);
    VkPipeline ps = build_plain(FETCH_BLEND_SPV, bytes, pl, rp, fmt, true, &var, &st);
    CHECK(ps && st == LAGFX_OK && var == 2, "knob set + original failed: the reduced variant builds as variant 2 (got %u)", var);
    unsetenv("LAGFX_PIPE_FALLBACK_FETCH_STRIP");
    static uint8_t a0[N * N * 4], s0[N * N * 4], a5[N * N * 4], s5[N * N * 4];
    const float zero[4] = { 0, 0, 0, 0 }, half[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
    render(po, rp, pl, fmt, 4, true, zero, a0); render(ps, rp, pl, fmt, 4, true, zero, s0);
    render(po, rp, pl, fmt, 4, true, half, a5); render(ps, rp, pl, fmt, 4, true, half, s5);
    const uint8_t src[4] = { 64, 128, 191, 255 }, mix[4] = { 128, 191, 255, 255 };   /* 0.25 0.5 0.75 1.0 (+0.5 * 0.5 = +0.25 -> 0.5 0.75 1.0 1.0), UNORM rounding +-1 */
    int bad = 0;
    for (int p = 0; p < N * N; p++) for (int c = 0; c < 4; c++) {
        if (abs((int)a0[p * 4 + c] - src[c]) > 1 || abs((int)s0[p * 4 + c] - src[c]) > 1) bad++;
        if (abs((int)a5[p * 4 + c] - mix[c]) > 1) bad++;
    }
    CHECK(!bad, "%d bytes differ from the CPU reference (attachment 0: out = src; attachment 0.5: original = src + 0.25)", bad);
    CHECK(memcmp(a0, s0, sizeof a0) == 0, "attachment cleared to 0: the reduced variant renders EXACTLY the original");
    CHECK(memcmp(a5, s5, sizeof a5) != 0, "negative control: attachment cleared to 0.5: the reduced variant differs (it dropped the destination term) - it is a reduction, not a fix");
    printf("PASS: B fetch-strip: default OFF (no variant), knob -> variant 2; pixel-identical to the original with the input attachment at 0 (%d px), different with 0.5 (negative control)\n", N * N);
    vkDestroyPipeline(dev, po, NULL); vkDestroyPipeline(dev, ps, NULL); vkDestroyRenderPass(dev, rp, NULL); vkDestroyPipelineLayout(dev, pl, NULL); vkDestroyDescriptorSetLayout(dev, dsl, NULL);
}

int main(void) {
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.opaque = (void *)0xfeedu; dd.shell.create_task = cb_create_task; dd.shell.destroy_task = cb_destroy_task; dd.shell.map_memory = cb_map; dd.shell.unmap_memory = cb_unmap;
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 1;
    char *err = NULL; lagfx_device_t *dv = lagfx_device_new(&dd, &err);
    if (!dv || !dv->vk || !dv->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    g_vk = dv->vk;
    test_normalize();
    test_fetch_strip();
    lagfx_device_free(dv);
    return 0;
}
