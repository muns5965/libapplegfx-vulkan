/* Compute dispatch capture (LAGFX_ARM64_DUMP_COMPUTE, src/protocol/arm64_ccap.c) and the diagnostic kernel switch (LAGFX_ARM64_COMPUTE_SKIP_KERNEL), on lavapipe, with the REAL VTMTSComputeFunction
 * through the mapped-surface path (same harness as arm64-compute-vtmts-margin-unit.c). Diagnostics only: nothing here is a Metal oracle, nothing is device-verified.
 *   1 OFF invariance: the same dispatch with the capture off / on gives byte-identical guest memory and identical counters; off writes no cap_ line at all.
 *   2 records round trip through lagfx_cap_load: kernel / grid / threadgroup, 4 buffer bindings (bytes + hash), source + destination textures (mapping, format, layout), pre / post surface bytes, sampler table (raw + decoded).
 *   3 budgets: a tiny LAGFX_ARM64_DUMP_COMPUTE_MAX turns the destination into head / tail rows (explicit scope=rows, bytes equal to those rows); an exhausted render budget (LAGFX_ARM64_DUMP_DATA_MAX_TOTAL=1) does not touch it;
 *      exhausted compute budgets give explicit status=skipped reason=budget markers.
 *   4 LAGFX_ARM64_COMPUTE_SKIP_KERNEL=VTMTS: the dispatch is skipped and counted (skip_tex reason skip_kernel_diag, sum == skip_tex), the surface is untouched, the record says skipped; a non-matching filter still runs it.
 *   5 LAGFX_ARM64_COMPUTE=0: no compute segment runs, counted seg_unsupported / by_type[1].
 *   7 (budget check) a 6-dispatch sequence in one run through the real writer at 1:16200 scale: skipped '422f' dispatches cost 0 bytes, 1st executed = full pre+post, later ones degrade (docs/vtmts-capture-budget-check.md).
 *   8 LAGFX_ARM64_DUMP_COMPUTE_MARGIN=4: over-budget destinations = bottom rows + right columns, exact bytes, repeated bands not charged.
 *   9 LAGFX_ARM64_DUMP_COMPUTE_MARGIN=4 with the DEFAULT image budget: the destination is never stored whole (bands only), so the image budget stays for the source, which is stored whole (exact bytes).
 *   6 a '422f' / Metal format 541 source (undecodable without LAGFX_422F_RGB541): the dispatch is skipped (prepare_sampled) and the record carries the explicit marker unsupported_fmt_541 + the raw surface descriptor.
 * SPDX-License-Identifier: MIT */
#undef NDEBUG
#define main margin_main_unused
#include "arm64-compute-vtmts-margin-unit.c"
#undef main
#ifdef LAGFX_HAVE_VULKAN
#include "protocol/arm64_capture.h"
#include "protocol/arm64_dump.h"
#include "protocol/arm64_ccap.h"
#include <unistd.h>
#include <sys/stat.h>

static char g_dir[300];
static int rc_all;
#define T_CHECK(c, ...) do { if (!(c)) { printf("FAIL(%d): ", __LINE__); printf(__VA_ARGS__); printf("\n"); rc_all = 1; } } while (0)

static void fresh_dir(void) {
    snprintf(g_dir, sizeof g_dir, "/tmp/lagfx-ccap-%d-XXXXXX", (int)getpid());
    assert(mkdtemp(g_dir));
    setenv("LAGFX_ARM64_DUMP_DIR", g_dir, 1);
    lagfx_a64_dump_reset(); lagfx_a64_capture_reset();
}
static void env_clear(void) {
    const char *v[] = { "LAGFX_ARM64_DUMP_COMPUTE", "LAGFX_ARM64_DUMP_COMPUTE_MAX", "LAGFX_ARM64_DUMP_COMPUTE_ROWS", "LAGFX_ARM64_DUMP_COMPUTE_ROWS_MAX", "LAGFX_ARM64_DUMP_COMPUTE_BUF_MAX", "LAGFX_ARM64_DUMP_COMPUTE_BUF_TOTAL", "LAGFX_ARM64_DUMP_COMPUTE_MARGIN",
                        "LAGFX_ARM64_COMPUTE_SKIP_KERNEL", "LAGFX_ARM64_DUMP_DATA", "LAGFX_ARM64_DUMP_DATA_MAX_TOTAL", "LAGFX_ARM64_DUMP", "LAGFX_ARM64_DUMP_DIR", "LAGFX_ARM64_DUMP_EXEC_SPV", NULL };
    for (int i = 0; v[i]; i++) unsetenv(v[i]);
    setenv("LAGFX_ARM64_COMPUTE", "1", 1);
}
static void env_dump(const char *mode) { setenv("LAGFX_ARM64_DUMP", "1", 1); if (mode) setenv("LAGFX_ARM64_DUMP_COMPUTE", mode, 1); }

typedef struct {
    bool table_204, src541, keep_run;   /* keep_run: do not close the capture run after the dispatch (several dispatches share one run and its budgets) */
    uint8_t surf_before[1 << 14], surf_after[1 << 14];
    uint8_t b0[512], b1[64];
    __typeof__(((lagfx_protocol_t *)0)->diag2.exec.cmp) cmp;
    uint64_t seg_unsupported, seg_unsup_type1;
} res_t;
static const surf_t S7 = { 7, 64, 16, 320, 40, 60, 61, 1, 0 };

