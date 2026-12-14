/* ARM64 tile dispatch on a render pass whose colour attachment is mip LEVEL 1 of its texture. The tile records (0x9b / 0xa2 / 0xa3) carry no target level: the imageblock the kernel
 * reads / writes is the attachment the PASS named (descriptor colour entry +0x08 level). Before the fix the imageblock image view was always level 0 / layer 0 (and its extent the
 * level-1 extent of the pass), so the kernel wrote its result into the upper-left of level 0 and level 1 kept its clear value.
 * Real kernel tile_simd_blur_15 (tests/fixtures) on lavapipe, harness arm64-tile-unit.c; the result is read from the guest pages the write-back fills (the whole mip chain).
 * SPDX-License-Identifier: MIT */
#define main tile_unit_main
#include "arm64-tile-unit.c"
#undef main

#define VPN_TEXL 11u
#define PHALF_SENT 0x4200u   /* half 3.0 = SENT */

/* RGBA16F texture REF_DST, two levels (g_W x g_H at 0, (g_W/2) x (g_H/2) after it), every texel SENT, backed by guest pages VPN_TEXL */
static void put_dst_2lv(void) {
    const uint32_t w0 = g_W, h0 = g_H, w1 = g_W / 2u, h1 = g_H / 2u, b0 = w0 * h0 * 8u, b1 = w1 * h1 * 8u;
    static uint16_t data[8192];
    for (uint32_t i = 0; i < (b0 + b1) / 2u; i++) data[i] = PHALF_SENT;
    va_write((uint64_t)VPN_TEXL << 14, data, b0 + b1);
    uint8_t t[512]; memset(t, 0, sizeof t);
    uint64_t tlen = b0 + b1, stride = b0 + b1; uint32_t tvp = VPN_TEXL;
    memcpy(t, &tlen, 8); memcpy(t + 8, &tvp, 4);
    uint16_t m16 = 2, s16 = 1; memcpy(t + 12, &m16, 2); memcpy(t + 14, &s16, 2); memcpy(t + 24, &stride, 8);
    for (uint32_t l = 0; l < 2; l++) {
        uint8_t *mp = t + 12 + 0x18 + 36u * l; uint64_t off = l ? b0 : 0, row = (l ? w1 : w0) * 8u; uint32_t mw = l ? w1 : w0, mh = l ? h1 : h0, md = 1;
        memcpy(mp, &off, 8); memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4);
    }
    uint32_t rec = 12 + 0x18 + 36u * 2u, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 2; d[2] = 115;
    uint32_t one = 1; memcpy(d + 4, &w0, 4); memcpy(d + 8, &h0, 4); memcpy(d + 12, &one, 4);
    uint16_t m2 = 2, sm = 1, ar = 1; memcpy(d + 16, &m2, 2); memcpy(d + 18, &sm, 2); memcpy(d + 20, &ar, 2);
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + 0x700, t, tsize);
    entry(REF_DST, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + 0x700);
}

static void cb_pass_level(uint32_t ref, uint16_t level, const double clear[4]) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    uint8_t *c = r + 0x4c; uint16_t load = 2, store = 1;
    memcpy(c, &ref, 4); memcpy(c + 8, &level, 2); memcpy(c + 20, &load, 2); memcpy(c + 22, &store, 2); memcpy(c + 0x1c, clear, 32);
    cb_cmd(26, r, sizeof r);
}

/* the resource list of exec_refs, REF_DST with flag 6 (down-load into the guest pages) */
static void exec_dl(lagfx_protocol_t *p, uint32_t len) {
    static const uint32_t refs[] = { REF_SRC, REF_DST, REF_UBO, REF_WBUF };
    static const uint32_t flags[] = { 1, 6, 1, 1 };
    uint32_t w[3 + 2 * 4 + 4], n = 0;
    w[n++] = 1; w[n++] = 4; w[n++] = 1;
    for (uint32_t i = 0; i < 4; i++) { w[n++] = refs[i]; w[n++] = flags[i]; }
    uint64_t off = VA_CMD, l = len;
    memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}

static float guest_h(uint32_t level, uint32_t x, uint32_t y, int ch) {
    const uint32_t w = level ? g_W / 2u : g_W, base = level ? g_W * g_H * 8u : 0u;
    uint16_t v; memcpy(&v, g_mem + ((uint64_t)(DATA_PFN0 + VPN_TEXL) << 14) + base + ((size_t)y * w + x) * 8u + ch * 2u, 2);
    return h2f(v);
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
#ifdef LAGFX_HAVE_VULKAN
    size_t bn = 0, ln = 0;
    uint8_t *bc = slurp("tile_simd_blur_15.air.bc", &bn);
    if (!bc) { puts("SKIP: fixture tile_simd_blur_15.air.bc missing"); return 77; }
    uint8_t *lib = synth_mtlb(bc, bn, "tile_simd_blur_15", 2, &ln);
    struct lagfx_vk_state *vk = g_dev->vk;
    if (!vk || !vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    uint32_t need = LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_SUBGROUP) | LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_SUBGROUP_SHUFFLE);
    if ((vk->caps_enabled & need) != need) { puts("SKIP: device has no compute subgroup shuffle"); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    const bool wide = vk->sg_size > 32u && !(vk->sg_size % 32u) && vk->sg_min == vk->sg_max;
    g_S = (lagfx_vk_can_pin_subgroup32(vk) || wide) ? 32u : vk->sg_size;
    if (g_S < 4 || g_S > 64) { puts("SKIP: subgroup size not handled by this test"); return 77; }
    setenv("LAGFX_TILE_ANY_SUBGROUP", "1", 1);
    g_vert = false;
    /* level 1 is (g_W / 2) x (g_H / 2) = S x 4: one S x 4 tile covers it. The source texture is wide enough for the kernel's taps at level-1 coordinates. */
    g_W = 2 * g_S, g_H = 8, g_TW = 3 * g_S + 4, g_TH = g_H;
    lagfx_task_entry_t *t; lagfx_protocol_t *p = new_task(&t, lib, ln);
    (void)t;
    put_dst_2lv();
    static const double sent[4] = { SENT, SENT, SENT, SENT };
    cb_reset(); cb_pass_level(REF_DST, 1, sent); tile_bind_all(); cb_dispatch_all(g_S, 4);
    exec_dl(p, cb_finish());
    assert(RUNC(p).submit_failed == 0 && TILE(p).dispatches == 1 && TILE(p).resume_failed == 0);
    unsigned bad1 = 0, bad0 = 0;
    for (uint32_t y = 0; y < g_H / 2u; y++) for (uint32_t x = 0; x < g_W / 2u; x++) for (int ch = 0; ch < 4; ch++) {
        float got = guest_h(1, x, y, ch), want = model(x, y, ch);
        if (got != want && bad1++ < 4) printf("  level 1 (%u,%u).%d got %g expected %g\n", x, y, ch, got, want);
    }
    for (uint32_t y = 0; y < g_H; y++) for (uint32_t x = 0; x < g_W; x++) for (int ch = 0; ch < 4; ch++) {
        float got = guest_h(0, x, y, ch);
        if (got != SENT && bad0++ < 4) printf("  level 0 (%u,%u).%d was written: got %g (must stay %g)\n", x, y, ch, got, SENT);
    }
    printf("tile on level 1: %u level-1 mismatches, %u level-0 texels written\n", bad1, bad0);
    assert(bad1 == 0 && bad0 == 0);
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); pfree(p);
    puts("PASS: a tile dispatch in a pass whose colour attachment is level 1 computes into level 1 (the imageblock is the pass's level); level 0 is untouched");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
