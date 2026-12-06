/*
 * libapplegfx-vulkan — Vulkan-backed IOSurface create/destroy (Phase 4)
 * src/vulkan/iosurface.c
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 */

#include "iosurface.h"
#include "instance.h"
#include "command.h"
#include "pixfmt.h"
#include "common/log.h"

#include <stdlib.h>
#include <string.h>

#ifdef LAGFX_HAVE_VULKAN

static uint32_t find_memory_type(VkPhysicalDevice phys,
                                  uint32_t typeBits,
                                  VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) == 0) continue;
        if ((mp.memoryTypes[i].propertyFlags & want) == want) return i;
    }
    return UINT32_MAX;
}

/* MTLPixelFormat -> VkFormat: the full table lives in pixfmt.c (every public MTLPixelFormat, per-device probe, aspect / block helpers). This keeps the historical entry point and
 * its device-independent NATIVE mapping; a value that has no Vulkan equivalent (unknown, PVRTC / XR) now returns VK_FORMAT_UNDEFINED and is reported, instead of being silently
 * substituted by BGRA8. The two silent-fallback assertions of tests/metal-format-map-unit.c were the bug and are updated. Formats on the device dumps (runs 231501 / 230109): 1, 30, 70, 80, 115. */
VkFormat lagfx_metal_pixel_format_to_vk(uint32_t pixel_format) { return lagfx_pixfmt_native_vk(pixel_format); }

/* The pixel_format of the IOSurface wire (CmdCreateIOSurfaceBacking2) and of the compositor's own render targets: a MTLPixelFormat number, or an IOSurface FourCC of the common
 * 32-/64-bit / 8-bit colour surfaces ('BGRA', 'RGBA', 'RGhA' = RGBA16F, 'L008'). VK_FORMAT_UNDEFINED = neither. */
VkFormat lagfx_iosurface_wire_format_to_vk(uint32_t f) {
    switch (f) {
    case 0x42475241u: return VK_FORMAT_B8G8R8A8_UNORM;        /* 'BGRA' */
    case 0x52474241u: return VK_FORMAT_R8G8B8A8_UNORM;        /* 'RGBA' */
    case 0x52476841u: return VK_FORMAT_R16G16B16A16_SFLOAT;   /* 'RGhA' */
    case 0x4c303038u: return VK_FORMAT_R8_UNORM;              /* 'L008' */
    default: return lagfx_pixfmt_native_vk(f);
    }
}