/* one VTMTS dispatch (the margin test's case B shape: extents 2..11 x 3..12 over a 16x16 RGBA32Uint view of a 64x16 BGRA surface) */
static void run_dispatch(const uint8_t *lib, size_t ln, res_t *r) {
    surf_t s = S7;
    g_surf[0] = s; memset(&g_surf[1], 0, sizeof g_surf[1]);
    if (r->src541) { g_surf[1] = (surf_t){ 8, 16, 16, 64, 0, 62, 63, 1, 0x34323266u /* '422f' */ }; }
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    put_function(REF_FN, 0x300, VPN_LIB, lib, ln);
    put_tile_pipeline(REF_PIPE, 0x400, REF_FN);
    if (r->src541) put_mapped(REF_SRC, 0x000, 8, 541, 1, 16, 16); else put_texture(REF_SRC, 0x000, 16, 16, 115, 8, VPN_SRC);
    put_mapped(REF_DSTV, 0x100, 7, 123, 2, 16, 16);
    put_buffer_object(REF_B0, 0x200, 512, VPN_B0); put_buffer_object(REF_B1, 0x210, 64, VPN_B1);
    put_buffer_object(REF_B2, 0x220, 16, VPN_B2); put_buffer_object(REF_B3, 0x230, 128, VPN_B3);
    if (r->table_204) {
        uint8_t so[36] = {0}; w32(so, 3); w32(so + 4, 36); w32(so + 8, REF_SAMP); w32(so + 12, 0x84000000u | 1u | 1u << 2); wf(so + 20, 0.0f); wf(so + 24, 3.4028234e38f);
        va_write(VA_PAY + 0x500, so, sizeof so); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, sizeof so, VA_PAY + 0x500);
    }
    { uint16_t px[4] = { f2h(0.75f), f2h(0.625f), f2h(0.375f), f2h(1.0f) }; uint8_t sb[16 * 16 * 8]; for (int i = 0; i < 16 * 16; i++) memcpy(sb + 8 * i, px, 8); va_write((uint64_t)VPN_SRC << 14, sb, sizeof sb); }
    for (uint32_t i = 0; i < s.npages; i++) ((uint32_t *)(void *)(g_mem + ((uint64_t)s.list_pfn << 14)))[i] = ((s.pg_pfn0 + i) << 2) | 1u;
    memset(g_mem + ((uint64_t)s.pg_pfn0 << 14), SENT, (size_t)s.npages << 14);
    for (uint32_t y = 0; y < s.h; y++) memset(g_mem + ((uint64_t)s.pg_pfn0 << 14) + s.first + (uint64_t)y * s.row, 0x5A, s.w * 4u);
    memcpy(r->surf_before, g_mem + ((uint64_t)s.pg_pfn0 << 14), sizeof r->surf_before);
    memset(r->b0, 0, sizeof r->b0); memset(r->b1, 0, sizeof r->b1);
    uint8_t b3[128] = {0};
    w32(r->b0 + 0, 16); w32(r->b0 + 4, 16);
    wf(r->b0 + 32 + 0, 1.0f / 16.0f); wf(r->b0 + 32 + 12, 1.0f / 16.0f); wf(r->b0 + 32 + 16, 0.5f / 16.0f); wf(r->b0 + 32 + 20, 0.5f / 16.0f);
    wf(r->b1 + 16, 2.0f); wf(r->b1 + 20, 3.0f); wf(r->b1 + 24, 11.0f); wf(r->b1 + 28, 12.0f);
    va_write((uint64_t)VPN_B0 << 14, r->b0, sizeof r->b0); va_write((uint64_t)VPN_B1 << 14, r->b1, sizeof r->b1); va_write((uint64_t)VPN_B3 << 14, b3, sizeof b3);
    seg_begin(); seg_pipe(REF_PIPE);
    { uint32_t d = 0; rec(219, &d, 4); }
    { uint8_t rr[8 + 48]; w32(rr, 0); w32(rr + 4, 4); const uint32_t refs[4] = { REF_B0, REF_B1, REF_B2, REF_B3 }; for (int i = 0; i < 4; i++) w32(rr + 8 + 12 * i, refs[i]), w64(rr + 12 + 12 * i, 0); rec(203, rr, sizeof rr); }
    if (r->table_204) { uint8_t rr[12]; w32(rr, 0); w32(rr + 4, 1); w32(rr + 8, REF_SAMP); rec(204, rr, 12); }
    seg_tex2(REF_SRC, REF_DSTV);
    seg_dispatch(1, 1, 32, 32);
    const uint32_t res[6][2] = { { REF_SRC, 1 }, { REF_DSTV, 1 | 2 | 4 }, { REF_B0, 1 }, { REF_B1, 1 }, { REF_B2, 1 }, { REF_B3, 1 } };
    lagfx_a64_cmp_sampler_stats_reset();
    exec_compute(p, 1, res, 6);
    memcpy(&r->cmp, &p->diag2.exec.cmp, sizeof r->cmp);
    r->seg_unsupported = p->diag2.exec.run.seg_unsupported, r->seg_unsup_type1 = p->diag2.exec.run.seg_unsup_type[1];
    memcpy(r->surf_after, g_mem + ((uint64_t)s.pg_pfn0 << 14), sizeof r->surf_after);
    pfree(p);
    if (!r->keep_run) lagfx_a64_capture_end_run(NULL, "test");   /* closes the run (cap_end) like lagfx_device_free does */
}
/* tight rows y0.. of the 64x16 BGRA surface of a page image (guest layout: first 40, row 320) */
static void tight_rows(const uint8_t *pages, uint32_t y0, uint32_t n, uint8_t *out) { for (uint32_t y = 0; y < n; y++) memcpy(out + (size_t)y * 256u, pages + 40u + (size_t)(y0 + y) * 320u, 256u); }
static const lagfx_cap_csnap_t *find_snap(const lagfx_cap_t *c, uint32_t binding, const char *when, const char *scope, uint32_t y0) {
    for (size_t i = 0; i < c->ncsnaps; i++) { const lagfx_cap_csnap_t *s = &c->csnaps[i]; if (s->binding == binding && !strcmp(s->when, when) && !strcmp(s->scope, scope) && s->y0 == y0) return s; }
    return NULL;
}
static bool file_is(const lagfx_cap_t *c, const lagfx_cap_csnap_t *s, const uint8_t *want, size_t n) {
    size_t got = 0; uint8_t *d = lagfx_cap_read_file(c, s->file, &got);
    bool ok = d && got == n && !memcmp(d, want, n) && s->bytes == n && s->hash == lagfx_a64_hash64_fast(want, n);
    free(d);
    return ok;
}

