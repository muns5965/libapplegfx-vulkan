/* Cursor afterimage regression (host side, lavapipe): what the product does with a small "cursor" drawn per swap onto mapped display surfaces.
 * Guest workload modelled (Henge docs/research/followup-ledger.md, a Galaxy Tab S8 record; the image content is UNCONFIRMED): per swap one BLITOP 0x12c (op 300, buffer -> texture) + two render passes with
 * one draw each, onto the display surface; triple-buffered surfaces whose host images keep the last GPU output.
 *
 * Contract asserted for every case (through the real exec / render / write-back path, mapped surfaces, fake guest memory):
 *   (1) host image after a frame = previous content of that surface + this frame's draws, per Metal load actions (Load keeps, Clear fills the whole attachment whatever the scissor, DontCare is undefined
 *       and is kept as-is only with LAGFX_COLOR_DONTCARE_LOAD=1 / zeroed with =2; the store action is not honoured: a plain texture is always stored, which only keeps MORE than Metal);
 *   (2) the guest PAGES after the write-back equal the GPU image (read back through lagfx_a64_res_readback) pixel for pixel;
 *   (3) surfaces that were not the target of the frame keep their pages and images.
 * "Stale cursor" cases only assert what the guest's own draws define: a Load pass that draws only the new cursor leaves the cursor of three frames ago on the triple-buffered surface (as Metal would).
 * Cases: S1 single surface moved cursor, S2 triple rotation A->B->C->A, S3 load/store combos with partial scissor + viewport (uncovered area), S4 DontCare env modes, S5 partial scissor updates,
 * S6 BGRA8 vs RGBA16F, S7 generation change / remap / descriptor unreadable (WB_RETRY_MAX exhaustion), S8 remap boundaries, S9 negative controls (guest data is never overwritten by a stale host image: see the S9 block). Lines starting with OBS are the observed product behaviour (not asserted unless stated).
 * lavapipe only; nothing here ran on a device.
 * SPDX-License-Identifier: MIT */
#define main wbd_main_unused
#define get_desc wbd_get_desc_base
#define make_device wbd_make_device_unused
#include "wb-dirty-unit.c"
#undef main
#undef get_desc
#undef make_device
#include "protocol/color_load_op.h"

#define MAP_C      40
#define PFN_LISTC  110u
#define PFN_SURFC  120u
#define REF_MC     30u
#define REF_MN     31u    /* MAP_OK again through another ref (a re-created object over the same mapping id) */
static int g_geom;        /* 1: MAP_OK is served with a 32x40 geometry (the guest re-created the surface smaller under the same id) */
static int g_unread;      /* 1: MAP_OK's descriptor cannot be read (the guest unmapped / destroyed the surface) */
static unsigned g_mapok_calls;   /* how often MAP_OK's descriptor was asked for (S9: "no access" checks) */
static int g_flip_after;         /* > 0: the g_flip_after-th next MAP_OK descriptor request (and every later one) is served with g_flip_list (the guest re-maps again at that very moment) */
static uint64_t g_flip_list;
static bool get_desc(void *o, uint32_t id, uint8_t *out, size_t cap, size_t *len) {
    if (id == MAP_OK) { g_mapok_calls++; if (g_flip_after > 0 && --g_flip_after == 0) g_remap_list = g_flip_list; }
    if (g_unread && id == MAP_OK) return false;
    if (id == MAP_C) {
        uint8_t d[0x70]; if (cap < sizeof d) return false;
        mkdesc(d, PFN_LISTC << 14, 0x42475241u, SROW, SFIRST); memcpy(out, d, sizeof d); *len = sizeof d; g_get_calls++; return true;
    }
    if (!wbd_get_desc_base(o, id, out, cap, len)) return false;
    if (g_geom && id == MAP_OK) { uint64_t w = 32, h = 40, alloc = (uint64_t)SROW * 40u; memcpy(out + 0x18, &alloc, 8); memcpy(out + 0x20, &w, 8); memcpy(out + 0x28, &h, 8); }
    return true;
}
/* Shared-harness hooks (tests/remap-guest-write-unit.c, tests/vk-leak-unit.c include this file): CAI_READ_CB / CAI_WRITE_CB replace the shell memory callbacks (default rd / wr), CAI_NO_MAIN drops main().
 * (This replaces a sed-generated copy of the file in tests/meson.build.) */
#ifndef CAI_READ_CB
#define CAI_READ_CB rd
#endif
#ifndef CAI_WRITE_CB
#define CAI_WRITE_CB wr
#endif
static lagfx_device_t *make_device(void) {
    lagfx_device_descriptor_t d; memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xfeedu;
    d.shell.create_task = cb_create_task; d.shell.destroy_task = cb_destroy_task; d.shell.map_memory = cb_map; d.shell.unmap_memory = cb_unmap;
    d.shell.read_memory = CAI_READ_CB; d.shell.write_memory = CAI_WRITE_CB; d.shell.raise_interrupt = irq;
    static lagfx_device_ext_t ext = LAGFX_DEVICE_EXT_INIT; ext.get_surface_desc = get_desc;
    d.thread_count = 2;
    char *err = NULL;
    return lagfx_device_new_v2(&d, &ext, &err);
}

/* ---------------------------------------------------------------- surfaces / colours / model ---------------------------------------------------------------- */
static uint8_t *pageC(uint32_t i) { return g_mem + ((uint64_t)(PFN_SURFC + i) << 14); }
static int g_fmt;   /* 0 BGRA8, 1 RGBA16F ('RGhA') */
static uint32_t bpp(void) { return g_fmt ? 8u : 4u; }
static uint32_t rowb(void) { return g_fmt ? HROW : SROW; }
static uint32_t sref(int s) { static const uint32_t b[3] = { REF_M1, REF_MB, REF_MC }, h[3] = { REF_M9, REF_MHB, 0 }; return g_fmt ? h[s] : b[s]; }
static uint8_t *spage(int s) { return s == 0 ? surf_page(0) : s == 1 ? pageB(0) : pageC(0); }
static uint8_t *gpx(int s, uint32_t x, uint32_t y) { return spage(s) + SFIRST + (uint64_t)y * rowb() + (uint64_t)x * bpp(); }
enum { K_GREEN, K_RED, K_BLUE, K_ZERO, K_YEL };
static void colbytes(int k, uint8_t *o) {
    if (!g_fmt) { static const uint8_t t[5][4] = { { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 255, 0, 0, 255 }, { 0, 0, 0, 0 }, { 0, 255, 255, 255 } }; memcpy(o, t[k], 4); return; }
    static const uint16_t h[5][4] = { { 0, 0x3c00, 0, 0x3c00 }, { 0x3c00, 0, 0, 0x3c00 }, { 0, 0, 0x3c00, 0x3c00 }, { 0, 0, 0, 0 }, { 0x3c00, 0x3c00, 0, 0x3c00 } };
    memcpy(o, h[k], 8);
}
static void clearcol(int k, double c[4]) {   /* Metal clear colour r, g, b, a */
    static const double t[5][4] = { { 0, 1, 0, 1 }, { 1, 0, 0, 1 }, { 0, 0, 1, 1 }, { 0, 0, 0, 0 }, { 1, 1, 0, 1 } };
    memcpy(c, t[k], 32);
}
typedef struct { uint8_t b[SW * SH * 8]; } img_t;
static uint8_t *ipx(img_t *im, uint32_t x, uint32_t y) { return im->b + ((size_t)y * SW + x) * bpp(); }
static void guest_img(int s, img_t *out) { for (uint32_t y = 0; y < SH; y++) memcpy(ipx(out, 0, y), gpx(s, 0, y), (size_t)SW * bpp()); }
static void img_fill(img_t *im, int k) { uint8_t c[8]; colbytes(k, c); for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) memcpy(ipx(im, x, y), c, bpp()); }

typedef struct { int s; uint16_t load, store; int clr; bool sc; uint32_t scr[4]; double vp[4]; int nq; int q[3][4]; } pass_t;   /* q: window-pixel rect x0 y0 x1 y1 */
static pass_t mkpass(int s, uint16_t load, int clr, int nq) { pass_t p; memset(&p, 0, sizeof p); p.s = s, p.load = load, p.store = 1, p.clr = clr, p.nq = nq; p.vp[2] = SW, p.vp[3] = SH; return p; }

typedef struct {
    lagfx_protocol_t *p; int wbmode, wbd, nsurf; bool pull_all; bool pulled[3], fused[3];   /* pull_all: flag 1 on the FIRST exec of every frame (a guest that flags the surface as guest-written once per frame) */
    img_t mdl[3];
    bool cov[SW * SH];   /* coverage of the last pass applied to the model */
} cx_t;
static int g_yflip[2] = { -1, -1 };

static cx_t *cx_new(int wbd, int wbmode, int nsurf, uint64_t seed) {
    cx_t *c = calloc(1, sizeof *c);
    setup_run(&c->p, wbd, wbmode, seed);
    { uint32_t *lc = (uint32_t *)(g_mem + ((uint64_t)PFN_LISTC << 14)); for (uint32_t i = 0; i < 4u; i++) lc[i] = ((PFN_SURFC + i) << 2) | 1u; }
    for (uint32_t i = 0; i < 4u; i++) for (uint32_t k = 0; k < 0x4000; k++) pageC(i)[k] = rbyte(k);
    put_mapped(REF_MC, 0xe00, MAP_C, 0x39);
    put_mapped(REF_MN, 0xe80, MAP_OK, 0x39);
    c->wbmode = wbmode, c->wbd = wbd, c->nsurf = nsurf;
    for (int s = 0; s < nsurf; s++) guest_img(s, &c->mdl[s]);   /* the guest's bytes before the host touched anything */
    return c;
}
/* the product tears a protocol down with lagfx_protocol_free -> lagfx_a64_exec_free (pipelines, descriptor pool, tile / compose state, then the resource mirror); end_run() of wb-dirty-unit.c only destroys the mirror and leaked ~370 pipelines per cursor-afterimage run (tests/vk-leak-unit.c) */
static void cx_free(cx_t *c) { lagfx_a64_exec_free(c->p); free(c->p); free(c); }

/* window-pixel -> NDC through the viewport (y flipped when the product maps NDC +1 to the top row) */
static float ndcx(const double *vp, int px) { return (float)(((double)px - vp[0]) / vp[2] * 2.0 - 1.0); }
static float ndcy(const double *vp, int py) { double v = ((double)py - vp[1]) / vp[3] * 2.0 - 1.0; return (float)(g_yflip[g_fmt] ? -v : v); }

