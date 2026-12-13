/* Standalone Vulkan sampling / border-colour probe (no lagfx code in variant A). Runs the same 5 formats x {nearest, linear} x 4 address setups x 20 sample points as
 * tests/metal-ref-sampling-lavapipe.c on whichever Vulkan driver the loader gives it (Android GPU, lavapipe, ...) and writes the results in the layout of
 * tests/fixtures/metal-ref/a17pro-ipados27.3/stage3/t3sample/<id>.bin (raw little-endian float32 RGBA, 15 points for *-outside, 5 for *-inside), plus driver identity,
 * supported/enabled extensions and a per-case table, so that tests/android-probe/compare3.py can diff Apple vs lavapipe vs the device.
 *
 * Build, host:    cc -std=gnu11 -O2 -Wall -o sampling_probe tests/android-probe/sampling_probe.c -ldl -lm      (needs only the Vulkan headers; libvulkan is dlopen()ed)
 * Build, Android: $NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang -std=gnu11 -O2 -pie -o sampling_probe tests/android-probe/sampling_probe.c -lm
 *                 (-ldl is part of bionic's libc; the NDK Vulkan headers are enough, nothing is linked against libvulkan.)
 * Variant B (also runs lagfx's own sampler decoder for the base variant): add -DPROBE_LAGFX -DLAGFX_HAVE_VULKAN -Iinclude -Isrc and compile src/protocol/arm64_sampler.c src/vulkan/sampler_map.c
 *                 (no stubs are needed: log.h is header-only); see docs/android-sampling-probe-2026-12.md.
 * Usage: sampling_probe [-o outdir] [-d index | -n name-substring] [-l] [-M] [-t] [-m mutation]
 *   -t also prints every result file as an sbp-bin: hex line and the tables as sbp-case: / sbp-info: lines, for a launcher that only captures stdout (unpack_log.py rebuilds the directory)
 *   -V vkprobe-only: dlopen libvulkan, create an instance, print every physical device with driver identity, the three relevant extension/feature flags and the full extension list, then exit 0
 *      (no VkDevice, no files). First minimal run on a new device: `./sampling_probe -V`.
 * Exit: 0 = ran (differences are RESULTS, not errors); 1 = hard error; 77 = no Vulkan / no device.
 * What it is not: the result of one driver build on one device; a "different" value is a finding, not proof of a driver bug. SPDX-License-Identifier: MIT */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../corner-boundary-sample-vk.h"   /* data only: the assembled compute shader (SPIR-V 1.0), k_cb_sample_spv */
#ifdef PROBE_LAGFX
#include "protocol/arm64_sampler.h"
#endif

#define VKF(n) static PFN_##n n
VKF(vkGetInstanceProcAddr); VKF(vkCreateInstance); VKF(vkDestroyInstance); VKF(vkEnumeratePhysicalDevices); VKF(vkGetPhysicalDeviceProperties); VKF(vkGetPhysicalDeviceProperties2);
VKF(vkGetPhysicalDeviceFeatures2); VKF(vkEnumerateDeviceExtensionProperties); VKF(vkGetPhysicalDeviceMemoryProperties); VKF(vkGetPhysicalDeviceQueueFamilyProperties); VKF(vkGetPhysicalDeviceFormatProperties);
VKF(vkCreateDevice); VKF(vkDestroyDevice); VKF(vkGetDeviceQueue); VKF(vkCreateCommandPool); VKF(vkDestroyCommandPool); VKF(vkAllocateCommandBuffers); VKF(vkFreeCommandBuffers);
VKF(vkBeginCommandBuffer); VKF(vkEndCommandBuffer); VKF(vkQueueSubmit); VKF(vkQueueWaitIdle); VKF(vkDeviceWaitIdle); VKF(vkCreateBuffer); VKF(vkDestroyBuffer); VKF(vkGetBufferMemoryRequirements);
VKF(vkAllocateMemory); VKF(vkFreeMemory); VKF(vkBindBufferMemory); VKF(vkBindImageMemory); VKF(vkMapMemory); VKF(vkCreateImage); VKF(vkDestroyImage); VKF(vkGetImageMemoryRequirements);
VKF(vkCreateImageView); VKF(vkDestroyImageView); VKF(vkCreateSampler); VKF(vkDestroySampler); VKF(vkCreateDescriptorSetLayout); VKF(vkDestroyDescriptorSetLayout); VKF(vkCreatePipelineLayout);
VKF(vkDestroyPipelineLayout); VKF(vkCreateShaderModule); VKF(vkDestroyShaderModule); VKF(vkCreateComputePipelines); VKF(vkDestroyPipeline); VKF(vkCreateDescriptorPool); VKF(vkDestroyDescriptorPool);
VKF(vkAllocateDescriptorSets); VKF(vkFreeDescriptorSets); VKF(vkUpdateDescriptorSets); VKF(vkCmdPipelineBarrier); VKF(vkCmdCopyBufferToImage); VKF(vkCmdBindPipeline); VKF(vkCmdBindDescriptorSets); VKF(vkCmdDispatch);
VKF(vkEnumerateInstanceVersion);