static void test_off_invariance_and_roundtrip(const uint8_t *lib, size_t ln) {
    static res_t off, on;
    /* OFF: nothing recorded, no cap line */
    env_clear(); fresh_dir(); env_dump(NULL); unsetenv("LAGFX_ARM64_DUMP_COMPUTE");
    off.table_204 = on.table_204 = true;
    run_dispatch(lib, ln, &off);
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    T_CHECK(!c, "capture OFF wrote a cap_header / cap lines");
    if (c) lagfx_cap_free(c);
    T_CHECK(off.cmp.dispatches == 1 && off.cmp.mv_binds == 1 && !off.cmp.skip_tex, "OFF run did not dispatch");
    /* ON: the SAME dispatch */
    env_clear(); fresh_dir(); env_dump("vtmts");
    run_dispatch(lib, ln, &on);
    T_CHECK(!memcmp(off.surf_after, on.surf_after, sizeof off.surf_after), "OFF-invariance: guest surface pages differ between capture off and on");
    T_CHECK(off.cmp.dispatches == on.cmp.dispatches && off.cmp.groups == on.cmp.groups && off.cmp.mv_binds == on.cmp.mv_binds && off.cmp.mv_copy_in == on.cmp.mv_copy_in && off.cmp.mv_copy_out == on.cmp.mv_copy_out &&
            off.cmp.skip_tex == on.cmp.skip_tex && off.cmp.tex_binds == on.cmp.tex_binds && off.cmp.samp_binds == on.cmp.samp_binds && off.cmp.simg_binds == on.cmp.simg_binds && off.cmp.records == on.cmp.records,
            "OFF-invariance: compute counters differ");
    c = lagfx_cap_load(g_dir, NULL);
    T_CHECK(c && c->version == 1, "no loadable capture with LAGFX_ARM64_DUMP_COMPUTE=vtmts");
    if (!c) return;
    T_CHECK(c->ccap.present && !strcmp(c->ccap.mode, "vtmts") && c->ccap.max == (128ull << 20), "cap_ccfg: mode '%s' max %llu", c->ccap.mode, (unsigned long long)c->ccap.max);
    T_CHECK(c->ncdisps == 1 && c->ended, "cdisps %zu ended %d", c->ncdisps, c->ended);
    const lagfx_cap_cdisp_t *d = c->ncdisps ? &c->cdisps[0] : NULL;
    if (d) {
        printf("  cdisp: status=%s reason=%s kernel=%s fn=%s pipe_ref=%u grid=%u,%u,%u tg=%u,%u,%u nbuf=%u ntex=%u nsamp=%u spv_hash=%016llx lib_hash=%016llx\n", d->status, d->reason, d->kernel, d->fn, d->pipe_ref, d->grid[0], d->grid[1], d->grid[2], d->tg[0], d->tg[1], d->tg[2], d->nbuf, d->ntex, d->nsamp,
               (unsigned long long)d->spv_hash, (unsigned long long)d->lib_hash);
        T_CHECK(!strcmp(d->status, "ran") && !strcmp(d->reason, "ok") && strstr(d->fn, "VTMTS") && d->spv_hash && d->lib_hash && d->blob_hash, "cdisp status/kernel/hashes");
        T_CHECK(d->grid[0] == 1 && d->grid[1] == 1 && d->grid[2] == 1 && d->tg[0] == 32 && d->tg[1] == 32 && d->tg[2] == 1 && !d->threads && d->pipe_ref == REF_PIPE, "grid / threadgroup");
        T_CHECK(d->nbuf == 4 && d->ntex == 2 && d->nsamp == 2, "binding counts %u %u %u", d->nbuf, d->ntex, d->nsamp);
    }
    /* buffers: bytes + hash of the stored bytes */
    unsigned nb = 0;
    for (size_t i = 0; i < c->ncbufs; i++) {
        const lagfx_cap_cbuf_t *b = &c->cbufs[i];
        if (b->ref == REF_B0 || b->ref == REF_B1) {
            size_t got = 0; uint8_t *bytes = lagfx_cap_read_file(c, b->file, &got);
            const uint8_t *want = b->ref == REF_B0 ? on.b0 : on.b1; const size_t wn = b->ref == REF_B0 ? sizeof on.b0 : sizeof on.b1;
            T_CHECK(bytes && got >= wn && !memcmp(bytes, want, wn) && b->len == got && b->hash == lagfx_a64_hash64_fast(bytes, got) && !strcmp(b->note, "ok") && !b->writable, "buffer ref %u: got %zu want %zu len %llu hash %016llx note %s file %s", b->ref, got, wn, (unsigned long long)b->len, (unsigned long long)b->hash, b->note, b->file);
            free(bytes); nb++;
        }
    }
    T_CHECK(nb == 2, "buffer records for the constant buffers: %u", nb);
    /* textures: source (plain RGBA16F 16x16) and destination (mapping 7) */
    const lagfx_cap_ctex_t *ts = NULL, *td = NULL;
    for (size_t i = 0; i < c->nctexs; i++) { if (c->ctexs[i].ref == REF_SRC) ts = &c->ctexs[i]; if (c->ctexs[i].ref == REF_DSTV) td = &c->ctexs[i]; }
    T_CHECK(ts && td, "texture records");
    if (ts && td) {
        printf("  ctex dst: mapping=%u mtlfmt=%u vkfmt=%u %ux%u bpp=%u desc=%ux%u role=%s surf row=%llu first=%u alloc=%llu\n", td->mapping, td->mtlfmt, td->vkfmt, td->w, td->h, td->bpp, td->desc_w, td->desc_h, td->role, (unsigned long long)td->surf_row, td->surf_first, (unsigned long long)td->surf_alloc);
        T_CHECK(td->mapping == 7 && td->mtlfmt == 123 && td->w == 64 && td->h == 16 && td->bpp == 4 && td->desc_w == 16 && td->desc_h == 16 && !strcmp(td->role, "mview4") && td->surf_row == 320 && td->surf_first == 40 && td->surf_alloc == 320u * 16u, "destination layout");
        T_CHECK(ts->mtlfmt == 115 && ts->w == 16 && ts->h == 16 && ts->bpp == 8 && !strcmp(ts->role, "sampled"), "source description");
        const lagfx_cap_csnap_t *pre = find_snap(c, td->binding, "pre", "full", 0), *post = find_snap(c, td->binding, "post", "full", 0), *spre = find_snap(c, ts->binding, "pre", "full", 0);
        T_CHECK(pre && post && spre && !find_snap(c, ts->binding, "post", "full", 0), "snapshots: dst pre + post, src pre only");
        if (pre && post) {
            uint8_t want_pre[4096], want_post[4096]; tight_rows(on.surf_before, 0, 16, want_pre); tight_rows(on.surf_after, 0, 16, want_post);
            T_CHECK(file_is(c, pre, want_pre, sizeof want_pre), "dst pre snapshot != guest bytes before");
            T_CHECK(file_is(c, post, want_post, sizeof want_post), "dst post snapshot != guest bytes after");
            T_CHECK(memcmp(want_pre, want_post, sizeof want_pre), "the dispatch changed nothing?");
            /* the margin is observable: row 0 is outside the extents (T=3), so pre == post there */
            T_CHECK(!memcmp(want_pre, want_post, 256), "margin row 0 changed");
        }
        if (spre) { uint8_t sb[16 * 16 * 8]; uint16_t px[4] = { f2h(0.75f), f2h(0.625f), f2h(0.375f), f2h(1.0f) }; for (int i = 0; i < 16 * 16; i++) memcpy(sb + 8 * i, px, 8); T_CHECK(file_is(c, spre, sb, sizeof sb), "source pre snapshot"); }
    }
    /* samplers: inSmp0 from the table (raw payload + decoded), the second one unset */
    bool t_ok = false, u_ok = false;
    for (size_t i = 0; i < c->ncsamps; i++) {
        const lagfx_cap_csamp_t *q = &c->csamps[i];
        printf("  csamp binding=%u idx=%u source=%s table_ref=%u raw_len=%u decoded=%u min=%u mag=%u addr=%u,%u,%u border=%u unnorm=%u\n", q->binding, q->idx, q->source, q->table_ref, q->raw_len, q->decoded, q->min_f, q->mag_f, q->addr_u, q->addr_v, q->addr_w, q->border, q->unnorm);
        if (!strcmp(q->source, "table")) t_ok = q->table_ref == REF_SAMP && q->raw_len == 36 && q->nraw == 32 && q->raw[0] == 3 && q->decoded && q->min_f == 1 && q->mag_f == 1 && !q->unnorm;
        if (!strcmp(q->source, "default_unset")) u_ok = q->decoded && q->min_f == 1 && q->mag_f == 1;
    }
    T_CHECK(t_ok && u_ok, "sampler records: table %d default_unset %d", t_ok, u_ok);
    lagfx_a64_ccap_stats_t st; lagfx_a64_ccap_stats(&st);
    T_CHECK(c->ccap.recorded == 1 && c->ccap.ran == 1 && c->ccap.snap_full >= 3 && c->ccap.snap_skipped == 0, "cap_ccap_sum recorded %llu ran %llu full %llu skipped %llu", (unsigned long long)c->ccap.recorded, (unsigned long long)c->ccap.ran, (unsigned long long)c->ccap.snap_full, (unsigned long long)c->ccap.snap_skipped);
    lagfx_cap_free(c);
    puts("PASS: ccap: OFF writes nothing; ON = byte-identical guest memory and counters; kernel / grid / buffers / textures / pre+post surface bytes / sampler table round-trip through lagfx_cap_load");
}

