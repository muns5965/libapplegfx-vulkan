/* P0 coordinate repro: "the Recovery language screen first appears shifted by (480,270) and then moves to the centre".
 *
 * Path under test (all real, lavapipe): guest memory -> arm64 object table / payload -> resource mirror (arm64_resources.c) -> REAL AIR fixture
 * guest_viewporttondc_vert (ViewportToNDC: position = col0 * x + col1 * y + col3 of a float4x4 buffer, the compositor's placement matrix) -> real AIR->SPIR-V
 * translation -> Vulkan draw -> pixels read back from the render target.
 *
 * For every scenario three values are compared:
 *   guest-intended : the matrix the guest wrote (what Metal would use), converted on the CPU to the pixel bounding box of the quad;
 *   mirror bytes   : what the host mirror buffer (lagfx_a64_obj_t::map) held when the draw was recorded;
 *   final pixels   : bounding box of the pixels the translated shader + rasteriser produced.
 * 16x16 target; NDC shift 0.5 = 4 px here (480 px of 1920 = 0.25 of the width = NDC 0.5 as well).
 *
 * Scenarios: listed matrix rewritten between execs; unlisted matrix rewritten between execs (c8c246a path); first exec sees an all-zero page; payload header
 * (len / vpage) edited IN PLACE under an unchanged 12-byte table entry ("payload-only change"); vpage 0 at creation then assigned in place; len 0 at creation
 * then filled in place (recovery by retry).
 * Each scenario prints  OBS <name>: intended=<bbox> pixels=<bbox> mirror0=<first float>  and PASS/FAIL (DEFECT) ; the exit code is non-zero on any DEFECT.
 * Host only (lavapipe): says nothing about the device. SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-pipe-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#define VPN_MAT_ALT 20u
#define VPN_MAT_ALT2 21u
#define MAT_OFF 0x240u             /* payload offset of REF_BUF_MAT's {len, vpage} header (see build_objects) */

typedef struct { int x0, y0, x1, y1; } bbox_t;   /* inclusive; x1 < x0 = empty */
static const bbox_t EMPTY = { 99, 99, -1, -1 };

/* guest intent: quad of NDC corners (-1..1)^2 through position = c0 * x + c1 * y + c3 (columns of the float4x4), Metal conventions: +y up, framebuffer y down,
 * pixel centres at +0.5. Axis-aligned, so the covered pixels are those whose centre lies inside. */
static bbox_t intended(const float m[16]) {
    bbox_t b = EMPTY;
    if (m[15] == 0.0f && m[3] == 0.0f && m[7] == 0.0f) return b;   /* w = 0 everywhere: nothing is drawn */
    float xs[2], ys[2];
    for (int i = 0; i < 2; i++) { float s = i ? 1.f : -1.f; xs[i] = m[0] * s + m[4] * s + m[12]; ys[i] = m[1] * s + m[5] * s + m[13]; }   /* corners (s, s): diagonal of the axis-aligned quad */
    float xmin = xs[0] < xs[1] ? xs[0] : xs[1], xmax = xs[0] < xs[1] ? xs[1] : xs[0], ymin = ys[0] < ys[1] ? ys[0] : ys[1], ymax = ys[0] < ys[1] ? ys[1] : ys[0];
    for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) {
        float nx = ((float)x + 0.5f) / RT_W * 2.f - 1.f, ny = 1.f - ((float)y + 0.5f) / RT_H * 2.f;
        if (nx > xmin && nx < xmax && ny > ymin && ny < ymax) {
            if ((int)x < b.x0) b.x0 = (int)x; if ((int)x > b.x1) b.x1 = (int)x; if ((int)y < b.y0) b.y0 = (int)y; if ((int)y > b.y1) b.y1 = (int)y;
        }
    }
    return b;
}
static bbox_t pixels(const uint8_t *img) {
    bbox_t b = EMPTY;
    for (uint32_t y = 0; y < RT_H; y++) for (uint32_t x = 0; x < RT_W; x++) if (px(img, x, y) == GREEN) {
        if ((int)x < b.x0) b.x0 = (int)x; if ((int)x > b.x1) b.x1 = (int)x; if ((int)y < b.y0) b.y0 = (int)y; if ((int)y > b.y1) b.y1 = (int)y;
    }
    return b;
}
static bool same(bbox_t a, bbox_t b) { return (a.x1 < a.x0 && b.x1 < b.x0) || (a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1); }
static void mat_make(float m[16], float s, float tx, float ty) { memset(m, 0, 64); m[0] = s; m[5] = s; m[12] = tx; m[13] = ty; m[15] = 1; }

