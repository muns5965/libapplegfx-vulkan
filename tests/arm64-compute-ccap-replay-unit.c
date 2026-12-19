/* REPLAY of two recorded compute dispatches of a real device run (compute capture LAGFX_ARM64_DUMP_COMPUTE=vtmts: index.txt + ccap_<hash>.bin + lib_<hash>.bin) on lavapipe through the
 * ARM64 compute segment executor, with the harness of arm64-compute-vtmts-margin-unit.c (fake guest memory enlarged to 64 MiB for the 512x512 / 3840x2160 surfaces).
 * Diagnostic replay, NOT a Metal oracle and NOT device evidence: the device's own output is the capture's `post` snapshot; this test only reports how a host run of the CURRENT code differs from it.
 * Needs LAGFX_REPLAY_CCAP_DIR=<capture dir> (e.g. the S26 run 20261217-025725-013: dispatch 8 = '422f' (Metal 541) source -> BGRA8 mapping 9 through the 4:1 view,
 * dispatch 9 = that mapping read as Metal fmt 53 -> 3840x2160 mapping 2); without it the test is skipped (77). LAGFX_REPLAY_DISP="8,9" picks the dispatch ids (default 8,9). LAGFX_REPLAY_INTLIB=<metallib> adds replays B-int / C-int of the second dispatch with that library (the integer kernel fixture tests/fixtures/real_vtmts_intread_s26.metallib).
 * What is printed per replay: the kernel the capture names (lib / spv hash, from the cap_cdisp line), executor counters (dispatches, skip_tex), the library bytes actually fed (hash check against
 * the capture's lib_hash is by file name only), and a word comparison of the destination against the capture's post snapshot (equal words, max byte difference, number of 0xFF00FF00 words,
 * bounding box of those words). Setup facts that DIFFER from the device run (printed as NOTE): descriptor alloc = row * h (the device descriptor said more), page contents outside the captured
 * rows of a 3840x2160 destination are zero (not captured), the sampler table object is rebuilt from the cap_csamp line.
 * SPDX-License-Identifier: MIT */
#undef NDEBUG
#define MEM_SIZE (64u << 20)
#define main replay_margin_unused
#include "arm64-compute-vtmts-margin-unit.c"
#undef main
#ifdef LAGFX_HAVE_VULKAN
#include "protocol/arm64_capture.h"
#include <unistd.h>
#include <fcntl.h>
#include <math.h>

extern void (*lagfx_vk_validation_hook)(const char *msg);
static char g_vmsg[400]; static int g_nvmsg;
static void vhook(const char *m) { if (!g_nvmsg++) snprintf(g_vmsg, sizeof g_vmsg, "%s", m); }
static const lagfx_cap_csnap_t *find_snap(const lagfx_cap_t *c, uint32_t disp, uint32_t binding, const char *when, const char *scope, int nth) {
    int k = 0;
    for (size_t i = 0; i < c->ncsnaps; i++) {
        const lagfx_cap_csnap_t *s = &c->csnaps[i];
        if (s->disp == disp && s->binding == binding && !strcmp(s->when, when) && !strcmp(s->scope, scope) && !strcmp(s->status, "ok")) { if (k++ == nth) return s; }
    }
    return NULL;
}
static uint8_t *snap_bytes(const lagfx_cap_t *c, const lagfx_cap_csnap_t *s, size_t *n) { return s ? lagfx_cap_read_file(c, s->file, n) : NULL; }

/* Hooks and results of the investigation of the dispatch-9 mismatch (all test-side; nothing here touches the product):
 * g_xform != NULL: every word of the source surface is replaced by g_xform(word, x, y) after it was filled (from the pre snapshot) - to feed the kernel other inputs than the captured ones.
 * g_rect: the 256 x 512 words of the destination at x 3584..3839, y 0..511 as the replay produced them (only for a 3840-wide destination); g_last: what the executor did with the dispatch. */
static uint32_t (*g_xform)(uint32_t w, uint32_t x, uint32_t y);
static uint32_t g_rect[512][256];
static struct { int valid; uint64_t dispatches, skip_tex, valmsg; uint32_t dev_words, dev_equal, ours_ff00ff00, ours_changed; } g_last;
typedef struct {
    uint32_t words, equal_words, max_bd, ff00ff00_ours, ff00ff00_dev, changed_ours, changed_dev;
    int bx0, by0, bx1, by1, dx0, dy0, dx1, dy1;   /* bounding boxes (pixel x, row y) of the 0xFF00FF00 words: ours / device */
    uint32_t ov[4], on[4], dv[4], dn[4]; int no, nd;   /* the (up to 4) most seen distinct values among the words that CHANGED vs pre: ours / device (first come, first kept) */
} cmp_t;
static void tally(uint32_t *v, uint32_t *n, int *k, uint32_t w) { for (int i = 0; i < *k; i++) if (v[i] == w) { n[i]++; return; } if (*k < 4) { v[*k] = w; n[*k] = 1; (*k)++; } }
static void bbox_add(int *x0, int *y0, int *x1, int *y1, int x, int y) { if (*x0 < 0 || x < *x0) *x0 = x; if (*y0 < 0 || y < *y0) *y0 = y; if (x > *x1) *x1 = x; if (y > *y1) *y1 = y; }
/* ours / dev / pre: `rows` rows of `wpx` pixels at row stride `stride` bytes (ours) and wpx*4 (dev, pre: packed rows as the capture stores them); y0 = row number of the first row (for the box) */
static void compare_rows(const uint8_t *ours, size_t stride, const uint8_t *dev, const uint8_t *pre, uint32_t wpx, uint32_t rows, uint32_t y0, cmp_t *r) {
    memset(r, 0, sizeof *r); r->bx0 = r->by0 = r->dx0 = r->dy0 = -1; r->bx1 = r->by1 = r->dx1 = r->dy1 = -1;
    for (uint32_t y = 0; y < rows; y++) for (uint32_t x = 0; x < wpx; x++) {
        uint32_t o, d, p; memcpy(&o, ours + (size_t)y * stride + 4u * x, 4); memcpy(&d, dev + ((size_t)y * wpx + x) * 4u, 4); memcpy(&p, pre + ((size_t)y * wpx + x) * 4u, 4);
        r->words++; if (o == d) r->equal_words++;
        for (int b = 0; b < 4; b++) { int df = (int)((o >> (8 * b)) & 255) - (int)((d >> (8 * b)) & 255); if (df < 0) df = -df; if ((uint32_t)df > r->max_bd) r->max_bd = (uint32_t)df; }
        if (o != p) { r->changed_ours++; tally(r->ov, r->on, &r->no, o); }
        if (d != p) { r->changed_dev++; tally(r->dv, r->dn, &r->nd, d); }
        if (o == 0xff00ff00u) { r->ff00ff00_ours++; bbox_add(&r->bx0, &r->by0, &r->bx1, &r->by1, (int)x, (int)(y0 + y)); }
        if (d == 0xff00ff00u) { r->ff00ff00_dev++; bbox_add(&r->dx0, &r->dy0, &r->dx1, &r->dy1, (int)x, (int)(y0 + y)); }
    }
}
static void print_cmp(const char *what, const cmp_t *r) {
    printf("  %s: words %u, equal to the device post %u (%.3f%%), max byte difference %u; words changed vs pre: ours %u device %u; 0xFF00FF00 words: ours %u device %u; box ours x %d..%d y %d..%d, device x %d..%d y %d..%d\n",
           what, r->words, r->equal_words, r->words ? 100.0 * r->equal_words / r->words : 0.0, r->max_bd, r->changed_ours, r->changed_dev, r->ff00ff00_ours, r->ff00ff00_dev,
           r->bx0, r->bx1, r->by0, r->by1, r->dx0, r->dx1, r->dy0, r->dy1);
    printf("    changed words, distinct values (first 4 seen, count): ours"); for (int i = 0; i < r->no; i++) printf(" 0x%08x x%u", r->ov[i], r->on[i]); printf(" | device"); for (int i = 0; i < r->nd; i++) printf(" 0x%08x x%u", r->dv[i], r->dn[i]); printf("\n");
}
static void install_surface(const lagfx_cap_ctex_t *t, surf_t *s, uint32_t list_pfn, uint32_t pfn0) {
    uint32_t alloc_pages = (uint32_t)((t->surf_alloc + 16383u) >> 14);
    *s = (surf_t){ t->mapping, t->surf_w, t->surf_h, (uint32_t)t->surf_row, t->surf_first, list_pfn, pfn0, alloc_pages, t->surf_fourcc };
    for (uint32_t i = 0; i < alloc_pages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)list_pfn << 14)))[i] = ((pfn0 + i) << 2) | 1u;
}