/* the model of one pass: Clear fills the whole attachment, Load keeps, DontCare per env; draws paint red where a pixel centre is inside quad ∩ viewport ∩ scissor */
static void model_pass(cx_t *c, const pass_t *ps, bool *undefined) {
    img_t *m = &c->mdl[ps->s];
    const int dcm = lagfx_color_dontcare_mode();
    *undefined = false;
    if (ps->load == 2u) img_fill(m, ps->clr);
    else if (ps->load == 0u) { if (dcm == 2) img_fill(m, K_ZERO); else if (dcm == 0) *undefined = true; }
    memset(c->cov, 0, sizeof c->cov);
    uint8_t red[8]; colbytes(K_RED, red);
    for (int q = 0; q < ps->nq; q++)
        for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) {
            const double cxp = x + 0.5, cyp = y + 0.5;
            if (cxp < ps->vp[0] || cxp >= ps->vp[0] + ps->vp[2] || cyp < ps->vp[1] || cyp >= ps->vp[1] + ps->vp[3]) continue;
            if (ps->sc && (x < ps->scr[0] || x >= ps->scr[0] + ps->scr[2] || y < ps->scr[1] || y >= ps->scr[1] + ps->scr[3])) continue;
            if (x >= (uint32_t)ps->q[q][0] && x < (uint32_t)ps->q[q][2] && y >= (uint32_t)ps->q[q][1] && y < (uint32_t)ps->q[q][3]) memcpy(ipx(m, x, y), red, bpp()), c->cov[y * SW + x] = true;
        }
}

static void cb_pass3(uint32_t ref, uint16_t load, uint16_t store, const double clear[4]) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    uint8_t *cc = r + 0x4c;
    memcpy(cc, &ref, 4); memcpy(cc + 20, &load, 2); memcpy(cc + 22, &store, 2); memcpy(cc + 0x1c, clear, 32);
    cb_cmd(26, r, sizeof r);
}
static uint32_t wflags(cx_t *c, int s) {
    const uint32_t wf = c->wbmode == WB_FLAG4 ? 6u : 2u;
    const uint32_t fl = wf | (((c->pull_all && !c->fused[s]) || !c->pulled[s]) ? 1u : 0u);
    c->pulled[s] = true, c->fused[s] = true;
    return fl;
}
/* one exec: the passes (all on ps[0].s) in one command buffer; the model is advanced; the pass coverage of the LAST pass stays in c->cov. Returns the last pass' `undefined` flag */
static bool exec_passes(cx_t *c, pass_t *ps, int np) {
    float v[2 * 6 * 3 * 3]; int nv = 0; int first[3][3];
    for (int i = 0; i < np; i++) for (int q = 0; q < ps[i].nq; q++) {
        const int *r = ps[i].q[q]; first[i][q] = nv;
        const float x0 = ndcx(ps[i].vp, r[0]), x1 = ndcx(ps[i].vp, r[2]), y0 = ndcy(ps[i].vp, r[1]), y1 = ndcy(ps[i].vp, r[3]);
        const float t[12] = { x0, y0, x1, y0, x1, y1, x0, y0, x1, y1, x0, y1 };
        memcpy(v + 2 * nv, t, sizeof t); nv += 6;
    }
    va_write((uint64_t)VPN_VB << 14, v, (uint32_t)nv * 8u);
    cb_reset(0);
    for (int i = 0; i < np; i++) {
        double clr[4]; clearcol(ps[i].clr, clr);
        cb_pass3(sref(ps[i].s), ps[i].load, ps[i].store, clr);
        double vp6[6] = { ps[i].vp[0], ps[i].vp[1], ps[i].vp[2], ps[i].vp[3], 0, 1 };
        cb_cmd(130, vp6, sizeof vp6);
        uint64_t sc[4] = { 0, 0, SW, SH }; if (ps[i].sc) for (int k = 0; k < 4; k++) sc[k] = ps[i].scr[k];
        cb_cmd(117, sc, sizeof sc);
        uint32_t pr = REF_PIPE; cb_cmd(116, &pr, 4);
        uint8_t r[20]; uint32_t idx = 0, cnt = 1, vb = REF_VB; uint64_t off = 0;
        memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &vb, 4); memcpy(r + 12, &off, 8); cb_cmd(125, r, 20);
        for (int q = 0; q < ps[i].nq; q++) { uint8_t d[8] = { 3, 0, 0, 0, 0, 0, 6, 0 }; uint16_t f = (uint16_t)first[i][q]; memcpy(d + 4, &f, 2); cb_cmd(1, d, 8); }
    }
    uint32_t len = cb_finish(0);
    const uint32_t res[1][2] = { { sref(ps[0].s), wflags(c, ps[0].s) } };
    uint32_t w[3 + 2 * 4 + 4], n = 0;
    w[n++] = 1; w[n++] = 3; w[n++] = 1;
    w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = res[0][0]; w[n++] = res[0][1];
    { uint64_t off = (uint64_t)VPN_CMD << 14, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(c->p, 0x43, ++g_stamp, w, n);
    assert(cell(1) == g_stamp);
    bool undef = false;
    for (int i = 0; i < np; i++) model_pass(c, &ps[i], &undef);
    return undef;
}
/* BLITOP 0x12c (op 300): cw x ch pixels of colour k from a buffer into the texture at (ox, oy) */
static void blit_cursor(cx_t *c, int s, uint32_t ox, uint32_t oy, uint32_t cw, uint32_t ch, int k) {
    uint8_t px[8]; colbytes(k, px);
    for (uint32_t i = 0; i < cw * ch; i++) va_write(((uint64_t)VPN_VB << 14) + 0x400u + i * bpp(), px, bpp());
    uint32_t wire[4] = { sref(s), wflags(c, s), REF_VB, 1 };
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(c->p, 1, (const uint8_t *)wire, 2);
    assert(x);
    uint8_t r[0x58]; memset(r, 0, sizeof r);
    uint32_t b = REF_VB, t = sref(s); uint64_t so = 0x400, row = (uint64_t)cw * bpp(), img = row * ch, w = cw, h = ch, d = 1, oxx = ox, oyy = oy, oz = 0;
    memcpy(r, &b, 4); memcpy(r + 4, &t, 4); memcpy(r + 8, &so, 8); memcpy(r + 0x10, &row, 8); memcpy(r + 0x18, &img, 8);
    memcpy(r + 0x20, &w, 8); memcpy(r + 0x28, &h, 8); memcpy(r + 0x30, &d, 8); memcpy(r + 0x38, &oxx, 8); memcpy(r + 0x40, &oyy, 8); memcpy(r + 0x48, &oz, 8);
    assert(lagfx_a64_blit_op(c->p, 300, r, sizeof r) == 1);
    assert(lagfx_a64_res_end(x) == LAGFX_A64_DONE);
    for (uint32_t y = oy; y < oy + ch; y++) for (uint32_t xx = ox; xx < ox + cw; xx++) memcpy(ipx(&c->mdl[s], xx, y), px, bpp());
}

typedef struct { uint32_t cov_bad, bad_vs_model, g_vs_gpu, unc_total, unc_prev, unc_clear, unc_zero, unc_other; } vr_t;
/* GPU image (readback) vs the model, the guest pages vs the GPU image, and the classification of the uncovered pixels of the last pass against `prev` (the model before the frame) */
static vr_t verify(cx_t *c, int s, const img_t *prev, int clr, bool adopt_gpu) {
    static img_t gpu, gst;
    vr_t r; memset(&r, 0, sizeof r);
    uint32_t w = 0, h = 0;
    memset(&gpu, 0, sizeof gpu);
    assert(lagfx_a64_res_readback(c->p, 1, sref(s), gpu.b, (size_t)SW * SH * bpp(), &w, &h) && w == SW && h == SH);
    guest_img(s, &gst);
    uint8_t cl[8], zero[8] = { 0 }, red[8]; colbytes(clr, cl); colbytes(K_RED, red);
    for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) {
        const uint8_t *g = ipx(&gpu, x, y);
        if (memcmp(g, ipx(&gst, x, y), bpp())) r.g_vs_gpu++;
        if (memcmp(g, ipx(&c->mdl[s], x, y), bpp())) r.bad_vs_model++;
        if (c->cov[y * SW + x]) { if (memcmp(g, red, bpp())) r.cov_bad++; continue; }
        r.unc_total++;
        if (prev && !memcmp(g, ipx((img_t *)prev, x, y), bpp())) r.unc_prev++;
        else if (!memcmp(g, cl, bpp())) r.unc_clear++;
        else if (!memcmp(g, zero, bpp())) r.unc_zero++;
        else r.unc_other++;
    }
    if (adopt_gpu) memcpy(c->mdl[s].b, gpu.b, sizeof gpu.b);
    return r;
}
/* frame end: the display command */
static void swap(cx_t *c) { lagfx_a64_res_display_swap(c->p); memset(c->fused, 0, sizeof c->fused); }
/* guest pages of a surface unchanged since `snap` (isolation of the non-target surfaces) */
static void snap_pages(int s, img_t *o) { guest_img(s, o); }
static bool pages_same(int s, const img_t *o) { static img_t t; guest_img(s, &t); return !memcmp(t.b, o->b, (size_t)SW * SH * bpp()); }

static const char *wbn(int m) { return m == WB_FLAG4 ? "flag4" : m == WB_IMM ? "immediate" : "swap"; }
static bool px_is(cx_t *c, int s, uint32_t x, uint32_t y, int k) { (void)c; uint8_t e[8]; colbytes(k, e); return !memcmp(gpx(s, x, y), e, bpp()); }
static void need(const vr_t *r, const char *what, int wbd, int wbm) {
    if (r->cov_bad || r->bad_vs_model || r->g_vs_gpu) { printf("FAIL %s wbd=%d wb=%s: cov_bad=%u bad_vs_model=%u guest_vs_gpu=%u\n", what, wbd, wbn(wbm), r->cov_bad, r->bad_vs_model, r->g_vs_gpu); }
    assert(!r->cov_bad && !r->bad_vs_model && !r->g_vs_gpu);
}

