/* SPDX-License-Identifier: MIT */
/* libapplegfx-vulkan — CAUSE-ISOLATION SPIR-V rewrites (see spv_cause.h). DIAGNOSTIC ONLY. Pure C. */
#include "spv_cause.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPC(w) ((w) & 0xffffu)
#define WCN(w) ((w) >> 16)

typedef struct { uint32_t *w; size_t n, cap; } wb_t;
static int wb_put(wb_t *b, const uint32_t *s, size_t n) {
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        while (c < b->n + n) c *= 2;
        uint32_t *p = realloc(b->w, c * 4);
        if (!p) return -1;
        b->w = p, b->cap = c;
    }
    if (n) memcpy(b->w + b->n, s, n * 4);
    b->n += n;
    return 0;
}
static int wb_inst(wb_t *b, uint32_t op, const uint32_t *ops, uint32_t nops) {
    uint32_t h = ((nops + 1u) << 16) | op;
    if (wb_put(b, &h, 1)) return -1;
    return wb_put(b, ops, nops);
}

/* 0: no result id, 1: result at word 1, 2: result type at word 1 and result id at word 2 (same table as spv_reduce.c) */
static int res_pos(uint32_t op) {
    switch (op) {
    case 0: case 2: case 3: case 4: case 5: case 6: case 8: case 10: case 14: case 15: case 16: case 17: case 39: case 56: case 62: case 63: case 64: case 71: case 72: case 74:
    case 99: case 218: case 219: case 220: case 221: case 224: case 225: case 228: case 246: case 247: case 249: case 250: case 251: case 252: case 253: case 254: case 255:
    case 256: case 317: case 330: case 332: case 4416: case 5380: case 5632: case 5633: return 0;
    case 7: case 11: case 73: case 248: return 1;
    default: return (op >= 19 && op <= 38) ? 1 : 2;
    }
}

typedef struct {
    const uint32_t *w; size_t n; uint32_t bound, ni;
    size_t *off; uint32_t *op_of, *ty_of; size_t *defoff;
} mod_t;
static void mod_free(mod_t *m) { free(m->off); free(m->op_of); free(m->ty_of); free(m->defoff); memset(m, 0, sizeof *m); }
static int mod_open(mod_t *m, const uint32_t *w, size_t n) {
    memset(m, 0, sizeof *m);
    if (n < 5 || w[0] != 0x07230203u) return 0;
    uint32_t ni = 0;
    for (size_t p = 5; p < n;) { uint32_t wc = WCN(w[p]); if (!wc || p + wc > n) return 0; p += wc; ni++; }
    m->w = w, m->n = n, m->bound = w[3], m->ni = ni;
    if (m->bound == 0 || m->bound > (1u << 24)) return 0;
    m->off = malloc((size_t)(ni + 1) * sizeof(size_t));
    m->op_of = calloc(m->bound + 1, 4), m->ty_of = calloc(m->bound + 1, 4), m->defoff = calloc(m->bound + 1, sizeof(size_t));
    if (!m->off || !m->op_of || !m->ty_of || !m->defoff) { mod_free(m); return -1; }
    uint32_t i = 0;
    for (size_t p = 5; p < n; i++) {
        uint32_t op = OPC(w[p]), wc = WCN(w[p]);
        m->off[i] = p;
        int rp = res_pos(op);
        if (rp == 1 && wc >= 2 && w[p + 1] < m->bound) m->op_of[w[p + 1]] = op, m->defoff[w[p + 1]] = p;
        else if (rp == 2 && wc >= 3 && w[p + 2] < m->bound) m->op_of[w[p + 2]] = op, m->defoff[w[p + 2]] = p, m->ty_of[w[p + 2]] = w[p + 1];
        p += wc;
    }
    m->off[ni] = n;
    return 1;
}
static const uint32_t *ins(const mod_t *m, uint32_t i) { return m->w + m->off[i]; }

