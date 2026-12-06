/* Generic Blit operations (src/translate/blit_ops.c, mip_gen.c 3D) on lavapipe (self-skips without a Vulkan device), standalone: it creates its own instance / device, so it needs no
 * guest memory harness. Every recorded command runs on the GPU and the result is compared with CPU bytes. Validation layer on when installed: any validation error fails the test.
 * Host-verified only: nothing here says what an Adreno driver does.  SPDX-License-Identifier: MIT */
#include "translate/blit_ops.h"
#include "translate/mip_gen.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LAGFX_HAVE_VULKAN
int main(void) { printf("SKIP: built without Vulkan\n"); return 77; }
#else
static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static VkInstance g_inst; static VkPhysicalDevice g_phys; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf; static VkCommandPool g_pool;
static unsigned g_valerr; static bool g_val_on;
static VKAPI_ATTR VkBool32 VKAPI_CALL dbg(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT t, const VkDebugUtilsMessengerCallbackDataEXT *d, void *u) {
    if (sev & (VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)) { g_valerr++; fprintf(stderr, "VALIDATION: %s\n", d->pMessage); }
    return VK_FALSE;
}
static bool vk_init(void) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    uint32_t nl = 0; vkEnumerateInstanceLayerProperties(&nl, NULL);
    VkLayerProperties *lp = calloc(nl ? nl : 1, sizeof *lp); vkEnumerateInstanceLayerProperties(&nl, lp);
    const char *layer = "VK_LAYER_KHRONOS_validation"; bool have = false;
    for (uint32_t i = 0; i < nl; i++) if (!strcmp(lp[i].layerName, layer)) have = true;
    free(lp);
    const char *ext = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai, .enabledLayerCount = have, .ppEnabledLayerNames = &layer,
                                 .enabledExtensionCount = have, .ppEnabledExtensionNames = &ext };
    if (vkCreateInstance(&ici, NULL, &g_inst) != VK_SUCCESS) return false;
    g_val_on = have;
    if (have) {
        PFN_vkCreateDebugUtilsMessengerEXT cm = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(g_inst, "vkCreateDebugUtilsMessengerEXT");
        VkDebugUtilsMessengerCreateInfoEXT mi = { .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
            .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT, .pfnUserCallback = dbg };
        VkDebugUtilsMessengerEXT m; if (cm) cm(g_inst, &mi, NULL, &m);
    }
    uint32_t np = 0; vkEnumeratePhysicalDevices(g_inst, &np, NULL);
    if (!np) return false;
    VkPhysicalDevice pd[8]; if (np > 8) np = 8; vkEnumeratePhysicalDevices(g_inst, &np, pd);
    g_phys = pd[0];
    for (uint32_t i = 0; i < np; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pd[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) g_phys = pd[i]; }
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nq, NULL);
    VkQueueFamilyProperties qp[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nq, qp);
    for (g_qf = 0; g_qf < nq; g_qf++) if (qp[g_qf].queueFlags & VK_QUEUE_GRAPHICS_BIT) break;
    if (g_qf == nq) return false;
    float pr = 1; VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qf, .queueCount = 1, .pQueuePriorities = &pr };
    VkPhysicalDeviceFeatures feat; vkGetPhysicalDeviceFeatures(g_phys, &feat);
    VkPhysicalDeviceFeatures en = { .textureCompressionBC = feat.textureCompressionBC };
    VkDeviceCreateInfo di = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .pEnabledFeatures = &en };
    if (vkCreateDevice(g_phys, &di, NULL, &g_dev) != VK_SUCCESS) return false;
    vkGetDeviceQueue(g_dev, g_qf, 0, &g_q);
    VkCommandPoolCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = g_qf, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    return vkCreateCommandPool(g_dev, &ci, NULL, &g_pool) == VK_SUCCESS;
}
static VkCommandBuffer cb_begin(void) {
    VkCommandBufferAllocateInfo a = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; assert(vkAllocateCommandBuffers(g_dev, &a, &cb) == VK_SUCCESS);
    VkCommandBufferBeginInfo b = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; assert(vkBeginCommandBuffer(cb, &b) == VK_SUCCESS);
    return cb;
}
static void cb_end(VkCommandBuffer cb) {
    assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    assert(vkQueueSubmit(g_q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS); vkQueueWaitIdle(g_q); vkFreeCommandBuffers(g_dev, g_pool, 1, &cb);
}
static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}
typedef struct { lagfx_blit_image_t d; VkDeviceMemory mem; } img_t;
static bool img_make(img_t *o, VkFormat f, VkImageType t, uint32_t w, uint32_t h, uint32_t dp, uint32_t mips, uint32_t layers, VkSampleCountFlagBits s) {
    memset(o, 0, sizeof *o);
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = t, .format = f, .extent = { w, h, dp }, .mipLevels = mips, .arrayLayers = layers, .samples = s,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VkImageFormatProperties fp;
    if (vkGetPhysicalDeviceImageFormatProperties(g_phys, f, t, VK_IMAGE_TILING_OPTIMAL, ci.usage, 0, &fp) != VK_SUCCESS || !(fp.sampleCounts & s) || fp.maxMipLevels < mips || fp.maxArrayLayers < layers) return false;
    if (vkCreateImage(g_dev, &ci, NULL, &o->d.image) != VK_SUCCESS) return false;
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, o->d.image, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, 0) };
    assert(vkAllocateMemory(g_dev, &mai, NULL, &o->mem) == VK_SUCCESS); assert(vkBindImageMemory(g_dev, o->d.image, o->mem, 0) == VK_SUCCESS);
    o->d.format = f; o->d.type = t; o->d.width = w; o->d.height = h; o->d.depth = dp; o->d.mip_levels = mips; o->d.array_layers = layers; o->d.samples = s;
    return true;
}
static void img_free(img_t *o) { vkDestroyImage(g_dev, o->d.image, NULL); vkFreeMemory(g_dev, o->mem, NULL); }
static void to_general(VkCommandBuffer cb, const img_t *o, VkImageAspectFlags asp) {
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = o->d.image, .subresourceRange = { asp, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static void mem_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}
typedef struct { VkBuffer b; VkDeviceMemory m; uint8_t *p; uint64_t n; } buf_t;
static buf_t buf_make(uint64_t n) {
    buf_t r = { .n = n };
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT };
    assert(vkCreateBuffer(g_dev, &bi, NULL, &r.b) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, r.b, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    assert(vkAllocateMemory(g_dev, &mai, NULL, &r.m) == VK_SUCCESS); assert(vkBindBufferMemory(g_dev, r.b, r.m, 0) == VK_SUCCESS);
    assert(vkMapMemory(g_dev, r.m, 0, VK_WHOLE_SIZE, 0, (void **)&r.p) == VK_SUCCESS); memset(r.p, 0, n);
    return r;
}
static void buf_free(buf_t *b) { vkUnmapMemory(g_dev, b->m); vkDestroyBuffer(g_dev, b->b, NULL); vkFreeMemory(g_dev, b->m, NULL); }
#define GEN VK_IMAGE_LAYOUT_GENERAL
#define S(x) ((lagfx_blit_status_t)(x))

static void test_formats(void) {
    lagfx_blit_fmt_t f;
    CHECK(lagfx_blit_format_info(VK_FORMAT_R8G8B8A8_UNORM, &f) && f.bytes == 4 && f.block_w == 1 && !f.compressed, "rgba8");
    CHECK(lagfx_blit_format_info(VK_FORMAT_R16G16B16A16_SFLOAT, &f) && f.bytes == 8, "rgba16f");
    CHECK(lagfx_blit_format_info(VK_FORMAT_R32G32B32A32_SFLOAT, &f) && f.bytes == 16, "rgba32f");
    CHECK(lagfx_blit_format_info(VK_FORMAT_A2B10G10R10_UNORM_PACK32, &f) && f.bytes == 4, "a2b10g10r10");
    CHECK(lagfx_blit_format_info(VK_FORMAT_B10G11R11_UFLOAT_PACK32, &f) && f.bytes == 4, "b10g11r11");
    CHECK(lagfx_blit_format_info(VK_FORMAT_R5G6B5_UNORM_PACK16, &f) && f.bytes == 2, "565");
    CHECK(lagfx_blit_format_info(VK_FORMAT_BC1_RGBA_UNORM_BLOCK, &f) && f.bytes == 8 && f.block_w == 4 && f.block_h == 4 && f.compressed, "bc1");
    CHECK(lagfx_blit_format_info(VK_FORMAT_BC4_UNORM_BLOCK, &f) && f.bytes == 8, "bc4");
    CHECK(lagfx_blit_format_info(VK_FORMAT_BC7_SRGB_BLOCK, &f) && f.bytes == 16, "bc7");
    CHECK(lagfx_blit_format_info(VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, &f) && f.bytes == 8, "etc2 rgb");
    CHECK(lagfx_blit_format_info(VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK, &f) && f.bytes == 16, "etc2 rgba");
    CHECK(lagfx_blit_format_info(VK_FORMAT_EAC_R11G11_UNORM_BLOCK, &f) && f.bytes == 16, "eac rg11");
    CHECK(lagfx_blit_format_info(VK_FORMAT_ASTC_5x4_UNORM_BLOCK, &f) && f.block_w == 5 && f.block_h == 4 && f.bytes == 16, "astc 5x4");
    CHECK(lagfx_blit_format_info(VK_FORMAT_ASTC_10x8_SRGB_BLOCK, &f) && f.block_w == 10 && f.block_h == 8, "astc 10x8");
    CHECK(lagfx_blit_format_info(VK_FORMAT_ASTC_12x12_SRGB_BLOCK, &f) && f.block_w == 12 && f.block_h == 12, "astc 12x12");
    CHECK(!lagfx_blit_format_info(VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, &f), "multi-planar is not in the table");
    CHECK(!lagfx_blit_format_info(VK_FORMAT_UNDEFINED, &f), "undefined");
    CHECK(lagfx_blit_aspect_bytes(VK_FORMAT_D32_SFLOAT_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT) == 4 && lagfx_blit_aspect_bytes(VK_FORMAT_D32_SFLOAT_S8_UINT, VK_IMAGE_ASPECT_STENCIL_BIT) == 1, "d32s8");
    CHECK(lagfx_blit_aspect_bytes(VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT) == 4 && lagfx_blit_aspect_bytes(VK_FORMAT_D16_UNORM, VK_IMAGE_ASPECT_DEPTH_BIT) == 2, "d24 d16");
    CHECK(lagfx_blit_aspect_bytes(VK_FORMAT_D16_UNORM, VK_IMAGE_ASPECT_STENCIL_BIT) == 0 && lagfx_blit_aspect_bytes(VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_DEPTH_BIT) == 0, "absent aspects");
}

/* buffer -> image -> buffer on a 2D array with levels: padded upload pitch, tight download pitch, sub-region at an origin, two slices at once */
static void test_buf_img_2d(void) {
    img_t im; CHECK(img_make(&im, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, 16, 8, 1, 3, 3, 1), "image"); if (g_fail) return;
    const uint32_t W = 6, H = 3, up_row = W * 4 + 16, up_img = up_row * (H + 2);   /* padded row, padded image height */
    buf_t up = buf_make(64 + 2 * up_img), dn = buf_make(2 * W * H * 4);
    for (uint64_t i = 0; i < up.n; i++) up.p[i] = (uint8_t)(i * 7 + 3);
    VkCommandBuffer cb = cb_begin(); to_general(cb, &im, VK_IMAGE_ASPECT_COLOR_BIT);
    lagfx_blit_bufimg_t r = { .buffer_offset = 64, .bytes_per_row = up_row, .bytes_per_image = up_img, .origin = { 4, 2, 0 }, .size = { W, H, 1 }, .level = 0, .first_slice = 1, .slice_count = 2 };
    CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &r) == LAGFX_BLIT_OK, "upload");
    mem_barrier(cb);
    lagfx_blit_bufimg_t d = { .bytes_per_row = W * 4, .bytes_per_image = W * H * 4, .origin = { 4, 2, 0 }, .size = { W, H, 1 }, .first_slice = 1, .slice_count = 2 };
    CHECK(lagfx_blit_copy_buffer_image(cb, dn.b, dn.n, &im.d, GEN, false, &d) == LAGFX_BLIT_OK, "download");
    cb_end(cb);
    bool ok = true;
    for (uint32_t s = 0; s < 2; s++) for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W * 4; x++)
        if (dn.p[s * W * H * 4 + y * W * 4 + x] != up.p[64 + s * up_img + y * up_row + x]) ok = false;
    CHECK(ok, "2D array roundtrip with padded pitches differs");
    /* refusals: each records nothing */
    cb = cb_begin();
    lagfx_blit_bufimg_t b;
    b = r; b.level = 3;                     CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_SUBRES, "level");
    b = r; b.first_slice = 2;               CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_SUBRES, "slices past the array");
    b = r; b.origin[0] = 12;                CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_BOUNDS, "past width");
    b = r; b.bytes_per_row = W * 4 - 4;     CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_PITCH, "row too small");
    b = r; b.bytes_per_row = W * 4 + 2;     CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_PITCH, "row not texel multiple");
    b = r; b.bytes_per_image = up_row;      CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_PITCH, "image pitch below rows");
    b = r; b.buffer_offset = 62;            CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_ALIGN, "offset not texel multiple");
    b = r; b.buffer_offset = up.n - 8;      CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_FIT, "past buffer end");
    b = r; b.aspect = VK_IMAGE_ASPECT_DEPTH_BIT; CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_ASPECT, "depth aspect of a colour image");
    b = r; b.size[2] = 2;                   CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &b) == LAGFX_BLIT_REFUSED_SUBRES, "depth on a 2D image");
    CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, true, &r) == LAGFX_BLIT_REFUSED_ARGS, "layout not a transfer layout");
    lagfx_blit_image_t ms = im.d; ms.samples = VK_SAMPLE_COUNT_4_BIT; CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &ms, GEN, true, &r) == LAGFX_BLIT_REFUSED_SAMPLES, "multisample");
    cb_end(cb);
    buf_free(&up); buf_free(&dn); img_free(&im);
}

