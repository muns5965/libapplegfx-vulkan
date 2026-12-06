/*
 * libapplegfx-vulkan — which Vulkan vertex-attribute formats the DEVICE can fetch (VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT).
 * src/vulkan/vtx_caps.h
 *
 * Vulkan only guarantees a subset of vertex formats; the SCALED ones (the format lagfx_vin_adapt_class picks for a UChar4 read by a float input) are optional. Creating a
 * pipeline with a vertex format that lacks the bit is invalid usage (driver-dependent: VK_ERROR_UNKNOWN / garbage). The set is probed ONCE when the device is created and read
 * (lock-free) at every pipeline build. Not initialised (unit tests without a device) = every format is accepted = the old behaviour.
 *
 * This module only DETECTS. A refused format fails that one pipeline explicitly (LAGFX_VIN_FMT_UNSUPPORTED, counted); it does not by itself convert the data
 * (UINT + a shader-side float conversion would be the semantic-preserving fallback; NOT implemented).
 */
#ifndef LAGFX_VULKAN_VTX_CAPS_H
#define LAGFX_VULKAN_VTX_CAPS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#define LAGFX_VTXCAP_NFMT 11u
/* The formats the Metal -> Vulkan table (lagfx_pso_vertex_format_to_vk) and the class adaptation can produce, in a fixed order (bit i = lagfx_vtxcap_format(i)). */
VkFormat lagfx_vtxcap_format(unsigned i);

/* mask: bit i set = lagfx_vtxcap_format(i) has VERTEX_BUFFER_BIT. Marks the module initialised. */
void lagfx_vtxcap_set(uint32_t mask);
/* Reads vkGetPhysicalDeviceFormatProperties for every listed format and calls lagfx_vtxcap_set. Returns the mask. */
uint32_t lagfx_vtxcap_probe(VkPhysicalDevice phys);
/* Back to "not initialised" (tests, device teardown). */
void lagfx_vtxcap_reset(void);
/* true when the format may be used: module not initialised, format not in the list, or its bit is set. */
bool lagfx_vtxcap_ok(VkFormat f);
/* "vtxfmt: unsupported=[R8G8B8A8_USCALED ...] of N probed" (or "all N supported" / "not probed"), for the device log. Returns the number of unsupported formats. */
unsigned lagfx_vtxcap_describe(char *out, size_t n);

#endif
