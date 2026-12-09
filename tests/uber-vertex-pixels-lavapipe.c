/*
 * libapplegfx-vulkan — UberCompositeVertex drawn for real (lavapipe) and compared pixel by pixel with a CPU reference.
 * tests/uber-vertex-pixels-lavapipe.c
 *
 * WHAT THIS PROVES: the REAL UberCompositeVertex AIR (tests/fixtures/login_ubercomposite_vert.air.bc), translated by lagfx_air2spv_translate_module(), puts a composite
 * quad where the Metal definition says it goes: clip = mvp.col0 * pos.x + mvp.col1 * pos.y + mvp.col3 (the AIR, see tests/air2spv-arg-bindings-unit.c: mvp = buffer(1)),
 * uv = in1 passed through as (u, v, 0, 1). The reference is computed here from that definition and from the PUBLIC Vulkan viewport transform, not from the module.
 * Cases: 1x full screen, a centred sub-rectangle, a 2x render target, viewport origin/size, scissor, and two draws with two different matrices in one pass (a stale
 * matrix would draw the second quad where the first one is).
 * WHAT IT DOES NOT PROVE: nothing about the product path (draw_descriptors.c: how setVertexBytes data reaches buffer(1), which viewport/scissor/RT size the guest
 * really sets), nothing about Adreno, and nothing about the guest's real mvp values. It is the host half of the 480,270 question: if the translator or the Vulkan state
 * semantics shifted a quad by (W/4, H/4), a case here would fail. A case that PASSES says the shift does not come from this vertex module.
 * Mutation check: the reference with a deliberate (480,270) shift must FAIL against the same image, so the comparison can see such a shift.
 * Without a Vulkan device the test skips (77).
 * SPDX-License-Identifier: MIT
 */
#include "libapplegfx-vulkan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef LAGFX_HAVE_VULKAN
int main(void) { return 77; }
#else
#include <vulkan/vulkan.h>
#include "air/bitcode_reader.h"
#include "air2spv/translate.h"

#ifndef SRCDIR
#define SRCDIR "."
#endif

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

/* fragment: out = in at Location 1 (the translated vertex's second output = (u, v, 0, 1)); hand-written, spirv-as syntax is not available at build time, so the words are literal */
static const uint32_t k_fs[] = {
    0x07230203u, 0x00010000u, 0x00000000u, 0x0000000Fu, 0x00000000u,
    0x00020011u, 0x00000001u,                                         /* Capability Shader */
    0x0003000Eu, 0x00000000u, 0x00000000u,                            /* MemoryModel Logical Simple */
    0x0007000Fu, 0x00000004u, 0x00000001u, 0x6E69616Du, 0x00000000u, 0x00000002u, 0x00000003u, /* EntryPoint Fragment %1 "main" %2 %3 */
    0x00030010u, 0x00000001u, 0x00000007u,                            /* ExecutionMode %1 OriginUpperLeft */
    0x00040047u, 0x00000002u, 0x0000001Eu, 0x00000001u,               /* Decorate %2 Location 1 */
    0x00040047u, 0x00000003u, 0x0000001Eu, 0x00000000u,               /* Decorate %3 Location 0 */
    0x00020013u, 0x00000004u,                                         /* %4 = void */
    0x00030021u, 0x00000005u, 0x00000004u,                            /* %5 = void() */
    0x00030016u, 0x00000006u, 0x00000020u,                            /* %6 = float */
    0x00040017u, 0x00000007u, 0x00000006u, 0x00000004u,               /* %7 = vec4 */
    0x00040020u, 0x00000008u, 0x00000001u, 0x00000007u,               /* %8 = ptr Input vec4 */
    0x00040020u, 0x00000009u, 0x00000003u, 0x00000007u,               /* %9 = ptr Output vec4 */
    0x0004003Bu, 0x00000008u, 0x00000002u, 0x00000001u,               /* %2 = Input var */
    0x0004003Bu, 0x00000009u, 0x00000003u, 0x00000003u,               /* %3 = Output var */
    0x00050036u, 0x00000004u, 0x00000001u, 0x00000000u, 0x00000005u,  /* %1 = Function */
    0x000200F8u, 0x0000000Au,                                         /* %10 = Label */
    0x0004003Du, 0x00000007u, 0x0000000Bu, 0x00000002u,               /* %11 = Load %2 */
    0x0003003Eu, 0x00000003u, 0x0000000Bu,                            /* Store %3 %11 */
    0x000100FDu,                                                      /* Return */
    0x00010038u,                                                      /* FunctionEnd */
};

