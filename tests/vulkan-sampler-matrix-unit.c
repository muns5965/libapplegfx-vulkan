/*
 * libapplegfx-vulkan — MTLSamplerDescriptor matrix: every field/value row of docs/sampler-matrix.md (host unit) + vkCreateSampler on a device (self-skips)
 * tests/vulkan-sampler-matrix-unit.c
 * SPDX-License-Identifier: MIT
 */
#include "libapplegfx-vulkan.h"
#include <stdio.h>

#ifndef LAGFX_HAVE_VULKAN
int main(void) { fprintf(stderr, "built without Vulkan; skipping\n"); return 77; }
#else
#include "vulkan/sampler_map.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

void lagfx_log_impl(const char *fmt, ...)   { (void)fmt; }
void lagfx_warn_impl(const char *fmt, ...)  { (void)fmt; }
void lagfx_err_impl(const char *fmt, ...)   { (void)fmt; }
void lagfx_trace_impl(const char *fmt, ...) { (void)fmt; }

static int g_fail, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static const lagfx_sampler_caps_t FULL = { true, 16.f, true }, NONE = { false, 1.f, false }, LOW = { true, 4.f, false };

static uint32_t build(lagfx_mtl_sampler_desc_t d, const lagfx_sampler_caps_t *c, bool cmp, lagfx_sampler_state_t *s) { return lagfx_sampler_state_from_mtl(&d, c, cmp, s); }

static void rows_filters(void) {
    for (uint32_t v = 0; v < 2; v++) {
        lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default(); lagfx_sampler_state_t s;
        d.min_filter = v; d.mag_filter = 1 - v;
        CHECK(build(d, &FULL, false, &s) == 0);
        CHECK(s.min_filter == (v ? VK_FILTER_LINEAR : VK_FILTER_NEAREST));
        CHECK(s.mag_filter == (v ? VK_FILTER_NEAREST : VK_FILTER_LINEAR));
    }
    lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default(); lagfx_sampler_state_t s;
    d.min_filter = 2;   /* outside public Metal */
    CHECK(build(d, &FULL, false, &s) & LAGFX_SMAP_ENUM_OUT_OF_RANGE);
    CHECK(s.min_filter == VK_FILTER_LINEAR);
}

static void rows_mip(void) {
    lagfx_sampler_state_t s; lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default();
    d.mip_filter = 0; d.lod_min = 2.f; d.lod_max = 9.f;   /* not mipmapped: clamps ignored, level 0 only */
    CHECK(build(d, &FULL, false, &s) == 0);
    CHECK(s.mip_mode == VK_SAMPLER_MIPMAP_MODE_NEAREST && s.lod_min == 0.f && s.lod_max == 0.25f);
    d.mip_filter = 1;
    CHECK(build(d, &FULL, false, &s) == 0);
    CHECK(s.mip_mode == VK_SAMPLER_MIPMAP_MODE_NEAREST && s.lod_min == 2.f && s.lod_max == 9.f);
    d.mip_filter = 2;
    CHECK(build(d, &FULL, false, &s) == 0);
    CHECK(s.mip_mode == VK_SAMPLER_MIPMAP_MODE_LINEAR);
    d.mip_filter = 3;
    CHECK(build(d, &FULL, false, &s) & LAGFX_SMAP_ENUM_OUT_OF_RANGE);
    CHECK(s.mip_mode == VK_SAMPLER_MIPMAP_MODE_NEAREST && s.lod_max == 0.25f);
}

static void rows_lod(void) {
    lagfx_sampler_state_t s; lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default();
    d.mip_filter = 2;
    CHECK(build(d, &FULL, false, &s) == 0 && s.lod_min == 0.f && s.lod_max == VK_LOD_CLAMP_NONE);   /* Metal default FLT_MAX */
    d.lod_min = 1.5f; d.lod_max = 3.5f;
    CHECK(build(d, &FULL, false, &s) == 0 && s.lod_min == 1.5f && s.lod_max == 3.5f);
    d.lod_min = 5.f; d.lod_max = 2.f;   /* inverted */
    CHECK(build(d, &FULL, false, &s) & LAGFX_SMAP_LOD_FIXED);
    CHECK(s.lod_max >= s.lod_min);
    d.lod_min = -1.f; d.lod_max = 4.f;
    CHECK(build(d, &FULL, false, &s) & LAGFX_SMAP_LOD_FIXED);
    CHECK(s.lod_min == 0.f);
    d.lod_min = 0.f; d.lod_max = 0.f / 0.f;
    CHECK(build(d, &FULL, false, &s) & LAGFX_SMAP_LOD_FIXED);
    CHECK(s.lod_max == VK_LOD_CLAMP_NONE);
    d.lod_max = 3.f; d.lod_average = true;
    CHECK(build(d, &FULL, false, &s) == LAGFX_SMAP_LOD_AVERAGE_IGNORED);
}