/* ---- tiny helpers ---- */
static FILE *g_log;
static void P(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void P(const char *fmt, ...) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); if (g_log) { va_start(a, fmt); vfprintf(g_log, fmt, a); va_end(a); } }
static int mkpath(const char *p) {
    char b[1024]; snprintf(b, sizeof b, "%s", p);
    for (char *s = b + 1; *s; s++) if (*s == '/') { *s = 0; if (mkdir(b, 0777) && errno != EEXIST) return -1; *s = '/'; }
    return (mkdir(b, 0777) && errno != EEXIST) ? -1 : 0;
}
static const char *vkres(VkResult r) {
    switch (r) { case VK_SUCCESS: return "VK_SUCCESS"; case VK_ERROR_OUT_OF_HOST_MEMORY: return "OUT_OF_HOST_MEMORY"; case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED: return "INITIALIZATION_FAILED"; case VK_ERROR_DEVICE_LOST: return "DEVICE_LOST"; case VK_ERROR_EXTENSION_NOT_PRESENT: return "EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT: return "FEATURE_NOT_PRESENT"; case VK_ERROR_INCOMPATIBLE_DRIVER: return "INCOMPATIBLE_DRIVER"; case VK_ERROR_FORMAT_NOT_SUPPORTED: return "FORMAT_NOT_SUPPORTED"; default: return "VkResult(other)"; }
}
static void jstr(FILE *f, const char *s) { fputc('"', f); for (; *s; s++) { if (*s == '"' || *s == '\\') fprintf(f, "\\%c", *s); else if ((unsigned char)*s < 32) fprintf(f, "\\u%04x", *s); else fputc(*s, f); } fputc('"', f); }

/* ---- the Apple test's texture and points (identical to tests/metal-ref-sampling-lavapipe.c: 4x4, texel value 10*(3x+5y+1)) ---- */
#define NPTS 20
static const float TXP[NPTS][2] = { {0.5f,0.5f},{3.5f,0.5f},{0.5f,3.5f},{3.5f,3.5f},{1.5f,2.5f}, {-1.5f,1.5f},{5.5f,1.5f},{1.5f,-1.5f},{1.5f,5.5f}, {-100.5f,1.5f},{100.5f,100.5f},
    {0,1.5f},{4,1.5f},{1.5f,0},{1.5f,4}, {0,0},{4,0},{0,4},{4,4}, {1.0f,1.5f} };
typedef struct { const char *name, *vkname; VkFormat vk; int bpp; int a8; } fmt_t;
static const fmt_t FM[5] = { { "a8unorm", "R8_UNORM", VK_FORMAT_R8_UNORM, 1, 1 }, { "r8unorm", "R8_UNORM", VK_FORMAT_R8_UNORM, 1, 0 }, { "rg8unorm", "R8G8_UNORM", VK_FORMAT_R8G8_UNORM, 2, 0 },
    { "r16float", "R16_SFLOAT", VK_FORMAT_R16_SFLOAT, 2, 0 }, { "rgba8unorm", "R8G8B8A8_UNORM", VK_FORMAT_R8G8B8A8_UNORM, 4, 0 } };
static uint16_t f16(double v) {
    if (v == 0) return 0;
    int e; double m = frexp(v, &e); int he = e - 1 + 15; double sig = ldexp(m * 2.0 - 1.0, 10); double r = floor(sig + 0.5);
    if (fabs(sig + 0.5 - floor(sig + 0.5)) < 1e-12 && ((int)floor(sig) & 1) == 0) r = floor(sig);
    return (uint16_t)(he << 10 | (int)r);
}
static void make_texels(int f, uint8_t *o) {
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { int v = 10 * (3 * x + 5 * y + 1); uint8_t *p = o + (y * 4 + x) * FM[f].bpp;
        if (f <= 1) p[0] = (uint8_t)v; else if (f == 2) { p[0] = (uint8_t)v; p[1] = (uint8_t)(255 - v); }
        else if (f == 3) { uint16_t h = f16(v / 32.0); p[0] = (uint8_t)h; p[1] = (uint8_t)(h >> 8); }
        else { p[0] = (uint8_t)v; p[1] = (uint8_t)(v + 1); p[2] = (uint8_t)(255 - v); p[3] = (uint8_t)(128 + 4 * x + y); } }
}
/* address setups: Apple index 0 clampToZero, 1/2/3 clampToBorderColor transparentBlack / opaqueBlack / opaqueWhite. mode/bcol = lagfx's state-word fields (4 / 5, colour 0 / 1 / 2) */
typedef struct { const char *name; int mode, bcol; VkBorderColor std; const char *stdname; float rgba[4]; } addr_t;
static const addr_t AD[4] = { { "clampToZero", 4, 0, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, "FLOAT_TRANSPARENT_BLACK", {0,0,0,0} },
    { "borderTransparentBlack", 5, 0, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, "FLOAT_TRANSPARENT_BLACK", {0,0,0,0} },
    { "borderOpaqueBlack", 5, 1, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK, "FLOAT_OPAQUE_BLACK", {0,0,0,1} },
    { "borderOpaqueWhite", 5, 2, VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE, "FLOAT_OPAQUE_WHITE", {1,1,1,1} } };

/* ---- extension structs (VK_EXT_border_color_swizzle / VK_EXT_custom_border_color) are taken from the Vulkan headers; Vulkan >= 1.3.207 headers are needed ---- */
typedef struct {
    uint32_t vendor, device, driverVersion, apiVersion; int type; char name[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
    int have_props2, have_drvprops; VkDriverId driverId; char driverName[VK_MAX_DRIVER_NAME_SIZE], driverInfo[VK_MAX_DRIVER_INFO_SIZE]; VkConformanceVersion conf;
    char **exts; uint32_t next;
    int ext_swz, ext_custom, ext_drvprops;                       /* SUPPORTED (listed by vkEnumerateDeviceExtensionProperties) */
    int have_swz_feat, have_custom_feat;                         /* the feature structs could be queried */
    VkBool32 f_bcs, f_bcs_img, f_cbc, f_cbc_nofmt;                /* feature bits as reported */
    uint32_t max_custom_samplers; int have_custom_props;
    int fmt_ok[5]; int fmt_lin[5];
} devinfo_t;
static devinfo_t DI;
static VkInstance inst; static VkPhysicalDevice pd; static VkPhysicalDeviceMemoryProperties mp;
static uint32_t g_qf; static int g_mut, g_forcemap, g_text, g_vkonly; static const char *g_variant = ""; static char g_outdir[900] = "sampling-probe-out"; static int g_nfail;
#define L(h, n) ((n) = (PFN_##n)h(NULL, #n))

static int has_ext(const char *n) { for (uint32_t i = 0; i < DI.next; i++) if (!strcmp(DI.exts[i], n)) return 1; return 0; }

static void query_device(void) {
    VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pd, &p);
    DI.vendor = p.vendorID; DI.device = p.deviceID; DI.driverVersion = p.driverVersion; DI.apiVersion = p.apiVersion; DI.type = (int)p.deviceType; snprintf(DI.name, sizeof DI.name, "%s", p.deviceName);
    uint32_t n = 0; vkEnumerateDeviceExtensionProperties(pd, NULL, &n, NULL); VkExtensionProperties *ep = calloc(n ? n : 1, sizeof *ep); vkEnumerateDeviceExtensionProperties(pd, NULL, &n, ep);
    DI.exts = calloc(n ? n : 1, sizeof(char *)); for (uint32_t i = 0; i < n; i++) DI.exts[DI.next++] = strdup(ep[i].extensionName); free(ep);
    DI.ext_swz = has_ext("VK_EXT_border_color_swizzle"); DI.ext_custom = has_ext("VK_EXT_custom_border_color"); DI.ext_drvprops = has_ext("VK_KHR_driver_properties");
    if (vkGetPhysicalDeviceProperties2) {
        DI.have_props2 = 1;
        VkPhysicalDeviceDriverProperties dp = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
        VkPhysicalDeviceCustomBorderColorPropertiesEXT cp = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_PROPERTIES_EXT };
        int want_drv = DI.ext_drvprops || VK_VERSION_MAJOR(p.apiVersion) > 1 || VK_VERSION_MINOR(p.apiVersion) >= 2;
        void *chain = NULL; if (DI.ext_custom) { cp.pNext = chain; chain = &cp; } if (want_drv) { dp.pNext = chain; chain = &dp; }
        VkPhysicalDeviceProperties2 p2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = chain }; vkGetPhysicalDeviceProperties2(pd, &p2);
        if (want_drv) { DI.have_drvprops = 1; DI.driverId = dp.driverID; snprintf(DI.driverName, sizeof DI.driverName, "%s", dp.driverName); snprintf(DI.driverInfo, sizeof DI.driverInfo, "%s", dp.driverInfo); DI.conf = dp.conformanceVersion; }
        if (DI.ext_custom) { DI.have_custom_props = 1; DI.max_custom_samplers = cp.maxCustomBorderColorSamplers; }
        VkPhysicalDeviceBorderColorSwizzleFeaturesEXT sf = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BORDER_COLOR_SWIZZLE_FEATURES_EXT };
        VkPhysicalDeviceCustomBorderColorFeaturesEXT cf = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT };
        void *fc = NULL; if (DI.ext_swz) { sf.pNext = fc; fc = &sf; } if (DI.ext_custom) { cf.pNext = fc; fc = &cf; }
        VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = fc }; vkGetPhysicalDeviceFeatures2(pd, &f2);
        if (DI.ext_swz) { DI.have_swz_feat = 1; DI.f_bcs = sf.borderColorSwizzle; DI.f_bcs_img = sf.borderColorSwizzleFromImage; }
        if (DI.ext_custom) { DI.have_custom_feat = 1; DI.f_cbc = cf.customBorderColors; DI.f_cbc_nofmt = cf.customBorderColorWithoutFormat; }
    }
    for (int f = 0; f < 5; f++) { VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(pd, FM[f].vk, &fp);
        DI.fmt_ok[f] = !!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) && !!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
        DI.fmt_lin[f] = !!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT); }
}
static void write_info_to(FILE *f) {
    fprintf(f, "{\n \"format\": \"lagfx-android-sampling-probe-info-1\",\n \"probe\": \"sampling_probe.c variant %s\",\n", 
#ifdef PROBE_LAGFX
        "B (lagfx decoder for the base variant)"
#else
        "A (direct Vulkan, no lagfx code)"
#endif
    );
    fprintf(f, " \"mutation\": %d,\n \"device_name\": ", g_mut); jstr(f, DI.name);
    fprintf(f, ",\n \"vendor_id\": \"0x%04x\", \"device_id\": \"0x%x\", \"device_type\": %d,\n \"driver_version_raw\": \"0x%08x\", \"driver_version_dec\": %u,\n", DI.vendor, DI.device, DI.type, DI.driverVersion, DI.driverVersion);
    fprintf(f, " \"api_version\": \"%u.%u.%u\",\n \"properties2_available\": %s,\n \"driver_properties_available\": %s,\n", VK_VERSION_MAJOR(DI.apiVersion), VK_VERSION_MINOR(DI.apiVersion), VK_VERSION_PATCH(DI.apiVersion), DI.have_props2 ? "true" : "false", DI.have_drvprops ? "true" : "false");
    if (DI.have_drvprops) { fprintf(f, " \"driver_id\": %d, \"driver_name\": ", (int)DI.driverId); jstr(f, DI.driverName); fprintf(f, ", \"driver_info\": "); jstr(f, DI.driverInfo);
        fprintf(f, ", \"conformance_version\": \"%u.%u.%u.%u\",\n", DI.conf.major, DI.conf.minor, DI.conf.subminor, DI.conf.patch); }
    fprintf(f, " \"extensions_supported\": { \"VK_EXT_border_color_swizzle\": %s, \"VK_EXT_custom_border_color\": %s, \"VK_KHR_driver_properties\": %s },\n", DI.ext_swz ? "true" : "false", DI.ext_custom ? "true" : "false", DI.ext_drvprops ? "true" : "false");
    fprintf(f, " \"features_reported\": { \"borderColorSwizzle\": %s, \"borderColorSwizzleFromImage\": %s, \"customBorderColors\": %s, \"customBorderColorWithoutFormat\": %s, \"queried\": { \"swizzle_struct\": %s, \"custom_struct\": %s } },\n",
        DI.have_swz_feat ? (DI.f_bcs ? "true" : "false") : "null", DI.have_swz_feat ? (DI.f_bcs_img ? "true" : "false") : "null", DI.have_custom_feat ? (DI.f_cbc ? "true" : "false") : "null", DI.have_custom_feat ? (DI.f_cbc_nofmt ? "true" : "false") : "null",
        DI.have_swz_feat ? "true" : "false", DI.have_custom_feat ? "true" : "false");
    fprintf(f, " \"max_custom_border_color_samplers\": "); if (DI.have_custom_props) fprintf(f, "%u", DI.max_custom_samplers); else fprintf(f, "null");
    fprintf(f, ",\n \"extensions_enabled_per_variant\": \"see <variant>/cases.tsv columns ext_swizzle_enabled, ext_custom_enabled and <variant>/variant.json\",\n");
    fprintf(f, " \"format_support\": {"); for (int i = 0; i < 5; i++) fprintf(f, "%s \"%s\": { \"sampled_and_transfer_dst\": %s, \"linear_filter\": %s }", i ? "," : "", FM[i].name, DI.fmt_ok[i] ? "true" : "false", DI.fmt_lin[i] ? "true" : "false");
    fprintf(f, " },\n \"all_device_extensions\": ["); for (uint32_t i = 0; i < DI.next; i++) { fprintf(f, "%s", i ? ", " : ""); jstr(f, DI.exts[i]); } fprintf(f, "]\n}\n");
}
static void write_info(const char *dir) {
    char path[1000]; snprintf(path, sizeof path, "%s/driver-info.json", dir); FILE *f = fopen(path, "w");
    if (f) { write_info_to(f); fclose(f); } else P("probe: cannot write %s\n", path);
    if (g_text) { char *buf = NULL; size_t n = 0; FILE *m = open_memstream(&buf, &n); if (m) { write_info_to(m); fclose(m); for (char *l = strtok(buf, "\n"); l; l = strtok(NULL, "\n")) printf("sbp-info: %s\n", l); free(buf); } }
}