lagfx_status_t lagfx_vk_iosurface_create(struct lagfx_vk_state *vk,
                                          uint32_t width, uint32_t height,
                                          uint32_t pixel_format,
                                          lagfx_vk_iosurface_t **out) {
    if (!vk || !out || width == 0u || height == 0u) {
        return LAGFX_ERR_INVALID_ARG;
    }
    if (!vk->initialized || vk->device == VK_NULL_HANDLE) {
        LAGFX_ERR("iosurface_create: vk state not initialized");
        return LAGFX_ERR_BACKEND;
    }

    lagfx_vk_iosurface_t *ios = calloc(1, sizeof(*ios));
    if (!ios) return LAGFX_ERR_OUT_OF_MEMORY;

    /* a colour image: sampled + colour attachment + transfers; a format that is depth / stencil / block-compressed / unsupported / missing on this device is refused (reported),
     * never replaced by BGRA8 */
    VkFormat fmt = lagfx_iosurface_wire_format_to_vk(pixel_format);
    if (fmt != VK_FORMAT_UNDEFINED) {
        const lagfx_pixfmt_info_t *pi = lagfx_pixfmt_find(pixel_format);
        lagfx_pixfmt_res_t pr;
        if (pi && !lagfx_pixfmt_resolve(vk ? &vk->pixcap : NULL, pixel_format,
              VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT, &pr)) {
            LAGFX_WARN("iosurface_create: Metal pixel format %u (%s) is not usable as a colour surface here (%s)", (unsigned)pixel_format, pi->name, lagfx_pixres_name(pr.status));
            fmt = VK_FORMAT_UNDEFINED;
        } else if (pi && pi->aspect != VK_IMAGE_ASPECT_COLOR_BIT) {
            LAGFX_WARN("iosurface_create: Metal pixel format %u (%s) is depth / stencil, not a colour surface", (unsigned)pixel_format, pi->name);
            fmt = VK_FORMAT_UNDEFINED;
        } else if (pi && pi->block_w * pi->block_h > 1u) {
            LAGFX_WARN("iosurface_create: Metal pixel format %u (%s) is block-compressed / packed 4:2:2, not a render-target surface", (unsigned)pixel_format, pi->name);
            fmt = VK_FORMAT_UNDEFINED;
        }
    }
    if (fmt == VK_FORMAT_UNDEFINED) {
        LAGFX_ERR("iosurface_create: pixel format %u (0x%x) unsupported: no surface created", (unsigned)pixel_format, (unsigned)pixel_format);
        free(ios);
        return LAGFX_ERR_INVALID_ARG;
    }

    VkImageCreateInfo ici = {
        .sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType     = VK_IMAGE_TYPE_2D,
        .format        = fmt,
        .extent        = { width, height, 1u },
        .mipLevels     = 1u,
        .arrayLayers   = 1u,
        .samples       = VK_SAMPLE_COUNT_1_BIT,
        .tiling        = VK_IMAGE_TILING_OPTIMAL,
        .usage         = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                       | VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                       | VK_IMAGE_USAGE_TRANSFER_DST_BIT
                       | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode   = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkResult vr = vkCreateImage(vk->device, &ici, NULL, &ios->image);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("iosurface_create: vkCreateImage failed (VkResult=%d)", (int)vr);
        free(ios);
        return LAGFX_ERR_BACKEND;
    }

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(vk->device, ios->image, &req);

    uint32_t mtype = find_memory_type(vk->phys_device, req.memoryTypeBits,
                                      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mtype == UINT32_MAX) {
        mtype = find_memory_type(vk->phys_device, req.memoryTypeBits, 0u);
    }
    if (mtype == UINT32_MAX) {
        LAGFX_ERR("iosurface_create: no matching memory type (typeBits=0x%x)",
                   req.memoryTypeBits);
        vkDestroyImage(vk->device, ios->image, NULL);
        free(ios);
        return LAGFX_ERR_BACKEND;
    }
    VkMemoryAllocateInfo mai = {
        .sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize  = req.size,
        .memoryTypeIndex = mtype,
    };
    vr = vkAllocateMemory(vk->device, &mai, NULL, &ios->memory);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("iosurface_create: vkAllocateMemory failed (VkResult=%d)", (int)vr);
        vkDestroyImage(vk->device, ios->image, NULL);
        free(ios);
        return LAGFX_ERR_BACKEND;
    }
    vr = vkBindImageMemory(vk->device, ios->image, ios->memory, 0);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("iosurface_create: vkBindImageMemory failed (VkResult=%d)", (int)vr);
        vkFreeMemory(vk->device, ios->memory, NULL);
        vkDestroyImage(vk->device, ios->image, NULL);
        free(ios);
        return LAGFX_ERR_BACKEND;
    }

    VkImageViewCreateInfo vci = {
        .sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image    = ios->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format   = fmt,
        /* A8/R8 glyph atlases carry COVERAGE in the single channel; the panel
         * shaders sample .a (and some .r). Broadcast r → (r,r,r,r) so both
         * conventions see the coverage byte instead of alpha=1/rgb=0. */
        .components = (fmt == VK_FORMAT_R8_UNORM)
            ? (VkComponentMapping){ VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R,
                                    VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R }
            : (VkComponentMapping){ 0 },
        .subresourceRange = {
            .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = 1,
        },
    };
    vr = vkCreateImageView(vk->device, &vci, NULL, &ios->view);
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("iosurface_create: vkCreateImageView failed (VkResult=%d)", (int)vr);
        vkFreeMemory(vk->device, ios->memory, NULL);
        vkDestroyImage(vk->device, ios->image, NULL);
        free(ios);
        return LAGFX_ERR_BACKEND;
    }

    ios->width  = width;
    ios->height = height;
    ios->format = fmt;
    ios->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    ios->refcount = 1u;

    /* M2: clear the new IOSurface to a color + transition to SHADER_READ_ONLY
     * so it is immediately SAMPLEABLE. Without this every IOSurface stays
     * UNDEFINED, the texture-bind path treats it as unbacked, and every
     * texture-sampling compositor pipeline is skipped → black. A cleared,
     * sampleable surface lets the composite chain DRAW (sampling real content)
     * — non-black pixels from the real translated shaders. The cleared colour
     * is the placeholder until per-pipeline RT compositing fills surfaces with
     * actual rendered layers. Gated by LAGFX_CLEAR_IOSURF (off → no behaviour
     * change). Best-effort: on any Vulkan failure, leave layout UNDEFINED. */
    if (getenv("LAGFX_CLEAR_IOSURF") && vk->graphics_queue != VK_NULL_HANDLE) {
        VkCommandBuffer cb = VK_NULL_HANDLE;
        if (lagfx_vk_cmdbuf_alloc(vk, &cb) == LAGFX_OK) {
            VkCommandBufferBeginInfo bi = {
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
            };
            VkImageSubresourceRange range = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1u, .layerCount = 1u,
            };
            if (vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS) {
                VkImageMemoryBarrier to_dst = {
                    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                    .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                    .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = ios->image, .subresourceRange = range,
                    .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                };
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                     0, NULL, 0, NULL, 1, &to_dst);
                VkClearColorValue cc = { .float32 = { 0.20f, 0.22f, 0.28f, 1.0f } };
                vkCmdClearColorImage(cb, ios->image,
                                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     &cc, 1, &range);
                VkImageMemoryBarrier to_ro = {
                    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                    .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = ios->image, .subresourceRange = range,
                    .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                    .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
                };
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                                     0, NULL, 0, NULL, 1, &to_ro);
                if (vkEndCommandBuffer(cb) == VK_SUCCESS) {
                    VkFence fence = VK_NULL_HANDLE;
                    VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
                    vkCreateFence(vk->device, &fci, NULL, &fence);
                    VkSubmitInfo si = {
                        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                        .commandBufferCount = 1, .pCommandBuffers = &cb,
                    };
                    if (lagfx_vk_queue_submit(vk, &si, fence) == VK_SUCCESS) {
                        lagfx_vk_wait_fences(vk, 1, &fence, VK_TRUE,
                                        1000ull * 1000ull * 1000ull);
                        ios->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                        LAGFX_LOG("iosurface_create: %ux%u cleared + SHADER_READ_ONLY (sampleable)",
                                  width, height);
                    }
                    if (fence != VK_NULL_HANDLE) vkDestroyFence(vk->device, fence, NULL);
                }
            }
            lagfx_vk_cmdbuf_free(vk, cb);
        }
    }

    LAGFX_LOG("iosurface_create: %ux%u fmt=%d image=%p view=%p mem=%p refcount=1",
              width, height, (int)fmt,
              (void *)ios->image, (void *)ios->view, (void *)ios->memory);

    *out = ios;
    return LAGFX_OK;
}