/* ---------------------------------------------------------------- (a) control flow */
int lagfx_cause_cf(const uint32_t *in, size_t words, const lagfx_cause_cf_t *o, uint32_t **out, size_t *out_words, lagfx_cause_cf_stats_t *st, char *info, size_t cap) {
    lagfx_cause_cf_stats_t s;
    memset(&s, 0, sizeof s);
    if (out) *out = NULL;
    if (out_words) *out_words = 0;
    mod_t m;
    int mo = mod_open(&m, in, words);
    if (mo <= 0) return mo;
    wb_t b = { 0 };
    int rc = -1;
    if (wb_put(&b, in, 5)) goto done;
    for (uint32_t i = 0; i < m.ni; i++) {
        const uint32_t *p = ins(&m, i);
        uint32_t op = OPC(p[0]), wc = WCN(p[0]);
        if (op == 247 && i + 1 < m.ni && OPC(*ins(&m, i + 1)) == 251) {
            const uint32_t *q = ins(&m, i + 1);
            uint32_t qw = WCN(q[0]), j = s.nswitch++;
            if (j < 32 && (o->sw_collapse_mask >> j & 1u)) {
                uint32_t t = q[2];
                if (wb_inst(&b, 249, &t, 1)) goto done;
                s.sw_collapsed++;
                i++;
                continue;
            }
            if (o->sw_max_cases) {
                uint32_t sty = q[1] < m.bound ? m.ty_of[q[1]] : 0, lw = 0;
                if (sty && sty < m.bound && m.op_of[sty] == 21) lw = m.w[m.defoff[sty] + 2] == 64 ? 2 : 1;
                if (lw && qw >= 3 && (qw - 3) % (lw + 1) == 0) {
                    uint32_t ncase = (qw - 3) / (lw + 1);
                    if (ncase > o->sw_max_cases) {
                        uint32_t nw = 3 + o->sw_max_cases * (lw + 1);
                        if (wb_put(&b, p, wc)) goto done;
                        uint32_t h = (nw << 16) | 251u;
                        if (wb_put(&b, &h, 1) || wb_put(&b, q + 1, nw - 1)) goto done;
                        s.sw_truncated++, s.cases_dropped += ncase - o->sw_max_cases;
                        i++;
                        continue;
                    }
                }
            }
        }
        if (op == 246 && wc >= 4 && i + 1 < m.ni && OPC(*ins(&m, i + 1)) == 250) {
            const uint32_t *q = ins(&m, i + 1);
            uint32_t j = s.nloop++;
            if (j < 32 && (o->loop_skip_mask >> j & 1u) && WCN(q[0]) >= 4 && (q[2] == p[1] || q[3] == p[1])) {
                uint32_t t = p[1];
                if (wb_put(&b, p, wc) || wb_inst(&b, 249, &t, 1)) goto done;
                s.loops_skipped++;
                i++;
                continue;
            }
        }
        if (wb_put(&b, p, wc)) goto done;
    }
    rc = 1;
done:
    if (rc == 1 && !(s.sw_collapsed || s.sw_truncated || s.loops_skipped)) {
        rc = 0;
        if (info && cap) snprintf(info, cap, "nothing selected (module has %u switch(es), %u loop(s) with a header test)", s.nswitch, s.nloop);
    } else if (rc == 1 && info && cap) snprintf(info, cap, "switches collapsed %u, truncated %u (%u case(s) dropped), loops skipped %u (of %u switches / %u header-test loops)", s.sw_collapsed, s.sw_truncated, s.cases_dropped, s.loops_skipped, s.nswitch, s.nloop);
    if (st) *st = s;
    if (rc == 1) *out = b.w, *out_words = b.n, b.w = NULL;
    free(b.w);
    mod_free(&m);
    return rc;
}

/* ---------------------------------------------------------------- (b) framebuffer fetch */
typedef struct { uint32_t key, a, b; } cache_t;
static uint32_t cache_get(const cache_t *c, uint32_t n, uint32_t key, uint32_t sel) { for (uint32_t i = 0; i < n; i++) if (c[i].key == key && c[i].a == sel) return c[i].b; return 0; }

static int is_subimg(const mod_t *m, uint32_t id) { return id && id < m->bound && m->op_of[id] == 25 && m->w[m->defoff[id] + 3] == 6; }