static void test_budgets(const uint8_t *lib, size_t ln) {
    static res_t r;
    r.table_204 = true;
    /* (a) image budget too small for the destination: head / tail rows, exact bytes; the RENDER budget (1 byte) is not involved */
    env_clear(); fresh_dir(); env_dump("vtmts");
    setenv("LAGFX_ARM64_DUMP_COMPUTE_MAX", "5000", 1); setenv("LAGFX_ARM64_DUMP_COMPUTE_ROWS", "2", 1);
    setenv("LAGFX_ARM64_DUMP_DATA", "1", 1); setenv("LAGFX_ARM64_DUMP_DATA_MAX_TOTAL", "1", 1);
    run_dispatch(lib, ln, &r);
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    T_CHECK(c && c->ncdisps == 1 && c->ccap.max == 5000, "budget capture loads");
    if (c) {
        const lagfx_cap_ctex_t *td = NULL; for (size_t i = 0; i < c->nctexs; i++) if (c->ctexs[i].ref == REF_DSTV) td = &c->ctexs[i];
        const lagfx_cap_ctex_t *ts = NULL; for (size_t i = 0; i < c->nctexs; i++) if (c->ctexs[i].ref == REF_SRC) ts = &c->ctexs[i];
        if (td && ts) {
            T_CHECK(find_snap(c, ts->binding, "pre", "full", 0), "the small source still fits the image budget as a full snapshot");
            T_CHECK(!find_snap(c, td->binding, "pre", "full", 0) && !find_snap(c, td->binding, "post", "full", 0), "destination must not be a full snapshot over the budget");
            const lagfx_cap_csnap_t *h0 = find_snap(c, td->binding, "pre", "rows", 0), *t0 = find_snap(c, td->binding, "pre", "rows", 14), *h1 = find_snap(c, td->binding, "post", "rows", 0), *t1 = find_snap(c, td->binding, "post", "rows", 14);
            T_CHECK(h0 && t0 && h1 && t1, "head + tail bands pre and post");
            uint8_t w[512];
            if (h0) { tight_rows(r.surf_before, 0, 2, w); T_CHECK(h0->rows == 2 && file_is(c, h0, w, 512) && h0->full == 4096, "pre head rows"); }
            if (t0) { tight_rows(r.surf_before, 14, 2, w); T_CHECK(t0->rows == 2 && file_is(c, t0, w, 512), "pre tail rows"); }
            if (h1) { tight_rows(r.surf_after, 0, 2, w); T_CHECK(file_is(c, h1, w, 512), "post head rows"); }
            if (t1) { tight_rows(r.surf_after, 14, 2, w); T_CHECK(file_is(c, t1, w, 512), "post tail rows (inside the extents: changed by the kernel)"); }
        }
        T_CHECK(c->ccap.snap_rows >= 4 && c->ccap.bytes > 0, "sum: rows %llu bytes %llu", (unsigned long long)c->ccap.snap_rows, (unsigned long long)c->ccap.bytes);
        lagfx_cap_free(c);
    }
    /* the render capture's own budget is untouched by it: no render blob exists, nothing was charged */
    /* (b) both compute budgets exhausted: explicit markers, never silent */
    env_clear(); fresh_dir(); env_dump("vtmts");
    setenv("LAGFX_ARM64_DUMP_COMPUTE_MAX", "100", 1); setenv("LAGFX_ARM64_DUMP_COMPUTE_ROWS_MAX", "100", 1); setenv("LAGFX_ARM64_DUMP_COMPUTE_BUF_MAX", "8", 1); setenv("LAGFX_ARM64_DUMP_COMPUTE_BUF_TOTAL", "20", 1);
    run_dispatch(lib, ln, &r);
    c = lagfx_cap_load(g_dir, NULL);
    T_CHECK(c && c->ncdisps == 1 && !strcmp(c->cdisps[0].status, "ran"), "exhausted budgets: the dispatch itself is still recorded");
    if (c) {
        unsigned skipped_budget = 0, ok_snaps = 0;
        for (size_t i = 0; i < c->ncsnaps; i++) { if (!strcmp(c->csnaps[i].status, "skipped") && !strcmp(c->csnaps[i].reason, "budget") && !strcmp(c->csnaps[i].file, "-")) skipped_budget++; if (!strcmp(c->csnaps[i].status, "ok") && !strcmp(c->csnaps[i].scope, "desc")) ok_snaps++; }
        T_CHECK(skipped_budget >= 2, "explicit skipped(budget) markers: %u", skipped_budget);
        unsigned bb = 0, bok = 0; for (size_t i = 0; i < c->ncbufs; i++) { if (!strcmp(c->cbufs[i].note, "budget")) bb++; if (!strcmp(c->cbufs[i].note, "trunc")) bok++; }
        T_CHECK(bb >= 1 && bok >= 1, "buffer budget: %u budget markers, %u truncated-to-8-bytes stores", bb, bok);   /* BUF_MAX 8: a 512-byte buffer is stored as its first 8 bytes (trunc); BUF_TOTAL 20 runs out after two */
        T_CHECK(c->ccap.snap_skipped >= 2, "sum snap_skipped %llu", (unsigned long long)c->ccap.snap_skipped);
        (void)ok_snaps;
        lagfx_cap_free(c);
    }
    puts("PASS: ccap budgets: own image / rows / buffer budgets (render budget irrelevant), head+tail rows are exact, exhausted budgets leave explicit skipped(budget) markers");
}

