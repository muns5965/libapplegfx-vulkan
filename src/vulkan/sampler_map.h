/*
 * libapplegfx-vulkan — complete MTLSamplerDescriptor -> Vulkan sampler mapping, device-capability legalisation, degraded flags
 * src/vulkan/sampler_map.h
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * Internal header. Pure (no Vulkan calls): host-testable. The per-field table with device requirements and fallbacks is docs/sampler-matrix.md.
 * Every approximation is reported in the returned LAGFX_SMAP_* mask (and counted, logged once per reason) so a degraded sampler is never silent.
 */
#ifndef LIBAPPLEGFX_VULKAN_SAMPLER_MAP_H
#define LIBAPPLEGFX_VULKAN_SAMPLER_MAP_H

#include <stdbool.h>
#include <stdint.h>

#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/sampler_cache.h"

/* Degraded reasons (bit mask). 0 = exact. */
enum {
    LAGFX_SMAP_MIRROR_CLAMP_AS_MIRROR_REPEAT = 1u << 0,  /* MirrorClampToEdge without samplerMirrorClampToEdge / VK_KHR_sampler_mirror_clamp_to_edge */
    LAGFX_SMAP_CLAMP_ZERO_AS_BORDER          = 1u << 1,  /* ClampToZero -> CLAMP_TO_BORDER transparent black (Metal: opaque zero for alpha-less formats: not reproducible) */
    LAGFX_SMAP_BORDER_COLOR_CONFLICT         = 1u << 2,  /* ClampToZero on one axis + opaque border colour on another: Vulkan has ONE border colour per sampler; the descriptor colour wins */
    LAGFX_SMAP_LOD_AVERAGE_IGNORED           = 1u << 3,  /* lodAverage has no Vulkan equivalent */
    LAGFX_SMAP_COMPARE_DROPPED               = 1u << 4,  /* compareFunction != never but comparison sampling not enabled by the caller (plain sample of a compare sampler is invalid) */
    LAGFX_SMAP_ANISO_DROPPED                 = 1u << 5,  /* maxAnisotropy > 1 but the device lacks samplerAnisotropy */
    LAGFX_SMAP_ANISO_CLAMPED                 = 1u << 6,  /* maxAnisotropy above the device limit (or above 16) */
    LAGFX_SMAP_UNNORM_ADJUSTED               = 1u << 7,  /* normalizedCoordinates=false: mips / anisotropy / compare removed, filters equalised (Vulkan unnormalized rules) */
    LAGFX_SMAP_UNNORM_ADDR_FORCED            = 1u << 8,  /* unnormalized + repeat / mirror mode on S or T -> CLAMP_TO_EDGE (only edge / border exist) */
    LAGFX_SMAP_ENUM_OUT_OF_RANGE             = 1u << 9,  /* a field value outside the public Metal enum: a documented default was used */
    LAGFX_SMAP_LOD_FIXED                     = 1u << 10, /* NaN / negative / inverted LOD clamps repaired */
    LAGFX_SMAP_BICUBIC_AS_LINEAR             = 1u << 11, /* reserved: a filter code 2 (not public Metal) */
    LAGFX_SMAP_REASONS                       = 12u
};


/* Metal descriptor, field by field (numeric values are the public MTL enums).
 * address: 0 ClampToEdge 1 MirrorClampToEdge 2 Repeat 3 MirrorRepeat 4 ClampToZero 5 ClampToBorderColor
 * border: 0 TransparentBlack 1 OpaqueBlack 2 OpaqueWhite; min/mag filter: 0 nearest 1 linear; mip filter: 0 NotMipmapped 1 nearest 2 linear
 * compare: MTLCompareFunction 0..7 (never, less, equal, lessEqual, greater, notEqual, greaterEqual, always) = VkCompareOp numbering */
typedef struct {
    uint32_t min_filter, mag_filter, mip_filter;
    uint32_t addr[3];                  /* s, t, r */
    uint32_t border;
    float    lod_min, lod_max;         /* Metal defaults 0 / FLT_MAX */
    bool     lod_average;
    uint32_t max_aniso;                /* 1..16 */
    uint32_t compare;
    bool     normalized;
    bool     support_argument_buffers; /* no Vulkan state: descriptors are always bindable; ignored (not a degradation) */
} lagfx_mtl_sampler_desc_t;

lagfx_mtl_sampler_desc_t lagfx_mtl_sampler_desc_default(void);   /* Metal defaults */

/* Exact mappers of the public enums. Return false for an out-of-range value (the output is then the documented default). */
bool lagfx_smap_filter(uint32_t v, VkFilter *out);
bool lagfx_smap_mip(uint32_t v, VkSamplerMipmapMode *out, bool *mipmapped);
bool lagfx_smap_border(uint32_t v, VkBorderColor *out);
bool lagfx_smap_compare(uint32_t v, VkCompareOp *out);
/* Address modes. *colour_zero = ClampToZero, *colour_explicit = ClampToBorderColor. Out of range -> false + CLAMP_TO_EDGE. */
bool lagfx_smap_address(uint32_t v, VkSamplerAddressMode *out, bool *clamp_zero, bool *border_colour);

/* Descriptor -> state. `allow_compare`: the consumer samples with depth-compare instructions, so compareEnable may be set (otherwise dropped + flagged).
 * Returns the degraded mask; also counts + logs it. The state is already legalised for `caps`. */
uint32_t lagfx_sampler_state_from_mtl(const lagfx_mtl_sampler_desc_t *d, const lagfx_sampler_caps_t *caps, bool allow_compare, lagfx_sampler_state_t *out);

/* Make any state legal on the device (idempotent): mirror-clamp, anisotropy, unnormalized rules, border/LOD canonical form. Returns the degraded mask (not counted). */
uint32_t lagfx_sampler_legalize(lagfx_sampler_state_t *s, const lagfx_sampler_caps_t *caps);

/* Count + log (once per reason) a degraded mask. lagfx_sampler_state_from_mtl and the cache call this. */
void lagfx_smap_note(uint32_t mask);
uint64_t lagfx_smap_count(uint32_t reason_bit);   /* process-wide builds that had this reason (tests / diag) */
void lagfx_smap_count_reset(void);

#endif
#endif
