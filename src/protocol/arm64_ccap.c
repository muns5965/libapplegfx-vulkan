/*
 * libapplegfx-vulkan — compute DISPATCH capture (see arm64_ccap.h, docs/vtmts-capture-extension.md). Diagnostic, observation only, default OFF.
 */
#include "arm64_ccap.h"
#include "arm64_capture_rec.h"
#include "arm64_pipeline.h"
#include "../common/log.h"

#include <ctype.h>
#include <pthread.h>
#include <stdarg.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ pure part ---- */
static bool ci_contains(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    const size_t nl = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < nl && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return true;
    }
    return false;
}
int lagfx_a64_ccap_mode(char *filter, size_t n) {
    if (filter && n) filter[0] = 0;
    const char *e = getenv("LAGFX_ARM64_DUMP_COMPUTE");
    if (!e || !e[0] || (e[0] == '0' && !e[1])) return 0;
    if (!strcasecmp(e, "all")) return 2;
    if (filter && n) snprintf(filter, n, "%s", (e[0] == '1' && !e[1]) ? "VTMTS" : e);
    return 1;
}
bool lagfx_a64_ccap_name_match(int mode, const char *filter, const char *entry, const char *fn) {
    if (mode == 2) return true;
    if (mode != 1 || !filter) return false;
    return ci_contains(entry, filter) || ci_contains(fn, filter);
}
bool lagfx_a64_cmp_skip_kernel_match(const char *entry, const char *fn, char *filter_out, size_t n) {
    const char *e = getenv("LAGFX_ARM64_COMPUTE_SKIP_KERNEL");
    if (!e || !e[0]) return false;
    if (filter_out && n) snprintf(filter_out, n, "%s", e);
    return ci_contains(entry, e) || ci_contains(fn, e);
}

#ifdef LAGFX_HAVE_VULKAN
/* ------------------------------------------------------------------ state ---- */
#define MAXD 256u          /* dispatches recorded per exec */
#define MAXB 16u           /* buffer bindings per dispatch */
#define MAXT 8u            /* texture bindings */
#define MAXS 8u            /* sampler bindings */
#define MAXSN 7u           /* snapshots per texture: pre (full | head + tail | none), raw planes / desc, post (full | head + tail) */

static uint64_t envu(const char *name, uint64_t def) {
    const char *e = getenv(name);
    if (!e || !e[0]) return def;
    char *end = NULL; unsigned long long v = strtoull(e, &end, 0);
    return end && !*end && v ? v : def;
}
static uint64_t cfg_max_img(void) { return envu("LAGFX_ARM64_DUMP_COMPUTE_MAX", 128ull << 20); }
static uint64_t cfg_max_rows(void) { return envu("LAGFX_ARM64_DUMP_COMPUTE_ROWS_MAX", 64ull << 20); }
static uint64_t cfg_rows(void) { return envu("LAGFX_ARM64_DUMP_COMPUTE_ROWS", 64); }
static uint64_t cfg_buf_max(void) { return envu("LAGFX_ARM64_DUMP_COMPUTE_BUF_MAX", 64ull << 10); }
static uint64_t cfg_buf_total(void) { return envu("LAGFX_ARM64_DUMP_COMPUTE_BUF_TOTAL", 32ull << 20); }
/* LAGFX_ARM64_DUMP_COMPUTE_MARGIN=<K> (default unset / 0 = OFF = behaviour unchanged): a DESTINATION (stored / mview4) snapshot that does not fit the image budget is kept as its
 * bottom K rows + right K columns (the margins the kernel's extents leave untouched) instead of head + tail rows; "1" = K 32. Bands identical to one already stored are not charged again. */
static uint32_t cfg_margin(void) { const uint64_t v = envu("LAGFX_ARM64_DUMP_COMPUTE_MARGIN", 0); return v == 1 ? 32u : v > 0x7fffffffull ? 0x7fffffffu : (uint32_t)v; }

