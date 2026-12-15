/* LAGFX_ARM64_NAN_ATTR: first-occurrence attribution of NaN / Inf in float colour targets. See arm64_nanattr.h. SPDX-License-Identifier: MIT */
#include "arm64_nanattr.h"
#ifdef LAGFX_HAVE_VULKAN
#include "arm64_exec_run.h"
#include "half_census.h"
#include "../common/log.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NAN_MID_MAX 7u
typedef struct { uint32_t task, ref; uint64_t gen; } nkey_t;
typedef struct {   /* the draw(s) between two copies (LAGFX_ARM64_NAN_ATTR_DRAWS) */
    uint64_t lo, hi, nd; uint32_t pipe_ref; uint64_t pipe_gen, fs_hash; char name[48]; bool fetch; uint32_t bset, blend, wm; nkey_t samp[8]; uint32_t nsamp;
} nstep_t;
typedef struct {
    nkey_t k; uint32_t w, h, bpp, mapping, load; int vkfmt, fk; bool clear_nan, written_before, pre_ok, post_ok;
    lagfx_a64_snap_t pre, post; lagfx_a64_obj_t *o;
    lagfx_a64_snap_t mid[NAN_MID_MAX]; bool mid_ok[NAN_MID_MAX];   /* LAGFX_ARM64_NAN_ATTR_DRAWS: the state after draw 1 .. nmid of the pass */
} natt_t;
typedef struct {
    uint64_t pass_n; natt_t att[4]; uint32_t natt;
    uint64_t d_lo, d_hi, nd;
    struct { uint32_t ref; uint64_t gen, hash, fs_hash; char name[64]; } pipe[4]; uint32_t npipe;
    bool have_blend; uint32_t bset, blend, wmask;
    nkey_t samp[16]; uint32_t nsamp;
    bool split, refused; uint32_t nmid; nstep_t st[NAN_MID_MAX + 1u];
} npass_t;
struct lagfx_a64_nan {
    lagfx_protocol_t *p; lagfx_a64_rexec_t *x; uint32_t exec;
    npass_t *ps; uint32_t n, cap; int cur;
    nkey_t wr[64]; uint32_t nwr;                         /* float targets written by passes of THIS exec (the table only learns at the finish) */
    uint32_t snaps; bool draws; uint32_t dmax;
    struct { lagfx_a64_obj_t *o; lagfx_a64_snap_t s; } pre[8]; uint32_t npre;
};

typedef struct { nkey_t k; bool used, written, feeds; uint8_t state; uint64_t prod_pass; } tent_t;   /* state: 0 unknown, 1 checked clean, 2 NaN / Inf seen */
static struct {
    pthread_mutex_t mu; tent_t t[512]; uint32_t next;
    lagfx_a64_nan_stats_t st; lagfx_a64_nan_first_t hit[8]; uint32_t nhit; lagfx_a64_nan_step_t step[64]; uint32_t nstep;   /* the first 8 passes in which NaN / Inf was seen; hit[0] = THE first */
} G = { .mu = PTHREAD_MUTEX_INITIALIZER };

static void nan_finish_hook(void *ctx, bool done);
static uint64_t env_u64(const char *n, uint64_t d) { const char *e = getenv(n); if (!e || !e[0]) return d; char *end; unsigned long long v = strtoull(e, &end, 0); return *end ? d : (uint64_t)v; }
bool lagfx_a64_nan_enabled(void) { const char *e = getenv("LAGFX_ARM64_NAN_ATTR"); return e && e[0] == '1' && !e[1]; }
static uint64_t lim_snaps(void) { return env_u64("LAGFX_ARM64_NAN_ATTR_MAX", 512); }            /* copies read back per run */
static uint64_t lim_bytes(void) { return env_u64("LAGFX_ARM64_NAN_ATTR_BUDGET_MB", 2048) << 20; }   /* bytes read back per run */
static uint64_t lim_each(void) { return env_u64("LAGFX_ARM64_NAN_ATTR_MAX_BYTES", 64u << 20); }   /* per copy: the leading rows of a larger target */
bool lagfx_a64_nan_draws_enabled(void) { const char *e = getenv("LAGFX_ARM64_NAN_ATTR_DRAWS"); return lagfx_a64_nan_enabled() && e && e[0] == '1' && !e[1]; }
static uint32_t lim_dmax(void) { uint64_t v = env_u64("LAGFX_ARM64_NAN_ATTR_DRAWS_MAX", 4); return v < 1 ? 1u : v > NAN_MID_MAX + 1u ? NAN_MID_MAX + 1u : (uint32_t)v; }
static uint32_t lim_exec(void) { uint64_t v = env_u64("LAGFX_ARM64_NAN_ATTR_PER_EXEC", 16); return v > 64 ? 64u : (uint32_t)v; }

