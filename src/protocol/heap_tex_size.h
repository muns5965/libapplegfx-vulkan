/*
 * libapplegfx-vulkan — heap texture size and alignment (information tags 451 = 0x1c3 and 469 = 0x1d5)
 * src/protocol/heap_tex_size.h
 *
 * Apple's host (henge/devices/pvg_metal.m, info(): tags 451 / 469) builds an MTLTextureDescriptor from the record and answers [MTLDevice heapTextureSizeAndAlignWithDescriptor:]
 * as {u64 size, u64 align} into the guest's buffer. The record is the descriptor (v1 for 451: 24 bytes used; v2 for 469: 27 bytes used) followed by {u32 buffer ref, u64 offset}
 * (451: ref at 0x20, offset at 0x24; 469: ref at 0x28, offset at 0x2c). This file decodes the two descriptors with the same byte offsets as Apple's descriptor_v1 / descriptor_v2 and
 * computes the answer with the device: the memory requirements of a temporary VkImage of the same format / extent / levels / layers (vkGetImageMemoryRequirements). Without a device (or
 * with a format / image the device refuses) it falls back to a documented formula (tightly packed levels, layers, samples). lagfx has no heaps: the guest lays its heap out with these
 * numbers and each texture is later created as a plain image, so the answer only has to be a size / alignment the guest can place textures with; it is NOT the number an Apple GPU
 * returns (that needs Apple hardware to measure).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef LAGFX_PROTOCOL_HEAP_TEX_SIZE_H
#define LAGFX_PROTOCOL_HEAP_TEX_SIZE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct lagfx_vk_state;

typedef struct {
    uint32_t type;          /* MTLTextureType: 0 1D, 1 1DArray, 2 2D, 3 2DArray, 4 2DMS, 5 Cube, 6 CubeArray, 7 3D, 8 2DMSArray, 9 TextureBuffer */
    uint32_t mtl_format;    /* MTLPixelFormat */
    uint32_t width, height, depth, mips, samples, layers;   /* as in the guest's descriptor (0 kept as 0; the size code treats a 0 as 1) */
    uint32_t usage;         /* MTLTextureUsage bits */
} lagfx_heap_tex_desc_t;

/* v1 (tag 451 / object tags 0x14 0x15): type = d[0] & 0xf, usage = d[1], format = d[2] | d[3] << 8, width @4, height @8, depth @12 (u32), mips @16, samples @18, layers @20 (u16).
 * false when `n` < 24. */
bool lagfx_heap_tex_decode_v1(const uint8_t *d, size_t n, lagfx_heap_tex_desc_t *o);
/* v2 (tag 469 / object tags 0x34 0x38): type = d[0] & 0xf, format = d[1] | d[2] << 8, usage @3 (u32), width @7, height @11, depth @15 (u32), mips @19, samples @21, layers @23 (u16).
 * false when `n` < 27. */
bool lagfx_heap_tex_decode_v2(const uint8_t *d, size_t n, lagfx_heap_tex_desc_t *o);

/* Size and alignment (bytes) a texture of this description takes in a heap. `vk` may be NULL / uninitialised (formula). *from_device (optional) tells which one answered. Both outputs are
 * non-zero for every description (an unknown format answers one page); alignment is at least 4096 and size a multiple of it. */
void lagfx_heap_tex_size_align(const lagfx_heap_tex_desc_t *d, struct lagfx_vk_state *vk, uint64_t *size, uint64_t *align, bool *from_device);

#endif
