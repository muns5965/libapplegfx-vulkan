/* SPDX-License-Identifier: MIT */
/* Vertex attribute formats against real data, on lavapipe (plain Vulkan 1.0 objects, no lagfx device).
 * For every MTLVertexFormat that lagfx_pso_vertex_format_to_vk maps (3, 9, 27, 28, 29, 30, 31, 37, 52): a 20 byte vertex is built whose attribute sits at byte offset 4 (the rest is a NaN
 * pattern), a buffer holds two such vertices, and ONE point is drawn with firstVertex = 1 (so a wrong stride or offset reads junk). The vertex shader passes the attribute to the
 * fragment shader, which writes it to a 1x1 RGBA8 target; the pixel is compared with the value the format must deliver. Formats that deliver integers (3, 37) go through a uvec4 input
 * (value / 255), the others through a vec4 input. A missing component takes the Vulkan default (0, 0, 0, 1).
 * Also checks that every unmapped value is refused (VK_FORMAT_UNDEFINED), never guessed.
 * CHARACTERISATION, not a claim of Metal conformance: format 9 (UChar4Normalized) maps to B8G8R8A8_UNORM, so a shader reading it gets the bytes in order (b, g, r, a) = (byte0 .. byte3),
 * i.e. red and blue swapped relative to the public Metal definition (which is RGBA order; BGRA order is format 42). The mapping was chosen from a device observation (see
 * pipeline_build.c); this test pins down what it does so a change is deliberate. Exit 77 = no usable device. */
#include "vulkan/pipeline_build.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef LAGFX_HAVE_VULKAN
#include <vulkan/vulkan.h>
#include "vertex-format-output-shaders.h"

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

typedef struct { uint32_t mtl; int is_uint; uint32_t nbytes; uint8_t data[16]; uint8_t want[4]; const char *name; } vcase_t;

static void h16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void f32(uint8_t *p, float v) { memcpy(p, &v, 4); }
static void u32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