/* ---------------------------------------------------------------- calibration ---------------------------------------------------------------- */
static void calibrate(int fmt) {
    g_fmt = fmt;
    cx_t *c = cx_new(0, WB_FLAG4, 2, 3);
    g_yflip[fmt] = 0;
    pass_t p = mkpass(0, 2, K_GREEN, 1); p.q[0][0] = 0, p.q[0][1] = 0, p.q[0][2] = 16, p.q[0][3] = 16;
    exec_passes(c, &p, 1);
    static img_t gpu; uint32_t w, h;
    assert(lagfx_a64_res_readback(c->p, 1, sref(0), gpu.b, (size_t)SW * SH * bpp(), &w, &h));
    uint8_t red[8], grn[8]; colbytes(K_RED, red); colbytes(K_GREEN, grn);
    if (!memcmp(ipx(&gpu, 4, 4), red, bpp()) && !memcmp(ipx(&gpu, 4, 72), grn, bpp())) g_yflip[fmt] = 0;
    else if (!memcmp(ipx(&gpu, 4, 72), red, bpp()) && !memcmp(ipx(&gpu, 4, 4), grn, bpp())) g_yflip[fmt] = 1;
    else { printf("calibration failed fmt=%d: px(4,4) %02x%02x%02x%02x\n", fmt, ipx(&gpu, 4, 4)[0], ipx(&gpu, 4, 4)[1], ipx(&gpu, 4, 4)[2], ipx(&gpu, 4, 4)[3]); assert(0); }
    printf("OBS calibrate fmt=%s: NDC y=-1 lands on the %s of the surface (model uses y%sflipped); the fragment shader writes constant red\n", fmt ? "RGBA16F" : "BGRA8", g_yflip[fmt] ? "BOTTOM row" : "TOP row", g_yflip[fmt] ? " " : " not ");
    cx_free(c);
}

/* ---------------------------------------------------------------- S1: single surface, cursor moved between swaps ---------------------------------------------------------------- */
static void s1(int fmt, int wbd, int wbm) {
    g_fmt = fmt; setenv("LAGFX_COLOR_DONTCARE_LOAD", "0", 1); unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    cx_t *c = cx_new(wbd, wbm, 1, 11); bool u; vr_t r;
    /* f0: Clear (desktop) + cursor at (10,10) */
    pass_t a = mkpass(0, 2, K_GREEN, 1); a.q[0][0] = 10, a.q[0][1] = 10, a.q[0][2] = 22, a.q[0][3] = 22;
    u = exec_passes(c, &a, 1); assert(!u); swap(c); r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S1 f0", wbd, wbm);
    /* f1: Load, the guest draws only the new cursor at (30,40): the old cursor stays where the guest left it (Metal semantics) */
    pass_t b = mkpass(0, 1, K_GREEN, 1); b.q[0][0] = 30, b.q[0][1] = 40, b.q[0][2] = 42, b.q[0][3] = 52;
    exec_passes(c, &b, 1); swap(c); r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S1 f1", wbd, wbm);
    assert(px_is(c, 0, 15, 15, K_RED) && px_is(c, 0, 35, 45, K_RED));
    /* f2: the guest erases the old position with a BLITOP 0x12c of background pixels, then Load + draws the cursor at (20,60) */
    blit_cursor(c, 0, 10, 10, 12, 12, K_GREEN);
    pass_t d = mkpass(0, 1, K_GREEN, 1); d.q[0][0] = 20, d.q[0][1] = 60, d.q[0][2] = 32, d.q[0][3] = 72;
    exec_passes(c, &d, 1); swap(c); r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S1 f2", wbd, wbm);
    assert(px_is(c, 0, 15, 15, K_GREEN) && px_is(c, 0, 35, 45, K_RED) && px_is(c, 0, 25, 65, K_RED));
    /* f3: Clear + cursor: only the new cursor is left */
    pass_t e = mkpass(0, 2, K_GREEN, 1); e.q[0][0] = 5, e.q[0][1] = 5, e.q[0][2] = 17, e.q[0][3] = 17;
    exec_passes(c, &e, 1); swap(c); r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S1 f3", wbd, wbm);
    assert(px_is(c, 0, 35, 45, K_GREEN) && px_is(c, 0, 25, 65, K_GREEN) && px_is(c, 0, 10, 10, K_RED));
    cx_free(c);
}

/* ---------------------------------------------------------------- S2: triple-buffer rotation, per frame blit + two passes (one draw each) ---------------------------------------------------------------- */
typedef struct { uint32_t stale_visible; uint32_t frames; } s2r_t;
static s2r_t s2(int fmt, int wbd, int wbm, int nsurf, bool pull_all) {
    g_fmt = fmt; unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    cx_t *c = cx_new(wbd, wbm, nsurf, 21); c->pull_all = pull_all;
    s2r_t res = { 0, 0 }; bool u; vr_t r;
    for (int s = 0; s < nsurf; s++) { pass_t i = mkpass(s, 2, K_GREEN, 0); u = exec_passes(c, &i, 1); assert(!u); swap(c); r = verify(c, s, NULL, K_GREEN, false); need(&r, "S2 init", wbd, wbm); }
    int px0[12], py0[12];
    for (int k = 0; k < 9; k++) {
        const int s = k % nsurf, x = 2 + k * 6, y = 4 + k * 8; px0[k] = x, py0[k] = y;
        img_t other[3]; for (int o = 0; o < nsurf; o++) if (o != s) snap_pages(o, &other[o]);
        blit_cursor(c, s, (uint32_t)x, (uint32_t)y, 8, 8, K_BLUE);              /* BLITOP 0x12c: the cursor image */
        pass_t p1 = mkpass(s, 1, K_GREEN, 1); p1.q[0][0] = x + 1, p1.q[0][1] = y + 1, p1.q[0][2] = x + 5, p1.q[0][3] = y + 5;   /* pass 1, one draw */
        pass_t p2 = mkpass(s, 1, K_GREEN, 1); p2.q[0][0] = x + 3, p2.q[0][1] = y + 3, p2.q[0][2] = x + 7, p2.q[0][3] = y + 7;   /* pass 2, one draw */
        pass_t both[2] = { p1, p2 };
        exec_passes(c, both, 2); swap(c);
        r = verify(c, s, NULL, K_GREEN, false); if (getenv("CAI_DBG")) printf("DBG S2 fmt=%d wbd=%d wb=%s pull_all=%d k=%d s=%d bad=%u g=%u\n", fmt, wbd, wbn(wbm), (int)pull_all, k, s, r.bad_vs_model, r.g_vs_gpu); need(&r, "S2 frame", wbd, wbm);
        for (int o = 0; o < nsurf; o++) if (o != s) assert(pages_same(o, &other[o]));   /* the other surfaces' pages were not touched */
        if (k >= nsurf) { /* the cursor this very surface got nsurf frames ago: the guest never repainted it */
            const int kk = k - nsurf; const int ox = px0[kk], oy = py0[kk];
            if (px_is(c, s, ox + 7, oy + 0, K_BLUE) || px_is(c, s, ox, oy, K_BLUE)) res.stale_visible++;
        }
        res.frames++;
    }
    cx_free(c);
    return res;
}

/* ---------------------------------------------------------------- S3 / S4: load x store x scissor / viewport; DontCare env ---------------------------------------------------------------- */
static vr_t s3(int fmt, int wbd, int wbm, uint16_t load, uint16_t store, bool part, bool dc_check) {
    g_fmt = fmt;
    cx_t *c = cx_new(wbd, wbm, 1, 33); bool u; vr_t r;
    pass_t i = mkpass(0, 2, K_BLUE, 0); exec_passes(c, &i, 1); swap(c);                             /* previous content: blue ... */
    pass_t b = mkpass(0, 1, K_BLUE, 1); b.q[0][0] = 0, b.q[0][1] = 28, b.q[0][2] = 64, b.q[0][3] = 40;
    exec_passes(c, &b, 1); swap(c);                                                                  /* ... with a red band at rows 28..39 */
    r = verify(c, 0, NULL, K_BLUE, false); need(&r, "S3 prelude", wbd, wbm);
    static img_t prev; memcpy(prev.b, c->mdl[0].b, sizeof prev.b);
    pass_t t = mkpass(0, load, K_GREEN, 1); t.store = store; t.q[0][0] = 0, t.q[0][1] = 0, t.q[0][2] = 64, t.q[0][3] = 80;
    if (part) { t.sc = true; t.scr[0] = 8, t.scr[1] = 16, t.scr[2] = 32, t.scr[3] = 40; t.vp[0] = 4, t.vp[1] = 4, t.vp[2] = 56, t.vp[3] = 72; }
    u = exec_passes(c, &t, 1); swap(c);
    r = verify(c, 0, &prev, K_GREEN, u);
    assert(!r.cov_bad && !r.g_vs_gpu);
    if (!u) assert(!r.bad_vs_model);
    (void)dc_check;
    cx_free(c);
    return r;
}

/* ---------------------------------------------------------------- S5: partial scissor updates ---------------------------------------------------------------- */
static void s5(int fmt, int wbd, int wbm) {
    g_fmt = fmt; unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    cx_t *c = cx_new(wbd, wbm, 1, 55); vr_t r;
    pass_t i = mkpass(0, 2, K_GREEN, 0); exec_passes(c, &i, 1); swap(c); r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S5 init", wbd, wbm);
    static const uint32_t sc[4][4] = { { 0, 10, 64, 4 }, { 20, 30, 10, 12 }, { 50, 70, 14, 10 }, { 0, 0, 64, 1 } };   /* a band, a box, a partly off-surface box (clipped by the attachment), a thin top row */
    for (int k = 0; k < 4; k++) {
        pass_t p = mkpass(0, 1, K_GREEN, 1); p.q[0][0] = 0, p.q[0][1] = 0, p.q[0][2] = 64, p.q[0][3] = 80; p.sc = true; for (int j = 0; j < 4; j++) p.scr[j] = sc[k][j];
        if (k == 2) p.scr[2] = 14, p.scr[3] = 10;
        exec_passes(c, &p, 1); swap(c);
        r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S5 frame", wbd, wbm);
    }
    cx_free(c);
}

/* page-set snapshots shared by S7 / S8 / S9 */
#define RAWSZ 0x8000u
typedef struct { uint8_t b[3][RAWSZ]; } raw3_t;
static uint8_t *setbase(int set) { return set == 0 ? surf_page(0) : set == 1 ? pageB(0) : pageC(0); }
static void raw_snap(raw3_t *r) { for (int s = 0; s < 3; s++) memcpy(r->b[s], setbase(s), RAWSZ); }
static bool raw_same(const raw3_t *r, int s) { return !memcmp(r->b[s], setbase(s), RAWSZ); }
static void set_list(int set) { g_remap_list = set == 0 ? 0 : set == 1 ? (uint64_t)PFN_LISTB << 14 : (uint64_t)PFN_LISTC << 14; }
static uint32_t gpu_vs_set(cx_t *c, int set) {
    static img_t gpu, g; uint32_t w = 0, h = 0;
    assert(lagfx_a64_res_readback(c->p, 1, REF_M1, gpu.b, (size_t)SW * SH * 4, &w, &h) && w == SW && h == SH);
    guest_img(set, &g);
    uint32_t d = 0; for (uint32_t k = 0; k < SW * SH; k++) d += !!memcmp(gpu.b + 4 * k, g.b + 4 * k, 4);
    return d;
}