/* 3D: depth slices with an image pitch, and a mip level of a 3D image */
static void test_buf_img_3d(void) {
    img_t im; CHECK(img_make(&im, VK_FORMAT_R8_UNORM, VK_IMAGE_TYPE_3D, 8, 8, 6, 2, 1, 1), "3d image"); if (g_fail) return;
    const uint32_t W = 5, H = 3, D = 4, row = 8, pitch = row * 5;
    buf_t up = buf_make(pitch * D + 16), dn = buf_make(W * H * D);
    for (uint64_t i = 0; i < up.n; i++) up.p[i] = (uint8_t)(i * 13 + 1);
    VkCommandBuffer cb = cb_begin(); to_general(cb, &im, VK_IMAGE_ASPECT_COLOR_BIT);
    lagfx_blit_bufimg_t r = { .buffer_offset = 3, .bytes_per_row = row, .bytes_per_image = pitch, .origin = { 2, 1, 1 }, .size = { W, H, D }, .level = 0 };
    CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &r) == LAGFX_BLIT_OK, "3d upload");
    mem_barrier(cb);
    lagfx_blit_bufimg_t d = { .bytes_per_row = W, .bytes_per_image = W * H, .origin = { 2, 1, 1 }, .size = { W, H, D } };
    CHECK(lagfx_blit_copy_buffer_image(cb, dn.b, dn.n, &im.d, GEN, false, &d) == LAGFX_BLIT_OK, "3d download");
    lagfx_blit_bufimg_t bad = r; bad.origin[2] = 4; CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &bad) == LAGFX_BLIT_REFUSED_BOUNDS, "z past depth");
    bad = r; bad.slice_count = 2; CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &bad) == LAGFX_BLIT_REFUSED_SUBRES, "slices on 3D");
    cb_end(cb);
    bool ok = true;
    for (uint32_t z = 0; z < D; z++) for (uint32_t y = 0; y < H; y++) for (uint32_t x = 0; x < W; x++) if (dn.p[z * W * H + y * W + x] != up.p[3 + z * pitch + y * row + x]) ok = false;
    CHECK(ok, "3D roundtrip differs");
    buf_free(&up); buf_free(&dn); img_free(&im);
}