static uint32_t memtype(VkPhysicalDevice pd, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static VkInstance g_inst; static VkPhysicalDevice g_pd; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf;
static VkCommandPool g_pool; static VkRenderPass g_rp; static VkPipelineLayout g_pl; static VkShaderModule g_vs_f, g_vs_u, g_fs;
static VkImage g_img; static VkDeviceMemory g_imem; static VkImageView g_view; static VkFramebuffer g_fb;
static VkBuffer g_rb; static VkDeviceMemory g_rmem; static uint8_t *g_rmap;
static VkBuffer g_vb; static VkDeviceMemory g_vmem; static uint8_t *g_vmap;

static bool setup(void) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    if (vkCreateInstance(&ici, NULL, &g_inst) != VK_SUCCESS) return false;
    uint32_t n = 0; vkEnumeratePhysicalDevices(g_inst, &n, NULL);
    if (!n) return false;
    VkPhysicalDevice *pds = calloc(n, sizeof *pds); vkEnumeratePhysicalDevices(g_inst, &n, pds);
    g_pd = pds[0]; free(pds);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, NULL);
    VkQueueFamilyProperties *qp = calloc(nq, sizeof *qp); vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, qp);
    g_qf = UINT32_MAX; for (uint32_t i = 0; i < nq; i++) if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { g_qf = i; break; }
    free(qp); if (g_qf == UINT32_MAX) return false;
    VkPhysicalDeviceFeatures feats; vkGetPhysicalDeviceFeatures(g_pd, &feats);
    VkPhysicalDeviceFeatures want = { 0 }; want.largePoints = feats.largePoints;
    float prio = 1.0f; VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci, .pEnabledFeatures = &want };
    if (vkCreateDevice(g_pd, &dci, NULL, &g_dev) != VK_SUCCESS) return false;
    vkGetDeviceQueue(g_dev, g_qf, 0, &g_q);
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = g_qf, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    if (vkCreateCommandPool(g_dev, &cpi, NULL, &g_pool) != VK_SUCCESS) return false;

    VkAttachmentDescription ad = { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
    VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ar };
    VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ad, .subpassCount = 1, .pSubpasses = &sp };
    if (vkCreateRenderPass(g_dev, &rpi, NULL, &g_rp) != VK_SUCCESS) return false;
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    if (vkCreatePipelineLayout(g_dev, &pli, NULL, &g_pl) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smi.codeSize = sizeof k_vs_f; smi.pCode = k_vs_f; if (vkCreateShaderModule(g_dev, &smi, NULL, &g_vs_f) != VK_SUCCESS) return false;
    smi.codeSize = sizeof k_vs_u; smi.pCode = k_vs_u; if (vkCreateShaderModule(g_dev, &smi, NULL, &g_vs_u) != VK_SUCCESS) return false;
    smi.codeSize = sizeof k_fs_v; smi.pCode = k_fs_v; if (vkCreateShaderModule(g_dev, &smi, NULL, &g_fs) != VK_SUCCESS) return false;

    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { 1, 1, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    if (vkCreateImage(g_dev, &ii, NULL, &g_img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, g_img, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(g_pd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    if (mai.memoryTypeIndex == UINT32_MAX) mai.memoryTypeIndex = memtype(g_pd, mr.memoryTypeBits, 0);
    if (vkAllocateMemory(g_dev, &mai, NULL, &g_imem) != VK_SUCCESS || vkBindImageMemory(g_dev, g_img, g_imem, 0) != VK_SUCCESS) return false;
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g_img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    if (vkCreateImageView(g_dev, &vi, NULL, &g_view) != VK_SUCCESS) return false;
    VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = g_rp, .attachmentCount = 1, .pAttachments = &g_view, .width = 1, .height = 1, .layers = 1 };
    if (vkCreateFramebuffer(g_dev, &fi, NULL, &g_fb) != VK_SUCCESS) return false;

    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 4096, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(g_dev, &bi, NULL, &g_rb) != VK_SUCCESS) return false;
    vkGetBufferMemoryRequirements(g_dev, g_rb, &mr);
    mai = (VkMemoryAllocateInfo){ .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(g_pd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    if (mai.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(g_dev, &mai, NULL, &g_rmem) != VK_SUCCESS || vkBindBufferMemory(g_dev, g_rb, g_rmem, 0) != VK_SUCCESS || vkMapMemory(g_dev, g_rmem, 0, VK_WHOLE_SIZE, 0, (void **)&g_rmap) != VK_SUCCESS) return false;
    bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (vkCreateBuffer(g_dev, &bi, NULL, &g_vb) != VK_SUCCESS) return false;
    vkGetBufferMemoryRequirements(g_dev, g_vb, &mr);
    mai = (VkMemoryAllocateInfo){ .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(g_pd, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    if (mai.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(g_dev, &mai, NULL, &g_vmem) != VK_SUCCESS || vkBindBufferMemory(g_dev, g_vb, g_vmem, 0) != VK_SUCCESS || vkMapMemory(g_dev, g_vmem, 0, VK_WHOLE_SIZE, 0, (void **)&g_vmap) != VK_SUCCESS) return false;
    return true;
}

#define STRIDE 20u
#define AOFF 4u

/* Draw one point from vertex 1 of the buffer with the attribute (format `fmt`, offset AOFF, stride STRIDE); fills rgba[4]. false = Vulkan refused something. */
static bool run_case(const vcase_t *c, VkFormat fmt, uint8_t rgba[4]) {
    for (uint32_t i = 0; i < 2u * STRIDE; i += 4) u32(g_vmap + i, 0x7fc00001u);   /* NaN junk everywhere: a wrong stride / offset delivers it */
    memcpy(g_vmap + STRIDE + AOFF, c->data, c->nbytes);
    VkVertexInputBindingDescription bd = { 0, STRIDE, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription ad = { 0, 0, fmt, AOFF };
    VkPipelineVertexInputStateCreateInfo vin = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &bd, .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &ad };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST };
    VkViewport vp = { 0, 0, 1, 1, 0, 1 }; VkRect2D sc = { { 0, 0 }, { 1, 1 } };
    VkPipelineViewportStateCreateInfo vs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = c->is_uint ? g_vs_u : g_vs_f, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = g_fs, .pName = "main" } };
    VkGraphicsPipelineCreateInfo gp = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vin, .pInputAssemblyState = &ia, .pViewportState = &vs,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = g_pl, .renderPass = g_rp };
    VkPipeline pipe;
    if (vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &gp, NULL, &pipe) != VK_SUCCESS) return false;
    VkCommandBuffer cmd; VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    if (vkAllocateCommandBuffers(g_dev, &cai, &cmd) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cmd, &bi);
    VkClearValue cv = { .color = { .float32 = { 0, 0, 0, 0 } } };
    VkRenderPassBeginInfo rb = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = g_rp, .framebuffer = g_fb, .renderArea = { { 0, 0 }, { 1, 1 } }, .clearValueCount = 1, .pClearValues = &cv };
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cmd, 0, 1, &g_vb, &off);
    vkCmdDraw(cmd, 1, 1, 1, 0);   /* one vertex, first vertex 1 */
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy bc = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { 1, 1, 1 } };
    vkCmdCopyImageToBuffer(cmd, g_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_rb, 1, &bc);
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
    bool ok = vkQueueSubmit(g_q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(g_q) == VK_SUCCESS;
    if (ok) memcpy(rgba, g_rmap, 4);
    vkFreeCommandBuffers(g_dev, g_pool, 1, &cmd);
    vkDestroyPipeline(g_dev, pipe, NULL);
    return ok;
}

