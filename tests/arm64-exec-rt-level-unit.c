/* A colour attachment of a render pass names a mip LEVEL and array SLICE of its texture (descriptor +0x08 level, +0x0a slice of each 0x3c-byte colour entry). The viewport / scissor the
 * guest then records are in the pixels of THAT level. A pass that targets level 1 of a 16 x 16 texture with an 8 x 8 viewport draws into the 8 x 8 level 1; if the executor attaches level 0
 * instead, the same 8 x 8 viewport covers only the upper-left quarter of the 16 x 16 level 0: the content appears shrunk into the corner of the larger image and the level the guest asked
 * for stays untouched. Observed through the guest pages the write-back fills (every level of the chain is downloaded), so no host-only readback API is involved.
 * Harness: arm64-exec-run-unit.c (lavapipe). SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#define LV_W 16u
#define GREY 0xff808080u

/* BGRA8 texture of 16 x 16 with two levels (16 x 16 at 0, 8 x 8 at 1024) and `layers` slices (slice stride = the chain, 1280 bytes), every texel GREY. mtype 2 = 2D, 3 = 2D array. */
static void put_lv_tex(uint32_t mtype, uint32_t layers) {
    const uint32_t tot = (LV_W * LV_W + (LV_W / 2u) * (LV_W / 2u)) * 4u;
    static uint32_t data[4096];
    for (uint32_t i = 0; i < layers * tot / 4u; i++) data[i] = GREY;
    va_write((uint64_t)VPN_TEX3 << 14, data, layers * tot);
    uint8_t t[512]; memset(t, 0, sizeof t);
    uint64_t tlen = (uint64_t)layers * tot, stride = tot; uint32_t tvp = VPN_TEX3;
    memcpy(t, &tlen, 8); memcpy(t + 8, &tvp, 4);
    uint16_t m16 = 2, s16 = (uint16_t)layers; memcpy(t + 12, &m16, 2); memcpy(t + 14, &s16, 2); memcpy(t + 12 + 12, &stride, 8);
    for (uint32_t l = 0; l < 2; l++) {
        uint8_t *mp = t + 12 + 0x18 + 36u * l; uint64_t off = l ? LV_W * LV_W * 4u : 0, row = (LV_W >> l) * 4u; uint32_t mw = LV_W >> l, mh = LV_W >> l, md = 1;
        memcpy(mp, &off, 8); memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4);
    }
    uint32_t rec = 12 + 0x18 + 36u * 2u, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = (uint8_t)mtype; d[2] = 80;
    uint32_t w = LV_W, h = LV_W, dep = 1; memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &dep, 4);
    uint16_t m2 = 2, sm = 1, ar = (uint16_t)layers; memcpy(d + 16, &m2, 2); memcpy(d + 18, &sm, 2); memcpy(d + 20, &ar, 2);
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + 0x600, t, tsize);
    entry(REF_TEX3, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + 0x600);
}

/* a pass with one colour attachment (REF_TEX3, clear green) at (level, slice) */
static void cb_pass_ls(uint16_t level, uint16_t slice) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    uint8_t *c = r + 0x4c; uint32_t ref = REF_TEX3; uint16_t load = 2, store = 1; const double clear[4] = { 0, 1, 0, 1 };
    memcpy(c, &ref, 4); memcpy(c + 8, &level, 2); memcpy(c + 10, &slice, 2); memcpy(c + 20, &load, 2); memcpy(c + 22, &store, 2); memcpy(c + 0x1c, clear, 32);
    cb_cmd(26, r, sizeof r);
}

/* texel (x, y) of (slice, level) as the write-back left it in the guest pages */
static uint32_t guest_px(uint32_t layers_, uint32_t slice, uint32_t level, uint32_t x, uint32_t y) {
    (void)layers_;
    const uint32_t tot = (LV_W * LV_W + (LV_W / 2u) * (LV_W / 2u)) * 4u, w = LV_W >> level;
    const uint32_t off = slice * tot + (level ? LV_W * LV_W * 4u : 0u) + (y * w + x) * 4u;
    uint32_t v; memcpy(&v, g_mem + ((uint64_t)(DATA_PFN0 + VPN_TEX3) << 14) + off, 4);
    return v;
}

/* the exec's resource list as exec() builds it, but REF_TEX3 with flag 4 (down-load into the guest pages) as well: the write-back of the whole mip chain / every slice is what the test reads */
static void exec_dl(lagfx_protocol_t *p, uint32_t len) {
    uint32_t w[16], n = 0;
    w[n++] = 1; w[n++] = 3; w[n++] = 1;   /* task 1, three resources */
    w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = REF_TEX3; w[n++] = 6;
    uint64_t off = VA_CMD, l = len;
    memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
}