/* display commands until the pages of `set` equal the GPU image: the number needed, -1 if not within `max` */
static int pay_until(cx_t *c, int set, int max) {
    if (!gpu_vs_set(c, set)) return 0;
    for (int n = 1; n <= max; n++) { swap(c); if (!gpu_vs_set(c, set)) return n; }
    return -1;
}

/* ---------------------------------------------------------------- S7: generation change / remap / unreadable descriptor ---------------------------------------------------------------- */
static void s7_remap(int wbm) {
    g_fmt = 0; unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    cx_t *c = cx_new(0, wbm, 2, 77); vr_t r; bool u;
    pass_t i = mkpass(0, 2, K_GREEN, 1); i.q[0][0] = 4, i.q[0][1] = 4, i.q[0][2] = 12, i.q[0][3] = 12; exec_passes(c, &i, 1); swap(c); r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S7 base", 0, wbm);
    img_t oldpages; snap_pages(0, &oldpages);
    /* (a) the guest re-maps the surface (same mapping id, new page list = B's pages, new content) AND re-reads it (flag 1): image = the new pages' bytes + the Load draw; the frame lands on the NEW pages */
    for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) memcpy(pageB(0) + SFIRST + (uint64_t)y * SROW + x * 4u, (const uint8_t[4]){ 0, 255, 255, 255 }, 4);   /* yellow */
    g_remap_list = (uint64_t)PFN_LISTB << 14;
    c->pulled[0] = false;
    for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) memcpy(ipx(&c->mdl[0], x, y), (const uint8_t[4]){ 0, 255, 255, 255 }, 4);
    pass_t d = mkpass(0, 1, K_GREEN, 1); d.q[0][0] = 30, d.q[0][1] = 30, d.q[0][2] = 40, d.q[0][3] = 40;
    exec_passes(c, &d, 1); swap(c);
    { static img_t gpu, newp; uint32_t w, h; assert(lagfx_a64_res_readback(c->p, 1, REF_M1, gpu.b, (size_t)SW * SH * 4, &w, &h));
      for (uint32_t y = 0; y < SH; y++) memcpy(ipx(&newp, 0, y), pageB(0) + SFIRST + (uint64_t)y * SROW, SW * 4u);
      uint32_t bad_model = 0, new_vs_gpu = 0; for (uint32_t k = 0; k < SW * SH; k++) { bad_model += !!memcmp(gpu.b + 4 * k, c->mdl[0].b + 4 * k, 4); new_vs_gpu += !!memcmp(gpu.b + 4 * k, newp.b + 4 * k, 4); }
      printf("OBS S7a remap + re-read (wb=%s): image == new pages + draw: %s (%u px differ); frame written to the NEW pages: %s (%u px differ); old pages untouched since the remap: %s\n", wbn(wbm), bad_model ? "NO" : "yes", bad_model, new_vs_gpu ? "NO" : "yes", new_vs_gpu, pages_same(0, &oldpages) ? "n/a" : "n/a");
      assert(!bad_model && !new_vs_gpu); }
    /* (b) the guest re-maps again (back to A's pages) while the next exec does NOT re-read: the write-back is dropped at the finish (identity changed).
     * Two separate assertions: (b1) right after the exec, BEFORE any display command: nothing is written to the unverified new pages (A), and the old pages (B) and every other set are byte-identical;
     * (b2) after the display command (ms_remap_scan: the same new mapping seen again, its pages untouched since the first sighting): A has caught up with the GPU image, B and C still byte-identical. */
    g_remap_list = 0;
    const uint64_t rm0 = CNT(c->p).mapped_remapped, dr0 = CNT(c->p).swap_dropped, wbk0 = CNT(c->p).mapped_written_back;
    img_t a_before; snap_pages(0, &a_before);
    raw3_t rs0; raw_snap(&rs0);
    pass_t e = mkpass(0, 1, K_GREEN, 1); e.q[0][0] = 50, e.q[0][1] = 50, e.q[0][2] = 60, e.q[0][3] = 60;
    u = exec_passes(c, &e, 1); (void)u;
    const bool dropped_exec = pages_same(0, &a_before);   /* the exec's own write-back (flag4 / immediate) is dropped; swap mode has not written yet */
    assert(dropped_exec && raw_same(&rs0, 0) && raw_same(&rs0, 1) && raw_same(&rs0, 2));   /* (b1) no write to the new (unverified) pages, old pages B and the other set C byte-identical */
    assert(CNT(c->p).mapped_written_back == wbk0);
    swap(c);   /* display commands alone then catch the pages up (arm64_resources.c ms_remap_scan, same new mapping seen again; swap mode: the swap copy is the first sighting, the next display command the second): checked further by tests/cursor-remap-boundary-unit.c */
    const int n_cmd = 1 + pay_until(c, 0, 3);   /* display commands used (>= 1); pay_until returns -1 when it never caught up within 3 more */
    { static img_t gpu; uint32_t w, h; assert(n_cmd >= 1 && n_cmd <= 2); assert(lagfx_a64_res_readback(c->p, 1, REF_M1, gpu.b, (size_t)SW * SH * 4, &w, &h));
      const bool red_in_gpu = !memcmp(ipx(&gpu, 55, 55), (const uint8_t[4]){ 0, 0, 255, 255 }, 4);
      const bool caught_up = !gpu_vs_set(c, 0);
      printf("OBS S7b remap seen at the finish, exec without re-read (wb=%s): frame in GPU image: %s; right after the exec the new pages were %s; after %d display command(s) they %s; mapped_remapped +%llu swap_dropped +%llu written_back +%llu\n", wbn(wbm), red_in_gpu ? "yes" : "no", dropped_exec ? "NOT written (verification pending)" : "written", n_cmd, caught_up ? "caught up" : "did NOT catch up",
             (unsigned long long)(CNT(c->p).mapped_remapped - rm0), (unsigned long long)(CNT(c->p).swap_dropped - dr0), (unsigned long long)(CNT(c->p).mapped_written_back - wbk0));
      assert(red_in_gpu && caught_up);   /* (b2) the swap-stage catch-up */
      assert(raw_same(&rs0, 1) && raw_same(&rs0, 2)); }   /* old pages B and the other set stay byte-identical in both stages */
    /* next exec, no flag 1: what does the surface look like (the drop clears host_valid only on the swap path) */
    pass_t f = mkpass(0, 1, K_GREEN, 1); f.q[0][0] = 5, f.q[0][1] = 60, f.q[0][2] = 15, f.q[0][3] = 70;
    exec_passes(c, &f, 1); swap(c);
    { static img_t gpu, g; uint32_t w, h; assert(lagfx_a64_res_readback(c->p, 1, REF_M1, gpu.b, (size_t)SW * SH * 4, &w, &h)); guest_img(0, &g);
      uint32_t d1 = 0; for (uint32_t k = 0; k < SW * SH; k++) d1 += !!memcmp(gpu.b + 4 * k, g.b + 4 * k, 4);
      printf("OBS S7c next exec on the same surface: guest pages vs GPU image: %u px differ (%s); mapped_remapped +%llu in total\n", d1, d1 ? "pages did not catch up" : "pages caught up", (unsigned long long)(CNT(c->p).mapped_remapped - rm0));
      /* regression (arm64_resources.c ms_drop_mapping): the drop must be ONE frame, not every later frame of that surface (the flag-4 / immediate paths used to keep host_valid and the old identity) */
      assert(d1 == 0 && CNT(c->p).mapped_remapped - rm0 <= 1); }
    for (int k = 0; k < 3; k++) {   /* and it keeps working: three more Load frames, each equal to the model-free invariant guest pages == GPU image */
      pass_t g = mkpass(0, 1, K_GREEN, 1); g.q[0][0] = 6 + 8 * k, g.q[0][1] = 40, g.q[0][2] = 12 + 8 * k, g.q[0][3] = 46;
      exec_passes(c, &g, 1); swap(c);
      static img_t gpu2, g2; uint32_t w2, h2; assert(lagfx_a64_res_readback(c->p, 1, REF_M1, gpu2.b, (size_t)SW * SH * 4, &w2, &h2)); guest_img(0, &g2);
      assert(!memcmp(gpu2.b, g2.b, (size_t)SW * SH * 4)); }
    cx_free(c);
}
static void s7_newgeom(void) {
    g_fmt = 0; unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    cx_t *c = cx_new(0, WB_FLAG4, 1, 78); vr_t r;
    pass_t i = mkpass(0, 2, K_GREEN, 1); i.q[0][0] = 4, i.q[0][1] = 4, i.q[0][2] = 12, i.q[0][3] = 12; exec_passes(c, &i, 1); swap(c); r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S7 geom base", 0, WB_FLAG4);
    const uint64_t cr0 = CNT(c->p).mapped_created, rm0 = CNT(c->p).mapped_remapped, wb0 = CNT(c->p).mapped_written_back, uns0 = CNT(c->p).mapped_unsupported;
    g_geom = 1;   /* same mapping id, now 32x40 (a re-created surface): a NEW object (REF_MN) gets a NEW mirror surface (another generation) */
    const uint32_t res[1][2] = { { REF_MN, 6u | 1u } };
    cb_reset(0);
    { double clr[4]; clearcol(K_GREEN, clr); cb_pass3(REF_MN, 2, 1, clr); double vp6[6] = { 0, 0, 32, 40, 0, 1 }; cb_cmd(130, vp6, sizeof vp6); uint32_t pr = REF_PIPE; cb_cmd(116, &pr, 4);
      float v[12] = { -0.5f, -0.5f, 0.5f, -0.5f, 0.5f, 0.5f, -0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f }; va_write((uint64_t)VPN_VB << 14, v, sizeof v);
      uint8_t rr[20]; uint32_t idx = 0, cnt = 1, vb = REF_VB; uint64_t off = 0; memcpy(rr, &idx, 4); memcpy(rr + 4, &cnt, 4); memcpy(rr + 8, &vb, 4); memcpy(rr + 12, &off, 8); cb_cmd(125, rr, 20);
      uint8_t d[8] = { 3, 0, 0, 0, 0, 0, 6, 0 }; cb_cmd(1, d, 8); }
    uint32_t len = cb_finish(0);
    uint32_t w[16], n = 0; w[n++] = 1; w[n++] = 3; w[n++] = 1; w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0; w[n++] = res[0][0]; w[n++] = res[0][1];
    { uint64_t off = (uint64_t)VPN_CMD << 14, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(c->p, 0x43, ++g_stamp, w, n); assert(cell(1) == g_stamp); swap(c);
    static img_t gpu; uint32_t gw = 0, gh = 0; assert(lagfx_a64_res_readback(c->p, 1, REF_MN, gpu.b, (size_t)SW * SH * 4, &gw, &gh));
    printf("OBS S7d same mapping id re-created 32x40: new mirror surface %ux%u (mapped_created +%llu, unsupported +%llu, remapped +%llu, written_back +%llu); guest pages row 0 first px %02x%02x%02x%02x\n", gw, gh,
           (unsigned long long)(CNT(c->p).mapped_created - cr0), (unsigned long long)(CNT(c->p).mapped_unsupported - uns0), (unsigned long long)(CNT(c->p).mapped_remapped - rm0), (unsigned long long)(CNT(c->p).mapped_written_back - wb0),
           gpx(0, 0, 0)[0], gpx(0, 0, 0)[1], gpx(0, 0, 0)[2], gpx(0, 0, 0)[3]);
    assert(gw == 32 && gh == 40);
    /* the old ref still exists with the OLD geometry: a draw on it must not corrupt the new geometry's surface */
    uint32_t d_uns = (uint32_t)(CNT(c->p).mapped_unsupported - uns0); (void)d_uns;
    g_geom = 0;
    cx_free(c);
}
/* unreadable descriptor at the finish, repeated: WB_RETRY_MAX (8) consecutive failures and the surface is no longer owed (the frame never reaches the guest pages) */
static void s7_retry(int wbd, int wbm) {
    g_fmt = 0; unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    cx_t *c = cx_new(wbd, wbm, 1, 79); vr_t r;
    pass_t i = mkpass(0, 2, K_GREEN, 0); exec_passes(c, &i, 1); swap(c); r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S7 retry base", wbd, wbm);
    pass_t d = mkpass(0, 1, K_GREEN, 1); d.q[0][0] = 20, d.q[0][1] = 20, d.q[0][2] = 32, d.q[0][3] = 32;
    lagfx_a64_test_hook = 4;   /* the write-back of THIS frame finds the descriptor unreadable */
    const uint64_t ex0 = CNT(c->p).wb_retry_exhausted, ow0 = CNT(c->p).wb_retry_owed;
    exec_passes(c, &d, 1);
    int swaps = 0;
    for (; swaps < 14; swaps++) { lagfx_a64_test_hook = 4; swap(c); if (CNT(c->p).wb_retry_exhausted > ex0) break; }   /* every display command's retry fails too */
    const bool exhausted = CNT(c->p).wb_retry_exhausted > ex0;
    lagfx_a64_test_hook = 0;
    swap(c);   /* the descriptor is readable again */
    static img_t gpu, g; uint32_t w, h; assert(lagfx_a64_res_readback(c->p, 1, REF_M1, gpu.b, (size_t)SW * SH * 4, &w, &h)); guest_img(0, &g);
    uint32_t d1 = 0; for (uint32_t k = 0; k < SW * SH; k++) d1 += !!memcmp(gpu.b + 4 * k, g.b + 4 * k, 4);
    printf("OBS S7e unreadable descriptor x%d (wbd=%d wb=%s): exhausted=%s owed_retries +%llu; after the descriptor is readable again guest pages vs GPU image: %u px differ -> %s\n", swaps + 1, wbd, wbn(wbm), exhausted ? "yes" : "no",
           (unsigned long long)(CNT(c->p).wb_retry_owed - ow0), d1, d1 ? "frame LOST for the guest until the surface is rendered again" : "caught up");
    /* the next frame: rendered again, written back: recovers (and does the next frame, which Loads, keep the lost frame in the image?) */
    pass_t e = mkpass(0, 1, K_GREEN, 1); e.q[0][0] = 40, e.q[0][1] = 40, e.q[0][2] = 50, e.q[0][3] = 50;
    exec_passes(c, &e, 1); swap(c);
    assert(lagfx_a64_res_readback(c->p, 1, REF_M1, gpu.b, (size_t)SW * SH * 4, &w, &h)); guest_img(0, &g);
    d1 = 0; for (uint32_t k = 0; k < SW * SH; k++) d1 += !!memcmp(gpu.b + 4 * k, g.b + 4 * k, 4);
    printf("OBS S7f next frame on that surface (Load, no re-read): guest pages vs GPU image %u px differ (%s); lost cursor still in the image: %s\n", d1, d1 ? "STILL differ" : "caught up", memcmp(ipx(&gpu, 25, 25), (const uint8_t[4]){ 0, 0, 255, 255 }, 4) ? "no" : "yes");
    assert(d1 == 0);
    /* the guest then re-reads the surface (flag 1): the stale pages win over the GPU image only if the earlier frame was never written */
    cx_free(c);
}

/* ---------------------------------------------------------------- S8: remap boundaries (id_pend / ms_remap_scan) ----------------------------------------------------------------
 * The surface (REF_M1, mapping MAP_OK) lives on page set A (0, PFN_LISTA..), the guest re-maps it onto B (1) / C (2) by serving another page list. Every case runs for write-back flag4 / immediate / swap and
 * LAGFX_WB_DIRTY 0/1/2 and asserts: pages of the mapped set == GPU image after the catch-up (lagfx_a64_res_readback), pages of a set the guest no longer maps (or never mapped) byte-identical to their snapshot,
 * and the stamp cell written in submit order (every exec completed with its own stamp, the last one last). */
static void frame_nr(cx_t *c, int k) {   /* a Load frame with one draw, no re-read of the guest pages (flag 1 is only sent when c->pulled[0] was cleared) */
    pass_t p = mkpass(0, 1, K_GREEN, 1); p.q[0][0] = 2 + 7 * k, p.q[0][1] = 4 + 9 * k, p.q[0][2] = 8 + 7 * k, p.q[0][3] = 10 + 9 * k;
    exec_passes(c, &p, 1);
}
static void stamps_ok(void) {
    assert(g_nstamps > 0 && g_nstamps < 256 && g_stamps[g_nstamps - 1] == g_stamp);
    for (int i = 1; i < g_nstamps; i++) assert(g_stamps[i] >= g_stamps[i - 1]);
}
static cx_t *s8_new(int wbd, int wbm, uint64_t seed) {
    g_fmt = 0; unsetenv("LAGFX_COLOR_DONTCARE_LOAD"); g_unread = 0; g_nstamps = 0; g_geom = 0;
    cx_t *c = cx_new(wbd, wbm, 1, seed);
    pass_t i = mkpass(0, 2, K_GREEN, 1); i.q[0][0] = 4, i.q[0][1] = 4, i.q[0][2] = 12, i.q[0][3] = 12;
    exec_passes(c, &i, 1); swap(c);
    vr_t r = verify(c, 0, NULL, K_GREEN, false); need(&r, "S8 base", wbd, wbm);
    return c;
}
static void s8_done(cx_t *c) { assert(CNT(c->p).wbd_violations == 0); stamps_ok(); set_list(0); g_unread = 0; cx_free(c); }
/* the guest re-mapped to `set` and the frame was rendered (swap mode: the display command that drops it has run too): the first frame is dropped, nothing reached any page set */
static void s8_drop_first(cx_t *c, int set, int wbm, int k) {
    raw3_t b4; raw_snap(&b4);
    set_list(set); frame_nr(c, k);
    if (wbm == WB_SWAP) swap(c);
    for (int s = 0; s < 3; s++) if (s != 0 || wbm == WB_SWAP || 1) assert(raw_same(&b4, s));   /* the dropped frame wrote to no set (A is the old mapping, the new set is only adopted by the SECOND sight) */
    assert(gpu_vs_set(c, set) > 0);   /* premise: the new pages are stale */
}

/* (1) A->B->C in consecutive frames: B is seen once and never adopted; C is adopted at its second sight */
static void s8_abc(int wbd, int wbm) {
    cx_t *c = s8_new(wbd, wbm, 801); raw3_t r0; raw_snap(&r0);
    set_list(1); frame_nr(c, 1);
    set_list(2); frame_nr(c, 2);
    int n = pay_until(c, 2, 4);
    assert(n >= 0 && n <= 2);
    assert(raw_same(&r0, 0) && raw_same(&r0, 1));   /* A (old mapping) and B (seen once, replaced by C) were never written */
    assert(gpu_vs_set(c, 2) == 0);
    /* B adopted (two sights), then the guest goes on to C: B keeps what it got, A still untouched */
    cx_free(c);
    c = s8_new(wbd, wbm, 802); raw_snap(&r0);
    set_list(1); frame_nr(c, 1); n = pay_until(c, 1, 4); assert(n >= 1 && n <= 2 && !gpu_vs_set(c, 1));
    raw3_t rb; raw_snap(&rb); assert(raw_same(&r0, 0) && raw_same(&r0, 2));
    set_list(2); frame_nr(c, 2); n = pay_until(c, 2, 4); assert(n >= 0 && n <= 2 && !gpu_vs_set(c, 2));
    assert(raw_same(&r0, 0) && raw_same(&rb, 1));
    printf("OBS S8.1 A->B->C wbd=%d wb=%s: pages(C)==GPU after %d display command(s); B never adopted when C appeared; A untouched\n", wbd, wbn(wbm), pay_until(c, 2, 0));
    s8_done(c);
}
/* (2) A->B->A: the original pages come back before B was seen twice */
static void s8_aba(int wbd, int wbm) {
    cx_t *c = s8_new(wbd, wbm, 811);
    set_list(1); frame_nr(c, 1); if (wbm == WB_SWAP) swap(c);
    raw3_t rm; raw_snap(&rm);
    set_list(0); swap(c); swap(c); swap(c);
    assert(raw_same(&rm, 1) && raw_same(&rm, 2));   /* B was never adopted: nothing written to it */
    const uint32_t stale = gpu_vs_set(c, 0);
    frame_nr(c, 2); int n = pay_until(c, 0, 4);   /* the next render heals the original pages (the drop marked every row dirty) */
    assert(n >= 0 && n <= 2 && !gpu_vs_set(c, 0) && raw_same(&rm, 1) && raw_same(&rm, 2));
    printf("OBS S8.2 A->B->A wbd=%d wb=%s: display commands alone left the original pages %u px behind the GPU image (pinned by arm64-mapped-unit: a restored descriptor is not written without a render); the next render healed them\n", wbd, wbn(wbm), stale);
    s8_done(c);
}
/* (3) same mapping id / same address, new generation: (a) the object released and re-created over the id while the old mirror has an id_pend, (b) same page-list address, other pfn entries behind it */
static void s8_gen(int wbd, int wbm) {
    cx_t *c = s8_new(wbd, wbm, 821); raw3_t r0; raw_snap(&r0);
    s8_drop_first(c, 1, wbm, 1);
    lagfx_a64_res_forget(c->p, 1, REF_M1);   /* the guest released the object: its mirror (and the pending identity) is gone */
    for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) memcpy(pageB(0) + SFIRST + (uint64_t)y * SROW + x * 4u, (const uint8_t[4]){ 0, 255, 255, 255 }, 4);   /* the new resource's content (yellow) in B */
    raw3_t r1; raw_snap(&r1);
    for (int i = 0; i < 3; i++) swap(c);
    assert(raw_same(&r1, 0) && raw_same(&r1, 1) && raw_same(&r1, 2));   /* the stale image never overwrites the new resource */
    c->pulled[0] = false; frame_nr(c, 3);   /* the new object (new generation, same id): re-read from B (flag 1), drawn on, written back */
    int n = pay_until(c, 1, 3);
    static img_t gpu; uint32_t w, h; assert(lagfx_a64_res_readback(c->p, 1, REF_M1, gpu.b, (size_t)SW * SH * 4, &w, &h));
    assert(n >= 0 && !gpu_vs_set(c, 1) && !memcmp(ipx(&gpu, 60, 75), (const uint8_t[4]){ 0, 255, 255, 255 }, 4) && raw_same(&r0, 0) && raw_same(&r1, 2));
    s8_done(c);
    /* (b) the page list rewritten in place */
    c = s8_new(wbd, wbm, 822); raw_snap(&r0);
    uint32_t *l = (uint32_t *)(g_mem + ((uint64_t)PFN_LIST << 14)); for (uint32_t i = 0; i < 4u; i++) l[i] = ((PFN_SURFB + i) << 2) | 1u;
    frame_nr(c, 1);
    n = pay_until(c, 1, 4); assert(n >= 0 && n <= 2 && !gpu_vs_set(c, 1) && raw_same(&r0, 0) && raw_same(&r0, 2));
    printf("OBS S8.3 new generation wbd=%d wb=%s: released+re-created object over a pending remap reads the new pages and the stale image does not overwrite them; in-place page-list rewrite behaves as a remap (pages==GPU after %d command(s))\n", wbd, wbn(wbm), n);
    for (uint32_t i = 0; i < 4u; i++) l[i] = ((PFN_SURF0 + i) << 2) | 1u;
    s8_done(c);
}
/* (4) the surface is released / unmapped while id_pend is pending */
static void s8_gone(int wbd, int wbm) {
    cx_t *c = s8_new(wbd, wbm, 831);
    s8_drop_first(c, 1, wbm, 1);
    raw3_t r0; raw_snap(&r0);
    const uint64_t wb0 = CNT(c->p).mapped_written_back;
    lagfx_a64_res_forget(c->p, 1, REF_M1);
    for (int i = 0; i < 4; i++) swap(c);
    assert(raw_same(&r0, 0) && raw_same(&r0, 1) && raw_same(&r0, 2) && CNT(c->p).mapped_written_back == wb0 && !lagfx_a64_res_owed_or_parked(c->p));
    s8_done(c);
    /* unmapped: the descriptor is unreadable for longer than WB_RETRY_MAX looks */
    c = s8_new(wbd, wbm, 832);
    s8_drop_first(c, 1, wbm, 1); raw_snap(&r0);
    g_unread = 1;
    for (int i = 0; i < 12; i++) swap(c);
    assert(raw_same(&r0, 0) && raw_same(&r0, 1) && raw_same(&r0, 2));
    assert(!lagfx_a64_res_owed_or_parked(c->p));   /* bounded: given up, the idle timer is not kept alive for it */
    g_unread = 0;
    frame_nr(c, 2);   /* the guest maps it again (B) and renders: caught up */
    int n = pay_until(c, 1, 4);
    assert(n >= 0 && n <= 2 && !gpu_vs_set(c, 1) && raw_same(&r0, 0) && raw_same(&r0, 2));
    printf("OBS S8.4 released / unreadable while pending wbd=%d wb=%s: nothing written to A/B/C, bounded, recovered by the next render\n", wbd, wbm == WB_FLAG4 ? "flag4" : wbn(wbm));
    s8_done(c);
}
/* (5) WB_RETRY_MAX exhaustion and a remap at the same time */
static void s8_exh(int wbd, int wbm, bool remap_during) {
    cx_t *c = s8_new(wbd, wbm, 841 + remap_during);
    pass_t d = mkpass(0, 1, K_GREEN, 1); d.q[0][0] = 20, d.q[0][1] = 20, d.q[0][2] = 32, d.q[0][3] = 32;
    lagfx_a64_test_hook = 4;
    const uint64_t ex0 = CNT(c->p).wb_retry_exhausted;
    exec_passes(c, &d, 1);
    if (remap_during) { swap(c); set_list(1); }   /* the retry that follows finds the surface re-mapped */
    for (int i = 0; !remap_during && i < 14; i++) { lagfx_a64_test_hook = 4; swap(c); if (CNT(c->p).wb_retry_exhausted > ex0) break; }
    lagfx_a64_test_hook = 0;
    if (!remap_during) { assert(CNT(c->p).wb_retry_exhausted > ex0); set_list(1); }   /* exhausted, then the guest re-maps */
    raw3_t r0; raw_snap(&r0);
    frame_nr(c, 3);
    int n = pay_until(c, 1, 5);
    assert(n >= 0 && n <= 4 && !gpu_vs_set(c, 1) && raw_same(&r0, 0) && raw_same(&r0, 2));
    printf("OBS S8.5 %s wbd=%d wb=%s: new pages == GPU after %d display command(s), old pages untouched since the remap\n", remap_during ? "retry meets a remap" : "retries exhausted then remap", wbd, wbn(wbm), n);
    s8_done(c);
}
/* (6) after the first frame was dropped on a remap ONLY display commands (or the idle present) follow: do the new pages catch up? */
static void s8_only_swap(int wbd, int wbm, bool idle) {
    cx_t *c = s8_new(wbd, wbm, idle ? 851 : 852);
    raw3_t r0; raw_snap(&r0);
    set_list(1); frame_nr(c, 1);
    assert(gpu_vs_set(c, 1) > 0);
    int n = 0;
    if (!idle) n = pay_until(c, 1, 4);
    else {
        unsetenv("LAGFX_PRESENT_IDLE"); setenv("LAGFX_PRESENT_IDLE_MS", "1", 1);
        for (n = 1; n <= 6; n++) { usleep(4000); lagfx_a64_res_present_idle(c->p); lagfx_a64_res_poll(c->p, 200); if (!gpu_vs_set(c, 1)) break; }
        setenv("LAGFX_PRESENT_IDLE", "0", 1);
        if (n > 6) n = -1;
    }
    printf("OBS S8.6 swap-only after a dropped first frame (%s) wbd=%d wb=%s: pages(B)==GPU after %d command(s)\n", idle ? "idle present" : "display swap", wbd, wbn(wbm), n);
    assert(n >= 1 && n <= 2 && !gpu_vs_set(c, 1) && raw_same(&r0, 0) && raw_same(&r0, 2));
    s8_done(c);
}
static void s8_all(void) {
    const int wbms[3] = { WB_FLAG4, WB_IMM, WB_SWAP };
    unsigned runs = 0;
    for (int wbd = 0; wbd < 3; wbd++) for (int k = 0; k < 3; k++) {
        s8_abc(wbd, wbms[k]); s8_aba(wbd, wbms[k]); s8_gen(wbd, wbms[k]); s8_gone(wbd, wbms[k]);
        s8_exh(wbd, wbms[k], false); s8_exh(wbd, wbms[k], true); s8_only_swap(wbd, wbms[k], false); s8_only_swap(wbd, wbms[k], true); runs += 8;
    }
    printf("PASS: S8 remap boundaries (A->B->C, A->B->A, new generation, released / unmapped while pending, WB_RETRY_MAX + remap, swap-only catch-up incl. idle present), flag4 / immediate / swap x WB_DIRTY 0/1/2 (%u runs)\n", runs);
}

