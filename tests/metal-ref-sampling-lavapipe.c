/* Apple GPU reference data (tests/fixtures/metal-ref/a17pro-ipados27.3, ONE iPad16,1 / iPadOS 27.3, user-run) versus the SAME sampler setup run on the host Vulkan device
 * (lavapipe) THROUGH lagfx's own code: the sampler comes from the real decoder lagfx_a64_sampler_decode_ex (state word: address mode 4 = clamp_to_zero, 5 = clamp_to_border_color,
 * border colour field 0 / 1 / 2), the A8 image view carries the component swizzle (0,0,0,R) exactly as src/protocol/arm64_resources.c builds it. A real VkImage per format, a hand
 * assembled compute shader (corner-boundary-sample-vk.h) samples all 20 points of the Apple test.
 *
 * Matrix: formats A8 (R8 + swizzle 0,0,0,R), R8, RG8, R16Float, RGBA8 x {nearest, linear} x address {0 clampToZero, 1 border transparentBlack, 2 opaqueBlack, 3 opaqueWhite};
 * the 15 outside points per case (class observed-hardware in the manifest) and, once per format and filter, the 5 inside points (class documented).
 *
 * What this is NOT: lavapipe is one Vulkan implementation. Its result is not an Adreno, Mali or any other driver's result, and Vulkan leaves the border colour of a format that
 * lacks a component to the rules of the image-view component mapping / "missing component" defaults, which a driver may realise differently. Apple values are ONE device,
 * class observed-hardware, REPORT-ONLY (fixture README). The CPU "expected" column of the Apple manifest is not Apple data and is not used here.
 *
 * Pass/fail policy: the run FAILS only when (a) a fixture is missing/short (not a skip: the fixture is committed), or (b) a case the manifest classes `documented` (the inside
 * points) differs from the host. Differences in `observed-hardware` cases are REPORTED (table + DIFFER lines) and make the test fail only with LAGFX_METALREF_STRICT=1, which
 * the registered mutation tests use to prove the comparison is sensitive. Mutations (LAGFX_TEST_MUTATION): 1 = A8 view without the swizzle, 2 = border colour field forced to 0.
 * Exit 77 without a device. SPDX-License-Identifier: MIT */
#include <vulkan/vulkan.h>
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "protocol/arm64_sampler.h"
#include "corner-boundary-sample-vk.h"

static VkPhysicalDevice pd; static VkDevice dev; static VkQueue q; static VkCommandPool pool; static VkPhysicalDeviceMemoryProperties mp;
static int g_fail, g_mut; static bool g_strict;
static char *g_manifest; static const char *g_root;
#define EXPECT(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    assert(!"no memory type"); return 0;
}
typedef struct { VkBuffer b; VkDeviceMemory m; void *p; } hbuf_t;
static hbuf_t hbuf(size_t n, VkBufferUsageFlags u) {
    hbuf_t h; VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u };
    assert(vkCreateBuffer(dev, &bi, NULL, &h.b) == VK_SUCCESS); VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, h.b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    assert(vkAllocateMemory(dev, &ai, NULL, &h.m) == VK_SUCCESS); assert(vkBindBufferMemory(dev, h.b, h.m, 0) == VK_SUCCESS); assert(vkMapMemory(dev, h.m, 0, VK_WHOLE_SIZE, 0, &h.p) == VK_SUCCESS);
    return h;
}
static void hfree(hbuf_t *h) { vkDestroyBuffer(dev, h->b, NULL); vkFreeMemory(dev, h->m, NULL); }
static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer c; assert(vkAllocateCommandBuffers(dev, &ai, &c) == VK_SUCCESS);
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; assert(vkBeginCommandBuffer(c, &bi) == VK_SUCCESS); return c;
}
static void submit(VkCommandBuffer c) {
    assert(vkEndCommandBuffer(c) == VK_SUCCESS); VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &c };
    assert(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS); assert(vkQueueWaitIdle(q) == VK_SUCCESS); vkFreeCommandBuffers(dev, pool, 1, &c);
}

