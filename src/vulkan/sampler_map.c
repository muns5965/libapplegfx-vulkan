/*
 * libapplegfx-vulkan — MTLSamplerDescriptor -> Vulkan sampler mapping and legalisation. See sampler_map.h and docs/sampler-matrix.md.
 * SPDX-License-Identifier: MIT
 */
#include "vulkan/sampler_map.h"
#include "common/log.h"

#ifdef LAGFX_HAVE_VULKAN
#include <math.h>
#include <string.h>

static uint64_t g_cnt[LAGFX_SMAP_REASONS];
static uint32_t g_logged;
static const char *const k_names[LAGFX_SMAP_REASONS] = {
    "mirror_clamp_to_edge->mirrored_repeat", "clamp_to_zero->border(transparent black)", "border_colour_conflict(descriptor colour wins)", "lodAverage_ignored",
    "compare_dropped", "anisotropy_dropped(no samplerAnisotropy)", "anisotropy_clamped", "unnormalized_adjusted", "unnormalized_addr->clamp_to_edge",
    "enum_out_of_range->default", "lod_clamps_repaired", "bicubic->linear" };

void lagfx_smap_note(uint32_t mask) {
    for (uint32_t i = 0; i < LAGFX_SMAP_REASONS; i++) {
        if (!(mask & (1u << i))) continue;
        __atomic_fetch_add(&g_cnt[i], 1, __ATOMIC_RELAXED);
        if (!(__atomic_fetch_or(&g_logged, 1u << i, __ATOMIC_RELAXED) & (1u << i)))
            LAGFX_WARN("sampler degraded: %s (counted; logged once per reason)", k_names[i]);
    }
}
uint64_t lagfx_smap_count(uint32_t bit) {
    for (uint32_t i = 0; i < LAGFX_SMAP_REASONS; i++) if (bit == (1u << i)) return __atomic_load_n(&g_cnt[i], __ATOMIC_RELAXED);
    return 0;
}
void lagfx_smap_count_reset(void) { memset(g_cnt, 0, sizeof g_cnt); __atomic_store_n(&g_logged, 0, __ATOMIC_RELAXED); }

lagfx_mtl_sampler_desc_t lagfx_mtl_sampler_desc_default(void) {
    lagfx_mtl_sampler_desc_t d; memset(&d, 0, sizeof d);
    d.lod_max = 3.402823466e+38f; d.max_aniso = 1; d.normalized = true;
    return d;
}

bool lagfx_smap_filter(uint32_t v, VkFilter *o) { *o = v == 0u ? VK_FILTER_NEAREST : VK_FILTER_LINEAR; return v <= 1u; }
bool lagfx_smap_mip(uint32_t v, VkSamplerMipmapMode *o, bool *mipmapped) {
    *o = v == 2u ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    if (mipmapped) *mipmapped = v == 1u || v == 2u;
    return v <= 2u;
}
bool lagfx_smap_border(uint32_t v, VkBorderColor *o) {
    *o = v == 1u ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK : v == 2u ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    return v <= 2u;
}
bool lagfx_smap_compare(uint32_t v, VkCompareOp *o) { *o = v <= 7u ? (VkCompareOp)v : VK_COMPARE_OP_NEVER; return v <= 7u; }
bool lagfx_smap_address(uint32_t v, VkSamplerAddressMode *o, bool *cz, bool *cb) {
    if (cz) *cz = false;
    if (cb) *cb = false;
    switch (v) {
    case 0: *o = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; return true;
    case 1: *o = VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE; return true;
    case 2: *o = VK_SAMPLER_ADDRESS_MODE_REPEAT; return true;
    case 3: *o = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; return true;
    case 4: *o = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER; if (cz) *cz = true; return true;
    case 5: *o = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER; if (cb) *cb = true; return true;
    default: *o = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; return false;
    }
}

static bool uses_border(const lagfx_sampler_state_t *s) {
    return s->addr_u == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER || s->addr_v == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER || s->addr_w == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
}

