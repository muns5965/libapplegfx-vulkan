/* Real Vulkan render-target readback at large sizes (lavapipe): lagfx_vk_render_target_readback of 3840x2160 BGRA8 / RGBA16F / R8 / RG8 and an odd 4097x19 extent, compared byte
 * for byte against a CPU reference pattern uploaded with vkCmdCopyBufferToImage. Checks: exact content (no row shift / swizzle / stride error), reported stride, destination canary
 * after `need` bytes untouched (no overflow), a too-small destination refused, then the CPU conversion of the read-back RGBA16F image against the pattern's reference BGRA8.
 * Exit 77 without a Vulkan device. NOT verified on a hardware GPU. SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"
#include "vulkan/render_target.h"
#include "vulkan/pixel_convert.h"
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t ref_byte(uint64_t i) { uint64_t z = i * 0x9E3779B97F4A7C15ull; z ^= z >> 29; z *= 0xBF58476D1CE4E5B9ull; return (uint8_t)(z >> 32); }

static void fill_pattern(uint8_t *p, uint32_t w, uint32_t h, uint32_t bpp, VkFormat f) {
    for (uint64_t i = 0; i < (uint64_t)w * h; i++) {
        uint8_t *px = p + i * bpp;
        if (f == VK_FORMAT_R16G16B16A16_SFLOAT) for (int c = 0; c < 4; c++) { uint16_t hv = lagfx_unorm8_to_half(ref_byte(i * 4 + (uint64_t)c)); px[2*c] = (uint8_t)hv; px[2*c+1] = (uint8_t)(hv >> 8); }
        else for (uint32_t k = 0; k < bpp; k++) px[k] = ref_byte(i * bpp + k);
    }
}

static int run(struct lagfx_vk_state *vk, VkFormat f, uint32_t w, uint32_t h) {
    uint32_t bpp = lagfx_texel_bytes((uint32_t)f);
    size_t need = (size_t)w * h * bpp;
    lagfx_vk_render_target_t rt; memset(&rt, 0, sizeof rt);
    lagfx_status_t st = lagfx_vk_render_target_create(vk, w, h, f, &rt);
    if (st != LAGFX_OK) { printf("SKIP-format %u: render target create failed\n", (unsigned)f); return 77; }
    uint8_t *pat = malloc(need); assert(pat); fill_pattern(pat, w, h, bpp, f);

    /* upload through a host-visible staging buffer */
    VkBuffer sb; VkDeviceMemory sm;
    VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = need, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    assert(vkCreateBuffer(vk->device, &bci, NULL, &sb) == VK_SUCCESS);
    VkMemoryRequirements rq; vkGetBufferMemoryRequirements(vk->device, sb, &rq);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(vk->phys_device, &mp);
    uint32_t mt = UINT32_MAX;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((rq.memoryTypeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) { mt = i; break; }
    assert(mt != UINT32_MAX);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = rq.size, .memoryTypeIndex = mt };
    assert(vkAllocateMemory(vk->device, &mai, NULL, &sm) == VK_SUCCESS && vkBindBufferMemory(vk->device, sb, sm, 0) == VK_SUCCESS);
    void *m; assert(vkMapMemory(vk->device, sm, 0, need, 0, &m) == VK_SUCCESS); memcpy(m, pat, need); vkUnmapMemory(vk->device, sm);

    VkCommandBuffer cb; assert(lagfx_vk_cmdbuf_alloc(vk, &cb) == LAGFX_OK);
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    assert(vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS);
    VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    VkImageMemoryBarrier b1 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = rt.image, .subresourceRange = sr };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
    VkBufferImageCopy rg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { w, h, 1 } };
    vkCmdCopyBufferToImage(cb, sb, rt.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
    VkImageMemoryBarrier b2 = b1; b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b2.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT; b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b2.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &b2);
    assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
    VkFence fe; VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; assert(vkCreateFence(vk->device, &fci, NULL, &fe) == VK_SUCCESS);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    assert(lagfx_vk_queue_submit(vk, &si, fe) == VK_SUCCESS && lagfx_vk_wait_fences(vk, 1, &fe, VK_TRUE, 30ull * 1000000000ull) == VK_SUCCESS);
    vkDestroyFence(vk->device, fe, NULL); lagfx_vk_cmdbuf_free(vk, cb); vkFreeMemory(vk->device, sm, NULL); vkDestroyBuffer(vk->device, sb, NULL);
    rt.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    /* readback into a buffer with a canary behind `need` bytes */
    const size_t canary = 4096;
    uint8_t *dst = malloc(need + canary); assert(dst); memset(dst, 0x5A, need + canary);
    size_t stride = 0;
    assert(lagfx_vk_render_target_readback(vk, &rt, dst, need - 1, &stride) == LAGFX_ERR_INVALID_ARG);   /* too small: refused, nothing written */
    for (size_t i = 0; i < need + canary; i += 4093) assert(dst[i] == 0x5A);
    st = lagfx_vk_render_target_readback(vk, &rt, dst, need, &stride);
    assert(st == LAGFX_OK && stride == (size_t)w * bpp);
    size_t bad = 0, first = 0; for (size_t i = 0; i < need; i++) if (dst[i] != pat[i]) { if (!bad++) first = i; }
    if (bad) printf("FAIL %ux%u fmt %u: %zu bytes differ, first at %zu\n", w, h, (unsigned)f, bad, first);
    assert(!bad);
    for (size_t i = need; i < need + canary; i++) assert(dst[i] == 0x5A);   /* no overflow */

    if (f == VK_FORMAT_R16G16B16A16_SFLOAT) {   /* the conversion of the read-back image equals the reference BGRA8 of the pattern bytes */
        uint8_t *bg = malloc((size_t)w * h * 4); assert(bg);
        assert(lagfx_rgha_to_bgra8(dst, stride, bg, (size_t)w * 4, w, h));
        for (uint64_t i = 0; i < (uint64_t)w * h; i++) assert(bg[4*i] == ref_byte(i*4+2) && bg[4*i+1] == ref_byte(i*4+1) && bg[4*i+2] == ref_byte(i*4) && bg[4*i+3] == ref_byte(i*4+3));
        free(bg);
    }
    printf("ok: readback %ux%u fmt %u (%zu bytes, stride %zu)\n", w, h, (unsigned)f, need, stride);
    lagfx_vk_render_target_destroy(vk, &rt);
    free(pat); free(dst);
    return 0;
}

int main(void) {
    struct lagfx_vk_state *vk = NULL; lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    static const struct { VkFormat f; uint32_t w, h; } cases[] = {
        { VK_FORMAT_B8G8R8A8_UNORM, 3840, 2160 }, { VK_FORMAT_R16G16B16A16_SFLOAT, 3840, 2160 }, { VK_FORMAT_R8_UNORM, 3840, 2160 }, { VK_FORMAT_R8G8_UNORM, 3840, 2160 },
        { VK_FORMAT_B8G8R8A8_UNORM, 4097, 19 }, { VK_FORMAT_R16G16B16A16_SFLOAT, 4097, 19 }, { VK_FORMAT_R8_UNORM, 4097, 19 }, { VK_FORMAT_R8G8_UNORM, 4097, 19 }, { VK_FORMAT_R8G8_UNORM, 1, 1 },
    };
    int ran = 0;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) { int r = run(vk, cases[i].f, cases[i].w, cases[i].h); if (r == 0) ran++; }
    lagfx_vk_shutdown(vk);
    if (!ran) return 77;
    printf("PASS: readback-4k (%d cases)\n", ran);
    return 0;
}