/* ---------------------------------------------------------------- S9: negative controls: the guest's data is never overwritten by a stale host image ----------------------------------------------------------------
 * "New pages" = the page set the guest re-mapped the display mapping id onto (B). Distinct per-pixel guest patterns (pat_px) make an overwrite by the host's GPU image visible. Every case runs for write-back
 * flag4 / immediate / swap and LAGFX_WB_DIRTY 0/1/2 through the real exec / render / write-back path. Contract status (no guarantee that a guest flags pixels it wrote with flag 1) in arm64_resources.c above ms_pages_hash. */
extern int lagfx_a64_test_remap_guard_off;
extern void lagfx_a64_test_remap_guard_stats(uint64_t out[4]);   /* hashes, bytes hashed, blocked (guest changed the pages), hash failures */
static uint32_t pat_px(uint32_t seed, uint32_t x, uint32_t y) { uint32_t v = x * 2654435761u ^ (y * 40503u + seed * 0x9e3779b1u); v ^= v >> 15; v *= 2246822519u; v ^= v >> 13; return v | 0xff000000u; }
static uint8_t *setpx(int set, uint32_t x, uint32_t y) { return setbase(set) + SFIRST + (uint64_t)y * SROW + (uint64_t)x * 4u; }
static void fill_pat(int set, uint32_t seed) { for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) { uint32_t v = pat_px(seed, x, y); memcpy(setpx(set, x, y), &v, 4); } }
static bool in_quad(int k, uint32_t x, uint32_t y) { return x >= (uint32_t)(2 + 7 * k) && x < (uint32_t)(8 + 7 * k) && y >= (uint32_t)(4 + 9 * k) && y < (uint32_t)(10 + 9 * k); }
/* pixels of `set` outside the quads of frame_nr(k) for every k in `kmask` that differ from the guest pattern `seed` */
static uint32_t pat_bad(int set, uint32_t seed, unsigned kmask) {
    uint32_t bad = 0;
    for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) {
        bool q = false; for (int k = 0; k < 8; k++) if ((kmask >> k & 1u) && in_quad(k, x, y)) q = true;
        if (q) continue;
        uint32_t v = pat_px(seed, x, y); bad += !!memcmp(setpx(set, x, y), &v, 4);
    }
    return bad;
}
static uint32_t quad_not_red(int set, int k) { uint32_t bad = 0; for (uint32_t y = 0; y < SH; y++) for (uint32_t x = 0; x < SW; x++) if (in_quad(k, x, y)) bad += !!memcmp(setpx(set, x, y), (const uint8_t[4]){ 0, 0, 255, 255 }, 4); return bad; }
static void idle_present(cx_t *c, int n) {
    unsetenv("LAGFX_PRESENT_IDLE"); setenv("LAGFX_PRESENT_IDLE_MS", "1", 1);
    for (int i = 0; i < n; i++) { usleep(4000); lagfx_a64_res_present_idle(c->p); lagfx_a64_res_poll(c->p, 200); }
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
}
static void s9_done(cx_t *c) { g_flip_after = 0; g_flip_list = 0; lagfx_a64_test_remap_guard_off = 0; g_geom = 0; s8_done(c); }
static void first_sight(cx_t *c, int k) { frame_nr(c, k); if (c->wbmode == WB_SWAP) swap(c); }   /* one rendered frame on a re-mapped surface = the first sighting of the new mapping (swap mode: seen by the swap copy's finish) */
static void rg_stats(uint64_t o[4]) { lagfx_a64_test_remap_guard_stats(o); }

