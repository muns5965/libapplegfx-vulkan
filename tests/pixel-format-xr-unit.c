/* Extended-range (XR) Metal pixel formats in the pixel table (src/vulkan/pixfmt.c), docs/external-air2ir3-comparison.md D8.
 * Independent expectation (public MTLPixelFormat definitions): BGRA10_XR (552) and BGRA10_XR_sRGB (553) are 64-bit formats (four 16-bit words holding 10-bit values),
 * BGR10_XR (554) and BGR10_XR_sRGB (555) are 32-bit formats (three 10-bit fields in one word). All four have no Vulkan equivalent and are refused (class UNSUPPORTED).
 * The 1x1 block size is not used while the format is refused, but the table must not carry a wrong size for a later user.
 * SPDX-License-Identifier: MIT */
#include "vulkan/pixfmt.h"
#include <stdio.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    static const struct { uint32_t mtl; unsigned bytes; const char *name; } k[] = {
        { 552, 8, "BGRA10_XR" }, { 553, 8, "BGRA10_XR_sRGB" }, { 554, 4, "BGR10_XR" }, { 555, 4, "BGR10_XR_sRGB" },
    };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        const lagfx_pixfmt_info_t *r = lagfx_pixfmt_find(k[i].mtl);
        CHECK(r != NULL, "%s (%u): no row", k[i].name, k[i].mtl);
        if (!r) continue;
        CHECK(r->cls == LAGFX_PIXCLS_UNSUPPORTED, "%s: class %d, want UNSUPPORTED (no Vulkan equivalent)", k[i].name, (int)r->cls);
        CHECK(r->block_w == 1u && r->block_h == 1u, "%s: block %ux%u, want 1x1", k[i].name, r->block_w, r->block_h);
        CHECK(r->block_bytes == k[i].bytes, "%s: %u bytes per texel, want %u", k[i].name, r->block_bytes, k[i].bytes);
    }
    if (g_fail) { printf("FAIL pixel-format-xr-unit: %d\n", g_fail); return 1; }
    printf("PASS pixel-format-xr-unit\n");
    return 0;
}
