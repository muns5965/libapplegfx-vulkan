/* spv-pixel-equiv: PIXEL equivalence of two SPIR-V translations of the same captured AIR pair, on lavapipe (or whatever Vulkan device lagfx_vk_init picks).
 *
 *   usage: spv-pixel-equiv <bundle dir> <vsA.spv> <fsA.spv> <vsB.spv> <fsB.spv> [--seeds N] [--seed0 N] [--profile 0..5] [--size W] [--probe probe.spv] [--dump <dir>] [--cfg0 <52B hex>] [--allow-subset]
 *
 * The bundle (pipefail_<hash>/, state file) supplies the pipeline state (colour formats, blend, input attachments); its own SPIR-V is NOT used. Both pairs are built
 * with the descriptor layout derived from pair A (pair B's table must derive to the same key). Per seed a deterministic synthetic input set is generated
 * (xorshift64): storage buffers (mixture of floats / packed halves / small ints / zeros), 2D / 3D textures (dimensionality from the SPIR-V), samplers, initial contents of
 * every colour attachment (read back through the input attachments = framebuffer fetch), and a full-target quad for the vertex stage's buffer fetch (see fill_vs()).
 * Four draws per seed: (vsA,fsA) (vsB,fsB) (vsA,fsB) (vsB,fsA); the cross draws isolate the FRAGMENT module (same vertex outputs). Plus two controls: (vsA,fsA) run twice
 * (determinism) and (vsA,fsA) vs the next seed's input (sensitivity). Output is compared per pixel, per attachment, bitwise and as values (max abs diff, NaN / Inf counts).
 * Deliberate deviation from the capture: the topology is TRIANGLE_LIST (the capture's line list would leave nearly every pixel untouched). SPDX-License-Identifier: MIT */
#include "air2spv/spv_reflect.h"
#include "vulkan/command.h"
#include "vulkan/descriptor_layout.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include "vulkan/pipeline_bundle.h"
#include "vulkan/render_pass.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NC 2u
#define MAXB 64u

typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; } img_t;
typedef struct { VkBuffer buf; VkDeviceMemory mem; uint8_t *map; size_t n; } buf_t;

static struct lagfx_vk_state *g_vk;
static uint64_t g_rng;
static uint32_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (uint32_t)(g_rng >> 16); }
static float rndf(void) { return (float)(rnd() & 0xffffffu) / 16777216.f; }

