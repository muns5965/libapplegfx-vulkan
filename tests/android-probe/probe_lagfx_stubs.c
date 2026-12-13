/* Link stubs for variant B of sampling_probe.c: lagfx's sampler decoder/mapper (src/protocol/arm64_sampler.c, src/vulkan/sampler_map.c, src/vulkan/sampler_cache.c) compiled outside the library.
 * They only need a log sink; sampler_cache.c also references vkCreateSampler / vkDestroySampler for its cache, which this probe never uses (it calls the decoder only), so those are stubs that fail. */
#include <vulkan/vulkan.h>
#include <stdarg.h>
#include <stdio.h>
void lagfx_warn_impl(const char *fmt, ...);
void lagfx_log_impl(const char *fmt, ...);
void lagfx_warn_impl(const char *fmt, ...) { va_list a; va_start(a, fmt); fputs("lagfx-warn: ", stderr); vfprintf(stderr, fmt, a); va_end(a); }
void lagfx_log_impl(const char *fmt, ...) { (void)fmt; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(VkDevice d, const VkSamplerCreateInfo *c, const VkAllocationCallbacks *a, VkSampler *s) { (void)d; (void)c; (void)a; (void)s; return VK_ERROR_INITIALIZATION_FAILED; }
VKAPI_ATTR void VKAPI_CALL vkDestroySampler(VkDevice d, VkSampler s, const VkAllocationCallbacks *a) { (void)d; (void)s; (void)a; }
