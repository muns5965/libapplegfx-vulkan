/* ARM64 tile dispatch on a render pass whose colour attachment is array SLICE 1 of a 2-layer RGBA16F texture, with the plain 0x9b dispatch, the region 0xa2 and the region + render-target
 * array index 0xa3 (index 0 and a non-zero index). The imageblock is the pass's slice (cf4eadd); slice 0 must stay untouched. A non-zero 0xa3 index is counted (tile.rt_index_ignored) and the
 * kernel still runs on the pass's own layer: this test records that, it does not claim it is Metal's behaviour. Harness: arm64-tile-unit.c; real kernel tile_simd_blur_15.
 * SPDX-License-Identifier: MIT */
#define main tile_unit_main
#include "arm64-tile-unit.c"
#undef main

#define VPN_TEXL 11u
#define PHALF_SENT 0x4200u   /* half 3.0 = SENT */
#define NLAYERS 2u

/* RGBA16F 2D-array texture REF_DST, one level g_W x g_H, NLAYERS slices (slice stride = one level), every texel SENT */
static void put_dst_arr(void) {
    const uint32_t w0 = g_W, h0 = g_H, b0 = w0 * h0 * 8u;
    static uint16_t data[16384];
    for (uint32_t i = 0; i < NLAYERS * b0 / 2u; i++) data[i] = PHALF_SENT;
    va_write((uint64_t)VPN_TEXL << 14, data, NLAYERS * b0);
    uint8_t t[512]; memset(t, 0, sizeof t);
    uint64_t tlen = (uint64_t)NLAYERS * b0, stride = b0; uint32_t tvp = VPN_TEXL;
    memcpy(t, &tlen, 8); memcpy(t + 8, &tvp, 4);
    uint16_t m16 = 1, s16 = NLAYERS; memcpy(t + 12, &m16, 2); memcpy(t + 14, &s16, 2); memcpy(t + 24, &stride, 8);
    { uint8_t *mp = t + 12 + 0x18; uint64_t off = 0, row = w0 * 8u; uint32_t mw = w0, mh = h0, md = 1;
      memcpy(mp, &off, 8); memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec = 12 + 0x18 + 36u, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 3; d[2] = 115;
    uint32_t one = 1; memcpy(d + 4, &w0, 4); memcpy(d + 8, &h0, 4); memcpy(d + 12, &one, 4);
    uint16_t m2 = 2, sm = 1, ar = NLAYERS; memcpy(d + 16, &m2, 2); memcpy(d + 18, &sm, 2); memcpy(d + 20, &ar, 2);
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + 0x700, t, tsize);
    entry(REF_DST, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + 0x700);
}

static void cb_pass_slice(uint32_t ref, uint16_t slice, const double clear[4]) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    uint8_t *c = r + 0x4c; uint16_t load = 2, store = 1;
    memcpy(c, &ref, 4); memcpy(c + 10, &slice, 2); memcpy(c + 20, &load, 2); memcpy(c + 22, &store, 2); memcpy(c + 0x1c, clear, 32);
    cb_cmd(26, r, sizeof r);
}
static void cb_region_rt(uint64_t w, uint64_t h, uint64_t ox, uint64_t oy, uint64_t rw, uint64_t rh, bool with_idx, uint32_t idx) {
    uint64_t v[9] = { w, h, 1, ox, oy, 0, rw, rh, 1 };
    uint8_t r[76]; memset(r, 0, sizeof r); memcpy(r, v, sizeof v); memcpy(r + 72, &idx, 4);
    cb_cmd(163, r, with_idx ? 76u : 72u);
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

static float guest_h(uint32_t slice, uint32_t x, uint32_t y, int ch) {
    const uint32_t w = g_W, base = slice * g_W * g_H * 8u;
    uint16_t v; memcpy(&v, g_mem + ((uint64_t)(DATA_PFN0 + VPN_TEXL) << 14) + base + ((size_t)y * w + x) * 8u + ch * 2u, 2);
    return h2f(v);
}


/* kind 0: 0x9b whole; 1: 0xa3 with index 0; 2: 0xa3 with index 1 (the kernel still runs on the pass's layer, counted) */
static void run_kind(const uint8_t *lib, size_t ln, int kind) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = new_task(&t, lib, ln);
    (void)t;
    put_dst_arr();
    static const double sent[4] = { SENT, SENT, SENT, SENT };
    cb_reset(); cb_pass_slice(REF_DST, 1, sent); tile_bind_all();
    if (kind == 0) cb_dispatch_all(g_W, g_H); else cb_region_rt(g_W, g_H, 0, 0, g_W, g_H, true, kind == 2 ? 1u : 0u);
    exec_dl(p, cb_finish());
    assert(RUNC(p).submit_failed == 0 && TILE(p).dispatches == 1 && TILE(p).resume_failed == 0);
    assert(TILE(p).rt_index_ignored == (kind == 2 ? 1u : 0u));
    unsigned bad1 = 0, bad0 = 0;
    for (uint32_t y = 0; y < g_H; y++) for (uint32_t x = 0; x < g_W; x++) for (int ch = 0; ch < 4; ch++) {
        float got = guest_h(1, x, y, ch), want = model(x, y, ch);
        if (got != want && bad1++ < 4) printf("  slice 1 (%u,%u).%d got %g expected %g\n", x, y, ch, got, want);
        got = guest_h(0, x, y, ch);
        if (got != SENT && bad0++ < 4) printf("  slice 0 (%u,%u).%d was written: got %g (must stay %g)\n", x, y, ch, got, SENT);
    }
    printf("tile on slice 1, kind %d: %u slice-1 mismatches, %u slice-0 texels written, rt_index_ignored=%llu\n", kind, bad1, bad0, (unsigned long long)TILE(p).rt_index_ignored);
    assert(bad1 == 0 && bad0 == 0);
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); pfree(p);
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
    g_W = g_S, g_H = 4, g_TW = 2 * g_S + 4, g_TH = g_H;
    for (int k = 0; k < 3; k++) run_kind(lib, ln, k);
    puts("PASS: a tile dispatch (0x9b, 0xa3 index 0, 0xa3 index 1) in a pass whose colour attachment is array slice 1 computes into slice 1; slice 0 is untouched; a non-zero 0xa3 index is counted");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