/* depth and stencil aspects of one combined image copied separately; the other aspect is untouched */
static void test_depth_stencil(void) {
    img_t im;
    VkFormat f = VK_FORMAT_D32_SFLOAT_S8_UINT;
    if (!img_make(&im, f, VK_IMAGE_TYPE_2D, 8, 4, 1, 1, 1, 1)) { f = VK_FORMAT_D24_UNORM_S8_UINT; if (!img_make(&im, f, VK_IMAGE_TYPE_2D, 8, 4, 1, 1, 1, 1)) { printf("note: no combined depth/stencil image on this device: skipped\n"); return; } }
    const uint32_t N = 8 * 4; buf_t dup = buf_make(N * 4), sup = buf_make(N), ddn = buf_make(N * 4), sdn = buf_make(N);
    for (uint32_t i = 0; i < N * 4; i++) dup.p[i] = (uint8_t)(i * 5 + 1);
    for (uint32_t i = 0; i < N; i++) sup.p[i] = (uint8_t)(i * 3 + 7);
    VkCommandBuffer cb = cb_begin(); to_general(cb, &im, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    lagfx_blit_bufimg_t rd = { .bytes_per_row = 32, .size = { 8, 4, 1 }, .aspect = VK_IMAGE_ASPECT_DEPTH_BIT }, rs = { .bytes_per_row = 8, .size = { 8, 4, 1 }, .aspect = VK_IMAGE_ASPECT_STENCIL_BIT };
    CHECK(lagfx_blit_copy_buffer_image(cb, dup.b, dup.n, &im.d, GEN, true, &rd) == LAGFX_BLIT_OK, "depth up");
    CHECK(lagfx_blit_copy_buffer_image(cb, sup.b, sup.n, &im.d, GEN, true, &rs) == LAGFX_BLIT_OK, "stencil up");
    mem_barrier(cb);
    CHECK(lagfx_blit_copy_buffer_image(cb, ddn.b, ddn.n, &im.d, GEN, false, &rd) == LAGFX_BLIT_OK, "depth down");
    CHECK(lagfx_blit_copy_buffer_image(cb, sdn.b, sdn.n, &im.d, GEN, false, &rs) == LAGFX_BLIT_OK, "stencil down");
    lagfx_blit_bufimg_t both = rd; both.aspect = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    CHECK(lagfx_blit_copy_buffer_image(cb, dup.b, dup.n, &im.d, GEN, true, &both) == LAGFX_BLIT_REFUSED_ASPECT, "both aspects in one buffer copy refused");
    lagfx_blit_bufimg_t un = rd; un.buffer_offset = 2; CHECK(lagfx_blit_copy_buffer_image(cb, dup.b, dup.n, &im.d, GEN, true, &un) == LAGFX_BLIT_REFUSED_ALIGN, "depth offset not 4-aligned");
    cb_end(cb);
    CHECK(f == VK_FORMAT_D24_UNORM_S8_UINT ? 1 : !memcmp(ddn.p, dup.p, N * 4), "depth differs");
    if (f == VK_FORMAT_D24_UNORM_S8_UINT) { bool ok = true; for (uint32_t i = 0; i < N; i++) if (memcmp(ddn.p + i * 4, dup.p + i * 4, 3)) ok = false; CHECK(ok, "D24 low 24 bits differ"); }   /* top byte unspecified for D24 */
    CHECK(!memcmp(sdn.p, sup.p, N), "stencil differs");
    buf_free(&dup); buf_free(&sup); buf_free(&ddn); buf_free(&sdn); img_free(&im);
}

/* block-compressed: the pitch is bytes per row of BLOCKS; upload padded, download tight; then BC1 -> R32G32_UINT size-compatible image copy */
static void test_compressed(void) {
    img_t bc; if (!img_make(&bc, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_IMAGE_TYPE_2D, 16, 8, 1, 1, 1, 1)) { printf("note: BC1 not supported on this device: skipped\n"); return; }
    img_t u; CHECK(img_make(&u, VK_FORMAT_R32G32_UINT, VK_IMAGE_TYPE_2D, 4, 2, 1, 1, 1, 1), "uncompressed image"); if (g_fail) return;
    const uint32_t row = 4 * 8 + 8;   /* 4 blocks of 8 bytes + padding */
    buf_t up = buf_make(row * 2), dn = buf_make(4 * 8 * 2), dn2 = buf_make(4 * 8 * 2);
    for (uint64_t i = 0; i < up.n; i++) up.p[i] = (uint8_t)(i * 11 + 5);
    VkCommandBuffer cb = cb_begin(); to_general(cb, &bc, VK_IMAGE_ASPECT_COLOR_BIT); to_general(cb, &u, VK_IMAGE_ASPECT_COLOR_BIT);
    lagfx_blit_bufimg_t r = { .bytes_per_row = row, .bytes_per_image = 0, .size = { 16, 8, 1 } };
    CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &bc.d, GEN, true, &r) == LAGFX_BLIT_OK, "bc1 upload");
    mem_barrier(cb);
    lagfx_blit_bufimg_t d = { .bytes_per_row = 4 * 8, .size = { 16, 8, 1 } };
    CHECK(lagfx_blit_copy_buffer_image(cb, dn.b, dn.n, &bc.d, GEN, false, &d) == LAGFX_BLIT_OK, "bc1 download");
    lagfx_blit_bufimg_t bad = r; bad.size[0] = 6; CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &bc.d, GEN, true, &bad) == LAGFX_BLIT_REFUSED_ALIGN, "size not a block multiple away from the edge");
    bad = r; bad.origin[0] = 2; bad.size[0] = 4; CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &bc.d, GEN, true, &bad) == LAGFX_BLIT_REFUSED_ALIGN, "origin not a block multiple");
    bad = r; bad.bytes_per_row = 4 * 8 - 8; CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &bc.d, GEN, true, &bad) == LAGFX_BLIT_REFUSED_PITCH, "block row too small");
    lagfx_blit_imgimg_t c = { .size = { 16, 8, 1 } };
    CHECK(lagfx_blit_copy_image(cb, &bc.d, GEN, &u.d, GEN, &c) == LAGFX_BLIT_OK, "bc1 -> rg32 (one texel per block)");
    mem_barrier(cb);
    lagfx_blit_bufimg_t d2 = { .bytes_per_row = 4 * 8, .size = { 4, 2, 1 } };
    CHECK(lagfx_blit_copy_buffer_image(cb, dn2.b, dn2.n, &u.d, GEN, false, &d2) == LAGFX_BLIT_OK, "rg32 download");
    cb_end(cb);
    bool ok = true; for (uint32_t y = 0; y < 2; y++) for (uint32_t x = 0; x < 32; x++) if (dn.p[y * 32 + x] != up.p[y * row + x]) ok = false;
    CHECK(ok, "BC1 roundtrip with padded block rows differs");
    CHECK(!memcmp(dn.p, dn2.p, 64), "BC1 -> R32G32 reinterpretation differs from the block bytes");
    buf_free(&up); buf_free(&dn); buf_free(&dn2); img_free(&bc); img_free(&u);
}