/* ---- device ---- */
typedef struct { const char *name; int en_swz, en_custom, custom_colour; } variant_t;
/* base: no optional extension enabled, standard border colours = what lagfx emits. ext: border_color_swizzle (+ custom_border_color, which it requires) enabled, standard colours; the sampler carries a
 * component mapping only when the driver says it needs one (borderColorSwizzleFromImage false). custom: custom_border_color enabled, the border is a CUSTOM colour with the same RGBA as the standard one.
 * custom+ext: both enabled, custom colours, mapping as in ext. */
static const variant_t VARS[4] = { { "base", 0, 0, 0 }, { "ext", 1, 1, 0 }, { "custom", 0, 1, 1 }, { "custom+ext", 1, 1, 1 } };
static VkDevice dev; static VkQueue q; static VkCommandPool pool;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}
typedef struct { VkBuffer b; VkDeviceMemory m; void *p; } hbuf_t;
#define CK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { P("probe: %s failed: %s (%d) at line %d\n", #x, vkres(r_), (int)r_, __LINE__); return -1; } } while (0)
static int hbuf(hbuf_t *h, size_t n, VkBufferUsageFlags u) {
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u }; CK(vkCreateBuffer(dev, &bi, NULL, &h->b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, h->b, &mr); uint32_t mt = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mt == UINT32_MAX) { P("probe: no host-visible coherent memory type\n"); return -1; }
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
    CK(vkAllocateMemory(dev, &ai, NULL, &h->m)); CK(vkBindBufferMemory(dev, h->b, h->m, 0)); CK(vkMapMemory(dev, h->m, 0, VK_WHOLE_SIZE, 0, &h->p)); memset(h->p, 0, n); return 0;
}
static void hfree(hbuf_t *h) { vkDestroyBuffer(dev, h->b, NULL); vkFreeMemory(dev, h->m, NULL); }
static VkCommandBuffer cbegin(void) {
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer c; if (vkAllocateCommandBuffers(dev, &ai, &c) != VK_SUCCESS) return NULL;
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; vkBeginCommandBuffer(c, &bi); return c;
}
static int csubmit(VkCommandBuffer c) {
    CK(vkEndCommandBuffer(c)); VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &c };
    CK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE)); CK(vkQueueWaitIdle(q)); vkFreeCommandBuffers(dev, pool, 1, &c); return 0;
}
static int make_device(const variant_t *v) {
    const char *en[3]; uint32_t ne = 0;
    if (v->en_custom) en[ne++] = "VK_EXT_custom_border_color";
    if (v->en_swz) en[ne++] = "VK_EXT_border_color_swizzle";
    VkPhysicalDeviceCustomBorderColorFeaturesEXT cf = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT, .customBorderColors = v->en_custom ? DI.f_cbc : 0, .customBorderColorWithoutFormat = v->en_custom ? DI.f_cbc_nofmt : 0 };
    VkPhysicalDeviceBorderColorSwizzleFeaturesEXT sf = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BORDER_COLOR_SWIZZLE_FEATURES_EXT, .borderColorSwizzle = v->en_swz ? DI.f_bcs : 0, .borderColorSwizzleFromImage = v->en_swz ? DI.f_bcs_img : 0 };
    void *chain = NULL; if (v->en_custom) { cf.pNext = chain; chain = &cf; } if (v->en_swz) { sf.pNext = chain; chain = &sf; }
    float prio = 1.0f; VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = chain };   /* no core feature is requested; pNext chain through features2 */
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = chain ? &f2 : NULL, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .enabledExtensionCount = ne, .ppEnabledExtensionNames = en };
    CK(vkCreateDevice(pd, &dci, NULL, &dev)); vkGetDeviceQueue(dev, g_qf, 0, &q);
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = g_qf, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT }; CK(vkCreateCommandPool(dev, &cpi, NULL, &pool)); return 0;
}

