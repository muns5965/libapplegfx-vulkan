/*
 * libapplegfx-vulkan — ARM64 runtime sampler decode routed through lagfx_sampler_state_from_mtl: old-vs-new identity + newly reported / legalised behaviour
 * tests/arm64-sampler-wiring-unit.c
 * SPDX-License-Identifier: MIT
 *
 * (1) The pre-change decoder (verbatim copy below, git 7ee5391) is the oracle. For the six words captured from a real device (0x84000000 x3, 0x84000005, 0x04000000, 0x04000005)
 *     the returned flags and every VkSamplerCreateInfo field must be IDENTICAL under every device capability set. A broad sweep of synthetic words (all INFER fields) must be
 *     identical as well, except for the three documented canonicalisations (D1-D3 below). The old tests/fixtures/bundles directory does not exist in this tree: the captured words
 *     are the only real runtime-sampler oracle.
 * (2) Newly reported / legalised behaviour of the executed path: border conflict, compare dropped, anisotropy dropped / clamped, LOD repaired, counted in lagfx_smap_count.
 * (3) On a Vulkan device (lavapipe; self-skips): every decoded sampler of the sweep creates, and lagfx_sampler_cache_init_caps legalises states.
 */
#include "libapplegfx-vulkan.h"
#include <stdio.h>

#ifndef LAGFX_HAVE_VULKAN
int main(void) { fprintf(stderr, "built without Vulkan; skipping\n"); return 77; }
#else
#include "protocol/arm64_sampler.h"
#include "vulkan/sampler_map.h"
#include "common/le.h"
#include <stdlib.h>
#include <string.h>

void lagfx_log_impl(const char *fmt, ...)   { (void)fmt; }
void lagfx_warn_impl(const char *fmt, ...)  { (void)fmt; }
void lagfx_err_impl(const char *fmt, ...)   { (void)fmt; }
void lagfx_trace_impl(const char *fmt, ...) { (void)fmt; }

static int g_fail, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