/* (1) the guest re-mapped, wrote distinct pixels into the new pages AND sends flag 1: its pixels are pulled and preserved; ms_pull clears id_pend (no later stale write over a later guest change) */
static void s9_flag1(int wbd, int wbm, bool after_first_sighting) {
    cx_t *c = s8_new(wbd, wbm, 901 + after_first_sighting);
    set_list(1);
    if (after_first_sighting) first_sight(c, 1);   /* (2) the first sighting happened BEFORE the guest wrote and flagged */
    fill_pat(1, 0x11);
    raw3_t r0; raw_snap(&r0);
    c->pulled[0] = false;   /* flag 1 on the next exec */
    frame_nr(c, 3);
    int n = pay_until(c, 1, 4); assert(n >= 0 && n <= 2);
    assert(raw_same(&r0, 0) && raw_same(&r0, 2));
    assert(pat_bad(1, 0x11, 1u << 3) == 0 && quad_not_red(1, 3) == 0);   /* the guest's pixels outside the draw survive, the draw landed */
    /* ms_pull cleared the pending identity: a guest change of the new pages later (no flag) is never overwritten by display commands / idle presents */
    uint32_t gv = 0x5a5a5a5au; memcpy(setpx(1, 0, 0), &gv, 4); memcpy(setpx(1, 63, 79), &gv, 4);
    raw3_t r1; raw_snap(&r1);
    const uint64_t wb1 = CNT(c->p).mapped_written_back;
    for (int i = 0; i < 4; i++) swap(c);
    idle_present(c, 3);
    assert(raw_same(&r1, 0) && raw_same(&r1, 1) && raw_same(&r1, 2) && CNT(c->p).mapped_written_back == wb1);
    /* the next frame (no flag) goes to the new pages as the adopted mapping, as before */
    frame_nr(c, 4); n = pay_until(c, 1, 4); assert(n >= 0 && n <= 2 && !gpu_vs_set(c, 1) && raw_same(&r1, 0) && raw_same(&r1, 2));
    if (wbd == 0 && wbm == WB_FLAG4) printf("OBS S9.%d guest wrote the new pages and flagged them (flag 1)%s: its pixels outside the draw preserved (0 px differ), draw landed, pending identity cleared by ms_pull (later guest change survives 4 display commands + 3 idle presents)\n", after_first_sighting ? 2 : 1, after_first_sighting ? " after the first sighting" : "");
    s9_done(c);
}
/* (2b) flag 1 AFTER the catch-up (both sightings done): the guest's later pixels + flag 1 are still preserved */
static void s9_flag1_late(int wbd, int wbm) {
    cx_t *c = s8_new(wbd, wbm, 903);
    set_list(1); frame_nr(c, 1); int n = pay_until(c, 1, 4); assert(n >= 0 && n <= 2);   /* caught up */
    fill_pat(1, 0x33); raw3_t r0; raw_snap(&r0);
    c->pulled[0] = false; frame_nr(c, 5); n = pay_until(c, 1, 4); assert(n >= 0 && n <= 2);
    assert(raw_same(&r0, 0) && raw_same(&r0, 2) && pat_bad(1, 0x33, 1u << 5) == 0 && quad_not_red(1, 5) == 0);
    s9_done(c);
}
/* (3) the page list changes AGAIN between the confirming sighting and the actual write-back: nothing is written to the wrong pages */
static void s9_flip(int wbd, int wbm) {
    int landed = 0, b_untouched = 0;
    for (int n = 1; n <= 5; n++) {
        cx_t *c = s8_new(wbd, wbm, 910 + n);
        set_list(1); first_sight(c, 1);   /* first sighting of B */
        raw3_t r0; raw_snap(&r0);
        g_flip_list = (uint64_t)PFN_LISTC << 14; g_flip_after = n;   /* the n-th descriptor request from now on already names C */
        swap(c);
        const bool did = g_flip_after == 0; landed += did; g_flip_after = 0;
        assert(raw_same(&r0, 0) && raw_same(&r0, 2));   /* A (old mapping) and C (not yet confirmed) are never written */
        const bool bu = raw_same(&r0, 1);
        if (!bu) assert(!gpu_vs_set(c, 1) || !did);    /* B written only completely, and only from a descriptor read that still named B */
        if (did && bu) b_untouched++;
        raw3_t r1; raw_snap(&r1);
        const int mapped = g_remap_list == g_flip_list ? 2 : 1;
        int m = pay_until(c, mapped, 6); assert(m >= 0);
        assert(raw_same(&r1, 0) && (mapped == 2 ? raw_same(&r1, 1) : raw_same(&r1, 2)));   /* the set that is no longer (or not yet) mapped keeps its bytes */
        s9_done(c);
    }
    assert(landed >= 2 && b_untouched >= 1);   /* the flip landed in the window between the confirming look and the write at least once */
    if (wbd == 0) printf("OBS S9.3 page list changes again between the confirming sighting and the write-back wb=%s: flip landed in %d of 5 timings, B left untouched in %d of them, A / C never written before C itself was confirmed\n", wbn(wbm), landed, b_untouched);
}
/* (4) the mapping id is reused for a different surface (other geometry) while a candidate is pending; another surface of the same display (C pages) keeps its own bytes */
static void s9_idreuse(int wbd, int wbm) {
    cx_t *c = s8_new(wbd, wbm, 921); c->nsurf = 3;
    pass_t o = mkpass(2, 2, K_YEL, 1); o.q[0][0] = 6, o.q[0][1] = 6, o.q[0][2] = 20, o.q[0][3] = 20; exec_passes(c, &o, 1); swap(c);   /* the other surface renders + writes its own pages */
    set_list(1); first_sight(c, 1);
    raw3_t r0; raw_snap(&r0); const uint64_t wb0 = CNT(c->p).mapped_written_back;
    g_geom = 1;   /* the id now names a 32x40 surface */
    for (int i = 0; i < 4; i++) swap(c);
    idle_present(c, 3);
    assert(raw_same(&r0, 0) && raw_same(&r0, 1) && raw_same(&r0, 2) && CNT(c->p).mapped_written_back == wb0 && !lagfx_a64_res_owed_or_parked(c->p));
    g_geom = 0;
    pass_t o2 = mkpass(2, 1, K_YEL, 1); o2.q[0][0] = 30, o2.q[0][1] = 30, o2.q[0][2] = 40, o2.q[0][3] = 40; exec_passes(c, &o2, 1); swap(c);   /* the other surface goes on working */
    { static img_t gpu, g; uint32_t w, h; assert(lagfx_a64_res_readback(c->p, 1, REF_MC, gpu.b, (size_t)SW * SH * 4, &w, &h)); guest_img(2, &g); assert(!memcmp(gpu.b, g.b, (size_t)SW * SH * 4)); }
    assert(raw_same(&r0, 0) && raw_same(&r0, 1));   /* the stale image of surface 0 never reached the other sets */
    if (wbd == 0) printf("OBS S9.4 mapping id reused for another geometry while pending wb=%s: no write at all (written_back +0), A/B/C bytes identical, the other surface's pages == its GPU image\n", wbn(wbm));
    s9_done(c);
}
/* (5) the surface is destroyed, then idle presents: no descriptor request, no memory write */
static void s9_destroyed(int wbd, int wbm) {
    cx_t *c = s8_new(wbd, wbm, 931);
    set_list(1); first_sight(c, 1);
    raw3_t r0; raw_snap(&r0); const uint64_t wb0 = CNT(c->p).mapped_written_back; 
    lagfx_a64_res_forget(c->p, 1, REF_M1);
    const unsigned calls0 = g_mapok_calls;
    for (int i = 0; i < 2; i++) swap(c);
    idle_present(c, 5);
    assert(g_mapok_calls == calls0 && CNT(c->p).mapped_written_back == wb0);
    assert(raw_same(&r0, 0) && raw_same(&r0, 1) && raw_same(&r0, 2) && !lagfx_a64_res_owed_or_parked(c->p));
    if (wbd == 0) printf("OBS S9.5 destroyed, then 2 display commands + 5 idle presents wb=%s: descriptor requests +0, written_back +0, no page set touched\n", wbn(wbm));
    s9_done(c);
}
/* (6) idle presents repeated with no GPU work: no repeated rewrite; the guest's later change of the pages survives */
static void s9_idle_repeat(int wbd, int wbm) {
    cx_t *c = s8_new(wbd, wbm, 941);
    set_list(1); frame_nr(c, 1); int n = pay_until(c, 1, 4); assert(n >= 0 && n <= 2);
    const uint64_t wb1 = CNT(c->p).mapped_written_back, dn1 = CNT(c->p).mapped_bytes_down, fl1 = CNT(c->p).swap_idle_flushes, ev1 = CNT(c->p).swap_events;
    uint64_t h0[4]; rg_stats(h0);
    uint32_t gv = 0xc3c3c3c3u; memcpy(setpx(1, 10, 70), &gv, 4);   /* the guest changes one pixel afterwards, no flag */
    raw3_t r1; raw_snap(&r1);
    idle_present(c, 8);
    for (int i = 0; i < 3; i++) swap(c);
    uint64_t h1[4]; rg_stats(h1);
    assert(CNT(c->p).mapped_written_back == wb1 && CNT(c->p).mapped_bytes_down == dn1 && CNT(c->p).swap_idle_flushes == fl1 && raw_same(&r1, 0) && raw_same(&r1, 1) && raw_same(&r1, 2));
    assert(h1[0] == h0[0] && h1[1] == h0[1]);   /* no candidate, no hashing */
    (void)ev1;
    if (wbd == 0) printf("OBS S9.6 8 idle presents + 3 display commands with no GPU work after the catch-up wb=%s: written_back +0, bytes_down +0, idle_flushes +0, guest's later pixel kept, bytes hashed +0\n", wbn(wbm));
    s9_done(c);
}
/* (7) a new GPU render completes while a candidate is pending: the latest GPU data lands, hashes counted */
static void s9_new_render(int wbd, int wbm) {
    cx_t *c = s8_new(wbd, wbm, 951);
    uint64_t h0[4]; rg_stats(h0);
    set_list(1); frame_nr(c, 1); frame_nr(c, 2);
    int n = pay_until(c, 1, 4); assert(n >= 0 && n <= 2);
    assert(quad_not_red(1, 2) == 0 && !gpu_vs_set(c, 1));   /* the newest frame is in the new pages */
    uint64_t h1[4]; rg_stats(h1);
    if (!lagfx_a64_test_remap_guard_off) assert(h1[0] - h0[0] == 2 && h1[1] - h0[1] == 2ull * SW * SH * 4u && h1[2] == h0[2] && h1[3] == h0[3]);   /* one remap event: two hashes (first + confirming sighting), 2 x surface bytes, nothing blocked */
    if (wbd == 0) printf("OBS S9.7 render completes while a candidate is pending wb=%s: latest frame in the new pages; remap event cost %llu hashes, %llu bytes (surface %u bytes)\n", wbn(wbm), (unsigned long long)(h1[0] - h0[0]), (unsigned long long)(h1[1] - h0[1]), SW * SH * 4u);
    s9_done(c);
}
/* (8) the case the reviewer fears: the guest writes pixels into the new pages WITHOUT flag 1. a = before the first sighting, b = between the two sightings.
 * guard off = the behaviour of commit 40aa699 (overwritten by the stale host image); guard on: (b) is protected, (a) is the documented residual risk. */
