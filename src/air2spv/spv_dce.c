/* SPDX-License-Identifier: MIT */
/* libapplegfx-vulkan — dead-code elimination on a finished SPIR-V module, see spv_dce.h. Pure C, no dependencies. */
#include "spv_dce.h"

#include <stdlib.h>
#include <string.h>

#define OPC(w) ((w) & 0xffffu)
#define WCN(w) ((w) >> 16)

/* 0: no result id, 1: result id at word 1, 2: result type at word 1 and result id at word 2 */
static int res_pos(uint32_t op) {
    switch (op) {
    case 0: case 2: case 3: case 4: case 5: case 6: case 8: case 10: case 14: case 15: case 16: case 17: case 39: case 56: case 62: case 63: case 64: case 71: case 72: case 74:
    case 99: case 218: case 219: case 220: case 221: case 224: case 225: case 228: case 246: case 247: case 249: case 250: case 251: case 252: case 253: case 254: case 255:
    case 256: case 317: case 330: case 332: case 4416: case 5380: case 5632: case 5633: return 0;
    case 7: case 11: case 73: case 248: return 1;
    default: return (op >= 19 && op <= 38) ? 1 : 2;
    }
}

/* Is word `pos` an id (not a literal)? Conservative: unknown positions count as ids. A false "id" only OVER-counts uses (keeps code), never removes it. */
static int is_id_pos(uint32_t op, uint32_t pos) {
    switch (op) {
    case 246: return pos < 3; case 247: return pos < 2; case 62: return pos < 3; case 61: return pos < 4; case 54: return pos != 3;
    case 43: return pos < 3; case 12: return pos != 4; case 81: return pos < 4; case 82: return pos < 5; case 79: return pos < 5; case 251: return pos < 3;
    case 59: return pos != 3; case 32: return pos != 2; case 25: return pos < 3; case 21: case 22: return 0; case 16: return pos == 1; case 11: return 0; case 23: case 24: return pos < 3; case 31: return 0; case 5: case 6: case 7: case 3: case 4: case 10: case 17: case 14: return 0;
    case 87: case 88: case 91: case 92: case 95: return pos != 5; case 89: case 90: case 93: case 94: case 96: return pos != 6; case 97: return pos != 7; case 98: return pos != 5;
    default: return 1;
    }
}

/* instruction-aware version: OpEntryPoint has a literal string before its interface ids */
static int idpos(const uint32_t *p, uint32_t pos) {
    uint32_t op = OPC(p[0]), wc = WCN(p[0]);
    if (op == 15) {
        if (pos == 2) return 1;
        if (pos < 3) return 0;
        uint32_t e = 3;   /* first word after the NUL-terminated name */
        while (e < wc) { uint32_t q = p[e++]; if (!(q & 0xffu) || !(q & 0xff00u) || !(q & 0xff0000u) || !(q & 0xff000000u)) break; }
        return pos >= e;
    }
    return is_id_pos(op, pos);
}

static int is_annot(uint32_t op) { return op == 5 || op == 6 || op == 71 || op == 72 || op == 332 || op == 5632 || op == 5633; }
static int is_chain(uint32_t op) { return op == 65 || op == 66 || op == 67 || op == 70; }

typedef struct { uint32_t *w; size_t n, cap; } wb_t;
static int wb_put(wb_t *b, const uint32_t *s, size_t n) {
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        while (c < b->n + n) c *= 2;
        uint32_t *p = realloc(b->w, c * 4);
        if (!p) return -1;
        b->w = p, b->cap = c;
    }
    memcpy(b->w + b->n, s, n * 4), b->n += n;
    return 0;
}

typedef struct {
    const uint32_t *w; size_t n; uint32_t bound, ni, first_fn, nfn, glsl_id;
    size_t *off;
    uint32_t *fi0, *fi1;                       /* per function: first instruction index (OpFunction) / OpFunctionEnd */
    uint32_t *op_of, *def_i, *parent, *uses;   /* per id: defining opcode / instruction index / chain base / use count */
    uint8_t *rm, *dead, *readf, *stubk;        /* per instruction: removed; per id: result removed; per id: pointer read; per instruction: stub kind (1 merge, 2 continue) */
    uint32_t *stubh;
} dce_t;