static struct {
    pthread_mutex_t mu;
    uint64_t img_used, rows_used, buf_used;     /* bytes TAKEN (snapshots recorded), against the three budgets */
    uint32_t next_disp, next_exec; bool cfg_written;
    uint64_t band_hash[512]; uint32_t nband;    /* margin mode: hashes of the bands stored so far (a repeated band costs nothing) */
    lagfx_a64_ccap_stats_t st;
} G = { .mu = PTHREAD_MUTEX_INITIALIZER };
void lagfx_a64_ccap_reset(void) { pthread_mutex_lock(&G.mu); pthread_mutex_t m = G.mu; memset(&G, 0, sizeof G); G.mu = m; pthread_mutex_unlock(&G.mu); }
void lagfx_a64_ccap_stats(lagfx_a64_ccap_stats_t *o) { pthread_mutex_lock(&G.mu); *o = G.st; pthread_mutex_unlock(&G.mu); }

typedef struct {
    bool ok; char scope[12], when[5], reason[48]; uint32_t y0, rows, x0, cols; uint64_t bytes, full;
    const uint8_t *data; uint8_t *own;   /* data: the exec's snapshot buffer (valid until the finish hook returns) or own (a copy owned here) */
} csn_t;
typedef struct {
    uint32_t binding, idx, ref; uint64_t gen, off, length; bool writable; char note[48];
    lagfx_a64_obj_t *o; csn_t pre, post; bool have_post;
} cb_t;
typedef struct {
    uint32_t binding, idx, ref, mapping, mtlfmt, vkfmt, w, h, bpp, desc_w, desc_h; uint64_t gen; int role; char note[48];
    bool has_info; lagfx_a64_mapped_info_t mi; uint64_t mip_row; bool is_mapped;
    lagfx_a64_obj_t *o; csn_t sn[MAXSN]; uint32_t nsn; bool pre_done;
} ct_t;
typedef struct { uint32_t binding, idx; lagfx_a64_ccap_samp_t s; } cs_t;
typedef struct {
    char entry[48], fn[64]; uint64_t spv_hash, blob_hash, lib_hash; uint32_t pipe_ref, task, dispatch_type, seq; uint64_t n[3], tg[3]; bool threads;
    bool ended, ran; char reason[48]; bool pre_done, post_done;
    cb_t b[MAXB]; uint32_t nb; ct_t t[MAXT]; uint32_t nt; cs_t s[MAXS]; uint32_t ns;
} cd_t;
struct lagfx_a64_ccap { lagfx_protocol_t *p; lagfx_a64_rexec_t *x; uint32_t task, exec; cd_t *d[MAXD]; uint32_t nd, seq; };

static void snap_free(csn_t *s) { free(s->own); s->own = NULL; s->data = NULL; }
static void cd_free(cd_t *d) {
    for (uint32_t i = 0; i < d->nb; i++) snap_free(&d->b[i].pre), snap_free(&d->b[i].post);
    for (uint32_t i = 0; i < d->nt; i++) for (uint32_t k = 0; k < d->t[i].nsn; k++) snap_free(&d->t[i].sn[k]);
    free(d);
}
static void cc_free(lagfx_a64_ccap_t *c) { if (!c) return; for (uint32_t i = 0; i < c->nd; i++) cd_free(c->d[i]); free(c); }

/* ------------------------------------------------------------------ writing (finish hook) ---- */
static void line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void line(const char *fmt, ...) {
    char l[3000];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(l, sizeof l, fmt, ap);
    va_end(ap);
    if (n > 0) lagfx_a64_capture_line(l);
}
/* writes the bytes of s (if any) as a ccap_<hash>.bin file; fills file / hash; returns false (and sets reason) when the write failed */
static bool put(csn_t *s, char *file, size_t fn, uint64_t *hash) {
    snprintf(file, fn, "-"); *hash = 0;
    if (!s->ok || !s->data || !s->bytes) return false;
    bool existed = false;
    if (lagfx_a64_capture_put_named("ccap_", s->data, s->bytes, file, fn, hash, &existed) != 0) { snprintf(file, fn, "-"); snprintf(s->reason, sizeof s->reason, "write_failed"); return false; }
    if (!existed) { pthread_mutex_lock(&G.mu); G.st.files_written++; pthread_mutex_unlock(&G.mu); }
    return true;
}
static const char *role_name(int r) { return r == LAGFX_A64_CCAP_ROLE_SAMPLED ? "sampled" : r == LAGFX_A64_CCAP_ROLE_STORED ? "stored" : r == LAGFX_A64_CCAP_ROLE_MVIEW4 ? "mview4" : "unresolved"; }
static const char *src_name(int s) { static const char *const n[] = { "table", "constexpr", "default_unset", "default_unreadable", "default_cache_full", "default_state" }; return s >= 0 && s < 6 ? n[s] : "?"; }

