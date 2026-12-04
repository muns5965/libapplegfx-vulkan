/* libapplegfx-vulkan — see gpu_profile.h. SPDX-License-Identifier: MIT */
#include "gpu_profile.h"
#include <string.h>

lagfx_gpu_profile_t lagfx_gpu_profile_parse(const char *text, bool *recognized) {
    if (recognized) *recognized = true;
    if (!text || !*text || strcmp(text, "default") == 0) return LAGFX_GPU_PROFILE_DEFAULT;
    if (strcmp(text, "no_tile") == 0) return LAGFX_GPU_PROFILE_NO_TILE;
    if (strcmp(text, "no_imageblock") == 0) return LAGFX_GPU_PROFILE_NO_IMAGEBLOCK;
    if (strcmp(text, "no_tile_imageblock") == 0) return LAGFX_GPU_PROFILE_NO_TILE_IMAGEBLOCK;
    if (recognized) *recognized = false;
    return LAGFX_GPU_PROFILE_DEFAULT;
}

const char *lagfx_gpu_profile_name(lagfx_gpu_profile_t p) {
    switch (p) {
    case LAGFX_GPU_PROFILE_NO_TILE: return "no_tile";
    case LAGFX_GPU_PROFILE_NO_IMAGEBLOCK: return "no_imageblock";
    case LAGFX_GPU_PROFILE_NO_TILE_IMAGEBLOCK: return "no_tile_imageblock";
    default: return "default";
    }
}

size_t lagfx_gpu_profile_apply(lagfx_devinfo_pair_t *pairs, size_t n, lagfx_gpu_profile_t p) {
    size_t changed = 0;
    if (!pairs || p == LAGFX_GPU_PROFILE_DEFAULT) return 0;
    const bool tile = p == LAGFX_GPU_PROFILE_NO_TILE || p == LAGFX_GPU_PROFILE_NO_TILE_IMAGEBLOCK;
    const bool ib = p == LAGFX_GPU_PROFILE_NO_IMAGEBLOCK || p == LAGFX_GPU_PROFILE_NO_TILE_IMAGEBLOCK;
    for (size_t i = 0; i < n; i++) {
        if (pairs[i].key == 0u) break;   /* the sentinel ends the table */
        if (tile && pairs[i].key == LAGFX_DEVINFO_KEY_TILE_SHADERS && pairs[i].value != 0u) { pairs[i].value = 0u; changed++; }
        if (ib && pairs[i].key == LAGFX_DEVINFO_KEY_IMAGE_BLOCKS && pairs[i].value != 0u) { pairs[i].value = 0u; changed++; }
    }
    return changed;
}
