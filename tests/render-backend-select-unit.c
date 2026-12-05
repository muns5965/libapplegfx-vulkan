/* lagfx_vk_render_backend_select: policy only (no device). */
#include <stdio.h>
#include <stdlib.h>
#include "../src/vulkan/render_pass.h"
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main(void) {
    unsetenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS"); unsetenv("LAGFX_VK_AUTO_LEGACY_NO_LOCAL_READ");
    CHECK(lagfx_vk_render_backend_select(true, true) == LAGFX_RENDER_DYNAMIC);
    CHECK(lagfx_vk_render_backend_select(true, false) == LAGFX_RENDER_LEGACY);    /* default: no local read => legacy (auto) */
    CHECK(lagfx_vk_render_backend_select(false, false) == LAGFX_RENDER_LEGACY);
    setenv("LAGFX_VK_AUTO_LEGACY_NO_LOCAL_READ", "0", 1);
    CHECK(lagfx_vk_render_backend_select(true, false) == LAGFX_RENDER_DYNAMIC);   /* opt-out keeps the dynamic backend */
    setenv("LAGFX_VK_AUTO_LEGACY_NO_LOCAL_READ", "1", 1);
    CHECK(lagfx_vk_render_backend_select(true, false) == LAGFX_RENDER_LEGACY);    /* explicit 1 still legacy */
    CHECK(lagfx_vk_render_backend_select(true, true) == LAGFX_RENDER_DYNAMIC);    /* local read present: untouched */
    setenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS", "1", 1);
    CHECK(lagfx_vk_render_backend_select(true, true) == LAGFX_RENDER_LEGACY);
    printf("ok\n"); return 0;
}
