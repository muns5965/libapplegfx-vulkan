/* Independent CPU-reference tests for two air2spv features, executed on a Vulkan device (lavapipe):
 *  (a) struct [[buffer(n)]] arguments indexed with a NON-ZERO / DYNAMIC FIRST GEP index (`getelementptr %S, ptr %buf, i64 N, i32 field ...`): constant 0/1/2, a dynamic thread
 *      index (read AND write), a first index computed from another expression, nested struct fields, a dynamic array element index, an array of struct-of-structs (stride);
 *  (b) `<4 x i32>` / `<3 x i32>` / `<2 x i32>` shufflevector (channel reorder, two-source select, splat-ish, narrowing) feeding scalar buffer stores and integer texture
 *      writes (air.write_texture_2d.{u,s}.v4i32 to a texture2d<uint|int, write>).
 * Every output element is compared with a CPU computation; any mismatch fails the test. Each translated module is also run through spirv-val when the tool is on PATH.
 * Fixtures tests/fixtures/air_gep_int_*.{ll,air.bc}: HAND-WRITTEN IR (llvm-as-18), NOT Apple output. Exit 77 (skip) without a Vulkan device / shaderInt64.
 * Env LAGFX_SHUFFLE_INT_OFF=1 (translator switch) disables the integer shufflevector typing: the shuffle cases are then expected to FAIL (negative control, see below).
 * SPDX-License-Identifier: MIT */
#include "air2spv/translate.h"
#include "air2spv/spv_reflect.h"
#include "air/bitcode_reader.h"
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)
#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { printf("FAIL %s:%d: %s = %d\n", __FILE__, __LINE__, #call, (int)r_); return 1; } } while (0)

static VkPhysicalDevice g_pd; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_qf;

static uint8_t *slurp(const char *name, size_t *n) {
    char path[512]; const char *dirs[] = { SRCDIR "/fixtures/", "tests/fixtures/", "../tests/fixtures/" };
    for (size_t d = 0; d < sizeof dirs / sizeof dirs[0]; d++) {
        snprintf(path, sizeof path, "%s%s", dirs[d], name);
        FILE *f = fopen(path, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)sz);
        if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
        fclose(f); *n = (size_t)sz; return b;
    }
    return NULL;
}
static uint32_t mem_type(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    return ~0u;
}
typedef struct { VkBuffer b; VkDeviceMemory m; uint32_t *p; size_t words; } buf_t;
static int mkbuf(buf_t *o, size_t words, VkBufferUsageFlags extra) {
    VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = words * 4, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | extra };
    VK(vkCreateBuffer(g_dev, &ci, NULL, &o->b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, o->b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VK(vkAllocateMemory(g_dev, &ai, NULL, &o->m)); VK(vkBindBufferMemory(g_dev, o->b, o->m, 0));
    void *p; VK(vkMapMemory(g_dev, o->m, 0, VK_WHOLE_SIZE, 0, &p)); o->p = p; o->words = words;
    memset(p, 0xEE, words * 4);
    return 0;
}
static void freebuf(buf_t *o) { vkDestroyBuffer(g_dev, o->b, NULL); vkFreeMemory(g_dev, o->m, NULL); }

/* spirv-val on the module when the tool exists (command -v); returns 0 = valid / tool absent, 1 = invalid */
static int spirv_val(const char *tag, const uint8_t *spv, size_t n) {
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) { printf("  (spirv-val not found: skipped for %s)\n", tag); return 0; }
    char path[] = "/tmp/air-gep-int-XXXXXX";
    int fd = mkstemp(path); if (fd < 0) return 0;
    if (write(fd, spv, n) != (ssize_t)n) { close(fd); unlink(path); return 0; }
    close(fd);
    char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s", path);
    int rc = system(cmd);
    unlink(path);
    if (rc != 0) printf("FAIL: spirv-val rejected %s (exit %d)\n", tag, rc);
    return rc != 0;
}

static int translate(const char *name, uint8_t **spv, size_t *n) {
    size_t an = 0; uint8_t *air = slurp(name, &an); CHECK(air, "fixture %s not found", name);
    lagfx_air_module_t *m = NULL;
    CHECK(lagfx_air_module_open(air, an, &m) == LAGFX_OK && m, "%s: module_open", name);
    *spv = NULL; *n = 0;
    lagfx_status_t st = lagfx_air2spv_translate_module(m, spv, n);
    CHECK(st == LAGFX_OK && *spv, "%s: translate = %d", name, (int)st);
    if (spirv_val(name, *spv, *n)) return 1;
    return 0;
}

