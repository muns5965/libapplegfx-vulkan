/* heap texture size and alignment: see heap_tex_size.h. SPDX-License-Identifier: MIT */
#include "heap_tex_size.h"
#include "../common/le.h"
#include "../vulkan/instance.h"
#include "../vulkan/pixfmt.h"
#include <string.h>

#define PAGE 4096ull

bool lagfx_heap_tex_decode_v1(const uint8_t *d, size_t n, lagfx_heap_tex_desc_t *o) {
    if (!d || !o || n < 24u) return false;
    memset(o, 0, sizeof *o);
    o->type = d[0] & 0xfu; o->usage = d[1]; o->mtl_format = d[2] | (uint32_t)d[3] << 8;
    o->width = lagfx_le32(d + 4); o->height = lagfx_le32(d + 8); o->depth = lagfx_le32(d + 12);
    o->mips = lagfx_le16(d + 16); o->samples = lagfx_le16(d + 18); o->layers = lagfx_le16(d + 20);
    return true;
}

bool lagfx_heap_tex_decode_v2(const uint8_t *d, size_t n, lagfx_heap_tex_desc_t *o) {
    if (!d || !o || n < 27u) return false;
    memset(o, 0, sizeof *o);
    o->type = d[0] & 0xfu; o->mtl_format = d[1] | (uint32_t)d[2] << 8; o->usage = lagfx_le32(d + 3);
    o->width = lagfx_le32(d + 7); o->height = lagfx_le32(d + 11); o->depth = lagfx_le32(d + 15);
    o->mips = lagfx_le16(d + 19); o->samples = lagfx_le16(d + 21); o->layers = lagfx_le16(d + 23);
    return true;
}

static uint32_t one(uint32_t v) { return v ? v : 1u; }
static uint32_t shr1(uint32_t v, uint32_t l) { v = l >= 31u ? 0u : v >> l; return v ? v : 1u; }
static uint64_t round_up(uint64_t v, uint64_t a) { return (v + a - 1u) / a * a; }

/* the levels of a full chain for the largest extent */
static uint32_t chain_len(uint32_t w, uint32_t h, uint32_t dpt) {
    uint32_t m = w > h ? w : h; if (dpt > m) m = dpt;
    uint32_t n = 1; while (m > 1u) { m >>= 1; n++; }
    return n;
}

void lagfx_heap_tex_size_align(const lagfx_heap_tex_desc_t *d, struct lagfx_vk_state *vk, uint64_t *size, uint64_t *align, bool *from_device) {
    uint64_t sz = 0, al = PAGE; bool dev = false;
    if (from_device) *from_device = false;
    if (!d) { if (size) *size = PAGE; if (align) *align = PAGE; return; }
    const bool is3d = d->type == 7u, is1d = d->type <= 1u, cube = d->type == 5u || d->type == 6u;
    const uint32_t w = one(d->width), h = is1d ? 1u : one(d->height), dpt = is3d ? one(d->depth) : 1u;
    uint32_t mips = one(d->mips), full = chain_len(w, h, dpt);
    if (mips > full) mips = full;
    uint32_t layers = is3d ? 1u : one(d->layers); if (cube) layers *= 6u;
    uint32_t samples = (d->type == 4u || d->type == 8u) ? one(d->samples) : 1u;
    const lagfx_pixfmt_info_t *fi = lagfx_pixfmt_find(d->mtl_format);

    if (fi && fi->vk != VK_FORMAT_UNDEFINED && vk && vk->initialized && vk->device != VK_NULL_HANDLE) {
        VkImageUsageFlags u = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (d->usage & 4u /* MTLTextureUsageRenderTarget */)
            u |= (fi->aspect & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0,
            .imageType = is3d ? VK_IMAGE_TYPE_3D : is1d ? VK_IMAGE_TYPE_1D : VK_IMAGE_TYPE_2D, .format = fi->vk, .extent = { w, h, dpt }, .mipLevels = mips, .arrayLayers = layers,
            .samples = (VkSampleCountFlagBits)samples, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = u, .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
        VkImage img = VK_NULL_HANDLE;
        if (vkCreateImage(vk->device, &ci, NULL, &img) == VK_SUCCESS && img != VK_NULL_HANDLE) {
            VkMemoryRequirements rq; vkGetImageMemoryRequirements(vk->device, img, &rq);
            vkDestroyImage(vk->device, img, NULL);
            if (rq.size) { sz = rq.size; if (rq.alignment > al) al = rq.alignment; dev = true; }
        }
    }
    if (!dev) {   /* formula: tightly packed levels x layers x samples (an unknown format: one page) */
        for (uint32_t l = 0; l < mips; l++) sz += lagfx_pixfmt_image_bytes(d->mtl_format, shr1(w, l), shr1(h, l), shr1(dpt, l));
        sz *= (uint64_t)layers * samples;
    }
    if (!sz) sz = PAGE;
    sz = round_up(sz, al);
    if (size) *size = sz;
    if (align) *align = al;
    if (from_device) *from_device = dev;
}