/* ---- one variant: 5 formats x 2 filters x 4 address setups ---- */
static int write_bin(const char *dir, const char *id, const float *v, int npts) {
    if (g_text) { printf("sbp-bin: %s %s ", g_variant, id); const uint8_t *b = (const uint8_t *)v; for (size_t i = 0; i < (size_t)npts * 16; i++) printf("%02x", b[i]); printf("\n"); }
    char p[1100]; snprintf(p, sizeof p, "%s/stage3/t3sample/%s.bin", dir, id); FILE *f = fopen(p, "wb"); if (!f) return g_text ? 0 : -1;   /* text mode: the printed line is the result, the file is optional */
    size_t n = (size_t)npts * 4; int ok = fwrite(v, 4, n, f) == n; fclose(f); return ok ? 0 : -1;   /* host byte order; little-endian on x86-64 and aarch64 */
}
static int run_variant(const variant_t *v) {
    char dir[1000]; snprintf(dir, sizeof dir, "%s/%s", g_outdir, v->name); char sub[1100]; snprintf(sub, sizeof sub, "%s/stage3/t3sample", dir);
    g_variant = v->name;
    if (mkpath(sub) && !g_text) { P("probe: cannot create %s\n", sub); return -1; }
    char tp[1100]; snprintf(tp, sizeof tp, "%s/cases.tsv", dir); FILE *tsv = fopen(tp, "w"); if (!tsv && g_text) tsv = fopen("/dev/null", "w"); if (!tsv) return -1;
    if (g_text) printf("sbp-case: variant\tcase_id\tformat\tvk_format\tfilter\taddress\taddress_name\tview_swizzle\tborder_kind\tborder_rgba\text_swizzle_enabled\text_custom_enabled\tcomponent_mapping_struct\tsampler_src\tstatus\n");
    fprintf(tsv, "variant\tcase_id\tformat\tvk_format\tfilter\taddress\taddress_name\tview_swizzle\tborder_kind\tborder_rgba\text_swizzle_enabled\text_custom_enabled\tcomponent_mapping_struct\tsampler_src\tstatus\n");
    if (make_device(v)) { fclose(tsv); return -1; }
    int ret = 0;
    VkDescriptorSetLayoutBinding lb[3] = { { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL }, { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL }, { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = lb }; VkDescriptorSetLayout dl; CK(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dl));
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dl }; VkPipelineLayout pl; CK(vkCreatePipelineLayout(dev, &pli, NULL, &pl));
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_cb_sample_spv, .pCode = k_cb_sample_spv }; VkShaderModule sm; CK(vkCreateShaderModule(dev, &smi, NULL, &sm));
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" }, .layout = pl };
    VkPipeline pipe; CK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 } };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps };
    VkDescriptorPool dp; CK(vkCreateDescriptorPool(dev, &dpi, NULL, &dp));
    float pts[NPTS][2]; for (int i = 0; i < NPTS; i++) pts[i][0] = TXP[i][0] / 4.f, pts[i][1] = TXP[i][1] / 4.f;
    hbuf_t cb, ob, st; if (hbuf(&cb, sizeof pts, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) || hbuf(&ob, NPTS * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) || hbuf(&st, 64, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return -1;
    memcpy(cb.p, pts, sizeof pts);
    int mapping_needed = v->en_swz && DI.f_bcs && (!DI.f_bcs_img || g_forcemap);   /* -M forces the mapping struct even when the driver does not need it */
    P("variant %s: device created (swizzle ext %s, custom ext %s, custom colours %s, mapping struct for swizzled views %s)\n", v->name, v->en_swz ? "ENABLED" : "off", v->en_custom ? "ENABLED" : "off", v->custom_colour ? "yes" : "no", mapping_needed ? "yes" : "no (not needed or ext off)");
    P("%-11s %-7s %-24s %-24s %-22s %s\n", "format", "filter", "address", "border", "first outside point RGBA", "status");
    for (int f = 0; f < 5; f++) {
        VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = FM[f].vk, .extent = { 4, 4, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
        VkImage img; VkDeviceMemory im; VkImageView view; int built = 0;
        VkComponentMapping cm = { 0, 0, 0, 0 }; int swz = FM[f].a8 && g_mut != 1;
        if (swz) cm = (VkComponentMapping){ VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R };
        const char *swzs = swz ? "ZERO,ZERO,ZERO,R" : "identity";
        if (DI.fmt_ok[f] && vkCreateImage(dev, &ii, NULL, &img) == VK_SUCCESS) {
            VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr); uint32_t mt = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT); if (mt == UINT32_MAX) mt = memtype(mr.memoryTypeBits, 0);
            VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
            if (vkAllocateMemory(dev, &mai, NULL, &im) == VK_SUCCESS && vkBindImageMemory(dev, img, im, 0) == VK_SUCCESS) {
                make_texels(f, st.p); VkCommandBuffer c = cbegin();
                VkImageMemoryBarrier b1 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
                VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { 4, 4, 1 } };
                vkCmdCopyBufferToImage(c, st.b, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
                VkImageMemoryBarrier b2 = b1; b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT; b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b2);
                VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = FM[f].vk, .components = cm, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                if (c && csubmit(c) == 0 && vkCreateImageView(dev, &vi, NULL, &view) == VK_SUCCESS) built = 1;
            }
        }
        for (int lin = 0; lin < 2; lin++) for (int a = 0; a < 4; a++) {
            const char *fil = lin ? "linear" : "nearest"; char id[96]; snprintf(id, sizeof id, "sample-%s-%s-addr%d-outside", FM[f].name, fil, a);
            char bk[96]; float rgba[4] = { 0 }; const char *bkind;
            if (v->custom_colour) { memcpy(rgba, AD[a].rgba, sizeof rgba); snprintf(bk, sizeof bk, "CUSTOM(fmt=%s)", DI.f_cbc_nofmt ? "UNDEFINED" : FM[f].vkname); bkind = bk; } else bkind = AD[a].stdname;
            if (g_mut == 2) { bkind = AD[0].stdname; }
            char rs[64] = "-"; if (v->custom_colour) snprintf(rs, sizeof rs, "%g,%g,%g,%g", rgba[0], rgba[1], rgba[2], rgba[3]);
            const char *status = "ok"; char serr[80]; float outv[NPTS * 4]; memset(outv, 0, sizeof outv);
            int use_map = mapping_needed && swz; const char *src = "direct";
            if (!built) status = "error:image-or-view-not-created-or-format-unsupported";
            else {
                VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = lin ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, .minFilter = lin ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
                    .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
                    .maxLod = 1000.0f, .borderColor = g_mut == 2 ? AD[0].std : AD[a].std };
                VkSamplerCustomBorderColorCreateInfoEXT cbi = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT, .format = DI.f_cbc_nofmt ? VK_FORMAT_UNDEFINED : FM[f].vk };
                VkSamplerBorderColorComponentMappingCreateInfoEXT mci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_BORDER_COLOR_COMPONENT_MAPPING_CREATE_INFO_EXT, .components = cm, .srgb = VK_FALSE };
                void *ch = NULL;
                if (v->custom_colour) { sci.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT; const float *cr = g_mut == 2 ? AD[0].rgba : rgba; for (int k = 0; k < 4; k++) cbi.customBorderColor.float32[k] = cr[k]; cbi.pNext = ch; ch = &cbi; }
                if (use_map) { mci.pNext = ch; ch = &mci; }
                sci.pNext = ch;