static void test_skip_kernel(const uint8_t *lib, size_t ln) {
    static res_t base, sk, other;
    base.table_204 = sk.table_204 = other.table_204 = true;
    env_clear(); fresh_dir(); env_dump("vtmts");
    setenv("LAGFX_ARM64_COMPUTE_SKIP_KERNEL", "VTMTS", 1);
    run_dispatch(lib, ln, &sk);
    T_CHECK(sk.cmp.dispatches == 0 && sk.cmp.skip_tex == 1 && sk.cmp.skip_tex_why[LAGFX_A64_SKT_KERNEL_DIAG] == 1 && sk.cmp.mv_binds == 0, "skip kernel: dispatches %llu skip_tex %llu diag %llu", (unsigned long long)sk.cmp.dispatches, (unsigned long long)sk.cmp.skip_tex, (unsigned long long)sk.cmp.skip_tex_why[LAGFX_A64_SKT_KERNEL_DIAG]);
    uint64_t sum = 0; for (int w = 0; w < LAGFX_A64_SKT_COUNT; w++) sum += sk.cmp.skip_tex_why[w];
    T_CHECK(sum == sk.cmp.skip_tex, "sum of reasons %llu != skip_tex %llu", (unsigned long long)sum, (unsigned long long)sk.cmp.skip_tex);
    T_CHECK(!strcmp(lagfx_a64_cmp_skip_tex_name(LAGFX_A64_SKT_KERNEL_DIAG), "skip_kernel_diag"), "reason name");
    T_CHECK(!memcmp(sk.surf_before, sk.surf_after, sizeof sk.surf_before), "a skipped kernel must leave the surface untouched");
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    T_CHECK(c && c->ncdisps == 1 && !strcmp(c->cdisps[0].status, "skipped") && !strcmp(c->cdisps[0].reason, "skip_kernel_diag"), "the skipped dispatch is recorded as skipped / skip_kernel_diag (%s / %s)", c && c->ncdisps ? c->cdisps[0].status : "-", c && c->ncdisps ? c->cdisps[0].reason : "-");
    if (c) {
        T_CHECK(c->ncdisps == 1 && c->cdisps[0].nbuf == 4 && c->cdisps[0].ntex == 2 && c->cdisps[0].nsamp == 2, "bindings of a skipped dispatch are still described (%u %u %u)", c->cdisps[0].nbuf, c->cdisps[0].ntex, c->cdisps[0].nsamp);
        lagfx_cap_free(c);
    }
    /* a filter that does not match: the kernel runs exactly as without the switch */
    env_clear(); fresh_dir(); setenv("LAGFX_ARM64_COMPUTE_SKIP_KERNEL", "NOSUCHKERNEL", 1);
    run_dispatch(lib, ln, &other);
    env_clear(); fresh_dir();
    run_dispatch(lib, ln, &base);
    T_CHECK(other.cmp.dispatches == 1 && other.cmp.skip_tex == 0 && base.cmp.dispatches == 1, "non-matching filter: dispatches %llu", (unsigned long long)other.cmp.dispatches);
    T_CHECK(!memcmp(other.surf_after, base.surf_after, sizeof base.surf_after), "non-matching filter changed the output");
    T_CHECK(memcmp(base.surf_before, base.surf_after, sizeof base.surf_before), "the unfiltered kernel writes (so the skip test above is meaningful)");
    puts("PASS: LAGFX_ARM64_COMPUTE_SKIP_KERNEL: matching kernel skipped + counted (skip_kernel_diag, sum == skip_tex), surface untouched, record says skipped; non-matching filter = unchanged execution");
}