/* One replay of capture dispatch `disp`. chain != NULL: the source surface is filled from `chain` (the previous replay's output, `chain_n` bytes of its packed rows) instead of the capture's pre snapshot.
 * out_dst (malloc'd, caller frees) receives the destination rows kept by the capture (for 3840x2160: the first and the last captured row band, packed); returns 0 / nonzero when the setup failed. */
static int replay(const lagfx_cap_t *cap, uint32_t disp, const uint8_t *chain, size_t chain_n, uint8_t **out_src_after, size_t *out_src_n, const char *tag, const char *libpath_override) {
    const lagfx_cap_cdisp_t *cd = lagfx_cap_find_cdisp(cap, disp);
    if (!cd) { printf("replay %s: dispatch %u not in the capture\n", tag, disp); return 1; }
    const lagfx_cap_ctex_t *ts = NULL, *td = NULL;
    for (size_t i = 0; i < cap->nctexs; i++) { const lagfx_cap_ctex_t *t = &cap->ctexs[i]; if (t->disp != disp) continue; if (t->binding == 0) ts = t; else if (t->binding == 1) td = t; }
    const lagfx_cap_cbuf_t *cb[4] = { 0 };
    for (size_t i = 0; i < cap->ncbufs; i++) { const lagfx_cap_cbuf_t *b = &cap->cbufs[i]; if (b->disp == disp && b->idx < 4) cb[b->idx] = b; }
    const lagfx_cap_csamp_t *sm = NULL;
    for (size_t i = 0; i < cap->ncsamps; i++) if (cap->csamps[i].disp == disp && !strcmp(cap->csamps[i].source, "table")) sm = &cap->csamps[i];
    if (!ts || !td || !cb[0] || !cb[1] || !cb[2] || !cb[3]) { printf("replay %s: capture record incomplete (src %p dst %p bufs %p %p %p %p)\n", tag, (const void *)ts, (const void *)td, (const void *)cb[0], (const void *)cb[1], (const void *)cb[2], (const void *)cb[3]); return 1; }
    char libname[96]; snprintf(libname, sizeof libname, "lib_%016llx.bin", (unsigned long long)cd->lib_hash);
    char path[700]; if (libpath_override) snprintf(path, sizeof path, "%s", libpath_override); else snprintf(path, sizeof path, "%s/%s", cap->dir, libname);
    size_t ln = 0; uint8_t *lib = NULL; { FILE *f = fopen(path, "rb"); if (f) { fseek(f, 0, SEEK_END); ln = (size_t)ftell(f); fseek(f, 0, SEEK_SET); lib = malloc(ln); if (fread(lib, 1, ln, f) != ln) { free(lib); lib = NULL; } fclose(f); } }
    if (!lib) { printf("replay %s: library file %s missing\n", tag, libpath_override ? libpath_override : libname); return 1; }
    if (libpath_override) printf("  LIBRARY OVERRIDE: %s (%zu bytes) replaces the capture's lib %016llx for this replay\n", libpath_override, ln, (unsigned long long)cd->lib_hash);
    printf("replay %s: dispatch %u task %u pipe_ref %u fn %s lib_hash %016llx spv_hash %016llx (named by the capture) grid %u,%u,%u tg %u,%u,%u; src mapping %u mtlfmt %u %ux%u, dst mapping %u mtlfmt %u view %ux%u over %ux%u\n",
           tag, disp, cd->task, cd->pipe_ref, cd->fn, (unsigned long long)cd->lib_hash, (unsigned long long)cd->spv_hash, cd->grid[0], cd->grid[1], cd->grid[2], cd->tg[0], cd->tg[1], cd->tg[2],
           ts->mapping, ts->mtlfmt, ts->w, ts->h, td->mapping, td->mtlfmt, td->desc_w, td->desc_h, td->surf_w, td->surf_h);
    g_422f_alloc_x2 = 1; g_surf_x.w = 0;
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    surf_t *ss = &g_surf[0], *sd = &g_surf[1];
    install_surface(ts, ss, 58, 64);
    install_surface(td, sd, 59, 64 + ss->npages);
    uint8_t *sp = g_mem + ((uint64_t)ss->pg_pfn0 << 14), *dp = g_mem + ((uint64_t)sd->pg_pfn0 << 14);
    /* source surface contents */
    if (chain) { for (uint32_t y = 0; y < ss->h; y++) memcpy(sp + ss->first + (size_t)y * ss->row, chain + (size_t)y * ss->w * 4u, (size_t)ss->w * 4u); printf("  source surface = the previous replay's output (%zu bytes)\n", chain_n); }
    else if (ss->fourcc == 0x34323266u) {
        size_t ny = 0, nc = 0; uint8_t *y8 = snap_bytes(cap, find_snap(cap, disp, 0, "pre", "raw_y", 0), &ny), *c8 = snap_bytes(cap, find_snap(cap, disp, 0, "pre", "raw_c", 0), &nc);
        if (!y8 || !c8) { printf("replay %s: raw_y / raw_c snapshot missing\n", tag); return 1; }
        memcpy(sp + ss->first, y8, ny); memcpy(sp + ss->first + (size_t)ss->row * ss->h, c8, nc); free(y8); free(c8);
        printf("  source surface = captured raw_y %zu + raw_c %zu bytes\n", ny, nc);
    } else {
        size_t n = 0; uint8_t *b = snap_bytes(cap, find_snap(cap, disp, 0, "pre", "full", 0), &n);
        if (!b) { printf("replay %s: source pre snapshot missing\n", tag); return 1; }
        for (uint32_t y = 0; y < ss->h && (size_t)(y + 1) * ss->w * 4u <= n; y++) memcpy(sp + ss->first + (size_t)y * ss->row, b + (size_t)y * ss->w * 4u, (size_t)ss->w * 4u);
        free(b); printf("  source surface = captured pre snapshot (%zu bytes)\n", n);
    }
    if (g_xform) for (uint32_t y = 0; y < ss->h; y++) for (uint32_t x = 0; x < ss->w; x++) { uint32_t w; uint8_t *q = sp + ss->first + (size_t)y * ss->row + 4u * x; memcpy(&w, q, 4); w = g_xform(w, x, y); memcpy(q, &w, 4); }
    /* destination contents before: the capture's pre snapshot (full) or its pre row bands (rows); everything else zero (NOT captured) */
    for (int nth = 0; nth < 4; nth++) {
        const lagfx_cap_csnap_t *s = find_snap(cap, disp, 1, "pre", "full", nth); if (!s) s = find_snap(cap, disp, 1, "pre", "rows", nth - 0);
        if (!s) break;
        size_t n = 0; uint8_t *b = snap_bytes(cap, s, &n); if (!b) continue;
        uint32_t rows = !strcmp(s->scope, "full") ? td->surf_h : s->rows, y0 = !strcmp(s->scope, "full") ? 0 : s->y0;
        for (uint32_t y = 0; y < rows && (size_t)(y + 1) * td->surf_w * 4u <= n; y++) memcpy(dp + sd->first + (size_t)(y0 + y) * sd->row, b + (size_t)y * td->surf_w * 4u, (size_t)td->surf_w * 4u);
        free(b);
    }
    for (int nth = 0; nth < 4; nth++) {   /* full scope found above only once; the row bands again, all of them */
        const lagfx_cap_csnap_t *s = find_snap(cap, disp, 1, "pre", "rows", nth); if (!s) break;
        size_t n = 0; uint8_t *b = snap_bytes(cap, s, &n); if (!b) continue;
        for (uint32_t y = 0; y < s->rows && (size_t)(y + 1) * td->surf_w * 4u <= n; y++) memcpy(dp + sd->first + (size_t)(s->y0 + y) * sd->row, b + (size_t)y * td->surf_w * 4u, (size_t)td->surf_w * 4u);
        free(b);
    }
    /* buffers: the four captured constant buffers (idx 0..3 = B0..B3) */
    const uint32_t refs_b[4] = { REF_B0, REF_B1, REF_B2, REF_B3 }, vpns[4] = { VPN_B0, VPN_B1, VPN_B2, VPN_B3 };
    for (int i = 0; i < 4; i++) {
        size_t n = 0; uint8_t *b = lagfx_cap_read_file(cap, cb[i]->file, &n);
        if (!b || n > 16384) { printf("replay %s: buffer %d (%s) unreadable or larger than a page\n", tag, i, cb[i]->file); return 1; }
        put_buffer_object(refs_b[i], 0x200 + 0x10u * (uint32_t)i, cb[i]->length, vpns[i]); va_write((uint64_t)vpns[i] << 14, b, (uint32_t)n); free(b);
    }
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    put_mapped(REF_SRC, 0x000, ts->mapping, ts->mtlfmt, 1, ts->desc_w, ts->desc_h);
    put_mapped(REF_DSTV, 0x100, td->mapping, td->mtlfmt, 2, td->desc_w, td->desc_h);
    if (sm) { uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); memcpy(so + 12, sm->raw + 12, 4); wf(so + 20, sm->lod_min); wf(so + 24, sm->lod_max); va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500); }
    seg_begin(); seg_pipe(REF_PIPE);
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t r[8 + 48]; w32(r, 0); w32(r + 4, 4); for (int i = 0; i < 4; i++) w32(r + 8 + 12 * i, refs_b[i]), w64(r + 12 + 12 * i, 0); rec(203, r, sizeof r); }
    if (sm) { uint8_t r[12]; w32(r, 0); w32(r + 4, 1); w32(r + 8, REF_SAMP); rec(204, r, 12); }
    seg_tex2(REF_SRC, REF_DSTV);
    seg_dispatch(cd->grid[0], cd->grid[1], cd->tg[0], cd->tg[1]);
    const uint32_t res[6][2] = { { REF_SRC, 1 }, { REF_DSTV, 1 | 2 | 4 }, { REF_B0, 1 }, { REF_B1, 1 }, { REF_B2, 1 }, { REF_B3, 1 } };
    uint8_t *dpre = malloc((size_t)td->surf_w * td->surf_h * 4u);   /* the destination as the dispatch finds it (packed rows), for the changed-words counts */
    for (uint32_t y = 0; y < td->surf_h; y++) memcpy(dpre + (size_t)y * td->surf_w * 4u, dp + sd->first + (size_t)y * sd->row, (size_t)td->surf_w * 4u);
    lagfx_a64_cmp_sampler_stats_reset();
    uint64_t v0 = lagfx_vk_validation_msg_count; g_nvmsg = 0; g_vmsg[0] = 0; lagfx_vk_validation_hook = vhook;
    exec_compute(p, 1, res, 6);
    lagfx_vk_validation_hook = NULL;
    __typeof__(p->diag2.exec.cmp) *C = &p->diag2.exec.cmp;
    printf("  executor: dispatches=%llu mv_binds=%llu copy_in=%llu copy_out=%llu skip_tex=%llu skip_unbound=%llu skip_desc=%llu; validation messages %llu\n", (unsigned long long)C->dispatches, (unsigned long long)C->mv_binds,
           (unsigned long long)C->mv_copy_in, (unsigned long long)C->mv_copy_out, (unsigned long long)C->skip_tex, (unsigned long long)C->skip_unbound, (unsigned long long)C->skip_desc, (unsigned long long)(lagfx_vk_validation_msg_count - v0));
    if (g_nvmsg) printf("  first validation message: %.380s\n", g_vmsg);
    memset(&g_last, 0, sizeof g_last); g_last.valid = 1; g_last.dispatches = C->dispatches; g_last.skip_tex = C->skip_tex; g_last.valmsg = lagfx_vk_validation_msg_count - v0;
    memset(g_rect, 0, sizeof g_rect);
    if (td->surf_w == 3840u && td->surf_h >= 512u) for (uint32_t y = 0; y < 512u; y++) memcpy(g_rect[y], dp + sd->first + (size_t)y * sd->row + 4u * 3584u, 256u * 4u);
    /* compare with the capture's post snapshots */
    if (td->surf_w * td->surf_h * 4u == 1048576u && !find_snap(cap, disp, 1, "post", "rows", 0)) {
        size_t n = 0; uint8_t *post = snap_bytes(cap, find_snap(cap, disp, 1, "post", "full", 0), &n);
        if (post) { cmp_t r; compare_rows(dp + sd->first, sd->row, post, dpre, td->surf_w, td->surf_h, 0, &r); print_cmp("destination (full) vs the device post", &r);
            if (out_src_after) { *out_src_after = malloc((size_t)td->surf_w * td->surf_h * 4u); for (uint32_t y = 0; y < td->surf_h; y++) memcpy(*out_src_after + (size_t)y * td->surf_w * 4u, dp + sd->first + (size_t)y * sd->row, (size_t)td->surf_w * 4u); *out_src_n = (size_t)td->surf_w * td->surf_h * 4u; }
            free(post); }
    }
    for (int nth = 0; nth < 4; nth++) {
        const lagfx_cap_csnap_t *s = find_snap(cap, disp, 1, "post", "rows", nth); if (!s) break;
        size_t n = 0; uint8_t *post = snap_bytes(cap, s, &n); if (!post) continue;
        cmp_t r; char what[96]; snprintf(what, sizeof what, "destination rows %u..%u vs the device post", s->y0, s->y0 + s->rows - 1);
        compare_rows(dp + sd->first + (size_t)s->y0 * sd->row, sd->row, post, dpre + (size_t)s->y0 * td->surf_w * 4u, td->surf_w, s->rows, s->y0, &r);   /* pre = the zero / captured pre of the same rows */
        print_cmp(what, &r);
        if (s->y0 == 0 && td->surf_w == 3840u && s->rows >= 64u) {   /* the words the dispatch is expected to write: x 3584..3839, y 0..63 */
            for (uint32_t y = 0; y < 64u; y++) for (uint32_t x = 0; x < 256u; x++) {
                uint32_t d, pr; memcpy(&d, post + ((size_t)y * td->surf_w + 3584u + x) * 4u, 4); memcpy(&pr, dpre + ((size_t)y * td->surf_w + 3584u + x) * 4u, 4);
                g_last.dev_words++; if (g_rect[y][x] == d) g_last.dev_equal++; if (g_rect[y][x] == 0xff00ff00u) g_last.ours_ff00ff00++; if (g_rect[y][x] != pr) g_last.ours_changed++;
            }
        }
        free(post);
    }
    free(dpre); free(lib); pfree(p);
    return 0;
}