static bool key_eq(const nkey_t *a, const nkey_t *b) { return a->task == b->task && a->ref == b->ref && a->gen == b->gen; }
static tent_t *tget(const nkey_t *k, bool create) {   /* G.mu held */
    for (uint32_t i = 0; i < 512; i++) if (G.t[i].used && key_eq(&G.t[i].k, k)) return &G.t[i];
    if (!create) return NULL;
    tent_t *e = &G.t[G.next++ % 512u];
    memset(e, 0, sizeof *e); e->used = true; e->k = *k;
    return e;
}
static int float_kind(const lagfx_a64_obj_t *o) {   /* 1 = RGBA16F (the half census), 2 = RGBA32F */
    if (!o || o->kind != LAGFX_A64_TEXTURE || o->ds_aspects) return 0;
    if (o->format == VK_FORMAT_R16G16B16A16_SFLOAT && o->bpp == 8u) return 1;
    if (o->format == VK_FORMAT_R32G32B32A32_SFLOAT && o->bpp == 16u) return 2;
    return 0;
}
static nkey_t key_of(const lagfx_a64_obj_t *o) { nkey_t k = { o->task, o->ref, o->gen }; return k; }

lagfx_a64_nan_t *lagfx_a64_nan_begin(lagfx_protocol_t *p, lagfx_a64_rexec_t *x) {
    if (!p || !x || !lagfx_a64_nan_enabled()) return NULL;
    lagfx_a64_nan_t *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->p = p, n->x = x, n->cur = -1, n->exec = (uint32_t)p->diag2.exec.run.execs, n->draws = lagfx_a64_nan_draws_enabled(), n->dmax = lim_dmax();
    lagfx_a64_res_set_finish_hook2(x, nan_finish_hook, n);
    return n;
}

static bool written_before(lagfx_a64_nan_t *n, const nkey_t *k) {
    for (uint32_t i = 0; i < n->nwr; i++) if (key_eq(&n->wr[i], k)) return true;
    bool w = false;
    pthread_mutex_lock(&G.mu);
    tent_t *e = tget(k, false);
    if (e && e->written) w = true;
    pthread_mutex_unlock(&G.mu);
    return w;
}
/* the budgets of one more copy; counts a refusal */
static bool take_budget(lagfx_a64_nan_t *n, uint64_t est) {
    bool ok = false;
    pthread_mutex_lock(&G.mu);
    if (n->snaps < lim_exec() && G.st.snaps < lim_snaps() && G.st.bytes + est <= lim_bytes()) { ok = true; G.st.snaps++; G.st.bytes += est; n->snaps++; }
    else G.st.skipped_budget++;
    pthread_mutex_unlock(&G.mu);
    return ok;
}
static uint64_t est_bytes(const lagfx_a64_obj_t *o) { uint64_t f = (uint64_t)o->width * o->height * o->bpp, c = lim_each(); return f < c ? f : c; }

void lagfx_a64_nan_pre(lagfx_a64_nan_t *n, lagfx_a64_obj_t *o, uint32_t load) {
    if (!n || !o || float_kind(o) == 0 || load == 2u || n->npre >= 8u) return;
    const nkey_t k = key_of(o);
    if (!n->draws && written_before(n, &k)) return;       /* an earlier recorded write: its own census says what it left (the per-draw mode wants the state before draw 1 whatever wrote it) */
    if (!take_budget(n, est_bytes(o))) return;
    lagfx_a64_snap_t s;
    if (!lagfx_a64_res_snap_texture(n->x, o, true, lim_each(), &s)) return;
    n->pre[n->npre].o = o, n->pre[n->npre].s = s, n->npre++;
}