static void emit_snap(uint32_t disp, uint32_t binding, const ct_t *t, csn_t *s) {
    char file[96], xs[48]; uint64_t h; bool ok = put(s, file, sizeof file, &h);
    snprintf(xs, sizeof xs, " x0=%u cols=%u", s->x0, s->cols);   /* column band (margin mode only): the extra keys; absent on every other record */
    line("cap_csnap disp=%u binding=%u when=%s scope=%s status=%s reason=%s y0=%u rows=%u w=%u h=%u bpp=%u bytes=%llu full=%llu hash=%016llx file=%s%s",
         disp, binding, s->when, s->scope, ok ? "ok" : "skipped", ok ? "-" : (s->reason[0] ? s->reason : "none"), s->y0, s->rows, t ? t->w : 0u, t ? t->h : 0u, t ? t->bpp : 0u,
         (unsigned long long)(ok ? s->bytes : 0u), (unsigned long long)s->full, (unsigned long long)h, file, s->cols ? xs : "");
}
static void write_exec(lagfx_a64_ccap_t *c) {
    lagfx_a64_capture_header();
    pthread_mutex_lock(&G.mu);
    if (!G.cfg_written) {
        G.cfg_written = true;
        char f[64]; int m = lagfx_a64_ccap_mode(f, sizeof f);
        const char *sk = getenv("LAGFX_ARM64_COMPUTE_SKIP_KERNEL");
        char mg[24] = ""; if (cfg_margin()) snprintf(mg, sizeof mg, " margin=%u", cfg_margin());   /* only when the diagnostic is on: the default line is unchanged */
        line("cap_ccfg dump=%s max=%llu rows=%llu rows_max=%llu buf_max=%llu buf_total=%llu skip_kernel=%s%s (cap_c* records: docs/vtmts-capture-extension.md; own budgets, separate from the render capture)",
             m == 2 ? "all" : f, (unsigned long long)cfg_max_img(), (unsigned long long)cfg_rows(), (unsigned long long)cfg_max_rows(), (unsigned long long)cfg_buf_max(), (unsigned long long)cfg_buf_total(), sk && sk[0] ? sk : "-", mg);
    }
    pthread_mutex_unlock(&G.mu);
    uint32_t ran = 0, skipped = 0;
    for (uint32_t i = 0; i < c->nd; i++) {
        cd_t *d = c->d[i];
        pthread_mutex_lock(&G.mu); const uint32_t id = ++G.next_disp; pthread_mutex_unlock(&G.mu);
        d->ran ? ran++ : skipped++;
        line("cap_cdisp id=%u exec=%u task=%u seq=%u status=%s reason=%s kernel=%s fn=%s spv_hash=%016llx blob_hash=%016llx lib_hash=%016llx pipe_ref=%u grid=%llu,%llu,%llu tg=%llu,%llu,%llu threads=%u dispatch_type=%u nbuf=%u ntex=%u nsamp=%u",
             id, c->exec, c->task, d->seq, d->ran ? "ran" : "skipped", d->reason[0] ? d->reason : "ok", d->entry[0] ? d->entry : "-", d->fn[0] ? d->fn : "-", (unsigned long long)d->spv_hash, (unsigned long long)d->blob_hash, (unsigned long long)d->lib_hash,
             d->pipe_ref, (unsigned long long)d->n[0], (unsigned long long)d->n[1], (unsigned long long)d->n[2], (unsigned long long)d->tg[0], (unsigned long long)d->tg[1], (unsigned long long)d->tg[2], d->threads, d->dispatch_type, d->nb, d->nt, d->ns);
        for (uint32_t b = 0; b < d->nb; b++) {
            cb_t *q = &d->b[b];
            for (int w = 0; w < 2; w++) {
                csn_t *s = w ? &q->post : &q->pre;
                if (w && !q->have_post) break;
                char file[96]; uint64_t h; bool ok = put(s, file, sizeof file, &h);
                line("cap_cbuf disp=%u binding=%u idx=%u ref=%u gen=%llu off=%llu length=%llu writable=%u when=%s len=%llu hash=%016llx file=%s note=%s",
                     id, q->binding, q->idx, q->ref, (unsigned long long)q->gen, (unsigned long long)q->off, (unsigned long long)q->length, q->writable, w ? "post" : "pre", (unsigned long long)(ok ? s->bytes : 0u), (unsigned long long)h, file,
                     ok ? (s->bytes < s->full ? "trunc" : "ok") : (s->reason[0] ? s->reason : q->note[0] ? q->note : "none"));
            }
        }
        for (uint32_t t = 0; t < d->nt; t++) {
            ct_t *q = &d->t[t];
            const lagfx_a64_mapped_info_t *mi = q->has_info ? &q->mi : NULL;
            line("cap_ctex disp=%u binding=%u idx=%u ref=%u gen=%llu mapping=%u mtlfmt=%u vkfmt=%u w=%u h=%u bpp=%u desc_w=%u desc_h=%u role=%s plane=%u surf_fourcc=%08x surf_w=%u surf_h=%u surf_row=%llu surf_first=%u surf_alloc=%llu c_first=%u c_row=%llu note=%s",
                 id, q->binding, q->idx, q->ref, (unsigned long long)q->gen, q->mapping, q->mtlfmt, q->vkfmt, q->w, q->h, q->bpp, q->desc_w, q->desc_h, role_name(q->role), mi ? mi->plane : 0u, mi ? mi->fourcc : 0u, mi ? mi->surf_w : 0u, mi ? mi->surf_h : 0u,
                 (unsigned long long)(mi ? mi->row_bytes : q->mip_row), mi ? mi->first_offset : 0u, (unsigned long long)(mi ? mi->alloc : 0u), mi ? mi->c_first_offset : 0u, (unsigned long long)(mi ? mi->c_row_bytes : 0u), q->note[0] ? q->note : "-");
            for (uint32_t k = 0; k < q->nsn; k++) emit_snap(id, q->binding, q, &q->sn[k]);
        }
        for (uint32_t s = 0; s < d->ns; s++) {
            const lagfx_a64_ccap_samp_t *q = &d->s[s].s; char hx[70]; for (uint32_t k = 0; k < q->nraw && k < 32u; k++) snprintf(hx + 2u * k, sizeof hx - 2u * k, "%02x", q->raw[k]);
            if (!q->nraw) hx[0] = 0;
            line("cap_csamp disp=%u binding=%u idx=%u source=%s table_ref=%u raw_len=%u raw_hex=%s decoded=%u min=%u mag=%u mip=%u addr_u=%u addr_v=%u addr_w=%u border=%u unnorm=%u aniso=%u lod_min=%.9g lod_max=%.9g",
                 id, d->s[s].binding, d->s[s].idx, src_name(q->source), q->table_ref, q->raw_len, hx[0] ? hx : "-", q->decoded, q->min_f, q->mag_f, q->mip_f, q->addr_u, q->addr_v, q->addr_w, q->border, q->unnorm, q->aniso, (double)q->lod_min, (double)q->lod_max);
        }
    }
    pthread_mutex_lock(&G.mu);
    const lagfx_a64_ccap_stats_t st = G.st;
    pthread_mutex_unlock(&G.mu);
    line("cap_ccap_sum seen=%llu recorded=%llu ran=%llu skipped=%llu snap_full=%llu snap_rows=%llu snap_skipped=%llu bytes=%llu bytes_img=%llu bytes_rows=%llu bytes_buf=%llu max=%llu rows_max=%llu buf_total=%llu lost_execs=%llu",
         (unsigned long long)st.seen, (unsigned long long)st.recorded, (unsigned long long)st.ran, (unsigned long long)st.skipped, (unsigned long long)st.snap_full, (unsigned long long)st.snap_rows, (unsigned long long)st.snap_skipped,
         (unsigned long long)(st.bytes_img + st.bytes_rows + st.bytes_buf), (unsigned long long)st.bytes_img, (unsigned long long)st.bytes_rows, (unsigned long long)st.bytes_buf, (unsigned long long)cfg_max_img(), (unsigned long long)cfg_max_rows(), (unsigned long long)cfg_buf_total(), (unsigned long long)st.lost_execs);
    LAGFX_LOG("g7-ccap: exec=%u task=%u dispatches=%u ran=%u skipped=%u run_totals[snap_full=%llu snap_rows=%llu snap_skipped=%llu bytes_img=%llu/%llu bytes_rows=%llu/%llu bytes_buf=%llu/%llu files=%llu] (compute dispatch capture; own budgets, separate from the render capture)",
              c->exec, c->task, c->nd, ran, skipped, (unsigned long long)st.snap_full, (unsigned long long)st.snap_rows, (unsigned long long)st.snap_skipped, (unsigned long long)st.bytes_img, (unsigned long long)cfg_max_img(),
              (unsigned long long)st.bytes_rows, (unsigned long long)cfg_max_rows(), (unsigned long long)st.bytes_buf, (unsigned long long)cfg_buf_total(), (unsigned long long)st.files_written);
}
static void on_finish(void *ctx, bool done) {
    lagfx_a64_ccap_t *c = ctx;
    if (done && lagfx_a64_capture_sink_ready()) write_exec(c);
    else if (!done) { pthread_mutex_lock(&G.mu); G.st.lost_execs++; pthread_mutex_unlock(&G.mu); LAGFX_LOG("g7-ccap: exec=%u dropped without finishing (%u dispatches not written)", c->exec, c->nd); }
    cc_free(c);
}