static void dce_free(dce_t *x) { free(x->off); free(x->fi0); free(x->fi1); free(x->op_of); free(x->def_i); free(x->parent); free(x->uses); free(x->rm); free(x->dead); free(x->readf); free(x->stubk); free(x->stubh); }

static const uint32_t *ip(const dce_t *x, uint32_t i) { return x->w + x->off[i]; }

/* removes instruction i: its id operands lose a use, its result id is dead */
static void rm_inst(dce_t *x, uint32_t i) {
    const uint32_t *p = ip(x, i);
    uint32_t op = OPC(p[0]), wc = WCN(p[0]), rp = (uint32_t)res_pos(op);
    for (uint32_t t = 1; t < wc; t++) {
        if (t == rp) continue;
        if (idpos(p, t) && p[t] < x->bound && x->uses[p[t]]) x->uses[p[t]]--;
    }
    if (rp && wc > rp && p[rp] < x->bound) x->dead[p[rp]] = 1;
    x->rm[i] = 1;
}

/* removable when unused: no side effect, no memory write, no barrier, no derivative-order effect we must keep (a result nobody reads has no observable effect) */
static int pure_op(const dce_t *x, const uint32_t *p) {
    uint32_t op = OPC(p[0]);
    if (op == 12) return WCN(p[0]) >= 5 && x->glsl_id && p[3] == x->glsl_id;
    if (op == 61) return !(WCN(p[0]) > 4 && (p[4] & 1u));   /* not Volatile */
    if (is_chain(op) || (op >= 77 && op <= 84) || (op >= 86 && op <= 98) || (op >= 100 && op <= 107)) return 1;
    return op >= 109 && op <= 217;   /* conversions, arithmetic, relational, bit ops, derivatives (no atomics: 227+) */
}

static int root_wo(const dce_t *x, uint32_t id) {
    for (int d = 0; d < 256 && id < x->bound; d++) {
        if (x->op_of[id] == 59) { const uint32_t *v = ip(x, x->def_i[id]); return WCN(v[0]) >= 4 && v[3] == 7 && !x->readf[id]; }
        if (!x->parent[id]) return 0;
        id = x->parent[id];
    }
    return 0;
}