/* ---- the Apple test's texture and points (same definitions as the reference test source: 4x4, texel value 10*(3x+5y+1)) ---- */
#define NPTS 20
static const float TXP[NPTS][2] = { {0.5f,0.5f},{3.5f,0.5f},{0.5f,3.5f},{3.5f,3.5f},{1.5f,2.5f}, {-1.5f,1.5f},{5.5f,1.5f},{1.5f,-1.5f},{1.5f,5.5f}, {-100.5f,1.5f},{100.5f,100.5f},
    {0,1.5f},{4,1.5f},{1.5f,0},{1.5f,4}, {0,0},{4,0},{0,4},{4,4}, {1.0f,1.5f} };
typedef struct { const char *name; VkFormat vk; int bpp; bool a8; } fmt_t;
static const fmt_t FM[5] = { { "a8unorm", VK_FORMAT_R8_UNORM, 1, true }, { "r8unorm", VK_FORMAT_R8_UNORM, 1, false }, { "rg8unorm", VK_FORMAT_R8G8_UNORM, 2, false },
    { "r16float", VK_FORMAT_R16_SFLOAT, 2, false }, { "rgba8unorm", VK_FORMAT_R8G8B8A8_UNORM, 4, false } };
static uint16_t f16(double v) {   /* round to nearest even; the test values (0 .. 7.8125, multiples of 1/32) are exact in half precision anyway */
    if (v == 0) return 0;
    int e; double m = frexp(v, &e); int he = e - 1 + 15; assert(he > 0 && he < 31); double sig = ldexp(m * 2.0 - 1.0, 10); double r = floor(sig + 0.5);
    if (fabs(sig + 0.5 - floor(sig + 0.5)) < 1e-12 && ((int)floor(sig) & 1) == 0) r = floor(sig);
    return (uint16_t)(he << 10 | (int)r);
}
static void make_texels(int f, uint8_t *o) {
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { int v = 10 * (3 * x + 5 * y + 1); uint8_t *p = o + (y * 4 + x) * FM[f].bpp;
        if (f <= 1) p[0] = (uint8_t)v; else if (f == 2) { p[0] = (uint8_t)v; p[1] = (uint8_t)(255 - v); }
        else if (f == 3) { uint16_t h = f16(v / 32.0); p[0] = (uint8_t)h; p[1] = (uint8_t)(h >> 8); }
        else { p[0] = (uint8_t)v; p[1] = (uint8_t)(v + 1); p[2] = (uint8_t)(255 - v); p[3] = (uint8_t)(128 + 4 * x + y); } }
}

/* ---- fixture access (manifest class lookup, raw float32 files) ---- */
static char *slurp(const char *path, size_t *n) {
    FILE *fp = fopen(path, "rb"); if (!fp) return NULL; fseek(fp, 0, SEEK_END); long l = ftell(fp); fseek(fp, 0, SEEK_SET);
    char *b = malloc((size_t)l + 1); if (fread(b, 1, (size_t)l, fp) != (size_t)l) { fclose(fp); free(b); return NULL; } fclose(fp); b[l] = 0; if (n) *n = (size_t)l; return b;
}
static bool case_class(const char *id, char *cls, size_t cn) {
    char key[160]; snprintf(key, sizeof key, "\"id\":\"%s\"", id); const char *p = strstr(g_manifest, key); if (!p) return false;
    p = strstr(p, "\"class\":\""); if (!p) return false; p += 9; size_t i = 0; while (*p && *p != '"' && i + 1 < cn) cls[i++] = *p++; cls[i] = 0; return true;
}
static bool load_case(const char *id, float *out, size_t nfloat) {
    char path[600]; snprintf(path, sizeof path, "%s/stage3/t3sample/%s.bin", g_root, id); size_t n = 0; char *b = slurp(path, &n);
    if (!b) return false;
    bool ok = n == nfloat * 4; if (ok) memcpy(out, b, n); free(b); return ok;
}

