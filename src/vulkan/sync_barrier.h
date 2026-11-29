/*
 * libapplegfx-vulkan — image barrier recipes shared by the one-shot recorders
 * src/vulkan/sync_barrier.h
 *
 * SPDX-License-Identifier: MIT
 *
 * Why this exists: a recorder that puts a transfer in front of / behind work from OTHER submissions (render passes, compute dispatches, the write-back copies)
 * must name those stages and accesses. A barrier from TOP_OF_PIPE with srcAccessMask 0 orders nothing: the earlier submission's writes are neither made
 * available nor visible (a fence wait on the host does not change that), and a restore barrier that only targets FRAGMENT_SHADER leaves a following compute
 * or transfer reader (the write-back) unsynchronised. The recipes below are deliberately conservative (ALL_COMMANDS + MEMORY_READ/WRITE on the outer side)
 * and are pure functions of their arguments, so the host tests can assert them without a GPU.
 */
#ifndef LAGFX_VULKAN_SYNC_BARRIER_H
#define LAGFX_VULKAN_SYNC_BARRIER_H

#ifdef LAGFX_HAVE_VULKAN
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

typedef enum {
    LAGFX_SYNC_ENTER_TRANSFER_SRC = 0,   /* foreign work (render / compute / earlier transfer) -> this submission's transfer read */
    LAGFX_SYNC_ENTER_TRANSFER_DST,       /* foreign work -> this submission's transfer write */
    LAGFX_SYNC_LEAVE_TRANSFER_SRC,       /* this submission's transfer read -> whatever comes next (render, compute, write-back) */
    LAGFX_SYNC_LEAVE_TRANSFER_DST        /* this submission's transfer write -> whatever comes next */
} lagfx_sync_phase_t;

/* Fills *b (sType, layouts, access masks, subresource) and the two stage masks. old_layout UNDEFINED means "no content to preserve": no source access is needed.
 * Returns false (nothing written) on a NULL argument. */
static inline bool lagfx_sync_image_barrier(lagfx_sync_phase_t ph, VkImage image, uint32_t level, uint32_t layer,
                                            VkImageLayout from, VkImageLayout to,
                                            VkImageMemoryBarrier *b, VkPipelineStageFlags *src_stage, VkPipelineStageFlags *dst_stage) {
    if (!b || !src_stage || !dst_stage) return false;
    VkAccessFlags sa = 0, da = 0;
    VkPipelineStageFlags ss = 0, ds = 0;
    switch (ph) {
    case LAGFX_SYNC_ENTER_TRANSFER_SRC: ss = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT; ds = VK_PIPELINE_STAGE_TRANSFER_BIT;
        sa = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_WRITE_BIT; da = VK_ACCESS_TRANSFER_READ_BIT; break;
    case LAGFX_SYNC_ENTER_TRANSFER_DST: ss = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT; ds = VK_PIPELINE_STAGE_TRANSFER_BIT;
        sa = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : (VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT); da = VK_ACCESS_TRANSFER_WRITE_BIT; break;
    case LAGFX_SYNC_LEAVE_TRANSFER_SRC: ss = VK_PIPELINE_STAGE_TRANSFER_BIT; ds = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        sa = 0; da = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; break;   /* read-only: a layout change needs execution order + visibility only */
    case LAGFX_SYNC_LEAVE_TRANSFER_DST: ss = VK_PIPELINE_STAGE_TRANSFER_BIT; ds = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        sa = VK_ACCESS_TRANSFER_WRITE_BIT; da = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT; break;
    default: return false;
    }
    *b = (VkImageMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = sa, .dstAccessMask = da,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, level, 1, layer, 1 } };
    *src_stage = ss; *dst_stage = ds;
    return true;
}
#endif /* LAGFX_HAVE_VULKAN */
#endif