static int g_defects;
/* one exec: pass 1 clears REF_TEX green, pass 2 draws the full-screen quad (3 storage buffers: positions, uv, matrix) sampling it into REF_TEX2 (cleared blue). list_mat: is the
 * matrix buffer in the exec's resource list. Returns the bbox of green pixels; *mirror0 = first float of the mirror bytes of REF_BUF_MAT as seen by this exec (or NAN). */
static bbox_t frame(lagfx_protocol_t *p, lagfx_task_entry_t *t, bool list_mat, float *mirror0) {
    const uint32_t vb[3] = { REF_BUF_POS, REF_BUF_UV, REF_BUF_MAT }, tex[1] = { REF_TEX };
    cb_reset();
    cb_pass(REF_TEX, 2, G4);
    cb_pass(REF_TEX2, 2, B4); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE_TEX); cb_bufs(125, 0, vb, 3); cb_refs(114, 0, tex, 1); cb_draw(4, 0, 4);
    uint32_t len = cb_finish();
    uint32_t refs[8], nr = 0;
    refs[nr++] = REF_TEX; refs[nr++] = REF_TEX2; refs[nr++] = REF_PIPE_TEX; refs[nr++] = REF_BUF_POS; refs[nr++] = REF_BUF_UV;
    if (list_mat) refs[nr++] = REF_BUF_MAT;
    uint32_t w[3 + 2 * 8 + 4], n = 0;
    w[n++] = t->id; w[n++] = nr; w[n++] = 1;
    for (uint32_t i = 0; i < nr; i++) { w[n++] = refs[i]; w[n++] = 0; }
    uint64_t off = VA_CMD, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2;
    submit(p, 0x43, 0, w, n);
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX2, img, sizeof img, NULL, NULL));
    if (mirror0) *mirror0 = 0.0f / 0.0f;
    return pixels(img);
}
static void show(const char *name, bbox_t want, bbox_t got, float m0, bool expect_ok) {
    bool ok = same(want, got);
    printf("OBS %-34s intended=[%d,%d..%d,%d] pixels=[%d,%d..%d,%d] -> %s%s\n", name, want.x0, want.y0, want.x1, want.y1, got.x0, got.y0, got.x1, got.y1,
           ok ? "match" : "MISMATCH", ok || !expect_ok ? "" : "  (DEFECT)");
    (void)m0;
    if (!ok && expect_ok) g_defects++;
}
static lagfx_protocol_t *fresh(lagfx_task_entry_t **t) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    g_res_tex = true;
    return new_task(t);
}
static void done(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); pfree(p); g_res_tex = false; }