static void test_compute_off(const uint8_t *lib, size_t ln) {
    static res_t r; r.table_204 = true;
    env_clear(); fresh_dir(); setenv("LAGFX_ARM64_COMPUTE", "0", 1);
    run_dispatch(lib, ln, &r);
    T_CHECK(r.cmp.segments == 0 && r.cmp.dispatches == 0 && r.cmp.records == 0 && r.seg_unsupported == 1 && r.seg_unsup_type1 == 1, "COMPUTE=0: segments %llu dispatches %llu seg_unsupported %llu by_type[1] %llu", (unsigned long long)r.cmp.segments, (unsigned long long)r.cmp.dispatches, (unsigned long long)r.seg_unsupported, (unsigned long long)r.seg_unsup_type1);
    T_CHECK(!memcmp(r.surf_before, r.surf_after, sizeof r.surf_before), "COMPUTE=0 must not write the surface");
    puts("PASS: LAGFX_ARM64_COMPUTE=0: no compute segment runs (cmp.segments / dispatches 0), counted seg_unsupported = by_type[1(compute)] = 1, surface untouched");
}

static void test_src541(const uint8_t *lib, size_t ln) {
    static res_t r; r.table_204 = true; r.src541 = true;
    env_clear(); fresh_dir(); env_dump("vtmts");
    run_dispatch(lib, ln, &r);
    T_CHECK(r.cmp.dispatches == 0 && r.cmp.skip_tex == 1 && r.cmp.skip_tex_why[LAGFX_A64_SKT_PREPARE] == 1, "541 source: dispatches %llu skip_tex %llu prepare_sampled %llu", (unsigned long long)r.cmp.dispatches, (unsigned long long)r.cmp.skip_tex, (unsigned long long)r.cmp.skip_tex_why[LAGFX_A64_SKT_PREPARE]);
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    T_CHECK(c && c->ncdisps == 1 && !strcmp(c->cdisps[0].status, "skipped") && !strcmp(c->cdisps[0].reason, "skip_tex:prepare_sampled"), "reason %s", c && c->ncdisps ? c->cdisps[0].reason : "-");
    if (c) {
        const lagfx_cap_ctex_t *ts = NULL; for (size_t i = 0; i < c->nctexs; i++) if (c->ctexs[i].ref == REF_SRC) ts = &c->ctexs[i];
        T_CHECK(ts && ts->mtlfmt == 541 && ts->mapping == 8 && !strcmp(ts->role, "unresolved") && ts->surf_fourcc == 0x34323266u && !strcmp(ts->note, "prepare_sampled"), "541 source texture record (role %s fourcc %08x)", ts ? ts->role : "-", ts ? ts->surf_fourcc : 0);
        if (ts) {
            unsigned marker = 0, desc = 0;
            for (size_t i = 0; i < c->ncsnaps; i++) {
                const lagfx_cap_csnap_t *s = &c->csnaps[i];
                if (s->binding != ts->binding) continue;
                if (!strcmp(s->scope, "none") && !strcmp(s->status, "skipped") && !strcmp(s->reason, "unsupported_fmt_541")) marker++;
                if (!strcmp(s->scope, "desc") && !strcmp(s->status, "ok") && s->bytes == 0x70) {   /* the shell's raw descriptor (the fake shell returns 0x70 bytes), fourcc '422f' at +4 */
                    size_t n = 0; uint8_t *d = lagfx_cap_read_file(c, s->file, &n); desc += d && n == 0x70 && d[4] == 'f' && d[5] == '2' && d[6] == '2' && d[7] == '4'; free(d);
                }
            }
            T_CHECK(marker == 1 && desc == 1, "541 markers: unsupported_fmt_541 %u, raw descriptor %u", marker, desc);
        }
        lagfx_cap_free(c);
    }
    puts("PASS: ccap on a skipped dispatch: the 541 / '422f' source is recorded as unresolved with an explicit skipped(unsupported_fmt_541) marker and its raw surface descriptor");
}