int lagfx_cause_count(const uint32_t *in, size_t words, uint32_t *nswitch, uint32_t *nloop, uint32_t *nreads) {
    mod_t m;
    int mo = mod_open(&m, in, words);
    if (mo <= 0) return 0;
    uint32_t sw = 0, lp = 0, rd = 0;
    for (uint32_t i = 0; i < m.ni; i++) {
        const uint32_t *p = ins(&m, i);
        uint32_t op = OPC(p[0]);
        if (op == 251) sw++;
        else if (op == 246 && i + 1 < m.ni && OPC(*ins(&m, i + 1)) == 250) lp++;
        else if (op == 98 && WCN(p[0]) >= 5 && p[3] < m.bound && is_subimg(&m, m.ty_of[p[3]])) rd++;
    }
    mod_free(&m);
    if (nswitch) *nswitch = sw;
    if (nloop) *nloop = lp;
    if (nreads) *nreads = rd;
    return 1;
}

int lagfx_cause_fetch(const uint32_t *in, size_t words, int mode, uint32_t read_mask, uint32_t **out, size_t *out_words, uint32_t *nreads_out, char *info, size_t cap) {
    if (out) *out = NULL;
    if (out_words) *out_words = 0;
    if (info && cap) info[0] = 0;
    mod_t m;
    int mo = mod_open(&m, in, words);
    if (mo <= 0) return mo;
    const int zero_const = mode == LAGFX_CAUSE_FETCH_ZERO_DROP;   /* same rewrite as CONST_DROP, constant 0 */
    if (zero_const) mode = LAGFX_CAUSE_FETCH_CONST_DROP;
    int rc = -1;
    const char *why = NULL;
    wb_t cb = { 0 }, b = { 0 };
    uint8_t *rem = calloc(m.bound + 1, 1), *iavar = calloc(m.bound + 1, 1), *dropid = calloc(m.bound + 1, 1);
    uint32_t *alias = calloc(m.bound + 1, 4), *tidx = calloc(m.bound + 1, 4);   /* SAMPLED: type id -> the identical earlier type that replaces it (SPIR-V forbids duplicate non-aggregate types) */
    cache_t cv[8], cz[8];   /* cv: (result vector type) -> composite id; cz: (component type, 0 half / 1 one / 2 zero-int-coordinate) -> scalar id */
    uint32_t ncv = 0, ncz = 0, next = m.bound, nreads = 0, nsub = 0;
    if (!rem || !iavar || !dropid || !alias || !tidx) goto done;
    if (mode == LAGFX_CAUSE_FETCH_CONST_DROP && read_mask) { why = "CONST_DROP needs every read replaced (read_mask 0)"; rc = 0; goto done; }
    /* scan: SubpassData image types, their pointer types, the variables, the reads */
    for (uint32_t i = 0; i < m.ni; i++) {
        const uint32_t *p = ins(&m, i);
        uint32_t op = OPC(p[0]), wc = WCN(p[0]);
        if (op == 25 && wc >= 9 && p[3] == 6) {
            nsub++;
            if (p[4] || p[5] || p[6]) { why = "a SubpassData image is depth / arrayed / multisampled (not handled)"; rc = 0; goto done; }
        } else if (op == 32 && wc >= 4 && is_subimg(&m, p[3])) rem[p[1]] = 1;
        else if (op == 59 && wc >= 4 && p[1] < m.bound && rem[p[1]]) iavar[p[2]] = 1;
        else if (op == 61 && wc >= 4 && p[3] < m.bound && iavar[p[3]]) dropid[p[2]] = 1;   /* the image loaded from an input attachment variable */
    }
    for (uint32_t i = 0; i < m.ni; i++) {
        const uint32_t *p = ins(&m, i);
        if (OPC(p[0]) == 98 && WCN(p[0]) >= 5 && p[3] < m.bound && is_subimg(&m, m.ty_of[p[3]])) nreads++;
    }
    if (nreads_out) *nreads_out = nreads;
    if (!nsub || !nreads) { why = "no OpImageRead of a SubpassData image in this module"; rc = 0; goto done; }
    if (mode == LAGFX_CAUSE_FETCH_SAMPLED) {
        for (uint32_t i = 0; i < m.ni; i++) {
            const uint32_t *p = ins(&m, i);
            if (OPC(p[0]) == 98 && WCN(p[0]) >= 5 && p[3] < m.bound && is_subimg(&m, m.ty_of[p[3]]) && WCN(p[0]) != 5) { why = "an OpImageRead carries image operands (not handled)"; rc = 0; goto done; }
        }
    }
    if (mode == LAGFX_CAUSE_FETCH_SAMPLED) {   /* a converted image type (and its pointer types) that equals an existing 2D sampled type is merged into the EARLIER of the two */
        for (uint32_t i = 0; i < m.ni; i++) { const uint32_t *p = ins(&m, i); int rp = res_pos(OPC(p[0])); if (rp == 1) tidx[p[1]] = i; else if (rp == 2) tidx[p[2]] = i; }
        for (uint32_t i = 0; i < m.ni; i++) {
            const uint32_t *p = ins(&m, i);
            if (!(OPC(p[0]) == 25 && WCN(p[0]) >= 9 && p[3] == 6)) continue;
            for (uint32_t j = 0; j < m.ni; j++) {
                const uint32_t *e = ins(&m, j);
                if (OPC(e[0]) == 25 && WCN(e[0]) >= 9 && e[3] == 1 && e[2] == p[2] && e[4] == p[4] && e[5] == p[5] && e[6] == p[6] && e[7] == 1 && e[8] == p[8]) {
                    if (j < i) alias[p[1]] = e[1]; else alias[e[1]] = p[1];
                    break;
                }
            }
        }
        for (uint32_t i = 0; i < m.ni; i++) {   /* pointer types made equal by the merge: the later one goes */
            const uint32_t *p = ins(&m, i);
            if (!(OPC(p[0]) == 32 && WCN(p[0]) >= 4)) continue;
            uint32_t fp = alias[p[3]] ? alias[p[3]] : p[3];
            for (uint32_t j = 0; j < i; j++) {
                const uint32_t *e = ins(&m, j);
                if (OPC(e[0]) == 32 && WCN(e[0]) >= 4 && !alias[e[1]] && e[2] == p[2] && (alias[e[3]] ? alias[e[3]] : e[3]) == fp) { alias[p[1]] = e[1]; break; }
            }
        }
    }
    /* constants (module scope, before the first OpFunction): built here, emitted at the first function */
    {
        uint32_t k = 0;
        for (uint32_t i = 0; i < m.ni; i++) {
            const uint32_t *p = ins(&m, i);
            if (!(OPC(p[0]) == 98 && WCN(p[0]) >= 5 && p[3] < m.bound && is_subimg(&m, m.ty_of[p[3]]))) continue;
            uint32_t ord = k++;
            if (mode == LAGFX_CAUSE_FETCH_SAMPLED) {
                uint32_t cty = p[4] < m.bound ? m.ty_of[p[4]] : 0, ct = cty && m.op_of[cty] == 23 ? m.w[m.defoff[cty] + 2] : cty;
                if (!ct || ct >= m.bound || m.op_of[ct] != 21 || m.w[m.defoff[ct] + 2] != 32) { why = "a fetch coordinate is not a 32-bit integer scalar / vector"; rc = 0; goto done; }
                if (!cache_get(cz, ncz, ct, 2)) {
                    if (ncz >= 8) { why = "too many distinct coordinate types"; rc = 0; goto done; }
                    uint32_t id = next++, o3[3] = { ct, id, 0 };
                    if (wb_inst(&cb, 43, o3, 3)) goto done;
                    cz[ncz].key = ct, cz[ncz].a = 2, cz[ncz].b = id, ncz++;
                }
                continue;
            }
            if (read_mask && (ord >= 32 || !(read_mask >> ord & 1u))) continue;
            uint32_t rt = p[1];
            if (cache_get(cv, ncv, rt, 0)) continue;
            if (rt >= m.bound || m.op_of[rt] != 23 || ncv >= 8) { why = "a read does not produce a vector (or too many result types)"; rc = 0; goto done; }
            uint32_t ct = m.w[m.defoff[rt] + 2], nc = m.w[m.defoff[rt] + 3], half, one;
            if (ct >= m.bound || nc < 1 || nc > 4) { why = "unsupported read result vector"; rc = 0; goto done; }
            uint32_t width = m.w[m.defoff[ct] + 2];
            if (m.op_of[ct] == 22 && width == 32) half = 0x3f000000u, one = 0x3f800000u;
            else if (m.op_of[ct] == 22 && width == 16) half = 0x3800u, one = 0x3c00u;
            else if (m.op_of[ct] == 21 && width == 32) half = 0u, one = 1u;
            else { why = "read component type is not float16/32 or int32"; rc = 0; goto done; }
            if (zero_const) half = one = 0u;   /* 0.0f / 0.0h / 0 */
            uint32_t sid[2];
            for (int q = 0; q < 2; q++) {
                uint32_t have = cache_get(cz, ncz, ct, (uint32_t)q);
                if (!have) {
                    if (ncz >= 8) { why = "too many component types"; rc = 0; goto done; }
                    have = next++;
                    uint32_t o3[3] = { ct, have, q ? one : half };
                    if (wb_inst(&cb, 43, o3, 3)) goto done;
                    cz[ncz].key = ct, cz[ncz].a = (uint32_t)q, cz[ncz].b = have, ncz++;
                }
                sid[q] = have;
            }
            uint32_t comp[6] = { rt, next++, 0, 0, 0, 0 };
            for (uint32_t c = 0; c < nc; c++) comp[2 + c] = c + 1 == nc && nc > 1 ? sid[1] : (nc == 1 ? sid[1] : sid[0]);
            if (wb_inst(&cb, 44, comp, 2 + nc)) goto done;
            cv[ncv].key = rt, cv[ncv].a = 0, cv[ncv].b = comp[1], ncv++;
        }
    }
    /* removal set for CONST_DROP: variables, loaded images, pointer types and the SubpassData image types themselves */
    if (mode == LAGFX_CAUSE_FETCH_CONST_DROP) {
        for (uint32_t id = 1; id < m.bound; id++) if (iavar[id] || dropid[id]) rem[id] = 1;
        for (uint32_t id = 1; id < m.bound; id++) if (is_subimg(&m, id)) rem[id] = 1;
    }
    /* copy, rewriting */
    if (wb_put(&b, in, 5)) goto done;
    {
        uint32_t k = 0;
        int cb_done = 0;
        for (uint32_t i = 0; i < m.ni; i++) {
            const uint32_t *p = ins(&m, i);
            uint32_t op = OPC(p[0]), wc = WCN(p[0]);
            if (op == 54 && !cb_done) { if (wb_put(&b, cb.w, cb.n)) goto done; cb_done = 1; }
            if (op == 17 && wc >= 2 && p[1] == 40 && (mode == LAGFX_CAUSE_FETCH_CONST_DROP || mode == LAGFX_CAUSE_FETCH_SAMPLED)) continue;   /* InputAttachment */
            if (mode == LAGFX_CAUSE_FETCH_SAMPLED) {
                if (op == 71 && wc >= 3 && p[2] == 43 && p[1] < m.bound && iavar[p[1]]) continue;   /* InputAttachmentIndex */
                if ((op == 25 || op == 32) && wc >= 4 && p[1] < m.bound && alias[p[1]]) continue;   /* merged into an identical earlier type */
                if ((op == 71 || op == 72 || op == 5 || op == 6) && wc >= 2 && p[1] < m.bound && alias[p[1]]) continue;
                if (op == 25 && wc >= 9 && p[3] == 6) {
                    uint32_t t[16];
                    memcpy(t, p, (size_t)wc * 4);
                    t[3] = 1 /* 2D */, t[7] = 1 /* Sampled */;
                    if (wb_put(&b, t, wc)) goto done;
                    continue;
                }
                {   /* references to a merged type */
                    uint32_t lo = 0, hi = 0;
                    if (op == 32) lo = hi = 3;
                    else if (op == 27 || op == 28 || op == 29) lo = hi = 2;
                    else if (op == 30 || op == 33) lo = 2, hi = wc - 1;
                    else if (res_pos(op) == 2) lo = hi = 1;
                    if (lo) {
                        uint32_t t[256];
                        int hit = 0;
                        if (wc > 256) { why = "an instruction is too long to remap"; rc = 0; goto done; }
                        memcpy(t, p, (size_t)wc * 4);
                        for (uint32_t z = lo; z <= hi && z < wc; z++) if (t[z] < m.bound && alias[t[z]]) t[z] = alias[t[z]], hit = 1;
                        if (hit) { if (wb_put(&b, t, wc)) goto done; continue; }
                    }
                }
            }
            if (mode == LAGFX_CAUSE_FETCH_CONST_DROP) {
                if ((op == 59 && wc >= 4 && rem[p[2]]) || ((op == 32 || op == 25) && rem[p[1]]) || (op == 61 && wc >= 4 && dropid[p[2]])) continue;
                if ((op == 71 || op == 72 || op == 5 || op == 6) && wc >= 2 && p[1] < m.bound && rem[p[1]]) continue;
                if (op == 15 && wc >= 4) {   /* OpEntryPoint: drop removed ids from the interface list */
                    uint32_t q = 3;
                    while (q < wc && !((p[q] & 0xff000000u) == 0 || (p[q] & 0x00ff0000u) == 0 || (p[q] & 0x0000ff00u) == 0 || (p[q] & 0x000000ffu) == 0)) q++;   /* name string ends at the word holding the NUL */
                    q++;
                    uint32_t *t = malloc((size_t)wc * 4), nt = 0;
                    if (!t) goto done;
                    for (uint32_t z = 0; z < q && z < wc; z++) t[nt++] = p[z];
                    for (uint32_t z = q; z < wc; z++) if (!(p[z] < m.bound && rem[p[z]])) t[nt++] = p[z];
                    t[0] = (nt << 16) | 15u;
                    int e = wb_put(&b, t, nt);
                    free(t);
                    if (e) goto done;
                    continue;
                }
            }
            if (op == 98 && wc >= 5 && p[3] < m.bound && is_subimg(&m, m.ty_of[p[3]])) {
                uint32_t ord = k++;
                if (mode == LAGFX_CAUSE_FETCH_SAMPLED) {
                    uint32_t cty = m.ty_of[p[4]], ct = m.op_of[cty] == 23 ? m.w[m.defoff[cty] + 2] : cty, z = cache_get(cz, ncz, ct, 2);
                    uint32_t o6[6] = { p[1], p[2], p[3], p[4], 2u /* Lod */, z };
                    if (wb_inst(&b, 95 /* OpImageFetch */, o6, 6)) goto done;
                    continue;
                }
                if (!read_mask || (ord < 32 && (read_mask >> ord & 1u))) {
                    uint32_t o3[3] = { p[1], p[2], cache_get(cv, ncv, p[1], 0) };
                    if (wb_inst(&b, 83 /* OpCopyObject */, o3, 3)) goto done;
                    continue;
                }
            }
            if (wb_put(&b, p, wc)) goto done;
        }
    }
    if (mode == LAGFX_CAUSE_FETCH_CONST_DROP) {   /* nothing that is left may still name a removed id (the entry-point interface was rewritten above) */
        for (size_t q = 5; q < b.n;) {
            uint32_t op = OPC(b.w[q]), wc = WCN(b.w[q]);
            if (op != 43 && op != 251 && op != 15 && op != 16 && op != 7 && op != 5 && op != 6 && op != 11 && op != 71 && op != 72) for (uint32_t t = 1; t < wc; t++) if (b.w[q + t] < m.bound && rem[b.w[q + t]]) {
                static char wbuf[96];
                snprintf(wbuf, sizeof wbuf, "a removed input-attachment id (%u) is still referenced by an op %u (not handled)", b.w[q + t], op);
                why = wbuf;
                rc = 0;
                goto done;
            }
            q += wc;
        }
    }
    b.w[3] = next;
    rc = 1;
done:
    if (rc == 1) {
        *out = b.w, *out_words = b.n, b.w = NULL;
        if (info && cap) snprintf(info, cap, "%u SubpassData read(s) in the module; mode %s", nreads, mode == LAGFX_CAUSE_FETCH_CONST ? "const (variables kept)" : mode == LAGFX_CAUSE_FETCH_CONST_DROP ? "const + input attachments removed" : "plain sampled 2D image + OpImageFetch");
    } else if (rc == 0 && info && cap) snprintf(info, cap, "%s", why ? why : "not applicable");
    free(b.w), free(cb.w), free(rem), free(iavar), free(dropid), free(alias), free(tidx);
    mod_free(&m);
    return rc;
}