/* ---- host sampling through lagfx's decoder ---- */
static uint32_t sampler_word(int linear, int mode, int bcol) {
    return (uint32_t)(linear ? 1 : 0) | (uint32_t)(linear ? 1 : 0) << 2 | (uint32_t)mode << 8 | (uint32_t)mode << 12 | (uint32_t)mode << 16 | (uint32_t)bcol << 20 | 1u << 31;
}
static VkSampler make_sampler(uint32_t state, VkSamplerCreateInfo *ci_out) {
    uint8_t d[36]; memset(d, 0, sizeof d); uint32_t tag = 3, size = 36, lo = 0, hi = 0x7f7fffffu;
    memcpy(d, &tag, 4); memcpy(d + 4, &size, 4); memcpy(d + 12, &state, 4); memcpy(d + 20, &lo, 4); memcpy(d + 24, &hi, 4);
    VkSamplerCreateInfo ci; (void)lagfx_a64_sampler_decode_ex(d, sizeof d, false, 1.0f, false, &ci); *ci_out = ci;
    VkSampler s; return vkCreateSampler(dev, &ci, NULL, &s) == VK_SUCCESS ? s : VK_NULL_HANDLE;
}
static const char *bcname(VkBorderColor b) {
    switch (b) { case VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK: return "F_TRANSP_BLACK"; case VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK: return "F_OPAQUE_BLACK"; case VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE: return "F_OPAQUE_WHITE"; default: return "other"; }
}

typedef struct { const char *name; int mode, bcol; } addr_t;
static const addr_t AD[4] = { { "clampToZero", 4, 0 }, { "border transparentBlack", 5, 0 }, { "border opaqueBlack", 5, 1 }, { "border opaqueWhite", 5, 2 } };