uint32_t lagfx_sampler_legalize(lagfx_sampler_state_t *s, const lagfx_sampler_caps_t *caps) {
    uint32_t m = 0;
    VkSamplerAddressMode *a[3] = { &s->addr_u, &s->addr_v, &s->addr_w };
    if (!caps || !caps->have_mirror_clamp)
        for (int i = 0; i < 3; i++) if (*a[i] == VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE) *a[i] = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, m |= LAGFX_SMAP_MIRROR_CLAMP_AS_MIRROR_REPEAT;
    /* LOD clamps */
    if (!(s->lod_min >= 0.f)) s->lod_min = 0.f, m |= LAGFX_SMAP_LOD_FIXED;   /* NaN / negative */
    if (!(s->lod_max == s->lod_max)) s->lod_max = VK_LOD_CLAMP_NONE, m |= LAGFX_SMAP_LOD_FIXED;
    if (s->lod_max >= 1000.f) s->lod_max = VK_LOD_CLAMP_NONE;
    if (s->lod_max < s->lod_min) s->lod_max = s->lod_min, m |= LAGFX_SMAP_LOD_FIXED;
    /* anisotropy */
    if (!(s->max_anisotropy >= 1.f)) s->max_anisotropy = 1.f;
    if (s->max_anisotropy > 1.f) {
        if (!caps || !caps->have_aniso) s->max_anisotropy = 1.f, m |= LAGFX_SMAP_ANISO_DROPPED;
        else {
            float lim = caps->max_aniso >= 1.f && caps->max_aniso < 16.f ? caps->max_aniso : 16.f;
            if (s->max_anisotropy > lim) s->max_anisotropy = lim, m |= LAGFX_SMAP_ANISO_CLAMPED;
        }
    }
    if (s->unnormalized) {
        /* Vulkan: unnormalizedCoordinates needs equal filters, NEAREST mip mode, minLod = maxLod = 0, edge / border on U and V, no anisotropy, no compare. */
        bool adj = false;
        if (s->mag_filter != s->min_filter) s->mag_filter = s->min_filter, adj = true;   /* the minification filter is kept */
        if (s->mip_mode != VK_SAMPLER_MIPMAP_MODE_NEAREST || s->lod_min != 0.f || s->lod_max != 0.f) s->mip_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST, s->lod_min = s->lod_max = 0.f, adj = true;
        if (s->max_anisotropy > 1.f) s->max_anisotropy = 1.f, adj = true, m &= ~(uint32_t)LAGFX_SMAP_ANISO_CLAMPED;
        if (s->compare_enable) s->compare_enable = false, s->compare_op = VK_COMPARE_OP_NEVER, adj = true;
        for (int i = 0; i < 2; i++)
            if (!lagfx_cxs_address_unnorm_legal(*a[i])) *a[i] = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, m |= LAGFX_SMAP_UNNORM_ADDR_FORCED;
        if (s->addr_w != s->addr_u) s->addr_w = s->addr_u;   /* unnormalized images are 1D / 2D: R unused, keep a legal value */
        if (adj) m |= LAGFX_SMAP_UNNORM_ADJUSTED;
    }
    if (!s->compare_enable) s->compare_op = VK_COMPARE_OP_NEVER;
    if (!uses_border(s)) s->border = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;   /* irrelevant -> canonical (cache key) */
    return m;
}

uint32_t lagfx_sampler_state_from_mtl(const lagfx_mtl_sampler_desc_t *d, const lagfx_sampler_caps_t *caps, bool allow_compare, lagfx_sampler_state_t *out) {
    lagfx_sampler_state_t s = lagfx_sampler_state_default();
    uint32_t m = 0;
    bool oor = false, mipd = false, any_zero = false, any_bc = false;
    VkSamplerMipmapMode mm; VkFilter f; VkBorderColor bc; VkCompareOp co;
    oor |= !lagfx_smap_filter(d->min_filter, &f), s.min_filter = f;
    oor |= !lagfx_smap_filter(d->mag_filter, &f), s.mag_filter = f;
    oor |= !lagfx_smap_mip(d->mip_filter, &mm, &mipd), s.mip_mode = mm;
    VkSamplerAddressMode *a[3] = { &s.addr_u, &s.addr_v, &s.addr_w };
    for (int i = 0; i < 3; i++) {
        bool cz, cb;
        oor |= !lagfx_smap_address(d->addr[i], a[i], &cz, &cb);
        any_zero |= cz, any_bc |= cb;
    }
    oor |= !lagfx_smap_border(d->border, &bc);
    if (any_zero) m |= LAGFX_SMAP_CLAMP_ZERO_AS_BORDER;
    s.border = any_bc ? bc : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    if (any_bc && any_zero && bc != VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK) m |= LAGFX_SMAP_BORDER_COLOR_CONFLICT;
    float lo = d->lod_min, hi = d->lod_max;
    if (mipd) {
        s.lod_min = lo, s.lod_max = hi;
    } else {
        /* not mip mapped: level 0 only. maxLod 0.25 (not 0) so the minification filter still applies for minified lookups (the runtime-sampler convention). */
        s.lod_min = 0.f, s.lod_max = d->normalized ? 0.25f : 0.f;
    }
    if (d->lod_average) m |= LAGFX_SMAP_LOD_AVERAGE_IGNORED;
    s.max_anisotropy = d->max_aniso >= 1u ? (float)d->max_aniso : 1.f;
    oor |= !lagfx_smap_compare(d->compare, &co);
    if (d->compare != 0u && d->compare <= 7u) {
        if (allow_compare) s.compare_enable = true, s.compare_op = co;
        else m |= LAGFX_SMAP_COMPARE_DROPPED;
    }
    s.unnormalized = !d->normalized;
    if (oor) m |= LAGFX_SMAP_ENUM_OUT_OF_RANGE;
    m |= lagfx_sampler_legalize(&s, caps);
    lagfx_smap_note(m);
    *out = s;
    return m;
}
#endif