static uint8_t *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long s = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)s);
    if (!b || fread(b, 1, (size_t)s, f) != (size_t)s) { fclose(f); free(b); return NULL; }
    fclose(f); *n = (size_t)s; return b;
}
static uint16_t f2h(float f) {
    union { float f; uint32_t u; } v = { f };
    uint32_t s = (v.u >> 16) & 0x8000u; int e = (int)((v.u >> 23) & 0xff) - 127 + 15; uint32_t m = v.u & 0x7fffffu;
    if (e <= 0) return (uint16_t)s;
    if (e >= 31) return (uint16_t)(s | 0x7c00u);
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}
static float h2f(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023; float r;
    if (e == 0) r = ldexpf((float)m, -24); else if (e == 31) r = m ? NAN : INFINITY; else r = ldexpf((float)(m | 1024), (int)e - 25);
    return s ? -r : r;
}
static bool find_mem(uint32_t bits, VkMemoryPropertyFlags want, uint32_t *o) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_vk->phys_device, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) { *o = i; return true; }
    return false;
}
static bool mkbuf(size_t n, VkBufferUsageFlags u, buf_t *b) {
    memset(b, 0, sizeof *b); b->n = n;
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(g_vk->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_vk->device, b->buf, &mr);
    uint32_t mt; if (!find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &mt)) return false;
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
    if (vkAllocateMemory(g_vk->device, &ai, NULL, &b->mem) != VK_SUCCESS || vkBindBufferMemory(g_vk->device, b->buf, b->mem, 0) != VK_SUCCESS) return false;
    if (vkMapMemory(g_vk->device, b->mem, 0, VK_WHOLE_SIZE, 0, (void **)&b->map) != VK_SUCCESS) return false;
    memset(b->map, 0, n); return true;
}
static void rmbuf(buf_t *b) { if (b->buf) { vkUnmapMemory(g_vk->device, b->mem); vkDestroyBuffer(g_vk->device, b->buf, NULL); vkFreeMemory(g_vk->device, b->mem, NULL); } memset(b, 0, sizeof *b); }
static bool mkimg(VkImageType t, VkFormat f, uint32_t w, uint32_t h, uint32_t d, VkImageUsageFlags u, img_t *o) {
    memset(o, 0, sizeof *o);
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = t, .format = f, .extent = { w, h, d }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                             .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u, .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    if (vkCreateImage(g_vk->device, &ci, NULL, &o->img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_vk->device, o->img, &mr);
    uint32_t mt; if (!find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &mt) && !find_mem(mr.memoryTypeBits, 0, &mt)) return false;
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
    if (vkAllocateMemory(g_vk->device, &ai, NULL, &o->mem) != VK_SUCCESS || vkBindImageMemory(g_vk->device, o->img, o->mem, 0) != VK_SUCCESS) return false;
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = t == VK_IMAGE_TYPE_3D ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D, .format = f,
                                 .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    return vkCreateImageView(g_vk->device, &vi, NULL, &o->view) == VK_SUCCESS;
}
static void rmimg(img_t *o) { if (o->view) vkDestroyImageView(g_vk->device, o->view, NULL); if (o->img) vkDestroyImage(g_vk->device, o->img, NULL); if (o->mem) vkFreeMemory(g_vk->device, o->mem, NULL); memset(o, 0, sizeof *o); }
static void bar(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

/* storage-buffer content profiles: 0..3 word-wise mixtures, 4 = bytes drawn from {0,1,2,3} (enum-like flag bytes), 5 = bytes 0..255 for the first 256 bytes then the word mixture (the parameter structs of the
 * fragment shader are byte structs: flag bytes select the code paths) */
static void fill_words(uint8_t *p, size_t n, int profile) {
    if (profile >= 4) {
        for (size_t o = 0; o < n && o < 256; o++) p[o] = profile == 4 ? (uint8_t)(rnd() % 4) : (uint8_t)rnd();
        if (profile == 4) { for (size_t o = 256; o + 4 <= n; o += 4) { float f = rndf() * 1.5f; uint32_t w, r = rnd() % 100; memcpy(&w, &f, 4); if (r < 20) w = 0; memcpy(p + o, &w, 4); } return; }
        p += 256, n = n > 256 ? n - 256 : 0; profile = 0;
    }
    for (size_t o = 0; o + 4 <= n; o += 4) {
        uint32_t r = rnd() % 100, w;
        switch (profile) {
        case 1: { float f = rndf() * 1.5f; memcpy(&w, &f, 4); if (r < 10) w = 0; } break;          /* floats only (10% zero) */
        case 2: w = r < 15 ? 0 : rnd() % 16; break;                                                  /* small integers only */
        case 3: w = 0; if (r < 3) w = rnd() % 4; break;                                              /* mostly zero */
        default:
            if (r < 45) { float f = rndf() * 1.5f; memcpy(&w, &f, 4); }
            else if (r < 65) w = (uint32_t)f2h(rndf() * 1.5f) | ((uint32_t)f2h(rndf() * 1.5f) << 16);
            else if (r < 90) w = rnd() % 16; else w = 0;
        }
        memcpy(p + o, &w, 4);
    }
}
/* Vertex-stage inputs of the captured shader (binding 0 = vertex buffer fetch in 3 layouts selected by byte[2] of binding 1; 2 = matrix; 3/4 = uv scale+offset). Derived from the
 * SPIR-V of the vertex module (see the report): the matrix is the identity so the quad below is the clip-space position. */
static void fill_vs(buf_t *b0, buf_t *b1, buf_t *b2, buf_t *b3, buf_t *b4, uint32_t seed) {
    static const float q[6][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } };
    uint32_t mode = (seed / 3) % 3;
    b1->map[0] = (uint8_t)(seed % 3); b1->map[1] = (uint8_t)((seed / 9) % 3); b1->map[2] = (uint8_t)mode;   /* struct {uchar flags[2]; uchar mode; uchar x;} */
    const float id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    memcpy(b2->map, id, 64);
    for (int k = 0; k < 8; k++) { float v = k % 4 < 2 ? 0.5f + rndf() : (rndf() - 0.5f) * 0.5f; memcpy(b3->map + k * 4, &v, 4); v = k % 4 < 2 ? 0.5f + rndf() : (rndf() - 0.5f) * 0.5f; memcpy(b4->map + k * 4, &v, 4); }
    for (int v = 0; v < 6; v++) {
        uint8_t *p;
        if (mode == 0) { p = b0->map + v * 48; float pos[4] = { q[v][0], q[v][1], 0.5f, 1.f }; memcpy(p, pos, 16); float uv[4] = { (q[v][0] + 1) * .5f, (q[v][1] + 1) * .5f, rndf(), rndf() }; memcpy(p + 16, uv, 16);
            uint16_t h[4] = { f2h(rndf()), f2h(rndf()), f2h(rndf()), f2h(rndf()) }; memcpy(p + 32, h, 8); }
        else if (mode == 1) { p = b0->map + v * 16; memcpy(p, q[v], 8); uint16_t h[4] = { f2h(rndf()), f2h(rndf()), f2h(rndf()), f2h(rndf()) }; memcpy(p + 8, h, 8); }
        else { p = b0->map + v * 16; memcpy(p, q[v], 8); float f = rndf(); memcpy(p + 8, &f, 4); uint32_t c = rnd(); memcpy(p + 12, &c, 4); }
    }
}

typedef struct { VkDescriptorSetLayoutBinding b[LAGFX_LAYOUT_MAX_BINDINGS]; uint32_t n; VkDescriptorSetLayout dsl; VkPipelineLayout pl; lagfx_spv_binding_t rb[LAGFX_LAYOUT_MAX_BINDINGS]; size_t nrb; } lay_t;