typedef struct { VkInstance inst; VkPhysicalDevice pd; VkDevice dev; VkQueue q; uint32_t qf; VkCommandPool pool; VkPhysicalDeviceMemoryProperties mp; } vk_t;
static vk_t V;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < V.mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (V.mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}
static void mkbuf(VkDeviceSize n, VkBufferUsageFlags u, VkBuffer *b, VkDeviceMemory *m, void **map) {
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u };
    vkCreateBuffer(V.dev, &bi, NULL, b);
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(V.dev, *b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
        .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    vkAllocateMemory(V.dev, &ai, NULL, m);
    vkBindBufferMemory(V.dev, *b, *m, 0);
    vkMapMemory(V.dev, *m, 0, VK_WHOLE_SIZE, 0, map);
    memset(*map, 0, (size_t)n);
}

static int vk_up(void) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    if (vkCreateInstance(&ci, NULL, &V.inst) != VK_SUCCESS) return -1;
    uint32_t n = 0; vkEnumeratePhysicalDevices(V.inst, &n, NULL);
    if (!n) return -1;
    VkPhysicalDevice pds[8]; if (n > 8) n = 8; vkEnumeratePhysicalDevices(V.inst, &n, pds);
    V.pd = VK_NULL_HANDLE;
    for (uint32_t i = 0; i < n; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { V.pd = pds[i]; break; } }
    if (!V.pd) V.pd = pds[0];
    VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(V.pd, &p);
    if (p.apiVersion < VK_API_VERSION_1_3) return -1;
    vkGetPhysicalDeviceMemoryProperties(V.pd, &V.mp);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &nq, NULL);
    VkQueueFamilyProperties qp[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(V.pd, &nq, qp);
    V.qf = 0xffffffffu;
    for (uint32_t i = 0; i < nq; i++) if (qp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { V.qf = i; break; }
    if (V.qf == 0xffffffffu) return -1;
    float pr = 1.0f;
    VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = V.qf, .queueCount = 1, .pQueuePriorities = &pr };
    VkPhysicalDeviceVulkan13Features f13 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .dynamicRendering = VK_TRUE };
    VkDeviceCreateInfo di = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f13, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi };
    if (vkCreateDevice(V.pd, &di, NULL, &V.dev) != VK_SUCCESS) return -1;
    vkGetDeviceQueue(V.dev, V.qf, 0, &V.q);
    VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = V.qf };
    vkCreateCommandPool(V.dev, &pi, NULL, &V.pool);
    return 0;
}

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); rewind(f);
    uint8_t *b = malloc((size_t)l); if (fread(b, 1, (size_t)l, f) != (size_t)l) { fclose(f); free(b); return NULL; }
    fclose(f); *n = (size_t)l; return b;
}

/* ---- one scenario: render size, N draws (each a rect in "guest" units + a 4x4 column-major mvp), viewport, scissor ---- */
typedef struct { float x0, y0, x1, y1; float m[16]; } draw_t;   /* m[4*c + r]: column c */
typedef struct { uint32_t w, h; VkViewport vp; VkRect2D sc; size_t nd; draw_t d[4]; } scene_t;

typedef struct { VkShaderModule vs, fs; VkDescriptorSetLayout dsl; VkPipelineLayout pl; VkPipeline pipe; VkDescriptorPool dp; } pipe_t;

