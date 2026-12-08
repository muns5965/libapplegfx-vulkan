/* SPDX-License-Identifier: MIT */
/*
 * Optional persistent VkPipelineCache for lagfx_pipeline_build (OFF unless LAGFX_PIPELINE_CACHE=<file> is set).
 *
 * Why: the one Uber fragment pipeline (SPIR-V ~255 KB) takes 17-54 s inside vkCreateGraphicsPipelines on Turnip A8xx (g7-pipe-slow-vk, 10/10 runs) and is compiled again from
 * scratch in every run, because nothing passed a VkPipelineCache and nothing was kept between runs. A driver that implements pipeline-cache reuse can then answer a repeat
 * build of the same SPIR-V + state from the cache. Which part of the 17-54 s a given driver can skip, and whether Turnip does in this environment, is NOT known: this only
 * removes the "nothing is cached at all" cause, it does not shorten the first compile and does not touch the DEVICE_LOST (a cached binary of a hanging shader still hangs).
 *
 * Safety: the file is ours (magic, payload length, FNV-1a checksum) around the driver's own blob; the driver validates its blob header (vendor / device / pipelineCacheUUID) in
 * vkCreatePipelineCache and ignores a foreign one. A file that fails any check is ignored (empty cache) and is rewritten later. The file is written to <file>.tmp.<pid> and
 * renamed, so a kill leaves the old file. It is saved after every build that took >= 1000 ms (so it survives a DEVICE_LOST / kill that follows) and at device shutdown.
 * One cache per process, for the first device that asks; another device gets VK_NULL_HANDLE (= no cache), exactly as with the option off.
 */
#ifndef LIBAPPLEGFX_VULKAN_PIPELINE_CACHE_H
#define LIBAPPLEGFX_VULKAN_PIPELINE_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef LAGFX_HAVE_VULKAN
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The cache for `device` (created on first use, initial data from the file), or VK_NULL_HANDLE when the option is off / the cache could not be created. Thread-safe. */
VkPipelineCache lagfx_pcache_for(VkDevice device);
/* Called after a build: saves the cache when the build took >= 1000 ms (build_ms), so a long compile is on disk before the GPU can lose the device. */
void lagfx_pcache_note_build(VkDevice device, uint64_t build_ms);
/* Saves and destroys the cache of `device` (before vkDestroyDevice). No-op when there is none. */
void lagfx_pcache_release(VkDevice device);
/* Registers the identity of `device` (VkPhysicalDeviceProperties vendorID / deviceID / pipelineCacheUUID). With it, a file whose driver blob header names another GPU or driver build is
 * not given to vkCreatePipelineCache (counted, the cache starts empty and the file is replaced at the next save). Without it nothing changes: the driver's own validation is the only one. */
void lagfx_pcache_set_identity(VkDevice device, uint32_t vendor_id, uint32_t device_id, const uint8_t uuid[VK_UUID_SIZE]);
/* Test hooks: what the last load found (0 none, 1 loaded + accepted by the driver, 2 rejected: bad magic / length / checksum) and the number of saves so far. */
int lagfx_pcache_test_last_load(void);
uint32_t lagfx_pcache_test_saves(void);
uint32_t lagfx_pcache_test_identity_rejects(void);
/* Test hook: forget the process-wide state without touching Vulkan (the device was destroyed by the test). */
void lagfx_pcache_test_reset(void);

#ifdef __cplusplus
}
#endif
#endif /* LAGFX_HAVE_VULKAN */
#endif