static VkPipeline build(const lagfx_bundle_t *bn, const lay_t *ly, const uint8_t *vs, size_t vsn, const uint8_t *fs, size_t fsn) {
    VkShaderModule vm = 0, fm = 0; VkPipeline pl = 0;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vsn, .pCode = (const uint32_t *)vs };
    if (vkCreateShaderModule(g_vk->device, &ci, NULL, &vm) != VK_SUCCESS) return 0;
    ci.codeSize = fsn, ci.pCode = (const uint32_t *)fs;
    if (vkCreateShaderModule(g_vk->device, &ci, NULL, &fm) != VK_SUCCESS) return 0;
    lagfx_pipeline_desc_t d = bn->desc;
    d.topology_plus1 = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST + 1u;   /* deliberate: see the header */
    d.vertex_shader = vm, d.fragment_shader = fm, d.layout = ly->pl, d.vertex_entry_point = bn->vs_entry, d.fragment_entry_point = bn->fs_entry;
    d.vertex_spv = (const uint32_t *)vs, d.vertex_spv_bytes = vsn, d.fragment_spv = (const uint32_t *)fs, d.fragment_spv_bytes = fsn, d.diag = NULL;
    lagfx_pipeline_bundle_suppress(1);
    lagfx_status_t st = lagfx_pipeline_build(g_vk->device, &d, &pl);
    lagfx_pipeline_bundle_suppress(0);
    if (st != LAGFX_OK) { fprintf(stderr, "pipeline build failed (status %d, VkResult %d)\n", (int)st, (int)lagfx_pipeline_build_last_result()); return 0; }
    return pl;
}

typedef struct { uint8_t *px[NC]; size_t n[NC]; } out_t;

typedef struct {
    uint32_t W, H;
    VkFormat fmt[NC];
    img_t col[NC];
    buf_t init[NC], rb;          /* initial contents (staging) / readback */
    buf_t sb[MAXB];              /* storage buffers by binding */
    img_t tex[MAXB];
    VkSampler smp[MAXB];
    VkDescriptorPool pool; VkDescriptorSet set;
    VkImageLayout col_layout;
    bool fetch;
} scene_t;

static size_t bpp(VkFormat f) { return f == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4; }

static bool draw(const lagfx_bundle_t *bn, const lay_t *ly, scene_t *sc, VkPipeline pl, out_t *out) {
    VkDevice dev = g_vk->device; VkCommandBuffer cb;
    if (lagfx_vk_cmdbuf_alloc(g_vk, &cb) != LAGFX_OK) return false;
    VkCommandBufferBeginInfo bgi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cb, &bgi);
    lagfx_render_desc_t rd; memset(&rd, 0, sizeof rd); rd.width = sc->W, rd.height = sc->H, rd.color_count = NC;
    for (uint32_t i = 0; i < NC; i++) {
        bar(cb, sc->col[i].img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { sc->W, sc->H, 1 } };
        vkCmdCopyBufferToImage(cb, sc->init[i].buf, sc->col[i].img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
        bar(cb, sc->col[i].img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, sc->col_layout);
        rd.color[i] = (lagfx_render_attachment_t){ .view = sc->col[i].view, .format = sc->fmt[i], .samples = VK_SAMPLE_COUNT_1_BIT, .layout = sc->col_layout, .load = VK_ATTACHMENT_LOAD_OP_LOAD, .store = VK_ATTACHMENT_STORE_OP_STORE };
    }
    if (sc->fetch) rd.fetch_mask = lagfx_legacy_fetch_mask(&rd);
    if (lagfx_vk_render_begin_desc(g_vk, cb, &rd) != LAGFX_OK) { fprintf(stderr, "render begin refused\n"); return false; }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl);
    VkViewport vp = { 0, 0, (float)sc->W, (float)sc->H, 0.f, 1.f }; VkRect2D scr = { { 0, 0 }, { sc->W, sc->H } };
    vkCmdSetViewport(cb, 0, 1, &vp), vkCmdSetScissor(cb, 0, 1, &scr);
    if (bn->desc.dyn_state) {
        if (!g_vk->have_eds) { fprintf(stderr, "needs extended dynamic state\n"); return false; }
        g_vk->eds.cull(cb, VK_CULL_MODE_NONE), g_vk->eds.front_face(cb, VK_FRONT_FACE_COUNTER_CLOCKWISE); vkCmdSetDepthBias(cb, 0.f, 0.f, 0.f);
    }
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, ly->pl, 0, 1, &sc->set, 0, NULL);
    vkCmdDraw(cb, 6, 1, 0, 0);
    lagfx_vk_render_end(g_vk, cb);
    for (uint32_t k = 0; k < NC; k++) {
        bar(cb, sc->col[k].img, sc->col_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy cp = { .bufferOffset = (VkDeviceSize)k * sc->W * sc->H * 8u, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { sc->W, sc->H, 1 } };
        vkCmdCopyImageToBuffer(cb, sc->col[k].img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sc->rb.buf, 1, &cp);
    }
    vkEndCommandBuffer(cb);
    VkFence fence; VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; vkCreateFence(dev, &fi, NULL, &fence);
    VkSubmitInfo sub = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    VkResult sr = lagfx_vk_queue_submit(g_vk, &sub, fence);
    if (sr != VK_SUCCESS) { fprintf(stderr, "submit failed %d\n", (int)sr); return false; }
    if (lagfx_vk_wait_bounded(g_vk, fence, 60ull * 1000000000ull) != LAGFX_VK_WAIT_OK) { fprintf(stderr, "fence wait failed / timeout\n"); return false; }
    for (uint32_t k = 0; k < NC; k++) {
        out->n[k] = (size_t)sc->W * sc->H * bpp(sc->fmt[k]); out->px[k] = malloc(out->n[k]);
        memcpy(out->px[k], sc->rb.map + (size_t)k * sc->W * sc->H * 8u, out->n[k]);
    }
    vkDestroyFence(dev, fence, NULL); lagfx_vk_cmdbuf_free(g_vk, cb);
    return true;
}
static void out_free(out_t *o) { for (uint32_t k = 0; k < NC; k++) free(o->px[k]); memset(o, 0, sizeof *o); }