void lagfx_a64_nan_pass_open(lagfx_a64_nan_t *n, uint64_t pass_no, const lagfx_a64_cap_att_in_t *atts, uint32_t natt) {
    if (!n) return;
    n->cur = -1;
    npass_t pp; memset(&pp, 0, sizeof pp);
    pp.pass_n = pass_no, pp.split = n->draws;
    for (uint32_t i = 0; i < natt && pp.natt < 4u; i++) {
        lagfx_a64_obj_t *o = atts[i].o;
        const int fk = float_kind(o);
        if (!fk) continue;
        natt_t *a = &pp.att[pp.natt++];
        a->o = o, a->k = key_of(o), a->w = o->width, a->h = o->height, a->bpp = o->bpp, a->mapping = o->mapping, a->load = atts[i].load, a->vkfmt = (int)o->format, a->fk = fk;
        for (int c = 0; c < 4; c++) if (isnan(atts[i].clear[c])) a->clear_nan = true;
        a->written_before = written_before(n, &a->k);
        for (uint32_t q = 0; q < n->npre; q++) if (n->pre[q].o == o) { a->pre = n->pre[q].s, a->pre_ok = true; break; }
        if (n->nwr < 64u) n->wr[n->nwr++] = a->k;
    }
    n->npre = 0;
    if (!pp.natt) return;
    if (n->n == n->cap) { uint32_t nc = n->cap ? n->cap * 2u : 8u; void *t = realloc(n->ps, nc * sizeof *n->ps); if (!t) return; n->ps = t, n->cap = nc; }
    n->ps[n->n] = pp; n->cur = (int)n->n++;
}

static uint64_t fnv(const void *d, size_t n) { const uint8_t *b = d; uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull; return h; }
void lagfx_a64_nan_draw(lagfx_a64_nan_t *n, uint64_t draw_no, const lagfx_a64_cap_draw_in_t *in, const char *fs_name) {
    if (!n || n->cur < 0 || !in) return;
    npass_t *P = &n->ps[n->cur];
    if (!P->nd++) P->d_lo = draw_no;
    P->d_hi = draw_no;
    if (!P->have_blend) P->have_blend = true, P->bset = in->blend_set, P->blend = in->blend, P->wmask = in->write_mask;
    bool seen = false;
    for (uint32_t i = 0; i < P->npipe; i++) if (P->pipe[i].ref == in->pipe_ref && P->pipe[i].gen == in->pipe_gen) seen = true;
    if (!seen && P->npipe < 4u) {
        P->pipe[P->npipe].ref = in->pipe_ref, P->pipe[P->npipe].gen = in->pipe_gen, P->pipe[P->npipe].hash = in->pipe_hash;
        P->pipe[P->npipe].fs_hash = in->fs && in->fs_bytes ? fnv(in->fs, in->fs_bytes) : 0;
        snprintf(P->pipe[P->npipe].name, sizeof P->pipe[P->npipe].name, "%s", fs_name ? fs_name : "");
        P->npipe++;
    }
    if (P->split) {   /* the step this draw belongs to = the number of copies taken so far */
        nstep_t *T = &P->st[P->nmid < NAN_MID_MAX ? P->nmid : NAN_MID_MAX];
        if (!T->nd++) {
            T->lo = draw_no, T->pipe_ref = in->pipe_ref, T->pipe_gen = in->pipe_gen, T->fs_hash = in->fs && in->fs_bytes ? fnv(in->fs, in->fs_bytes) : 0, T->bset = in->blend_set, T->blend = in->blend, T->wm = in->write_mask;
            snprintf(T->name, sizeof T->name, "%s", fs_name ? fs_name : "");
        }
        T->hi = draw_no;
        for (uint32_t i = 0; i < in->nbind; i++) {
            const lagfx_a64_cap_bind_in_t *b = &in->binds[i];
            if (b->kind == LAGFX_A64_BIND_INPUT) T->fetch = true;
            if (b->kind != LAGFX_A64_BIND_IMAGE || !b->obj) continue;
            const nkey_t k = key_of(b->obj);
            bool dup = false;
            for (uint32_t q = 0; q < T->nsamp; q++) if (key_eq(&T->samp[q], &k)) dup = true;
            if (!dup && T->nsamp < 8u) T->samp[T->nsamp++] = k;
        }
    }
    for (uint32_t i = 0; i < in->nbind; i++) {
        const lagfx_a64_cap_bind_in_t *b = &in->binds[i];
        if (b->kind != LAGFX_A64_BIND_IMAGE || !b->obj) continue;
        const nkey_t k = key_of(b->obj);
        bool dup = false;
        for (uint32_t q = 0; q < P->nsamp; q++) if (key_eq(&P->samp[q], &k)) dup = true;
        if (!dup && P->nsamp < 16u) P->samp[P->nsamp++] = k;
    }
}

