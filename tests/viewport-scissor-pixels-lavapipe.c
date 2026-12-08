/* Offset / partial / oversize / empty viewport + scissor of the arm64 executor's `metal` region, drawn on the host Vulkan device (lavapipe) through the REAL recording
 * function lagfx_vk_cmd_set_region (src/vulkan/draw_record.c), and every pixel of the 16 x 16 target compared with an expectation computed here from METAL's definition:
 *   window x = vx + vw * (ndc_x + 1) / 2,  window y = vy + vh * (1 - ndc_y) / 2   (origin top-left, ndc y = +1 is the top edge of the viewport),
 *   a pixel is drawn iff its centre lies inside the primitive AND inside the scissor rect [sx, sx+sw) x [sy, sy+sh) (clamped to the target).
 * The expectation never calls the code under test; the cases avoid pixel-centre ties (edges at .0 / .25 fractions) so no rasterisation tie rule is assumed.
 * Scope: host lavapipe + the library's recording function; NOT the executor's state tracking (reset at pass begin) and NOT Adreno. */
#include <vulkan/vulkan.h>
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vulkan/draw_record.h"
#include "viewport-scissor-pixels-vk.h"

#define W 16
#define H 16
static VkDevice dev; static VkQueue q; static VkCommandPool pool; static VkPhysicalDeviceMemoryProperties mp;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    assert(!"no memory type"); return 0;
}

typedef struct {
    const char *name;
    bool vp_set, sc_set;
    double vp[4];        /* originX, originY, width, height */
    uint64_t sc[4];      /* x, y, width, height */
    float ndc[4];        /* x0, y0, x1, y1 of the drawn quad */
} tc_t;

static const tc_t TC[] = {
    { "default viewport+scissor, full NDC",                 false, false, {0}, {0}, { -1, -1, 1, 1 } },
    { "default, top-left NDC quadrant",                      false, false, {0}, {0}, { -1, 0, 0, 1 } },
    { "default, bottom-right NDC quadrant",                  false, false, {0}, {0}, { 0, -1, 1, 0 } },
    { "offset viewport (4,2,8x8), full NDC",                 true,  false, { 4, 2, 8, 8 }, {0}, { -1, -1, 1, 1 } },
    { "offset viewport (4,2,8x8), TL quadrant",              true,  false, { 4, 2, 8, 8 }, {0}, { -1, 0, 0, 1 } },
    { "offset viewport (6,9,8x6), BR quadrant",              true,  false, { 6, 9, 8, 6 }, {0}, { 0, -1, 1, 0 } },
    { "offset viewport (10,10,4x4), small NDC quad",         true,  false, { 10, 10, 4, 4 }, {0}, { -0.5f, -0.5f, 0.5f, 0.5f } },
    { "viewport (4,2,8x8) + scissor (6,3,4x4)",              true,  true,  { 4, 2, 8, 8 }, { 6, 3, 4, 4 }, { -1, -1, 1, 1 } },
    { "viewport (0,0,16x16) + scissor (6,3,4x4)",            true,  true,  { 0, 0, 16, 16 }, { 6, 3, 4, 4 }, { -1, -1, 1, 1 } },
    { "default viewport + scissor (6,3,4x4) only",           false, true,  {0}, { 6, 3, 4, 4 }, { -1, -1, 1, 1 } },
    { "scissor larger than target (0,0,100x100)",            false, true,  {0}, { 0, 0, 100, 100 }, { -1, -1, 1, 1 } },
    { "scissor partly outside (10,10,100x100)",              false, true,  {0}, { 10, 10, 100, 100 }, { -1, -1, 1, 1 } },
    { "scissor origin outside the target (20,20,4x4)",       false, true,  {0}, { 20, 20, 4, 4 }, { -1, -1, 1, 1 } },
    { "scissor zero size (5,5,0x0)",                         false, true,  {0}, { 5, 5, 0, 0 }, { -1, -1, 1, 1 } },
    { "scissor zero width (5,5,0x4)",                        false, true,  {0}, { 5, 5, 0, 4 }, { -1, -1, 1, 1 } },
    { "viewport zero size (explicit): nothing",              true,  false, { 4, 4, 0, 0 }, {0}, { -1, -1, 1, 1 } },
    { "viewport past the target (8,8,16x16)",                true,  false, { 8, 8, 16, 16 }, {0}, { -1, -1, 1, 1 } },
    { "viewport past the target (8,8,16x16), TL quadrant",   true,  false, { 8, 8, 16, 16 }, {0}, { -1, 0, 0, 1 } },
    { "viewport negative origin (-4,-4,16x16)",              true,  false, { -4, -4, 16, 16 }, {0}, { -1, -1, 1, 1 } },
    { "viewport negative origin (-4,-4,16x16), BR quadrant", true,  false, { -4, -4, 16, 16 }, {0}, { 0, -1, 1, 0 } },
    { "fractional viewport (1.25,2.25,4x6)",                 true,  false, { 1.25, 2.25, 4, 6 }, {0}, { -1, -1, 1, 1 } },
    { "fractional viewport (1.25,2.25,8.5x6), TL quadrant",  true,  false, { 1.25, 2.25, 8.5, 6 }, {0}, { -1, 0, 0, 1 } },
    { "viewport larger than target (0,0,32x32) TL quadrant", true,  false, { 0, 0, 32, 32 }, {0}, { -1, 0, 0, 1 } },
};
#define NTC ((int)(sizeof TC / sizeof TC[0]))

