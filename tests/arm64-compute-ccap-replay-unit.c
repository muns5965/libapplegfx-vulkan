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
        print_cmp(what, &r); free(post);
    }
    free(dpre); free(lib); pfree(p);
    return 0;
}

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
    int rc = 0; uint8_t *out1 = NULL; size_t n1 = 0;
    rc |= replay(cap, d1, NULL, 0, &out1, &n1, "A (first dispatch, captured inputs)", NULL);
    rc |= replay(cap, d2, NULL, 0, NULL, NULL, "B (second dispatch, its captured inputs)", NULL);
    if (out1) rc |= replay(cap, d2, out1, n1, NULL, NULL, "C (second dispatch, input = replay A's output)", NULL);
    const char *il = getenv("LAGFX_REPLAY_INTLIB");   /* the integer consumer (fixture real_vtmts_intread_s26.metallib, lib c77834ba): the same captured inputs and buffers, a different kernel */
    if (il && *il) {
        rc |= replay(cap, d2, NULL, 0, NULL, NULL, "B-int (second dispatch, captured inputs, INTEGER kernel)", il);
        if (out1) rc |= replay(cap, d2, out1, n1, NULL, NULL, "C-int (second dispatch, input = replay A's output, INTEGER kernel)", il);
    }
    free(out1); lagfx_cap_free(cap);
    puts(rc ? "REPLAY SETUP FAILED" : "REPLAY DONE (diagnostic: numbers above, no oracle)");
    return rc;
#endif
}
#endif /* LAGFX_HAVE_VULKAN */