static bool near4(const uint8_t *a, const uint8_t *b) { for (int i = 0; i < 4; i++) { int d = (int)a[i] - (int)b[i]; if (d < -1 || d > 1) return false; } return true; }

int main(void) {
    /* refusals first: nothing outside the table is mapped (no guessing); runs without a device */
    for (uint32_t f = 0; f < 80; f++) {
        bool m = (f >= 1u && f <= 42u) || (f >= 45u && f <= 53u);   /* the full Metal table: 0, 43, 44 and 54+ are refused */
        VkFormat vf = lagfx_pso_vertex_format_to_vk(f);
        CHECK((vf != VK_FORMAT_UNDEFINED) == m, "format %u: mapped=%d but table says %d", f, (int)m, (int)(vf != VK_FORMAT_UNDEFINED));
    }
    if (!setup()) { printf("SKIP: no usable Vulkan device\n"); return g_fail ? 1 : 77; }

    vcase_t cs[10]; memset(cs, 0, sizeof cs);
    int n = 0;
    cs[n] = (vcase_t){ .mtl = 3, .is_uint = 1, .nbytes = 4, .name = "UChar4 (3) -> R8G8B8A8_UINT", .want = { 1, 2, 3, 4 } }; cs[n].data[0] = 1; cs[n].data[1] = 2; cs[n].data[2] = 3; cs[n].data[3] = 4; n++;
    cs[n] = (vcase_t){ .mtl = 9, .nbytes = 4, .name = "UChar4Normalized (9) -> B8G8R8A8_UNORM (R/B swapped vs Metal, pinned)", .want = { 30, 20, 10, 40 } };   /* bytes 10,20,30,40 read as b,g,r,a */
    cs[n].data[0] = 10; cs[n].data[1] = 20; cs[n].data[2] = 30; cs[n].data[3] = 40; n++;
    cs[n] = (vcase_t){ .mtl = 27, .nbytes = 8, .name = "Half4 (27)", .want = { 64, 128, 191, 255 } };   /* 0.25 0.5 0.75 1.0 */
    h16(cs[n].data, 0x3400); h16(cs[n].data + 2, 0x3800); h16(cs[n].data + 4, 0x3a00); h16(cs[n].data + 6, 0x3c00); n++;
    cs[n] = (vcase_t){ .mtl = 28, .nbytes = 4, .name = "Float (28) -> x only, rest default (0,0,1)", .want = { 128, 0, 0, 255 } }; f32(cs[n].data, 0.5f); n++;
    cs[n] = (vcase_t){ .mtl = 29, .nbytes = 8, .name = "Float2 (29)", .want = { 64, 191, 0, 255 } }; f32(cs[n].data, 0.25f); f32(cs[n].data + 4, 0.75f); n++;
    cs[n] = (vcase_t){ .mtl = 30, .nbytes = 12, .name = "Float3 (30)", .want = { 64, 128, 191, 255 } }; f32(cs[n].data, 0.25f); f32(cs[n].data + 4, 0.5f); f32(cs[n].data + 8, 0.75f); n++;
    cs[n] = (vcase_t){ .mtl = 31, .nbytes = 16, .name = "Float4 (31)", .want = { 64, 128, 191, 77 } }; f32(cs[n].data, 0.25f); f32(cs[n].data + 4, 0.5f); f32(cs[n].data + 8, 0.75f); f32(cs[n].data + 12, 0.3f); n++;
    cs[n] = (vcase_t){ .mtl = 37, .is_uint = 1, .nbytes = 8, .name = "UInt2 (37) -> R32G32_UINT, zw default (0,1)", .want = { 10, 200, 0, 1 } }; u32(cs[n].data, 10); u32(cs[n].data + 4, 200); n++;
    cs[n] = (vcase_t){ .mtl = 19, .nbytes = 4, .name = "UShort2Normalized (19) 32768/65535, 65535 -> xy, zw default (0,1)", .want = { 128, 255, 0, 255 } }; h16(cs[n].data, 32768); h16(cs[n].data + 2, 65535); n++;
    cs[n] = (vcase_t){ .mtl = 52, .nbytes = 2, .name = "ShortNormalized (52) 16384/32767 -> x only", .want = { 128, 0, 0, 255 } }; h16(cs[n].data, 16384); n++;
    for (int i = 0; i < n; i++) {
        uint8_t px[4] = { 0xee, 0xee, 0xee, 0xee };
        VkFormat vf = lagfx_pso_vertex_format_to_vk(cs[i].mtl);
        bool ok = run_case(&cs[i], vf, px);
        CHECK(ok, "%s: Vulkan refused the pipeline / submit", cs[i].name);
        if (ok) {
            CHECK(near4(px, cs[i].want), "%s: got (%u,%u,%u,%u) want (%u,%u,%u,%u)", cs[i].name, px[0], px[1], px[2], px[3], cs[i].want[0], cs[i].want[1], cs[i].want[2], cs[i].want[3]);
            printf("%s %s -> (%u,%u,%u,%u)\n", near4(px, cs[i].want) ? "ok  " : "BAD ", cs[i].name, px[0], px[1], px[2], px[3]);
        }
    }
    /* LAGFX_VERTEX_FMT9=rgba: the Metal-conformant order for format 9, bytes 10,20,30,40 read as r,g,b,a; the default (above) stays the pinned b,g,r,a */
    setenv("LAGFX_VERTEX_FMT9", "rgba", 1);
    CHECK(lagfx_pso_vertex_format_to_vk(9) == VK_FORMAT_R8G8B8A8_UNORM, "LAGFX_VERTEX_FMT9=rgba must map format 9 to R8G8B8A8_UNORM");
    { vcase_t c9 = { .mtl = 9, .nbytes = 4, .name = "UChar4Normalized (9) with LAGFX_VERTEX_FMT9=rgba -> R8G8B8A8_UNORM (Metal order)", .want = { 10, 20, 30, 40 } };
      c9.data[0] = 10; c9.data[1] = 20; c9.data[2] = 30; c9.data[3] = 40;
      uint8_t px[4] = { 0xee, 0xee, 0xee, 0xee };
      bool ok = run_case(&c9, lagfx_pso_vertex_format_to_vk(9), px);
      CHECK(ok && near4(px, c9.want), "%s: got (%u,%u,%u,%u)", c9.name, px[0], px[1], px[2], px[3]);
      printf("%s %s -> (%u,%u,%u,%u)\n", ok && near4(px, c9.want) ? "ok  " : "BAD ", c9.name, px[0], px[1], px[2], px[3]); }
    setenv("LAGFX_VERTEX_FMT9", "", 1); CHECK(lagfx_pso_vertex_format_to_vk(9) == VK_FORMAT_B8G8R8A8_UNORM, "any other value keeps the B8G8R8A8 default"); unsetenv("LAGFX_VERTEX_FMT9");
    if (g_fail) { printf("FAIL: %d check(s)\n", g_fail); return 1; }
    printf("PASS: the %d mapped vertex formats deliver the expected values at stride %u / offset %u / first vertex 1 on lavapipe; every other format below 80 is refused\n", n, STRIDE, AOFF);
    return 0;
}
#else
int main(void) { printf("SKIP: built without Vulkan\n"); return 77; }
#endif