typedef struct { uint32_t bit_px, nan_mismatch; double maxd; uint32_t nan_a, inf_a, nan_b, inf_b, total; } cmp_t;
static cmp_t compare(const scene_t *sc, const out_t *a, const out_t *b, uint32_t k) {
    cmp_t c; memset(&c, 0, sizeof c);
    size_t px = (size_t)sc->W * sc->H, s = bpp(sc->fmt[k]); c.total = (uint32_t)px;
    for (size_t i = 0; i < px; i++) {
        const uint8_t *pa = a->px[k] + i * s, *pb = b->px[k] + i * s;
        bool same = !memcmp(pa, pb, s); if (!same) c.bit_px++;
        for (size_t ch = 0; ch < (s == 8 ? 4u : 4u); ch++) {
            float x, y;
            if (s == 8) { uint16_t ha, hb; memcpy(&ha, pa + ch * 2, 2); memcpy(&hb, pb + ch * 2, 2); x = h2f(ha), y = h2f(hb); } else { x = pa[ch] / 255.f, y = pb[ch] / 255.f; }
            if (isnan(x)) c.nan_a++; else if (isinf(x)) c.inf_a++;
            if (isnan(y)) c.nan_b++; else if (isinf(y)) c.inf_b++;
            if (isnan(x) != isnan(y)) { c.nan_mismatch++; continue; }
            if (isnan(x)) continue;
            double d = isinf(x) || isinf(y) ? (x == y ? 0.0 : INFINITY) : fabs((double)x - (double)y);
            if (d > c.maxd) c.maxd = d;
        }
    }
    return c;
}
/* how much of the target did the draw change (vs the initial contents) and how varied is the output */
static void stats(const scene_t *sc, const out_t *o, uint32_t k, uint32_t *changed, uint32_t *distinct) {
    size_t px = (size_t)sc->W * sc->H, s = bpp(sc->fmt[k]); uint32_t ch = 0, ds = 0; const uint8_t *init = sc->init[k].map;
    for (size_t i = 0; i < px; i++) { if (memcmp(o->px[k] + i * s, init + i * s, s)) ch++; if (memcmp(o->px[k] + i * s, o->px[k], s)) ds++; }
    *changed = ch; *distinct = ds;
}
static void pgm_dump(const char *dir, const char *tag, const scene_t *sc, const out_t *o) {
    if (!dir) return;
    for (uint32_t k = 0; k < NC; k++) {
        char p[600]; snprintf(p, sizeof p, "%s/%s-c%u.ppm", dir, tag, k); FILE *f = fopen(p, "wb"); if (!f) continue;
        fprintf(f, "P6\n%u %u\n255\n", sc->W, sc->H); size_t s = bpp(sc->fmt[k]);
        for (size_t i = 0; i < (size_t)sc->W * sc->H; i++) for (int ch = 0; ch < 3; ch++) {
            float v; const uint8_t *pp = o->px[k] + i * s;
            if (s == 8) { uint16_t h; memcpy(&h, pp + ch * 2, 2); v = h2f(h); } else v = pp[(2 - ch)] / 255.f;   /* BGRA bytes */
            if (!(v == v)) v = 0; v = v < 0 ? 0 : v > 1 ? 1 : v; fputc((int)(v * 255.f + .5f), f);
        }
        fclose(f);
    }
}

