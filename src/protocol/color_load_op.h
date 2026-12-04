/* libapplegfx-vulkan - Metal colour load action -> Vulkan load op (one place, unit-tested).
 * MTLLoadAction: 0 DontCare, 1 Load, 2 Clear. DontCare lets the app treat the old contents as undefined; a tiler (Adreno) then does NOT fill the tile from memory, so a blend / read of the
 * destination in that pass can see tile garbage that a desktop-style driver (lavapipe) shows as 0. `dontcare_as_load` (env LAGFX_COLOR_DONTCARE_LOAD=1, default OFF, an A/B switch for the
 * Adreno 730 pass 28 slot1 NaN/Inf region, run 20261205-011630-937) keeps the existing contents instead: always legal for DontCare, costs tile-load bandwidth.
 * SPDX-License-Identifier: MIT */
#ifndef LAGFX_COLOR_LOAD_OP_H
#define LAGFX_COLOR_LOAD_OP_H
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

static inline bool lagfx_color_dontcare_load_enabled(void) { const char *e = getenv("LAGFX_COLOR_DONTCARE_LOAD"); return e && e[0] == '1' && !e[1]; }
static inline VkAttachmentLoadOp lagfx_color_load_op(uint32_t mtl_load, bool dontcare_as_load) {
    return mtl_load == 2u ? VK_ATTACHMENT_LOAD_OP_CLEAR : (mtl_load == 1u || dontcare_as_load) ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
}
#endif