/* texture target: 8x8 RGBA32 UINT/SINT storage image + a readback buffer; NULL for buffer-only kernels */
typedef struct { VkImage im; VkDeviceMemory m; VkImageView v; buf_t rb; VkFormat fmt; } img_t;

/* local = (lx, ly, 1); one workgroup. bufs[] are bound to the storage-buffer bindings in ascending binding order (the Metal buffer index order). */
static int run(const uint8_t *spv, size_t spv_n, buf_t *bufs, int nbufs, img_t *img, uint32_t lx, uint32_t ly) {
    lagfx_spv_binding_t rf[8]; size_t nrf = lagfx_spv_reflect_bindings(spv, spv_n, rf, 8);
    uint32_t bb[4]; int nb = 0; uint32_t ib = ~0u;
    for (size_t i = 0; i < nrf; i++) {
        if (rf[i].kind == LAGFX_SPV_BINDING_STORAGE_BUFFER) { CHECK(nb < 4, "too many buffers"); bb[nb++] = rf[i].binding; }
        else if (rf[i].kind == LAGFX_SPV_BINDING_STORAGE_IMAGE) ib = rf[i].binding;
        else printf("  note: unexpected binding kind %d at %u\n", (int)rf[i].kind, rf[i].binding);
    }
    for (int i = 0; i < nb; i++) for (int j = i + 1; j < nb; j++) if (bb[j] < bb[i]) { uint32_t t = bb[i]; bb[i] = bb[j]; bb[j] = t; }
    CHECK(nb == nbufs, "reflected %d storage buffers, expected %d", nb, nbufs);
    CHECK((ib != ~0u) == (img != NULL), "storage image presence mismatch (binding %u)", ib);
    VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = spv_n, .pCode = (const uint32_t *)(const void *)spv };
    VkShaderModule sm; VK(vkCreateShaderModule(g_dev, &smi, NULL, &sm));
    VkDescriptorSetLayoutBinding lb[5]; uint32_t nl = 0;
    for (int i = 0; i < nb; i++) lb[nl++] = (VkDescriptorSetLayoutBinding){ bb[i], VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    if (img) lb[nl++] = (VkDescriptorSetLayoutBinding){ ib, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = nl, .pBindings = lb };
    VkDescriptorSetLayout dl; VK(vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &dl));
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dl };
    VkPipelineLayout pl; VK(vkCreatePipelineLayout(g_dev, &pli, NULL, &pl));
    uint32_t sv[3] = { lx, ly, 1 };
    VkSpecializationMapEntry sme[3] = { { 0, 0, 4 }, { 1, 4, 4 }, { 2, 8, 4 } };
    VkSpecializationInfo si = { 3, sme, sizeof sv, sv };
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pl,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main", .pSpecializationInfo = &si } };
    VkPipeline pipe; VK(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1 } };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps };
    VkDescriptorPool dp; VK(vkCreateDescriptorPool(g_dev, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dl };
    VkDescriptorSet ds; VK(vkAllocateDescriptorSets(g_dev, &dai, &ds));
    VkDescriptorBufferInfo dbi[4]; VkWriteDescriptorSet wr[5]; uint32_t nw = 0;
    for (int i = 0; i < nb; i++) {
        dbi[i] = (VkDescriptorBufferInfo){ bufs[i].b, 0, VK_WHOLE_SIZE };
        wr[nw++] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = bb[i], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbi[i] };
    }
    VkDescriptorImageInfo dii = { VK_NULL_HANDLE, img ? img->v : VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL };
    if (img) wr[nw++] = (VkWriteDescriptorSet){ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = ib, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &dii };
    vkUpdateDescriptorSets(g_dev, nw, wr, 0, NULL);
    VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = g_qf };
    VkCommandPool cp; VK(vkCreateCommandPool(g_dev, &cpci, NULL, &cp));
    VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; VK(vkAllocateCommandBuffers(g_dev, &cai, &cb));
    VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VK(vkBeginCommandBuffer(cb, &cbi));
    if (img) {
        VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img->im, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cb, 1, 1, 1);
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    if (img) {
        VkBufferImageCopy rg = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { 8, 8, 1 } };
        vkCmdCopyImageToBuffer(cb, img->im, VK_IMAGE_LAYOUT_GENERAL, img->rb.b, 1, &rg);
        VkMemoryBarrier hb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, NULL, 0, NULL);
    }
    VK(vkEndCommandBuffer(cb));
    VkSubmitInfo sub = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    VK(vkQueueSubmit(g_q, 1, &sub, VK_NULL_HANDLE)); VK(vkQueueWaitIdle(g_q));
    vkDestroyCommandPool(g_dev, cp, NULL); vkDestroyDescriptorPool(g_dev, dp, NULL); vkDestroyPipeline(g_dev, pipe, NULL); vkDestroyPipelineLayout(g_dev, pl, NULL);
    vkDestroyDescriptorSetLayout(g_dev, dl, NULL); vkDestroyShaderModule(g_dev, sm, NULL);
    return 0;
}