void lagfx_a64_nan_pass_close(lagfx_a64_nan_t *n) {
    if (!n || n->cur < 0) return;
    npass_t *P = &n->ps[n->cur];
    for (uint32_t i = 0; i < P->natt; i++) {
        natt_t *a = &P->att[i];
        if (!take_budget(n, est_bytes(a->o))) continue;
        if (lagfx_a64_res_snap_texture(n->x, a->o, true, lim_each(), &a->post)) a->post_ok = true;
        else { pthread_mutex_lock(&G.mu); if (a->o->samples_req > 1u) G.st.skipped_msaa++; else G.st.skipped_format++; pthread_mutex_unlock(&G.mu); }
    }
    n->cur = -1;
}

bool lagfx_a64_nan_split_wanted(lagfx_a64_nan_t *n, uint32_t samples) {
    if (!n || !n->draws || n->cur < 0) return false;
    npass_t *P = &n->ps[n->cur];
    if (samples > 1u && P->split && P->natt) { if (!P->refused) { P->refused = true; lagfx_a64_nan_split_result(n, true, false); } return false; }
    return P->split && P->natt && P->nd > P->nmid && P->nmid + 1u < n->dmax && P->nmid < NAN_MID_MAX;
}
void lagfx_a64_nan_mid(lagfx_a64_nan_t *n) {
    if (!n || n->cur < 0) return;
    npass_t *P = &n->ps[n->cur];
    if (P->nmid >= NAN_MID_MAX) return;
    for (uint32_t i = 0; i < P->natt; i++) {
        natt_t *a = &P->att[i];
        if (!take_budget(n, est_bytes(a->o))) continue;
        if (lagfx_a64_res_snap_texture(n->x, a->o, true, lim_each(), &a->mid[P->nmid])) a->mid_ok[P->nmid] = true;
        else { pthread_mutex_lock(&G.mu); if (a->o->samples_req > 1u) G.st.skipped_msaa++; else G.st.skipped_format++; pthread_mutex_unlock(&G.mu); }
    }
    P->nmid++;
    pthread_mutex_lock(&G.mu); G.st.splits++; pthread_mutex_unlock(&G.mu);
}
void lagfx_a64_nan_split_result(lagfx_a64_nan_t *n, bool refused, bool resume_failed) {
    if (!n) return;
    pthread_mutex_lock(&G.mu);
    if (refused) G.st.split_refused++;
    if (resume_failed) G.st.split_resume_failed++;
    pthread_mutex_unlock(&G.mu);
}

static bool px_nan(const natt_t *a, const uint8_t *q) {   /* the same predicate as the census: a NaN in R, G or B */
    for (uint32_t k = 0; k < 3u; k++) {
        if (a->fk == 1) { uint16_t hv; memcpy(&hv, q + 2u * k, 2); if (((hv >> 10) & 0x1fu) == 31u && (hv & 0x3ffu)) return true; }
        else { float f; memcpy(&f, q + 4u * k, 4); if (isnan(f)) return true; }
    }
    return false;
}
/* new = NaN in `after` but not in `before`; kept = NaN in both; lost = NaN in `before` only. `before` NULL = a uniform state (all NaN when uni_nan). */
static void pdiff(const natt_t *a, const lagfx_a64_snap_t *before, bool uni_nan, const lagfx_a64_snap_t *after, lagfx_a64_nan_step_t *o) {
    const uint64_t rows_a = after->bytes / ((uint64_t)a->w * a->bpp), rows_b = before ? before->bytes / ((uint64_t)a->w * a->bpp) : rows_a;
    const uint64_t rows = (rows_a < rows_b ? rows_a : rows_b) < a->h ? (rows_a < rows_b ? rows_a : rows_b) : a->h;
    bool have = false;
    for (uint64_t y = 0; y < rows; y++) for (uint32_t x = 0; x < a->w; x++) {
        const size_t off = ((size_t)y * a->w + x) * a->bpp;
        const bool nb = before ? px_nan(a, before->data + off) : uni_nan, na = px_nan(a, after->data + off);
        if (na && !nb) { o->new_px++; if (!have) { have = true; o->first_new_x = x, o->first_new_y = (uint32_t)y; memcpy(o->first_new_raw, after->data + off, a->bpp < 8u ? a->bpp : 8u); } }
        else if (na && nb) o->kept_px++;
        else if (!na && nb) o->lost_px++;
    }
    o->diff_ok = true;
}
static const char *step_kind_name(int k) {
    switch (k) { case LAGFX_NANS_CREATED: return "created_by_these_draws"; case LAGFX_NANS_CREATED_UNCHK: return "created_or_carried_by_unchecked_input";
        case LAGFX_NANS_FROM_INPUT: return "from_sampled_input_with_nan"; case LAGFX_NANS_CARRIED: return "carried_from_before_these_draws";
        case LAGFX_NANS_CLEARED: return "nan_overwritten"; case LAGFX_NANS_UNKNOWN_BEFORE: return "nan_after_state_before_unknown"; default: return "none"; }
}
static const char *before_name(int b) { return b == LAGFX_NANS_BEFORE_COPY ? "copy_before_pass" : b == LAGFX_NANS_BEFORE_CLEAR ? "clear_colour" : b == LAGFX_NANS_BEFORE_PREV ? "copy_after_previous_step" : "unknown"; }

