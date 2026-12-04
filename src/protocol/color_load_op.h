/* libapplegfx-vulkan - Metal colour load action -> Vulkan load op (one place, unit-tested).
 * MTLLoadAction: 0 DontCare, 1 Load, 2 Clear. DontCare lets the app treat the old contents as undefined; a tiler (Adreno) then does NOT fill the tile from memory, so a blend / read of the
 * destination in that pass can see tile garbage that a desktop-style driver (lavapipe) shows as 0. `dontcare_mode` (env LAGFX_COLOR_DONTCARE_LOAD=1 LOAD / =2 CLEAR(0), default OFF, an A/B switch for the
 * Adreno 730 pass 28 slot1 NaN/Inf region, run 20261205-011630-937) keeps the existing contents instead: always legal for DontCare, costs tile-load bandwidth.
 * SPDX-License-Identifier: MIT */
#ifndef LAGFX_COLOR_LOAD_OP_H
#define LAGFX_COLOR_LOAD_OP_H
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

/* 0 = off (default), 1 = DontCare -> LOAD (env LAGFX_COLOR_DONTCARE_LOAD=1), 2 = DontCare -> CLEAR(0,0,0,0) (=2: removes any undefined/old value; destroys content the guest may have wanted to keep). */
static inline int lagfx_color_dontcare_mode(void) { const char *e = getenv("LAGFX_COLOR_DONTCARE_LOAD"); return (e && e[0] >= '1' && e[0] <= '2' && !e[1]) ? e[0] - '0' : 0; }
static inline VkAttachmentLoadOp lagfx_color_load_op(uint32_t mtl_load, int dontcare_mode) {
    if (mtl_load == 2u) return VK_ATTACHMENT_LOAD_OP_CLEAR;
    if (mtl_load == 1u) return VK_ATTACHMENT_LOAD_OP_LOAD;
    return dontcare_mode == 1 ? VK_ATTACHMENT_LOAD_OP_LOAD : dontcare_mode == 2 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
}
#endif