lagfx_status_t lagfx_vk_iosurface_upload_pixels(struct lagfx_vk_state *vk,
                                                lagfx_vk_iosurface_t *ios,
                                                const uint8_t *data,
                                                size_t data_len) {
    if (!vk || !ios || !data || data_len == 0u) return LAGFX_ERR_INVALID_ARG;
    if (vk->graphics_queue == VK_NULL_HANDLE || ios->image == VK_NULL_HANDLE)
        return LAGFX_ERR_BACKEND;

    uint32_t texel_bytes = 4u;
    switch (ios->format) {
    case VK_FORMAT_R16G16B16A16_SFLOAT: texel_bytes = 8u; break;
    case VK_FORMAT_D16_UNORM:           texel_bytes = 2u; break;
    case VK_FORMAT_R8_UNORM:            texel_bytes = 1u; break;
    default:                            texel_bytes = 4u; break;
    }
    const VkDeviceSize img_bytes = (VkDeviceSize)ios->width * ios->height * texel_bytes;
    VkDeviceSize copy_bytes = data_len < img_bytes ? (VkDeviceSize)data_len : img_bytes;

    /* Host-visible staging buffer sized to the whole image (zero-padded). */
    VkBuffer       sb = VK_NULL_HANDLE;
    VkDeviceMemory sm = VK_NULL_HANDLE;
    VkBufferCreateInfo bci = {
        .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size        = img_bytes,
        .usage       = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vkCreateBuffer(vk->device, &bci, NULL, &sb) != VK_SUCCESS)
        return LAGFX_ERR_BACKEND;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(vk->device, sb, &req);
    uint32_t mt = find_memory_type(vk->phys_device, req.memoryTypeBits,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
                                   | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mt == UINT32_MAX) { vkDestroyBuffer(vk->device, sb, NULL); return LAGFX_ERR_BACKEND; }
    VkMemoryAllocateInfo mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size, .memoryTypeIndex = mt,
    };
    if (vkAllocateMemory(vk->device, &mai, NULL, &sm) != VK_SUCCESS) {
        vkDestroyBuffer(vk->device, sb, NULL); return LAGFX_ERR_BACKEND;
    }
    vkBindBufferMemory(vk->device, sb, sm, 0);
    void *map = NULL;
    if (vkMapMemory(vk->device, sm, 0, img_bytes, 0, &map) != VK_SUCCESS) {
        vkFreeMemory(vk->device, sm, NULL); vkDestroyBuffer(vk->device, sb, NULL);
        return LAGFX_ERR_BACKEND;
    }
    memset(map, 0, (size_t)img_bytes);
    memcpy(map, data, (size_t)copy_bytes);
    vkUnmapMemory(vk->device, sm);

    lagfx_status_t result = LAGFX_ERR_BACKEND;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (lagfx_vk_cmdbuf_alloc(vk, &cb) == LAGFX_OK) {
        VkCommandBufferBeginInfo begin = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        VkImageSubresourceRange range = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1u, .layerCount = 1u,
        };
        if (vkBeginCommandBuffer(cb, &begin) == VK_SUCCESS) {
            VkImageMemoryBarrier to_dst = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = ios->image, .subresourceRange = range,
                .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_dst);
            VkBufferImageCopy region = {
                .bufferOffset = 0, .bufferRowLength = 0, .bufferImageHeight = 0,
                .imageSubresource = { .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1u },
                .imageExtent = { ios->width, ios->height, 1u },
            };
            vkCmdCopyBufferToImage(cb, sb, ios->image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
            VkImageMemoryBarrier to_ro = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = ios->image, .subresourceRange = range,
                .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &to_ro);
            if (vkEndCommandBuffer(cb) == VK_SUCCESS) {
                VkFence fence = VK_NULL_HANDLE;
                VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
                vkCreateFence(vk->device, &fci, NULL, &fence);
                VkSubmitInfo si = {
                    .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                    .commandBufferCount = 1, .pCommandBuffers = &cb,
                };
                if (lagfx_vk_queue_submit(vk, &si, fence) == VK_SUCCESS) {
                    lagfx_vk_wait_fences(vk, 1, &fence, VK_TRUE, 1000ull*1000ull*1000ull);
                    ios->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    result = LAGFX_OK;
                    LAGFX_LOG("iosurface_upload: %ux%u uploaded %llu/%llu bytes → SHADER_READ_ONLY",
                              ios->width, ios->height, (unsigned long long)copy_bytes,
                              (unsigned long long)img_bytes);
                }
                if (fence != VK_NULL_HANDLE) vkDestroyFence(vk->device, fence, NULL);
            }
        }
        lagfx_vk_cmdbuf_free(vk, cb);
    }
    vkFreeMemory(vk->device, sm, NULL);
    vkDestroyBuffer(vk->device, sb, NULL);
    return result;
}

