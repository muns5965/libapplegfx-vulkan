/* Viewport / scissor defaults of lagfx_vk_region_to_vk: "guest recorded none" = the whole render target (Metal's default), an EXPLICIT empty viewport / scissor is not the same thing. */
#include <stdio.h>
#include <string.h>
#include "vulkan/draw_record.h"
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main(void) {
    VkViewport vp; VkRect2D sc; lagfx_draw_region_t g;
    /* unset viewport + unset scissor: the whole target, at two different target sizes (the default is recomputed per call) */
    memset(&g, 0, sizeof g); g.metal = true;
    CHECK(lagfx_vk_region_to_vk(&g, 1920, 1080, true, &vp, &sc) == LAGFX_VP_OK);
    CHECK(vp.x == 0 && vp.width == 1920.0f && vp.height == -1080.0f && vp.y == 1080.0f);
    CHECK(sc.offset.x == 0 && sc.offset.y == 0 && sc.extent.width == 1920 && sc.extent.height == 1080);
    CHECK(lagfx_vk_region_to_vk(&g, 242, 137, true, &vp, &sc) == LAGFX_VP_OK);
    CHECK(vp.width == 242.0f && sc.extent.width == 242 && sc.extent.height == 137);
    /* the same without the y flip (the other backend path) */
    CHECK(lagfx_vk_region_to_vk(&g, 1920, 1080, false, &vp, &sc) == LAGFX_VP_OK);
    CHECK(vp.y == 0 && vp.height == 1080.0f);
    /* explicit 0x0 viewport recorded by the guest: nothing is drawn (NOT the default) */
    memset(&g, 0, sizeof g); g.metal = true; g.m_vp_set = true;
    CHECK(lagfx_vk_region_to_vk(&g, 1920, 1080, true, &vp, &sc) == LAGFX_VP_EMPTY_METAL);
    CHECK(sc.extent.width == 0 && sc.extent.height == 0);
    /* viewport unset but an explicit EMPTY scissor: the viewport stays the default, the scissor is empty (draws nothing) */
    memset(&g, 0, sizeof g); g.metal = true; g.m_sc_set = true;
    CHECK(lagfx_vk_region_to_vk(&g, 1920, 1080, true, &vp, &sc) == LAGFX_VP_OK);
    CHECK(vp.width == 1920.0f && sc.extent.width == 0 && sc.extent.height == 0);
    /* an explicit scissor larger than the target is clamped to it */
    memset(&g, 0, sizeof g); g.metal = true; g.m_sc_set = true; g.m_sc[2] = 5000; g.m_sc[3] = 5000;
    CHECK(lagfx_vk_region_to_vk(&g, 1920, 1080, true, &vp, &sc) == LAGFX_VP_OK);
    CHECK(sc.extent.width == 1920 && sc.extent.height == 1080);
    printf("ok\n"); return 0;
}