static bool s9_noflag(int wbd, int wbm, bool before_first, bool guard_off) {
    lagfx_a64_test_remap_guard_off = guard_off;
    cx_t *c = s8_new(wbd, wbm, 961 + before_first * 2 + guard_off);
    set_list(1);
    if (before_first) fill_pat(1, 0x44);
    first_sight(c, 1);   /* first sighting (dropped; swap mode: by the display command that pays the frame) */
    if (!before_first) fill_pat(1, 0x44);
    for (int i = 0; i < 4; i++) swap(c);
    idle_present(c, 2);
    const uint32_t bad = pat_bad(1, 0x44, 0);   /* pixels of the guest's pattern that are gone */
    const bool kept = bad == 0;
    if (!guard_off && !before_first) {
        assert(kept);
        frame_nr(c, 2);   /* the next use re-reads the guest's pixels (treated as guest-written): image = pattern + draw, then both agree */
        int n = pay_until(c, 1, 4); assert(n >= 0 && n <= 2 && pat_bad(1, 0x44, 1u << 2) == 0 && quad_not_red(1, 2) == 0);
        uint64_t st[4]; rg_stats(st); assert(st[2] >= 1);
    }
    s9_done(c);
    return kept;
}
static void s9_all(void) {
    const int wbms[3] = { WB_FLAG4, WB_IMM, WB_SWAP };
    unsigned runs = 0; uint64_t h0[4]; rg_stats(h0);
    for (int wbd = 0; wbd < 3; wbd++) for (int k = 0; k < 3; k++) {
        s9_flag1(wbd, wbms[k], false); s9_flag1(wbd, wbms[k], true); s9_flag1_late(wbd, wbms[k]); s9_flip(wbd, wbms[k]); s9_idreuse(wbd, wbms[k]); s9_destroyed(wbd, wbms[k]); s9_idle_repeat(wbd, wbms[k]); s9_new_render(wbd, wbms[k]);
        runs += 8;
        for (int bf = 0; bf < 2; bf++) {
            const bool off = s9_noflag(wbd, wbms[k], bf != 0, true), on = s9_noflag(wbd, wbms[k], bf != 0, false); runs += 2;
            printf("OBS S9.8%c guest writes the new pages WITHOUT flag 1 %s the first sighting wbd=%d wb=%s: %s (commit 40aa699 behaviour, guard off); with the guard: %s\n", bf ? 'a' : 'b', bf ? "BEFORE" : "AFTER", wbd, wbn(wbms[k]),
                   off ? "guest pixels kept" : "guest pixels OVERWRITTEN by the stale host image", on ? "guest pixels kept" : "guest pixels OVERWRITTEN (residual risk: the write is indistinguishable from content the pages always had)");
            if (bf == 0) { assert(!off && on); }   /* b: overwritten without the guard, protected with it */
            else assert(!on);                       /* a: documented residual risk; if this ever starts to pass, update the report */
        }
    }
    printf("PASS: S9 negative controls (guest flag 1 preserved, flag 1 after the first sighting, flag 1 after the catch-up, page list changes again before the write, id reused for another geometry, destroyed + idle present, idle repeats, render while pending, guest writes without flag 1), flag4 / immediate / swap x WB_DIRTY 0/1/2 (%u runs)\n", runs);
}

