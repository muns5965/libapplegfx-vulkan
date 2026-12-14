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

static bool make_img_lv(struct lagfx_vk_state *vk, VkFormat fmt, uint32_t w, uint32_t h, uint32_t levels, VkImageUsageFlags use, VkImageAspectFlags aspect, img_t *o) {
    memset(o, 0, sizeof *o);
    o->fmt = fmt;
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt, .extent = { w, h, 1 }, .mipLevels = levels, .arrayLayers = 1,
                             .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = use, .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    if (vkCreateImage(vk->device, &ci, NULL, &o->img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr;
    vkGetImageMemoryRequirements(vk->device, o->img, &mr);
    uint32_t mt;
    if (!find_mem(vk, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &mt) && !find_mem(vk, mr.memoryTypeBits, 0, &mt)) return false;
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt };
    if (vkAllocateMemory(vk->device, &ai, NULL, &o->mem) != VK_SUCCESS || vkBindImageMemory(vk->device, o->img, o->mem, 0) != VK_SUCCESS) return false;
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = { aspect, 0, levels, 0, 1 } };
    return vkCreateImageView(vk->device, &vi, NULL, &o->view) == VK_SUCCESS;
}
static bool make_img(struct lagfx_vk_state *vk, VkFormat fmt, uint32_t w, uint32_t h, VkImageUsageFlags use, VkImageAspectFlags aspect, img_t *o) { return make_img_lv(vk, fmt, w, h, 1, use, aspect, o); }

