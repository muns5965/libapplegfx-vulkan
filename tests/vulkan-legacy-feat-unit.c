/* SPDX-License-Identifier: MIT */
/* Vulkan < 1.2 feature path (instance.c): with LAGFX_VK_FORCE_LEGACY_FEATURES=1 a newer ICD (lavapipe) is made to take the path a 1.1 driver takes -- the individual
 * per-feature structs are probed and given to vkCreateDevice instead of the unified Vulkan11/12/13 ones, dynamic rendering is "unavailable" and lagfx_vk_init must refuse
 * cleanly (LAGFX_ERR_VULKAN_INIT, no crash, nothing leaked into *vk) AFTER vkCreateDevice succeeded (the refusal line is only printed past it). Also: the default path still
 * initialises and resolves get_buffer_address. NOT verified here: a real Vulkan 1.1 driver. Exit 77 = no usable Vulkan device. */
#define _GNU_SOURCE
#include "vulkan/instance.h"
#include "vulkan/render_pass.h"
#include "vulkan/render_target.h"
#include "vulkan/command.h"
#include "vulkan/composite.h"
#include "libapplegfx-vulkan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fail;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s (line %d)\n", m, __LINE__); g_fail++; } } while (0)

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    printf("no Vulkan build: skip\n"); return 77;
#else
    struct lagfx_vk_state *vk = NULL;
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    unsetenv("LAGFX_VK_FORCE_LEGACY_FEATURES");
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { printf("no usable Vulkan device: skip\n"); return 77; }
    /* Backend-aware: with the LAGFX_VK_NO_DYNAMIC_RENDERING=1 test seam (the stock Adreno 730 situation, run together with LAGFX_VK_LEGACY_RENDERPASS_GPU=1) the DEFAULT path
     * is the legacy render pass backend and dynamicRendering is masked off; without it the default path is dynamic rendering. */
    const char *nodr_env = getenv("LAGFX_VK_NO_DYNAMIC_RENDERING");
    const int masked = nodr_env && nodr_env[0] == '1' && !nodr_env[1];
    if (masked) {
        CHECK(!vk->have_dynamic_rendering, "masked default path: dynamicRendering is not used");
        CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_LEGACY, "masked default path: legacy render pass backend");
    } else {
        CHECK(vk->have_dynamic_rendering, "default path: dynamic rendering");
        CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_DYNAMIC, "default path: dynamic render backend");
    }
    CHECK(vk->have_buffer_device_address == (vk->get_buffer_address != NULL), "default path: BDA flag and entry point agree");
    lagfx_vk_shutdown(vk);

    /* The default pipelines created against the legacy render pass: passthrough + cursor exist and the cached pass is used. */
    setenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS", "1", 1);
    vk = NULL;
    if (lagfx_vk_init(&vk, &dd) == LAGFX_OK && vk && vk->initialized) {
        CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_LEGACY, "forced legacy render pass backend");
        CHECK(vk->passthrough_pipeline != VK_NULL_HANDLE, "passthrough pipeline built against a VkRenderPass");
        CHECK(vk->cursor_pipeline != VK_NULL_HANDLE, "cursor pipeline built against a VkRenderPass");
        CHECK(lagfx_vk_render_pass_get(vk, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) != VK_NULL_HANDLE, "render pass cache returns a pass");
        lagfx_vk_shutdown(vk);
    } else CHECK(0, "init with the legacy render-pass backend forced");
    unsetenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS");

    /* Load/store semantics, backend fixed at init, framebuffer cache beyond 64 entries -- on the legacy backend. */
    setenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS", "1", 1);
    vk = NULL;
    if (lagfx_vk_init(&vk, &dd) == LAGFX_OK && vk && vk->initialized) {
        unsetenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS");   /* must not matter any more */
        CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_LEGACY, "backend stays legacy after the variable is gone");
        enum { NRT = 70 };
        lagfx_vk_render_target_t rt[NRT]; memset(rt, 0, sizeof rt);
        int made = 0;
        for (; made < NRT; made++) if (lagfx_vk_render_target_create(vk, 8u, 8u, VK_FORMAT_B8G8R8A8_UNORM, &rt[made]) != LAGFX_OK) break;
        CHECK(made == NRT, "70 render targets");
        VkCommandBuffer cb = VK_NULL_HANDLE;
        if (made == NRT && lagfx_vk_cmdbuf_alloc(vk, &cb) == LAGFX_OK) {
            VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
            vkBeginCommandBuffer(cb, &bi);
            const float red[4] = { 1, 0, 0, 1 };
            int ok = 1;
            for (int i = 0; i < NRT; i++) ok &= lagfx_vk_render_clear_color(vk, cb, &rt[i], red) == LAGFX_OK;   /* > 64 framebuffers recorded into ONE command buffer: none may be evicted */
            CHECK(ok, "70 clears recorded into one command buffer (framebuffer cache grows, no eviction)");
            /* LOAD must keep the red: begin/end with no draw on target 0 after it was cleared (barrier back to attachment is a no-op here: same layout) */
            lagfx_render_color_t keep = { .view = rt[0].view, .format = rt[0].format, .width = 8, .height = 8, .load = VK_ATTACHMENT_LOAD_OP_LOAD, .store = VK_ATTACHMENT_STORE_OP_STORE, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
            CHECK(lagfx_vk_render_begin(vk, cb, &keep) == LAGFX_OK, "LOAD pass begins");
            lagfx_vk_render_end(vk, cb);
            vkEndCommandBuffer(cb);
            VkFence f = VK_NULL_HANDLE; VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
            vkCreateFence(vk->device, &fci, NULL, &f);
            VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
            CHECK(vkQueueSubmit(vk->graphics_queue, 1, &si, f) == VK_SUCCESS && vkWaitForFences(vk->device, 1, &f, VK_TRUE, 2000000000ull) == VK_SUCCESS, "submit + wait");
            vkDestroyFence(vk->device, f, NULL);
            lagfx_vk_cmdbuf_free(vk, cb);
            uint8_t px[8 * 8 * 4]; size_t stride = 0;
            CHECK(lagfx_vk_render_target_readback(vk, &rt[0], px, sizeof px, &stride) == LAGFX_OK && px[2] == 255 && px[0] == 0, "LOAD preserved the cleared colour (CLEAR was applied before)");
            CHECK(lagfx_vk_render_target_readback(vk, &rt[NRT - 1], px, sizeof px, &stride) == LAGFX_OK && px[2] == 255, "the 70th target holds its clear");
        } else CHECK(0, "command buffer for the load/store test");
        for (int i = 0; i < made; i++) lagfx_vk_render_target_destroy(vk, &rt[i]);
        lagfx_vk_shutdown(vk);
    } else CHECK(0, "init for the load/store test");
    unsetenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS");

    /* Cache limits (lowered through the test seam): a full cache is a clean error, never an eviction or a crash. */
    for (int which = 0; which < 2; which++) {
        setenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS", "1", 1);
        setenv(which ? "LAGFX_RENDER_CACHE_MAX_RP" : "LAGFX_RENDER_CACHE_MAX_FB", which ? "1" : "2", 1);
        vk = NULL;
        if (lagfx_vk_init(&vk, &dd) == LAGFX_OK && vk && vk->initialized) {
            lagfx_vk_render_target_t t[3]; memset(t, 0, sizeof t);
            int made = 0; for (; made < 3; made++) if (lagfx_vk_render_target_create(vk, 8u, 8u, VK_FORMAT_B8G8R8A8_UNORM, &t[made]) != LAGFX_OK) break;
            VkCommandBuffer cb = VK_NULL_HANDLE;
            if (made == 3 && lagfx_vk_cmdbuf_alloc(vk, &cb) == LAGFX_OK) {
                VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
                vkBeginCommandBuffer(cb, &bi);
                const float c4[4] = { 0, 0, 1, 1 };
                lagfx_status_t r0 = lagfx_vk_render_clear_color(vk, cb, &t[0], c4);
                lagfx_status_t r1 = lagfx_vk_render_clear_color(vk, cb, &t[1], c4);
                lagfx_status_t r2 = lagfx_vk_render_clear_color(vk, cb, &t[2], c4);
                if (which == 0) CHECK(r0 == LAGFX_OK && r1 == LAGFX_OK && r2 != LAGFX_OK, "framebuffer cache limit 2: third distinct view is refused cleanly");
                else CHECK(r0 != LAGFX_OK || r1 != LAGFX_OK || r2 != LAGFX_OK, "render pass cache limit 1: the CLEAR variant is refused cleanly (LOAD/STORE one already used by the pipelines)");
                vkEndCommandBuffer(cb);
                lagfx_vk_cmdbuf_free(vk, cb);
            } else CHECK(0, "targets/command buffer for the cache-limit test");
            for (int i = 0; i < made; i++) lagfx_vk_render_target_destroy(vk, &t[i]);
            lagfx_vk_shutdown(vk);
        } else CHECK(0, "init for the cache-limit test");
        unsetenv("LAGFX_RENDER_CACHE_MAX_RP"); unsetenv("LAGFX_RENDER_CACHE_MAX_FB");
        unsetenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS");
    }

    /* Texture composite pixel result: green opaque layer over a red display target, once per backend. */
    for (int legacy = 0; legacy < 2; legacy++) {
        if (legacy) setenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS", "1", 1); else unsetenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS");
        vk = NULL;
        if (lagfx_vk_init(&vk, &dd) == LAGFX_OK && vk && vk->initialized) {
            lagfx_vk_render_target_t disp, src; memset(&disp, 0, sizeof disp); memset(&src, 0, sizeof src);
            int okc = lagfx_vk_render_target_create(vk, 8u, 8u, VK_FORMAT_B8G8R8A8_UNORM, &disp) == LAGFX_OK
                   && lagfx_vk_render_target_create_sampled(vk, 8u, 8u, VK_FORMAT_B8G8R8A8_UNORM, &src) == LAGFX_OK;
            VkCommandBuffer cb = VK_NULL_HANDLE;
            if (okc && lagfx_vk_cmdbuf_alloc(vk, &cb) == LAGFX_OK) {
                VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
                vkBeginCommandBuffer(cb, &bi);
                const float red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 1, 0, 1 };
                lagfx_vk_render_clear_color(vk, cb, &disp, red);
                lagfx_vk_render_clear_color(vk, cb, &src, green);
                VkImageMemoryBarrier bar = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
                    .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = src.image, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &bar);
                src.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                vkEndCommandBuffer(cb);
                VkFence f = VK_NULL_HANDLE; VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
                vkCreateFence(vk->device, &fci, NULL, &f);
                VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
                vkQueueSubmit(vk->graphics_queue, 1, &si, f); vkWaitForFences(vk->device, 1, &f, VK_TRUE, 2000000000ull);
                vkDestroyFence(vk->device, f, NULL); lagfx_vk_cmdbuf_free(vk, cb);
                CHECK(lagfx_vk_composite_over(vk, &disp, src.view, 0, 0, 0, 0) == LAGFX_OK, legacy ? "composite_over (legacy backend)" : "composite_over (dynamic backend)");
                uint8_t px[8 * 8 * 4]; size_t stride = 0;
                int rd = lagfx_vk_render_target_readback(vk, &disp, px, sizeof px, &stride) == LAGFX_OK;
                size_t o = 4 * stride + 4 * 4;   /* pixel (4,4), BGRA */
                CHECK(rd && px[o + 1] == 255 && px[o + 2] == 0 && px[o] == 0, legacy ? "composited pixel is the layer colour (legacy backend)" : "composited pixel is the layer colour (dynamic backend)");
            } else CHECK(0, "targets for the composite test");
            lagfx_vk_render_target_destroy(vk, &src); lagfx_vk_render_target_destroy(vk, &disp);
            lagfx_vk_shutdown(vk);
        } else CHECK(0, "init for the composite test");
    }
    unsetenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS");

    /* The clean refusal is only reached WITHOUT the GPU opt-in: a run that has LAGFX_VK_LEGACY_RENDERPASS_GPU=1 (the masked configuration) takes the opt-in off for this block and
     * puts it back afterwards, then proves the opt-in itself on the same individual-struct feature path (below). */
    char *gpu_optin = getenv("LAGFX_VK_LEGACY_RENDERPASS_GPU"); char *gpu_saved = gpu_optin ? strdup(gpu_optin) : NULL;
    unsetenv("LAGFX_VK_LEGACY_RENDERPASS_GPU");
    char path[] = "/tmp/legacyfeat-XXXXXX"; int fd = mkstemp(path);
    if (fd < 0) { printf("mkstemp failed\n"); return 1; }
    fflush(stderr); int saved = dup(2); dup2(fd, 2);
    setenv("LAGFX_VK_FORCE_LEGACY_FEATURES", "1", 1);
    vk = NULL;
    lagfx_status_t st = lagfx_vk_init(&vk, &dd);
    fflush(stderr); dup2(saved, 2); close(saved);
    unsetenv("LAGFX_VK_FORCE_LEGACY_FEATURES");
    char buf[1 << 16]; ssize_t n = pread(fd, buf, sizeof buf - 1, 0); close(fd); unlink(path);
    buf[n > 0 ? n : 0] = 0;
    CHECK(st == LAGFX_ERR_VULKAN_INIT, "legacy path without dynamic rendering: refused with LAGFX_ERR_VULKAN_INIT");
    CHECK(vk == NULL || !vk->initialized, "no initialised state is handed out");
    CHECK(strstr(buf, "dynamicRendering unsupported"), "the refusal is explained on stderr (it is only reached after vkCreateDevice succeeded with the individual-struct chain)");
    CHECK(strstr(buf, "g7-probe:"), "the raw probe line is printed");
    if (gpu_saved) {   /* the opt-in on the same Vulkan < 1.2 feature path: init succeeds, legacy render pass backend, no dynamic rendering */
        setenv("LAGFX_VK_LEGACY_RENDERPASS_GPU", gpu_saved, 1);
        setenv("LAGFX_VK_FORCE_LEGACY_FEATURES", "1", 1);
        vk = NULL;
        lagfx_status_t st2 = lagfx_vk_init(&vk, &dd);
        unsetenv("LAGFX_VK_FORCE_LEGACY_FEATURES");
        CHECK(st2 == LAGFX_OK && vk && vk->initialized, "feature path + LAGFX_VK_LEGACY_RENDERPASS_GPU=1: init accepted");
        if (st2 == LAGFX_OK && vk && vk->initialized) {
            CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_LEGACY, "feature path + opt-in: legacy render pass backend");
            CHECK(vk->passthrough_pipeline != VK_NULL_HANDLE && vk->cursor_pipeline != VK_NULL_HANDLE, "feature path + opt-in: default pipelines built against a VkRenderPass");
            lagfx_vk_shutdown(vk);
        }
    }
    {   /* Vulkan < 1.2 feature path, behaviour parity with the >= 1.2 path where the extension gives the same thing (stock Adreno 730 lists VK_KHR_sampler_mirror_clamp_to_edge and
         * has subgroup properties; the unified Vulkan12 / Vulkan11 structs are not what such a driver answers): (1) subgroup capabilities / size are read through the core 1.1 struct,
         * so both paths must agree; (2) MIRROR_CLAMP_TO_EDGE addressing is available through the extension alone (have_sampler_mirror_clamp) and the sampler really is valid;
         * with the extension withheld (LAGFX_VK_NO_MIRROR_CLAMP_EXT=1) the flag is false and a validation layer flags the sampler (negative control). Run on the legacy backend (opt-in). */
        extern uint64_t lagfx_vk_validation_msg_count;
        setenv("LAGFX_VK_LEGACY_RENDERPASS_GPU", "1", 1);
        setenv("LAGFX_VK_VALIDATION", "1", 1);
        struct lagfx_vk_state *ref = NULL, *leg = NULL, *noext = NULL;
        lagfx_status_t sr = lagfx_vk_init(&ref, &dd);
        setenv("LAGFX_VK_FORCE_LEGACY_FEATURES", "1", 1);
        lagfx_status_t sl = lagfx_vk_init(&leg, &dd);
        setenv("LAGFX_VK_NO_MIRROR_CLAMP_EXT", "1", 1);
        lagfx_status_t sn = lagfx_vk_init(&noext, &dd);
        unsetenv("LAGFX_VK_NO_MIRROR_CLAMP_EXT"); unsetenv("LAGFX_VK_FORCE_LEGACY_FEATURES"); unsetenv("LAGFX_VK_VALIDATION");
        CHECK(sr == LAGFX_OK && sl == LAGFX_OK && sn == LAGFX_OK && ref && leg && noext && ref->initialized && leg->initialized && noext->initialized, "parity: three devices (reference, legacy feature path, legacy path without the mirror-clamp extension)");
        if (sr == LAGFX_OK && sl == LAGFX_OK && sn == LAGFX_OK && ref && leg && noext) {
            const uint32_t sgbits = LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_SUBGROUP) | LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_SUBGROUP_SHUFFLE) | LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_SUBGROUP_SHUFFLE_RELATIVE);
            CHECK((ref->caps_enabled & sgbits) == (leg->caps_enabled & sgbits), "legacy feature path: subgroup capabilities equal the >= 1.2 path (core 1.1 subgroup struct)");
            CHECK(ref->sg_size == leg->sg_size && leg->sg_size != 0, "legacy feature path: subgroup size equals the >= 1.2 path");
            uint32_t ne = 0; bool has_mc = false;
            vkEnumerateDeviceExtensionProperties(leg->phys_device, NULL, &ne, NULL);
            VkExtensionProperties *ex = ne ? calloc(ne, sizeof *ex) : NULL;
            if (ex) { vkEnumerateDeviceExtensionProperties(leg->phys_device, NULL, &ne, ex); for (uint32_t i = 0; i < ne; i++) if (!strcmp(ex[i].extensionName, "VK_KHR_sampler_mirror_clamp_to_edge")) has_mc = true; free(ex); }
            CHECK(leg->have_sampler_mirror_clamp == has_mc, "legacy feature path: mirror clamp follows VK_KHR_sampler_mirror_clamp_to_edge");
            CHECK(!noext->have_sampler_mirror_clamp, "legacy feature path with the extension withheld: no mirror clamp (mirrored-repeat approximation)");
            if (has_mc) {
                VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .addressModeU = VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE,
                    .addressModeV = VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE };
                VkSampler smp = VK_NULL_HANDLE;
                const uint64_t v0 = lagfx_vk_validation_msg_count;
                CHECK(vkCreateSampler(leg->device, &sci, NULL, &smp) == VK_SUCCESS && smp, "mirror-clamp sampler created through the extension");
                CHECK(lagfx_vk_validation_msg_count == v0, "mirror-clamp sampler through the extension: no validation message");
                if (smp) vkDestroySampler(leg->device, smp, NULL);
                if (noext->debug_messenger) {   /* negative control: without the extension / feature the layer must object to the same sampler */
                    const uint64_t w0 = lagfx_vk_validation_msg_count; VkSampler sb = VK_NULL_HANDLE;
                    (void)vkCreateSampler(noext->device, &sci, NULL, &sb);
                    CHECK(lagfx_vk_validation_msg_count > w0, "negative control: the same sampler without the extension is flagged by the validation layer");
                    if (sb) vkDestroySampler(noext->device, sb, NULL);
                } else printf("note: no validation layer: mirror-clamp negative control skipped\n");
            } else printf("note: device lacks VK_KHR_sampler_mirror_clamp_to_edge: mirror-clamp checks skipped\n");
        }
        if (noext) lagfx_vk_shutdown(noext);
        if (leg) lagfx_vk_shutdown(leg);
        if (ref) lagfx_vk_shutdown(ref);
        if (gpu_saved) setenv("LAGFX_VK_LEGACY_RENDERPASS_GPU", gpu_saved, 1); else unsetenv("LAGFX_VK_LEGACY_RENDERPASS_GPU");
    }
    free(gpu_saved);
    if (g_fail) { printf("FAILED (%d)\n", g_fail); return 1; }
    printf("OK\n"); return 0;
#endif
}