static void census(const lagfx_a64_snap_t *s, const natt_t *a, lagfx_half_census_t *c) {
    lagfx_half_census_init(c, a->w, a->h);
    const uint64_t rows = s->bytes / ((uint64_t)a->w * a->bpp);
    for (uint64_t y = 0; y < rows && y < a->h; y++) for (uint32_t x = 0; x < a->w; x++) {
        const uint8_t *q = s->data + ((size_t)y * a->w + x) * a->bpp;
        if (a->fk == 1) { lagfx_half_census_px(c, q, x, (uint32_t)y); continue; }
        bool pn = false;
        for (uint32_t k = 0; k < 3u; k++) { float f; memcpy(&f, q + 4u * k, 4); if (isnan(f)) pn = true; else if (isinf(f)) c->inf_ch++; else if (f > 1.0f) c->gt1_ch++; }
        if (!pn) continue;
        c->nan_px++;
        if (!c->have) { c->have = true; c->fx = x; c->fy = (uint32_t)y; }
    }
}
static const char *kind_name(int k) {
    switch (k) { case LAGFX_NAN_CREATED: return "created_in_this_pass"; case LAGFX_NAN_PROPAGATED: return "propagated_from_input";
        case LAGFX_NAN_UNINIT: return "present_before_pass_uninitialised"; case LAGFX_NAN_UNVERIFIED: return "load_without_prior_write_unverified";
        case LAGFX_NAN_CREATED_CLEAR: return "created_by_nan_clear_colour"; case LAGFX_NAN_CARRIED: return "carried_by_load_from_earlier_write"; default: return "none"; }
}