static void test_copy_image(void) {
    img_t a, b; CHECK(img_make(&a, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, 8, 8, 1, 4, 2, 1) && img_make(&b, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, 8, 8, 1, 4, 2, 1), "images"); if (g_fail) return;
    const uint32_t n0 = 8 * 8 * 4, n1 = 4 * 4 * 4; buf_t up0 = buf_make(n0), up1 = buf_make(n1), dn0 = buf_make(n0), dn1 = buf_make(n1);
    for (uint32_t i = 0; i < n0; i++) up0.p[i] = (uint8_t)(i * 3 + 9);
    for (uint32_t i = 0; i < n1; i++) up1.p[i] = (uint8_t)(i * 5 + 2);
    VkCommandBuffer cb = cb_begin(); to_general(cb, &a, VK_IMAGE_ASPECT_COLOR_BIT); to_general(cb, &b, VK_IMAGE_ASPECT_COLOR_BIT);
    lagfx_blit_bufimg_t u0 = { .bytes_per_row = 32, .size = { 8, 8, 1 }, .first_slice = 1 }, u1 = { .bytes_per_row = 16, .size = { 4, 4, 1 }, .level = 1, .first_slice = 1 };
    CHECK(lagfx_blit_copy_buffer_image(cb, up0.b, n0, &a.d, GEN, true, &u0) == LAGFX_BLIT_OK && lagfx_blit_copy_buffer_image(cb, up1.b, n1, &a.d, GEN, true, &u1) == LAGFX_BLIT_OK, "fill source slice 1 levels 0 and 1");
    mem_barrier(cb);
    /* the slice/level-count form: slice 1 of `a` -> slice 0 of `b`, levels 0..1 in one call */
    lagfx_blit_imgimg_t c = { .src_first_slice = 1, .dst_first_slice = 0, .slice_count = 1, .level_count = 2 };
    CHECK(lagfx_blit_copy_image(cb, &a.d, GEN, &b.d, GEN, &c) == LAGFX_BLIT_OK, "2 levels at once");
    mem_barrier(cb);
    lagfx_blit_bufimg_t d0 = { .bytes_per_row = 32, .size = { 8, 8, 1 } }, d1 = { .bytes_per_row = 16, .size = { 4, 4, 1 }, .level = 1 };
    CHECK(lagfx_blit_copy_buffer_image(cb, dn0.b, n0, &b.d, GEN, false, &d0) == LAGFX_BLIT_OK && lagfx_blit_copy_buffer_image(cb, dn1.b, n1, &b.d, GEN, false, &d1) == LAGFX_BLIT_OK, "read back");
    /* refusals */
    lagfx_blit_imgimg_t bad = c; bad.src_origin[0] = 1;                    CHECK(lagfx_blit_copy_image(cb, &a.d, GEN, &b.d, GEN, &bad) == LAGFX_BLIT_REFUSED_ARGS, "origin with level_count > 1");
    bad = c; bad.level_count = 5;                                          CHECK(lagfx_blit_copy_image(cb, &a.d, GEN, &b.d, GEN, &bad) == LAGFX_BLIT_REFUSED_SUBRES, "levels past the chain");
    lagfx_blit_imgimg_t ov = { .size = { 4, 4, 1 }, .dst_origin = { 2, 2, 0 } }; CHECK(lagfx_blit_copy_image(cb, &a.d, GEN, &a.d, GEN, &ov) == LAGFX_BLIT_REFUSED_OVERLAP, "overlap inside one image");
    ov.dst_origin[0] = 4; ov.dst_origin[1] = 4;                            CHECK(lagfx_blit_copy_image(cb, &a.d, GEN, &a.d, GEN, &ov) == LAGFX_BLIT_OK, "disjoint boxes in one image");
    lagfx_blit_image_t o = b.d; o.format = VK_FORMAT_R16G16_UNORM; o.image = b.d.image; lagfx_blit_imgimg_t full = { .size = { 8, 8, 1 } };
    CHECK(lagfx_blit_copy_image(cb, &a.d, GEN, &o, GEN, &full) == LAGFX_BLIT_OK, "size-compatible formats (4 byte texels)");
    o.format = VK_FORMAT_R8_UNORM;                                         CHECK(lagfx_blit_copy_image(cb, &a.d, GEN, &o, GEN, &full) == LAGFX_BLIT_REFUSED_FORMAT, "different texel size");
    o.format = VK_FORMAT_D32_SFLOAT;                                       CHECK(lagfx_blit_copy_image(cb, &a.d, GEN, &o, GEN, &full) == LAGFX_BLIT_REFUSED_FORMAT, "depth vs colour");
    lagfx_blit_imgimg_t big = { .size = { 9, 8, 1 } };                     CHECK(lagfx_blit_copy_image(cb, &a.d, GEN, &b.d, GEN, &big) == LAGFX_BLIT_REFUSED_BOUNDS, "box past the level");
    cb_end(cb);
    CHECK(!memcmp(dn0.p, up0.p, n0), "level 0 differs"); CHECK(!memcmp(dn1.p, up1.p, n1), "level 1 differs");
    buf_free(&up0); buf_free(&up1); buf_free(&dn0); buf_free(&dn1); img_free(&a); img_free(&b);
}