/* ------------------------------------------------------------------ record side ---- */
lagfx_a64_ccap_t *lagfx_a64_ccap_exec(lagfx_protocol_t *p, lagfx_a64_rexec_t *x, uint32_t task, const char *entry, const char *fn) {
    char f[64]; const int m = lagfx_a64_ccap_mode(f, sizeof f);
    if (!m || !p || !x || !lagfx_a64_ccap_name_match(m, f, entry, fn) || !lagfx_a64_capture_sink_ready()) return NULL;
    lagfx_a64_ccap_t *c = lagfx_a64_res_ccap_get(x);
    if (c) return c;
    lagfx_a64_capture_run_check();
    c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->p = p, c->x = x, c->task = task;
    pthread_mutex_lock(&G.mu); c->exec = ++G.next_exec; pthread_mutex_unlock(&G.mu);
    lagfx_a64_res_ccap_set(x, c);
    lagfx_a64_res_set_finish_hook3(x, on_finish, c);
    return c;
}
int lagfx_a64_ccap_begin(lagfx_a64_ccap_t *c, const lagfx_a64_ccap_kernel_t *k) {
    if (!c || !k) return -1;
    pthread_mutex_lock(&G.mu); G.st.seen++; pthread_mutex_unlock(&G.mu);
    if (c->nd >= MAXD) return -1;
    cd_t *d = calloc(1, sizeof *d);
    if (!d) return -1;
    snprintf(d->entry, sizeof d->entry, "%s", k->entry ? k->entry : ""), snprintf(d->fn, sizeof d->fn, "%s", k->fn ? k->fn : "");
    d->spv_hash = k->spv_hash, d->blob_hash = k->blob_hash, d->lib_hash = k->lib_hash, d->pipe_ref = k->pipe_ref, d->task = k->task, d->dispatch_type = k->dispatch_type, d->threads = k->threads, d->seq = ++c->seq;
    memcpy(d->n, k->n, sizeof d->n), memcpy(d->tg, k->tg, sizeof d->tg);
    c->d[c->nd] = d;
    pthread_mutex_lock(&G.mu); G.st.recorded++; pthread_mutex_unlock(&G.mu);
    return (int)c->nd++;
}
static cd_t *get(lagfx_a64_ccap_t *c, int d) { return c && d >= 0 && (uint32_t)d < c->nd ? c->d[d] : NULL; }
void lagfx_a64_ccap_obs_buf(lagfx_a64_ccap_t *c, int di, uint32_t binding, uint32_t idx, uint32_t ref, lagfx_a64_obj_t *o, uint64_t off, bool writable, const char *note) {
    cd_t *d = get(c, di);
    if (!d || d->nb >= MAXB) return;
    cb_t *b = &d->b[d->nb++];
    b->binding = binding, b->idx = idx, b->ref = ref, b->off = off, b->writable = writable, b->o = o;
    if (o) b->gen = o->gen, b->length = o->length;
    snprintf(b->note, sizeof b->note, "%s", note ? note : "");
}
void lagfx_a64_ccap_obs_tex(lagfx_a64_ccap_t *c, int di, uint32_t binding, uint32_t idx, uint32_t ref, lagfx_a64_obj_t *o, int role, const char *note) {
    cd_t *d = get(c, di);
    if (!d || d->nt >= MAXT) return;
    ct_t *t = &d->t[d->nt++];
    t->binding = binding, t->idx = idx, t->ref = ref, t->role = role, t->o = o;
    snprintf(t->note, sizeof t->note, "%s", note ? note : "");
    if (o) {
        t->gen = o->gen, t->mapping = o->mapping, t->mtlfmt = o->mtl_format, t->vkfmt = (uint32_t)o->format, t->w = o->width, t->h = o->height, t->bpp = o->bpp, t->desc_w = o->mdesc_w, t->desc_h = o->mdesc_h, t->mip_row = o->mip[0].row;
        t->is_mapped = o->ms != NULL;
    }
    if (!o || t->is_mapped) {   /* the guest side of a mapped surface: layout from the shell's descriptor (a pure read; the object is not touched) */
        t->has_info = lagfx_a64_res_mapped_info(c->x, ref, o, &t->mi);
        if (t->has_info && !o) t->mapping = t->mi.mapping, t->mtlfmt = t->mi.mtl_fmt;   /* an undecodable layout is still covered by the raw descriptor snapshot (scope desc) */
    }
}
void lagfx_a64_ccap_obs_samp(lagfx_a64_ccap_t *c, int di, uint32_t binding, uint32_t idx, const lagfx_a64_ccap_samp_t *s) {
    cd_t *d = get(c, di);
    if (!d || !s || d->ns >= MAXS) return;
    d->s[d->ns].binding = binding, d->s[d->ns].idx = idx, d->s[d->ns].s = *s, d->ns++;
}