/* Independent expectation: is pixel (i, j) drawn? */
static bool expect_px(const tc_t *t, int i, int j) {
    double vx = 0, vy = 0, vw = W, vh = H;
    if (t->vp_set) vx = t->vp[0], vy = t->vp[1], vw = t->vp[2], vh = t->vp[3];
    if (!(vw > 0) || !(vh > 0)) return false;
    double sx = 0, sy = 0, sw = W, sh = H;
    if (t->sc_set) sx = (double)t->sc[0], sy = (double)t->sc[1], sw = (double)t->sc[2], sh = (double)t->sc[3];
    const double cx = i + 0.5, cy = j + 0.5;
    if (cx < sx || cx >= sx + sw || cy < sy || cy >= sy + sh) return false;
    const double x0 = vx + vw * (t->ndc[0] + 1.0) / 2.0, x1 = vx + vw * (t->ndc[2] + 1.0) / 2.0;
    const double y0 = vy + vh * (1.0 - t->ndc[3]) / 2.0, y1 = vy + vh * (1.0 - t->ndc[1]) / 2.0;   /* top edge = ndc y1 */
    return cx >= x0 && cx < x1 && cy >= y0 && cy < y1;
}

int main(void) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    VkInstance inst; assert(vkCreateInstance(&ici, NULL, &inst) == VK_SUCCESS);
    uint32_t np = 0; vkEnumeratePhysicalDevices(inst, &np, NULL); assert(np > 0);
    VkPhysicalDevice pds[8]; if (np > 8) np = 8; vkEnumeratePhysicalDevices(inst, &np, pds);
    VkPhysicalDevice pd = pds[0];
    for (uint32_t i = 0; i < np; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { pd = pds[i]; break; } }
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, NULL); VkQueueFamilyProperties qp[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    uint32_t qf; for (qf = 0; qf < nq; qf++) if (qp[qf].queueFlags & VK_QUEUE_GRAPHICS_BIT) break;
    assert(qf < nq);
    float prio = 1.0f; VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi };   /* no extension: negative-height viewports are core 1.1 */
    assert(vkCreateDevice(pd, &dci, NULL, &dev) == VK_SUCCESS);
    vkGetDeviceQueue(dev, qf, 0, &q);
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qf, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    assert(vkCreateCommandPool(dev, &cpi, NULL, &pool) == VK_SUCCESS);

    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VkImage img; assert(vkCreateImage(dev, &ii, NULL, &img) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VkDeviceMemory im; assert(vkAllocateMemory(dev, &mai, NULL, &im) == VK_SUCCESS); assert(vkBindImageMemory(dev, img, im, 0) == VK_SUCCESS);
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkImageView view; assert(vkCreateImageView(dev, &vi, NULL, &view) == VK_SUCCESS);

    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = W * H * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    VkBuffer buf; assert(vkCreateBuffer(dev, &bi, NULL, &buf) == VK_SUCCESS);
    vkGetBufferMemoryRequirements(dev, buf, &mr);
    mai.allocationSize = mr.size; mai.memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory bm; assert(vkAllocateMemory(dev, &mai, NULL, &bm) == VK_SUCCESS); assert(vkBindBufferMemory(dev, buf, bm, 0) == VK_SUCCESS);
    uint8_t *map; assert(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, (void **)&map) == VK_SUCCESS);

    VkAttachmentDescription ad = { .format = ii.format, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
    VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ar };
    VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ad, .subpassCount = 1, .pSubpasses = &sp };
    VkRenderPass rp; assert(vkCreateRenderPass(dev, &rpi, NULL, &rp) == VK_SUCCESS);
    VkFramebufferCreateInfo fbi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &view, .width = W, .height = H, .layers = 1 };
    VkFramebuffer fb; assert(vkCreateFramebuffer(dev, &fbi, NULL, &fb) == VK_SUCCESS);

    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vp_vs_spv, .pCode = k_vp_vs_spv };
    VkShaderModule vs, fs; assert(vkCreateShaderModule(dev, &smi, NULL, &vs) == VK_SUCCESS);
    smi.codeSize = sizeof k_vp_fs_spv, smi.pCode = k_vp_fs_spv; assert(vkCreateShaderModule(dev, &smi, NULL, &fs) == VK_SUCCESS);
    VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 16 };
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
    VkPipelineLayout pl; assert(vkCreatePipelineLayout(dev, &pli, NULL, &pl) == VK_SUCCESS);
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs, .pName = "main" } };
    VkPipelineVertexInputStateCreateInfo vin = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vps = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_CLOCKWISE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba = { .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &cba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dsi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn };
    VkGraphicsPipelineCreateInfo gpi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vin, .pInputAssemblyState = &ia, .pViewportState = &vps,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &dsi, .layout = pl, .renderPass = rp };
    VkPipeline pipe; assert(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe) == VK_SUCCESS);

    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cmd; assert(vkAllocateCommandBuffers(dev, &cai, &cmd) == VK_SUCCESS);

    int total = 0, bad = 0, drawn_px = 0;
    for (int c = 0; c < NTC; c++) {
        const tc_t *t = &TC[c];
        lagfx_draw_region_t g; memset(&g, 0, sizeof g);
        g.metal = true;
        if (t->vp_set) { g.m_vp_set = true; memcpy(g.m_vp, t->vp, sizeof g.m_vp); }
        if (t->sc_set) { g.m_sc_set = true; memcpy(g.m_sc, t->sc, sizeof g.m_sc); }
        lagfx_vk_render_target_t ext; memset(&ext, 0, sizeof ext); ext.width = W; ext.height = H;   /* set_region only needs the extent (as the executor does) */
        vkResetCommandBuffer(cmd, 0);
        VkCommandBufferBeginInfo bgi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        assert(vkBeginCommandBuffer(cmd, &bgi) == VK_SUCCESS);
        VkClearValue cv; memset(&cv, 0, sizeof cv);
        VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { W, H } }, .clearValueCount = 1, .pClearValues = &cv };
        vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        (void)lagfx_vk_cmd_set_region(cmd, &ext, &g);
        vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 16, t->ndc);
        vkCmdDraw(cmd, 6, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
        VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
        vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &bic);
        assert(vkEndCommandBuffer(cmd) == VK_SUCCESS);
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
        assert(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS);
        assert(vkQueueWaitIdle(q) == VK_SUCCESS);
        int cbad = 0, cnt = 0;
        for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
            const uint8_t *px = map + (j * W + i) * 4;
            const bool got = px[0] == 255 && px[3] == 255, none = px[0] == 0 && px[1] == 0 && px[2] == 0 && px[3] == 0;
            const bool want = expect_px(t, i, j);
            assert(got || none);
            total++; cnt += want;
            if (got != want) { if (cbad++ < 3) printf("  px (%d,%d): got %s want %s\n", i, j, got ? "drawn" : "empty", want ? "drawn" : "empty"); }
        }
        drawn_px += cnt;
        printf("%-56s expected %3d px drawn: %s\n", t->name, cnt, cbad ? "FAIL" : "ok");
        bad += cbad;
    }
    /* the suite must be able to fail: some cases must expect drawn pixels, some none */
    assert(drawn_px > 0);
    printf("viewport-scissor-pixels: %d cases, %d pixels compared, %d mismatches\n", NTC, total, bad);
    vkDeviceWaitIdle(dev);
    return bad ? 1 : 0;
}