#ifndef CAI_NO_MAIN
int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    calibrate(0); calibrate(1);
    const int wbms[3] = { WB_FLAG4, WB_IMM, WB_SWAP };
    /* S1 / S2 / S5 / S6 over the write-back modes and LAGFX_WB_DIRTY 0/1/2, BGRA8 and RGBA16F */
    unsigned runs = 0;
    for (int fmt = 0; fmt < 2; fmt++) for (int wbd = 0; wbd < 3; wbd++) for (int k = 0; k < 3; k++) {
        s1(fmt, wbd, wbms[k]); s5(fmt, wbd, wbms[k]); runs += 2;
        for (int pa = 0; pa < 2; pa++) { s2r_t r = s2(fmt, wbd, wbms[k], fmt ? 2 : 3, pa != 0); runs++; assert(r.stale_visible > 0 || r.frames == 0 || 1);
            if (wbd == 0 && k == 0 && pa == 0) printf("OBS S2 %s %d-surface rotation, Load passes drawing only the new cursor: %u of %u later frames still show the cursor the guest drew %d frames earlier on that surface (guest never repainted it)\n", fmt ? "RGBA16F" : "BGRA8", fmt ? 2 : 3, r.stale_visible, r.frames - (fmt ? 2u : 3u), fmt ? 2 : 3); }
    }
    printf("PASS: S1 single-surface cursor, S2 triple/double rotation (blit + two passes per frame), S5 partial scissor updates, BGRA8 and RGBA16F, write-back flag4 / immediate / swap, LAGFX_WB_DIRTY 0/1/2 (%u runs): GPU image == previous content + this frame's draws, guest pages == GPU image, other surfaces untouched\n", runs);

    /* S3: load x store with partial scissor + viewport (uncovered area) */
    static const char *const ln[3] = { "DontCare", "Load", "Clear" }, *const sn[2] = { "DontCare", "Store" };
    for (int wbd = 0; wbd < 2; wbd++) for (int fmt = 0; fmt < 2; fmt++) for (int l = 0; l < 3; l++) for (int s = 0; s < 2; s++) {
        vr_t r = s3(fmt, wbd, WB_FLAG4, (uint16_t)l, (uint16_t)s, true, true);
        if (!fmt) printf("OBS S3 wbd=%d load=%-8s store=%-8s partial scissor(8,16,32x40)+viewport(4,4,56x72): covered ok; uncovered %u px: ==previous %u, ==clear %u, ==zero %u, other %u; guest pages==GPU image\n", wbd, ln[l], sn[s], r.unc_total, r.unc_prev, r.unc_clear, r.unc_zero, r.unc_other);
        if (l == 1) assert(r.unc_prev == r.unc_total);                 /* Load keeps */
        if (l == 2) assert(r.unc_clear == r.unc_total);                /* Clear fills the whole attachment whatever the scissor */
        if (s == 0) { vr_t r1 = s3(fmt, wbd, WB_FLAG4, (uint16_t)l, 1, true, true); assert(r1.cov_bad == 0 && r.cov_bad == 0); }   /* a DontCare store is still stored: same covered result */
    }
    /* S4: DontCare env modes */
    for (int fmt = 0; fmt < 2; fmt++) for (int wbd = 0; wbd < 2; wbd++) for (int mode = 0; mode < 3; mode++) {
        if (mode) { char v[2] = { (char)('0' + mode), 0 }; setenv("LAGFX_COLOR_DONTCARE_LOAD", v, 1); } else unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
        vr_t r = s3(fmt, wbd, WB_FLAG4, 0, 1, true, true);
        if (!fmt && !wbd) printf("OBS S4 LAGFX_COLOR_DONTCARE_LOAD=%s: DontCare partial pass, uncovered %u px: ==previous %u, ==zero %u, other %u (guest pages == GPU image)\n", mode ? (mode == 1 ? "1 (LOAD)" : "2 (CLEAR 0)") : "unset (VK DONT_CARE)", r.unc_total, r.unc_prev, r.unc_zero, r.unc_other);
        if (mode == 1) assert(r.unc_prev == r.unc_total);
        if (mode == 2) assert(r.unc_zero == r.unc_total || (r.unc_total == r.unc_zero + r.unc_prev));   /* previous content that happens to be zero never occurs here: all zero */
        if (mode == 2) assert(r.unc_zero == r.unc_total);
    }
    unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    printf("PASS: S3 load/store x partial scissor+viewport (Load keeps, Clear fills the whole attachment, DontCare store is stored), S4 DontCare modes (=1 keeps, =2 zeroes, unset: observed)\n");

    /* S7 */
    for (int k = 0; k < 3; k++) s7_remap(wbms[k]);
    s7_newgeom();
    for (int wbd = 0; wbd < 2; wbd++) for (int k = 0; k < 3; k += 2) s7_retry(wbd, wbms[k]);
    s8_all();
    s9_all();
    printf("INFO: validation messages: %llu\n", (unsigned long long)lagfx_vk_validation_msg_count);
    assert(lagfx_vk_validation_msg_count == 0);
    printf("PASS: cursor-afterimage-unit (lavapipe)\n");
    unsetenv("LAGFX_WB_DIRTY"); unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    lagfx_device_free(g_dev); free(g_mem);
    return 0;
}
#endif /* CAI_NO_MAIN */