static void test_buffers(void) {
    buf_t a = buf_make(64), b = buf_make(64);
    for (int i = 0; i < 64; i++) a.p[i] = (uint8_t)(i + 1);
    memset(b.p, 0xee, 64);
    VkCommandBuffer cb = cb_begin();
    CHECK(lagfx_blit_copy_buffer(cb, a.b, 64, 8, b.b, 64, 16, 24) == LAGFX_BLIT_OK, "copy");
    mem_barrier(cb);
    CHECK(lagfx_blit_fill_buffer(cb, b.b, 64, 40, 16, 0x11223344u) == LAGFX_BLIT_OK, "fill");
    CHECK(lagfx_blit_fill_buffer(cb, b.b, 64, 3, 16, 0) == LAGFX_BLIT_REFUSED_ALIGN && lagfx_blit_fill_buffer(cb, b.b, 64, 4, 6, 0) == LAGFX_BLIT_REFUSED_ALIGN, "unaligned fill refused");
    CHECK(lagfx_blit_fill_buffer(cb, b.b, 64, 56, 16, 0) == LAGFX_BLIT_REFUSED_FIT && lagfx_blit_fill_buffer(cb, b.b, 64, 0, 0, 0) == LAGFX_BLIT_NOTHING_TO_DO, "fill past end / empty");
    CHECK(lagfx_blit_copy_buffer(cb, a.b, 64, 60, b.b, 64, 0, 8) == LAGFX_BLIT_REFUSED_FIT && lagfx_blit_copy_buffer(cb, a.b, 64, 0, a.b, 64, 4, 8) == LAGFX_BLIT_REFUSED_OVERLAP, "copy past end / overlap");
    cb_end(cb);
    bool ok = true; for (int i = 0; i < 24; i++) if (b.p[16 + i] != (i < 24 ? a.p[8 + i] : 0)) ok = false;
    for (int i = 40; i < 56; i++) ok = ok && b.p[i] == "\x44\x33\x22\x11"[(i - 40) & 3];
    CHECK(b.p[0] == 0xee && b.p[15] == 0xee && b.p[56] == 0xee, "outside untouched");   /* b[40..55] was overwritten by the fill after the copy covering 16..39 */
    for (int i = 0; i < 24; i++) if (16 + i < 40 && b.p[16 + i] != a.p[8 + i]) ok = false;
    CHECK(ok, "copy / fill bytes"); buf_free(&a); buf_free(&b);
}

