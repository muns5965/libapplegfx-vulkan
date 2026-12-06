/* Tiny standalone Vulkan harness for the blit glue tests (own instance / device, lavapipe preferred, Khronos validation layer when installed). SPDX-License-Identifier: MIT */
#ifndef LAGFX_TESTS_BLIT_VK_HARNESS_H
#define LAGFX_TESTS_BLIT_VK_HARNESS_H
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static VkInstance g_inst; static VkPhysicalDevice g_phys; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf; static VkCommandPool g_pool;
static unsigned g_valerr; static bool g_val_on, g_syncval_on, g_quiet;
static VKAPI_ATTR VkBool32 VKAPI_CALL h_dbg(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT t, const VkDebugUtilsMessengerCallbackDataEXT *d, void *u) {
    (void)t; (void)u;
    if (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) { g_valerr++; if (!g_quiet && (getenv("BLIT_TEST_VERBOSE") || g_valerr <= 3)) fprintf(stderr, "VALIDATION: %.600s\n", d->pMessage); }
    return VK_FALSE;
}
static bool h_vk_init(bool want_sync_validation) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    uint32_t nl = 0; vkEnumerateInstanceLayerProperties(&nl, NULL);
    VkLayerProperties *lp = calloc(nl ? nl : 1, sizeof *lp); vkEnumerateInstanceLayerProperties(&nl, lp);
    const char *layer = "VK_LAYER_KHRONOS_validation"; bool have = false;
    for (uint32_t i = 0; i < nl; i++) if (!strcmp(lp[i].layerName, layer)) have = true;
    free(lp);
    const char *ext[2] = { VK_EXT_DEBUG_UTILS_EXTENSION_NAME, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME };
    uint32_t next = 1;
    if (have && want_sync_validation) {   /* the validation-features extension ships with the layer: check it is there before asking for it */
        uint32_t ne = 0; vkEnumerateInstanceExtensionProperties(layer, &ne, NULL);
        VkExtensionProperties *ep = calloc(ne ? ne : 1, sizeof *ep); vkEnumerateInstanceExtensionProperties(layer, &ne, ep);
        for (uint32_t i = 0; i < ne; i++) if (!strcmp(ep[i].extensionName, ext[1])) next = 2;
        free(ep);
    }
    VkValidationFeatureEnableEXT en[] = { VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT };
    VkValidationFeaturesEXT vf = { .sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT, .enabledValidationFeatureCount = 1, .pEnabledValidationFeatures = en };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai, .enabledLayerCount = have, .ppEnabledLayerNames = &layer,
                                 .enabledExtensionCount = have ? next : 0, .ppEnabledExtensionNames = ext, .pNext = (have && next == 2) ? &vf : NULL };
    if (vkCreateInstance(&ici, NULL, &g_inst) != VK_SUCCESS) return false;
    g_val_on = have; g_syncval_on = have && next == 2;
    if (have) {
        PFN_vkCreateDebugUtilsMessengerEXT cm = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(g_inst, "vkCreateDebugUtilsMessengerEXT");
        VkDebugUtilsMessengerCreateInfoEXT mi = { .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
            .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT, .pfnUserCallback = h_dbg };
        VkDebugUtilsMessengerEXT m; if (cm) cm(g_inst, &mi, NULL, &m);
    }
    uint32_t np = 0; vkEnumeratePhysicalDevices(g_inst, &np, NULL);
    if (!np) return false;
    VkPhysicalDevice pd[8]; if (np > 8) np = 8; vkEnumeratePhysicalDevices(g_inst, &np, pd);
    g_phys = pd[0];
    for (uint32_t i = 0; i < np; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pd[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) g_phys = pd[i]; }
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nq, NULL);
    VkQueueFamilyProperties qp[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nq, qp);
    for (g_qf = 0; g_qf < nq; g_qf++) if ((qp[g_qf].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qp[g_qf].queueFlags & VK_QUEUE_COMPUTE_BIT)) break;
    if (g_qf == nq) return false;
    float pr = 1; VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qf, .queueCount = 1, .pQueuePriorities = &pr };
    VkPhysicalDeviceFeatures feat; vkGetPhysicalDeviceFeatures(g_phys, &feat);
    VkPhysicalDeviceFeatures en2 = { .textureCompressionBC = feat.textureCompressionBC };
    VkDeviceCreateInfo di = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .pEnabledFeatures = &en2 };
    if (vkCreateDevice(g_phys, &di, NULL, &g_dev) != VK_SUCCESS) return false;
    vkGetDeviceQueue(g_dev, g_qf, 0, &g_q);
    VkCommandPoolCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = g_qf, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
    return vkCreateCommandPool(g_dev, &ci, NULL, &g_pool) == VK_SUCCESS;
}
static VkCommandBuffer h_cb_begin(void) {
    VkCommandBufferAllocateInfo a = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; assert(vkAllocateCommandBuffers(g_dev, &a, &cb) == VK_SUCCESS);
    VkCommandBufferBeginInfo b = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; assert(vkBeginCommandBuffer(cb, &b) == VK_SUCCESS);
    return cb;
}
static void h_cb_end(VkCommandBuffer cb) {
    assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    assert(vkQueueSubmit(g_q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS); vkQueueWaitIdle(g_q); vkFreeCommandBuffers(g_dev, g_pool, 1, &cb);
}
static uint32_t h_memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}
typedef struct { VkBuffer b; VkDeviceMemory m; uint8_t *p; uint64_t n; } h_buf_t;
static h_buf_t h_buf_make(uint64_t n, VkBufferUsageFlags extra) {
    h_buf_t r = { .n = n };
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | extra };
    assert(vkCreateBuffer(g_dev, &bi, NULL, &r.b) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, r.b, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = h_memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    assert(vkAllocateMemory(g_dev, &mai, NULL, &r.m) == VK_SUCCESS); assert(vkBindBufferMemory(g_dev, r.b, r.m, 0) == VK_SUCCESS);
    assert(vkMapMemory(g_dev, r.m, 0, VK_WHOLE_SIZE, 0, (void **)&r.p) == VK_SUCCESS); memset(r.p, 0, n);
    return r;
}
static void h_buf_free(h_buf_t *b) { vkUnmapMemory(g_dev, b->m); vkDestroyBuffer(g_dev, b->b, NULL); vkFreeMemory(g_dev, b->m, NULL); }
__attribute__((unused)) static void h_to_general(VkCommandBuffer cb, VkImage im, VkImageAspectFlags asp) {
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = im, .subresourceRange = { asp, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static void h_all_barrier(VkCommandBuffer cb) {
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}
#endif