#ifdef PROBE_LAGFX
                if (!v->custom_colour && v->name[0] == 'b') {   /* variant B: the sampler is built by lagfx's own decoder from the state word, exactly like the lavapipe test */
                    uint32_t st_w = (uint32_t)lin | (uint32_t)lin << 2 | (uint32_t)AD[a].mode << 8 | (uint32_t)AD[a].mode << 12 | (uint32_t)AD[a].mode << 16 | (uint32_t)(g_mut == 2 ? 0 : AD[a].bcol) << 20 | 1u << 31;
                    uint8_t d[36]; memset(d, 0, sizeof d); uint32_t tag = 3, size = 36, lo = 0, hi = 0x7f7fffffu; memcpy(d, &tag, 4); memcpy(d + 4, &size, 4); memcpy(d + 12, &st_w, 4); memcpy(d + 20, &lo, 4); memcpy(d + 24, &hi, 4);
                    VkSamplerCreateInfo dci; (void)lagfx_a64_sampler_decode_ex(d, sizeof d, false, 1.0f, false, &dci); sci = dci; src = "lagfx-decoder"; bkind = (dci.borderColor == VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK) ? "FLOAT_OPAQUE_BLACK" : (dci.borderColor == VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE) ? "FLOAT_OPAQUE_WHITE" : "FLOAT_TRANSPARENT_BLACK";
                }