/* G.mu held. The steps of one attachment of a split pass (LAGFX_ARM64_NAN_ATTR_DRAWS): state before draw 1, after each told-apart draw, after the last. Logged only when some state of it holds a NaN pixel. */
static void emit_steps(lagfx_a64_nan_t *n, const npass_t *P, const natt_t *a, const lagfx_half_census_t *cpre, const lagfx_half_census_t *cpost) {
    const uint32_t nst = P->nmid + 1u;
    lagfx_a64_nan_step_t st[NAN_MID_MAX + 1u];
    memset(st, 0, sizeof st);
    bool any = false;
    for (uint32_t j = 0; j < nst; j++) {
        lagfx_a64_nan_step_t *o = &st[j];
        const nstep_t *T = &P->st[j];
        const bool last = j + 1u == nst;
        const lagfx_a64_snap_t *aft = last ? (a->post_ok ? &a->post : NULL) : (a->mid_ok[j] ? &a->mid[j] : NULL);
        const lagfx_a64_snap_t *bef = NULL; bool uni = false;
        if (j == 0) {
            if (a->pre_ok) bef = &a->pre, o->before_src = LAGFX_NANS_BEFORE_COPY;
            else if (a->load == 2u) o->before_src = LAGFX_NANS_BEFORE_CLEAR, uni = a->clear_nan;
        } else if (a->mid_ok[j - 1u]) bef = &a->mid[j - 1u], o->before_src = LAGFX_NANS_BEFORE_PREV;
        o->pass_n = P->pass_n, o->exec = n->exec, o->task = a->k.task, o->ref = a->k.ref, o->gen = a->k.gen, o->w = a->w, o->h = a->h, o->load = a->load, o->step = j, o->nsteps = nst;
        o->draw_lo = T->lo, o->draw_hi = T->hi, o->ndraw = T->nd, o->fetch = T->fetch, o->pipe_ref = T->pipe_ref, o->pipe_gen = T->pipe_gen, o->fs_hash = T->fs_hash;
        snprintf(o->fs_name, sizeof o->fs_name, "%s", T->name);
        o->blend_set = T->bset, o->blend = T->blend, o->write_mask = T->wm;
        o->n_inputs = T->nsamp;
        for (uint32_t q = 0; q < T->nsamp; q++) {
            tent_t *e = tget(&T->samp[q], false);
            if (e && e->state == 2) { o->n_inputs_nan++; o->producer_pass = e->prod_pass; }
            else if (!e || e->state == 0) o->n_inputs_unknown++;
        }
        if (!aft || !T->nd) continue;                        /* no copy of the state after: this step cannot be told */
        o->after_ok = true;
        lagfx_half_census_t ca, cb; bool have_b = false;
        if (last && cpost) ca = *cpost; else census(aft, a, &ca);
        o->after_nan_px = ca.nan_px;
        if (o->before_src == LAGFX_NANS_BEFORE_CLEAR && !bef) {
            o->before_nan_px = uni ? (uint64_t)a->w * a->h : 0, have_b = true;
            pdiff(a, NULL, uni, aft, o);
        } else if (bef) {
            if (j == 0 && cpre) cb = *cpre; else census(bef, a, &cb);
            o->before_nan_px = cb.nan_px, have_b = true;
            pdiff(a, bef, false, aft, o);
        }
        if (o->after_nan_px || (have_b && o->before_nan_px)) any = true;
        if (!have_b) o->kind = o->after_nan_px ? LAGFX_NANS_UNKNOWN_BEFORE : LAGFX_NANS_NONE;
        else if (!o->after_nan_px) o->kind = o->before_nan_px ? LAGFX_NANS_CLEARED : LAGFX_NANS_NONE;
        else if (o->new_px) o->kind = o->n_inputs_nan ? LAGFX_NANS_FROM_INPUT : o->n_inputs_unknown ? LAGFX_NANS_CREATED_UNCHK : LAGFX_NANS_CREATED;
        else o->kind = LAGFX_NANS_CARRIED;
        o->valid = true;
    }
    if (!any) return;
    for (uint32_t j = 0; j < nst; j++) {
        const lagfx_a64_nan_step_t *o = &st[j];
        if (!o->valid) continue;
        G.st.steps++;
        if (G.nstep < 64u) G.step[G.nstep++] = *o;
        LAGFX_WARN("g7-nan-step: pass=%llu step=%u/%u target=task%u/ref%u/gen%llu %ux%u load=%u(0=DontCare 1=Load 2=Clear) before=%s before_nan_px=%llu after_nan_px=%llu new_px=%llu kept_px=%llu lost_px=%llu kind=%s draws=%llu..%llu (n=%llu) pipe_ref=%u fs=%s fs_spv_hash=%016llx fb_fetch=%d blend_set=%u blend=%u write_mask=0x%x inputs=%u inputs_with_nan=%u inputs_unchecked=%u producer_pass=%llu first_new_px=(%u,%u) first_new_raw=%02x%02x%02x%02x%02x%02x%02x%02x (counts only: nothing is clamped or replaced; a step is the state before vs after the draws, not a Metal statement)",
                   (unsigned long long)o->pass_n, o->step + 1u, o->nsteps, o->task, o->ref, (unsigned long long)o->gen, o->w, o->h, o->load, before_name(o->before_src), (unsigned long long)o->before_nan_px, (unsigned long long)o->after_nan_px,
                   (unsigned long long)o->new_px, (unsigned long long)o->kept_px, (unsigned long long)o->lost_px, step_kind_name(o->kind), (unsigned long long)o->draw_lo, (unsigned long long)o->draw_hi, (unsigned long long)o->ndraw, o->pipe_ref, o->fs_name,
                   (unsigned long long)o->fs_hash, o->fetch ? 1 : 0, o->blend_set, o->blend, o->write_mask, o->n_inputs, o->n_inputs_nan, o->n_inputs_unknown, (unsigned long long)o->producer_pass, o->first_new_x, o->first_new_y,
                   o->first_new_raw[0], o->first_new_raw[1], o->first_new_raw[2], o->first_new_raw[3], o->first_new_raw[4], o->first_new_raw[5], o->first_new_raw[6], o->first_new_raw[7]);
    }
}

