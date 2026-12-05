/* Device-level proof of the automatic Legacy selection when the driver has dynamic rendering but NO dynamic-rendering local read (Adreno 740 system driver).
 * Lavapipe has local read; LAGFX_VK_NO_LOCAL_READ=1 (existing test seam) makes lagfx not enable it, which is the S23 situation. Checked through the real lagfx_vk_init:
 *  (a) no local read + default env            => Legacy backend, fetch capable (input attachments)
 *  (b) no local read + AUTO_LEGACY...=0       => Dynamic backend kept, fetch NOT capable (draws would be dropped, the old behaviour)
 *  (c) local read present + default env       => Dynamic backend, fetch capable
 *  (d) FORCE_LEGACY_RENDERPASS=1 still forces Legacy.
 * Each case runs lagfx_vk_init in turn in one process (the decision is taken at device creation). */
#include "vulkan/instance.h"
#include "vulkan/render_pass.h"
#include "libapplegfx-vulkan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL (line %d): ", __LINE__); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

static struct lagfx_vk_state *open_dev(const char *name) {
    struct lagfx_vk_state *vk = NULL; lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { printf("SKIP: no Vulkan device (%s)\n", name); exit(77); }
    return vk;
}
static void env_reset(void) {
    unsetenv("LAGFX_VK_NO_LOCAL_READ"); unsetenv("LAGFX_VK_AUTO_LEGACY_NO_LOCAL_READ"); unsetenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS");
}

int main(void) {
    env_reset();
    struct lagfx_vk_state *vk = open_dev("baseline");
    if (!vk->have_dynamic_rendering) { printf("SKIP: device lacks dynamic rendering\n"); lagfx_vk_shutdown(vk); return 77; }
    const bool have_lr = vk->have_local_read;
    if (!have_lr) { printf("SKIP: lavapipe here has no local read; case (c) cannot be shown\n"); lagfx_vk_shutdown(vk); return 77; }
    CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_DYNAMIC, "(c) local read present: backend must be dynamic");
    CHECK(lagfx_vk_fetch_capable(vk), "(c) fetch capable on dynamic + local read");
    lagfx_vk_shutdown(vk);

    setenv("LAGFX_VK_NO_LOCAL_READ", "1", 1);
    vk = open_dev("a");
    CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_LEGACY, "(a) no local read + default env: backend must be legacy (auto)");
    CHECK(lagfx_vk_fetch_capable(vk), "(a) legacy backend runs the fetch path through input attachments");
    lagfx_vk_shutdown(vk);

    setenv("LAGFX_VK_AUTO_LEGACY_NO_LOCAL_READ", "0", 1);
    vk = open_dev("b");
    CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_DYNAMIC, "(b) opt-out: dynamic backend kept");
    CHECK(!lagfx_vk_fetch_capable(vk), "(b) opt-out: dynamic without local read cannot do fetch (old behaviour)");
    lagfx_vk_shutdown(vk);

    env_reset();
    setenv("LAGFX_VK_FORCE_LEGACY_RENDERPASS", "1", 1);
    vk = open_dev("d");
    CHECK(lagfx_vk_render_backend(vk) == LAGFX_RENDER_LEGACY, "(d) forced legacy");
    lagfx_vk_shutdown(vk);
    env_reset();
    if (g_fail) { printf("%d failure(s)\n", g_fail); return 1; }
    printf("ok\n"); return 0;
}