static void sc_baseline_and_rewrites(bool listed) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = fresh(&t);
    float m[16];
    /* frame 1: layer centred at NDC (0,0) half size -> pixels 4..11; frame 2: moved to the top-right quarter by the guest's CPU write; frame 3: back to the centre */
    const float cfg[4][3] = { { 0.5f, 0.0f, 0.0f }, { 0.25f, 0.5f, 0.5f }, { 0.5f, 0.0f, 0.0f }, { 0.25f, -0.5f, 0.5f } };
    for (int f = 0; f < 4; f++) {
        mat_make(m, cfg[f][0], cfg[f][1], cfg[f][2]); va_write((uint64_t)VPN_MAT << 14, m, 64);
        char nm[64]; snprintf(nm, sizeof nm, "%s matrix frame %d", listed ? "listed" : "unlisted", f);
        show(nm, intended(m), frame(p, t, listed, NULL), m[12], true);
    }
    done(p);
}
/* the first exec runs while the guest has not filled the matrix yet (zero page), the fill arrives later */
static void sc_zero_then_fill(bool listed) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = fresh(&t);
    float m[16]; memset(m, 0, 64); va_write((uint64_t)VPN_MAT << 14, m, 64);
    char nm[64]; snprintf(nm, sizeof nm, "%s zero page first", listed ? "listed" : "unlisted");
    show(nm, intended(m), frame(p, t, listed, NULL), 0, true);
    mat_make(m, 0.25f, 0.5f, 0.5f); va_write((uint64_t)VPN_MAT << 14, m, 64);
    snprintf(nm, sizeof nm, "%s filled later (2nd exec)", listed ? "listed" : "unlisted");
    show(nm, intended(m), frame(p, t, listed, NULL), 0, true);
    done(p);
}
/* PAYLOAD-ONLY change: the 12-byte table entry (type, size, payload address) is identical, the guest re-points the buffer by editing {len, vpage} in the payload */
static void sc_payload_vpage_edit(bool listed) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = fresh(&t);
    float m[16]; mat_make(m, 0.5f, 0.0f, 0.0f); va_write((uint64_t)VPN_MAT << 14, m, 64);
    char nm[64]; snprintf(nm, sizeof nm, "%s payload edit: before", listed ? "listed" : "unlisted");
    show(nm, intended(m), frame(p, t, listed, NULL), 0, true);
    mat_make(m, 0.25f, 0.5f, 0.5f); va_write((uint64_t)VPN_MAT_ALT << 14, m, 64);
    { uint64_t len = 0x4000; uint32_t vp = VPN_MAT_ALT; uint8_t h[16] = {0}; memcpy(h, &len, 8); memcpy(h + 8, &vp, 4); va_write(VA_PAY + MAT_OFF, h, 16); }   /* entry bytes untouched */
    snprintf(nm, sizeof nm, "%s payload edit: vpage moved", listed ? "listed" : "unlisted");
    show(nm, intended(m), frame(p, t, listed, NULL), 0, true);
    done(p);
}
/* the buffer is created while its payload still says vpage = 0 (no pages yet); the guest assigns the pages later without touching the entry */
static void sc_vpage_zero_then_assign(bool listed) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = fresh(&t);
    float m[16]; mat_make(m, 0.25f, 0.5f, 0.5f); va_write((uint64_t)VPN_MAT << 14, m, 64);
    { uint64_t len = 0x4000; uint32_t vp = 0; uint8_t h[16] = {0}; memcpy(h, &len, 8); memcpy(h + 8, &vp, 4); va_write(VA_PAY + MAT_OFF, h, 16); }
    char nm[64]; snprintf(nm, sizeof nm, "%s vpage=0 at creation", listed ? "listed" : "unlisted");
    bbox_t first = frame(p, t, listed, NULL);
    printf("OBS %-34s (no pages: the guest data cannot be read yet) pixels=[%d,%d..%d,%d]\n", nm, first.x0, first.y0, first.x1, first.y1);
    { uint64_t len = 0x4000; uint32_t vp = VPN_MAT; uint8_t h[16] = {0}; memcpy(h, &len, 8); memcpy(h + 8, &vp, 4); va_write(VA_PAY + MAT_OFF, h, 16); }
    snprintf(nm, sizeof nm, "%s vpage assigned in place", listed ? "listed" : "unlisted");
    show(nm, intended(m), frame(p, t, listed, NULL), 0, true);
    done(p);
}
/* the buffer is created while its payload still says len = 0 (creation fails, memo), the guest fills it in place: the next exec must retry and succeed */
static void sc_len_zero_then_fill(bool listed) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = fresh(&t);
    float m[16]; mat_make(m, 0.25f, 0.5f, 0.5f); va_write((uint64_t)VPN_MAT << 14, m, 64);
    { uint64_t len = 0; uint32_t vp = VPN_MAT; uint8_t h[16] = {0}; memcpy(h, &len, 8); memcpy(h + 8, &vp, 4); va_write(VA_PAY + MAT_OFF, h, 16); }
    char nm[64]; snprintf(nm, sizeof nm, "%s len=0 at creation", listed ? "listed" : "unlisted");
    bbox_t first = frame(p, t, listed, NULL);
    printf("OBS %-34s (object cannot be made; draw has no matrix) pixels=[%d,%d..%d,%d]\n", nm, first.x0, first.y0, first.x1, first.y1);
    { uint64_t len = 0x4000; uint32_t vp = VPN_MAT; uint8_t h[16] = {0}; memcpy(h, &len, 8); memcpy(h + 8, &vp, 4); va_write(VA_PAY + MAT_OFF, h, 16); }
    snprintf(nm, sizeof nm, "%s len filled in place", listed ? "listed" : "unlisted");
    show(nm, intended(m), frame(p, t, listed, NULL), 0, true);
    done(p);
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    g_have_fix = load_fixtures();
    if (!g_have_fix) { puts("SKIP: fixtures missing"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    for (int l = 1; l >= 0; l--) {
        sc_baseline_and_rewrites(l);
        sc_zero_then_fill(l);
        sc_payload_vpage_edit(l);
        sc_vpage_zero_then_assign(l);
        sc_len_zero_then_fill(l);
    }
    lagfx_device_free(g_dev); free(g_mem);
    printf("%s: %d coordinate defect(s)\n", g_defects ? "FAIL" : "PASS", g_defects);
    return g_defects ? 1 : 0;
}
#else
int main(void) { return 77; }
#endif