static int build_pipe(pipe_t *P, const uint8_t *vs_spv, size_t vs_bytes) {
    VkShaderModuleCreateInfo sv = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vs_bytes, .pCode = (const uint32_t *)(const void *)vs_spv };
    VkShaderModuleCreateInfo sf = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_fs, .pCode = k_fs };
    if (vkCreateShaderModule(V.dev, &sv, NULL, &P->vs) != VK_SUCCESS || vkCreateShaderModule(V.dev, &sf, NULL, &P->fs) != VK_SUCCESS) return -1;
    VkDescriptorSetLayoutBinding b = { .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_VERTEX_BIT };
    VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b };
    vkCreateDescriptorSetLayout(V.dev, &dl, NULL, &P->dsl);
    VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &P->dsl };
    vkCreatePipelineLayout(V.dev, &pl, NULL, &P->pl);
    VkPipelineShaderStageCreateInfo st[2] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = P->vs, .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = P->fs, .pName = "main" } };
    VkVertexInputBindingDescription vb = { .binding = 0, .stride = 20, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[3] = { { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 }, { 2, 0, VK_FORMAT_R32_SFLOAT, 16 } };
    VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
        .vertexAttributeDescriptionCount = 3, .pVertexAttributeDescriptions = va };
    VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP };
    VkPipelineViewportStateCreateInfo vp = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
    VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
    VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 0xf };
    VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dyn };
    VkFormat cf = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo ri = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &cf };
    VkGraphicsPipelineCreateInfo gi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &ds, .layout = P->pl };
    if (vkCreateGraphicsPipelines(V.dev, VK_NULL_HANDLE, 1, &gi, NULL, &P->pipe) != VK_SUCCESS) return -1;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16 };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 16, .poolSizeCount = 1, .pPoolSizes = &ps };
    vkCreateDescriptorPool(V.dev, &dpi, NULL, &P->dp);
    return 0;
}

/* renders the scene, returns malloc'd RGBA8 w*h */
static uint8_t *render(const pipe_t *P, const scene_t *S) {
    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { S->w, S->h, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VkImage im; vkCreateImage(V.dev, &ii, NULL, &im);
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(V.dev, im, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VkDeviceMemory imm; vkAllocateMemory(V.dev, &ai, NULL, &imm); vkBindImageMemory(V.dev, im, imm, 0);
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkImageView iv; vkCreateImageView(V.dev, &vi, NULL, &iv);

    size_t px = (size_t)S->w * S->h * 4;
    VkBuffer rb; VkDeviceMemory rm; void *rmap; mkbuf(px, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb, &rm, &rmap);
    VkBuffer vbuf[4], mbuf[4]; VkDeviceMemory vmem[4], mmem[4]; void *vmap, *mmap; VkDescriptorSet ds[4];
    for (size_t i = 0; i < S->nd; i++) {
        const draw_t *d = &S->d[i];
        mkbuf(80, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vbuf[i], &vmem[i], &vmap);
        /* triangle strip order: (x0,y0) (x1,y0) (x0,y1) (x1,y1); uv = the corner's (0|1, 0|1); in2 = 0 */
        const float c[4][2] = { { d->x0, d->y0 }, { d->x1, d->y0 }, { d->x0, d->y1 }, { d->x1, d->y1 } };
        const float uvs[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
        float *vf = vmap; for (int k = 0; k < 4; k++) { vf[k * 5 + 0] = c[k][0]; vf[k * 5 + 1] = c[k][1]; vf[k * 5 + 2] = uvs[k][0]; vf[k * 5 + 3] = uvs[k][1]; vf[k * 5 + 4] = 0.0f; }
        mkbuf(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &mbuf[i], &mmem[i], &mmap);
        memcpy(mmap, d->m, 64);
        VkDescriptorSetAllocateInfo da = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = P->dp, .descriptorSetCount = 1, .pSetLayouts = &P->dsl };
        vkAllocateDescriptorSets(V.dev, &da, &ds[i]);
        VkDescriptorBufferInfo bi = { mbuf[i], 0, 64 };
        VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds[i], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi };
        vkUpdateDescriptorSets(V.dev, 1, &w, 0, NULL);
    }
    VkCommandBufferAllocateInfo cba = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = V.pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; vkAllocateCommandBuffers(V.dev, &cba, &cb);
    VkCommandBufferBeginInfo bg = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cb, &bg);
    VkImageMemoryBarrier b1 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = im, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
    VkRenderingAttachmentInfo ca = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = iv, .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = { .color = { .float32 = { 0, 0, 0, 0 } } } };
    VkRenderingInfo rg = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { S->w, S->h } }, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca };
    vkCmdBeginRendering(cb, &rg);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, P->pipe);
    vkCmdSetViewport(cb, 0, 1, &S->vp);
    vkCmdSetScissor(cb, 0, 1, &S->sc);
    for (size_t i = 0; i < S->nd; i++) {
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cb, 0, 1, &vbuf[i], &off);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, P->pl, 0, 1, &ds[i], 0, NULL);
        vkCmdDraw(cb, 4, 1, 0, 0);
    }
    vkCmdEndRendering(cb);
    VkImageMemoryBarrier b2 = b1; b2.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT; b2.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b2.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL; b2.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b2);
    VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { S->w, S->h, 1 } };
    vkCmdCopyImageToBuffer(cb, im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &cp);
    vkEndCommandBuffer(cb);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    vkQueueSubmit(V.q, 1, &si, VK_NULL_HANDLE); vkQueueWaitIdle(V.q);
    uint8_t *out = malloc(px); memcpy(out, rmap, px);
    vkFreeCommandBuffers(V.dev, V.pool, 1, &cb);
    vkDestroyImageView(V.dev, iv, NULL); vkDestroyImage(V.dev, im, NULL); vkFreeMemory(V.dev, imm, NULL);
    vkDestroyBuffer(V.dev, rb, NULL); vkFreeMemory(V.dev, rm, NULL);
    for (size_t i = 0; i < S->nd; i++) { vkDestroyBuffer(V.dev, vbuf[i], NULL); vkFreeMemory(V.dev, vmem[i], NULL); vkDestroyBuffer(V.dev, mbuf[i], NULL); vkFreeMemory(V.dev, mmem[i], NULL); }
    vkResetDescriptorPool(V.dev, P->dp, 0);
    return out;
}