/* The S26 budget pattern at 1:16200 scale, through the REAL writer in ONE capture run (docs/vtmts-capture-budget-check.md): source 16x16 RGBA16F = 2048 B, destination 64x16 BGRA = 4096 B, so one executed
 * dispatch costs src + dst pre + dst post = 10240 B. MAX = 20479 = "two pre+post pairs do not fit by a hair" (S26: 134 807 552 B needed against 134 217 728 B = 128 MiB).
 * 3 dispatches whose '422f' source cannot be prepared (S26: exec #15..#29) come first: they must cost no image bytes (the destination is never reached). */
static void sq_stats(int i, lagfx_a64_ccap_stats_t *st) { lagfx_a64_ccap_stats(st); printf("  dispatch %d: seen=%llu ran=%llu skipped=%llu full=%llu rows=%llu snap_skipped=%llu dup=%llu img=%llu rows_b=%llu\n", i, (unsigned long long)st->seen, (unsigned long long)st->ran, (unsigned long long)st->skipped, (unsigned long long)st->snap_full, (unsigned long long)st->snap_rows, (unsigned long long)st->snap_skipped, (unsigned long long)st->snap_dup, (unsigned long long)st->bytes_img, (unsigned long long)st->bytes_rows); }
static void test_sequence_budget(const uint8_t *lib, size_t ln) {
    static res_t r;
    r.table_204 = true; r.keep_run = true;
    env_clear(); fresh_dir(); env_dump("vtmts");
    setenv("LAGFX_ARM64_DUMP_COMPUTE_MAX", "20479", 1);
    lagfx_a64_ccap_stats_t st[6];
    for (int i = 0; i < 6; i++) { r.src541 = i < 3; run_dispatch(lib, ln, &r); sq_stats(i, &st[i]); }
    T_CHECK(st[2].seen == 3 && st[2].skipped == 3 && st[2].bytes_img == 0 && st[2].bytes_rows == 0 && st[2].snap_full == 0, "skipped-541 dispatches cost no image bytes (img %llu)", (unsigned long long)st[2].bytes_img);
    T_CHECK(st[3].ran == 1 && st[3].snap_full == 3 && st[3].bytes_img == 10240 && st[3].snap_rows == 0, "1st executed dispatch: src + dst pre + dst post all FULL (img %llu full %llu)", (unsigned long long)st[3].bytes_img, (unsigned long long)st[3].snap_full);
    T_CHECK(st[4].ran == 2 && st[4].snap_full == 5 && st[4].bytes_img == 16384 && st[4].snap_rows == 1 && st[4].bytes_rows == 4096, "2nd executed: src + dst pre full, dst post only rows (img %llu rows %llu)", (unsigned long long)st[4].bytes_img, (unsigned long long)st[4].bytes_rows);
    T_CHECK(st[5].ran == 3 && st[5].snap_full == 6 && st[5].bytes_img == 18432 && st[5].snap_rows == 3 && st[5].bytes_rows == 12288, "3rd executed: the destination is rows only, pre and post (img %llu rows %llu)", (unsigned long long)st[5].bytes_img, (unsigned long long)st[5].bytes_rows);
    lagfx_a64_capture_end_run(NULL, "test");
    puts("PASS: ccap budget sequence (real writer, scaled): skipped '422f' dispatches cost 0 bytes; 1st executed dispatch = full src + pre + post; the 2nd keeps pre but only rows for post; from the 3rd the destination is rows only");
}

/* LAGFX_ARM64_DUMP_COMPUTE_MARGIN=4 (diagnostic, default off): over-budget destinations = bottom 4 rows + right 4 columns, exact bytes; a repeated band is not charged again; unset = the head / tail rows of test_budgets. */
static void test_margin_bands(const uint8_t *lib, size_t ln) {
    static res_t r;
    r.table_204 = true; r.keep_run = true;
    env_clear(); fresh_dir(); env_dump("vtmts");
    setenv("LAGFX_ARM64_DUMP_COMPUTE_MAX", "4100", 1); setenv("LAGFX_ARM64_DUMP_COMPUTE_MARGIN", "4", 1);   /* two 2048 B sources fit, a 4096 B destination never does */
    lagfx_a64_ccap_stats_t st;
    for (int i = 0; i < 2; i++) { run_dispatch(lib, ln, &r); sq_stats(i, &st); }
    /* dispatch 1 stores pre rows 1024 + pre cols 256; its post bands (rows 12..15 / cols 60..63 lie outside the kernel's extents) and everything of dispatch 2 are repeats: 2 + 4 dups */
    T_CHECK(st.snap_full == 2 && st.bytes_img == 2 * 2048 && st.bytes_rows == 1280 && st.snap_dup == 6, "margin sums: full %llu img %llu rows_b %llu dup %llu (want 2 / 4096 / 1280 / 6)", (unsigned long long)st.snap_full, (unsigned long long)st.bytes_img, (unsigned long long)st.bytes_rows, (unsigned long long)st.snap_dup);
    lagfx_a64_capture_end_run(NULL, "test");
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    T_CHECK(c && c->ncdisps == 2, "margin capture loads (2 dispatches)");
    if (c) {
        const lagfx_cap_ctex_t *td = NULL; for (size_t i = 0; i < c->nctexs; i++) if (c->ctexs[i].ref == REF_DSTV) td = &c->ctexs[i];
        if (td) {
            T_CHECK(!find_snap(c, td->binding, "pre", "full", 0) && !find_snap(c, td->binding, "post", "full", 0) && !find_snap(c, td->binding, "pre", "rows", 0) && !find_snap(c, td->binding, "post", "rows", 0), "margin mode: no full snapshot and no head band of the destination");
            const lagfx_cap_csnap_t *rp = find_snap(c, td->binding, "pre", "rows", 12), *rq = find_snap(c, td->binding, "post", "rows", 12), *cp = find_snap(c, td->binding, "pre", "cols", 0), *cq = find_snap(c, td->binding, "post", "cols", 0);
            T_CHECK(rp && rq && cp && cq, "bottom-rows and right-columns bands, pre and post");
            uint8_t w[1024], cw[256];
            if (rp) { tight_rows(r.surf_before, 12, 4, w); T_CHECK(rp->rows == 4 && rp->bytes == 1024 && file_is(c, rp, w, 1024), "pre bottom rows"); }
            if (rq) { tight_rows(r.surf_after, 12, 4, w); T_CHECK(file_is(c, rq, w, 1024), "post bottom rows"); }
            for (int k = 0; k < 2; k++) {
                const lagfx_cap_csnap_t *q = k ? cq : cp; const uint8_t *pg = k ? r.surf_after : r.surf_before;
                if (!q) continue;
                for (uint32_t y = 0; y < 16; y++) memcpy(cw + 16u * y, pg + 40u + (size_t)y * 320u + 240u, 16);
                T_CHECK(q->x0 == 60 && q->cols == 4 && q->rows == 16 && q->bytes == 256 && file_is(c, q, cw, 256), "%s right columns x0=%u cols=%u", k ? "post" : "pre", q->x0, q->cols);
            }
        }
        lagfx_cap_free(c);
    }
    puts("PASS: ccap margin mode (LAGFX_ARM64_DUMP_COMPUTE_MARGIN): bottom rows + right columns of an over-budget destination, exact bytes; repeated bands cost nothing (dedup); no head band, no full destination");
}