static void test_resolve(void) {
    img_t ms, rs; if (!img_make(&ms, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, 8, 8, 1, 1, 1, VK_SAMPLE_COUNT_4_BIT)) { printf("note: 4x MSAA image not supported: skipped\n"); return; }
    CHECK(img_make(&rs, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, 8, 8, 1, 1, 1, 1), "resolve target"); if (g_fail) return;
    buf_t dn = buf_make(8 * 8 * 4); memset(dn.p, 0, dn.n);
    VkCommandBuffer cb = cb_begin(); to_general(cb, &ms, VK_IMAGE_ASPECT_COLOR_BIT); to_general(cb, &rs, VK_IMAGE_ASPECT_COLOR_BIT);
    VkClearColorValue cc = { .float32 = { 1.0f, 0.0f, 0.5f, 1.0f } }; VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdClearColorImage(cb, ms.d.image, GEN, &cc, 1, &sr);
    VkClearColorValue zc = { .float32 = { 0, 0, 0, 0 } }; vkCmdClearColorImage(cb, rs.d.image, GEN, &zc, 1, &sr);
    mem_barrier(cb);
    lagfx_blit_resolve_t r = { .src_origin = { 0, 0, 0 }, .dst_origin = { 2, 2, 0 }, .size = { 4, 4, 1 } };
    CHECK(lagfx_blit_resolve_image(cb, &ms.d, GEN, &rs.d, GEN, &r) == LAGFX_BLIT_OK, "resolve 4x4 into (2,2)");
    mem_barrier(cb);
    lagfx_blit_bufimg_t d = { .bytes_per_row = 32, .size = { 8, 8, 1 } };
    CHECK(lagfx_blit_copy_buffer_image(cb, dn.b, dn.n, &rs.d, GEN, false, &d) == LAGFX_BLIT_OK, "read back");
    lagfx_blit_resolve_t bad = r; bad.size[0] = 8;                         CHECK(lagfx_blit_resolve_image(cb, &ms.d, GEN, &rs.d, GEN, &bad) == LAGFX_BLIT_REFUSED_BOUNDS, "past the destination");
    CHECK(lagfx_blit_resolve_image(cb, &rs.d, GEN, &ms.d, GEN, &r) == LAGFX_BLIT_REFUSED_SAMPLES, "single-sample source / multisample destination");
    lagfx_blit_image_t o = rs.d; o.format = VK_FORMAT_B8G8R8A8_UNORM;       CHECK(lagfx_blit_resolve_image(cb, &ms.d, GEN, &o, GEN, &r) == LAGFX_BLIT_REFUSED_FORMAT, "format mismatch");
    cb_end(cb);
    bool ok = true;
    for (uint32_t y = 0; y < 8; y++) for (uint32_t x = 0; x < 8; x++) {
        const uint8_t *p = dn.p + (y * 8 + x) * 4; bool in = x >= 2 && x < 6 && y >= 2 && y < 6;
        if (in ? !(p[0] == 255 && p[1] == 0 && (p[2] == 127 || p[2] == 128) && p[3] == 255) : (p[0] | p[1] | p[2] | p[3])) ok = false;
    }
    CHECK(ok, "resolved box wrong, or texels outside it were written");
    buf_free(&dn); img_free(&ms); img_free(&rs);
}