/* ---- the reference: the Metal definition of the vertex function + the Vulkan viewport transform + pixel-centre coverage; later draws overwrite earlier ones ---- */
static void reference(const scene_t *S, int shift_x, int shift_y, uint8_t *exp /* w*h*4, A=255 covered, 0 not */, float *eu, float *ev) {
    memset(exp, 0, (size_t)S->w * S->h * 4);
    for (size_t di = 0; di < S->nd; di++) {
        const draw_t *d = &S->d[di];
        float cx[4], cy[4];
        const float px[4] = { d->x0, d->x1, d->x0, d->x1 }, py[4] = { d->y0, d->y0, d->y1, d->y1 };
        for (int k = 0; k < 4; k++) {
            float x = d->m[0] * px[k] + d->m[4] * py[k] + d->m[12];
            float y = d->m[1] * px[k] + d->m[5] * py[k] + d->m[13];
            float w = d->m[3] * px[k] + d->m[7] * py[k] + d->m[15];
            cx[k] = S->vp.x + (x / w + 1.0f) * 0.5f * S->vp.width + (float)shift_x;
            cy[k] = S->vp.y + (y / w + 1.0f) * 0.5f * S->vp.height + (float)shift_y;
        }
        float fx0 = cx[0], fx1 = cx[1], fy0 = cy[0], fy1 = cy[2];   /* axis aligned (no rotation in these matrices) */
        for (uint32_t j = 0; j < S->h; j++) for (uint32_t i = 0; i < S->w; i++) {
            float sx = (float)i + 0.5f, sy = (float)j + 0.5f;
            if (sx < fx0 || sx >= fx1 || sy < fy0 || sy >= fy1) continue;
            if ((int)i < S->sc.offset.x || (int)i >= S->sc.offset.x + (int)S->sc.extent.width || (int)j < S->sc.offset.y || (int)j >= S->sc.offset.y + (int)S->sc.extent.height) continue;
            size_t o = ((size_t)j * S->w + i);
            exp[o * 4 + 3] = 255; eu[o] = (sx - fx0) / (fx1 - fx0); ev[o] = (sy - fy0) / (fy1 - fy0);
        }
    }
}

