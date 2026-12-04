/*
 * libapplegfx-vulkan — experimental GPU feature profile for the ARM64 (VMAPPLE) CmdGetDeviceInfo2 reply
 * src/protocol/gpu_profile.h
 *
 * SPDX-License-Identifier: MIT
 *
 * What the device reports to the guest ("TileShaders: no") is not the same as switching host GPU features off: the host GPU, Vulkan and every shader stage stay as they are;
 * only the guest's capability query changes, so the guest may choose another rendering path. WHETHER the guest does that is unverified (a device test decides), and the
 * meaning of the keys on an ARM64 guest is taken from the comments of the x86 table in ops_misc.c (key 0x17 TileShaders, key 0x18 ImageBlocks): [I] inferred, not independently verified.
 *
 * Selected by the environment variable LAGFX_ARM64_GPU_PROFILE (a name of this library, new in this change): default | no_tile | no_imageblock | no_tile_imageblock.
 * default (and an unset variable) leaves the reply byte-for-byte what it always was. Only keys 0x17 and 0x18 can change; 0x21 (SupportFlags2024), 0x25 (HostGPUFamily) and the rest never do.
 * An unknown value is NOT guessed: it falls back to default and is reported.
 */
#ifndef LAGFX_PROTOCOL_GPU_PROFILE_H
#define LAGFX_PROTOCOL_GPU_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { uint32_t key; uint32_t value; } lagfx_devinfo_pair_t;

typedef enum {
    LAGFX_GPU_PROFILE_DEFAULT = 0,
    LAGFX_GPU_PROFILE_NO_TILE,
    LAGFX_GPU_PROFILE_NO_IMAGEBLOCK,
    LAGFX_GPU_PROFILE_NO_TILE_IMAGEBLOCK,
} lagfx_gpu_profile_t;

#define LAGFX_DEVINFO_KEY_TILE_SHADERS 0x17u
#define LAGFX_DEVINFO_KEY_IMAGE_BLOCKS 0x18u

/* NULL or "" -> default (recognized). *recognized (optional) is false for any other unknown text, which also yields default. */
lagfx_gpu_profile_t lagfx_gpu_profile_parse(const char *text, bool *recognized);
const char *lagfx_gpu_profile_name(lagfx_gpu_profile_t p);
/* Sets the value of key 0x17 and/or 0x18 to 0 per the profile (only keys that are present; the table is otherwise untouched). Returns how many values changed. */
size_t lagfx_gpu_profile_apply(lagfx_devinfo_pair_t *pairs, size_t n, lagfx_gpu_profile_t p);

#endif