static void nan_finish_hook(void *ctx, bool done) {
    lagfx_a64_nan_t *n = ctx;
    if (!n) return;
    if (done && n->n) {
        bool *rel = calloc(n->n, sizeof *rel);
        pthread_mutex_lock(&G.mu);
        if (rel) {
            for (uint32_t i = 0; i < n->n; i++) {   /* display-mapped, or a texture earlier frames showed to be sampled by one */
                for (uint32_t a = 0; a < n->ps[i].natt; a++) { tent_t *e = tget(&n->ps[i].att[a].k, false); if (n->ps[i].att[a].mapping || (e && e->feeds)) rel[i] = true; }
            }
            for (uint32_t j = n->n; j-- > 0;) {   /* later sampled by a relevant pass (transitively: the closure runs from the last pass backwards) */
                if (!rel[j]) continue;
                for (uint32_t s = 0; s < n->ps[j].nsamp; s++) {
                    tget(&n->ps[j].samp[s], true)->feeds = true;
                    for (uint32_t i = 0; i < j; i++) for (uint32_t a = 0; a < n->ps[i].natt; a++) if (key_eq(&n->ps[i].att[a].k, &n->ps[j].samp[s])) rel[i] = true;
                }
            }
        }
        for (uint32_t i = 0; i < n->n; i++) {
            npass_t *P = &n->ps[i];
            G.st.passes_seen++;
            for (uint32_t ai = 0; ai < P->natt; ai++) {
                natt_t *a = &P->att[ai];
                tent_t *ent = tget(&a->k, true);
                const bool relevant = rel ? rel[i] : true;
                lagfx_half_census_t cpre, cpost; bool hit_pre = false, hit_post = false;
                if (relevant) {
                    if (a->pre_ok) { census(&a->pre, a, &cpre); hit_pre = cpre.nan_px || cpre.inf_ch; G.st.census++; }
                    if (a->post_ok) { census(&a->post, a, &cpost); hit_post = cpost.nan_px || cpost.inf_ch; G.st.census++; }
                } else if (a->post_ok) G.st.skipped_irrelevant++;
                if (hit_pre || hit_post) G.st.census_hits++;
                if (relevant && P->split) emit_steps(n, P, a, a->pre_ok ? &cpre : NULL, a->post_ok ? &cpost : NULL);
                if ((hit_pre || hit_post) && G.nhit < 8u) {
                    lagfx_a64_nan_first_t *f = &G.hit[G.nhit++];
                    const bool is_first = G.nhit == 1u;
                    memset(f, 0, sizeof *f);
                    f->valid = true, f->pass_n = P->pass_n, f->exec = n->exec, f->task = a->k.task, f->ref = a->k.ref, f->gen = a->k.gen, f->w = a->w, f->h = a->h, f->vkfmt = a->vkfmt, f->mapped = a->mapping != 0, f->feeds_display = ent->feeds || (rel && rel[i] && !a->mapping);
                    if (P->npipe) f->pipe_ref = P->pipe[0].ref, f->pipe_gen = P->pipe[0].gen, f->pipe_hash = P->pipe[0].hash, f->fs_hash = P->pipe[0].fs_hash, snprintf(f->fs_name, sizeof f->fs_name, "%s", P->pipe[0].name);
                    f->draw_lo = P->d_lo, f->draw_hi = P->d_hi, f->ndraw = P->nd, f->load = a->load, f->blend_set = P->bset, f->blend = P->blend, f->write_mask = P->wmask, f->written_before = a->written_before, f->pre_checked = a->pre_ok;
                    f->n_inputs = P->nsamp;
                    for (uint32_t s = 0; s < P->nsamp; s++) {
                        tent_t *e = tget(&P->samp[s], false);
                        if (e && e->state == 2) { f->n_inputs_nan++; f->producer_pass = e->prod_pass; }
                        else if (!e || e->state == 0) f->n_inputs_unknown++;
                    }
                    const lagfx_half_census_t *hc = hit_post ? &cpost : &cpre;
                    f->nan_px = hc->nan_px, f->inf_ch = hc->inf_ch, f->first_x = hc->fx, f->first_y = hc->fy;
                    if (hit_pre) f->kind = a->written_before ? LAGFX_NAN_CARRIED : LAGFX_NAN_UNINIT;   /* a before-copy of a target an earlier pass wrote exists only in the per-draw mode */
                    else if (f->n_inputs_nan) f->kind = LAGFX_NAN_PROPAGATED;
                    else if (a->load == 1u && ent->state == 2) f->kind = LAGFX_NAN_CARRIED;
                    else if (a->load != 2u && !a->written_before && !a->pre_ok) f->kind = LAGFX_NAN_UNVERIFIED;
                    else if (a->load == 2u && a->clear_nan) f->kind = LAGFX_NAN_CREATED_CLEAR;
                    else f->kind = LAGFX_NAN_CREATED;
                    LAGFX_WARN("%s: n=%u kind=%s pass=%llu target=task%u/ref%u/gen%llu %ux%u vkfmt=%d display_mapped=%d feeds_display=%d pipe_ref=%u pipe_gen=%llu pipe_hash=%016llx fs=%s fs_spv_hash=%016llx pipes_in_pass=%u draws=%llu..%llu (n=%llu) load=%u(0=DontCare 1=Load 2=Clear) written_before=%d pre_checked=%d blend_set=%u blend=%u write_mask=0x%x inputs=%u inputs_with_nan=%u inputs_unchecked=%u producer_pass=%llu nan_px=%llu inf_ch=%llu first_nan_px=(%u,%u) (counts only: nothing is clamped or replaced; rows read: leading rows up to LAGFX_ARM64_NAN_ATTR_MAX_BYTES)",
                              is_first ? "g7-nan-first" : "g7-nan-next", G.nhit, kind_name(f->kind), (unsigned long long)f->pass_n, f->task, f->ref, (unsigned long long)f->gen, f->w, f->h, f->vkfmt, f->mapped ? 1 : 0, f->feeds_display ? 1 : 0, f->pipe_ref, (unsigned long long)f->pipe_gen,
                              (unsigned long long)f->pipe_hash, f->fs_name, (unsigned long long)f->fs_hash, P->npipe, (unsigned long long)f->draw_lo, (unsigned long long)f->draw_hi, (unsigned long long)f->ndraw, f->load, f->written_before ? 1 : 0,
                              f->pre_checked ? 1 : 0, f->blend_set, f->blend, f->write_mask, f->n_inputs, f->n_inputs_nan, f->n_inputs_unknown, (unsigned long long)f->producer_pass, (unsigned long long)f->nan_px, (unsigned long long)f->inf_ch, f->first_x, f->first_y);
                }
                ent->written = true, ent->prod_pass = P->pass_n;
                ent->state = (relevant && a->post_ok) ? (hit_post ? 2 : 1) : 0;
            }
        }
        pthread_mutex_unlock(&G.mu);
        free(rel);
    }
    free(n->ps); free(n);
}

