/*
 * libapplegfx-vulkan — ARM64 exec: serialized sampler -> VkSamplerCreateInfo. See arm64_sampler.h for the layout.
 * SPDX-License-Identifier: MIT
 */
#include "arm64_sampler.h"

#ifdef LAGFX_HAVE_VULKAN
#include "../common/le.h"
#include "vulkan/sampler_map.h"
#include <string.h>

uint32_t lagfx_a64_sampler_decode(const uint8_t *d, uint32_t n, bool have_aniso, float max_aniso, VkSamplerCreateInfo *ci) {
    return lagfx_a64_sampler_decode_ex(d, n, have_aniso, max_aniso, false, ci);
}

uint32_t lagfx_a64_sampler_decode_ex(const uint8_t *d, uint32_t n, bool have_aniso, float max_aniso, bool have_mirror_clamp, VkSamplerCreateInfo *ci) {
    return lagfx_a64_sampler_decode_smap(d, n, have_aniso, max_aniso, have_mirror_clamp, ci, NULL);
}

/* The field EXTRACTION below is the pre-existing one, unchanged (every position is INFER, see arm64_sampler.h and docs/sampler-matrix.md "ARM64 wiring"); the MAPPING of the
 * extracted values is lagfx_sampler_state_from_mtl (+ lagfx_sampler_legalize), the same code as the descriptor path, so degraded reasons are counted process-wide. Behaviour of
 * the INFER fields is deliberately the old one: the compare field is passed with allow_compare = false (reported as COMPARE_DROPPED, never enabled). */
uint32_t lagfx_a64_sampler_decode_smap(const uint8_t *d, uint32_t n, bool have_aniso, float max_aniso, bool have_mirror_clamp, VkSamplerCreateInfo *ci, uint32_t *smap_mask) {
    uint32_t flags = 0;
    uint32_t st = lagfx_le32(d + 12);
    uint32_t lo = n >= 24u ? lagfx_le32(d + 20) : 0, hi = n >= 28u ? lagfx_le32(d + 24) : 0x7f7fffffu;
    float lod_min, lod_max;
    memcpy(&lod_min, &lo, 4), memcpy(&lod_max, &hi, 4);
    uint32_t extra = 0;
    bool lod_fix = false;
    if (!(lod_min >= 0.f)) lod_min = 0.f, lod_fix = true;                        /* also NaN */
    if (!(lod_max >= lod_min)) lod_max = 32.f, lod_min = 0.f, lod_fix = true;    /* an inverted range is a guest error: the defaults */
    if (lod_max > VK_LOD_CLAMP_NONE) lod_max = VK_LOD_CLAMP_NONE;   /* the FLT_MAX default */
    /* NOTE: the address fields are extracted with `& 7` (3 bits). Bits 11 / 15 / 19 are ignored and NOT counted anywhere; if the real field is 4 bits wide (the older
     * Henge decoder used 4) a set bit there would be dropped silently. The width is unverified (INFER). */
    uint32_t mip = (st >> 24) & 3u, am[3] = { (st >> 8) & 7u, (st >> 12) & 7u, (st >> 16) & 7u }, bc = (st >> 20) & 3u, aniso = (st >> 26) & 31u, cmp = (st >> 5) & 7u;
    uint32_t fmin = st & 3u, fmag = (st >> 2) & 3u;
    bool norm = (st & 0x80000000u) != 0;
    lagfx_mtl_sampler_desc_t md = lagfx_mtl_sampler_desc_default();
    md.min_filter = fmin, md.mag_filter = fmag;
    md.mip_filter = mip == 3u ? 1u : mip;              /* 3 is outside MTLSamplerMipFilter: treated as nearest-with-LOD (compat, counted below) */
    if (mip == 3u) extra |= LAGFX_SMAP_ENUM_OUT_OF_RANGE;
    md.addr[0] = am[0], md.addr[1] = am[1], md.addr[2] = am[2];
    md.border = bc;
    md.lod_min = lod_min, md.lod_max = lod_max;
    if (lod_fix && mip && norm) extra |= LAGFX_SMAP_LOD_FIXED;
    md.lod_average = (st & 0x10u) != 0;
    md.max_aniso = aniso;
    md.compare = cmp;
    md.normalized = norm;
    lagfx_sampler_caps_t caps = { .have_aniso = have_aniso && max_aniso >= 1.f, .max_aniso = max_aniso, .have_mirror_clamp = have_mirror_clamp };
    lagfx_sampler_state_t s;
    uint32_t sm = lagfx_sampler_state_from_mtl(&md, &caps, false, &s);
    if (extra) lagfx_smap_note(extra);
    if (smap_mask) *smap_mask = sm | extra;
    *ci = (VkSamplerCreateInfo){ .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .minFilter = s.min_filter, .magFilter = s.mag_filter, .mipmapMode = s.mip_mode,
        .addressModeU = s.addr_u, .addressModeV = s.addr_v, .addressModeW = s.addr_w,
        .minLod = s.lod_min, .maxLod = s.lod_max, .borderColor = s.border, .unnormalizedCoordinates = s.unnormalized ? VK_TRUE : VK_FALSE };
    if (s.max_anisotropy > 1.f) {
        ci->anisotropyEnable = VK_TRUE, ci->maxAnisotropy = s.max_anisotropy;
        flags |= LAGFX_A64_SAMP_ANISO_APPLIED;
    }
    if (!norm) {
        flags |= LAGFX_A64_SAMP_UNNORM_APPLIED;
        mip = 0;                                                        /* no LOD at all: the clamps of a LOD sampler bind do not apply */
    }
    if (mip) flags |= LAGFX_A64_SAMP_MIPMAPPED;
    if (cmp) flags |= LAGFX_A64_SAMP_COMPARE_IGNORED;
    if (!have_mirror_clamp && (am[0] == 1u || am[1] == 1u || am[2] == 1u)) flags |= LAGFX_A64_SAMP_MIRROR_CLAMP_APPROX;
    if (st & 0x10u) flags |= LAGFX_A64_SAMP_LODAVG_IGNORED;
    if (am[0] > 5u || am[1] > 5u || am[2] > 5u) flags |= LAGFX_A64_SAMP_ADDR_UNKNOWN;   /* the mapping above is unchanged: 6 / 7 stay clamp-to-edge */
    if ((st >> 24 & 3u) == 3u) flags |= LAGFX_A64_SAMP_MIP_UNKNOWN;
    if (fmin > 1u || fmag > 1u) flags |= LAGFX_A64_SAMP_FILTER_UNKNOWN;   /* 2 or 3: not nearest / linear; mapped to linear (the closest of the two public values for a would-be bicubic code, INFER) */
    if (fmin == 2u) flags |= LAGFX_A64_SAMP_CUBIC_MIN;   /* exactly 2: the would-be bicubic code (INFER); 3 stays an unknown linear */
    if (fmag == 2u) flags |= LAGFX_A64_SAMP_CUBIC_MAG;
    return flags;
}
#endif
