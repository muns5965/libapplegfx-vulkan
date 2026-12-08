/* Vulkan object create / destroy counters by symbol interposition (tests only; no Vulkan layer is needed, so it works on a host without the validation layer).
 * Included by exactly one translation unit of a test executable: the executable's vkCreate* / vkDestroy* shadow the ones of libvulkan.so for every caller (libapplegfx_vulkan is linked into the test), count, and forward to
 * the next definition (dlsym RTLD_NEXT). Counts are of calls that returned VK_SUCCESS (create) and non-NULL handles (destroy). Pipelines count per created pipeline. vkAllocateMemory / vkFreeMemory are counted as one kind.
 * SPDX-License-Identifier: MIT */
#ifndef LAGFX_TEST_VK_COUNT_SHIM_H
#define LAGFX_TEST_VK_COUNT_SHIM_H
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <vulkan/vulkan.h>

#define VKC_KINDS(X) X(Image) X(ImageView) X(Buffer) X(BufferView) X(Memory) X(Pipeline) X(ShaderModule) X(PipelineLayout) X(DescriptorSetLayout) X(DescriptorPool) X(Sampler) X(Fence) X(Semaphore) X(CommandPool) X(RenderPass) X(Framebuffer) X(QueryPool) X(Event) X(PipelineCache)
enum {
#define X(n) VKC_##n,
    VKC_KINDS(X)
#undef X
    VKC_N
};
static _Atomic int64_t vkc_cre[VKC_N], vkc_des[VKC_N];
static const char *const vkc_name[VKC_N] = {
#define X(n) #n,
    VKC_KINDS(X)
#undef X
};
#define VKC_NEXT(fn) static __typeof__(&fn) nx; if (!nx) nx = (__typeof__(&fn))dlsym(RTLD_NEXT, #fn)
#define VKC_CREATE(K, fn, T, ...) \
    VkResult fn(VkDevice d, const Vk##T##CreateInfo *ci, const VkAllocationCallbacks *a, Vk##T *o) { VKC_NEXT(fn); VkResult r = nx(d, ci, a, o); if (r == VK_SUCCESS) atomic_fetch_add(&vkc_cre[VKC_##K], 1); return r; }
#define VKC_DESTROY(K, fn, T) \
    void fn(VkDevice d, Vk##T h, const VkAllocationCallbacks *a) { VKC_NEXT(fn); if (h) atomic_fetch_add(&vkc_des[VKC_##K], 1); nx(d, h, a); }
VKC_CREATE(Image, vkCreateImage, Image)           VKC_DESTROY(Image, vkDestroyImage, Image)
VKC_CREATE(ImageView, vkCreateImageView, ImageView) VKC_DESTROY(ImageView, vkDestroyImageView, ImageView)
VKC_CREATE(Buffer, vkCreateBuffer, Buffer)        VKC_DESTROY(Buffer, vkDestroyBuffer, Buffer)
VKC_CREATE(BufferView, vkCreateBufferView, BufferView) VKC_DESTROY(BufferView, vkDestroyBufferView, BufferView)
VKC_CREATE(ShaderModule, vkCreateShaderModule, ShaderModule) VKC_DESTROY(ShaderModule, vkDestroyShaderModule, ShaderModule)
VKC_CREATE(PipelineLayout, vkCreatePipelineLayout, PipelineLayout) VKC_DESTROY(PipelineLayout, vkDestroyPipelineLayout, PipelineLayout)
VKC_CREATE(DescriptorSetLayout, vkCreateDescriptorSetLayout, DescriptorSetLayout) VKC_DESTROY(DescriptorSetLayout, vkDestroyDescriptorSetLayout, DescriptorSetLayout)
VKC_CREATE(DescriptorPool, vkCreateDescriptorPool, DescriptorPool) VKC_DESTROY(DescriptorPool, vkDestroyDescriptorPool, DescriptorPool)
VKC_CREATE(Sampler, vkCreateSampler, Sampler)     VKC_DESTROY(Sampler, vkDestroySampler, Sampler)
VKC_CREATE(Fence, vkCreateFence, Fence)           VKC_DESTROY(Fence, vkDestroyFence, Fence)
VKC_CREATE(Semaphore, vkCreateSemaphore, Semaphore) VKC_DESTROY(Semaphore, vkDestroySemaphore, Semaphore)
VKC_CREATE(CommandPool, vkCreateCommandPool, CommandPool) VKC_DESTROY(CommandPool, vkDestroyCommandPool, CommandPool)
VKC_CREATE(RenderPass, vkCreateRenderPass, RenderPass) VKC_DESTROY(RenderPass, vkDestroyRenderPass, RenderPass)
VKC_CREATE(Framebuffer, vkCreateFramebuffer, Framebuffer) VKC_DESTROY(Framebuffer, vkDestroyFramebuffer, Framebuffer)
VKC_CREATE(QueryPool, vkCreateQueryPool, QueryPool) VKC_DESTROY(QueryPool, vkDestroyQueryPool, QueryPool)
VKC_CREATE(Event, vkCreateEvent, Event)           VKC_DESTROY(Event, vkDestroyEvent, Event)
VKC_CREATE(PipelineCache, vkCreatePipelineCache, PipelineCache) VKC_DESTROY(PipelineCache, vkDestroyPipelineCache, PipelineCache)
VkResult vkAllocateMemory(VkDevice d, const VkMemoryAllocateInfo *ci, const VkAllocationCallbacks *a, VkDeviceMemory *o) { VKC_NEXT(vkAllocateMemory); VkResult r = nx(d, ci, a, o); if (r == VK_SUCCESS) atomic_fetch_add(&vkc_cre[VKC_Memory], 1); return r; }
void vkFreeMemory(VkDevice d, VkDeviceMemory h, const VkAllocationCallbacks *a) { VKC_NEXT(vkFreeMemory); if (h) atomic_fetch_add(&vkc_des[VKC_Memory], 1); nx(d, h, a); }
VkResult vkCreateGraphicsPipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *ci, const VkAllocationCallbacks *a, VkPipeline *o) {
    VKC_NEXT(vkCreateGraphicsPipelines); VkResult r = nx(d, c, n, ci, a, o); if (r == VK_SUCCESS) atomic_fetch_add(&vkc_cre[VKC_Pipeline], n); return r; }
VkResult vkCreateComputePipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo *ci, const VkAllocationCallbacks *a, VkPipeline *o) {
    VKC_NEXT(vkCreateComputePipelines); VkResult r = nx(d, c, n, ci, a, o); if (r == VK_SUCCESS) atomic_fetch_add(&vkc_cre[VKC_Pipeline], n); return r; }