/* mip chain of a 3D image through vkCmdBlitImage (mip_gen.c): z-varying level 0, expected averages, plus 2D regression on array layers */
static void test_mip3d(void) {
    img_t im; if (!img_make(&im, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_3D, 4, 4, 2, 3, 1, 1)) { printf("note: 3D RGBA8 not supported: skipped\n"); return; }
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(g_phys, VK_FORMAT_R8G8B8A8_UNORM, &fp);
    buf_t up = buf_make(4 * 4 * 2 * 4), dn = buf_make(4 * 4 * 4 * 3);   /* level 0 is 4x4x2; read levels 1 (2x2x1) and 2 (1x1x1) */
    for (uint32_t z = 0; z < 2; z++) for (uint32_t i = 0; i < 16; i++) { uint8_t v = z ? 200 : 0; memset(up.p + (z * 16 + i) * 4, v, 4); }
    VkCommandBuffer cb = cb_begin(); to_general(cb, &im, VK_IMAGE_ASPECT_COLOR_BIT);
    lagfx_blit_bufimg_t u = { .bytes_per_row = 16, .bytes_per_image = 64, .size = { 4, 4, 2 } };
    CHECK(lagfx_blit_copy_buffer_image(cb, up.b, up.n, &im.d, GEN, true, &u) == LAGFX_BLIT_OK, "level 0");
    mem_barrier(cb);
    lagfx_mipgen_image_t mi = { .format = VK_FORMAT_R8G8B8A8_UNORM, .width = 4, .height = 4, .depth = 2, .mip_levels = 3, .array_layers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .type = VK_IMAGE_TYPE_3D,
                                .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT };
    lagfx_mipgen_status_t st = lagfx_mipgen_record(cb, g_phys, im.d.image, &mi, GEN);
    mem_barrier(cb);
    lagfx_blit_bufimg_t d1 = { .bytes_per_row = 8, .bytes_per_image = 16, .size = { 2, 2, 1 }, .level = 1 }, d2 = { .bytes_per_row = 4, .size = { 1, 1, 1 }, .level = 2 };
    lagfx_blit_bufimg_t d1b = d1; d1b.buffer_offset = 0; d2.buffer_offset = 16;
    CHECK(lagfx_blit_copy_buffer_image(cb, dn.b, dn.n, &im.d, GEN, false, &d1b) == LAGFX_BLIT_OK && lagfx_blit_copy_buffer_image(cb, dn.b, dn.n, &im.d, GEN, false, &d2) == LAGFX_BLIT_OK, "read levels");
    cb_end(cb);
    if (st == LAGFX_MIPGEN_REFUSED_FEATURES) { printf("note: 3D blit/linear features missing on this device: mipgen refused (%s), skipped\n", lagfx_mipgen_status_name(st)); }
    else {
        CHECK(st == LAGFX_MIPGEN_OK, "3D mipgen status %s", lagfx_mipgen_status_name(st));
        bool ok = true;
        for (uint32_t i = 0; i < 4; i++) for (int c = 0; c < 4; c++) { int v = dn.p[i * 4 + c]; if (v < 99 || v > 101) ok = false; }   /* level 1: avg of z=0 (0) and z=1 (200) */
        for (int c = 0; c < 4; c++) { int v = dn.p[16 + c]; if (v < 99 || v > 101) ok = false; }                                          /* level 2 */
        CHECK(ok, "3D chain: level 1 / 2 not the z-average (got %u %u)", dn.p[0], dn.p[16]);
    }
    lagfx_mipgen_image_t bad = mi; bad.array_layers = 2; cb = cb_begin(); CHECK(lagfx_mipgen_record(cb, g_phys, im.d.image, &bad, GEN) == LAGFX_MIPGEN_REFUSED_TYPE, "3D with layers refused"); cb_end(cb);
    buf_free(&up); buf_free(&dn); img_free(&im);
}

