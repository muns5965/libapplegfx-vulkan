/* Depth / stencil / resolve sub-resource fields of the render pass descriptor with NON-default values (depth level +0x08, slice +0x0a, plane +0x0c, resolve level / slice / plane
 * +0x0e / +0x10 / +0x12; the stencil attachment's level / slice / plane +0x30 / +0x32 / +0x34 and resolve +0x36 / +0x38 / +0x3a; the colour attachment's depth_plane +0x0c and
 * resolve_* +0x0e / +0x10 / +0x12). The mirror's depth / stencil textures are 2D, one level, one layer (texture creation refuses anything else), and a 1x colour texture has no resolve
 * target, so the only field that names an existing sub-resource differently is none of them: each case below renders the same picture as the default descriptor, except depth level
 * != 0, which names a level that does not exist and is counted (ds_attach_unsupported) and the pass drawn without depth. Harness: arm64-exec-run-unit.c (lavapipe). SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

static uint32_t g_off; static uint16_t g_val;   /* the one u16 descriptor field set to a non-default value */
static void patched_pass(uint32_t dref, uint32_t sref, uint32_t sclear) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    uint16_t store = 1, load = 2; uint32_t cref = REF_TEX; double blue[4] = { 0, 0, 1, 1 }, dclear = 1.0;
    uint8_t *c = r + 0x4c; memcpy(c, &cref, 4); memcpy(c + 20, &load, 2); memcpy(c + 22, &store, 2); memcpy(c + 0x1c, blue, 32);
    if (dref) { memcpy(r, &dref, 4); memcpy(r + 0x14, &load, 2); memcpy(r + 0x16, &store, 2); memcpy(r + 0x1c, &dclear, 8); }
    if (sref) { memcpy(r + 0x28, &sref, 4); memcpy(r + 0x3c, &load, 2); memcpy(r + 0x3e, &store, 2); memcpy(r + 0x44, &sclear, 4); }
    if (g_off) memcpy(r + g_off, &g_val, 2);
    cb_cmd(26, r, sizeof r);
}
static void b_depth(void)   { patched_pass(REF_D32, 0, 0); cb_use_vb3(); cb_dss(DSS_LESS_W); DRAW_RED(0); DRAW_GREEN(6); }   /* depth test fails for the 2nd draw: red stays (8,8) */
static void b_stencil(void) { patched_pass(REF_D32S8, REF_D32S8, 5); cb_use_vb3(); cb_dss(DSS_ST_EQUAL); cb_stref(5, 5); DRAW_GREEN(0); }   /* the stencil clear value 5 matches: green */

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
#ifdef LAGFX_HAVE_VULKAN
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    uint32_t v;
    g_off = 0; v = ds_run(b_depth, 8, 8, 0, 0);   assert(v == RED && g_R.ds_passes == 1 && g_R.ds_attach_unsupported == 0);
    g_off = 0; v = ds_run(b_stencil, 8, 8, 2, 14); assert(v == GREEN && g_R.ds_passes == 1);
    static const struct { uint32_t off; const char *n; } depth_f[] = { { 0x0a, "depth slice" }, { 0x0c, "depth plane" }, { 0x0e, "depth resolve level" }, { 0x10, "depth resolve slice" }, { 0x12, "depth resolve plane" },
        { 0x4c + 0x0c, "colour depth_plane" }, { 0x4c + 0x0e, "colour resolve_level" }, { 0x4c + 0x10, "colour resolve_slice" }, { 0x4c + 0x12, "colour resolve_depth_plane" } };
    for (unsigned i = 0; i < sizeof depth_f / sizeof depth_f[0]; i++) {
        g_off = depth_f[i].off; g_val = 1;
        v = ds_run(b_depth, 8, 8, 0, 0);
        printf("%-26s = 1: pixel %08x ds_passes=%llu ds_attach_unsupported=%llu\n", depth_f[i].n, v, (unsigned long long)g_R.ds_passes, (unsigned long long)g_R.ds_attach_unsupported);
        assert(v == RED && g_R.ds_passes == 1 && g_R.ds_attach_unsupported == 0 && g_R.submit_failed == 0);
    }
    static const struct { uint32_t off; const char *n; } st_f[] = { { 0x30, "stencil level" }, { 0x32, "stencil slice" }, { 0x34, "stencil plane" }, { 0x36, "stencil resolve level" }, { 0x38, "stencil resolve slice" }, { 0x3a, "stencil resolve plane" } };
    for (unsigned i = 0; i < sizeof st_f / sizeof st_f[0]; i++) {
        g_off = st_f[i].off; g_val = 1;
        v = ds_run(b_stencil, 8, 8, 2, 14);
        printf("%-26s = 1: pixel %08x ds_passes=%llu ds_attach_unsupported=%llu\n", st_f[i].n, v, (unsigned long long)g_R.ds_passes, (unsigned long long)g_R.ds_attach_unsupported);
        assert(v == GREEN && g_R.ds_passes == 1 && g_R.ds_attach_unsupported == 0 && g_R.submit_failed == 0);
    }
    g_off = 0x08; g_val = 1; v = ds_run(b_depth, 8, 8, 0, 0);   /* depth level 1: the texture has one level; counted, depth not attached, painter's order -> green */
    printf("depth level = 1: pixel %08x ds_passes=%llu ds_attach_unsupported=%llu\n", v, (unsigned long long)g_R.ds_passes, (unsigned long long)g_R.ds_attach_unsupported);
    assert(v == GREEN && g_R.ds_passes == 0 && g_R.ds_attach_unsupported == 1);
    puts("PASS: depth / stencil / resolve level, slice and plane fields with non-default values: the pass renders as with the defaults (single-level, single-layer depth textures), depth level != 0 is counted and refused");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