/* ---- the pre-change decoder, verbatim (only renamed) ---- */
static VkSamplerAddressMode old_vk_addr(uint32_t m, bool mirror_clamp) {
    switch (m) {
    case 2: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case 1: return mirror_clamp ? VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case 3: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case 4: case 5: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
}

static uint32_t old_decode_ex(const uint8_t *d, uint32_t n, bool have_aniso, float max_aniso, bool have_mirror_clamp, VkSamplerCreateInfo *ci) {
    uint32_t flags = 0;
    uint32_t st = lagfx_le32(d + 12);
    uint32_t lo = n >= 24u ? lagfx_le32(d + 20) : 0, hi = n >= 28u ? lagfx_le32(d + 24) : 0x7f7fffffu;
    float lod_min, lod_max;
    memcpy(&lod_min, &lo, 4), memcpy(&lod_max, &hi, 4);
    if (!(lod_min >= 0.f)) lod_min = 0.f;                        /* also NaN */
    if (!(lod_max >= lod_min)) lod_max = 32.f, lod_min = 0.f;    /* an inverted range is a guest error: the defaults */
    if (lod_max > VK_LOD_CLAMP_NONE) lod_max = VK_LOD_CLAMP_NONE;   /* the FLT_MAX default */
    /* NOTE: the address fields are extracted with `& 7` (3 bits). Bits 11 / 15 / 19 are ignored and NOT counted anywhere; if the real field is 4 bits wide (the older
     * Henge decoder used 4) a set bit there would be dropped silently. The width is unverified (INFER). */
    uint32_t mip = (st >> 24) & 3u, am[3] = { (st >> 8) & 7u, (st >> 12) & 7u, (st >> 16) & 7u }, bc = (st >> 20) & 3u, aniso = (st >> 26) & 31u, cmp = (st >> 5) & 7u;
    uint32_t fmin = st & 3u, fmag = (st >> 2) & 3u;
    bool border = am[0] == 5u || am[1] == 5u || am[2] == 5u;
    *ci = (VkSamplerCreateInfo){ .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .minFilter = fmin ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, .magFilter = fmag ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,   /* 2-bit fields [1:0] / [3:2] (INFER, as Henge's decoder): 0 nearest, 1 linear, 2 / 3 outside MTLSamplerMinMagFilter -> LINEAR, counted */
        .mipmapMode = mip == 2u ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = old_vk_addr(am[0], have_mirror_clamp), .addressModeV = old_vk_addr(am[1], have_mirror_clamp), .addressModeW = old_vk_addr(am[2], have_mirror_clamp),
        .minLod = mip ? lod_min : 0.f, .maxLod = mip ? lod_max : 0.25f,
        .borderColor = !border ? VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK : bc == 2u ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : bc == 1u ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK };
    if (have_aniso && aniso > 1u && max_aniso >= 1.f) {
        ci->anisotropyEnable = VK_TRUE, ci->maxAnisotropy = (float)aniso < max_aniso ? (float)aniso : max_aniso;
        flags |= LAGFX_A64_SAMP_ANISO_APPLIED;
    }
    if (!(st & 0x80000000u)) {   /* unnormalized coordinates (seen on a real device: two of the six samplers of a capture): Vulkan's restrictions are applied to the state */
        ci->unnormalizedCoordinates = VK_TRUE;
        ci->magFilter = ci->minFilter;                                  /* the two filters must be equal (the minification one is kept: INFER, real device samplers had equal filters) */
        ci->mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, ci->minLod = ci->maxLod = 0.f;
        if (ci->addressModeU != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER) ci->addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;   /* only the clamping modes exist (Vulkan: U and V must be edge or border) */
        if (ci->addressModeV != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER) ci->addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci->addressModeW = ci->addressModeU;                            /* unnormalized images are 1D / 2D: R is unused; keep it a legal value */
        ci->anisotropyEnable = VK_FALSE, ci->maxAnisotropy = 0.f;
        flags &= ~LAGFX_A64_SAMP_ANISO_APPLIED;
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

static void samp(uint8_t *b, uint32_t state, float lo, float hi) {
    memset(b, 0, 36);
    b[0] = 3; b[4] = 36; memcpy(b + 12, &state, 4); memcpy(b + 20, &lo, 4); memcpy(b + 24, &hi, 4);
}

/* field-wise comparison (the structs have padding). Returns 0 equal, else a bit mask of the differing groups. */
static unsigned diff_ci(const VkSamplerCreateInfo *a, const VkSamplerCreateInfo *b) {
    unsigned m = 0;
    if (a->minFilter != b->minFilter || a->magFilter != b->magFilter || a->mipmapMode != b->mipmapMode) m |= 1;
    if (a->addressModeU != b->addressModeU || a->addressModeV != b->addressModeV || a->addressModeW != b->addressModeW) m |= 2;
    if (a->minLod != b->minLod || a->maxLod != b->maxLod) m |= 4;
    if (a->borderColor != b->borderColor) m |= 8;
    if (a->anisotropyEnable != b->anisotropyEnable || a->maxAnisotropy != b->maxAnisotropy) m |= 16;
    if (a->compareEnable != b->compareEnable || a->compareOp != b->compareOp || a->unnormalizedCoordinates != b->unnormalizedCoordinates || a->mipLodBias != b->mipLodBias) m |= 32;
    return m;
}

typedef struct { bool aniso; float max; bool mirror; } dev_t_;
static const dev_t_ DEVS[] = { { false, 0.f, false }, { true, 16.f, false }, { true, 16.f, true }, { true, 4.f, true }, { true, 0.5f, false }, { true, 32.f, true } };

static void captured(void) {
    static const uint32_t W[] = { 0x84000000u, 0x84000005u, 0x04000000u, 0x04000005u };
    static const float LO[] = { 0.f, 0.f, 0.f, 0.25f }, HI[] = { 3.4028235e38f, 1e30f, 6.5f, 5.f };
    for (unsigned w = 0; w < 4; w++) for (unsigned l = 0; l < 4; l++) for (unsigned dv = 0; dv < sizeof DEVS / sizeof *DEVS; dv++) for (unsigned len = 20; len <= 36; len += 4) {
        uint8_t b[36]; samp(b, W[w], LO[l], HI[l]);
        VkSamplerCreateInfo o, n; uint32_t fo = old_decode_ex(b, len, DEVS[dv].aniso, DEVS[dv].max, DEVS[dv].mirror, &o), fn = lagfx_a64_sampler_decode_ex(b, len, DEVS[dv].aniso, DEVS[dv].max, DEVS[dv].mirror, &n);
        CHECK(fo == fn);
        CHECK(diff_ci(&o, &n) == 0);
    }
}

static uint64_t g_rng = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (uint32_t)(g_rng >> 16); }

static bool border_used(const VkSamplerCreateInfo *c) {
    return c->addressModeU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER || c->addressModeV == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER || c->addressModeW == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
}

static long g_d1, g_d2, g_d3;
static void sweep(void) {
    static const float LOS[] = { 0.f, 0.25f, 1.f, -1.f, 5.f, 2000.f }, HIS[] = { 3.4028235e38f, 6.5f, 1e30f, 2.f, 0.f, 5000.f };
    for (long it = 0; it < 400000; it++) {
        uint32_t st = rnd() ^ rnd() << 16;
        if (it & 1) st = (st & ~0x3000000u) | (rnd() % 3u) << 24;            /* bias to the public mip values */
        if (it & 2) st = (st & ~0x0f0fu) | (rnd() & 1u) | (rnd() & 1u) << 2;  /* bias to public filters */
        if (it & 4) st = (st & ~0x777700u) | ((rnd() % 6u) << 8 | (rnd() % 6u) << 12 | (rnd() % 6u) << 16 | (rnd() % 3u) << 20);   /* public address / border */
        uint8_t b[36]; samp(b, st, LOS[rnd() % 6u], HIS[rnd() % 6u]);
        unsigned len = (rnd() & 7u) == 0 ? 20u : (rnd() & 7u) == 0 ? 24u : 36u;
        const dev_t_ *dv = &DEVS[rnd() % (sizeof DEVS / sizeof *DEVS)];
        VkSamplerCreateInfo o, n; uint32_t fo = old_decode_ex(b, len, dv->aniso, dv->max, dv->mirror, &o), fn = lagfx_a64_sampler_decode_ex(b, len, dv->aniso, dv->max, dv->mirror, &n);
        CHECK(fo == fn);
        unsigned d = diff_ci(&o, &n);
        if (!d) continue;
        /* D1: border colour that no axis uses (the old code kept it when the border axis was turned into clamp-to-edge by the unnormalized rules): canonical transparent black now. */
        if ((d & 8) && !border_used(&n) && n.borderColor == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK) { g_d1++; d &= ~8u; }
        /* D2: anisotropy field above 16 with a device limit above 16: Metal's range is 1..16, now clamped to 16. */
        if ((d & 16) && n.maxAnisotropy == 16.f && o.maxAnisotropy > 16.f) { g_d2++; d &= ~16u; }
        /* D3: an inverted min/max LOD after clamping to VK_LOD_CLAMP_NONE (old: minLod > maxLod, invalid Vulkan): now maxLod = minLod. */
        if ((d & 4) && o.minLod > o.maxLod && n.minLod == n.maxLod) { g_d3++; d &= ~4u; }
        if (d) { fprintf(stderr, "old/new differ: state 0x%08x d=%u len=%u dev(aniso=%d max=%g mirror=%d)\n", st, d, len, dv->aniso, dv->max, dv->mirror); CHECK(0); }
    }
}

static const uint32_t M = 0;
static uint32_t dec(uint32_t st, float lo, float hi, bool an, float mx, bool mir, VkSamplerCreateInfo *ci) {
    uint8_t b[36]; samp(b, st, lo, hi); uint32_t m = M; lagfx_a64_sampler_decode_smap(b, 36, an, mx, mir, ci, &m); return m;
}

static void reported(void) {
    VkSamplerCreateInfo ci; uint32_t m;
    const uint32_t N = 0x80000000u;
    lagfx_smap_count_reset();
    /* border conflict: S = clamp to zero (4), T = clamp to border colour (5), colour opaque white (2): one border colour per sampler, the descriptor colour wins, now reported */
    m = dec(N | 4u << 8 | 5u << 12 | 2u << 20, 0, 1e30f, false, 0, false, &ci);
    CHECK((m & LAGFX_SMAP_BORDER_COLOR_CONFLICT) && (m & LAGFX_SMAP_CLAMP_ZERO_AS_BORDER));
    CHECK(ci.borderColor == VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE && ci.addressModeU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER);
    CHECK(lagfx_smap_count(LAGFX_SMAP_BORDER_COLOR_CONFLICT) == 1);
    /* clamp to zero alone: transparent black, reported as the approximation */
    m = dec(N | 4u << 8 | 2u << 20, 0, 1e30f, false, 0, false, &ci);
    CHECK((m & LAGFX_SMAP_CLAMP_ZERO_AS_BORDER) && !(m & LAGFX_SMAP_BORDER_COLOR_CONFLICT) && ci.borderColor == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK);
    /* compare function (INFER field [7:5]): NOT enabled, reported as dropped */
    m = dec(N | 3u << 5, 0, 1e30f, false, 0, false, &ci);
    CHECK((m & LAGFX_SMAP_COMPARE_DROPPED) && !ci.compareEnable && lagfx_smap_count(LAGFX_SMAP_COMPARE_DROPPED) == 1);
    /* anisotropy: dropped without the feature, clamped to the device limit, exact otherwise */
    m = dec(N | 9u << 26, 0, 1e30f, false, 0, false, &ci);
    CHECK((m & LAGFX_SMAP_ANISO_DROPPED) && !ci.anisotropyEnable);
    m = dec(N | 9u << 26, 0, 1e30f, true, 4.f, false, &ci);
    CHECK((m & LAGFX_SMAP_ANISO_CLAMPED) && ci.anisotropyEnable && ci.maxAnisotropy == 4.f);
    m = dec(N | 9u << 26, 0, 1e30f, true, 16.f, false, &ci);
    CHECK(!(m & (LAGFX_SMAP_ANISO_CLAMPED | LAGFX_SMAP_ANISO_DROPPED)) && ci.maxAnisotropy == 9.f);
    CHECK(lagfx_smap_count(LAGFX_SMAP_ANISO_DROPPED) == 1 && lagfx_smap_count(LAGFX_SMAP_ANISO_CLAMPED) == 1);
    /* mirror clamp to edge: exact with the capability, degraded without */
    m = dec(N | 1u << 8, 0, 1e30f, false, 0, true, &ci);
    CHECK(!(m & LAGFX_SMAP_MIRROR_CLAMP_AS_MIRROR_REPEAT) && ci.addressModeU == VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE);
    m = dec(N | 1u << 8, 0, 1e30f, false, 0, false, &ci);
    CHECK((m & LAGFX_SMAP_MIRROR_CLAMP_AS_MIRROR_REPEAT) && ci.addressModeU == VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT);
    /* LOD repair (mip mapped): inverted range -> the old defaults, reported */
    m = dec(N | 2u << 24, 5.f, 2.f, false, 0, false, &ci);
    CHECK((m & LAGFX_SMAP_LOD_FIXED) && ci.minLod == 0.f && ci.maxLod == 32.f);
    /* mip field 3 (outside the public enum): nearest-with-LOD as before, reported out of range */
    m = dec(N | 3u << 24, 1.f, 4.f, false, 0, false, &ci);
    CHECK((m & LAGFX_SMAP_ENUM_OUT_OF_RANGE) && ci.mipmapMode == VK_SAMPLER_MIPMAP_MODE_NEAREST && ci.minLod == 1.f && ci.maxLod == 4.f);
    /* unnormalized (captured 0x04000005): the Vulkan rules, reported */
    m = dec(0x04000005u | 1u << 24 | 2u << 8, 0, 6.f, true, 16.f, false, &ci);
    CHECK((m & LAGFX_SMAP_UNNORM_ADJUSTED) && (m & LAGFX_SMAP_UNNORM_ADDR_FORCED) && ci.unnormalizedCoordinates && ci.addressModeU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE && ci.maxLod == 0.f);
    /* no state of any word enables comparison on the executed path (INFER field) */
    for (uint32_t cmp = 0; cmp < 8; cmp++) { dec(N | cmp << 5, 0, 1e30f, true, 16.f, true, &ci); CHECK(!ci.compareEnable); }
}

#include <vulkan/vulkan.h>
static int device_rows(void) {
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    VkInstance inst;
    if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) return 77;
    uint32_t n = 1; VkPhysicalDevice pd;
    if ((vkEnumeratePhysicalDevices(inst, &n, &pd) != VK_SUCCESS && n == 0) || n == 0) { vkDestroyInstance(inst, NULL); return 77; }
    VkPhysicalDeviceFeatures f; vkGetPhysicalDeviceFeatures(pd, &f);
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp);
    uint32_t en = 0; vkEnumerateDeviceExtensionProperties(pd, NULL, &en, NULL);
    VkExtensionProperties *ep = calloc(en ? en : 1, sizeof *ep); vkEnumerateDeviceExtensionProperties(pd, NULL, &en, ep);
    bool mirror_ext = false;
    for (uint32_t i = 0; i < en; i++) if (!strcmp(ep[i].extensionName, "VK_KHR_sampler_mirror_clamp_to_edge")) mirror_ext = true;
    free(ep);
    const char *exts[1] = { "VK_KHR_sampler_mirror_clamp_to_edge" };
    float pr = 1.f;
    VkDeviceQueueCreateInfo q = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pr };
    VkPhysicalDeviceFeatures en_f = { .samplerAnisotropy = f.samplerAnisotropy };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &q, .pEnabledFeatures = &en_f,
        .enabledExtensionCount = mirror_ext ? 1u : 0u, .ppEnabledExtensionNames = exts };
    VkDevice dev;
    if (vkCreateDevice(pd, &dci, NULL, &dev) != VK_SUCCESS) { vkDestroyInstance(inst, NULL); return 77; }
    printf("device %s: aniso=%d(max %.0f) mirror_clamp_ext=%d\n", pp.deviceName, (int)f.samplerAnisotropy, pp.limits.maxSamplerAnisotropy, (int)mirror_ext);
    int made = 0, refused = 0;
    for (long it = 0; it < 3000; it++) {
        uint32_t st = rnd() ^ rnd() << 16;
        st = (st & ~0x3000000u) | (rnd() % 3u) << 24;
        st = (st & ~0x777700u) | ((rnd() % 6u) << 8 | (rnd() % 6u) << 12 | (rnd() % 6u) << 16 | (rnd() % 3u) << 20);
        st = (st & ~0x0fu) | (rnd() & 1u) | (rnd() & 1u) << 2;
        uint8_t b[36]; samp(b, st, 0.f, (it & 1) ? 6.f : 3.4028235e38f);
        VkSamplerCreateInfo ci; lagfx_a64_sampler_decode_ex(b, 36, f.samplerAnisotropy, pp.limits.maxSamplerAnisotropy, mirror_ext, &ci);
        if (ci.anisotropyEnable) CHECK(ci.maxAnisotropy <= pp.limits.maxSamplerAnisotropy && ci.maxAnisotropy <= 16.f);
        VkSampler s;
        if (vkCreateSampler(dev, &ci, NULL, &s) == VK_SUCCESS) { made++; vkDestroySampler(dev, s, NULL); } else { refused++; fprintf(stderr, "vkCreateSampler refused decoded state 0x%08x\n", st); }
    }
    CHECK(refused == 0);
    printf("device rows: %d decoded samplers created, %d refused\n", made, refused);
    /* the cache initialised with the device caps legalises every state (the old plain init did not) */
    lagfx_sampler_cache_t c; lagfx_sampler_cache_init_caps(&c, dev, f.samplerAnisotropy, pp.limits.maxSamplerAnisotropy, mirror_ext);
    lagfx_sampler_state_t s = lagfx_sampler_state_default();
    s.max_anisotropy = 64.f; s.addr_u = VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE; s.lod_min = 4.f; s.lod_max = 1.f;
    lagfx_smap_count_reset();
    VkSampler v = lagfx_sampler_cache_get(&c, &s);
    CHECK(v != VK_NULL_HANDLE && c.count == 1);
    CHECK(c.state[0].lod_max >= c.state[0].lod_min && c.state[0].max_anisotropy <= 16.f);
    CHECK(f.samplerAnisotropy ? lagfx_smap_count(LAGFX_SMAP_ANISO_CLAMPED) == 1 : lagfx_smap_count(LAGFX_SMAP_ANISO_DROPPED) == 1);
    CHECK(lagfx_smap_count(LAGFX_SMAP_LOD_FIXED) == 1);
    if (!mirror_ext) CHECK(c.state[0].addr_u == VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT);
    lagfx_sampler_cache_destroy(&c);
    vkDestroyDevice(dev, NULL); vkDestroyInstance(inst, NULL);
    return 0;
}

int main(void) {
    captured(); sweep(); reported();
    printf("old-vs-new sweep: documented canonicalisations D1=%ld D2=%ld D3=%ld\n", g_d1, g_d2, g_d3);
    int dr = device_rows();
    printf("arm64 sampler wiring: %d checks, %d failures, device rows %s\n", g_checks, g_fail, dr == 77 ? "SKIPPED (no Vulkan device)" : "ran");
    if (g_fail) return 1;
    return dr == 77 ? 0 : dr;
}
#endif