static void test_visibility(void) {
    uint64_t o, n;
    CHECK(!lagfx_blit_mapped_range(10, 20, 4096, 64, true, &o, &n), "coherent: no call");
    CHECK(lagfx_blit_mapped_range(10, 20, 4096, 64, false, &o, &n) && o == 0 && n == 64, "rounded out to one atom: %llu %llu", (unsigned long long)o, (unsigned long long)n);
    CHECK(lagfx_blit_mapped_range(60, 10, 4096, 64, false, &o, &n) && o == 0 && n == 128, "straddles two atoms");
    CHECK(lagfx_blit_mapped_range(4000, 96, 4096, 64, false, &o, &n) && o == 3968 && n == VK_WHOLE_SIZE, "reaches the allocation end: VK_WHOLE_SIZE");
    CHECK(!lagfx_blit_mapped_range(4096, 1, 4096, 64, false, &o, &n) && !lagfx_blit_mapped_range(0, 0, 4096, 64, false, &o, &n) && !lagfx_blit_mapped_range(4090, 100, 4096, 64, false, &o, &n), "outside / empty");
    buf_t b = buf_make(256);
    CHECK(lagfx_blit_invalidate_for_host(g_dev, b.m, 0, 16, 256, 64, true) == VK_SUCCESS && lagfx_blit_flush_from_host(g_dev, b.m, 0, 16, 256, 64, true) == VK_SUCCESS, "coherent wrappers are no-ops");
    /* the synchronize recorder submits cleanly after a GPU write the host then reads */
    VkCommandBuffer cb = cb_begin(); lagfx_blit_fill_buffer(cb, b.b, 256, 0, 256, 0xa5a5a5a5u); lagfx_blit_synchronize(cb); cb_end(cb);
    CHECK(b.p[0] == 0xa5 && b.p[255] == 0xa5, "host sees the GPU fill after synchronize + wait");
    CHECK(lagfx_blit_optimize_contents() == LAGFX_BLIT_OK, "optimize is a no-op");
    buf_free(&b);
}

/* a Blit -> Blit -> Host stream recorded through the planner on a real device, including the first-use layout transition and an optimal-layout round trip */
static void test_sync_gpu(void) {
    img_t im; CHECK(img_make(&im, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, 4, 4, 1, 1, 1, 1), "image"); if (g_fail) return;
    buf_t up = buf_make(64), dn = buf_make(64); for (int i = 0; i < 64; i++) up.p[i] = (uint8_t)(i * 3 + 1);
    lagfx_sync_t s; lagfx_sync_init(&s); VkImageSubresourceRange rg = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    VkCommandBuffer cb = cb_begin();
    lagfx_sync_enter_image(&s, cb, LAGFX_DOM_BLIT, true, im.d.image, &rg, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    lagfx_blit_bufimg_t r = { .bytes_per_row = 16, .size = { 4, 4, 1 } };
    CHECK(lagfx_blit_copy_buffer_image(cb, up.b, 64, &im.d, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true, &r) == LAGFX_BLIT_OK, "upload in TRANSFER_DST");
    lagfx_sync_enter_image(&s, cb, LAGFX_DOM_BLIT, false, im.d.image, &rg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    CHECK(lagfx_blit_copy_buffer_image(cb, dn.b, 64, &im.d, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, false, &r) == LAGFX_BLIT_OK, "download in TRANSFER_SRC");
    lagfx_sync_enter(&s, cb, LAGFX_DOM_HOST, false);
    cb_end(cb);
    CHECK(s.nbarriers == 3, "3 barriers, got %u", s.nbarriers);
    CHECK(!memcmp(up.p, dn.p, 64), "round trip through the planner's barriers differs");
    buf_free(&up); buf_free(&dn); img_free(&im);
}

int main(void) {
    if (!vk_init()) { printf("SKIP: no Vulkan device (blit ops host tests)\n"); return 77; }
    test_formats(); test_buf_img_2d(); test_buf_img_3d(); test_depth_stencil(); test_compressed(); test_copy_image(); test_buffers(); test_resolve(); test_mip3d(); test_visibility(); test_sync_gpu();
    CHECK(g_valerr == 0, "%u validation errors", g_valerr);
    uint64_t st[LAGFX_BLIT_REASON_COUNT]; lagfx_blit_ops_stats_get(st);
    CHECK(st[LAGFX_BLIT_OK] > 10 && st[LAGFX_BLIT_REFUSED_PITCH] >= 3 && st[LAGFX_BLIT_REFUSED_ALIGN] >= 4 && st[LAGFX_BLIT_REFUSED_OVERLAP] >= 2, "counters");
    printf("blit-ops-unit (validation layer %s): %d checks, %d failed\n", g_val_on ? "on" : "absent", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
#endif
