/* SPDX-License-Identifier: MIT */
/* Backend-aware helpers for the low-level Vulkan harness tests (msaa, binding layout, ...).
 *
 * These tests record their own command buffers and build pipelines through lagfx_pipeline_build. On a device whose render backend is LEGACY (no dynamicRendering: the stock Adreno 730
 * situation, the LAGFX_VK_NO_DYNAMIC_RENDERING=1 + LAGFX_VK_LEGACY_RENDERPASS_GPU=1 seam, or LAGFX_VK_FORCE_LEGACY_RENDERPASS=1) a pipeline must be built against a VkRenderPass compatible
 * with its attachments and the pass must be begun through the legacy backend. Both go through the PRODUCT functions (lagfx_pipeline_render_desc, lagfx_vk_render_pass_compat,
 * lagfx_translate_render_begin_fmt / _end, the same ones the ARM64 executor uses), so the legacy equivalent of every harness is a real exercise of src/vulkan/render_pass.c and not a skip.
 * On a dynamic backend every helper does exactly what the harnesses did before (vkCmdBeginRendering / vkCmdEndRendering, no render pass in the pipeline). */
#ifndef LAGFX_TEST_VK_BACKEND_H
#define LAGFX_TEST_VK_BACKEND_H

#include <stdbool.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include "vulkan/instance.h"
#include "vulkan/render_pass.h"
#include "vulkan/pipeline_build.h"
#include "translate/render_encoder.h"

static inline bool tvb_legacy(struct lagfx_vk_state *vk) { return lagfx_vk_render_backend(vk) == LAGFX_RENDER_LEGACY; }
static inline const char *tvb_name(struct lagfx_vk_state *vk) { return tvb_legacy(vk) ? "legacy render pass" : "dynamic rendering"; }

/* Make `d` buildable on this device: on a legacy device, set d->render_pass to the cached pass compatible with the attachments `d` names. true = nothing to do / done; false = the
 * legacy backend cannot express the pipeline (never silently built for another pass). */
static inline bool tvb_pipeline_pass_fetch(struct lagfx_vk_state *vk, lagfx_pipeline_desc_t *d, bool fetch) {
    if (!tvb_legacy(vk)) return true;
    lagfx_render_desc_t rd;
    if (!lagfx_pipeline_render_desc(d, &rd)) return false;
    if (fetch) {   /* legacy framebuffer fetch: every real single-sample colour slot below 4 is also an input attachment of the subpass (the same mask the ARM64 executor computes) */
        if (!lagfx_vk_fetch_capable(vk)) return false;
        rd.fetch_mask = lagfx_legacy_fetch_mask(&rd);
    }
    VkRenderPass rp = lagfx_vk_render_pass_compat(vk, &rd);
    if (rp == VK_NULL_HANDLE) return false;
    d->render_pass = (uint64_t)(uintptr_t)rp, d->subpass = 0;
    return true;
}

static inline bool tvb_pipeline_pass(struct lagfx_vk_state *vk, lagfx_pipeline_desc_t *d) { return tvb_pipeline_pass_fetch(vk, d, false); }

/* Begin / end a ONE-colour-attachment pass over `ca` (format `fmt`, `samples` per pixel). `img` is any image handle (only checked for non-NULL by the encoder). */
static inline bool tvb_begin(struct lagfx_vk_state *vk, lagfx_translate_render_state_t *rs, VkCommandBuffer cb, VkImage img, uint32_t w, uint32_t h,
                             const VkRenderingAttachmentInfo *ca, VkFormat fmt, uint32_t samples) {
    if (tvb_legacy(vk)) {
        const VkFormat cf[1] = { fmt };
        memset(rs, 0, sizeof *rs);
        return lagfx_translate_render_begin_fmt(vk, rs, cb, img, w, h, ca, 1u, NULL, NULL, cf, VK_FORMAT_UNDEFINED, samples) == LAGFX_OK;
    }
    VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { w, h } }, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = ca };
    vkCmdBeginRendering(cb, &ri);
    return true;
}
static inline void tvb_end(struct lagfx_vk_state *vk, lagfx_translate_render_state_t *rs, VkCommandBuffer cb) {
    if (tvb_legacy(vk)) (void)lagfx_translate_render_end(rs); else vkCmdEndRendering(cb);
}

#endif