static csn_t *sn_add(ct_t *t, const char *when, const char *scope) {
    if (t->nsn >= MAXSN) return NULL;
    csn_t *s = &t->sn[t->nsn++];
    memset(s, 0, sizeof *s);
    snprintf(s->when, sizeof s->when, "%s", when), snprintf(s->scope, sizeof s->scope, "%s", scope);
    return s;
}
static void sn_skip(csn_t *s, const char *why) { s->ok = false; snprintf(s->reason, sizeof s->reason, "%s", why); pthread_mutex_lock(&G.mu); G.st.snap_skipped++; pthread_mutex_unlock(&G.mu); }
/* one image snapshot of o (tight level 0): the whole image if the image budget allows, else the head + tail bands (row budget), else a marker */
static void tex_snap(lagfx_a64_ccap_t *c, ct_t *t, lagfx_a64_obj_t *o, const char *when, bool dst) {
    csn_t *s = sn_add(t, when, "full");
    if (!s) return;
    const uint64_t full = (uint64_t)o->width * o->height * o->bpp;
    s->full = full;
    if (o->kind != LAGFX_A64_TEXTURE || o->ds_aspects || o->samples_req > 1u || !o->img || o->img_type == VK_IMAGE_TYPE_3D || !o->width || !o->height || !o->bpp) { sn_skip(s, "unsupported_format"); return; }
    /* margin mode (LAGFX_ARM64_DUMP_COMPUTE_MARGIN, default off): a destination that the margin rule covers is never stored whole, so its ~1 MB of bands
     * (and not 33 MB per skipped dispatch) leaves the image budget to the sources (the mapped 512x512 texture the ran dispatches sample); off = unchanged */
    const uint32_t M = cfg_margin();
    const bool mg = dst && M && 2ull * M < o->height && 2ull * M < o->width;
    pthread_mutex_lock(&G.mu); const bool fit = !mg && G.img_used + full <= cfg_max_img(); pthread_mutex_unlock(&G.mu);
    lagfx_a64_snap_t sp;
    if (fit) {
        if (!lagfx_a64_res_snap_texture(c->x, o, true, full, &sp) || sp.bytes != full) { sn_skip(s, "readback_failed"); return; }
        s->ok = true, s->data = sp.data, s->bytes = sp.bytes, s->y0 = 0, s->rows = o->height;
        pthread_mutex_lock(&G.mu); G.img_used += full; G.st.bytes_img += full; G.st.snap_full++; pthread_mutex_unlock(&G.mu);
        return;
    }
    if (mg) {   /* margin mode: the bottom M rows + the right M columns of the destination */
        const uint32_t x0s[2] = { 0, o->width - M }, y0s[2] = { o->height - M, 0 }, ws[2] = { o->width, M }, hs[2] = { M, o->height };
        for (int b = 0; b < 2; b++) {
            csn_t *q = b ? sn_add(t, when, "cols") : s;
            if (!q) return;
            snprintf(q->scope, sizeof q->scope, "%s", b ? "cols" : "rows");
            q->full = full, q->y0 = y0s[b], q->rows = hs[b], q->x0 = x0s[b], q->cols = b ? M : 0;
            lagfx_a64_snap_t bp;
            if (!lagfx_a64_res_snap_texture_rect(c->x, o, x0s[b], y0s[b], ws[b], hs[b], &bp)) { sn_skip(q, "readback_failed"); continue; }
            const uint64_t hsh = lagfx_a64_hash64_fast(bp.data, bp.bytes);
            pthread_mutex_lock(&G.mu);
            bool dup = false; for (uint32_t i = 0; i < G.nband && !dup; i++) dup = G.band_hash[i] == hsh;
            const bool bfit = dup || G.rows_used + bp.bytes <= cfg_max_rows();
            if (bfit) {
                if (dup) G.st.snap_dup++; else { G.rows_used += bp.bytes; G.st.bytes_rows += bp.bytes; if (G.nband < sizeof G.band_hash / sizeof G.band_hash[0]) G.band_hash[G.nband++] = hsh; }
                G.st.snap_rows++;
            }
            pthread_mutex_unlock(&G.mu);
            if (!bfit) { sn_skip(q, "budget"); continue; }
            q->ok = true, q->data = bp.data, q->bytes = bp.bytes;
        }
        return;
    }
    snprintf(s->scope, sizeof s->scope, "rows");   /* over the image budget: the first and the last K rows */
    uint32_t K = (uint32_t)cfg_rows(); if (K > o->height) K = o->height;
    const bool whole = 2ull * K >= o->height;
    const uint64_t need = whole ? full : 2ull * K * o->width * o->bpp;
    pthread_mutex_lock(&G.mu); const bool rfit = G.rows_used + need <= cfg_max_rows(); pthread_mutex_unlock(&G.mu);
    if (!rfit || !K) { sn_skip(s, "budget"); return; }
    const uint32_t y0s[2] = { 0, whole ? 0u : o->height - K }, rws[2] = { whole ? o->height : K, whole ? 0u : K };
    for (int b = 0; b < 2; b++) {
        if (!rws[b]) break;
        csn_t *q = b ? sn_add(t, when, "rows") : s;
        if (!q) return;
        q->full = full, q->y0 = y0s[b], q->rows = rws[b];
        if (!lagfx_a64_res_snap_texture_rows(c->x, o, y0s[b], rws[b], &sp)) { sn_skip(q, "readback_failed"); continue; }
        q->ok = true, q->data = sp.data, q->bytes = sp.bytes;
        pthread_mutex_lock(&G.mu); G.rows_used += sp.bytes; G.st.bytes_rows += sp.bytes; G.st.snap_rows++; pthread_mutex_unlock(&G.mu);
    }
}
static void own_copy(csn_t *s, const void *src, uint64_t n) { s->own = malloc((size_t)n); if (s->own) memcpy(s->own, src, (size_t)n), s->data = s->own, s->bytes = n, s->ok = true; }
static void buf_snap(lagfx_a64_ccap_t *c, cb_t *b, csn_t *s, const char *when) {
    (void)when;
    snprintf(s->scope, sizeof s->scope, "buf");
    const lagfx_a64_obj_t *o = b->o;
    if (!o || o->kind != LAGFX_A64_BUFFER || !o->buf) { snprintf(s->reason, sizeof s->reason, "%s", b->note[0] ? b->note : "no_object"); return; }
    uint64_t want = o->length > b->off ? o->length - b->off : 0; if (want > cfg_buf_max()) want = cfg_buf_max();
    s->full = o->length > b->off ? o->length - b->off : 0;
    pthread_mutex_lock(&G.mu); const bool fit = G.buf_used + want <= cfg_buf_total(); pthread_mutex_unlock(&G.mu);
    if (!want || !fit) { snprintf(s->reason, sizeof s->reason, "%s", want ? "budget" : "empty"); pthread_mutex_lock(&G.mu); G.st.snap_skipped++; pthread_mutex_unlock(&G.mu); return; }
    lagfx_a64_snap_t sp;
    if (!lagfx_a64_res_snap_buffer(c->x, b->o, b->off, want, &sp)) { snprintf(s->reason, sizeof s->reason, "readback_failed"); pthread_mutex_lock(&G.mu); G.st.snap_skipped++; pthread_mutex_unlock(&G.mu); return; }
    s->ok = true, s->data = sp.data, s->bytes = sp.bytes;
    pthread_mutex_lock(&G.mu); G.buf_used += sp.bytes; G.st.bytes_buf += sp.bytes; pthread_mutex_unlock(&G.mu);
}
void lagfx_a64_ccap_pre(lagfx_a64_ccap_t *c, int di) {
    cd_t *d = get(c, di);
    if (!d || d->pre_done) return;
    d->pre_done = true;
    for (uint32_t i = 0; i < d->nb; i++) buf_snap(c, &d->b[i], &d->b[i].pre, "pre");
    for (uint32_t i = 0; i < d->nt; i++) {
        ct_t *t = &d->t[i];
        if (t->o) tex_snap(c, t, t->o, "pre", t->role == LAGFX_A64_CCAP_ROLE_STORED || t->role == LAGFX_A64_CCAP_ROLE_MVIEW4);
        else {   /* the texture could not be made: say why its bytes are missing (never silently) */
            csn_t *s = sn_add(t, "pre", "none");
            if (s) { const bool is541 = t->mtlfmt == 541u; sn_skip(s, is541 ? "unsupported_fmt_541" : t->has_info ? "no_object" : "no_entry"); }
        }
        if (t->has_info && t->mi.desc_len) {   /* the shell's raw surface descriptor (<= 128 bytes) */
            csn_t *s = sn_add(t, "pre", "desc");
            if (s) { own_copy(s, t->mi.desc, t->mi.desc_len); s->full = t->mi.desc_n; if (!s->ok) sn_skip(s, "no_memory"); }
        }
        if (t->has_info && t->mi.have_p541) {   /* LAGFX_422F_RGB541=1 only: the raw guest planes as the executor read them */
            const uint64_t n[2] = { t->mi.p541_y_bytes, t->mi.p541_c_bytes }; const uint8_t *src[2] = { t->mi.p541_y, t->mi.p541_c };
            for (int k = 0; k < 2; k++) {
                csn_t *s = sn_add(t, "pre", k ? "raw_c" : "raw_y");
                if (!s) break;
                s->full = n[k];
                pthread_mutex_lock(&G.mu); const bool fit = G.img_used + n[k] <= cfg_max_img(); if (fit) G.img_used += n[k], G.st.bytes_img += n[k]; pthread_mutex_unlock(&G.mu);
                if (!fit) { sn_skip(s, "budget"); continue; }
                own_copy(s, src[k], n[k]); if (!s->ok) sn_skip(s, "no_memory");
            }
        }
    }
}
void lagfx_a64_ccap_post(lagfx_a64_ccap_t *c, int di) {
    cd_t *d = get(c, di);
    if (!d || d->post_done) return;
    d->post_done = true;
    for (uint32_t i = 0; i < d->nb; i++) if (d->b[i].writable) { d->b[i].have_post = true; buf_snap(c, &d->b[i], &d->b[i].post, "post"); }
    for (uint32_t i = 0; i < d->nt; i++) if (d->t[i].o && (d->t[i].role == LAGFX_A64_CCAP_ROLE_STORED || d->t[i].role == LAGFX_A64_CCAP_ROLE_MVIEW4)) tex_snap(c, &d->t[i], d->t[i].o, "post", true);
}
void lagfx_a64_ccap_end(lagfx_a64_ccap_t *c, int di, bool ran, const char *reason) {
    cd_t *d = get(c, di);
    if (!d || d->ended) return;
    d->ended = true, d->ran = ran;
    snprintf(d->reason, sizeof d->reason, "%s", reason && reason[0] ? reason : "ok");
    for (uint32_t i = 0; i < d->nb; i++) d->b[i].o = NULL;
    for (uint32_t i = 0; i < d->nt; i++) d->t[i].o = NULL;
    pthread_mutex_lock(&G.mu); if (ran) G.st.ran++; else G.st.skipped++; pthread_mutex_unlock(&G.mu);
}
#else
void lagfx_a64_ccap_reset(void) {}
#endif /* LAGFX_HAVE_VULKAN */