void lagfx_vk_iosurface_retain(lagfx_vk_iosurface_t *ios) {
    if (!ios) return;
    /* BQL-serialised in steady-state; non-atomic is correct here.
     * If we ever drain on a thread outside BQL, lift to _Atomic. */
    ios->refcount += 1u;
    LAGFX_TRACE("iosurface_retain: %ux%u → refcount=%u",
                ios->width, ios->height, ios->refcount);
}

void lagfx_vk_iosurface_release(struct lagfx_vk_state *vk,
                                 lagfx_vk_iosurface_t *ios) {
    if (!ios) return;
    if (ios->refcount == 0u) {
        LAGFX_WARN("iosurface_release: refcount already 0 — double release? "
                   "%ux%u fmt=%d", ios->width, ios->height, (int)ios->format);
        return;
    }
    ios->refcount -= 1u;
    LAGFX_TRACE("iosurface_release: %ux%u → refcount=%u",
                ios->width, ios->height, ios->refcount);
    if (ios->refcount == 0u) {
        lagfx_vk_iosurface_destroy(vk, ios);
    }
}

void lagfx_vk_iosurface_destroy(struct lagfx_vk_state *vk,
                                 lagfx_vk_iosurface_t *ios) {
    if (!vk || !ios) return;
    if (vk->device == VK_NULL_HANDLE) {
        free(ios);
        return;
    }
    if (ios->view != VK_NULL_HANDLE) {
        vkDestroyImageView(vk->device, ios->view, NULL);
    }
    if (ios->image != VK_NULL_HANDLE) {
        vkDestroyImage(vk->device, ios->image, NULL);
    }
    if (ios->memory != VK_NULL_HANDLE) {
        vkFreeMemory(vk->device, ios->memory, NULL);
    }
    LAGFX_LOG("iosurface_destroy: %ux%u fmt=%d (was refcount=%u)",
              ios->width, ios->height, (int)ios->format, ios->refcount);
    free(ios);
}

#endif