static void run(void) {
    VkDescriptorSetLayoutBinding lb[3] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL }, { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL }, { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = lb }; VkDescriptorSetLayout dl; assert(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dl) == VK_SUCCESS);
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dl }; VkPipelineLayout pl; assert(vkCreatePipelineLayout(dev, &pli, NULL, &pl) == VK_SUCCESS);
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_cb_sample_spv, .pCode = k_cb_sample_spv }; VkShaderModule sm; assert(vkCreateShaderModule(dev, &smi, NULL, &sm) == VK_SUCCESS);
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" }, .layout = pl };
    VkPipeline pipe; assert(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe) == VK_SUCCESS);
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 } };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps };
    VkDescriptorPool dp; assert(vkCreateDescriptorPool(dev, &dpi, NULL, &dp) == VK_SUCCESS);
    float pts[NPTS][2]; for (int i = 0; i < NPTS; i++) pts[i][0] = TXP[i][0] / 4.f, pts[i][1] = TXP[i][1] / 4.f;
    hbuf_t cb = hbuf(sizeof pts, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), ob = hbuf(NPTS * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), st = hbuf(64, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    memcpy(cb.p, pts, sizeof pts);
    int n_doc = 0, n_doc_diff = 0, n_obs = 0, n_obs_diff = 0, n_pts = 0, n_pts_diff = 0;
    printf("first fully outside point (-1.5,1.5) texels, RGBA.  A = Apple A17 Pro, V = lavapipe through lagfx; max|A-V| over the case's points; class from the Apple manifest\n");
    printf("%-11s %-7s %-24s %-15s %-13s %-17s %-17s %-9s %s\n", "format", "filter", "address", "VkBorderColor", "class", "Apple", "lavapipe", "maxdiff", "verdict");
    for (int f = 0; f < 5; f++) {
        VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = FM[f].vk, .extent = { 4, 4, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
        VkImage img; assert(vkCreateImage(dev, &ii, NULL, &img) == VK_SUCCESS); VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr);
        VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        VkDeviceMemory im; assert(vkAllocateMemory(dev, &mai, NULL, &im) == VK_SUCCESS); assert(vkBindImageMemory(dev, img, im, 0) == VK_SUCCESS);
        make_texels(f, st.p);
        VkCommandBuffer c = begin();
        VkImageMemoryBarrier b1 = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b1);
        VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { 4, 4, 1 } };
        vkCmdCopyBufferToImage(c, st.b, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bic);
        VkImageMemoryBarrier b2 = b1; b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT; b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b2);
        submit(c);
        VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = FM[f].vk, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        if (FM[f].a8 && g_mut != 1) vi.components = (VkComponentMapping){ VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R };   /* as arm64_resources.c: A8Unorm sampled view */
        VkImageView view; assert(vkCreateImageView(dev, &vi, NULL, &view) == VK_SUCCESS);
        for (int lin = 0; lin < 2; lin++) for (int a = 0; a < 4; a++) {
            VkSamplerCreateInfo sci; VkSampler s = make_sampler(sampler_word(lin, AD[a].mode, g_mut == 2 ? 0 : AD[a].bcol), &sci); assert(s);
            VkDescriptorSetAllocateInfo dsa = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dl }; VkDescriptorSet ds; assert(vkAllocateDescriptorSets(dev, &dsa, &ds) == VK_SUCCESS);
            VkDescriptorImageInfo dii = { s, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }; VkDescriptorBufferInfo b_c = { cb.b, 0, VK_WHOLE_SIZE }, b_o = { ob.b, 0, VK_WHOLE_SIZE };
            VkWriteDescriptorSet w[3] = { { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dii },
                { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b_c },
                { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b_o } };
            vkUpdateDescriptorSets(dev, 3, w, 0, NULL);
            c = begin(); vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, pipe); vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL); vkCmdDispatch(c, NPTS, 1, 1); submit(c);
            const float *got = ob.p; const char *fil = lin ? "linear" : "nearest";
            /* inside points: manifest class documented, recorded once per format+filter under addr0 */
            if (a == 0) {
                char id[96], cls[32]; float ap[5 * 4]; snprintf(id, sizeof id, "sample-%s-%s-inside", FM[f].name, fil);
                bool have = load_case(id, ap, 20) && case_class(id, cls, sizeof cls); EXPECT(have, "fixture case %s missing or wrong size", id);
                if (have) {
                    float md = 0; for (int i = 0; i < 20; i++) md = fmaxf(md, fabsf(ap[i] - got[i])); float tol = lin ? 2e-3f : 1e-6f; /* the manifest's tolerances for these cases */
                    bool ok = md <= tol; n_doc++; n_pts += 5; if (!ok) { n_doc_diff++; n_pts_diff += 5; }
                    printf("%-11s %-7s %-24s %-15s %-13s %-17s %-17s %-9.2g %s\n", FM[f].name, fil, "inside (5 pts)", "-", cls, "-", "-", md, ok ? "same" : "DIFFERS");
                    if (strcmp(cls, "documented") == 0) EXPECT(ok, "documented-class case %s differs from the host (max %g)", id, md);
                }
            }
            char id[96], cls[32]; float ap[15 * 4]; snprintf(id, sizeof id, "sample-%s-%s-addr%d-outside", FM[f].name, fil, a);
            bool have = load_case(id, ap, 60) && case_class(id, cls, sizeof cls); EXPECT(have, "fixture case %s missing or wrong size", id);
            if (have) {
                const float *vv = got + 5 * 4; float md = 0; int bad_pts = 0;
                for (int p = 0; p < 15; p++) { float pm = 0; for (int k = 0; k < 4; k++) pm = fmaxf(pm, fabsf(ap[p * 4 + k] - vv[p * 4 + k])); md = fmaxf(md, pm);
                    if (pm > 2e-3f) { bad_pts++; printf("  DIFFER %s pt%d (%.2f,%.2f)tx: Apple (%.4f %.4f %.4f %.4f) lavapipe (%.4f %.4f %.4f %.4f)\n", id, p + 5, TXP[p + 5][0], TXP[p + 5][1], ap[p*4], ap[p*4+1], ap[p*4+2], ap[p*4+3], vv[p*4], vv[p*4+1], vv[p*4+2], vv[p*4+3]); } }
                bool ok = !bad_pts; n_obs++; n_pts += 15; n_pts_diff += bad_pts; if (!ok) n_obs_diff++;
                char as[40], vs[40]; snprintf(as, sizeof as, "%.3g %.3g %.3g %.3g", ap[0], ap[1], ap[2], ap[3]); snprintf(vs, sizeof vs, "%.3g %.3g %.3g %.3g", vv[0], vv[1], vv[2], vv[3]);
                printf("%-11s %-7s %-24s %-15s %-13s %-17s %-17s %-9.2g %s\n", FM[f].name, fil, AD[a].name, bcname(sci.borderColor), cls, as, vs, md, ok ? "same" : "DIFFERS");
                if (strcmp(cls, "documented") == 0) EXPECT(ok, "documented-class case %s differs from the host", id);
                else if (g_strict) EXPECT(ok, "STRICT: observed-hardware case %s differs from the host (%d points)", id, bad_pts);
            }
            vkFreeDescriptorSets(dev, dp, 1, &ds); vkDestroySampler(dev, s, NULL);
        }
        vkDestroyImageView(dev, view, NULL); vkDestroyImage(dev, img, NULL); vkFreeMemory(dev, im, NULL);
    }
    printf("summary: %d documented-class cases (inside points) differ in %d; %d observed-hardware cases (outside points) differ in %d; sample points compared %d, differing %d\n",
           n_doc, n_doc_diff, n_obs, n_obs_diff, n_pts, n_pts_diff);
    printf("note: lavapipe is one Vulkan implementation, not Adreno; Apple values are one device (A17 Pro, iPadOS 27.3), report-only\n");
    hfree(&cb); hfree(&ob); hfree(&st); vkDestroyDescriptorPool(dev, dp, NULL); vkDestroyPipeline(dev, pipe, NULL); vkDestroyShaderModule(dev, sm, NULL); vkDestroyPipelineLayout(dev, pl, NULL); vkDestroyDescriptorSetLayout(dev, dl, NULL);
}

