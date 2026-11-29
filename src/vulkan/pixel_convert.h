/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — pixel format helpers shared by the readback / write-back paths (CPU only, no Vulkan dependency)
 * src/vulkan/pixel_convert.h
 *
 *  - lagfx_texel_bytes / lagfx_readback_size: texel size of a VkFormat (as its integer value) and the overflow-checked tight size of a w x h readback.
 *  - lagfx_half_to_unorm8 / lagfx_unorm8_to_half: binary16 <-> 8-bit unorm. half -> u8 is round-to-nearest of clamp(v, 0, 1) * 255; NaN, negative and -0 -> 0, +inf and >= 1 -> 255.
 *    u8 -> half is the exact nearest binary16 of v / 255 (round to nearest even), so u8 -> half -> u8 is the identity for all 256 values.
 *  - lagfx_rgha_to_bgra8 / lagfx_bgra8_to_rgha: the guest 'RGhA' surface (RGBA16Float, memory order R,G,B,A, little-endian halves) <-> BGRA8 (memory order B,G,R,A). No
 *    gamma / tonemap: the values are only clamped to [0, 1]; whether the guest expects more is NOT known (device-only).
 */
#ifndef LAGFX_VULKAN_PIXEL_CONVERT_H
#define LAGFX_VULKAN_PIXEL_CONVERT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* VkFormat integer values used by the library (vulkan_core.h) */
#define LAGFX_VKF_R8_UNORM           9u
#define LAGFX_VKF_R8G8_UNORM         16u
#define LAGFX_VKF_R8G8B8A8_UNORM     37u
#define LAGFX_VKF_B8G8R8A8_UNORM     44u
#define LAGFX_VKF_R16_SFLOAT         76u
#define LAGFX_VKF_R16G16B16A16_SFLOAT 97u
#define LAGFX_VKF_R32G32B32A32_SFLOAT 109u

/* Bytes per texel of the image formats the library reads back: R8 1, RG8 / R16 2, RGBA16F / RGBA16 / RG32F 8, RGBA32F 16, everything else 4 (the 32-bit formats). */
uint32_t lagfx_texel_bytes(uint32_t vkformat);

/* Tight readback size of a w x h image: *stride = w * bpp, *need = stride * h, computed in 64 bits and refused (false) on zero extents or when it does not fit size_t. */
bool lagfx_readback_size(uint32_t w, uint32_t h, uint32_t bpp, size_t *stride, size_t *need);

uint8_t  lagfx_half_to_unorm8(uint16_t h);
uint16_t lagfx_unorm8_to_half(uint8_t v);

/* src: w x h RGhA pixels, src_stride bytes per row (>= w * 8); dst: BGRA8, dst_stride >= w * 4. Returns false on bad arguments. */
bool lagfx_rgha_to_bgra8(const uint8_t *src, size_t src_stride, uint8_t *dst, size_t dst_stride, uint32_t w, uint32_t h);
bool lagfx_bgra8_to_rgha(const uint8_t *src, size_t src_stride, uint8_t *dst, size_t dst_stride, uint32_t w, uint32_t h);

#endif
