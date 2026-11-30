/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — pipeline repro: a SYNTHETIC draw of a bundle's pipeline (build -> record -> submit -> fence -> readback). See repro_draw.h.
 */
#include "repro_draw.h"

#ifdef LAGFX_HAVE_VULKAN

#include "command.h"
#include "common/log.h"
#include "instance.h"
#include "pipeline_build.h"
#include "render_pass.h"
#include "repro_replay.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUF_BYTES (64u * 1024u)

typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; VkFormat fmt; } img_t;
typedef struct { VkBuffer buf; VkDeviceMemory mem; void *map; } buf_t;

static void say(const lagfx_repro_draw_io_t *io, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(const lagfx_repro_draw_io_t *io, const char *fmt, ...) {
    char l[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(l, sizeof l, fmt, ap);
    va_end(ap);
    if (io->emit) io->emit(io->user, l);
}

static bool find_mem(struct lagfx_vk_state *vk, uint32_t bits, VkMemoryPropertyFlags want, uint32_t *out) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(vk->phys_device, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) { *out = i; return true; }
    return false;
}

static bool make_buf(struct lagfx_vk_state *vk, VkDeviceSize n, VkBufferUsageFlags use, buf_t *b) {
    memset(b, 0, sizeof *b);
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = use, .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
    if (vkCreateBuffer(vk->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(vk->device, b->buf, &mr);
    uint32_t mt;
    if (!find_mem(vk, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &mt)) return false;
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
    if (vkAllocateMemory(vk->device, &ai, NULL, &b->mem) != VK_SUCCESS || vkBindBufferMemory(vk->device, b->buf, b->mem, 0) != VK_SUCCESS) return false;
    return vkMapMemory(vk->device, b->mem, 0, VK_WHOLE_SIZE, 0, &b->map) == VK_SUCCESS;
}

static bool make_img(struct lagfx_vk_state *vk, VkFormat fmt, uint32_t w, uint32_t h, VkImageUsageFlags use, VkImageAspectFlags aspect, img_t *o) {
    memset(o, 0, sizeof *o);
    o->fmt = fmt;
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1,
                             .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = use, .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    if (vkCreateImage(vk->device, &ci, NULL, &o->img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(vk->device, o->img, &mr);
    uint32_t mt;
    if (!find_mem(vk, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &mt) && !find_mem(vk, mr.memoryTypeBits, 0, &mt)) return false;
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
    if (vkAllocateMemory(vk->device, &ai, NULL, &o->mem) != VK_SUCCESS || vkBindImageMemory(vk->device, o->img, o->mem, 0) != VK_SUCCESS) return false;
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = { aspect, 0, 1, 0, 1 } };
    return vkCreateImageView(vk->device, &vi, NULL, &o->view) == VK_SUCCESS;
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                               .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = { aspect, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static bool fmt_has_stencil(VkFormat f) { return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT || f == VK_FORMAT_D16_UNORM_S8_UINT || f == VK_FORMAT_S8_UINT; }

/* The vertex data of the synthetic draw: every 16-byte slot of vertex v holds the corner (v % 3) of a triangle covering the whole target (clip space), as four floats: the vertex
 * stage's position input (whatever its offset) is a covering triangle, so the fragment stage runs. Other attributes get the same numbers: it is a SYNTHETIC input. */
static void fill_vertices(uint8_t *p, size_t n, uint32_t stride) {
    static const float corner[3][4] = { { -1.f, -1.f, 0.5f, 1.f }, { 3.f, -1.f, 0.5f, 1.f }, { -1.f, 3.f, 0.5f, 1.f } };
    if (!stride) stride = 16;
    for (size_t off = 0; off + 16 <= n; off += 16) memcpy(p + off, corner[(off / stride) % 3u], 16);
}

#define RT_LIMIT_DIM 4096u
#define RT_LIMIT_BYTES (256ull << 20)   /* readback buffer: 16 bytes per pixel per attachment */

bool lagfx_repro_target_ex(const lagfx_bundle_t *b, const struct lagfx_replay *rp, uint32_t *w, uint32_t *h) {
    *w = LAGFX_REPRO_SYN_W, *h = LAGFX_REPRO_SYN_H;
    uint32_t nc = b->desc.n_color ? b->desc.n_color : 1u;
    if (nc > 4u) nc = 4u;
    if (rp && rp->ok && rp->pass_w && rp->pass_h && rp->pass_w <= RT_LIMIT_DIM && rp->pass_h <= RT_LIMIT_DIM && (uint64_t)rp->pass_w * rp->pass_h * 16u * nc <= RT_LIMIT_BYTES) { *w = rp->pass_w, *h = rp->pass_h; return true; }
    if (!b->have_exec || !b->exec.w || !b->exec.h || b->exec.w > RT_LIMIT_DIM || b->exec.h > RT_LIMIT_DIM) return false;
    if ((uint64_t)b->exec.w * b->exec.h * 16u * nc > RT_LIMIT_BYTES) return false;
    *w = b->exec.w, *h = b->exec.h;
    return true;
}
bool lagfx_repro_target(const lagfx_bundle_t *b, uint32_t *w, uint32_t *h) { return lagfx_repro_target_ex(b, NULL, w, h); }

/* The captured draw can be replayed as recorded: arguments > 0, the index data (indexed) and the vertex data (the pipeline has vertex inputs) are complete. Otherwise the synthetic
 * 3-vertex draw runs and none of the draw-shaped inputs is REAL. */
static bool real_draw(const lagfx_bundle_t *b, const lagfx_replay_t *rp) {
    if (!rp || !rp->ok || !rp->draw.count || !rp->draw.instances || rp->draw.instances > 65536u || rp->draw.count > 0x10000000ull) return false;
    if (rp->draw.indexed && !rp->idx_ok) return false;
    if (b->desc.n_vtx_inputs && !rp->vtx_ok) return false;
    return true;
}

typedef struct { uint32_t total, real; char why[96]; } cls_t;
/* cls 0 = buffers, 1 = textures, 2 = samplers: how many of the bundle's bindings of that class the capture restores completely */
static cls_t classify(const lagfx_bundle_t *b, const lagfx_replay_t *rp, int cls) {
    cls_t c = { 0, 0, "" };
    for (uint32_t i = 0; i < b->n_dsl; i++) {
        VkDescriptorType t = b->dsl[i].descriptorType;
        int k = (t == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || t == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER || t == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || t == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) ? 0
              : (t == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || t == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || t == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) ? 1 : t == VK_DESCRIPTOR_TYPE_SAMPLER ? 2 : -1;
        if (k != cls) continue;
        c.total++;
        const lagfx_replay_bind_t *rb = lagfx_replay_find_bind(rp, b->dsl[i].binding);
        lagfx_rb_kind_t want = cls == 0 ? LAGFX_RB_BUFFER : cls == 1 ? LAGFX_RB_IMAGE : LAGFX_RB_SAMPLER;
        if (t == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) { if (!c.why[0]) snprintf(c.why, sizeof c.why, "binding %u: storage image", b->dsl[i].binding); continue; }
        if (t == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || t == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) { if (!c.why[0]) snprintf(c.why, sizeof c.why, "binding %u: dynamic buffer", b->dsl[i].binding); continue; }
        if (rb && rb->kind == want && rb->ok) c.real++;
        else if (!c.why[0]) snprintf(c.why, sizeof c.why, "binding %u: %s", b->dsl[i].binding, rb ? (rb->kind == want ? rb->why : "capture holds another kind here") : "not in the capture");
    }
    return c;
}

static void ri_add(lagfx_repro_input_t *o, uint32_t *n, uint32_t *ns, const char *item, lagfx_ri_kind_t k, const char *fmt, ...) __attribute__((format(printf, 6, 7)));
static void ri_add(lagfx_repro_input_t *o, uint32_t *n, uint32_t *ns, const char *item, lagfx_ri_kind_t k, const char *fmt, ...) {
    if (*n >= LAGFX_REPRO_MAX_INPUTS) return;
    lagfx_repro_input_t *e = &o[(*n)++];
    e->item = item, e->kind = k;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->detail, sizeof e->detail, fmt, ap);
    va_end(ap);
    if (k == LAGFX_RI_SYNTHETIC) (*ns)++;
}

uint32_t lagfx_repro_inputs_ex(const lagfx_bundle_t *b, const lagfx_replay_t *rp, lagfx_repro_input_t *o, uint32_t *n_synth) {
    uint32_t n = 0, ns = 0;
    const lagfx_pipeline_desc_t *d = &b->desc;
    bool has_ubo = false, has_tex = false, has_samp = false, has_att = false;
    for (uint32_t i = 0; i < b->n_dsl; i++) {
        switch (b->dsl[i].descriptorType) {
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: has_ubo = true; break;
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE: case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: has_tex = true; break;
        case VK_DESCRIPTOR_TYPE_SAMPLER: has_samp = true; break;
        case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: has_att = true; break;
        default: break;
        }
    }
    uint32_t ncol = d->n_color ? d->n_color : 1u;
    if (ncol > 4u) ncol = 4u;
    bool fmt_ok = true;
    for (uint32_t i = 0; i < ncol; i++) { VkFormat f = d->n_color >= 2u ? (VkFormat)d->color_formats[i] : d->color_format; if (f == VK_FORMAT_UNDEFINED) fmt_ok = false; }
    ri_add(o, &n, &ns, "attachment formats", fmt_ok ? LAGFX_RI_REAL : LAGFX_RI_SYNTHETIC, fmt_ok ? "%u colour attachment(s) as recorded in desc.color_format(s); depth/stencil as in desc" : "%u colour attachment(s); a format is UNDEFINED in the bundle: BGRA8 substituted", ncol);
    ri_add(o, &n, &ns, "sample count", LAGFX_RI_REAL, "%u (desc.raster_samples; >1 is SKIPPED)", (unsigned)d->raster_samples);
    uint32_t w, h;
    if (lagfx_repro_target_ex(b, rp, &w, &h)) ri_add(o, &n, &ns, "render-target size", LAGFX_RI_REAL, "%ux%u (%s)", w, h, rp && rp->ok ? "render area of the captured pass" : "exec.target recorded by the failed exec");
    else ri_add(o, &n, &ns, "render-target size", LAGFX_RI_SYNTHETIC, "%ux%u (%s)", w, h, b->have_exec ? "exec.target outside this runner's limits" : "no exec.target in this bundle: build-failure bundles do not record the target");
    ri_add(o, &n, &ns, "attachment initial contents", LAGFX_RI_SYNTHETIC, "cleared to 0.25 0.5 0.75 1 (never recorded in a bundle; Render Replay cap_att pre=)");
    ri_add(o, &n, &ns, "descriptor layout", b->n_dsl ? LAGFX_RI_REAL : LAGFX_RI_NONE, "%u binding(s): types / counts / stages from layout.binding", b->n_dsl);
    const bool rd = real_draw(b, rp), rok = rp && rp->ok;
    if (has_ubo) {
        cls_t c = classify(b, rp, 0);
        if (c.real == c.total) ri_add(o, &n, &ns, "uniform/storage buffer contents", LAGFX_RI_REAL, "%u binding(s) restored from the capture (bytes the draw bound)", c.total);
        else ri_add(o, &n, &ns, "uniform/storage buffer contents", LAGFX_RI_SYNTHETIC, "%u of %u binding(s) restored, the rest zero-filled 64 KiB (%s)", c.real, c.total, rok ? c.why : "no capture: the bundle holds the binding table only");
    } else ri_add(o, &n, &ns, "uniform/storage buffer contents", LAGFX_RI_NONE, "no buffer bindings");
    if (has_tex) {
        cls_t c = classify(b, rp, 1);
        if (c.real == c.total) ri_add(o, &n, &ns, "texture contents", LAGFX_RI_REAL, "%u binding(s): level 0 pixels from the capture (array bindings: element 0, as the executor writes it)", c.total);
        else ri_add(o, &n, &ns, "texture contents", LAGFX_RI_SYNTHETIC, "%u of %u binding(s) restored, the rest one 16x16 RGBA8 grey image (%s)", c.real, c.total, rok ? c.why : "no capture: format / size / mips not recorded in a bundle");
    } else ri_add(o, &n, &ns, "texture contents", LAGFX_RI_NONE, "no texture bindings");
    if (has_samp) {
        cls_t c = classify(b, rp, 2);
        if (c.real == c.total) ri_add(o, &n, &ns, "sampler state", LAGFX_RI_REAL, "%u binding(s): filter / address / lod / compare / border from the capture (anisotropy is not applied)", c.total);
        else ri_add(o, &n, &ns, "sampler state", LAGFX_RI_SYNTHETIC, "%u of %u binding(s) restored, the rest nearest / clamp (%s)", c.real, c.total, rok ? c.why : "the sampler is not recorded in a bundle");
    }
    if (has_att) ri_add(o, &n, &ns, "input-attachment contents", LAGFX_RI_SYNTHETIC, "the clear colour (framebuffer-fetch source is not recorded)");
    if (d->n_vtx_inputs) {
        if (rd) ri_add(o, &n, &ns, "vertex buffer", LAGFX_RI_REAL, "%zu bytes from the captured vertex buffer at the bound offset (stride %u)", rp->vtx_len, rp->draw.vtx_stride);
        else ri_add(o, &n, &ns, "vertex buffer", LAGFX_RI_SYNTHETIC, "covering triangle in every 16-byte slot (%s)", rok ? "the capture's vertex / index data is incomplete" : "vertex data is not in the bundle");
    } else ri_add(o, &n, &ns, "vertex buffer", LAGFX_RI_NONE, "the pipeline has no vertex inputs");
    if (rd && rp->draw.indexed) ri_add(o, &n, &ns, "index buffer", LAGFX_RI_REAL, "%zu index bytes (%s) from the capture", rp->idx_len, rp->draw.index_type ? "u32" : "u16");
    else if (rd) ri_add(o, &n, &ns, "index buffer", LAGFX_RI_REAL, "non-indexed draw, as recorded");
    else ri_add(o, &n, &ns, "index buffer", LAGFX_RI_SYNTHETIC, "non-indexed draw (whether the guest draw was indexed is not recorded)");
    if (b->n_push) ri_add(o, &n, &ns, "push constants", LAGFX_RI_SYNTHETIC, "%u range(s) declared: sizes REAL, values zero (not recorded, also not in a capture)", b->n_push);
    else ri_add(o, &n, &ns, "push constants", LAGFX_RI_REAL, "none: the layout is derived from the SPIR-V and never declares a push range");
    if (rd) ri_add(o, &n, &ns, "draw arguments", LAGFX_RI_REAL, "count %llu, instances %llu, first vertex %llu, base vertex %lld, base instance %llu (cap_draw n=%u)", (unsigned long long)rp->draw.count, (unsigned long long)rp->draw.instances,
                   (unsigned long long)rp->draw.first_vertex, (long long)rp->draw.base_vertex, (unsigned long long)rp->draw.base_instance, rp->draw.n);
    else ri_add(o, &n, &ns, "draw arguments", LAGFX_RI_SYNTHETIC, "3 vertices, 1 instance, first 0 (%s)", rok ? "the capture draw cannot be replayed as recorded" : "the guest's count/instances/first are not in the bundle; pass a Render Replay capture (--capture)");
    if (rok) ri_add(o, &n, &ns, "viewport", LAGFX_RI_REAL, "%g %g %g %g depth %g..%g from the capture (all zero = the guest set none = the whole target)", rp->draw.vp[0], rp->draw.vp[1], rp->draw.vp[2], rp->draw.vp[3], rp->draw.vp[4], rp->draw.vp[5]);
    else ri_add(o, &n, &ns, "viewport", LAGFX_RI_SYNTHETIC, "the whole target, depth 0..1 (dynamic state: the '# viewport' line of the bundle is a static placeholder)");
    if (rok) ri_add(o, &n, &ns, "scissor", LAGFX_RI_REAL, "%u %u %u %u from the capture (all zero = none set = the whole target)", rp->draw.sc[0], rp->draw.sc[1], rp->draw.sc[2], rp->draw.sc[3]);
    else ri_add(o, &n, &ns, "scissor", LAGFX_RI_SYNTHETIC, "the whole target (dynamic state, not recorded)");
    if (d->dyn_state || d->blend_const_dyn) {
        if (rok && !d->blend_const_dyn && !rp->draw.depth_test && !rp->draw.stencil_test && rp->draw.bias[0] == 0.f && rp->draw.bias[1] == 0.f) ri_add(o, &n, &ns, "dynamic encoder state", LAGFX_RI_REAL, "cull %u, winding %u from the capture; depth / stencil test off and bias 0 as recorded", rp->draw.cull, rp->draw.winding);
        else ri_add(o, &n, &ns, "dynamic encoder state", LAGFX_RI_SYNTHETIC, "cull none, CCW, depth/stencil off, bias 0, blend constant 0 (%s; which states are dynamic is REAL)", rok ? "cull / winding come from the capture, but depth / stencil state, a depth bias or the blend constant are not restored" : "values not recorded");
    } else ri_add(o, &n, &ns, "dynamic encoder state", LAGFX_RI_NONE, "the pipeline has none");
    ri_add(o, &n, &ns, "static pipeline state", LAGFX_RI_REAL, "blend / raster order / topology / masks / vertex layout from desc.*");
    *n_synth = ns;
    return n;
}
uint32_t lagfx_repro_inputs(const lagfx_bundle_t *b, lagfx_repro_input_t *o, uint32_t *n_synth) { return lagfx_repro_inputs_ex(b, NULL, o, n_synth); }

/* Counts the pixels that differ from the clear colour (0.25 0.5 0.75 1) in a readback of `npix` pixels of format `fmt`. UNORM8: per channel within +-1 (the conversion of 0.5 may round to 127 or
 * 128 depending on the driver); RGBA16F: within 1 unit of half precision. *known = 0 for formats this check does not encode (the return is then 0). */
uint32_t lagfx_repro_count_off_clear(const uint8_t *px, size_t npix, VkFormat fmt, int *known) {
    static const uint8_t bgra[4] = { 191, 128, 64, 255 }, rgba[4] = { 64, 128, 191, 255 };
    static const uint16_t half[4] = { 0x3400, 0x3800, 0x3a00, 0x3c00 };
    uint32_t off = 0;
    *known = 1;
    if (fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_R8G8B8A8_UNORM) {
        const uint8_t *c = fmt == VK_FORMAT_B8G8R8A8_UNORM ? bgra : rgba;
        for (size_t i = 0; i < npix; i++) { int bad = 0; for (int k = 0; k < 4; k++) { int d = (int)px[i * 4 + k] - (int)c[k]; if (d > 1 || d < -1) bad = 1; } off += (uint32_t)bad; }
    } else if (fmt == VK_FORMAT_R16G16B16A16_SFLOAT) {
        for (size_t i = 0; i < npix; i++) { int bad = 0; for (int k = 0; k < 4; k++) { uint16_t v; memcpy(&v, px + i * 8 + k * 2, 2); int d = (int)v - (int)half[k]; if (d > 1 || d < -1) bad = 1; } off += (uint32_t)bad; }
    } else { *known = 0; return 0; }
    return off;
}

/* VkSampler from the captured sampler state (Vulkan values as the executor built it). Anisotropy is not applied. false + *why when the state cannot be expressed as captured. */
static bool make_cap_sampler(VkDevice dev, const lagfx_cap_samp_t *c, VkSampler *out, const char **why) {
    VkSamplerCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = c->mag_filter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, .minFilter = c->min_filter ? VK_FILTER_LINEAR : VK_FILTER_NEAREST,
                               .mipmapMode = c->mip_filter ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = (VkSamplerAddressMode)c->addr_u, .addressModeV = (VkSamplerAddressMode)c->addr_v,
                               .addressModeW = (VkSamplerAddressMode)c->addr_w, .mipLodBias = c->lod_bias, .compareEnable = c->compare_enable ? VK_TRUE : VK_FALSE, .compareOp = (VkCompareOp)c->compare_op,
                               .minLod = c->lod_min, .maxLod = c->mip_enabled ? c->lod_max : 0.f, .borderColor = (VkBorderColor)c->border, .unnormalizedCoordinates = c->unnorm ? VK_TRUE : VK_FALSE };
    if (si.maxLod < si.minLod) si.minLod = si.maxLod;
    if (c->unnorm && (si.minFilter != si.magFilter || si.minLod != 0.f || si.maxLod != 0.f || si.compareEnable || si.mipmapMode != VK_SAMPLER_MIPMAP_MODE_NEAREST ||
                      (si.addressModeU != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE && si.addressModeU != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER) || (si.addressModeV != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE && si.addressModeV != VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER))) {
        *why = "unnormalized coordinates with a state Vulkan forbids";
        return false;
    }
    if (vkCreateSampler(dev, &si, NULL, out) != VK_SUCCESS) { *why = "vkCreateSampler refused the captured state"; return false; }
    return true;
}

void lagfx_repro_draw(struct lagfx_vk_state *vk, const lagfx_bundle_t *b, VkPipelineLayout layout, VkDescriptorSetLayout dsl, const lagfx_repro_draw_io_t *io, lagfx_repro_draw_result_t *res) {
    memset(res, 0, sizeof *res);
    res->verdict = LAGFX_RD_NOT_RUN;
    VkDevice dev = vk->device;
    const lagfx_pipeline_desc_t *d0 = &b->desc;
    uint32_t W, H;
    const lagfx_replay_t *rp = io->replay;
    const bool real = real_draw(b, rp);
    const bool real_target = lagfx_repro_target_ex(b, rp, &W, &H);
    (void)real_target;
    lagfx_repro_input_t ins[LAGFX_REPRO_MAX_INPUTS];
    uint32_t nsyn = 0, nin = lagfx_repro_inputs_ex(b, rp, ins, &nsyn);
    if (rp) say(io, "DRAW REPLAY: %s: %s", rp->ok ? "using" : "NOT used", rp->why);
    for (uint32_t i = 0; i < nin; i++) say(io, "DRAW INPUT %-32s %s: %s", ins[i].item, ins[i].kind == LAGFX_RI_REAL ? "REAL     " : ins[i].kind == LAGFX_RI_SYNTHETIC ? "SYNTHETIC" : "NONE     ", ins[i].detail);
    if (nsyn) say(io, "DRAW INPUTS: %u SYNTHETIC of %u (more may be demoted below while the resources are created): this is NOT a reproduction of the recorded failure (a hang / lost device / OK here is a statement about this pipeline with invented inputs)", nsyn, nin);
    else say(io, "DRAW INPUTS: all REAL: the draw uses only inputs restored from the bundle");
    if (d0->raster_samples > 1u) { say(io, "DRAW: SKIPPED: the pipeline rasterizes with %u samples (a multisampled synthetic target is not modelled)", (unsigned)d0->raster_samples); res->verdict = LAGFX_RD_SKIPPED; return; }
    if (lagfx_vk_device_lost(vk)) { say(io, "DRAW: SKIPPED: the device is already lost"); res->verdict = LAGFX_RD_SKIPPED; return; }

    /* ---- the pipeline (kept) ---- */
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = b->vs_bytes, .pCode = (const uint32_t *)b->vs_spv };
    VkPipeline pl = VK_NULL_HANDLE;
    lagfx_pipeline_desc_t d = *d0;
    if (vkCreateShaderModule(dev, &ci, NULL, &vm) != VK_SUCCESS) { say(io, "DRAW: SKIPPED: vertex module"); res->verdict = LAGFX_RD_SKIPPED; return; }
    ci.codeSize = b->fs_bytes, ci.pCode = (const uint32_t *)b->fs_spv;
    if (vkCreateShaderModule(dev, &ci, NULL, &fm) != VK_SUCCESS) { say(io, "DRAW: SKIPPED: fragment module"); res->verdict = LAGFX_RD_SKIPPED; return; }
    d.vertex_shader = vm, d.fragment_shader = fm, d.layout = layout, d.vertex_entry_point = b->vs_entry, d.fragment_entry_point = b->fs_entry;
    d.vertex_spv = (const uint32_t *)b->vs_spv, d.vertex_spv_bytes = b->vs_bytes, d.fragment_spv = (const uint32_t *)b->fs_spv, d.fragment_spv_bytes = b->fs_bytes, d.diag = NULL;
    lagfx_pipeline_bundle_suppress(1);
    lagfx_status_t bst = lagfx_pipeline_build(dev, &d, &pl);
    lagfx_pipeline_bundle_suppress(0);
    res->build_result = bst == LAGFX_OK ? 0 : lagfx_pipeline_build_last_result();
    if (bst != LAGFX_OK || !pl) { say(io, "DRAW: NOT RUN: the pipeline did not build (VkResult %d): that is the build result, not a draw result", res->build_result); res->verdict = LAGFX_RD_BUILD_FAILED; return; }

    /* ---- targets ---- */
    uint32_t ncol = d0->n_color ? d0->n_color : 1u;
    if (ncol > LAGFX_RENDER_MAX_COLOR || ncol > 4u) ncol = 4u;
    bool has_fetch = false;
    for (uint32_t i = 0; i < b->n_dsl; i++) if (b->dsl[i].descriptorType == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT) has_fetch = true;
    const VkImageLayout col_layout = has_fetch ? lagfx_vk_fetch_layout(vk) : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    img_t col[4];
    lagfx_render_desc_t rd;
    memset(&rd, 0, sizeof rd);
    rd.width = W, rd.height = H, rd.color_count = ncol;
    for (uint32_t i = 0; i < ncol; i++) {
        VkFormat f = d0->n_color >= 2u ? (VkFormat)d0->color_formats[i] : d0->color_format;
        if (f == VK_FORMAT_UNDEFINED) f = VK_FORMAT_B8G8R8A8_UNORM;
        if (!make_img(vk, f, W, H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &col[i])) {
            say(io, "DRAW: SKIPPED: colour target %u (VkFormat %d) could not be created", i, (int)f); res->verdict = LAGFX_RD_SKIPPED; return;
        }
        rd.color[i] = (lagfx_render_attachment_t){ .view = col[i].view, .format = f, .samples = VK_SAMPLE_COUNT_1_BIT, .layout = col_layout, .load = VK_ATTACHMENT_LOAD_OP_CLEAR, .store = VK_ATTACHMENT_STORE_OP_STORE,
                                                    .clear = { .color = { .float32 = { 0.25f, 0.5f, 0.75f, 1.f } } } };
    }
    if (has_fetch) rd.fetch_mask = lagfx_legacy_fetch_mask(&rd);
    img_t dep;
    const VkFormat dfmt = d0->ds_depth_format ? d0->ds_depth_format : d0->ds_stencil_format ? d0->ds_stencil_format : d0->depth_format;
    const bool have_dep = dfmt != VK_FORMAT_UNDEFINED;
    if (have_dep) {
        const VkImageAspectFlags da = VK_IMAGE_ASPECT_DEPTH_BIT | (fmt_has_stencil(dfmt) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
        if (!make_img(vk, dfmt, W, H, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, da, &dep)) { say(io, "DRAW: SKIPPED: depth target (VkFormat %d)", (int)dfmt); res->verdict = LAGFX_RD_SKIPPED; return; }
        rd.has_depth_stencil = true;
        rd.depth_stencil = (lagfx_render_attachment_t){ .view = dep.view, .format = dfmt, .samples = VK_SAMPLE_COUNT_1_BIT, .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, .load = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                              .store = VK_ATTACHMENT_STORE_OP_STORE, .stencil_load = VK_ATTACHMENT_LOAD_OP_CLEAR, .stencil_store = VK_ATTACHMENT_STORE_OP_STORE, .clear = { .depthStencil = { 1.f, 0 } } };
    }

    /* ---- synthetic inputs: vertices, one resource per descriptor binding, push constants ---- */
    buf_t vb, db, rb;
    if (!make_buf(vk, BUF_BYTES, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &vb) ||
        !make_buf(vk, BUF_BYTES, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &db) ||
        !make_buf(vk, (VkDeviceSize)W * H * 16u * ncol, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb)) { say(io, "DRAW: SKIPPED: buffers"); res->verdict = LAGFX_RD_SKIPPED; return; }
    memset(db.map, 0, BUF_BYTES), memset(rb.map, 0, (size_t)W * H * 16u * ncol);
    fill_vertices(vb.map, BUF_BYTES, d0->vtx_stride);
    img_t tex;
    bool need_tex = false;
    for (uint32_t i = 0; i < b->n_dsl; i++) { VkDescriptorType t = b->dsl[i].descriptorType; if (t == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || t == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || t == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) need_tex = true; }
    if (need_tex && !make_img(vk, VK_FORMAT_R8G8B8A8_UNORM, 16, 16, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &tex)) { say(io, "DRAW: SKIPPED: texture"); res->verdict = LAGFX_RD_SKIPPED; return; }
    VkSampler smp = VK_NULL_HANDLE;
    VkSamplerCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                               .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0.f };
    /* ---- REAL inputs from the capture (only when real_draw): vertex / index data, then per binding below ---- */
    uint32_t ndemote = 0;
    buf_t rvb, rib, xbuf[LAGFX_BUNDLE_MAX_DSL];
    memset(&rvb, 0, sizeof rvb), memset(&rib, 0, sizeof rib);
    uint32_t nxb = 0;
    struct { img_t img; buf_t stg; uint32_t w, h, bpp; } up[16];
    uint32_t nup = 0;
    VkSampler xsmp[LAGFX_BUNDLE_MAX_DSL];
    uint32_t nxs = 0;
    if (real && d0->n_vtx_inputs) {
        if (!make_buf(vk, rp->vtx_len < 16 ? 16 : rp->vtx_len, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &rvb)) { say(io, "DRAW: SKIPPED: captured vertex buffer"); res->verdict = LAGFX_RD_SKIPPED; return; }
        memset(rvb.map, 0, rp->vtx_len < 16 ? 16 : rp->vtx_len), memcpy(rvb.map, rp->vtx, rp->vtx_len);
    }
    if (real && rp->draw.indexed) {
        if (!make_buf(vk, rp->idx_len < 16 ? 16 : rp->idx_len, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &rib)) { say(io, "DRAW: SKIPPED: captured index buffer"); res->verdict = LAGFX_RD_SKIPPED; return; }
        memset(rib.map, 0, rp->idx_len < 16 ? 16 : rp->idx_len), memcpy(rib.map, rp->idx, rp->idx_len);
    }
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (b->n_sets && b->n_dsl) {
        VkDescriptorPoolSize ps[16];
        uint32_t nps = 0;
        for (uint32_t i = 0; i < b->n_dsl; i++) {
            uint32_t k = 0;
            for (; k < nps; k++) if (ps[k].type == b->dsl[i].descriptorType) break;
            if (k == nps) { if (nps == 16) break; ps[nps++] = (VkDescriptorPoolSize){ b->dsl[i].descriptorType, 0 }; }
            ps[k].descriptorCount += b->dsl[i].descriptorCount ? b->dsl[i].descriptorCount : 1u;
        }
        VkDescriptorPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = nps, .pPoolSizes = ps };
        VkDescriptorSetAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorSetCount = 1, .pSetLayouts = &dsl };
        if (vkCreateDescriptorPool(dev, &pi, NULL, &pool) != VK_SUCCESS || (ai.descriptorPool = pool, vkAllocateDescriptorSets(dev, &ai, &set) != VK_SUCCESS)) { say(io, "DRAW: SKIPPED: descriptor set"); res->verdict = LAGFX_RD_SKIPPED; return; }
        vkCreateSampler(dev, &si, NULL, &smp);
        for (uint32_t i = 0; i < b->n_dsl; i++) {
            const VkDescriptorSetLayoutBinding *bd = &b->dsl[i];
            uint32_t cnt = bd->descriptorCount ? bd->descriptorCount : 1u;
            if (cnt > 64u) { say(io, "DRAW: SKIPPED: binding %u has %u descriptors (bindless arrays are not modelled)", bd->binding, cnt); res->verdict = LAGFX_RD_SKIPPED; return; }
            VkDescriptorBufferInfo bi[64]; VkDescriptorImageInfo ii[64];
            VkWriteDescriptorSet w = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = bd->binding, .descriptorCount = cnt, .descriptorType = bd->descriptorType };
            switch (bd->descriptorType) {
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
                {
                    VkBuffer sb = db.buf;
                    VkDeviceSize sr = BUF_BYTES;
                    const lagfx_replay_bind_t *rb = lagfx_replay_find_bind(rp, bd->binding);
                    const bool dyn = bd->descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || bd->descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
                    if (real && rb && rb->kind == LAGFX_RB_BUFFER && rb->ok && !dyn && nxb < LAGFX_BUNDLE_MAX_DSL) {
                        const VkDeviceSize lim = bd->descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ? vk->phys_props.limits.maxUniformBufferRange : vk->phys_props.limits.maxStorageBufferRange;
                        buf_t nb;
                        if (make_buf(vk, rb->len < 16 ? 16 : rb->len, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &nb)) {
                            memset(nb.map, 0, rb->len < 16 ? 16 : rb->len), memcpy(nb.map, rb->data, rb->len);
                            xbuf[nxb++] = nb, sb = nb.buf, sr = rb->len;
                            if (sr > lim) { sr = lim; ndemote++; say(io, "DRAW INPUT DEMOTED to SYNTHETIC: binding %u: captured range %zu bytes exceeds the device limit %llu (truncated)", bd->binding, rb->len, (unsigned long long)lim); }
                        } else { ndemote++; say(io, "DRAW INPUT DEMOTED to SYNTHETIC: binding %u: buffer could not be created", bd->binding); }
                    }
                    for (uint32_t k = 0; k < cnt; k++) bi[k] = (VkDescriptorBufferInfo){ sb, 0, sr };
                }
                w.pBufferInfo = bi; break;
            case VK_DESCRIPTOR_TYPE_SAMPLER:
                {
                    VkSampler sm = smp;
                    const lagfx_replay_bind_t *rb = lagfx_replay_find_bind(rp, bd->binding);
                    if (real && rb && rb->kind == LAGFX_RB_SAMPLER && rb->ok && nxs < LAGFX_BUNDLE_MAX_DSL) {
                        const char *why = "";
                        VkSampler ns;
                        if (make_cap_sampler(dev, &rb->samp, &ns, &why)) xsmp[nxs++] = ns, sm = ns;
                        else { ndemote++; say(io, "DRAW INPUT DEMOTED to SYNTHETIC: sampler binding %u: %s", bd->binding, why); }
                    }
                    for (uint32_t k = 0; k < cnt; k++) ii[k] = (VkDescriptorImageInfo){ .sampler = sm };
                }
                w.pImageInfo = ii; break;
            case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE: case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
                {
                    VkImageView vw = tex.view;
                    const lagfx_replay_bind_t *rb = lagfx_replay_find_bind(rp, bd->binding);
                    if (real && rb && rb->kind == LAGFX_RB_IMAGE && rb->ok && bd->descriptorType != VK_DESCRIPTOR_TYPE_STORAGE_IMAGE && nup < 16u) {
                        VkFormatProperties fp;
                        vkGetPhysicalDeviceFormatProperties(vk->phys_device, (VkFormat)rb->vkfmt, &fp);
                        if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) { ndemote++; say(io, "DRAW INPUT DEMOTED to SYNTHETIC: texture binding %u: VkFormat %u is not sampleable here", bd->binding, rb->vkfmt); }
                        else if (make_img(vk, (VkFormat)rb->vkfmt, rb->w, rb->h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &up[nup].img) && make_buf(vk, rb->len, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &up[nup].stg)) {
                            memcpy(up[nup].stg.map, rb->data, rb->len);
                            up[nup].w = rb->w, up[nup].h = rb->h, up[nup].bpp = rb->bpp;
                            vw = up[nup].img.view, nup++;
                        } else { ndemote++; say(io, "DRAW INPUT DEMOTED to SYNTHETIC: texture binding %u: image could not be created", bd->binding); }
                    }
                    for (uint32_t k = 0; k < cnt; k++) ii[k] = (VkDescriptorImageInfo){ .sampler = smp, .imageView = vw, .imageLayout = VK_IMAGE_LAYOUT_GENERAL };
                }
                w.pImageInfo = ii; break;
            case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
                for (uint32_t k = 0; k < cnt; k++) ii[k] = (VkDescriptorImageInfo){ .imageView = col[k < ncol ? k : 0].view, .imageLayout = col_layout };
                w.pImageInfo = ii; break;
            default: say(io, "DRAW: SKIPPED: descriptor type %d at binding %u is not modelled", (int)bd->descriptorType, bd->binding); res->verdict = LAGFX_RD_SKIPPED; return;
            }
            vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
        }
    }

    /* ---- record ---- */
    VkCommandBuffer cb;
    if (lagfx_vk_cmdbuf_alloc(vk, &cb) != LAGFX_OK) { say(io, "DRAW: SKIPPED: command buffer"); res->verdict = LAGFX_RD_SKIPPED; return; }
    VkCommandBufferBeginInfo bgi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    vkBeginCommandBuffer(cb, &bgi);
    for (uint32_t i = 0; i < ncol; i++) barrier(cb, col[i].img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, col_layout);
    if (have_dep) barrier(cb, dep.img, VK_IMAGE_ASPECT_DEPTH_BIT | (fmt_has_stencil(dfmt) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    if (need_tex) {
        barrier(cb, tex.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue cc = { .float32 = { 0.5f, 0.5f, 0.5f, 1.f } };
        VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdClearColorImage(cb, tex.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cc, 1, &sr);
        barrier(cb, tex.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    }
    for (uint32_t i = 0; i < nup; i++) {
        barrier(cb, up[i].img.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { up[i].w, up[i].h, 1 } };
        vkCmdCopyBufferToImage(cb, up[i].stg.buf, up[i].img.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
        barrier(cb, up[i].img.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    }
    if (lagfx_vk_render_begin_desc(vk, cb, &rd) != LAGFX_OK) { say(io, "DRAW: SKIPPED: render begin refused"); res->verdict = LAGFX_RD_SKIPPED; return; }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl);
    VkViewport vp = { 0, 0, (float)W, (float)H, 0.f, 1.f };
    VkRect2D sc = { { 0, 0 }, { W, H } };
    if (rp && rp->ok) {   /* as recorded; all zero = the guest set none = the Metal default (the whole attachment) */
        const lagfx_cap_draw_t *cd = &rp->draw;
        if (cd->vp[2] > 0.f && cd->vp[3] > 0.f) vp = (VkViewport){ cd->vp[0], cd->vp[1], cd->vp[2], cd->vp[3], cd->vp[4] < 0.f ? 0.f : cd->vp[4] > 1.f ? 1.f : cd->vp[4], cd->vp[5] < 0.f ? 0.f : cd->vp[5] > 1.f ? 1.f : cd->vp[5] };
        if (cd->sc[2] && cd->sc[3] && cd->sc[0] < W && cd->sc[1] < H) {
            sc.offset.x = (int32_t)cd->sc[0], sc.offset.y = (int32_t)cd->sc[1];
            sc.extent.width = cd->sc[2] > W - cd->sc[0] ? W - cd->sc[0] : cd->sc[2], sc.extent.height = cd->sc[3] > H - cd->sc[1] ? H - cd->sc[1] : cd->sc[3];
        }
    }
    vkCmdSetViewport(cb, 0, 1, &vp), vkCmdSetScissor(cb, 0, 1, &sc);
    if (d0->blend_const_dyn) { const float bc[4] = { 0, 0, 0, 0 }; vkCmdSetBlendConstants(cb, bc); }
    if (d0->dyn_state && vk->have_eds) {   /* the encoder state the pipeline leaves dynamic */
        if (rp && rp->ok) {   /* Metal cull 0 none / 1 front / 2 back; winding 0 CW / 1 CCW; bias const, slope, clamp */
            vk->eds.cull(cb, rp->draw.cull == 1u ? VK_CULL_MODE_FRONT_BIT : rp->draw.cull == 2u ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
            vk->eds.front_face(cb, rp->draw.winding ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE);
            vkCmdSetDepthBias(cb, 0.f, 0.f, 0.f);   /* a non-zero captured bias is not applied (the input is then reported SYNTHETIC) */
        } else vk->eds.cull(cb, VK_CULL_MODE_NONE), vk->eds.front_face(cb, VK_FRONT_FACE_COUNTER_CLOCKWISE), vkCmdSetDepthBias(cb, 0.f, 0.f, 0.f);
        if (have_dep) {
            vk->eds.depth_test(cb, VK_FALSE), vk->eds.depth_write(cb, VK_FALSE), vk->eds.depth_compare(cb, VK_COMPARE_OP_ALWAYS), vk->eds.stencil_test(cb, VK_FALSE);
            vk->eds.stencil_op(cb, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS);
            vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, 0xff), vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, 0xff), vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
        }
    } else if (d0->dyn_state) { say(io, "DRAW: SKIPPED: the pipeline needs extended dynamic state this device does not have enabled"); res->verdict = LAGFX_RD_SKIPPED; return; }
    if (d0->n_vtx_inputs) { VkDeviceSize off = 0; vkCmdBindVertexBuffers(cb, 0, 1, real ? &rvb.buf : &vb.buf, &off); }
    if (real && rp->draw.indexed) vkCmdBindIndexBuffer(cb, rib.buf, 0, rp->draw.index_type ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
    if (set) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, NULL);
    for (uint32_t i = 0; i < b->n_push; i++) { uint8_t zero[256] = { 0 }; uint32_t n = b->push[i].size < sizeof zero ? b->push[i].size : (uint32_t)sizeof zero; vkCmdPushConstants(cb, layout, b->push[i].stageFlags, b->push[i].offset, n, zero); }
    if (real && rp->draw.indexed) vkCmdDrawIndexed(cb, (uint32_t)rp->draw.count, (uint32_t)rp->draw.instances, 0, (int32_t)rp->draw.base_vertex, (uint32_t)rp->draw.base_instance);
    else if (real) vkCmdDraw(cb, (uint32_t)rp->draw.count, (uint32_t)rp->draw.instances, (uint32_t)rp->draw.first_vertex, (uint32_t)rp->draw.base_instance);
    else vkCmdDraw(cb, 3, 1, 0, 0);
    lagfx_vk_render_end(vk, cb);
    /* every colour attachment is copied out (attachment k at byte offset k * W * H * 16) */
    for (uint32_t k = 0; k < ncol; k++) {
        barrier(cb, col[k].img, VK_IMAGE_ASPECT_COLOR_BIT, col_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy cp = { .bufferOffset = (VkDeviceSize)k * W * H * 16u, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
        vkCmdCopyImageToBuffer(cb, col[k].img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.buf, 1, &cp);
    }
    vkEndCommandBuffer(cb);

    /* ---- submit, fence, readback ---- */
    VkFence fence;
    VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    vkCreateFence(dev, &fi, NULL, &fence);
    VkSubmitInfo sub = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    VkResult sr = lagfx_vk_queue_submit(vk, &sub, fence);
    res->submit_result = (int32_t)sr;
    if (sr != VK_SUCCESS) { say(io, "DRAW: SUBMIT FAILED (VkResult %d %s): the pipeline built, the draw could not even be queued", (int)sr, lagfx_vk_result_name(sr)); res->verdict = sr == VK_ERROR_DEVICE_LOST ? LAGFX_RD_DEVICE_LOST : LAGFX_RD_SUBMIT_FAILED; return; }
    lagfx_vk_wait_result_t w = lagfx_vk_wait_bounded(vk, fence, (uint64_t)(io->timeout_ms ? io->timeout_ms : 10000u) * 1000000ull);
    if (w == LAGFX_VK_WAIT_TIMEOUT) { say(io, "DRAW: FENCE NOT SIGNALLED within %u ms (the draw is still in flight; nothing is destroyed)", io->timeout_ms ? io->timeout_ms : 10000u); res->verdict = LAGFX_RD_FENCE_TIMEOUT; return; }
    if (w == LAGFX_VK_WAIT_FAILED) { say(io, "DRAW: FENCE WAIT FAILED: VK_ERROR_DEVICE_LOST or another error (device_lost=%d)", (int)lagfx_vk_device_lost(vk)); res->verdict = LAGFX_RD_DEVICE_LOST; return; }
    const uint8_t *px = rb.map;
    const size_t bpp = (col[0].fmt == VK_FORMAT_R16G16B16A16_SFLOAT) ? 8u : (col[0].fmt == VK_FORMAT_R32G32B32A32_SFLOAT) ? 16u : 4u;
    uint32_t differ = 0, cx = W / 2u, cy = H / 2u;
    uint8_t first[16];
    memcpy(first, px, bpp);
    for (uint32_t i = 1; i < W * H; i++) if (memcmp(px + i * bpp, first, bpp)) differ++;
    char hex[40] = "";
    for (size_t k = 0; k < bpp; k++) snprintf(hex + k * 2, 3, "%02x", px[((size_t)cy * W + cx) * bpp + k]);
    /* Did the fragment stage change anything? Judged per attachment against the clear colour (see lagfx_repro_count_off_clear). "Completed" alone does not prove the fragment shader
     * ran: a clipped triangle, a discard on every pixel or a shader that never wrote leave the clear colour behind. */
    res->out_known_mask = res->out_changed_mask = 0;
    uint32_t off_each[4] = { 0 };
    for (uint32_t k = 0; k < ncol; k++) {
        int known = 0;
        off_each[k] = lagfx_repro_count_off_clear(px + (size_t)k * W * H * 16u, (size_t)W * H, col[k].fmt, &known);
        if (known) { res->out_known_mask |= 1u << k; if (off_each[k]) res->out_changed_mask |= 1u << k; }
    }
    res->center_nonclear = res->out_known_mask ? (res->out_changed_mask ? 1u : 0u) : 2u;
    res->verdict = LAGFX_RD_OK;
    say(io, "DRAW: COMPLETED (%s): submit OK, fence signalled, %ux%u readback of colour 0 (VkFormat %d): %u of %u pixels differ from pixel 0, centre pixel bytes %s (the clear colour was 0.25 0.5 0.75 1)", nsyn + ndemote ? "NOT a reproduction: SYNTHETIC inputs" : "all inputs REAL", W, H, (int)col[0].fmt, differ, W * H - 1u, hex);
    for (uint32_t k = 0; k < ncol; k++) {
        if (!(res->out_known_mask & (1u << k))) say(io, "DRAW: FRAGMENT OUTPUT colour %u: UNKNOWN (VkFormat %d is not checked here)", k, (int)col[k].fmt);
        else if (off_each[k]) say(io, "DRAW: FRAGMENT OUTPUT colour %u: CHANGED (%u of %u pixels differ from the clear colour)", k, off_each[k], W * H);
        else say(io, "DRAW: FRAGMENT OUTPUT colour %u: NOT PROVEN - every pixel still holds the clear colour (the fragment stage may not have run, discarded every pixel, or wrote nothing)", k);
    }
    say(io, "DRAW: submit/fence = COMPLETED; output changed on attachments mask 0x%x of checked mask 0x%x (completion is NOT a rendering check)", res->out_changed_mask, res->out_known_mask);
    /* resources are released only after a COMPLETED draw (a hung / lost one may still use them) */
    vkDestroyFence(dev, fence, NULL);
    lagfx_vk_cmdbuf_free(vk, cb);
    if (pool) vkDestroyDescriptorPool(dev, pool, NULL);
    if (smp) vkDestroySampler(dev, smp, NULL);
    for (uint32_t i = 0; i < nxs; i++) vkDestroySampler(dev, xsmp[i], NULL);
    vkDestroyPipeline(dev, pl, NULL);
    vkDestroyShaderModule(dev, vm, NULL), vkDestroyShaderModule(dev, fm, NULL);
}

#else
void lagfx_repro_draw_stub_unused(void) {}
#endif