int main(int argc, char **argv) {
    const char *root = argc > 1 ? argv[1] : getenv("LAGFX_METALREF_DIR");
    if (!root) { printf("SKIP: no fixture directory (argument or LAGFX_METALREF_DIR)\n"); return 77; }
    g_root = root; char mp_[600]; snprintf(mp_, sizeof mp_, "%s/stage3/manifest.json", root); g_manifest = slurp(mp_, NULL);
    if (!g_manifest) { printf("FAIL: cannot read %s\n", mp_); return 1; }
    const char *m = getenv("LAGFX_TEST_MUTATION"); g_mut = m ? atoi(m) : 0; const char *s = getenv("LAGFX_METALREF_STRICT"); g_strict = (s && *s == '1') || g_mut != 0;
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai };
    VkInstance inst; if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) { printf("SKIP: no Vulkan ICD\n"); return 77; }
    uint32_t np = 0; vkEnumeratePhysicalDevices(inst, &np, NULL); if (!np) { printf("SKIP: no device\n"); return 77; }
    VkPhysicalDevice pds[8]; if (np > 8) np = 8; vkEnumeratePhysicalDevices(inst, &np, pds); pd = pds[0];
    for (uint32_t i = 0; i < np; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { pd = pds[i]; break; } }
    { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pd, &p); printf("host Vulkan device: %s (type %d, driver %u)%s\n", p.deviceName, (int)p.deviceType, p.driverVersion, g_mut ? " [MUTATION]" : ""); }
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, NULL); VkQueueFamilyProperties qp[16]; if (nq > 16) nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    uint32_t qf; for (qf = 0; qf < nq; qf++) if (qp[qf].queueFlags & VK_QUEUE_COMPUTE_BIT) break;
    assert(qf < nq);
    float prio = 1.0f; VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi };
    assert(vkCreateDevice(pd, &dci, NULL, &dev) == VK_SUCCESS); vkGetDeviceQueue(dev, qf, 0, &q);
    VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = qf, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT }; assert(vkCreateCommandPool(dev, &cpi, NULL, &pool) == VK_SUCCESS);
    run();
    vkDeviceWaitIdle(dev);
    printf("%s metal-ref-sampling-lavapipe (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