/* returns the number of wrong pixels: coverage differs, or (both covered) uv differs by more than 2/255 */
static size_t compare(const scene_t *S, const uint8_t *got, const uint8_t *exp, const float *eu, const float *ev, size_t *covered) {
    size_t bad = 0, cov = 0;
    for (size_t o = 0; o < (size_t)S->w * S->h; o++) {
        int ge = got[o * 4 + 3] == 255, ee = exp[o * 4 + 3] == 255;
        cov += (size_t)ee;
        if (ge != ee) { bad++; continue; }
        if (!ee) continue;
        if (fabsf(got[o * 4 + 0] / 255.0f - eu[o]) > 2.0f / 255.0f || fabsf(got[o * 4 + 1] / 255.0f - ev[o]) > 2.0f / 255.0f) bad++;
    }
    if (covered) *covered = cov;
    return bad;
}

static void ortho(float *m, float W, float H) {   /* guest pixels (0..W, 0..H) -> NDC (-1..1), column major, y down like Vulkan */
    memset(m, 0, 64); m[0] = 2.0f / W; m[5] = 2.0f / H; m[10] = 1.0f; m[12] = -1.0f; m[13] = -1.0f; m[15] = 1.0f;
}

static void run(const pipe_t *P, const char *name, const scene_t *S, int expect_pass) {
    size_t n = (size_t)S->w * S->h;
    uint8_t *got = render(P, S), *exp = malloc(n * 4); float *eu = calloc(n, 4), *ev = calloc(n, 4);
    reference(S, 0, 0, exp, eu, ev);
    size_t cov = 0, bad = compare(S, got, exp, eu, ev, &cov);
    printf("  %-48s %ux%u covered %zu  wrong %zu\n", name, S->w, S->h, cov, bad);
    if (expect_pass) CHECK(bad == 0 && cov > 0, "%s: %zu pixels differ from the reference (covered %zu)", name, bad, cov);
    /* mutation: the same image against a reference moved by (W/4, H/4) must NOT match, otherwise this comparison could not see the 480,270 shift */
    if (expect_pass && cov > 0 && cov < n) {
        reference(S, (int)(S->w / 4), (int)(S->h / 4), exp, eu, ev);
        size_t b2 = compare(S, got, exp, eu, ev, NULL);
        CHECK(b2 > 0, "%s: mutation (shift by W/4,H/4) not detected", name);
    }
    free(got); free(exp); free(eu); free(ev);
}