/* LAGFX_ARM64_DUMP_COMPUTE_MARGIN=4 with the default image budget (diagnostic, default off): before the fix the 4 KB destination was stored whole (pre + post = 2 full snapshots per dispatch);
 * now only its bands are stored and the source (the sampled 16x16 RGBA16F texture, 2048 B) is stored whole for both dispatches. */
static void test_margin_keeps_sources(const uint8_t *lib, size_t ln) {
    static res_t r;
    r.table_204 = true; r.keep_run = true;
    env_clear(); fresh_dir(); env_dump("vtmts");
    setenv("LAGFX_ARM64_DUMP_COMPUTE_MARGIN", "4", 1);   /* no LAGFX_ARM64_DUMP_COMPUTE_MAX: the default 128 MiB image budget */
    lagfx_a64_ccap_stats_t st;
    for (int i = 0; i < 2; i++) { run_dispatch(lib, ln, &r); sq_stats(i, &st); }
    T_CHECK(st.snap_full == 2 && st.bytes_img == 2 * 2048, "margin + default budget: only the two sources are whole (full %llu img %llu; want 2 / 4096)", (unsigned long long)st.snap_full, (unsigned long long)st.bytes_img);
    T_CHECK(st.snap_dup == 6 && st.bytes_rows == 1280, "margin + default budget: destination bands as in test_margin_bands (rows_b %llu dup %llu; want 1280 / 6)", (unsigned long long)st.bytes_rows, (unsigned long long)st.snap_dup);
    lagfx_a64_capture_end_run(NULL, "test");
    lagfx_cap_t *c = lagfx_cap_load(g_dir, NULL);
    T_CHECK(c && c->ncdisps == 2, "margin + default budget capture loads (2 dispatches)");
    if (c) {
        const lagfx_cap_ctex_t *td = NULL, *ts = NULL;
        for (size_t i = 0; i < c->nctexs; i++) { if (c->ctexs[i].ref == REF_DSTV) td = &c->ctexs[i]; if (c->ctexs[i].ref == REF_SRC) ts = &c->ctexs[i]; }
        if (td && ts) {
            T_CHECK(!find_snap(c, td->binding, "pre", "full", 0) && !find_snap(c, td->binding, "post", "full", 0), "destination is never whole in margin mode (pre / post)");
            T_CHECK(find_snap(c, td->binding, "pre", "rows", 12) && find_snap(c, td->binding, "pre", "cols", 0), "destination bottom rows + right columns stored");
            const lagfx_cap_csnap_t *sp = find_snap(c, ts->binding, "pre", "full", 0);
            uint16_t px[4] = { f2h(0.75f), f2h(0.625f), f2h(0.375f), f2h(1.0f) }; uint8_t want[16 * 16 * 8];
            for (int i = 0; i < 16 * 16; i++) memcpy(want + 8 * i, px, 8);
            T_CHECK(sp && sp->bytes == 2048 && file_is(c, sp, want, sizeof want), "source pre snapshot is whole and exact (2048 B)");
        } else T_CHECK(0, "margin + default budget: destination / source records missing");
        lagfx_cap_free(c);
    }
    puts("PASS: ccap margin mode with the default image budget: the destination stays bands-only, the sampled source is stored whole and exact");
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1); setenv("LAGFX_ARM64_COMPUTE_TEX", "1", 1);
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    g_dev = make_device();
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    if (!g_dev->vk->have_storage_img_write) { puts("SKIP: device lacks unformatted storage image writes"); return 77; }
    size_t ln = 0; uint8_t *lib = slurp("real_vtmts_compute_s23.metallib", &ln);
    if (!lib) { puts("SKIP: fixture real_vtmts_compute_s23.metallib missing"); return 77; }
    test_off_invariance_and_roundtrip(lib, ln);
    test_budgets(lib, ln);
    test_skip_kernel(lib, ln);
    test_compute_off(lib, ln);
    test_src541(lib, ln);
    test_sequence_budget(lib, ln);
    test_margin_bands(lib, ln);
    test_margin_keeps_sources(lib, ln);
    return rc_all;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