/* ---- investigation helpers (dispatch 9 does not reproduce the device's constant 0xFF00FF00) ---- */
static uint16_t rp_f2h(float f) {   /* float -> IEEE half, round to nearest even, overflow -> inf, NaN stays NaN */
    uint32_t x; memcpy(&x, &f, 4); uint32_t sgn = (x >> 16) & 0x8000u, m = x & 0x7fffffu; int32_t e = (int32_t)((x >> 23) & 255u) - 127 + 15;
    if (((x >> 23) & 255u) == 255u) return (uint16_t)(sgn | 0x7c00u | (m ? 0x200u | (m >> 13) : 0u));
    if (e >= 31) return (uint16_t)(sgn | 0x7c00u);
    if (e <= 0) { if (e < -10) return (uint16_t)sgn; m |= 0x800000u; uint32_t sh = (uint32_t)(14 - e), h = m >> sh, rem = m & ((1u << sh) - 1u), hf = 1u << (sh - 1); if (rem > hf || (rem == hf && (h & 1u))) h++; return (uint16_t)(sgn | h); }
    uint32_t h = ((uint32_t)e << 10) | (m >> 13), rem = m & 0x1fffu; if (rem > 0x1000u || (rem == 0x1000u && (h & 1u))) h++; return (uint16_t)(sgn | h);
}
static float rp_h2f(uint16_t h) {
    uint32_t sgn = (uint32_t)(h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 0x3ffu, x;
    if (e == 0) { if (!m) x = sgn; else { float f = ldexpf((float)m, -24); memcpy(&x, &f, 4); x |= sgn; } }
    else if (e == 31) x = sgn | 0x7f800000u | (m << 13);
    else x = sgn | ((e - 15u + 127u) << 23) | (m << 13);
    float r; memcpy(&r, &x, 4); return r;
}
/* word whose LOW 16 bits are the half the LAGFX_FMT53_RAWHALF view (R16G16_SFLOAT, swizzle R,0,0,0) hands to a float kernel as sample.x; sample.y = sample.z = 0 */
static uint32_t pack_h(uint16_t h) { return 0xff000000u | h; }
static uint32_t x_zero(uint32_t w, uint32_t x, uint32_t y) { (void)w; (void)x; (void)y; return 0; }
static uint32_t x_f32bits(uint32_t w, uint32_t x, uint32_t y) { (void)x; (void)y; float f; memcpy(&f, &w, 4); return pack_h(rp_f2h(f)); }   /* H1: the 32-bit word taken as a float32 */
static uint32_t x_sint(uint32_t w, uint32_t x, uint32_t y) { (void)x; (void)y; return pack_h(rp_f2h((float)(int32_t)w)); }                /* H2: the word taken as a signed integer, converted to float */
static uint32_t x_uint(uint32_t w, uint32_t x, uint32_t y) { (void)x; (void)y; return pack_h(rp_f2h((float)w)); }                          /* H3: the word taken as an unsigned integer, converted to float */
static uint32_t x_low16(uint32_t w, uint32_t x, uint32_t y) { (void)x; (void)y; return pack_h((uint16_t)w); }                           /* H4: the low 16 bits as a half (the RAWHALF view's own meaning) */
static uint32_t x_high16(uint32_t w, uint32_t x, uint32_t y) { (void)x; (void)y; return pack_h((uint16_t)(w >> 16)); }                  /* H5: the high 16 bits as a half */
static uint32_t x_f32sat(uint32_t w, uint32_t x, uint32_t y) { (void)x; (void)y; float f; memcpy(&f, &w, 4); if (f == f) f = f > 65504.f ? 65504.f : f < -65504.f ? -65504.f : f; return pack_h(rp_f2h(f)); }
static uint32_t x_sintsat(uint32_t w, uint32_t x, uint32_t y) { (void)x; (void)y; float f = (float)(int32_t)w; f = f > 65504.f ? 65504.f : f < -65504.f ? -65504.f : f; return pack_h(rp_f2h(f)); }
/* the four source texels the float kernel reads with dispatch 9's B0 (see WHICH SOURCE TEXELS): (0,0) (511,0) (0,511) (511,511); every other texel is 0 */
static uint16_t g_s4[4];
static uint32_t cls_out(int c) { return g_rect[c >> 1][c & 1]; }   /* output word of class c: 0 dest (0,0), 1 row 0 x>=1, 2 column 0 y>=1, 3 the rest -> source texels (0,0) (511,0) (0,511) (511,511) */
static uint32_t x_sweep4(uint32_t w, uint32_t x, uint32_t y) { (void)w; int cx = x == 0 ? 0 : x == 511 ? 1 : -1, cy = y == 0 ? 0 : y == 511 ? 1 : -1; return pack_h(cx >= 0 && cy >= 0 ? g_s4[cy * 2 + cx] : 0); }
static float clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
/* model of the float kernel's per-pixel arithmetic (AIR read, docs/s26-pass14-draw27-green.md section 4): Y = s.y, Cb = s.z - 0.5, Cr = s.x - 0.5; R = Y + 1.4023 Cr, G = Y - 0.3442 Cb - 0.7144 Cr, B = Y + 1.7715 Cb, A = 1; unorm8 pack (NaN -> 0 here, a host choice) */
static uint32_t model_px(float sx, float sy, float sz) {
    float Y = sy, Cb = sz - 0.5f, Cr = sx - 0.5f, r = Y + 1.4023f * Cr, g = Y - 0.3442f * Cb - 0.7144f * Cr, b = Y + 1.7715f * Cb;
    uint32_t R = (uint32_t)lrintf(255.f * clamp01(r)), G = (uint32_t)lrintf(255.f * clamp01(g)), B = (uint32_t)lrintf(255.f * clamp01(b));
    return 0xff000000u | (R << 16) | (G << 8) | B;
}
static void print_snaps(const lagfx_cap_t *cap, uint32_t disp) {
    for (size_t i = 0; i < cap->ncsnaps; i++) {
        const lagfx_cap_csnap_t *s = &cap->csnaps[i]; if (s->disp != disp) continue;
        size_t n = 0; uint8_t *b = !strcmp(s->status, "ok") ? lagfx_cap_read_file(cap, s->file, &n) : NULL; free(b);
        printf("    snap disp %u binding %u %-4s %-5s status %s y0 %u rows %u w %u h %u bytes(index) %llu full %llu file bytes read %zu%s\n", s->disp, s->binding, s->when, s->scope, s->status, s->y0, s->rows, s->w, s->h,
               (unsigned long long)s->bytes, (unsigned long long)s->full, n, (!strcmp(s->status, "ok") && n != s->bytes) ? "  <-- SIZE MISMATCH" : "");
    }
}
static void report_capture(const lagfx_cap_t *cap, uint32_t d1, uint32_t d2) {
    printf("CAPTURE FACTS (index.txt vs the files actually read)\n");
    size_t nc = 0; for (size_t i = 0; i < cap->ncsnaps; i++) if (!strcmp(cap->csnaps[i].status, "ok")) nc++;
    printf("  csnap records %zu (status ok %zu, skipped %zu); dispatches %zu\n", cap->ncsnaps, nc, cap->ncsnaps - nc, cap->ncdisps);
    print_snaps(cap, d1); print_snaps(cap, d2);
    const lagfx_cap_csnap_t *p1 = find_snap(cap, d1, 1, "post", "full", 0), *q2 = find_snap(cap, d2, 0, "pre", "full", 0);
    size_t n1 = 0, n2 = 0; uint8_t *a = snap_bytes(cap, p1, &n1), *b = snap_bytes(cap, q2, &n2);
    const lagfx_cap_ctex_t *t1 = NULL, *t2 = NULL;
    for (size_t i = 0; i < cap->nctexs; i++) { const lagfx_cap_ctex_t *t = &cap->ctexs[i]; if (t->disp == d1 && t->binding == 1) t1 = t; if (t->disp == d2 && t->binding == 0) t2 = t; }
    printf("  dispatch %u post (binding 1) -> dispatch %u pre (binding 0): mapping %u -> %u; snapshot hash %016llx vs %016llx; bytes %zu vs %zu; byte-identical: %s\n", d1, d2, t1 ? t1->mapping : 0, t2 ? t2->mapping : 0,
           p1 ? (unsigned long long)p1->hash : 0ull, q2 ? (unsigned long long)q2->hash : 0ull, n1, n2, (a && b && n1 == n2 && !memcmp(a, b, n1)) ? "YES" : "NO");
    if (t2) printf("  dispatch %u source: mapping %u mtlfmt %u %ux%u surface %ux%u fourcc %08x row %llu role %s; snapshot present: %s\n", d2, t2->mapping, t2->mtlfmt, t2->w, t2->h, t2->surf_w, t2->surf_h, t2->surf_fourcc, (unsigned long long)t2->surf_row, t2->role, b ? "yes (full)" : "NO");
    free(a); free(b);
    /* constant buffers: where the dispatch writes */
    const lagfx_cap_cbuf_t *c0 = NULL, *c1 = NULL;
    for (size_t i = 0; i < cap->ncbufs; i++) { const lagfx_cap_cbuf_t *c = &cap->cbufs[i]; if (c->disp == d2 && c->idx == 0) c0 = c; if (c->disp == d2 && c->idx == 1) c1 = c; }
    if (c0 && c1) {
        size_t m0 = 0, m1 = 0; uint8_t *B0 = lagfx_cap_read_file(cap, c0->file, &m0), *B1 = lagfx_cap_read_file(cap, c1->file, &m1);
        if (B0 && B1 && m0 >= 32 && m1 >= 32) { uint32_t ox, oy; float e[4]; memcpy(&ox, B0 + 8, 4); memcpy(&oy, B0 + 12, 4); memcpy(e, B1 + 16, 16);
            printf("  dispatch %u B0 offset (%u,%u) B1 extents l,t,r,b = %g,%g,%g,%g (destination view texels, 4 pixels each) -> written pixels x %u..%u, y %g..%g = %u words; captured post rows: 0..63 and 2096..2159 of 2160\n",
                   d2, ox, oy, e[0], e[1], e[2], e[3], 4u * (uint32_t)e[0], 4u * (uint32_t)e[2] + 3u, e[1], e[3], (uint32_t)((e[2] - e[0] + 1) * 4 * (e[3] - e[1] + 1))); }
        free(B0); free(B1);
    }
    /* the device's post words in the written rectangle, counted exactly */
    const lagfx_cap_csnap_t *pr = find_snap(cap, d2, 1, "pre", "rows", 0), *po = find_snap(cap, d2, 1, "post", "rows", 0), *po2 = find_snap(cap, d2, 1, "post", "rows", 1);
    size_t np = 0, no = 0, no2 = 0; uint8_t *bp = snap_bytes(cap, pr, &np), *bo = snap_bytes(cap, po, &no), *bo2 = snap_bytes(cap, po2, &no2);
    if (bp && bo && po) {
        uint32_t tot = 0, ff = 0, prz = 0, x0 = 99999, x1 = 0, y0 = 99999, y1 = 0, other_changed = 0;
        for (uint32_t y = 0; y < po->rows; y++) for (uint32_t x = 0; x < po->w; x++) {
            uint32_t d, q; memcpy(&d, bo + ((size_t)y * po->w + x) * 4u, 4); memcpy(&q, bp + ((size_t)y * po->w + x) * 4u, 4);
            int in = x >= 3584u && x <= 3839u;
            if (in) { tot++; if (q == 0) prz++; }
            if (d == 0xff00ff00u) { ff++; if (x < x0) x0 = x; if (x > x1) x1 = x; if (po->y0 + y < y0) y0 = po->y0 + y; if (po->y0 + y > y1) y1 = po->y0 + y; }
            if (d != q && !in) other_changed++;
        }
        printf("  device post rows %u..%u (the %u captured rows of the written x range 3584..3839): %u words, pre == 0 in %u of them, 0xFF00FF00 in %u (x %u..%u, y %u..%u); words changed outside x 3584..3839: %u\n",
               po->y0, po->y0 + po->rows - 1, po->rows, tot, prz, ff, x0, x1, y0, y1, other_changed);
        printf("  NOT captured: rows %u..%u of the written rectangle (%u of %u words = unknown, neither confirmed 0xFF00FF00 nor otherwise)\n", po->y0 + po->rows, 511, (512u - po->rows) * 256u, 512u * 256u);
    }
    if (bo2 && po2) { uint32_t nz = 0; for (size_t i = 0; i < no2 / 4; i++) { uint32_t d; memcpy(&d, bo2 + 4 * i, 4); if (d) nz++; } printf("  device post rows %u..%u: %u of %zu words non-zero (the corner band: nothing written there)\n", po2->y0, po2->y0 + po2->rows - 1, nz, no2 / 4); }
    free(bp); free(bo); free(bo2);
}
/* one replay with its own stdout lines suppressed (the numbers come from g_last / g_rect) */
static int replay_quiet(const lagfx_cap_t *cap, uint32_t disp, const uint8_t *chain, size_t chain_n, const char *tag, const char *lib) {
    fflush(stdout); int sv = dup(1), nul = open("/dev/null", O_WRONLY); dup2(nul, 1); close(nul);
    int rc = replay(cap, disp, chain, chain_n, NULL, NULL, tag, lib);
    fflush(stdout); dup2(sv, 1); close(sv); return rc;
}
static void mx_line(const char *kernel, const char *view) {
    printf("MATRIX kernel=%-5s view=%-22s dispatched=%llu skip_tex=%llu validation_msgs=%llu | rect x3584..3839 y0..63 (16384 words): equal to device %u, 0xFF00FF00 %u, changed vs pre %u | rect classes (0,0) (1,0) (0,1) (1,1): 0x%08x 0x%08x 0x%08x 0x%08x\n", kernel, view,
           (unsigned long long)g_last.dispatches, (unsigned long long)g_last.skip_tex, (unsigned long long)g_last.valmsg, g_last.dev_equal, g_last.ours_ff00ff00, g_last.ours_changed, g_rect[0][0], g_rect[0][1], g_rect[1][0], g_rect[1][1]);
}
static void set_view(const char *uv, const char *rh) { setenv("LAGFX_FMT53_UINTVIEW", uv, 1); setenv("LAGFX_FMT53_RAWHALF", rh, 1); }

int main(void) {
#ifndef LAGFX_HAVE_VULKAN
    puts("SKIP: built without Vulkan"); return 77;
#else
    const char *dir = getenv("LAGFX_REPLAY_CCAP_DIR");
    if (!dir || !*dir) { puts("SKIP: LAGFX_REPLAY_CCAP_DIR not set (a real compute capture dir is needed; not redistributable)"); return 77; }
    const char *err = NULL; lagfx_cap_t *cap = lagfx_cap_load(dir, &err);
    if (!cap) { printf("SKIP: capture not loadable: %s\n", err ? err : "?"); return 77; }
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1); setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    if (!getenv("LAGFX_422F_RGB541")) setenv("LAGFX_422F_RGB541", "raw", 1);       /* the device run: mode=RAW */
    if (!getenv("LAGFX_FMT53_UINTVIEW")) setenv("LAGFX_FMT53_UINTVIEW", "1", 1);    /* the device run: g7-gpu-fmt53 uintview=ON rawhalf=OFF */
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    unsigned d1 = 8, d2 = 9; { const char *e = getenv("LAGFX_REPLAY_DISP"); if (e) sscanf(e, "%u,%u", &d1, &d2); }
    printf("NOTE: capture dir %s, %zu compute dispatches; knobs LAGFX_422F_RGB541=%s LAGFX_FMT53_UINTVIEW=%s; descriptor alloc of the replayed surfaces = row*h (x2 for 422f), not the device's value; destination bytes outside the captured rows are zero\n",
           dir, cap->ncdisps, getenv("LAGFX_422F_RGB541"), getenv("LAGFX_FMT53_UINTVIEW"));
    /* LAGFX_REPLAY_PART (comma list; default "basic"): basic = replays A, B, C (+ B-int, C-int) and the capture facts; matrix = view/kernel matrix + chain; sweep = which source texels are read and a constant-sample sweep through the float kernel;
     * hyp = candidate readings of the R32_UINT words. Every replay leaves ~100-130 MiB of host memory allocated (harness / lavapipe), so the parts are separate runs (the whole thing in one process needs > 3 GiB). */
    const char *pe = getenv("LAGFX_REPLAY_PART"); char part[96]; snprintf(part, sizeof part, ",%s,", pe && *pe ? pe : "basic");
    const int P_BASIC = strstr(part, ",basic,") || strstr(part, ",all,"), P_MATRIX = strstr(part, ",matrix,") || strstr(part, ",all,"), P_SWEEP = strstr(part, ",sweep,") || strstr(part, ",all,"), P_HYP = strstr(part, ",hyp,") || strstr(part, ",all,");
    int rc = 0; uint8_t *out1 = NULL; size_t n1 = 0;
    const char *il = getenv("LAGFX_REPLAY_INTLIB");   /* the integer consumer (fixture real_vtmts_intread_s26.metallib, lib c77834ba): the same captured inputs and buffers, a different kernel */
    if (P_BASIC || P_MATRIX) rc |= replay(cap, d1, NULL, 0, &out1, &n1, "A (first dispatch, captured inputs)", NULL);   /* replay A's output feeds the chains */
    if (P_BASIC) rc |= replay(cap, d2, NULL, 0, NULL, NULL, "B (second dispatch, its captured inputs)", NULL);
    if (P_BASIC && out1) rc |= replay(cap, d2, out1, n1, NULL, NULL, "C (second dispatch, input = replay A's output)", NULL);
    if (P_BASIC && il && *il) {
        rc |= replay(cap, d2, NULL, 0, NULL, NULL, "B-int (second dispatch, captured inputs, INTEGER kernel)", il);
        if (out1) rc |= replay(cap, d2, out1, n1, NULL, NULL, "C-int (second dispatch, input = replay A's output, INTEGER kernel)", il);
    }

    /* ================= why does dispatch 9 not reproduce the device's 0xFF00FF00? (parts: see LAGFX_REPLAY_PART above) ================= */
    if (P_BASIC || P_MATRIX || P_SWEEP || P_HYP) {
        if (P_BASIC) report_capture(cap, d1, d2);
        const char *lib_float = NULL;   /* NULL = the capture's own library (the float YCbCr kernel) */
        const lagfx_cap_csnap_t *srcs = find_snap(cap, d2, 0, "pre", "full", 0);
        size_t nsrc = 0; uint8_t *srcb = snap_bytes(cap, srcs, &nsrc);
        uint32_t (*rect_keep)[256] = malloc(sizeof g_rect);
        if (P_MATRIX) {
            printf("\nVIEW / KERNEL MATRIX of the current code (dispatch %u, captured inputs; 'refused' = the dispatch is not run, skip_tex 1, destination untouched)\n", d2);
            set_view("1", "0"); replay_quiet(cap, d2, NULL, 0, "M1", lib_float); mx_line("float", "R32_UINT (UINTVIEW=1)");
            set_view("0", "0"); replay_quiet(cap, d2, NULL, 0, "M2", lib_float); mx_line("float", "BGRA8_UNORM (UINTVIEW=0)"); memcpy(rect_keep, g_rect, sizeof g_rect);
            if (out1) { replay_quiet(cap, d2, out1, n1, "M2c", lib_float); mx_line("float", "BGRA8_UNORM, chained");
                uint32_t df = 0; for (int y = 0; y < 64; y++) for (int x = 0; x < 256; x++) if (rect_keep[y][x] != g_rect[y][x]) df++;
                printf("  chain (input = replay A's output) vs captured input, float kernel + UNORM view, rect x3584..3839 y0..63: %u of 16384 words differ\n", df); }
            set_view("0", "1"); replay_quiet(cap, d2, NULL, 0, "M3", lib_float); mx_line("float", "R16G16_SFLOAT (RAWHALF=1)");
            if (il && *il) {
                set_view("1", "0"); replay_quiet(cap, d2, NULL, 0, "M4", il); mx_line("int", "R32_UINT (UINTVIEW=1)"); memcpy(rect_keep, g_rect, sizeof g_rect);
                if (srcb) { uint32_t eq = 0, md = 0; for (int y = 0; y < 64; y++) for (int x = 0; x < 256; x++) { uint32_t sw; memcpy(&sw, srcb + ((size_t)y * 512 + x) * 4u, 4); if (sw == g_rect[y][x]) eq++;
                        for (int b = 0; b < 4; b++) { int d = (int)((sw >> (8 * b)) & 255) - (int)((g_rect[y][x] >> (8 * b)) & 255); if (d < 0) d = -d; if ((uint32_t)d > md) md = (uint32_t)d; } }
                    printf("  integer kernel: destination (3584+i, j) vs source word (i, j), i<256 j<64: %u of 16384 equal, max byte difference %u (a copy of the captured source)\n", eq, md); }
                if (out1) { replay_quiet(cap, d2, out1, n1, "M4c", il); mx_line("int", "R32_UINT, chained");
                    uint32_t df = 0; for (int y = 0; y < 64; y++) for (int x = 0; x < 256; x++) if (rect_keep[y][x] != g_rect[y][x]) df++;
                    printf("  chain vs captured input, integer kernel: %u of 16384 words differ (replay A's output differs from the device's dispatch-8 post in 15571 words by at most 1 per byte)\n", df); }
                set_view("0", "0"); replay_quiet(cap, d2, NULL, 0, "M5", il); mx_line("int", "BGRA8_UNORM (UINTVIEW=0)");
            }
        }
        if (P_SWEEP) {
            /* ---- Which texels does the float kernel read with this dispatch's B0? ---- */
            set_view("0", "0"); replay_quiet(cap, d2, NULL, 0, "M2'", lib_float);
            uint32_t cls[4] = { g_rect[0][0], g_rect[0][1], g_rect[1][0], g_rect[1][1] }, distinct = 0, seen[8]; int uni = 1;
            for (int y = 0; y < 64; y++) for (int x = 0; x < 256; x++) { int k; for (k = 0; k < (int)distinct; k++) if (seen[k] == g_rect[y][x]) break; if (k == (int)distinct && distinct < 8) seen[distinct++] = g_rect[y][x];
                uint32_t want = y == 0 ? (x == 0 ? cls[0] : cls[1]) : (x == 0 ? cls[2] : cls[3]); if (g_rect[y][x] != want) uni = 0; }
            printf("\nWHICH SOURCE TEXELS THE FLOAT KERNEL READS (B0 of dispatch %u carries the integer consumer's pixel-unit affine, scale 1.0 / offset 0; the float kernel feeds it to a NORMALIZED-coordinate sampler with clamp-to-edge):\n", d2);
            printf("  float kernel + BGRA8 UNORM view: %u distinct output words in the 256x64 rect; the rect consists of exactly 4 constant classes [dest (0,0) | row 0, x>=1 | column 0, y>=1 | x>=1, y>=1]: %s; words 0x%08x 0x%08x 0x%08x 0x%08x\n",
                   distinct, uni ? "YES" : "NO", cls[0], cls[1], cls[2], cls[3]);
            if (srcb) { const int cx[4] = { 0, 511, 0, 511 }, cy[4] = { 0, 0, 511, 511 };
                for (int k = 0; k < 4; k++) { uint32_t w; memcpy(&w, srcb + ((size_t)cy[k] * 512 + cx[k]) * 4u, 4); float fb; memcpy(&fb, &w, 4);
                    printf("  class %d reads source texel (%3d,%3d) = 0x%08x (R %u G %u B %u A %u); arithmetic model of the UNORM reading 0x%08x (replay 0x%08x); as float32 bits %g; as int32 %d; low16 as half %g\n", k, cx[k], cy[k], w,
                           (w >> 16) & 255u, (w >> 8) & 255u, w & 255u, w >> 24, model_px(((w >> 16) & 255u) / 255.f, ((w >> 8) & 255u) / 255.f, (w & 255u) / 255.f), cls[k], (double)fb, (int)w, (double)rp_h2f((uint16_t)w)); } }
            /* ---- constant samples (x,0,0) through the real float kernel: 4 values per replay, one per source texel class ---- */
            printf("\nSAMPLE SWEEP through the REAL float kernel (R16G16_SFLOAT view: sample = (half h in the low 16 bits, 0, 0); kernel Y = 0, Cb = -0.5, Cr = h - 0.5); output word per value, arithmetic model in brackets:\n");
            const uint16_t cs[] = { 0x0000, 0x8000, 0x0001, 0x1816, 0x3800, 0x3c00, 0x4000, 0x5640, 0x7bff, 0x7c00, 0x7e00, 0xb800, 0xb900, 0xb940, 0xb950, 0xb960, 0xb980, 0xbc00, 0xc000, 0xc400, 0xd640, 0xe3d0, 0xf000, 0xfbff, 0xfc00, 0xfe00, 0x0000, 0x0000 };
            uint32_t md = 0;
            for (unsigned k = 0; k < sizeof cs / sizeof cs[0]; k += 4) {
                for (int c = 0; c < 4; c++) g_s4[c] = cs[k + c];
                set_view("0", "1"); g_xform = x_sweep4; replay_quiet(cap, d2, NULL, 0, "C sweep", lib_float); g_xform = NULL;
                for (int c = 0; c < 4; c++) { if (k + c >= 26) continue; float xv = rp_h2f(cs[k + c]); uint32_t mw = model_px(xv, 0.f, 0.f), o = cls_out(c); int nan = xv != xv, inf = xv == INFINITY || xv == -INFINITY;
                    for (int b = 0; b < 4; b++) { int d = (int)((mw >> (8 * b)) & 255) - (int)((o >> (8 * b)) & 255); if (d < 0) d = -d; if (!nan && !inf && (uint32_t)d > md) md = (uint32_t)d; }
                    printf("  h=0x%04x x=%-12g -> 0x%08x  [model 0x%08x]%s\n", cs[k + c], (double)xv, o, mw, nan ? "  (NaN: host-specific)" : inf ? "  (inf: lavapipe's result differs from the model's saturation)" : ""); }
            }
            printf("  max byte difference kernel vs arithmetic model over the finite rows: %u; closed form for sample (x,0,0): G rounds to 255 for x <= %.4f (then R = B = 0 -> 0xFF00FF00); 0 > x > -0.656 gives G < 255; x > 0 gives R > 0\n", md, 0.5 - (0.998039 - 0.3442 * 0.5) / 0.7144);
        }
        if (P_HYP) {
            printf("\nHYPOTHESES for the sample the float kernel got from the R32_UINT view of the captured words (sample = (reading, 0, 0)); real float kernel on the transformed source (R16G16_SFLOAT view carries the reading); output of the 4 classes + rect totals:\n");
            struct { const char *name; uint32_t (*f)(uint32_t, uint32_t, uint32_t); } hyp[] = { { "H0 all zero (an unwritten source)", x_zero }, { "H1 word as float32 bits -> half (overflow = -inf)", x_f32bits }, { "H1s same, half conversion saturating (-65504)", x_f32sat },
                { "H2 word as int32 -> float -> half (-1.5e7 -> -inf)", x_sint }, { "H2s same, half conversion saturating", x_sintsat }, { "H3 word as uint32 -> float -> half (+inf)", x_uint }, { "H4 low16 as half", x_low16 }, { "H5 high16 as half", x_high16 } };
            for (unsigned h = 0; h < sizeof hyp / sizeof hyp[0]; h++) {
                set_view("0", "1"); g_xform = hyp[h].f; replay_quiet(cap, d2, NULL, 0, hyp[h].name, lib_float); g_xform = NULL;
                uint32_t q[4]; if (srcb) { const int cx[4] = { 0, 511, 0, 511 }, cy[4] = { 0, 0, 511, 511 }; for (int k = 0; k < 4; k++) { uint32_t w; memcpy(&w, srcb + ((size_t)cy[k] * 512 + cx[k]) * 4u, 4); q[k] = (uint16_t)hyp[h].f(w, 0, 0); } } else memset(q, 0, sizeof q);
                printf("HYP %-52s corner inputs (half) %04x %04x %04x %04x -> 0x%08x 0x%08x 0x%08x 0x%08x | rect: 0xFF00FF00 %u of 16384\n", hyp[h].name, q[0], q[1], q[2], q[3], g_rect[0][0], g_rect[0][1], g_rect[1][0], g_rect[1][1], g_last.ours_ff00ff00);
            }
            if (srcb) { uint32_t fnan = 0, rge = 0; for (int y = 0; y < 64; y++) for (int x = 0; x < 256; x++) { uint32_t w; memcpy(&w, srcb + ((size_t)y * 512 + x) * 4u, 4); float f; memcpy(&f, &w, 4); if (f != f) fnan++; if (((w >> 16) & 255u) >= 0x80u) rge++; }
                printf("  of the 16384 source words of the rect's region (x 0..255, y 0..63): NaN as float32 %u, R byte >= 0x80 %u; every word has A = 0xFF, i.e. is negative as an int32 and as a float32\n", fnan, rge); }
            set_view("0", "0"); g_xform = x_zero; replay_quiet(cap, d2, NULL, 0, "Z", lib_float); g_xform = NULL; mx_line("float", "UNORM, all-zero source");
            printf("  all-zero source: output word 0x%08x (arithmetic model of the all-zero sample 0x%08x)\n", g_rect[0][0], model_px(0.f, 0.f, 0.f));
        }
        set_view("1", "0"); free(rect_keep); free(srcb);
    }
    free(out1); lagfx_cap_free(cap);
    puts(rc ? "REPLAY SETUP FAILED" : "REPLAY DONE (diagnostic: numbers above, no oracle)");
    return rc;
#endif
}
#endif /* LAGFX_HAVE_VULKAN */