int main(void) {
    if (vk_up() != 0) { printf("SKIP: no Vulkan 1.3 device\n"); return 77; }
    size_t an = 0; uint8_t *air = slurp(SRCDIR "/fixtures/login_ubercomposite_vert.air.bc", &an);
    if (!air) air = slurp(SRCDIR "/tests/fixtures/login_ubercomposite_vert.air.bc", &an);
    if (!air) { printf("FAIL: fixture missing\n"); return 1; }
    lagfx_air_module_t *mod = NULL;
    if (lagfx_air_module_open(air, an, &mod) != LAGFX_OK || !mod) { printf("FAIL: module open\n"); return 1; }
    uint8_t *spv = NULL; size_t sn = 0;
    if (lagfx_air2spv_translate_module(mod, &spv, &sn) != LAGFX_OK) { printf("FAIL: translate\n"); return 1; }
    pipe_t P; memset(&P, 0, sizeof P);
    if (build_pipe(&P, spv, sn) != 0) { printf("FAIL: pipeline build with the translated vertex module\n"); return 1; }
    printf("uber-vertex-pixels: translated vertex module %zu bytes, device ok\n", sn);

    const float W = 1920, H = 1080;
    scene_t S; memset(&S, 0, sizeof S);

    /* 1. 1x, full screen: every pixel covered, uv = pixel position */
    S = (scene_t){ .w = 1920, .h = 1080, .vp = { 0, 0, W, H, 0, 1 }, .sc = { { 0, 0 }, { 1920, 1080 } }, .nd = 1 };
    S.d[0] = (draw_t){ 0, 0, W, H, { 0 } }; ortho(S.d[0].m, W, H);
    run(&P, "1x full screen", &S, 1);

    /* 2. 1x, the centred half-size rectangle (480,270)-(1440,810) in guest pixels */
    S.d[0] = (draw_t){ 480, 270, 1440, 810, { 0 } }; ortho(S.d[0].m, W, H);
    run(&P, "1x centred rect (480,270)-(1440,810)", &S, 1);

    /* 3. 2x render target, matrix and viewport both for the 2x size, quad in 2x pixels = the same picture */
    S = (scene_t){ .w = 3840, .h = 2160, .vp = { 0, 0, 2 * W, 2 * H, 0, 1 }, .sc = { { 0, 0 }, { 3840, 2160 } }, .nd = 1 };
    S.d[0] = (draw_t){ 0, 0, 2 * W, 2 * H, { 0 } }; ortho(S.d[0].m, 2 * W, 2 * H);
    run(&P, "2x RT, 2x matrix, 2x viewport", &S, 1);

    /* 4. 2x render target but the matrix of the 1x picture (points, not pixels) and a 2x viewport: the NDC does the scaling, the quad still covers the whole target */
    S.d[0] = (draw_t){ 0, 0, W, H, { 0 } }; ortho(S.d[0].m, W, H);
    run(&P, "2x RT, 1x matrix (points), 2x viewport", &S, 1);

    /* 5. viewport = the centred half-size rect of a 1x target, quad = the full NDC square: the picture lands at (480,270) at half size. THIS is the shape of the
     *    observed shift; it is what the Vulkan state says, so the reference and the image agree. It is a hypothesis for the device log, not a finding. */
    S = (scene_t){ .w = 1920, .h = 1080, .vp = { 480, 270, 960, 540, 0, 1 }, .sc = { { 0, 0 }, { 1920, 1080 } }, .nd = 1 };
    S.d[0] = (draw_t){ 0, 0, W, H, { 0 } }; ortho(S.d[0].m, W, H);
    run(&P, "viewport (480,270,960,540), full-NDC quad", &S, 1);

    /* 6. scissor cuts a full-screen quad to (480,270,960,540) */
    S = (scene_t){ .w = 1920, .h = 1080, .vp = { 0, 0, W, H, 0, 1 }, .sc = { { 480, 270 }, { 960, 540 } }, .nd = 1 };
    S.d[0] = (draw_t){ 0, 0, W, H, { 0 } }; ortho(S.d[0].m, W, H);
    run(&P, "scissor (480,270,960,540), full quad", &S, 1);

    /* 7. two draws, two matrices, one pass: the second quad must not be drawn where the first matrix put the first one (stale matrix) */
    S = (scene_t){ .w = 1920, .h = 1080, .vp = { 0, 0, W, H, 0, 1 }, .sc = { { 0, 0 }, { 1920, 1080 } }, .nd = 2 };
    S.d[0] = (draw_t){ 100, 100, 700, 500, { 0 } }; ortho(S.d[0].m, W, H);
    S.d[1] = (draw_t){ 100, 100, 700, 500, { 0 } }; ortho(S.d[1].m, W, H); S.d[1].m[12] += 2.0f * 800.0f / W; S.d[1].m[13] += 2.0f * 400.0f / H;   /* col3 translated by (800,400) px */
    run(&P, "two draws, two matrices (col3 translation)", &S, 1);

    /* 8. the matrix column order: swapping col0/col1 of a rotation-free matrix is a transposition error; a non-symmetric matrix must give a DIFFERENT image from its transpose */
    S = (scene_t){ .w = 1920, .h = 1080, .vp = { 0, 0, W, H, 0, 1 }, .sc = { { 0, 0 }, { 1920, 1080 } }, .nd = 1 };
    S.d[0] = (draw_t){ 200, 200, 800, 600, { 0 } }; ortho(S.d[0].m, W, H); S.d[0].m[13] = -0.5f; S.d[0].m[12] = -0.25f;
    run(&P, "col3 translation only (-0.25,-0.5 in NDC)", &S, 1);

    vkDestroyPipeline(V.dev, P.pipe, NULL);
    printf("%s (%d failure%s)\n", g_fail ? "FAILED" : "PASS", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
#endif