static void run_case(uint32_t mtype, uint32_t layers, uint16_t level, uint16_t slice) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects();
    put_lv_tex(mtype, layers);
    g_res_tex3 = true;
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    const double lw = (double)(LV_W >> level);
    cb_reset(); cb_pass_ls(level, slice); cb_viewport(lw, lw); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec_dl(p, cb_finish());
    assert(p->diag2.exec.run.submit_failed == 0);
    const uint32_t hw = LV_W >> level;
    for (uint32_t s = 0; s < layers; s++) for (uint32_t l = 0; l < 2; l++) {
        const uint32_t w = LV_W >> l;
        for (uint32_t y = 0; y < w; y++) for (uint32_t x = 0; x < w; x++) {
            const uint32_t got = guest_px(layers, s, l, x, y);
            if (s == slice && l == level) {
                const uint32_t want = (x == hw / 2u && y == hw / 2u) ? RED : (x == 0 && y == 0) ? GREEN : got;   /* centre: inside the triangle; corner: outside, cleared */
                if (got != want) { fprintf(stderr, "type %u slice %u level %u: target (%u,%u) got %08x want %08x\n", mtype, slice, level, x, y, got, want); assert(0); }
            } else if (got != GREY) {
                fprintf(stderr, "type %u target slice %u level %u: slice %u level %u texel (%u,%u) was written: %08x (must stay %08x)\n", mtype, slice, level, s, l, x, y, got, GREY);
                assert(0);
            }
        }
    }
    lagfx_a64_exec_drop_task(p, 1); unmk(p);
    g_res_tex3 = false;
}

/* Two passes of ONE command buffer to different levels (then slices) of the same image: the second must not reuse the first's framebuffer / view (legacy render-pass path: framebuffer cache key). */
static void run_two_passes(uint32_t mtype, uint32_t layers, uint16_t l0, uint16_t s0, uint16_t l1, uint16_t s1) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects();
    put_lv_tex(mtype, layers);
    g_res_tex3 = true;
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset();
    const uint16_t lv[2] = { l0, l1 }, sl[2] = { s0, s1 };
    for (int i = 0; i < 2; i++) {
        const double lw = (double)(LV_W >> lv[i]);
        cb_pass_ls(lv[i], sl[i]); cb_viewport(lw, lw); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    }
    exec_dl(p, cb_finish());
    assert(p->diag2.exec.run.submit_failed == 0);
    for (uint32_t s = 0; s < layers; s++) for (uint32_t l = 0; l < 2; l++) {
        const uint32_t w = LV_W >> l;
        const bool tgt = (s == s0 && l == l0) || (s == s1 && l == l1);
        for (uint32_t y = 0; y < w; y++) for (uint32_t x = 0; x < w; x++) {
            const uint32_t got = guest_px(layers, s, l, x, y);
            const uint32_t want = !tgt ? GREY : (x == w / 2u && y == w / 2u) ? RED : (x == 0 && y == 0) ? GREEN : got;
            if (got != want) { fprintf(stderr, "two passes (%u,%u)+(%u,%u): slice %u level %u texel (%u,%u) got %08x want %08x\n", l0, s0, l1, s1, s, l, x, y, got, want); assert(0); }
        }
    }
    lagfx_a64_exec_drop_task(p, 1); unmk(p);
    g_res_tex3 = false;
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
#ifdef LAGFX_HAVE_VULKAN
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    run_case(2, 1, 0, 0);   /* level 0: the case that always worked (guards the harness) */
    run_case(2, 1, 1, 0);   /* level 1 of a 2D texture, 8 x 8 viewport */
    run_case(3, 2, 0, 1);   /* slice 1 of a 2D array, level 0 */
    run_case(3, 2, 1, 1);   /* slice 1, level 1 */
    run_two_passes(2, 1, 0, 0, 1, 0);   /* level 0 then level 1 of one image, one command buffer */
    run_two_passes(3, 2, 1, 1, 0, 0);   /* (slice 1, level 1) then (slice 0, level 0) */
    run_two_passes(3, 2, 0, 1, 0, 0);   /* two slices, same level */
    puts("PASS: a colour attachment's mip level and array slice are the ones rendered into (viewport in that level's pixels); every other level / slice stays untouched");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