#endif
                VkSampler s; VkResult r = vkCreateSampler(dev, &sci, NULL, &s);
                if (r != VK_SUCCESS) { snprintf(serr, sizeof serr, "error:vkCreateSampler=%s", vkres(r)); status = serr; }
                else {
                    VkDescriptorSetAllocateInfo dsa = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dl }; VkDescriptorSet ds;
                    if (vkAllocateDescriptorSets(dev, &dsa, &ds) != VK_SUCCESS) status = "error:descriptor-set";
                    else {
                        VkDescriptorImageInfo dii = { s, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }; VkDescriptorBufferInfo b_c = { cb.b, 0, VK_WHOLE_SIZE }, b_o = { ob.b, 0, VK_WHOLE_SIZE };
                        VkWriteDescriptorSet w[3] = { { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii },
                            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b_c },
                            { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b_o } };
                        vkUpdateDescriptorSets(dev, 3, w, 0, NULL); memset(ob.p, 0xCD, NPTS * 16);
                        VkCommandBuffer c = cbegin(); vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, pipe); vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL); vkCmdDispatch(c, NPTS, 1, 1);
                        if (csubmit(c)) status = "error:submit-or-wait"; else {
                            memcpy(outv, ob.p, sizeof outv);
                            if (write_bin(dir, id, outv + 20, 15)) status = "error:write";
                            if (a == 0) { char iid[96]; snprintf(iid, sizeof iid, "sample-%s-%s-inside", FM[f].name, fil); if (write_bin(dir, iid, outv, 5)) status = "error:write"; }
                        }
                        vkFreeDescriptorSets(dev, dp, 1, &ds);
                    }
                    vkDestroySampler(dev, s, NULL);
                }
            }
            if (strncmp(status, "ok", 2)) { ret = 1; g_nfail++; }
            P("%-11s %-7s %-24s %-24s %-5.3g %-5.3g %-5.3g %-5.3g %s\n", FM[f].name, fil, AD[a].name, bkind, outv[20], outv[21], outv[22], outv[23], status);
            if (g_text) printf("sbp-case: %s\t%s\t%s\t%s\t%s\t%d\t%s\t%s\t%s\t%s\t%d\t%d\t%s\t%s\t%s\n", v->name, id, FM[f].name, FM[f].vkname, fil, a, AD[a].name, swzs, bkind, rs, v->en_swz, v->en_custom, use_map ? "yes" : "no", src, status);
            fprintf(tsv, "%s\t%s\t%s\t%s\t%s\t%d\t%s\t%s\t%s\t%s\t%d\t%d\t%s\t%s\t%s\n", v->name, id, FM[f].name, FM[f].vkname, fil, a, AD[a].name, swzs, bkind, rs, v->en_swz, v->en_custom, use_map ? "yes" : "no", src, status);
        }
        if (built) vkDestroyImageView(dev, view, NULL);
        if (built || DI.fmt_ok[f]) { vkDestroyImage(dev, img, NULL); if (built) vkFreeMemory(dev, im, NULL); }
    }
    fclose(tsv);
    char vp[1100]; snprintf(vp, sizeof vp, "%s/variant.json", dir); FILE *vf = fopen(vp, "w");
    if (vf) { fprintf(vf, "{ \"variant\": \"%s\", \"ext_swizzle_enabled\": %s, \"ext_custom_enabled\": %s, \"custom_border_colours\": %s, \"component_mapping_struct_used_for_swizzled_views\": %s, \"features_enabled\": { \"borderColorSwizzle\": %s, \"borderColorSwizzleFromImage\": %s, \"customBorderColors\": %s, \"customBorderColorWithoutFormat\": %s }, \"mutation\": %d }\n",
        v->name, v->en_swz ? "true" : "false", v->en_custom ? "true" : "false", v->custom_colour ? "true" : "false", mapping_needed ? "true" : "false",
        v->en_swz && DI.f_bcs ? "true" : "false", v->en_swz && DI.f_bcs_img ? "true" : "false", v->en_custom && DI.f_cbc ? "true" : "false", v->en_custom && DI.f_cbc_nofmt ? "true" : "false", g_mut); fclose(vf); }
    hfree(&cb); hfree(&ob); hfree(&st); vkDestroyDescriptorPool(dev, dp, NULL); vkDestroyPipeline(dev, pipe, NULL); vkDestroyShaderModule(dev, sm, NULL); vkDestroyPipelineLayout(dev, pl, NULL); vkDestroyDescriptorSetLayout(dev, dl, NULL);
    vkDeviceWaitIdle(dev); vkDestroyCommandPool(dev, pool, NULL); vkDestroyDevice(dev, NULL); dev = NULL;
    return ret;
}
static void skip_variant(const variant_t *v, const char *why) {
    char dir[1000]; snprintf(dir, sizeof dir, "%s/%s", g_outdir, v->name); mkpath(dir); char p[1100]; snprintf(p, sizeof p, "%s/SKIPPED.txt", dir); FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%s\n", why); fclose(f); }
    P("variant %s: SKIPPED (%s)\n", v->name, why);
}