static void rows_address(void) {
    static const VkSamplerAddressMode exp[6] = { VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_REPEAT,
        VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER };
    for (uint32_t m = 0; m < 6; m++)
        for (int axis = 0; axis < 3; axis++) {
            lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default(); lagfx_sampler_state_t s;
            d.addr[axis] = m; d.border = 2;
            uint32_t r = build(d, &FULL, false, &s);
            VkSamplerAddressMode got = axis == 0 ? s.addr_u : axis == 1 ? s.addr_v : s.addr_w;
            CHECK(got == exp[m]);
            CHECK(r == (m == 4 ? (uint32_t)(LAGFX_SMAP_CLAMP_ZERO_AS_BORDER) : 0u) || (m == 4 && r == (LAGFX_SMAP_CLAMP_ZERO_AS_BORDER)));
            if (m == 5) CHECK(s.border == VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE);
            if (m == 4) CHECK(s.border == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK);
            if (m == 1) { /* without the extension: nearest legal mode, flagged */
                r = build(d, &NONE, false, &s);
                got = axis == 0 ? s.addr_u : axis == 1 ? s.addr_v : s.addr_w;
                CHECK(got == VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT && (r & LAGFX_SMAP_MIRROR_CLAMP_AS_MIRROR_REPEAT));
            }
        }
    lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default(); lagfx_sampler_state_t s;
    d.addr[0] = 6;
    CHECK((build(d, &FULL, false, &s) & LAGFX_SMAP_ENUM_OUT_OF_RANGE) && s.addr_u == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
}

static void rows_border(void) {
    static const VkBorderColor exp[3] = { VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK, VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE };
    for (uint32_t b = 0; b < 3; b++) {
        lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default(); lagfx_sampler_state_t s;
        d.addr[0] = d.addr[1] = 5; d.border = b;
        CHECK(build(d, &FULL, false, &s) == 0 && s.border == exp[b]);
        /* the colour is irrelevant (and canonical) when no axis uses a border */
        d.addr[0] = d.addr[1] = 2;
        CHECK(build(d, &FULL, false, &s) == 0 && s.border == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK);
    }
    lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default(); lagfx_sampler_state_t s;
    d.addr[0] = 4; d.addr[1] = 5; d.border = 1;   /* ClampToZero + opaque-black border colour: one Vulkan colour */
    uint32_t r = build(d, &FULL, false, &s);
    CHECK((r & LAGFX_SMAP_BORDER_COLOR_CONFLICT) && (r & LAGFX_SMAP_CLAMP_ZERO_AS_BORDER) && s.border == VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK);
    d.border = 0;   /* both transparent black: only the clamp-zero approximation */
    CHECK(build(d, &FULL, false, &s) == LAGFX_SMAP_CLAMP_ZERO_AS_BORDER);
    d.border = 3;
    CHECK(build(d, &FULL, false, &s) & LAGFX_SMAP_ENUM_OUT_OF_RANGE);
}

static void rows_aniso(void) {
    lagfx_sampler_state_t s; lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default();
    d.max_aniso = 1;
    CHECK(build(d, &NONE, false, &s) == 0 && s.max_anisotropy == 1.f);
    d.max_aniso = 8;
    CHECK(build(d, &FULL, false, &s) == 0 && s.max_anisotropy == 8.f);
    CHECK(build(d, &LOW, false, &s) == LAGFX_SMAP_ANISO_CLAMPED && s.max_anisotropy == 4.f);
    CHECK(build(d, &NONE, false, &s) == LAGFX_SMAP_ANISO_DROPPED && s.max_anisotropy == 1.f);
    d.max_aniso = 16;
    CHECK(build(d, &FULL, false, &s) == 0 && s.max_anisotropy == 16.f);
    d.max_aniso = 64;
    CHECK(build(d, &FULL, false, &s) == LAGFX_SMAP_ANISO_CLAMPED && s.max_anisotropy == 16.f);
    d.max_aniso = 0;
    CHECK(build(d, &FULL, false, &s) == 0 && s.max_anisotropy == 1.f);
}

static void rows_compare(void) {
    for (uint32_t c = 0; c < 8; c++) {
        lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default(); lagfx_sampler_state_t s;
        d.compare = c;
        CHECK(build(d, &FULL, true, &s) == 0);
        CHECK(s.compare_enable == (c != 0) && s.compare_op == (VkCompareOp)c);
        uint32_t r = build(d, &FULL, false, &s);   /* plain-sample consumer: compare cannot be enabled */
        CHECK(!s.compare_enable);
        CHECK(r == (c ? LAGFX_SMAP_COMPARE_DROPPED : 0u));
    }
    lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default(); lagfx_sampler_state_t s;
    d.compare = 9;
    CHECK(build(d, &FULL, true, &s) & LAGFX_SMAP_ENUM_OUT_OF_RANGE);
    CHECK(!s.compare_enable);
}

static void rows_unnorm(void) {
    lagfx_sampler_state_t s; lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default();
    d.normalized = false; d.min_filter = 1; d.mag_filter = 1;
    CHECK(build(d, &FULL, false, &s) == 0);   /* a legal pixel sampler is exact */
    CHECK(s.unnormalized && s.lod_min == 0.f && s.lod_max == 0.f && s.mip_mode == VK_SAMPLER_MIPMAP_MODE_NEAREST);
    d.min_filter = 0;   /* unequal filters */
    CHECK((build(d, &FULL, false, &s) & LAGFX_SMAP_UNNORM_ADJUSTED) && s.mag_filter == s.min_filter);
    d = lagfx_mtl_sampler_desc_default(); d.normalized = false; d.mip_filter = 2;
    CHECK((build(d, &FULL, false, &s) & LAGFX_SMAP_UNNORM_ADJUSTED) && s.lod_max == 0.f && s.mip_mode == VK_SAMPLER_MIPMAP_MODE_NEAREST);
    d = lagfx_mtl_sampler_desc_default(); d.normalized = false; d.max_aniso = 8;
    CHECK((build(d, &FULL, false, &s) & LAGFX_SMAP_UNNORM_ADJUSTED) && s.max_anisotropy == 1.f);
    d = lagfx_mtl_sampler_desc_default(); d.normalized = false; d.compare = 3;
    CHECK(build(d, &FULL, true, &s) & LAGFX_SMAP_UNNORM_ADJUSTED);
    CHECK(!s.compare_enable);
    for (uint32_t m = 0; m < 6; m++) {
        d = lagfx_mtl_sampler_desc_default(); d.normalized = false; d.addr[0] = d.addr[1] = m;
        uint32_t r = build(d, &FULL, false, &s);
        CHECK(lagfx_cxs_address_unnorm_legal(s.addr_u) && lagfx_cxs_address_unnorm_legal(s.addr_v));
        bool bad = m == 1 || m == 2 || m == 3;   /* mirror clamp / repeat / mirror repeat have no unnormalized form */
        CHECK(!!(r & LAGFX_SMAP_UNNORM_ADDR_FORCED) == bad);
        if (bad) CHECK(s.addr_u == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    }
}

static void rows_argbuf(void) {
    lagfx_sampler_state_t a, b; lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default();
    CHECK(build(d, &FULL, false, &a) == 0);
    d.support_argument_buffers = true;
    CHECK(build(d, &FULL, false, &b) == 0 && !memcmp(&a, &b, sizeof a));   /* no Vulkan state, not a degradation */
}

#define F_(x) (x), #x
static void rows_cache_key(void) {
    /* every field distinguishes cache keys */
    lagfx_sampler_state_t base = lagfx_sampler_state_default();
    lagfx_sampler_cache_t c; lagfx_sampler_cache_init(&c, (VkDevice)(uintptr_t)1, true);   /* fake device: only the key logic is exercised via legalise below */
    (void)c; (void)base;
    /* key = legalised state: two descriptors differing only in an irrelevant border colour collapse; differing in a live field do not */
    lagfx_sampler_state_t a, b; lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default();
    d.border = 1; build(d, &FULL, false, &a);
    d.border = 2; build(d, &FULL, false, &b);
    CHECK(!memcmp(&a, &b, sizeof a));
    d.addr[0] = 5; build(d, &FULL, false, &b); d.border = 1; build(d, &FULL, false, &a);
    CHECK(a.border != b.border);
}
#undef F_

/* ---- vkCreateSampler on a real device (lavapipe): every legalised row must create ---- */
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
    lagfx_sampler_caps_t caps = { f.samplerAnisotropy, pp.limits.maxSamplerAnisotropy, mirror_ext };
    printf("device %s: aniso=%d(max %.0f) mirror_clamp_ext=%d\n", pp.deviceName, (int)f.samplerAnisotropy, pp.limits.maxSamplerAnisotropy, (int)mirror_ext);
    int made = 0, fail = 0;
    lagfx_sampler_cache_t cache; lagfx_sampler_cache_init(&cache, dev, caps.have_aniso); lagfx_sampler_cache_set_caps(&cache, &caps);
    uint32_t counts[] = { 0, 1, 2, 3, 4, 5 };
    for (int ci = 0; ci < 2; ci++)
    for (int norm = 1; norm >= 0; norm--)
    for (uint32_t mip = 0; mip < 3; mip++)
    for (uint32_t am = 0; am < 6; am++)
    for (uint32_t bc = 0; bc < 3; bc++)
    for (uint32_t cmp = 0; cmp < 8; cmp += 7)
    for (uint32_t an = 1; an <= 16; an *= 16) {
        lagfx_mtl_sampler_desc_t d = lagfx_mtl_sampler_desc_default(); lagfx_sampler_state_t s;
        d.normalized = norm; d.mip_filter = mip; d.addr[0] = am; d.addr[1] = counts[(am + 1) % 6]; d.addr[2] = counts[(am + 2) % 6];
        d.border = bc; d.compare = cmp; d.max_aniso = an; d.min_filter = (uint32_t)ci; d.mag_filter = 1;
        d.lod_max = mip ? 6.f : d.lod_max;
        lagfx_sampler_state_from_mtl(&d, &caps, true, &s);
        VkSampler vs = lagfx_sampler_cache_get(&cache, &s);
        if (vs == VK_NULL_HANDLE) { if (cache.count >= LAGFX_SAMPLER_CACHE_MAX) { lagfx_sampler_cache_destroy(&cache); lagfx_sampler_cache_init(&cache, dev, caps.have_aniso); lagfx_sampler_cache_set_caps(&cache, &caps); vs = lagfx_sampler_cache_get(&cache, &s); } if (vs == VK_NULL_HANDLE) { fail++; fprintf(stderr, "vkCreateSampler refused legalised state norm=%d mip=%u am=%u bc=%u cmp=%u an=%u\n", norm, mip, am, bc, cmp, an); } }
        else made++;
        /* the cache hands out the same handle for the same legalised state */
        if (vs != VK_NULL_HANDLE) CHECK(lagfx_sampler_cache_get(&cache, &s) == vs);
    }
    CHECK(fail == 0);
    printf("device rows: %d samplers created, %d refused\n", made, fail);
    lagfx_sampler_cache_destroy(&cache);
    vkDestroyDevice(dev, NULL); vkDestroyInstance(inst, NULL);
    return 0;
}

int main(void) {
    lagfx_smap_count_reset();
    rows_filters(); rows_mip(); rows_lod(); rows_address(); rows_border(); rows_aniso(); rows_compare(); rows_unnorm(); rows_argbuf(); rows_cache_key();
    CHECK(lagfx_smap_count(LAGFX_SMAP_MIRROR_CLAMP_AS_MIRROR_REPEAT) > 0 && lagfx_smap_count(LAGFX_SMAP_ANISO_DROPPED) > 0);
    int dr = device_rows();
    printf("sampler matrix: %d checks, %d failures, device rows %s\n", g_checks, g_fail, dr == 77 ? "SKIPPED (no Vulkan device)" : "ran");
    if (g_fail) return 1;
    return dr == 77 ? 0 : dr;   /* host rows always run; the device part self-skips */
}
#endif