static void barrier_lv(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect, uint32_t levels, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                               .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = { aspect, 0, levels, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
static void barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to) { barrier_lv(cb, img, aspect, 1, from, to); }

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
static VkFormat col_fmt_of(const lagfx_pipeline_desc_t *d, uint32_t i) {
    VkFormat f = d->n_color >= 2u ? (VkFormat)d->color_formats[i] : d->color_format;
    return f == VK_FORMAT_UNDEFINED ? VK_FORMAT_B8G8R8A8_UNORM : f;
}

/* Does the capture give colour attachment i its initial contents (clear value or pre image) in a form this runner can apply to the target of W x H? */
static const lagfx_replay_att_t *init_att(const lagfx_bundle_t *b, const lagfx_replay_t *rp, uint32_t i, uint32_t W, uint32_t H, char *why, size_t wn) {
    why[0] = 0;
    if (!rp || !rp->ok) { snprintf(why, wn, "no capture"); return NULL; }
    const lagfx_replay_att_t *a = lagfx_replay_find_att(rp, i);
    if (!a) { snprintf(why, wn, "attachment %u not in the capture pass", i); return NULL; }
    if (!a->ok) { snprintf(why, wn, "attachment %u: %s", i, a->why); return NULL; }
    if (a->vkfmt != (uint32_t)col_fmt_of(&b->desc, i)) { snprintf(why, wn, "attachment %u: captured VkFormat %u differs from the pipeline's %d", i, a->vkfmt, (int)col_fmt_of(&b->desc, i)); return NULL; }
    if (!a->use_clear && (a->w != W || a->h != H)) { snprintf(why, wn, "attachment %u: pre image %ux%u differs from the target %ux%u", i, a->w, a->h, W, H); return NULL; }
    return a;
}

static VkCompareOp mtl_cmp(uint32_t m) {
    static const VkCompareOp t[8] = { VK_COMPARE_OP_NEVER, VK_COMPARE_OP_LESS, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_LESS_OR_EQUAL, VK_COMPARE_OP_GREATER, VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_ALWAYS };
    return m < 8u ? t[m] : VK_COMPARE_OP_ALWAYS;
}

static VkStencilOp mtl_sop(uint32_t m) {
    static const VkStencilOp t[8] = { VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_INCREMENT_AND_CLAMP, VK_STENCIL_OP_DECREMENT_AND_CLAMP, VK_STENCIL_OP_INVERT, VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_DECREMENT_AND_WRAP };
    return m < 8u ? t[m] : VK_STENCIL_OP_KEEP;
}

static bool fmt_is_int(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8_UINT: case VK_FORMAT_R8_SINT: case VK_FORMAT_R8G8_UINT: case VK_FORMAT_R8G8_SINT: case VK_FORMAT_R8G8B8A8_UINT: case VK_FORMAT_R8G8B8A8_SINT: case VK_FORMAT_R16_UINT: case VK_FORMAT_R16_SINT:
    case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R16G16B16A16_UINT: case VK_FORMAT_R16G16B16A16_SINT: case VK_FORMAT_R32_UINT: case VK_FORMAT_R32_SINT: case VK_FORMAT_R32G32_UINT:
    case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R32G32B32A32_UINT: case VK_FORMAT_R32G32B32A32_SINT: return true;
    default: return false;
    }
}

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
    {
        uint32_t napp = 0, nclr = 0;
        char why[96] = "", w1[96];
        for (uint32_t i = 0; i < ncol; i++) {
            const lagfx_replay_att_t *a = init_att(b, rp, i, w, h, w1, sizeof w1);
            if (a) napp++, nclr += a->use_clear ? 1u : 0u;
            else if (!why[0]) snprintf(why, sizeof why, "%s", w1);
        }
        if (napp == ncol && rp->earlier_draws == 0) ri_add(o, &n, &ns, "attachment initial contents", LAGFX_RI_REAL, "%u colour attachment(s): %u cleared as the pass did (captured clear value), %u uploaded from cap_att pre= (what framebuffer fetch / blending reads); state BEFORE the pass, no earlier captured draw in it (draws that the capture selection filtered out are not known)", ncol, nclr, ncol - nclr);
        else if (napp == ncol) ri_add(o, &n, &ns, "attachment initial contents", LAGFX_RI_SYNTHETIC, "pass-start contents restored for %u attachment(s), but %u earlier captured draw(s) of the same pass wrote them before this draw and are NOT replayed", ncol, rp->earlier_draws);
        else ri_add(o, &n, &ns, "attachment initial contents", LAGFX_RI_SYNTHETIC, "%u of %u attachment(s) restored, the rest cleared to 0.25 0.5 0.75 1 (%s)", napp, ncol, rp && rp->ok ? why : "never recorded in a bundle; a Render Replay capture holds cap_att pre=");
    }
    if (d->ds_depth_format || d->ds_stencil_format || d->depth_format != VK_FORMAT_UNDEFINED) {
        const bool st = d->ds_stencil_format || (d->depth_format != VK_FORMAT_UNDEFINED && fmt_has_stencil(d->depth_format));
        if (rp && rp->ok && rp->pass.depth_load == 2u && (!st || rp->pass.stencil_load == 2u)) ri_add(o, &n, &ns, "depth/stencil contents", LAGFX_RI_REAL, "cleared as the pass did: depth %g%s", rp->pass.depth_clear, st ? ", stencil clear value from the capture" : "");
        else ri_add(o, &n, &ns, "depth/stencil contents", LAGFX_RI_SYNTHETIC, "cleared to depth 1 / stencil 0 (%s)", rp && rp->ok ? "the pass loads depth / stencil contents, which the capture does not record" : "not recorded in a bundle");
    }
    ri_add(o, &n, &ns, "descriptor layout", b->n_dsl ? LAGFX_RI_REAL : LAGFX_RI_NONE, "%u binding(s): types / counts / stages from layout.binding", b->n_dsl);
    const bool rd = real_draw(b, rp), rok = rp && rp->ok;
    if (has_ubo) {
        cls_t c = classify(b, rp, 0);
        if (c.real == c.total) ri_add(o, &n, &ns, "uniform/storage buffer contents", LAGFX_RI_REAL, "%u binding(s) restored from the capture (bytes the draw bound)", c.total);
        else ri_add(o, &n, &ns, "uniform/storage buffer contents", LAGFX_RI_SYNTHETIC, "%u of %u binding(s) restored, the rest zero-filled 64 KiB (%s)", c.real, c.total, rok ? c.why : "no capture: the bundle holds the binding table only");
    } else ri_add(o, &n, &ns, "uniform/storage buffer contents", LAGFX_RI_NONE, "no buffer bindings");
    if (has_tex) {
        cls_t c = classify(b, rp, 1);
        if (c.real == c.total) ri_add(o, &n, &ns, "texture contents", LAGFX_RI_REAL, "%u binding(s): pixels from the capture, every mip level when the snapshot holds the chain (array bindings: element 0, as the executor writes it)", c.total);
        else ri_add(o, &n, &ns, "texture contents", LAGFX_RI_SYNTHETIC, "%u of %u binding(s) restored, the rest one 16x16 RGBA8 grey image (%s)", c.real, c.total, rok ? c.why : "no capture: format / size / mips not recorded in a bundle");
    } else ri_add(o, &n, &ns, "texture contents", LAGFX_RI_NONE, "no texture bindings");
    if (has_samp) {
        cls_t c = classify(b, rp, 2);
        if (c.real == c.total) ri_add(o, &n, &ns, "sampler state", LAGFX_RI_REAL, "%u binding(s): filter / address / lod / compare / border from the capture (anisotropy is not applied)", c.total);
        else ri_add(o, &n, &ns, "sampler state", LAGFX_RI_SYNTHETIC, "%u of %u binding(s) restored, the rest nearest / clamp (%s)", c.real, c.total, rok ? c.why : "the sampler is not recorded in a bundle");
    }
    if (has_att) {
        bool all = true;
        for (uint32_t i = 0; i < ncol; i++) { char w1[8]; if (!init_att(b, rp, i, w, h, w1, sizeof w1)) all = false; }
        if (all && rp->earlier_draws == 0) ri_add(o, &n, &ns, "input-attachment contents", LAGFX_RI_REAL, "the same restored pass-start contents as the colour attachments (the framebuffer-fetch source)");
        else ri_add(o, &n, &ns, "input-attachment contents", LAGFX_RI_SYNTHETIC, "the attachments' initial contents (%s)", all ? "earlier draws of the pass are not replayed" : "see 'attachment initial contents'");
    }
    if (d->n_vtx_inputs) {
        if (rd) ri_add(o, &n, &ns, "vertex buffer", LAGFX_RI_REAL, "%zu bytes from the captured vertex buffer at the bound offset (stride %u)%s", rp->vtx_len, rp->draw.vtx_stride, rp->nvs >= 2u ? ", and the other vertex streams of the layout" : "");
        else ri_add(o, &n, &ns, "vertex buffer", LAGFX_RI_SYNTHETIC, "covering triangle in every 16-byte slot (%s)", rok ? "the capture's vertex / index data is incomplete" : "vertex data is not in the bundle");
    } else ri_add(o, &n, &ns, "vertex buffer", LAGFX_RI_NONE, "the pipeline has no vertex inputs");
    if (rd && rp->draw.indexed) ri_add(o, &n, &ns, "index buffer", LAGFX_RI_REAL, "%zu index bytes (%s) from the capture", rp->idx_len, rp->draw.index_type ? "u32" : "u16");
    else if (rd) ri_add(o, &n, &ns, "index buffer", LAGFX_RI_REAL, "non-indexed draw, as recorded");
    else ri_add(o, &n, &ns, "index buffer", LAGFX_RI_SYNTHETIC, "non-indexed draw (whether the guest draw was indexed is not recorded)");
    if (b->n_push) ri_add(o, &n, &ns, "push constants", LAGFX_RI_SYNTHETIC, "%u range(s) declared: sizes REAL, values zero (not recorded in a bundle and the capture format has no push-constant record either)", b->n_push);
    else ri_add(o, &n, &ns, "push constants", LAGFX_RI_REAL, "none: the layout is derived from the SPIR-V and never declares a push range (the capture format records no push constants)");
    if (rd) ri_add(o, &n, &ns, "draw arguments", LAGFX_RI_REAL, "count %llu, instances %llu, first vertex %llu, base vertex %lld, base instance %llu (cap_draw n=%u)", (unsigned long long)rp->draw.count, (unsigned long long)rp->draw.instances,
                   (unsigned long long)rp->draw.first_vertex, (long long)rp->draw.base_vertex, (unsigned long long)rp->draw.base_instance, rp->draw.n);
    else ri_add(o, &n, &ns, "draw arguments", LAGFX_RI_SYNTHETIC, "3 vertices, 1 instance, first 0 (%s)", rok ? "the capture draw cannot be replayed as recorded" : "the guest's count/instances/first are not in the bundle; pass a Render Replay capture (--capture)");
    if (rok) ri_add(o, &n, &ns, "viewport", LAGFX_RI_REAL, "%g %g %g %g depth %g..%g from the capture (all zero = the guest set none = the whole target)", rp->draw.vp[0], rp->draw.vp[1], rp->draw.vp[2], rp->draw.vp[3], rp->draw.vp[4], rp->draw.vp[5]);
    else ri_add(o, &n, &ns, "viewport", LAGFX_RI_SYNTHETIC, "the whole target, depth 0..1 (dynamic state: the '# viewport' line of the bundle is a static placeholder)");
    if (rok) ri_add(o, &n, &ns, "scissor", LAGFX_RI_REAL, "%u %u %u %u from the capture (all zero = none set = the whole target)", rp->draw.sc[0], rp->draw.sc[1], rp->draw.sc[2], rp->draw.sc[3]);
    else ri_add(o, &n, &ns, "scissor", LAGFX_RI_SYNTHETIC, "the whole target (dynamic state, not recorded)");
    if (d->dyn_state) {
        const bool have_dep_fmt = d->ds_depth_format || d->ds_stencil_format || d->depth_format != VK_FORMAT_UNDEFINED;
        const bool stencil_unk = rok && have_dep_fmt && rp->draw.stencil_test && !rp->draw.has_stencil_ops;   /* stencil ops / masks / compare: only captures written before stencil_f= / stencil_b= existed lack them */
        if (rok && !stencil_unk) ri_add(o, &n, &ns, "dynamic encoder state", LAGFX_RI_REAL, "cull %u, winding %u, depth bias %g/%g/%g%s from the capture%s", rp->draw.cull, rp->draw.winding, rp->draw.bias[0], rp->draw.bias[1], rp->draw.bias[2],
                                         have_dep_fmt ? "; depth test / write / compare" : "", have_dep_fmt ? (rp->draw.stencil_test ? "; stencil test on with the recorded operations / masks / compare / reference" : "; stencil test off as recorded") : "");
        else ri_add(o, &n, &ns, "dynamic encoder state", LAGFX_RI_SYNTHETIC, "cull none, CCW, depth/stencil off, bias 0 (%s; which states are dynamic is REAL)", rok ? "cull / winding / bias / depth state come from the capture, but the stencil test is on and its operations / masks / compare are not recorded" : "values not recorded");
    } else ri_add(o, &n, &ns, "dynamic encoder state", LAGFX_RI_NONE, "the pipeline has none");
    if (d->blend_const_dyn && rok && rp->draw.has_blend_color) ri_add(o, &n, &ns, "blend constant", LAGFX_RI_REAL, "%g %g %g %g from the capture (cap_draw blend_const=)", rp->draw.blend_color[0], rp->draw.blend_color[1], rp->draw.blend_color[2], rp->draw.blend_color[3]);
    else if (d->blend_const_dyn) ri_add(o, &n, &ns, "blend constant", LAGFX_RI_SYNTHETIC, "0 0 0 0 (the blend constant is dynamic in this pipeline and %s)", rok ? "this capture was written before cap_draw recorded blend_const=" : "not recorded in a bundle");
    else ri_add(o, &n, &ns, "blend constant", LAGFX_RI_NONE, "the pipeline's blend state does not use a constant");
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
    lagfx_vk_adopt_vtxcaps(vk, &d);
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
    uint32_t ndemote_init = 0;
    img_t col[4];
    const lagfx_replay_att_t *ia[4] = { NULL, NULL, NULL, NULL };   /* the capture's initial contents per colour attachment (NULL = synthetic clear) */
    buf_t istg[4];
    memset(istg, 0, sizeof istg);
    uint32_t n_init = 0;
    lagfx_render_desc_t rd;
    memset(&rd, 0, sizeof rd);
    rd.width = W, rd.height = H, rd.color_count = ncol;
    for (uint32_t i = 0; i < ncol; i++) {
        VkFormat f = d0->n_color >= 2u ? (VkFormat)d0->color_formats[i] : d0->color_format;
        if (f == VK_FORMAT_UNDEFINED) f = VK_FORMAT_B8G8R8A8_UNORM;
        if (!make_img(vk, f, W, H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &col[i])) {
            say(io, "DRAW: SKIPPED: colour target %u (VkFormat %d) could not be created", i, (int)f); res->verdict = LAGFX_RD_SKIPPED; return;
        }
        rd.color[i] = (lagfx_render_attachment_t){ .view = col[i].view, .format = f, .samples = VK_SAMPLE_COUNT_1_BIT, .layout = col_layout, .load = VK_ATTACHMENT_LOAD_OP_LOAD, .store = VK_ATTACHMENT_STORE_OP_STORE };   /* the contents are set up explicitly before the pass */
        { char w1[96]; ia[i] = init_att(b, rp, i, W, H, w1, sizeof w1); if (ia[i]) n_init++; }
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
        if (rp && rp->ok && rp->pass.depth_load == 2u) rd.depth_stencil.clear.depthStencil.depth = rp->pass.depth_clear < 0.f ? 0.f : rp->pass.depth_clear > 1.f ? 1.f : rp->pass.depth_clear;
        if (rp && rp->ok && rp->pass.stencil_load == 2u) rd.depth_stencil.clear.depthStencil.stencil = rp->pass.stencil_clear;
    }

    /* ---- synthetic inputs: vertices, one resource per descriptor binding, push constants ---- */
    buf_t vb, db, rb, rb0;
    if (!make_buf(vk, BUF_BYTES, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &vb) ||
        !make_buf(vk, BUF_BYTES, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &db) ||
        !make_buf(vk, (VkDeviceSize)W * H * 16u * ncol, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb) || !make_buf(vk, (VkDeviceSize)W * H * 16u * ncol, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb0)) { say(io, "DRAW: SKIPPED: buffers"); res->verdict = LAGFX_RD_SKIPPED; return; }
    memset(db.map, 0, BUF_BYTES), memset(rb.map, 0, (size_t)W * H * 16u * ncol), memset(rb0.map, 0, (size_t)W * H * 16u * ncol);
    /* staging for the captured pass-start contents of the colour attachments */
    for (uint32_t i = 0; i < ncol; i++) {
        if (!ia[i] || ia[i]->use_clear) continue;
        if (make_buf(vk, ia[i]->len, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &istg[i])) memcpy(istg[i].map, ia[i]->data, ia[i]->len);
        else { ia[i] = NULL; n_init--; ndemote_init++; say(io, "DRAW INPUT DEMOTED to SYNTHETIC: attachment %u initial contents: staging buffer could not be created", i); }
    }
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
    buf_t rvb, rvbx[LAGFX_VTX_MAX_BINDINGS], rib, xbuf[LAGFX_BUNDLE_MAX_DSL];   /* rvb = stream 0, rvbx[j] = stream j >= 1 */
    memset(&rvb, 0, sizeof rvb), memset(rvbx, 0, sizeof rvbx), memset(&rib, 0, sizeof rib);
    uint32_t nxb = 0;
    struct { img_t img; buf_t stg; uint32_t w, h, bpp, nmip; uint64_t off[16]; uint32_t mw[16], mh[16]; } up[16];
    uint32_t nup = 0;
    VkSampler xsmp[LAGFX_BUNDLE_MAX_DSL];
    uint32_t nxs = 0;
    if (real && d0->n_vtx_inputs) {
        if (!make_buf(vk, rp->vtx_len < 16 ? 16 : rp->vtx_len, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &rvb)) { say(io, "DRAW: SKIPPED: captured vertex buffer"); res->verdict = LAGFX_RD_SKIPPED; return; }
        memset(rvb.map, 0, rp->vtx_len < 16 ? 16 : rp->vtx_len), memcpy(rvb.map, rp->vtx, rp->vtx_len);
        for (uint32_t j = 1; j < rp->nvs && j < LAGFX_VTX_MAX_BINDINGS; j++) {   /* the other vertex streams of the pipeline */
            const size_t vl = rp->vs[j].len < 16 ? 16 : rp->vs[j].len;
            if (!make_buf(vk, vl, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &rvbx[j])) { say(io, "DRAW: SKIPPED: captured vertex buffer of stream %u", j); res->verdict = LAGFX_RD_SKIPPED; return; }
            memset(rvbx[j].map, 0, vl), memcpy(rvbx[j].map, rp->vs[j].p, rp->vs[j].len);
        }
    }
    if (real && rp->draw.indexed) {
        if (!make_buf(vk, rp->idx_len < 16 ? 16 : rp->idx_len, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &rib)) { say(io, "DRAW: SKIPPED: captured index buffer"); res->verdict = LAGFX_RD_SKIPPED; return; }
        memset(rib.map, 0, rp->idx_len < 16 ? 16 : rp->idx_len), memcpy(rib.map, rp->idx, rp->idx_len);
    }
    ndemote += ndemote_init;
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
                        else if (make_img_lv(vk, (VkFormat)rb->vkfmt, rb->w, rb->h, rb->nmip ? rb->nmip : 1u, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &up[nup].img) && make_buf(vk, rb->len, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &up[nup].stg)) {
                            memcpy(up[nup].stg.map, rb->data, rb->len);
                            up[nup].w = rb->w, up[nup].h = rb->h, up[nup].bpp = rb->bpp, up[nup].nmip = rb->nmip ? rb->nmip : 1u;
                            for (uint32_t l = 0; l < up[nup].nmip; l++) up[nup].off[l] = rb->mip_off[l], up[nup].mw[l] = rb->mip_w[l], up[nup].mh[l] = rb->mip_h[l];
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
    /* initial contents of every colour attachment: the captured clear value / pass-start image, else the synthetic clear colour; then a copy of exactly those bytes is read back
     * (rb0), so the "did the fragment stage change anything" judgement compares against what the draw really started from (any format, no tolerance needed) */
    for (uint32_t i = 0; i < ncol; i++) {
        barrier(cb, col[i].img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        if (ia[i] && !ia[i]->use_clear) {
            VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
            vkCmdCopyBufferToImage(cb, istg[i].buf, col[i].img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
        } else {
            const float *cv = ia[i] ? ia[i]->clear : (const float[4]){ 0.25f, 0.5f, 0.75f, 1.f };
            VkClearColorValue cc;
            if (fmt_is_int(col[i].fmt)) for (int k = 0; k < 4; k++) cc.uint32[k] = cv[k] > 0.f ? (uint32_t)cv[k] : 0u;
            else for (int k = 0; k < 4; k++) cc.float32[k] = cv[k];
            VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cb, col[i].img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cc, 1, &sr);
        }
        barrier(cb, col[i].img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy cp0 = { .bufferOffset = (VkDeviceSize)i * W * H * 16u, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
        vkCmdCopyImageToBuffer(cb, col[i].img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb0.buf, 1, &cp0);
        barrier(cb, col[i].img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, col_layout);
    }
    if (have_dep) barrier(cb, dep.img, VK_IMAGE_ASPECT_DEPTH_BIT | (fmt_has_stencil(dfmt) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    if (need_tex) {
        barrier(cb, tex.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearColorValue cc = { .float32 = { 0.5f, 0.5f, 0.5f, 1.f } };
        VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdClearColorImage(cb, tex.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cc, 1, &sr);
        barrier(cb, tex.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    }
    for (uint32_t i = 0; i < nup; i++) {
        barrier_lv(cb, up[i].img.img, VK_IMAGE_ASPECT_COLOR_BIT, up[i].nmip, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy cps[16];
        for (uint32_t l = 0; l < up[i].nmip; l++) cps[l] = (VkBufferImageCopy){ .bufferOffset = up[i].off[l], .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1 }, .imageExtent = { up[i].mw[l] ? up[i].mw[l] : up[i].w, up[i].mh[l] ? up[i].mh[l] : up[i].h, 1 } };
        vkCmdCopyBufferToImage(cb, up[i].stg.buf, up[i].img.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, up[i].nmip, cps);
        barrier_lv(cb, up[i].img.img, VK_IMAGE_ASPECT_COLOR_BIT, up[i].nmip, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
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
    if (d0->blend_const_dyn) { const float zero[4] = { 0, 0, 0, 0 }; vkCmdSetBlendConstants(cb, rp && rp->ok && rp->draw.has_blend_color ? rp->draw.blend_color : zero); }   /* a capture older than blend_const= leaves it SYNTHETIC zero */
    if (d0->dyn_state && vk->have_eds) {   /* the encoder state the pipeline leaves dynamic */
        const lagfx_cap_draw_t *cd = (rp && rp->ok) ? &rp->draw : NULL;
        if (cd) {   /* Metal cull 0 none / 1 front / 2 back; winding 0 CW / 1 CCW; bias const, slope, clamp (as apply_encoder_state of the executor) */
            vk->eds.cull(cb, cd->cull == 1u ? VK_CULL_MODE_FRONT_BIT : cd->cull == 2u ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
            vk->eds.front_face(cb, cd->winding ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE);
            float clamp = cd->bias[2];
            if (clamp != 0.f && !vk->have_depth_bias_clamp) { clamp = 0.f; ndemote++; say(io, "DRAW INPUT DEMOTED to SYNTHETIC: depth bias clamp %g is not supported by this device (dropped)", cd->bias[2]); }
            vkCmdSetDepthBias(cb, cd->bias[0], clamp, cd->bias[1]);
        } else vk->eds.cull(cb, VK_CULL_MODE_NONE), vk->eds.front_face(cb, VK_FRONT_FACE_COUNTER_CLOCKWISE), vkCmdSetDepthBias(cb, 0.f, 0.f, 0.f);
        if (have_dep) {
            vk->eds.depth_test(cb, cd && cd->depth_test ? VK_TRUE : VK_FALSE), vk->eds.depth_write(cb, cd && cd->depth_write ? VK_TRUE : VK_FALSE);
            vk->eds.depth_compare(cb, cd && cd->depth_test ? mtl_cmp(cd->depth_cmp) : VK_COMPARE_OP_ALWAYS);
            /* stencil: on/off, reference, and (captures with stencil_f= / stencil_b=) the operations / masks / compare per face; an older capture keeps KEEP / ALWAYS / 0xff (reported SYNTHETIC when the test is on) */
            vk->eds.stencil_test(cb, cd && cd->stencil_test ? VK_TRUE : VK_FALSE);
            if (cd && cd->has_stencil_ops) {
                const VkStencilFaceFlags fc[2] = { VK_STENCIL_FACE_FRONT_BIT, VK_STENCIL_FACE_BACK_BIT };
                const uint32_t *f[2] = { cd->stencil_f, cd->stencil_b };
                for (int i = 0; i < 2; i++) {
                    vk->eds.stencil_op(cb, fc[i], mtl_sop(f[i][1]), mtl_sop(f[i][3]), mtl_sop(f[i][2]), mtl_cmp(f[i][0]));
                    vkCmdSetStencilCompareMask(cb, fc[i], f[i][4]), vkCmdSetStencilWriteMask(cb, fc[i], f[i][5]);
                }
            } else {
                vk->eds.stencil_op(cb, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_ALWAYS);
                vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, 0xff), vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, 0xff);
            }
            vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_BIT, cd ? cd->sref[0] : 0u), vkCmdSetStencilReference(cb, VK_STENCIL_FACE_BACK_BIT, cd ? cd->sref[1] : 0u);
        }
    } else if (d0->dyn_state) { say(io, "DRAW: SKIPPED: the pipeline needs extended dynamic state this device does not have enabled"); res->verdict = LAGFX_RD_SKIPPED; return; }
    if (d0->n_vtx_inputs) {
        VkDeviceSize off = 0;
        const uint32_t nvb = d0->vtx_nbind >= 2u ? (d0->vtx_nbind < LAGFX_VTX_MAX_BINDINGS ? d0->vtx_nbind : LAGFX_VTX_MAX_BINDINGS) : 1u;   /* one buffer per vertex stream: the captured ones, or the same synthetic one for all */
        for (uint32_t j = 0; j < nvb; j++) vkCmdBindVertexBuffers(cb, j, 1, real ? (j ? &rvbx[j].buf : &rvb.buf) : &vb.buf, &off);
    }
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
    /* Did the fragment stage change anything? Judged per attachment against the INITIAL contents (rb0: the bytes read back after the clear / upload and before the pass; for a pass-start image
     * restored from the capture that is the captured content, else the synthetic clear colour). "Completed" alone does not prove the fragment shader ran: a clipped triangle, a discard on every
     * pixel or a shader that never wrote leave the initial contents behind. Exact byte comparison: both sides are readbacks of the same format. */
    res->out_known_mask = res->out_changed_mask = 0;
    uint32_t off_each[4] = { 0 };
    const uint8_t *px0 = rb0.map;
    for (uint32_t k = 0; k < ncol; k++) {
        const uint32_t tb = lagfx_replay_fmt_bpp((uint32_t)col[k].fmt);
        if (!tb) continue;
        res->out_known_mask |= 1u << k;
        const uint8_t *a1 = px + (size_t)k * W * H * 16u, *a0 = px0 + (size_t)k * W * H * 16u;
        for (size_t i = 0; i < (size_t)W * H; i++) if (memcmp(a1 + i * tb, a0 + i * tb, tb)) off_each[k]++;
        if (off_each[k]) res->out_changed_mask |= 1u << k;
    }
    res->center_nonclear = res->out_known_mask ? (res->out_changed_mask ? 1u : 0u) : 2u;
    res->w = W, res->h = H, res->ncol = ncol;
    for (uint32_t k = 0; k < ncol && k < 4u; k++) res->off_px[k] = off_each[k], res->fmt[k] = (int32_t)col[k].fmt;
    {   /* LAGFX_REPRO_DRAW_DUMP=<existing dir>: the readback of every attachment as colour<k>.raw (tightly packed, the format's bytes per pixel) + colour<k>.txt ("w h vkformat bytes_per_pixel"), for the repro verdict's image comparison */
        const char *dd = getenv("LAGFX_REPRO_DRAW_DUMP");
        for (uint32_t k = 0; dd && dd[0] && k < ncol; k++) {
            const uint32_t tb = lagfx_replay_fmt_bpp((uint32_t)col[k].fmt);
            char path[1200];
            if (!tb) continue;
            snprintf(path, sizeof path, "%s/colour%u.raw", dd, k);
            FILE *f = fopen(path, "wb");
            if (f) {
                const uint8_t *a1 = px + (size_t)k * W * H * 16u;
                for (size_t i = 0; i < (size_t)W * H; i++) fwrite(a1 + i * tb, 1, tb, f);
                fclose(f);
            }
            snprintf(path, sizeof path, "%s/colour%u.txt", dd, k);
            f = fopen(path, "w");
            if (f) { fprintf(f, "%u %u %d %u\n", W, H, (int)col[k].fmt, tb); fclose(f); }
        }
    }
    res->verdict = LAGFX_RD_OK;
    say(io, "DRAW: COMPLETED (%s): submit OK, fence signalled, %ux%u readback of colour 0 (VkFormat %d): %u of %u pixels differ from pixel 0, centre pixel bytes %s (initial contents: %s)", nsyn + ndemote ? "NOT a reproduction: SYNTHETIC inputs" : "all inputs REAL", W, H, (int)col[0].fmt, differ, W * H - 1u, hex, n_init == ncol ? "restored from the capture" : n_init ? "partly restored from the capture, the rest the clear colour 0.25 0.5 0.75 1" : "the clear colour 0.25 0.5 0.75 1");
    for (uint32_t k = 0; k < ncol; k++) {
        if (!(res->out_known_mask & (1u << k))) say(io, "DRAW: FRAGMENT OUTPUT colour %u: UNKNOWN (VkFormat %d is not checked here)", k, (int)col[k].fmt);
        else if (off_each[k]) say(io, "DRAW: FRAGMENT OUTPUT colour %u: CHANGED (%u of %u pixels differ from the initial contents)", k, off_each[k], W * H);
        else say(io, "DRAW: FRAGMENT OUTPUT colour %u: NOT PROVEN - every pixel still holds its initial contents (the fragment stage may not have run, discarded every pixel, or wrote nothing)", k);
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