static int mkimg(img_t *o, VkFormat fmt) {
    o->fmt = fmt;
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt, .extent = { 8, 8, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VK(vkCreateImage(g_dev, &ci, NULL, &o->im));
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, o->im, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mem_type(mr.memoryTypeBits, 0) };
    VK(vkAllocateMemory(g_dev, &ai, NULL, &o->m)); VK(vkBindImageMemory(g_dev, o->im, o->m, 0));
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->im, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VK(vkCreateImageView(g_dev, &vi, NULL, &o->v));
    return mkbuf(&o->rb, 8 * 8 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
}

/* deterministic "random" word with arbitrary bit patterns (NaN-like patterns included) */
static uint32_t hw(uint32_t a, uint32_t b) { uint32_t x = (a * 0x9E3779B1u) ^ (b * 0x85EBCA6Bu) ^ 0xC2B2AE35u; x ^= x >> 15; x *= 0x2C1B3C6Du; x ^= x >> 12; x *= 0x297A2D39u; x ^= x >> 15; return x; }
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

/* struct S { uint a; float f; struct { uint x, y; } n; uint arr[3]; }  -> 7 words: a f nx ny arr0 arr1 arr2 */
enum { S_A = 0, S_F = 1, S_NX = 2, S_NY = 3, S_ARR = 4, S_W = 7 };
static void fill_S(uint32_t *s, uint32_t k) {
    s[S_A] = hw(k, 1); s[S_F] = fbits((float)k * 1.5f + 0.25f); s[S_NX] = hw(k, 3); s[S_NY] = hw(k, 4);
    for (uint32_t j = 0; j < 3; j++) s[S_ARR + j] = hw(k, 5 + j);
}

static int cmp_words(const char *what, const uint32_t *got, const uint32_t *want, size_t n) {
    int bad = 0;
    for (size_t i = 0; i < n; i++) if (got[i] != want[i]) { if (bad++ < 6) printf("  %s: word %zu = 0x%08x, expected 0x%08x\n", what, i, got[i], want[i]); }
    CHECK(bad == 0, "%s: %d of %zu words mismatch", what, bad, n);
    return 0;
}

/* ---- (a) constant first index 0/1/2 ---- */
static int t_const(void) {
    uint8_t *spv; size_t sn; if (translate("air_gep_int_const.air.bc", &spv, &sn)) return 1;
    buf_t in, out; if (mkbuf(&in, 8 * S_W, 0) || mkbuf(&out, 12, 0)) return 1;
    for (uint32_t k = 0; k < 8; k++) fill_S(in.p + k * S_W, k);
    if (run(spv, sn, (buf_t[]){ in, out }, 2, NULL, 1, 1)) return 1;
    uint32_t want[12];
    for (uint32_t n = 0; n < 3; n++) { const uint32_t *s = in.p + n * S_W; want[n * 4] = s[S_A]; want[n * 4 + 1] = s[S_NY]; want[n * 4 + 2] = s[S_ARR + 2]; want[n * 4 + 3] = s[S_F]; }
    if (cmp_words("const-first-index", out.p, want, 12)) return 1;
    printf("PASS: struct buffer arg, constant first GEP index 0/1/2 (+ nested field, array element, float) matches the CPU reference\n");
    freebuf(&in); freebuf(&out); free(spv); return 0;
}

/* ---- (a) dynamic first index, reads and writes, dynamic array index, computed first index ---- */
static int t_dyn(void) {
    uint8_t *spv; size_t sn; if (translate("air_gep_int_dyn.air.bc", &spv, &sn)) return 1;
    buf_t in, out; if (mkbuf(&in, 8 * S_W, 0) || mkbuf(&out, 8 * S_W, 0)) return 1;
    for (uint32_t k = 0; k < 8; k++) fill_S(in.p + k * S_W, k);
    if (run(spv, sn, (buf_t[]){ in, out }, 2, NULL, 8, 1)) return 1;
    uint32_t want[8 * S_W]; memset(want, 0xEE, sizeof want);
    for (uint32_t t = 0; t < 8; t++) {
        const uint32_t *s = in.p + t * S_W, *s1 = in.p + ((t + 1) & 7) * S_W; uint32_t *o = want + t * S_W, m = t % 3;
        o[S_A] = s1[S_A]; o[S_NX] = s[S_ARR + m]; o[S_ARR + m] = s[S_NY] + t;
        float f; memcpy(&f, &s[S_F], 4); o[S_F] = fbits(f * 2.0f);
    }
    if (cmp_words("dynamic-first-index (full out struct array incl. untouched fields)", out.p, want, 8 * S_W)) return 1;
    printf("PASS: struct buffer arg, DYNAMIC first GEP index (tid, (tid+1)&7) for loads and stores, dynamic array element, nested field: all 8 structs match, untouched fields intact\n");
    freebuf(&in); freebuf(&out); free(spv); return 0;
}

/* ---- (a) struct of structs, array stride 56 ---- */
static int t_nest_fx(const char *fx) {
    uint8_t *spv; size_t sn; if (translate(fx, &spv, &sn)) return 1;
    buf_t in, out; if (mkbuf(&in, 8 * 2 * S_W, 0) || mkbuf(&out, 8 * 4, 0)) return 1;
    for (uint32_t k = 0; k < 16; k++) fill_S(in.p + k * S_W, k);   /* T[t] = { S[2t], S[2t+1] } */
    if (run(spv, sn, (buf_t[]){ in, out }, 2, NULL, 8, 1)) return 1;
    uint32_t want[32];
    for (uint32_t t = 0; t < 8; t++) {
        const uint32_t *s0 = in.p + (2 * t) * S_W, *s1 = in.p + (2 * t + 1) * S_W;
        want[t * 4] = s1[S_ARR + 1]; want[t * 4 + 1] = s1[S_NX]; want[t * 4 + 2] = s0[S_ARR + t % 3]; want[t * 4 + 3] = s1[S_A];
    }
    if (cmp_words("nested-struct-array", out.p, want, 32)) return 1;
    printf("PASS: array of struct-of-structs (stride 56), dynamic first index, .s1.arr[1] / .s1.n.x / .s0.arr[tid%%3] / .s1.a match the CPU reference\n");
    freebuf(&in); freebuf(&out); free(spv); return 0;
}

static int t_nest(void) { return t_nest_fx("air_gep_int_nest.air.bc"); }
/* the same module left with OPAQUE pointers (llvm-as output, no pointee on the buffer argument): must give the same result or be refused, never a silently wrong store/load */
static int t_nest_opaque(void) { return t_nest_fx("air_gep_int_nest_opaque.air.bc"); }

/* ---- (b) integer shufflevector -> scalar buffer stores ---- */
static int t_shuf_buf(void) {
    uint8_t *spv; size_t sn; if (translate("air_gep_int_shuf_buf.air.bc", &spv, &sn)) return 1;
    buf_t in, out; if (mkbuf(&in, 8 * 8, 0) || mkbuf(&out, 8 * 16, 0)) return 1;
    for (uint32_t i = 0; i < 64; i++) in.p[i] = hw(i, 77);
    in.p[0] = 0x7fc00001u; in.p[1] = 0xffc00000u; in.p[2] = 0x7f800001u; in.p[3] = 0x80000000u;   /* NaN / -0 patterns must survive (a float-typed shuffle may canonicalise them) */
    in.p[4] = 0x7fffffffu; in.p[5] = 0xfffffffeu; in.p[6] = 0x7fa5a5a5u; in.p[7] = 0x00000001u;
    if (run(spv, sn, (buf_t[]){ in, out }, 2, NULL, 8, 1)) return 1;
    uint32_t want[8 * 16];
    for (uint32_t t = 0; t < 8; t++) {
        const uint32_t *v = in.p + t * 8, *w = v + 4; uint32_t *o = want + t * 16;
        for (int l = 0; l < 4; l++) o[l] = v[3 - l];
        o[4] = v[0]; o[5] = w[1]; o[6] = v[2]; o[7] = w[3];
        o[8] = w[1]; o[9] = w[1]; o[10] = w[3]; o[11] = w[3];
        o[12] = v[2]; o[13] = v[0]; o[14] = v[1];
        o[15] = w[3] ^ w[1];
    }
    if (cmp_words("int-shufflevector->buffer", out.p, want, 8 * 16)) return 1;
    printf("PASS: <4 x i32> shufflevector (reverse, two-source select, <1,1,3,3>, 3-lane, 2-lane) -> scalar stores match the CPU reference incl. NaN-pattern words\n");
    freebuf(&in); freebuf(&out); free(spv); return 0;
}

/* ---- (b) integer shufflevector -> integer texture write ---- */
static int t_shuf_tex(int sgn) {
    const char *fx = sgn ? "air_gep_int_shuf_tex_s.air.bc" : "air_gep_int_shuf_tex_u.air.bc";
    uint8_t *spv; size_t sn; if (translate(fx, &spv, &sn)) return 1;
    buf_t in; img_t im; if (mkbuf(&in, 64 * 4, 0) || mkimg(&im, sgn ? VK_FORMAT_R32G32B32A32_SINT : VK_FORMAT_R32G32B32A32_UINT)) return 1;
    for (uint32_t i = 0; i < 256; i++) in.p[i] = hw(i, 99);
    in.p[0] = 0x80000000u; in.p[1] = 0x7fffffffu; in.p[2] = 0xffffffffu; in.p[3] = 0x00000001u;
    if (run(spv, sn, (buf_t[]){ in }, 1, &im, 8, 8)) return 1;
    uint32_t want[256];
    for (uint32_t y = 0; y < 8; y++) for (uint32_t x = 0; x < 8; x++) {
        uint32_t lin = y * 8 + x; const uint32_t *v = in.p + lin * 4; uint32_t *o = want + lin * 4;
        if (lin & 1) { o[0] = v[2]; o[1] = v[0]; o[2] = v[3]; o[3] = v[1]; }
        else { o[0] = v[0]; o[1] = 0xfffffffdu; o[2] = v[2]; o[3] = 0xfffffffbu; }   /* -3, -5 from the constant second source */
    }
    if (cmp_words(sgn ? "int-shufflevector->texture2d<int>" : "int-shufflevector->texture2d<uint>", im.rb.p, want, 256)) return 1;
    printf("PASS: <4 x i32> shufflevector (channel reorder <2,0,3,1> and two-source select with a constant vector) -> air.write_texture_2d.%c.v4i32 (%s) matches the CPU reference on all 64 texels\n", sgn ? 's' : 'u', sgn ? "R32G32B32A32_SINT" : "R32G32B32A32_UINT");
    freebuf(&in); freebuf(&im.rb); vkDestroyImageView(g_dev, im.v, NULL); vkDestroyImage(g_dev, im.im, NULL); vkFreeMemory(g_dev, im.m, NULL); free(spv); return 0;
}

int main(void) {
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "air-gep-int", .apiVersion = VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst; if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS) { puts("SKIP: no Vulkan 1.3 instance"); return 77; }
    uint32_t nd = 0; vkEnumeratePhysicalDevices(inst, &nd, NULL); if (!nd) { puts("SKIP: no Vulkan device"); return 77; }
    VkPhysicalDevice *pds = malloc(nd * sizeof *pds); vkEnumeratePhysicalDevices(inst, &nd, pds); g_pd = pds[0];
    for (uint32_t i = 0; i < nd; i++) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pds[i], &p); if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) { g_pd = pds[i]; break; } }
    free(pds);
    VkPhysicalDeviceFeatures f; vkGetPhysicalDeviceFeatures(g_pd, &f);
    if (!f.shaderInt64) { puts("SKIP: device lacks shaderInt64"); return 77; }
    if (!f.shaderStorageImageWriteWithoutFormat) { puts("SKIP: device lacks shaderStorageImageWriteWithoutFormat"); return 77; }
    float prio = 1.0f; uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, NULL);
    VkQueueFamilyProperties *qp = malloc(nq * sizeof *qp); vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, qp);
    g_qf = ~0u; for (uint32_t i = 0; i < nq; i++) if (qp[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { g_qf = i; break; }
    free(qp); CHECK(g_qf != ~0u, "no compute queue");
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qf, .queueCount = 1, .pQueuePriorities = &prio };
    VkPhysicalDeviceFeatures en = { .shaderInt64 = VK_TRUE, .shaderStorageImageWriteWithoutFormat = VK_TRUE, .shaderInt16 = f.shaderInt16 };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci, .pEnabledFeatures = &en };
    VK(vkCreateDevice(g_pd, &dci, NULL, &g_dev)); vkGetDeviceQueue(g_dev, g_qf, 0, &g_q);
    int rc = 0;
    /* run every case (do not stop at the first failure: the negative control wants the per-case picture) */
    int (*cases[])(void) = { t_const, t_dyn, t_nest, t_nest_opaque, t_shuf_buf };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) rc |= cases[i]();
    rc |= t_shuf_tex(0);
    rc |= t_shuf_tex(1);
    vkDestroyDevice(g_dev, NULL);
    return rc ? 1 : 0;
}
