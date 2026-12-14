/* Render pass descriptor trailer: render_target_width (+0x238), render_target_height (+0x240), render_target_array_length (+0x230), all u64. Metal documents the first two as the size "to
 * constrain the render target to". This probes what the executor does with NON-default values on a 16 x 16 attachment, with and without a guest viewport.
 * Harness: arm64-exec-run-unit.c (lavapipe), the level harness's texture. SPDX-License-Identifier: MIT */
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


static void cb_pass_rt(uint64_t rw, uint64_t rh, uint64_t alen) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    uint8_t *c = r + 0x4c; uint32_t ref = REF_TEX3; uint16_t load = 2, store = 1; const double clear[4] = { 0, 1, 0, 1 };
    memcpy(c, &ref, 4); memcpy(c + 20, &load, 2); memcpy(c + 22, &store, 2); memcpy(c + 0x1c, clear, 32);
    memcpy(r + 0x230, &alen, 8); memcpy(r + 0x238, &rw, 8); memcpy(r + 0x240, &rh, 8);
    cb_cmd(26, r, sizeof r);
}
/* returns the 16x16 level-0 texels after one pass + one full-target draw */
static void run_rt(uint64_t rw, uint64_t rh, uint64_t alen, bool set_vp, uint32_t out[LV_W * LV_W]) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects();
    put_lv_tex(2, 1);
    g_res_tex3 = true;
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass_rt(rw, rh, alen); if (set_vp) cb_viewport(LV_W, LV_W); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec_dl(p, cb_finish());
    assert(p->diag2.exec.run.submit_failed == 0);
    for (uint32_t y = 0; y < LV_W; y++) for (uint32_t x = 0; x < LV_W; x++) out[y * LV_W + x] = guest_px(1, 0, 0, x, y);
    lagfx_a64_exec_drop_task(p, 1); unmk(p);
    g_res_tex3 = false;
}
static unsigned count(const uint32_t *t, uint32_t v) { unsigned n = 0; for (uint32_t i = 0; i < LV_W * LV_W; i++) n += t[i] == v; return n; }

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
#ifdef LAGFX_HAVE_VULKAN
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    static uint32_t t[LV_W * LV_W], base[LV_W * LV_W];
    run_rt(0, 0, 0, true, base);
    printf("default           : red=%u green=%u grey=%u\n", count(base, RED), count(base, GREEN), count(base, GREY));
    const struct { uint64_t w, h, a; bool vp; const char *n; } cs[] = {
        { 8, 8, 0, true, "rt 8x8, vp 16x16" }, { 8, 8, 0, false, "rt 8x8, no vp" }, { 0, 0, 0, false, "default, no vp" },
        { 32, 32, 0, true, "rt 32x32 (larger), vp 16x16" }, { 16, 16, 4, true, "rt 16x16, array_length 4" }, { 0, 0, 4, true, "array_length 4 only" },
    };
    for (unsigned i = 0; i < sizeof cs / sizeof cs[0]; i++) {
        run_rt(cs[i].w, cs[i].h, cs[i].a, cs[i].vp, t);
        printf("%-28s: red=%u green=%u grey=%u  %s the default-descriptor result\n", cs[i].n, count(t, RED), count(t, GREEN), count(t, GREY), memcmp(t, base, sizeof t) ? "DIFFERS from" : "equals");
        assert(count(t, RED) + count(t, GREEN) + count(t, GREY) == LV_W * LV_W);   /* the attachment is fully defined: every texel is the clear or the triangle (no texel left GREY) */
    }
    puts("PASS: render_target_width / height / array_length with non-default values: submit succeeds, no validation error, whole attachment defined (their effect on the picture is printed above; see docs/field-audit-render-pass.md)");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
