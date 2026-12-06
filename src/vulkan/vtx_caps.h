/*
 * libapplegfx-vulkan — which Vulkan vertex-attribute formats a DEVICE can fetch (VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT).
 * src/vulkan/vtx_caps.h
 *
 * Vulkan only guarantees a subset of vertex formats; the SCALED ones (the format lagfx_vin_adapt_class picks for a UChar4 read by a float input) are optional. Creating a
 * pipeline with a vertex format that lacks the bit is invalid usage (driver-dependent: VK_ERROR_UNKNOWN / garbage).
 *
 * PER DEVICE, no process state: lagfx_vtxcap_probe() returns the mask when the device is created; it is stored in lagfx_vk_state (vtx_fmt_mask / vtx_fmt_valid) and copied by the
 * callers into lagfx_pipeline_desc_t (vtx_fmt_mask / vtx_fmt_valid) next to caps_enabled, so two devices can never overwrite each other and the descriptor alone decides
 * (and is hashed / bundled as) which vertex format - and therefore which vertex SPIR-V variant - is built.
 *
 * A refused format fails that one pipeline explicitly (LAGFX_VIN_FMT_UNSUPPORTED). The one format with a semantic-preserving fallback is R8G8B8A8_USCALED (UChar4 read by a
 * float input): the attribute stays R8G8B8A8_UINT and the vertex SPIR-V converts (lagfx_spv_variant_float_inputs_as_uint, applied by lagfx_pipeline_build).
 */
#ifndef LAGFX_VULKAN_VTX_CAPS_H
#define LAGFX_VULKAN_VTX_CAPS_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#define LAGFX_VTXCAP_NFMT 63u   /* bits of the per-device uint64_t mask */
/* The formats the Metal -> Vulkan table (lagfx_pso_vertex_format_to_vk) and the class adaptation can produce, in a fixed order (bit i = lagfx_vtxcap_format(i)). */
VkFormat lagfx_vtxcap_format(unsigned i);
/* index of f in that list, -1 when f is not one the builder can produce */
int lagfx_vtxcap_index(VkFormat f);

/* Reads vkGetPhysicalDeviceFormatProperties for every listed format: bit i set = lagfx_vtxcap_format(i) has VERTEX_BUFFER_BIT. Pure (stores nothing). */
uint64_t lagfx_vtxcap_probe(VkPhysicalDevice phys);
/* May the builder use f on a device with this mask? A format that is not in the list is never accepted (the builder cannot produce one). valid == false = the descriptor carries no
 * probe result (hand-built descriptors, unit tests without a device): every LISTED format is accepted, as before the probe existed. */
bool lagfx_vtxcap_ok(uint64_t mask, bool valid, VkFormat f);
/* "vtxfmt[<dev>]: unsupported=[R8G8B8A8_USCALED ...] of N probed" (or "all N supported" / "not probed"), for the device log. Returns the number of unsupported formats. */
unsigned lagfx_vtxcap_describe(uint64_t mask, bool valid, const char *dev_name, char *out, size_t n);

/* counters of the UINT + shader-side conversion fallback (lagfx_pipeline_build): rewrites applied / rewrites that bailed (the pipeline was refused) / vertex inputs converted in total */
extern _Atomic uint64_t lagfx_vtxcap_uscaled_rewrites, lagfx_vtxcap_uscaled_bailouts, lagfx_vtxcap_uscaled_inputs;

/* Metal MTLVertexFormat -> Vulkan (all public formats except FloatRG11B10 / FloatRGB9E5 and the unused values). ncomp / bytes are Metal's. false = not handled. */
typedef struct { VkFormat vk; uint8_t ncomp, bytes; } lagfx_mtl_vfmt_t;
bool lagfx_mtl_vfmt_info(uint32_t mtl_format, lagfx_mtl_vfmt_t *out);
/* The SCALED format with the same values as an integer format (UINT -> USCALED, SINT -> SSCALED) for 8/16-bit 1/2/4-component formats; VK_FORMAT_UNDEFINED when there is none (32-bit, 3-component). */
VkFormat lagfx_vtxcap_scaled(VkFormat f);
/* 1 = unsigned integer format, 2 = signed integer format, 0 = anything else */
int lagfx_vtxcap_int_kind(VkFormat f);

#endif