int main(int argc, char **argv) {
    int want_idx = -1, list_only = 0; const char *want_name = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) snprintf(g_outdir, sizeof g_outdir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) want_idx = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) want_name = argv[++i];
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) g_mut = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-l")) list_only = 1;
        else if (!strcmp(argv[i], "-M")) g_forcemap = 1;
        else if (!strcmp(argv[i], "-t")) g_text = 1;
        else if (!strcmp(argv[i], "-V")) g_vkonly = 1;
        else { printf("usage: %s [-V] [-o outdir] [-d index | -n name-substring] [-l] [-M] [-t] [-m mutation(1=A8 view without swizzle, 2=all border setups as clampToZero)]\n", argv[0]); return 1; }
    }
    void *h = dlopen("libvulkan.so", RTLD_NOW); const char *e1 = h ? NULL : dlerror(); if (!h) h = dlopen("libvulkan.so.1", RTLD_NOW);
    if (g_vkonly) printf("vkprobe: dlopen(libvulkan.so) %s%s%s\n", h ? "ok" : "FAILED", e1 ? ": " : "", e1 ? e1 : "");
    if (!h) { printf("SKIP: no libvulkan (%s)\n", dlerror()); return 77; }
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr"); if (!vkGetInstanceProcAddr) { printf("SKIP: no vkGetInstanceProcAddr\n"); return 77; }
    vkCreateInstance = (PFN_vkCreateInstance)vkGetInstanceProcAddr(NULL, "vkCreateInstance"); vkEnumerateInstanceVersion = (PFN_vkEnumerateInstanceVersion)vkGetInstanceProcAddr(NULL, "vkEnumerateInstanceVersion");
    uint32_t iv = VK_API_VERSION_1_0; if (vkEnumerateInstanceVersion) vkEnumerateInstanceVersion(&iv);
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "sampling_probe", .apiVersion = iv >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    VkResult r = vkCreateInstance(&ici, NULL, &inst); if (r != VK_SUCCESS) { printf("SKIP: vkCreateInstance failed: %s\n", vkres(r)); return 77; }
#define LI(n) ((n) = (PFN_##n)vkGetInstanceProcAddr(inst, #n))
    LI(vkDestroyInstance); LI(vkEnumeratePhysicalDevices); LI(vkGetPhysicalDeviceProperties); LI(vkGetPhysicalDeviceProperties2); LI(vkGetPhysicalDeviceFeatures2); LI(vkEnumerateDeviceExtensionProperties);
    LI(vkGetPhysicalDeviceMemoryProperties); LI(vkGetPhysicalDeviceQueueFamilyProperties); LI(vkGetPhysicalDeviceFormatProperties); LI(vkCreateDevice); LI(vkDestroyDevice); LI(vkGetDeviceQueue);
    LI(vkCreateCommandPool); LI(vkDestroyCommandPool); LI(vkAllocateCommandBuffers); LI(vkFreeCommandBuffers); LI(vkBeginCommandBuffer); LI(vkEndCommandBuffer); LI(vkQueueSubmit); LI(vkQueueWaitIdle); LI(vkDeviceWaitIdle);
    LI(vkCreateBuffer); LI(vkDestroyBuffer); LI(vkGetBufferMemoryRequirements); LI(vkAllocateMemory); LI(vkFreeMemory); LI(vkBindBufferMemory); LI(vkBindImageMemory); LI(vkMapMemory); LI(vkCreateImage); LI(vkDestroyImage);
    LI(vkGetImageMemoryRequirements); LI(vkCreateImageView); LI(vkDestroyImageView); LI(vkCreateSampler); LI(vkDestroySampler); LI(vkCreateDescriptorSetLayout); LI(vkDestroyDescriptorSetLayout); LI(vkCreatePipelineLayout);
    LI(vkDestroyPipelineLayout); LI(vkCreateShaderModule); LI(vkDestroyShaderModule); LI(vkCreateComputePipelines); LI(vkDestroyPipeline); LI(vkCreateDescriptorPool); LI(vkDestroyDescriptorPool); LI(vkAllocateDescriptorSets);
    LI(vkFreeDescriptorSets); LI(vkUpdateDescriptorSets); LI(vkCmdPipelineBarrier); LI(vkCmdCopyBufferToImage); LI(vkCmdBindPipeline); LI(vkCmdBindDescriptorSets); LI(vkCmdDispatch);
    if (ai.apiVersion < VK_API_VERSION_1_1) { vkGetPhysicalDeviceProperties2 = NULL; vkGetPhysicalDeviceFeatures2 = NULL; }
    uint32_t np = 0; vkEnumeratePhysicalDevices(inst, &np, NULL); if (!np) { printf("SKIP: no physical device\n"); return 77; }
    VkPhysicalDevice pds[16]; if (np > 16) np = 16; vkEnumeratePhysicalDevices(inst, &np, pds);
    int pick = -1;
    for (uint32_t i = 0; i < np; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); printf("physical device %u: %s (type %d, vendor 0x%04x, api %u.%u.%u, driver 0x%08x)\n", i, p.deviceName, (int)p.deviceType, p.vendorID,
        VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion), VK_VERSION_PATCH(p.apiVersion), p.driverVersion);
        if (pick < 0 && ((want_idx >= 0 && (int)i == want_idx) || (want_name && strstr(p.deviceName, want_name)))) pick = (int)i; }
    if (list_only) return 0;
    if (g_vkonly) {   /* vkprobe-only: enumerate, print driver identity and the full extension list, create no VkDevice, write no file; exit 0 when a device exists */
        printf("vkprobe: instance version %u.%u.%u, %u physical device(s)\n", VK_VERSION_MAJOR(iv), VK_VERSION_MINOR(iv), VK_VERSION_PATCH(iv), np);
        for (uint32_t i = 0; i < np; i++) { pd = pds[i]; memset(&DI, 0, sizeof DI); query_device();
            printf("vkprobe: device %u: name '%s' vendor 0x%04x device 0x%x type %d api %u.%u.%u driverVersion 0x%08x\n", i, DI.name, DI.vendor, DI.device, DI.type, VK_VERSION_MAJOR(DI.apiVersion),
                VK_VERSION_MINOR(DI.apiVersion), VK_VERSION_PATCH(DI.apiVersion), DI.driverVersion);
            if (DI.have_drvprops) printf("vkprobe: device %u: driverName '%s' driverID %d driverInfo '%s' conformance %u.%u.%u.%u\n", i, DI.driverName, (int)DI.driverId, DI.driverInfo, DI.conf.major, DI.conf.minor, DI.conf.subminor, DI.conf.patch);
            else printf("vkprobe: device %u: driver properties unavailable (no VK_KHR_driver_properties, api < 1.2)\n", i);
            printf("vkprobe: device %u: VK_EXT_border_color_swizzle=%d VK_EXT_custom_border_color=%d borderColorSwizzle=%d borderColorSwizzleFromImage=%d customBorderColors=%d\n", i, DI.ext_swz, DI.ext_custom, DI.f_bcs, DI.f_bcs_img, DI.f_cbc);
            printf("vkprobe: device %u: %u extensions:", i, DI.next); for (uint32_t k = 0; k < DI.next; k++) printf(" %s", DI.exts[k]); printf("\n"); }
        printf("vkprobe: done\n"); return 0;
    }
    if (pick < 0 && want_idx < 0 && !want_name) pick = 0;
    if (pick < 0) { printf("SKIP: requested device not found\n"); return 77; }
    pd = pds[pick]; if (mkpath(g_outdir)) { printf("cannot create %s: %s\n", g_outdir, strerror(errno)); if (!g_text) return 1; }
    char lp[1000]; snprintf(lp, sizeof lp, "%s/probe-log.txt", g_outdir); g_log = fopen(lp, "w");
    query_device(); vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, NULL); VkQueueFamilyProperties qp[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    for (g_qf = 0; g_qf < nq; g_qf++) { if (qp[g_qf].queueFlags & VK_QUEUE_COMPUTE_BIT) break; }
    if (g_qf >= nq) { P("probe: no compute queue\n"); return 1; }
    P("sampling_probe: device #%d %s | vendor 0x%04x device 0x%x | driverVersion 0x%08x | api %u.%u.%u | driverName '%s' driverID %d info '%s'%s\n", pick, DI.name, DI.vendor, DI.device, DI.driverVersion,
        VK_VERSION_MAJOR(DI.apiVersion), VK_VERSION_MINOR(DI.apiVersion), VK_VERSION_PATCH(DI.apiVersion), DI.have_drvprops ? DI.driverName : "(unavailable)", (int)DI.driverId, DI.have_drvprops ? DI.driverInfo : "", g_mut ? " [MUTATION]" : "");
    P("sampling_probe: SUPPORTED VK_EXT_border_color_swizzle=%d VK_EXT_custom_border_color=%d VK_KHR_driver_properties=%d | features reported: borderColorSwizzle=%d borderColorSwizzleFromImage=%d customBorderColors=%d customBorderColorWithoutFormat=%d (structs queried: swz=%d custom=%d)\n",
        DI.ext_swz, DI.ext_custom, DI.ext_drvprops, DI.f_bcs, DI.f_bcs_img, DI.f_cbc, DI.f_cbc_nofmt, DI.have_swz_feat, DI.have_custom_feat);
    write_info(g_outdir);
    for (int i = 0; i < 4; i++) {
        const variant_t *v = &VARS[i];
        if (v->en_swz && !(DI.ext_swz && DI.have_swz_feat && DI.f_bcs && DI.ext_custom)) { skip_variant(v, "VK_EXT_border_color_swizzle (with VK_EXT_custom_border_color) or the borderColorSwizzle feature is not available on this device"); continue; }
        if (v->en_custom && !(DI.ext_custom && DI.have_custom_feat && DI.f_cbc)) { skip_variant(v, "VK_EXT_custom_border_color or the customBorderColors feature is not available on this device"); continue; }
        if (run_variant(v) < 0) { P("variant %s: aborted by a hard error\n", v->name); g_nfail++; }
    }
    P("sampling_probe: done, %d case/variant failures; output in %s (compare with tests/android-probe/compare3.py)\n", g_nfail, g_outdir);
    if (g_log) fclose(g_log);
    return g_nfail ? 1 : 0;
}