int lagfx_spv_dce(uint8_t **spv, size_t *bytes, lagfx_spv_dce_stats_t *st) {
    lagfx_spv_dce_stats_t z; if (!st) st = &z;
    memset(st, 0, sizeof *st);
    if (!spv || !*spv || !bytes || *bytes < 20 || (*bytes & 3u)) return 0;
    const char *dis = getenv("LAGFX_NO_SPV_DCE");
    if (dis && dis[0] == '1') return 0;
    const uint32_t *w = (const uint32_t *)(const void *)*spv;
    size_t n = *bytes / 4;
    if (w[0] != 0x07230203u || w[3] == 0 || w[3] > (1u << 24)) return 0;
    st->in_words = (uint32_t)n;
    dce_t x; memset(&x, 0, sizeof x);
    int rc = 0;
    uint32_t ni = 0;
    for (size_t p = 5; p < n;) { uint32_t wc = WCN(w[p]); if (!wc || p + wc > n) return 0; p += wc; ni++; }
    x.w = w, x.n = n, x.bound = w[3], x.ni = ni, x.first_fn = ni;
    x.off = malloc((size_t)(ni + 1) * sizeof(size_t));
    x.fi0 = malloc((size_t)(ni + 1) * 4); x.fi1 = malloc((size_t)(ni + 1) * 4);
    x.op_of = calloc(x.bound + 1, 4); x.def_i = calloc(x.bound + 1, 4); x.parent = calloc(x.bound + 1, 4); x.uses = calloc(x.bound + 1, 4);
    x.rm = calloc(ni + 1, 1); x.dead = calloc(x.bound + 1, 1); x.readf = calloc(x.bound + 1, 1); x.stubk = calloc(ni + 1, 1); x.stubh = calloc(ni + 1, 4);
    if (!x.off || !x.fi0 || !x.fi1 || !x.op_of || !x.def_i || !x.parent || !x.uses || !x.rm || !x.dead || !x.readf || !x.stubk || !x.stubh) { rc = -1; goto done; }
    {
        int infn = 0; uint32_t i = 0;
        for (size_t p = 5; p < n; i++) {
            uint32_t op = OPC(w[p]), wc = WCN(w[p]);
            x.off[i] = p;
            int rp = res_pos(op);
            if (rp && wc > (uint32_t)rp && w[p + rp] < x.bound) x.op_of[w[p + rp]] = op, x.def_i[w[p + rp]] = i;
            if (op == 11 && wc >= 3 && !strncmp((const char *)&w[p + 2], "GLSL.std.450", 13)) x.glsl_id = w[p + 1];
            if (op == 54) { if (x.first_fn == ni) x.first_fn = i; if (infn) goto done; x.fi0[x.nfn] = i; infn = 1; }
            else if (op == 56) { if (!infn) goto done; x.fi1[x.nfn++] = i; infn = 0; }
            p += wc;
        }
        x.off[ni] = n;
        if (infn || x.nfn == 0) goto done;
        for (i = x.first_fn; i < ni; i++) {   /* nothing but functions after the first OpFunction */
            uint32_t op = OPC(w[x.off[i]]);
            if (op == 54 || op == 56) continue;
        }
    }
    /* use counts over everything that is not an annotation / debug name */
    for (uint32_t i = 0; i < ni; i++) {
        const uint32_t *p = ip(&x, i);
        uint32_t op = OPC(p[0]), wc = WCN(p[0]), rp = (uint32_t)res_pos(op);
        if (is_annot(op)) continue;
        for (uint32_t t = 1; t < wc; t++) {
            if (t == rp) continue;
            if (idpos(p, t) && p[t] < x.bound) x.uses[p[t]]++;
        }
    }

    /* ---- A: unreachable blocks (functions with an OpPhi are left alone: a phi would have to lose operands) ---- */
    for (uint32_t k = 0; k < x.nfn; k++) {
        uint32_t i0 = x.fi0[k], i1 = x.fi1[k], nb = 0, hasphi = 0;
        for (uint32_t i = i0; i <= i1; i++) { uint32_t op = OPC(w[x.off[i]]); if (op == 248) nb++; else if (op == 245) hasphi = 1; }
        if (nb < 2 || hasphi) continue;
        uint32_t *bf = malloc((size_t)nb * 5 * 4);
        uint8_t *reach = calloc(nb, 1), *sref = calloc(nb, 1);
        uint32_t *l2b = calloc(x.bound + 1, 4);
        if (!bf || !reach || !sref || !l2b) { free(bf); free(reach); free(sref); free(l2b); rc = -1; goto done; }
        uint32_t *be = bf + nb, *hdr = bf + 2 * nb, *stk = bf + 3 * nb;
        uint32_t b = 0;
        for (uint32_t i = i0; i <= i1; i++) if (OPC(w[x.off[i]]) == 248) { bf[b] = i; if (b) be[b - 1] = i - 1; l2b[w[x.off[i] + 1]] = b + 1; hdr[b] = 0; b++; }
        be[nb - 1] = i1 - 1;
        uint32_t sp = 0;
        reach[0] = 1, stk[sp++] = 0;
        while (sp) {
            uint32_t cur = stk[--sp];
            const uint32_t *t = ip(&x, be[cur]);
            uint32_t top = OPC(t[0]), twc = WCN(t[0]);
#define GO(lbl) do { uint32_t l_ = (lbl); if (l_ < x.bound && l2b[l_]) { uint32_t t_ = l2b[l_] - 1; if (!reach[t_]) { reach[t_] = 1; stk[sp++] = t_; } } } while (0)
            if (top == 249) GO(t[1]);
            else if (top == 250) { GO(t[2]); GO(t[3]); }
            else if (top == 251) {
                uint32_t sel = t[1], sty = 0, lw = 1;
                if (sel < x.bound && x.op_of[sel]) { const uint32_t *d = ip(&x, x.def_i[sel]); sty = WCN(d[0]) >= 3 ? d[1] : 0; }
                if (sty && sty < x.bound && x.op_of[sty] == 21) { const uint32_t *d = ip(&x, x.def_i[sty]); if (WCN(d[0]) >= 3 && d[2] == 64) lw = 2; }
                GO(t[2]);
                for (uint32_t q = 3; q + lw < twc; q += lw + 1) GO(t[q + lw]);
            }
#undef GO
        }
        uint32_t nrm = 0;
        for (b = 0; b < nb; b++) {
            if (!reach[b]) { nrm++; continue; }
            for (uint32_t i = bf[b]; i <= be[b]; i++) {
                const uint32_t *p = ip(&x, i);
                uint32_t op = OPC(p[0]);
                if (op == 247 && p[1] < x.bound && l2b[p[1]] && !reach[l2b[p[1]] - 1]) sref[l2b[p[1]] - 1] |= 1;
                else if (op == 246) {
                    if (p[1] < x.bound && l2b[p[1]] && !reach[l2b[p[1]] - 1]) sref[l2b[p[1]] - 1] |= 1;
                    if (p[2] < x.bound && l2b[p[2]] && !reach[l2b[p[2]] - 1]) sref[l2b[p[2]] - 1] |= 2, hdr[l2b[p[2]] - 1] = w[x.off[bf[b]] + 1];
                }
            }
        }
        if (nrm) {
            for (b = 0; b < nb; b++) {
                if (reach[b]) continue;
                uint32_t lab = w[x.off[bf[b]] + 1];
                if (sref[b] && be[b] == bf[b] + 1) continue;   /* already a label + terminator stub (a previous run) */
                if (sref[b]) {   /* a merge / continue target of a reachable construct: keep its OpLabel, replace the body by OpUnreachable / a back edge */
                    uint32_t hh = hdr[b];
                    if ((sref[b] & 2) && !(hh && hh < x.bound && l2b[hh] && reach[l2b[hh] - 1])) hh = 0;
                    x.stubk[bf[b]] = (sref[b] & 2) && hh ? 2 : 1, x.stubh[bf[b]] = hh;
                    for (uint32_t i = bf[b] + 1; i <= be[b]; i++) rm_inst(&x, i);
                    st->block_stubs++;
                    (void)lab;
                } else {
                    for (uint32_t i = bf[b]; i <= be[b]; i++) rm_inst(&x, i);
                    st->blocks++;
                }
            }
        }
        free(bf); free(reach); free(sref); free(l2b);
    }
    /* the stub back edge names the loop header: that is a use */
    for (uint32_t i = 0; i < ni; i++) if (x.stubk[i] == 2) x.uses[x.stubh[i]]++;

    /* ---- B: Function variables that are never read ---- */
    for (uint32_t i = x.first_fn; i < ni; i++) {
        if (x.rm[i]) continue;
        const uint32_t *p = ip(&x, i);
        uint32_t op = OPC(p[0]), wc = WCN(p[0]), rp = (uint32_t)res_pos(op);
        uint32_t skip1 = 0, skip2 = 0;   /* operand positions that merely WRITE through a pointer */
        if (op == 62 || op == 63 || op == 64) skip1 = 1;
        if (is_chain(op)) { skip1 = 3; if (wc >= 5 && p[2] < x.bound && p[3] < x.bound) x.parent[p[2]] = p[3]; }
        for (uint32_t t = 1; t < wc; t++) {
            if (t == rp || t == skip1 || t == skip2) continue;
            if (idpos(p, t) && p[t] < x.bound) x.readf[p[t]] = 1;
        }
    }
    for (uint32_t i = ni; i-- > x.first_fn;) {   /* a read chain reads its base (a base is defined before its chain: one backward sweep) */
        if (x.rm[i]) continue;
        const uint32_t *p = ip(&x, i);
        if (is_chain(OPC(p[0])) && WCN(p[0]) >= 5 && p[2] < x.bound && p[3] < x.bound && x.readf[p[2]]) x.readf[p[3]] = 1;
    }
    for (uint32_t i = x.first_fn; i < ni; i++) {
        if (x.rm[i]) continue;
        const uint32_t *p = ip(&x, i);
        uint32_t op = OPC(p[0]), wc = WCN(p[0]);
        if (op == 59 && wc >= 4 && p[3] == 7 && !x.readf[p[2]]) { rm_inst(&x, i); st->vars++; }
        else if (is_chain(op) && wc >= 5 && root_wo(&x, p[3])) { rm_inst(&x, i); st->chains++; }
        else if ((op == 62 || op == 63 || op == 64) && wc >= 3 && root_wo(&x, p[1])) { rm_inst(&x, i); st->stores++; }
    }

    /* ---- C: unused pure results; D: uncalled functions (repeat: each can free the other) ---- */
    for (int round = 0; round < 64; round++) {
        int again = 0;
        for (uint32_t i = ni; i-- > x.first_fn;) {
            if (x.rm[i]) continue;
            const uint32_t *p = ip(&x, i);
            uint32_t op = OPC(p[0]), rp = (uint32_t)res_pos(op);
            if (op == 59 && WCN(p[0]) >= 4 && p[3] == 7 && x.uses[p[2]] == 0) { rm_inst(&x, i); st->vars++; again = 1; continue; }
            if (rp == 2 && pure_op(&x, p) && p[2] < x.bound && x.uses[p[2]] == 0) { rm_inst(&x, i); st->pure++; again = 1; }
        }
        for (uint32_t k = x.nfn; k-- > 0;) {
            if (x.rm[x.fi0[k]]) continue;
            uint32_t fid = ip(&x, x.fi0[k])[2];
            if (fid >= x.bound || x.uses[fid]) continue;
            for (uint32_t i = x.fi0[k]; i <= x.fi1[k]; i++) if (!x.rm[i]) rm_inst(&x, i);
            st->funcs++; again = 1;
        }
        if (!again) break;
    }
    /* ---- E: unused types / constants / undefs (spec constants and resource variables are never touched) ---- */
    for (uint32_t i = x.first_fn; i-- > 0;) {
        const uint32_t *p = ip(&x, i);
        uint32_t op = OPC(p[0]);
        int ok = (op >= 19 && op <= 38) || op == 41 || op == 42 || op == 43 || op == 44 || op == 46 || op == 1;
        if (!ok || WCN(p[0]) < 2) continue;
        uint32_t id = op == 1 || (op >= 41 && op <= 46) ? p[2] : p[1];
        if (id < x.bound && x.uses[id] == 0) { rm_inst(&x, i); st->globals++; }
    }
    if (!(st->blocks + st->block_stubs + st->vars + st->stores + st->chains + st->pure + st->funcs + st->globals)) goto done;

    /* safety net: no kept instruction may name a removed id */
    for (uint32_t i = 0; i < ni; i++) {
        if (x.rm[i]) continue;
        const uint32_t *p = ip(&x, i);
        uint32_t op = OPC(p[0]), wc = WCN(p[0]), rp = (uint32_t)res_pos(op);
        if (is_annot(op)) continue;
        for (uint32_t t = 1; t < wc; t++) {
            if (t == rp) continue;
            if (idpos(p, t) && p[t] < x.bound && x.dead[p[t]]) { memset(st, 0, sizeof *st); st->in_words = (uint32_t)n; goto done; }
        }
    }
    {
        wb_t o = { 0 };
        if (wb_put(&o, w, 5)) { free(o.w); rc = -1; goto done; }
        for (uint32_t i = 0; i < ni; i++) {
            const uint32_t *p = ip(&x, i);
            uint32_t op = OPC(p[0]), wc = WCN(p[0]);
            if (x.rm[i]) continue;
            if (is_annot(op) && wc >= 2 && p[1] < x.bound && x.dead[p[1]]) continue;
            if (wb_put(&o, p, wc)) { free(o.w); rc = -1; goto done; }
            if (x.stubk[i]) {
                uint32_t s2[2] = { (2u << 16) | 249u, x.stubh[i] }, s1[1] = { (1u << 16) | 255u };
                if (x.stubk[i] == 2 ? wb_put(&o, s2, 2) : wb_put(&o, s1, 1)) { free(o.w); rc = -1; goto done; }
            }
        }
        free(*spv);
        *spv = (uint8_t *)o.w; *bytes = o.n * 4; st->out_words = (uint32_t)o.n;
        rc = 1;
    }
done:
    dce_free(&x);
    if (rc != 1) { if (rc == 0) st->blocks = st->block_stubs = st->vars = st->stores = st->chains = st->pure = st->funcs = st->globals = 0; }
    return rc;
}