void vkDestroyPipeline(VkDevice d, VkPipeline h, const VkAllocationCallbacks *a) { VKC_NEXT(vkDestroyPipeline); if (h) atomic_fetch_add(&vkc_des[VKC_Pipeline], 1); nx(d, h, a); }

/* live = created - destroyed, per kind (a negative value would mean an object of another source, e.g. created before the shim counted) */
static void vkc_snapshot(int64_t out[VKC_N]) { for (int i = 0; i < VKC_N; i++) out[i] = (int64_t)atomic_load(&vkc_cre[i]) - (int64_t)atomic_load(&vkc_des[i]); }
static int64_t vkc_live_total(void) { int64_t s[VKC_N], t = 0; vkc_snapshot(s); for (int i = 0; i < VKC_N; i++) t += s[i]; return t; }
static void vkc_report(const char *tag, const int64_t *base) { int64_t s[VKC_N]; vkc_snapshot(s); printf("VKC %s:", tag); for (int i = 0; i < VKC_N; i++) { int64_t v = s[i] - (base ? base[i] : 0); if (v || atomic_load(&vkc_cre[i])) printf(" %s=%lld(cre %lld)", vkc_name[i], (long long)v, (long long)atomic_load(&vkc_cre[i])); } printf("\n"); }
#endif