int main(int argc, char **argv) {
    if (argc < 6) { fprintf(stderr, "usage: %s <bundle dir> <vsA.spv> <fsA.spv> <vsB.spv> <fsB.spv> [--seeds N] [--size W] [--dump dir]\n", argv[0]); return 2; }
    uint32_t nseeds = 9, W = 64; const char *dump = NULL, *probe = NULL, *cfg0 = NULL; int allow_subset = 0; int force_profile = -1; uint32_t seed0 = 0, n_nontriv = 0, n_nontriv_ident = 0;
    for (int i = 6; i < argc; i++) {
        if (!strcmp(argv[i], "--seeds") && i + 1 < argc) nseeds = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) W = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--profile") && i + 1 < argc) force_profile = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seed0") && i + 1 < argc) seed0 = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--probe") && i + 1 < argc) probe = argv[++i];
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
        else if (!strcmp(argv[i], "--cfg0") && i + 1 < argc) cfg0 = argv[++i];   /* fixed 52-byte FragmentShaderConfig written to fragment buffer 0 (binding 16) of every seed */
        else if (!strcmp(argv[i], "--allow-subset")) allow_subset = 1;      /* pair B may declare FEWER bindings than A (specialized module): every B binding must exist in A with the same kind */
    }
    uint32_t H = W;
    uint8_t *sp[4]; size_t sn[4];
    uint8_t cfg_bytes[52];
    if (cfg0) {
        if (strlen(cfg0) != 104) { fprintf(stderr, "--cfg0 needs exactly 104 hex digits (52 bytes), got %zu characters\n", strlen(cfg0)); return 2; }
        for (int q = 0; q < 52; q++) { unsigned v; char h[3] = { cfg0[2 * q], cfg0[2 * q + 1], 0 }; char *e = NULL; v = (unsigned)strtoul(h, &e, 16); if (!isxdigit((unsigned char)h[0]) || !isxdigit((unsigned char)h[1]) || *e) { fprintf(stderr, "--cfg0: not a hex digit pair at byte %d\n", q); return 2; } cfg_bytes[q] = (uint8_t)v; }
    }
    for (int i = 0; i < 4; i++) if (!(sp[i] = slurp(argv[2 + i], &sn[i]))) { fprintf(stderr, "cannot read %s\n", argv[2 + i]); return 2; }
    lagfx_bundle_t bn; char err[256];
    if (!lagfx_bundle_load(argv[1], &bn, err, sizeof err)) { fprintf(stderr, "bundle: %s\n", err); return 2; }
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    if (lagfx_vk_init(&g_vk, &dd) != LAGFX_OK || !g_vk) { fprintf(stderr, "no Vulkan\n"); return 2; }
    printf("device: %s (driver %s)\n", g_vk->phys_props.deviceName, g_vk->driver_name);
    printf("bundle: n_color=%u formats %d %d, raster_order_access=%d, blend_enable=%d, capture topology_plus1=%u (draws use TRIANGLE_LIST)\n", bn.desc.n_color, (int)bn.desc.color_formats[0], (int)bn.desc.color_formats[1],
           (int)bn.desc.raster_order_access, (int)bn.desc.blend_enable, (unsigned)bn.desc.topology_plus1);
    if (bn.desc.n_color != NC) { fprintf(stderr, "harness is written for 2 colour attachments\n"); return 2; }

    /* layout from pair A, table of pair B must have the same key */
    lay_t ly; memset(&ly, 0, sizeof ly);
    const uint8_t *blobsA[2] = { sp[0], sp[1] }, *blobsB[2] = { sp[2], sp[3] }; const size_t lnA[2] = { sn[0], sn[1] }, lnB[2] = { sn[2], sn[3] };
    lagfx_layout_info_t liA, liB; VkDescriptorSetLayoutBinding tmp[LAGFX_LAYOUT_MAX_BINDINGS]; uint32_t nb2 = 0;
    if (lagfx_layout_derive(blobsA, lnA, 2, ly.b, LAGFX_LAYOUT_MAX_BINDINGS, &ly.n, &liA) != LAGFX_OK || lagfx_layout_derive(blobsB, lnB, 2, tmp, LAGFX_LAYOUT_MAX_BINDINGS, &nb2, &liB) != LAGFX_OK) { fprintf(stderr, "layout derive failed\n"); return 2; }
    printf("layout: A %u bindings key %016llx, B %u bindings key %016llx -> %s\n", ly.n, (unsigned long long)liA.key, nb2, (unsigned long long)liB.key, liA.key == liB.key ? "IDENTICAL" : "DIFFERENT (aborting)");
    if (liA.key != liB.key) {
        if (!allow_subset) return 2;
        for (uint32_t i = 0; i < nb2; i++) {
            bool f = false;
            for (uint32_t j = 0; j < ly.n; j++) if (ly.b[j].binding == tmp[i].binding && ly.b[j].descriptorType == tmp[i].descriptorType && ly.b[j].descriptorCount == tmp[i].descriptorCount && (tmp[i].stageFlags & ~ly.b[j].stageFlags) == 0) f = true;
            if (!f) { fprintf(stderr, "B binding %u (type %d) is not in A's layout (binding/type/count/stage flags must match or be a subset)\n", tmp[i].binding, (int)tmp[i].descriptorType); return 2; }
        }
        printf("layout: B is a SUBSET of A (%u of %u bindings, same numbers and types) -> continuing\n", nb2, ly.n);
    }
    ly.nrb = lagfx_spv_reflect_bindings(sp[1], sn[1], ly.rb, LAGFX_LAYOUT_MAX_BINDINGS);
    VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = ly.n, .pBindings = ly.b };
    VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &ly.dsl };
    if (vkCreateDescriptorSetLayout(g_vk->device, &dl, NULL, &ly.dsl) != VK_SUCCESS || vkCreatePipelineLayout(g_vk->device, &plci, NULL, &ly.pl) != VK_SUCCESS) { fprintf(stderr, "layout create failed\n"); return 2; }

    VkPipeline pl[2][2];   /* [vs][fs] */
    for (int v = 0; v < 2; v++) for (int f = 0; f < 2; f++) { pl[v][f] = build(&bn, &ly, sp[v * 2], sn[v * 2], sp[f * 2 + 1], sn[f * 2 + 1]); if (!pl[v][f]) return 2; }
    printf("pipelines: 4 built (vsA/fsA, vsA/fsB, vsB/fsA, vsB/fsB)\n");
    VkPipeline ppl[2] = { 0, 0 }; uint8_t *psp = NULL; size_t psn = 0;   /* coverage probe: the same vertex modules with a fragment shader that writes 1.0 everywhere (--probe) */
    if (probe) { if (!(psp = slurp(probe, &psn))) return 2; for (int v = 0; v < 2; v++) if (!(ppl[v] = build(&bn, &ly, sp[v * 2], sn[v * 2], psp, psn))) return 2; }

    scene_t sc; memset(&sc, 0, sizeof sc); sc.W = W, sc.H = H;
    for (uint32_t i = 0; i < NC; i++) sc.fmt[i] = (VkFormat)bn.desc.color_formats[i];
    bool has_fetch = false; for (uint32_t i = 0; i < ly.n; i++) if (ly.b[i].descriptorType == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT) has_fetch = true;
    sc.fetch = has_fetch; sc.col_layout = has_fetch ? lagfx_vk_fetch_layout(g_vk) : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    for (uint32_t i = 0; i < NC; i++) {
        if (!mkimg(VK_IMAGE_TYPE_2D, sc.fmt[i], W, H, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, &sc.col[i]) ||
            !mkbuf((size_t)W * H * 8u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sc.init[i])) { fprintf(stderr, "colour target create failed\n"); return 2; }
    }
    if (!mkbuf((size_t)W * H * 8u * NC, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &sc.rb)) return 2;
    for (uint32_t i = 0; i < ly.n; i++) {
        const VkDescriptorSetLayoutBinding *b = &ly.b[i];
        if (b->binding >= MAXB) { fprintf(stderr, "binding %u too large\n", b->binding); return 2; }
        if (b->descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) { size_t n = b->binding == 0 ? 4096 : (b->binding < 5 ? 4096 : 256u * 1024u); if (!mkbuf(n, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &sc.sb[b->binding])) return 2; }
        else if (b->descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) {
            bool d3 = false; for (size_t k = 0; k < ly.nrb; k++) if (ly.rb[k].binding == b->binding && ly.rb[k].image_dim == 2) d3 = true;
            if (!mkimg(d3 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, d3 ? 4 : 16, d3 ? 4 : 16, d3 ? 4 : 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &sc.tex[b->binding])) { fprintf(stderr, "texture failed\n"); return 2; }
        } else if (b->descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) {
            uint32_t j = b->binding % 5; VkSamplerAddressMode am = j < 2 ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : j < 4 ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
            VkSamplerCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = j & 1 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR, .minFilter = j & 1 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR,
                                       .addressModeU = am, .addressModeV = am, .addressModeW = am };
            if (vkCreateSampler(g_vk->device, &si, NULL, &sc.smp[b->binding]) != VK_SUCCESS) return 2;
        }
    }
    VkDescriptorPoolSize ps[8]; uint32_t nps = 0;
    for (uint32_t i = 0; i < ly.n; i++) { uint32_t k = 0; for (; k < nps; k++) if (ps[k].type == ly.b[i].descriptorType) break; if (k == nps) ps[nps++] = (VkDescriptorPoolSize){ ly.b[i].descriptorType, 0 }; ps[k].descriptorCount += ly.b[i].descriptorCount; }
    VkDescriptorPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = nps, .pPoolSizes = ps };
    VkDescriptorSetAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorSetCount = 1, .pSetLayouts = &ly.dsl };
    if (vkCreateDescriptorPool(g_vk->device, &pi, NULL, &sc.pool) != VK_SUCCESS || (ai.descriptorPool = sc.pool, vkAllocateDescriptorSets(g_vk->device, &ai, &sc.set) != VK_SUCCESS)) return 2;
    for (uint32_t i = 0; i < ly.n; i++) {
        const VkDescriptorSetLayoutBinding *b = &ly.b[i]; VkDescriptorBufferInfo bi; VkDescriptorImageInfo ii;
        VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sc.set, .dstBinding = b->binding, .descriptorCount = 1, .descriptorType = b->descriptorType };
        if (b->descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) { bi = (VkDescriptorBufferInfo){ sc.sb[b->binding].buf, 0, VK_WHOLE_SIZE }; w.pBufferInfo = &bi; }
        else if (b->descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) { ii = (VkDescriptorImageInfo){ .imageView = sc.tex[b->binding].view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL }; w.pImageInfo = &ii; }
        else if (b->descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) { ii = (VkDescriptorImageInfo){ .sampler = sc.smp[b->binding] }; w.pImageInfo = &ii; }
        else if (b->descriptorType == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT) {
            uint32_t role = 0; for (size_t k = 0; k < ly.nrb; k++) if (ly.rb[k].binding == b->binding && ly.rb[k].role_index < NC) role = ly.rb[k].role_index;
            ii = (VkDescriptorImageInfo){ .imageView = sc.col[role].view, .imageLayout = sc.col_layout }; w.pImageInfo = &ii;
        } else { fprintf(stderr, "descriptor type %d not modelled\n", (int)b->descriptorType); return 2; }
        vkUpdateDescriptorSets(g_vk->device, 1, &w, 0, NULL);
    }

    /* seeds */
    printf("\n%-5s %-4s %-7s | %-22s | %-9s %-8s %-9s %-7s %-7s | notes\n", "seed", "prof", "att", "comparison", "bitdiffpx", "of", "maxabs", "NaN a/b", "Inf a/b", "");
    uint32_t n_cmp = 0, n_ident = 0, n_fail = 0; double worst = 0; uint32_t worst_px = 0;
    for (uint32_t seed = seed0; seed < seed0 + nseeds; seed++) {
        out_t o[2][2], ctl; memset(o, 0, sizeof o); memset(&ctl, 0, sizeof ctl);
        int profile = force_profile >= 0 ? force_profile : (int)(seed % 6);
        g_rng = 0x9e3779b97f4a7c15ull * (seed + 1) ^ 0xdeadbeefcafeull; for (int i = 0; i < 8; i++) rnd();
        for (uint32_t i = 0; i < ly.n; i++) {
            const VkDescriptorSetLayoutBinding *b = &ly.b[i];
            if (b->descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && b->binding >= 16) fill_words(sc.sb[b->binding].map, sc.sb[b->binding].n, profile);
        }
        if (cfg0) { bool put = false; for (uint32_t i = 0; i < ly.n; i++) if (ly.b[i].binding == 16 && ly.b[i].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && sc.sb[16].map && sc.sb[16].n >= 52) { memcpy(sc.sb[16].map, cfg_bytes, 52); put = true; }
                    if (!put) { fprintf(stderr, "--cfg0: layout A has no storage buffer at binding 16 of >= 52 bytes\n"); return 2; } }
        for (uint32_t b = 0; b < 5; b++) memset(sc.sb[b].map, 0, sc.sb[b].n);
        fill_vs(&sc.sb[0], &sc.sb[1], &sc.sb[2], &sc.sb[3], &sc.sb[4], seed);
        for (uint32_t k = 0; k < NC; k++) {
            if (bpp(sc.fmt[k]) == 8) { for (size_t i = 0; i < (size_t)W * H * 4; i++) { uint16_t h = f2h(rndf()); memcpy(sc.init[k].map + i * 2, &h, 2); } }
            else for (size_t i = 0; i < (size_t)W * H * 4; i++) sc.init[k].map[i] = (uint8_t)rnd();
        }
        /* textures: upload now (separate submit) */
        {
            VkCommandBuffer cb; lagfx_vk_cmdbuf_alloc(g_vk, &cb); VkCommandBufferBeginInfo bgi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
            vkBeginCommandBuffer(cb, &bgi); buf_t stg[MAXB]; memset(stg, 0, sizeof stg);
            for (uint32_t i = 0; i < ly.n; i++) if (ly.b[i].descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) {
                uint32_t bd = ly.b[i].binding; bool d3 = false; for (size_t k = 0; k < ly.nrb; k++) if (ly.rb[k].binding == bd && ly.rb[k].image_dim == 2) d3 = true;
                uint32_t e = d3 ? 4 : 16, dz = d3 ? 4 : 1; size_t n = (size_t)e * e * dz * 4;
                mkbuf(n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &stg[bd]); for (size_t q = 0; q < n; q++) stg[bd].map[q] = (uint8_t)rnd();
                bar(cb, sc.tex[bd].img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { e, e, dz } };
                vkCmdCopyBufferToImage(cb, stg[bd].buf, sc.tex[bd].img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
                bar(cb, sc.tex[bd].img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
            }
            vkEndCommandBuffer(cb); VkFence fe; VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; vkCreateFence(g_vk->device, &fi, NULL, &fe);
            VkSubmitInfo sub = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
            lagfx_vk_queue_submit(g_vk, &sub, fe); lagfx_vk_wait_bounded(g_vk, fe, 60ull * 1000000000ull); vkDestroyFence(g_vk->device, fe, NULL); lagfx_vk_cmdbuf_free(g_vk, cb);
            for (uint32_t i = 0; i < MAXB; i++) rmbuf(&stg[i]);
        }
        bool ok = true;
        if (probe) for (int v = 0; v < 2; v++) {   /* how many pixels does each vertex module cover (value 1.0 in every channel of attachment 0) */
            out_t po; memset(&po, 0, sizeof po); if (!draw(&bn, &ly, &sc, ppl[v], &po)) { ok = false; break; }
            uint32_t cov = 0; for (size_t i = 0; i < (size_t)W * H; i++) { const uint8_t *q = po.px[0] + i * 4; if (q[0] == 255 && q[1] == 255 && q[2] == 255 && q[3] == 255) cov++; }
            printf("seed %u vs%c coverage probe: %u of %u pixels covered by the quad\n", seed, v ? 'B' : 'A', cov, W * H); out_free(&po);
        }
        for (int v = 0; v < 2; v++) for (int f = 0; f < 2; f++) ok = ok && draw(&bn, &ly, &sc, pl[v][f], &o[v][f]);
        ok = ok && draw(&bn, &ly, &sc, pl[0][0], &ctl);   /* determinism control: A again */
        if (!ok) { printf("seed %u: DRAW FAILED\n", seed); n_fail++; break; }
        static out_t prevA; static bool have_prev = false;
        {
            struct { const char *name; out_t *x, *y; } cs[] = { { "A:A-vs-A(rerun)", &o[0][0], &ctl }, { "PAIR A vs B", &o[0][0], &o[1][1] }, { "FS-only (vsA)", &o[0][0], &o[0][1] }, { "FS-only (vsB)", &o[1][0], &o[1][1] }, { "VS-only (fsA)", &o[0][0], &o[1][0] } };
            for (uint32_t k = 0; k < NC; k++) {
                uint32_t chg, dis; stats(&sc, &o[0][0], k, &chg, &dis);
                uint32_t chg1, dis1; stats(&sc, &o[1][1], k, &chg1, &dis1);
                char hx[40] = ""; for (size_t q = 0; q < bpp(sc.fmt[k]); q++) snprintf(hx + q * 2, 3, "%02x", o[0][0].px[k][((size_t)(H / 2) * W + W / 2) * bpp(sc.fmt[k]) + q]);
                char hy[40] = ""; for (size_t q = 0; q < bpp(sc.fmt[k]); q++) snprintf(hy + q * 2, 3, "%02x", o[1][1].px[k][((size_t)(H / 2) * W + W / 2) * bpp(sc.fmt[k]) + q]);
                printf("%-5u %-4d c%u      | output stats           | A: %u/%u px changed vs initial, %u differ from px0; B: %u changed, %u differ from px0; A centre px %s; B centre px %s\n", seed, profile, k, chg, W * H, dis, chg1, dis1, hx, hy);
                for (int c = 0; c < 5; c++) {
                    cmp_t r = compare(&sc, cs[c].x, cs[c].y, k);
                    printf("%-5u %-4d c%u fmt%-3d| %-22s | %-9u %-8u %-9.6g %u/%-5u %u/%-5u | %s\n", seed, profile, k, (int)sc.fmt[k], cs[c].name, r.bit_px, r.total, r.maxd, r.nan_a, r.nan_b, r.inf_a, r.inf_b, r.bit_px ? "DIFFERENT" : "identical");
                    if (c == 1) { if (chg && dis) { n_nontriv++; if (!r.bit_px) n_nontriv_ident++; } n_cmp++; if (!r.bit_px && !r.nan_mismatch) n_ident++; if (r.maxd > worst) worst = r.maxd; if (r.bit_px > worst_px) worst_px = r.bit_px; }
                }
            }
            if (have_prev) { for (uint32_t k = 0; k < NC; k++) { cmp_t r = compare(&sc, &prevA, &o[0][0], k); printf("%-5u      c%u      | A(seed-1) vs A(seed)   | %-9u %-8u (sensitivity control: must be DIFFERENT)\n", seed, k, r.bit_px, r.total); } out_free(&prevA); }
            if (dump) { char t[64]; snprintf(t, sizeof t, "s%u-A", seed); pgm_dump(dump, t, &sc, &o[0][0]); snprintf(t, sizeof t, "s%u-B", seed); pgm_dump(dump, t, &sc, &o[1][1]); }
            prevA = o[0][0]; memset(&o[0][0], 0, sizeof o[0][0]); have_prev = true;
        }
        for (int v = 0; v < 2; v++) for (int f = 0; f < 2; f++) out_free(&o[v][f]);
        out_free(&ctl);
    }
    printf("\nNON-TRIVIAL (the A output changed the attachment AND is not a constant): %u comparisons, %u bit-identical\n", n_nontriv, n_nontriv_ident);
    printf("SUMMARY: %u pair comparisons (seed x attachment): %u bit-identical, %u differ; worst max-abs-diff %.6g, worst differing-pixel count %u of %u; draw failures %u\n", n_cmp, n_ident, n_cmp - n_ident, worst, worst_px, W * H, n_fail);
    return n_fail ? 2 : (n_ident == n_cmp ? 0 : 1);
}