void lagfx_a64_nan_get(lagfx_a64_nan_stats_t *s, lagfx_a64_nan_first_t *f) {
    pthread_mutex_lock(&G.mu);
    if (s) *s = G.st;
    if (f) { if (G.nhit) *f = G.hit[0]; else memset(f, 0, sizeof *f); }
    pthread_mutex_unlock(&G.mu);
}
uint32_t lagfx_a64_nan_hits(lagfx_a64_nan_first_t *out, uint32_t max) {
    pthread_mutex_lock(&G.mu);
    uint32_t k = G.nhit < max ? G.nhit : max;
    for (uint32_t i = 0; i < k; i++) out[i] = G.hit[i];
    pthread_mutex_unlock(&G.mu);
    return k;
}
uint32_t lagfx_a64_nan_steps(lagfx_a64_nan_step_t *out, uint32_t max) {
    pthread_mutex_lock(&G.mu);
    uint32_t k = G.nstep < max ? G.nstep : max;
    for (uint32_t i = 0; i < k; i++) out[i] = G.step[i];
    pthread_mutex_unlock(&G.mu);
    return k;
}
void lagfx_a64_nan_reset(void) {
    pthread_mutex_lock(&G.mu);
    memset(G.t, 0, sizeof G.t); G.next = 0; memset(&G.st, 0, sizeof G.st); memset(G.hit, 0, sizeof G.hit); G.nhit = 0; memset(G.step, 0, sizeof G.step); G.nstep = 0;
    pthread_mutex_unlock(&G.mu);
}
#endif
