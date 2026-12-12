/*
 * libapplegfx-vulkan — config-driven specialization of an AIR fragment function (runtime, no LLVM). See air_spec.h for the contract.
 * src/air2spv/air_spec.c
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * Clean-room: written from the LLVM bitcode format documentation (record layouts, relative value numbering) and this project's own reader; no LLVM code and no
 * other project's code.
 *
 * Shape: (1) decode the records of the entry function into a flat table (block, result id, result shape); (2) sparse conditional constant propagation over the
 * integer values that derive from loads of the config argument. Every lattice value carries the set of config bytes it depends on; a phi also depends on every
 * decision taken so far (which of its incomings are live depends on them), so the analysis is repeated with the accumulated set until it is stable; (3) rewrite:
 * decided terminators become `br`, unreachable blocks and dead phi edges go, a phi left with one value is replaced by it, unused pure instructions go, value ids
 * and block numbers are compacted; (4) the new body replaces the old one in the module.
 */
#include "air2spv/air_spec.h"
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "common/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NOID 0xffffffffu
enum { S_TOP = 0, S_CONST = 1, S_OVER = 2, S_PTR = 3 };
enum { K_OTHER = 0, K_INT = 1, K_PTR = 2 };
enum { R_REL = 0, R_ABS = 1 };

typedef struct { uint8_t st, n; uint64_t v[8]; uint64_t sup; } lv_t;      /* S_CONST: n lanes (masked to the lane width); S_PTR: v[0] = byte offset into the config */
typedef struct { uint8_t kind, lanes; uint16_t w; } vt_t;                  /* lanes 0 = scalar */
typedef struct { uint32_t pos; uint8_t kind; } slot_t;

typedef struct {
    uint32_t code, raw, n;
    const uint64_t *ops;
    uint32_t bb, id, num; /* id: absolute id of the result (NOID if none); num: the value number this instruction would get */
    bool produces;
    vt_t t;
    uint32_t callee, fnty, argpos;   /* CALL */
    bool live;
} ix_t;

typedef struct {
    const lagfx_air_module_t *m;
    const lagfx_air_function_body_t *body;
    const lagfx_air_type_t *ts; uint32_t nt;
    const lagfx_air_function_t *fns; uint32_t nfn;
    uint32_t ng, mod_base, arg_base, nargs, lc_base, nlc, inst_base;
    uint32_t cfg_arg; const uint8_t *cfg; uint32_t cfg_len;
    ix_t *x; uint32_t nx;
    uint32_t nbb;
    uint32_t *bb_first, *bb_term;
    uint32_t *succ_off, *succ, nsucc;
    uint8_t *edge_ok, *bb_exec, *decided;
    lv_t *lat; vt_t *vt; uint32_t nlat;
    uint64_t mextra, mfinal;
    uint32_t cfg_loads;
    char why[96];
} S_t;

static void fail(S_t *s, const char *w) { if (!s->why[0]) snprintf(s->why, sizeof s->why, "%s", w); }

/* ---- types ------------------------------------------------------------------------------------------------------------------------------------------------ */
static vt_t vt_of(const S_t *s, uint32_t ty) {
    vt_t r = { K_OTHER, 0, 0 };
    if (ty >= s->nt) return r;
    const lagfx_air_type_t *t = &s->ts[ty];
    if (t->kind == LAGFX_AIR_TYPE_INTEGER && t->num_op >= 1u && t->op[0] <= 64u && t->op[0] >= 1u) { r.kind = K_INT; r.w = (uint16_t)t->op[0]; }
    else if (t->kind == LAGFX_AIR_TYPE_POINTER) r.kind = K_PTR;
    else if (t->kind == LAGFX_AIR_TYPE_VECTOR && t->num_op >= 2u && t->op[0] >= 1u && t->op[0] <= 8u && t->op[1] < s->nt) {
        const lagfx_air_type_t *e = &s->ts[t->op[1]];
        if (e->kind == LAGFX_AIR_TYPE_INTEGER && e->num_op >= 1u && e->op[0] <= 64u && e->op[0] >= 1u) { r.kind = K_INT; r.w = (uint16_t)e->op[0]; r.lanes = (uint8_t)t->op[0]; }
    }
    return r;
}
static uint8_t nl(vt_t t) { return t.lanes ? t.lanes : 1u; }
static uint64_t wmask(uint32_t w) { return w >= 64u ? ~0ull : ((1ull << w) - 1ull); }
static int64_t sx(uint64_t v, uint32_t w) { v &= wmask(w); if (w >= 64u) return (int64_t)v; return (v & (1ull << (w - 1u))) ? (int64_t)(v | ~wmask(w)) : (int64_t)v; }
static inline uint32_t rel_abs(uint32_t num, uint64_t op) { return num - (uint32_t)op; }
static int64_t sign_rot(uint64_t v) { return (v & 1u) ? -(int64_t)(v >> 1) : (int64_t)(v >> 1); }
static uint64_t sign_rot_enc(int64_t d) { return d >= 0 ? ((uint64_t)d << 1) : (((uint64_t)(-d)) << 1) | 1u; }

/* ---- operand slots ---------------------------------------------------------------------------------------------------------------------------------------- */
/* The value-operand slots of a record other than phi (relative or absolute ids); bb slots are handled by the terminator code. -1 = record not understood. */
static int slots_of(const S_t *s, const ix_t *x, slot_t *out) {
    int k = 0; const uint32_t n = x->n;
#define REL(p) do { if ((p) < n) { out[k].pos = (p); out[k].kind = R_REL; k++; } else return -1; } while (0)
    switch (x->raw) {
    case 1: case 15: return 0;
    case 2: case 28: if (n < 3u) return -1; REL(0); REL(1); return k;
    case 3: case 56: case 20: case 58: case 26: REL(0); return k;
    case 29: REL(0); REL(1); REL(2); return k;
    case 6: REL(0); REL(1); return k;
    case 7: case 8: REL(0); REL(1); REL(2); return k;
    case 27: case 44: REL(0); REL(1); return k;
    case 43: if (n < 3u) return -1; for (uint32_t p = 2; p < n; p++) REL(p); return k;
    case 10: if (n >= 1u) REL(0); return k;
    case 19: if (n < 3u) return -1; out[0].pos = 2; out[0].kind = R_ABS; return 1;
    case 11: if (n == 3u) REL(2); return k;
    case 12: if (n < 3u) return -1; REL(1); for (uint32_t p = 3; p + 1u < n; p += 2u) { out[k].pos = p; out[k].kind = R_ABS; k++; } return k;
    case 34: {
        REL(x->argpos - 1u);   /* the callee */
        const uint32_t np = s->ts[x->fnty].num_op - 2u;
        if (x->argpos + np != n) return -1;                 /* varargs / malformed */
        for (uint32_t i = 0; i < np; i++) { if (s->ts[s->ts[x->fnty].op[2u + i]].kind == LAGFX_AIR_TYPE_LABEL) return -1; REL(x->argpos + i); }
        return k;
    }
    default: return -1;
    }
#undef REL
}

/* ---- lattice ---------------------------------------------------------------------------------------------------------------------------------------------- */
static void lv_over(lv_t *r) { memset(r, 0, sizeof *r); r->st = S_OVER; }
static const lv_t *LV(const S_t *s, uint32_t id) { static const lv_t over = { S_OVER, 0, { 0 }, 0 }; return id < s->nlat ? &s->lat[id] : &over; }
static vt_t VT(const S_t *s, uint32_t id) { vt_t o = { K_OTHER, 0, 0 }; return id < s->nlat ? s->vt[id] : o; }
static bool lv_same(const lv_t *a, const lv_t *b) {
    if (a->st != b->st) return false;
    if (a->st == S_CONST) return a->n == b->n && !memcmp(a->v, b->v, sizeof(uint64_t) * a->n);
    if (a->st == S_PTR) return a->v[0] == b->v[0];
    return true;
}
/* old := join(old, nw); true when old changed */
static bool lv_join(lv_t *old, const lv_t *nw) {
    if (old->st == S_OVER || nw->st == S_TOP) return false;
    if (old->st == S_TOP) { *old = *nw; return true; }
    if (nw->st == S_OVER || !lv_same(old, nw)) { uint64_t sup = old->sup | nw->sup; lv_over(old); old->sup = sup; return true; }
    if ((old->sup | nw->sup) != old->sup) { old->sup |= nw->sup; return true; }
    return false;
}

static bool lane_op(int op, uint32_t w, uint64_t a, uint64_t b, uint64_t *r) {
    const uint64_t M = wmask(w);
    a &= M; b &= M;
    switch (op) {
    case 0: *r = (a + b) & M; return true;
    case 1: *r = (a - b) & M; return true;
    case 2: *r = (a * b) & M; return true;
    case 3: if (!b) return false; *r = a / b; return true;
    case 4: { if (!b) return false; int64_t x = sx(a, w), y = sx(b, w); if (y == -1 && a == (1ull << (w - 1u))) return false; *r = (uint64_t)(x / y) & M; return true; }
    case 5: if (!b) return false; *r = a % b; return true;
    case 6: { if (!b) return false; int64_t x = sx(a, w), y = sx(b, w); if (y == -1) { *r = 0; return true; } *r = (uint64_t)(x % y) & M; return true; }
    case 7: if (b >= w) return false; *r = (a << b) & M; return true;
    case 8: if (b >= w) return false; *r = a >> b; return true;
    case 9: if (b >= w) return false; *r = (uint64_t)(sx(a, w) >> b) & M; return true;
    case 10: *r = a & b; return true;
    case 11: *r = a | b; return true;
    case 12: *r = a ^ b; return true;
    default: return false;
    }
}
static bool lane_cmp(int pred, uint32_t w, uint64_t a, uint64_t b, bool *r) {
    const uint64_t M = wmask(w); a &= M; b &= M;
    const int64_t sa = sx(a, w), sb = sx(b, w);
    switch (pred) {
    case 32: *r = a == b; return true;   case 33: *r = a != b; return true;
    case 34: *r = a > b; return true;    case 35: *r = a >= b; return true;
    case 36: *r = a < b; return true;    case 37: *r = a <= b; return true;
    case 38: *r = sa > sb; return true;  case 39: *r = sa >= sb; return true;
    case 40: *r = sa < sb; return true;  case 41: *r = sa <= sb; return true;
    default: return false;
    }
}

static const char *callee_name(const S_t *s, const ix_t *x) {
    if (x->callee < s->ng || x->callee - s->ng >= s->nfn) return NULL;
    return lagfx_air_module_string(s->m, s->fns[x->callee - s->ng].name_offset);
}

/* Size / alignment of an AIR type with the data layout's natural alignment; a packed struct has alignment 1 and no padding. (lagfx_air2spv_type_layout is not packed-aware.) */
static bool lay(const S_t *s, uint32_t ty, uint64_t *size, uint64_t *align, int depth) {
    if (ty >= s->nt || depth > 8) return false;
    const lagfx_air_type_t *t = &s->ts[ty];
    switch (t->kind) {
    case LAGFX_AIR_TYPE_FLOAT: *size = 4; *align = 4; return true;
    case LAGFX_AIR_TYPE_HALF: *size = 2; *align = 2; return true;
    case LAGFX_AIR_TYPE_DOUBLE: case LAGFX_AIR_TYPE_POINTER: *size = 8; *align = 8; return true;
    case LAGFX_AIR_TYPE_INTEGER: { const uint32_t w = t->num_op >= 1u ? t->op[0] : 32u; uint64_t b = (w + 7u) / 8u; if (b == 0u) b = 1u; *size = b; *align = b; return true; }
    case LAGFX_AIR_TYPE_VECTOR: {
        uint64_t es, ea; const uint32_t n = t->num_op >= 1u ? t->op[0] : 0u;
        if (n == 0u || !lay(s, t->num_op >= 2u ? t->op[1] : ~0u, &es, &ea, depth + 1)) return false;
        uint64_t raw = es * n, a = 1; while (a < raw) a <<= 1;   /* alignment: the vector's size rounded up to a power of two (the AIR data layout's vNN:NN:NN entries) */
        *align = a; *size = (raw + a - 1u) / a * a; return true;
    }
    case LAGFX_AIR_TYPE_ARRAY: {
        uint64_t es, ea; const uint32_t n = t->num_op >= 1u ? t->op[0] : 0u;
        if (!lay(s, t->num_op >= 2u ? t->op[1] : ~0u, &es, &ea, depth + 1)) return false;
        *size = (es + ea - 1u) / ea * ea * n; *align = ea; return true;
    }
    case LAGFX_AIR_TYPE_STRUCT_ANON: case LAGFX_AIR_TYPE_STRUCT_NAMED: {
        const bool packed = t->num_op >= 1u && t->op[0] != 0u; const uint32_t nf = t->num_op > 1u ? t->num_op - 1u : 0u;
        uint64_t off = 0, ma = 1;
        for (uint32_t i = 0; i < nf; i++) {
            uint64_t fs, fa; if (!lay(s, t->op[1u + i], &fs, &fa, depth + 1)) return false;
            if (packed) fa = 1;
            off = (off + fa - 1u) / fa * fa + fs; if (fa > ma) ma = fa;
        }
        *size = (off + ma - 1u) / ma * ma; *align = ma; return true;
    }
    default: return false;
    }
}

static bool struct_off(const S_t *s, uint32_t sty, uint64_t idx, uint64_t *off, uint32_t *mty) {
    const lagfx_air_type_t *t = &s->ts[sty];
    const uint32_t nf = t->num_op > 1u ? t->num_op - 1u : 0u;
    if (idx >= nf) return false;
    const bool packed = t->op[0] != 0u;
    uint64_t o = 0;
    for (uint32_t i = 0; i <= idx; i++) {
        uint64_t ms, ma;
        if (!lay(s, t->op[1u + i], &ms, &ma, 0)) return false;
        if (packed) ma = 1;
        o = (o + ma - 1u) / ma * ma;
        if (i == idx) { *off = o; *mty = t->op[1u + i]; return true; }
        o += ms;
    }
    return false;
}

/* Evaluates one non-phi, value-producing instruction from the current lattice. */
static void eval_inst(S_t *s, const ix_t *x, lv_t *r) {
    lv_over(r);
    if (x->t.kind == K_OTHER) return;
#define OPD(p) rel_abs(x->num, x->ops[(p)])
    switch (x->raw) {
    case 2: {   /* binop [lhs, rhs, opcode, flags?] */
        if (x->t.kind != K_INT) return;
        const lv_t *a = LV(s, OPD(0)), *b = LV(s, OPD(1));
        if (a->st == S_TOP || b->st == S_TOP) { r->st = S_TOP; return; }
        if (a->st != S_CONST || b->st != S_CONST || a->n != nl(x->t) || b->n != a->n) return;
        lv_t o; memset(&o, 0, sizeof o); o.st = S_CONST; o.n = a->n; o.sup = a->sup | b->sup;
        for (uint32_t k = 0; k < a->n; k++) if (!lane_op((int)x->ops[2], x->t.w, a->v[k], b->v[k], &o.v[k])) return;
        *r = o; return;
    }
    case 3: {   /* cast [op, destty, opcode, flags?] */
        if (x->t.kind != K_INT) return;
        const lv_t *a = LV(s, OPD(0)); const vt_t sv = VT(s, OPD(0));
        if (a->st == S_TOP) { r->st = S_TOP; return; }
        if (a->st != S_CONST || sv.kind != K_INT || a->n != nl(x->t) || nl(sv) != a->n) return;
        const int op = (int)x->ops[2];
        lv_t o; memset(&o, 0, sizeof o); o.st = S_CONST; o.n = a->n; o.sup = a->sup;
        for (uint32_t k = 0; k < a->n; k++) {
            const uint64_t v = a->v[k] & wmask(sv.w);
            if (op == 0) o.v[k] = v & wmask(x->t.w);
            else if (op == 1) o.v[k] = v & wmask(x->t.w);
            else if (op == 2) o.v[k] = (uint64_t)sx(v, sv.w) & wmask(x->t.w);
            else if (op == 11 && sv.w == x->t.w && sv.lanes == x->t.lanes) o.v[k] = v;
            else return;
        }
        if ((op == 0 && x->t.w > sv.w) || (op != 0 && op != 11 && x->t.w < sv.w)) return;   /* widths that do not fit the opcode: leave it */
        *r = o; return;
    }
    case 28: {   /* cmp2 [lhs, rhs, pred, flags?] */
        const lv_t *a = LV(s, OPD(0)), *b = LV(s, OPD(1)); const vt_t at = VT(s, OPD(0));
        if (at.kind != K_INT) return;
        if (a->st == S_TOP || b->st == S_TOP) { r->st = S_TOP; return; }
        if (a->st != S_CONST || b->st != S_CONST || a->n != b->n || a->n != nl(at)) return;
        lv_t o; memset(&o, 0, sizeof o); o.st = S_CONST; o.n = a->n; o.sup = a->sup | b->sup;
        for (uint32_t k = 0; k < a->n; k++) { bool q; if (!lane_cmp((int)x->ops[2], at.w, a->v[k], b->v[k], &q)) return; o.v[k] = q; }
        *r = o; return;
    }
    case 29: {   /* vselect [tv, fv, cond] */
        if (x->t.kind != K_INT) return;
        const lv_t *tv = LV(s, OPD(0)), *fv = LV(s, OPD(1)), *c = LV(s, OPD(2));
        if (c->st == S_TOP) { r->st = S_TOP; return; }
        if (c->st == S_CONST && c->n == 1u) {
            const lv_t *arm = (c->v[0] & 1u) ? tv : fv;
            if (arm->st == S_TOP) { r->st = S_TOP; return; }
            if (arm->st != S_CONST) return;
            *r = *arm; r->sup |= c->sup; return;
        }
        if (c->st == S_CONST && c->n > 1u && tv->st == S_CONST && fv->st == S_CONST && tv->n == c->n && fv->n == c->n && nl(x->t) == c->n) {
            lv_t o; memset(&o, 0, sizeof o); o.st = S_CONST; o.n = c->n; o.sup = c->sup | tv->sup | fv->sup;
            for (uint32_t k = 0; k < c->n; k++) o.v[k] = (c->v[k] & 1u) ? tv->v[k] : fv->v[k];
            *r = o; return;
        }
        if (tv->st == S_TOP || fv->st == S_TOP) { r->st = S_TOP; return; }
        if (tv->st == S_CONST && fv->st == S_CONST && lv_same(tv, fv)) { *r = *tv; r->sup = tv->sup | fv->sup; }
        return;
    }
    case 6: {   /* extractelement [vec, idx] */
        if (x->t.kind != K_INT) return;
        const lv_t *v = LV(s, OPD(0)), *i = LV(s, OPD(1));
        if (v->st == S_TOP || i->st == S_TOP) { r->st = S_TOP; return; }
        if (v->st != S_CONST || i->st != S_CONST || i->n != 1u || i->v[0] >= v->n) return;
        memset(r, 0, sizeof *r); r->st = S_CONST; r->n = 1; r->v[0] = v->v[i->v[0]]; r->sup = v->sup | i->sup; return;
    }
    case 7: {   /* insertelement [vec, elt, idx] */
        if (x->t.kind != K_INT) return;
        const lv_t *v = LV(s, OPD(0)), *e = LV(s, OPD(1)), *i = LV(s, OPD(2));
        if (v->st == S_TOP || e->st == S_TOP || i->st == S_TOP) { r->st = S_TOP; return; }
        if (v->st != S_CONST || e->st != S_CONST || i->st != S_CONST || e->n != 1u || i->n != 1u || i->v[0] >= v->n) return;
        *r = *v; r->v[i->v[0]] = e->v[0] & wmask(x->t.w); r->sup = v->sup | e->sup | i->sup; return;
    }
    case 43: {  /* gep [inbounds, srcty, base, idx...] */
        const lv_t *b = LV(s, OPD(2));
        if (b->st == S_TOP) { r->st = S_TOP; return; }
        if (b->st != S_PTR) return;
        uint32_t ty = (uint32_t)x->ops[1]; uint64_t off = b->v[0], sup = b->sup;
        for (uint32_t p = 3; p < x->n; p++) {
            const lv_t *iv = LV(s, OPD(p)); const vt_t it = VT(s, OPD(p));
            if (iv->st == S_TOP) { r->st = S_TOP; return; }
            if (iv->st != S_CONST || iv->n != 1u || it.kind != K_INT) return;
            const int64_t ix = sx(iv->v[0], it.w); sup |= iv->sup;
            if (ty >= s->nt) return;
            if (p == 3u) { uint64_t sz, al; if (!lay(s, ty, &sz, &al, 0)) return; off += (uint64_t)ix * sz; continue; }
            const lagfx_air_type_t *t = &s->ts[ty];
            if (t->kind == LAGFX_AIR_TYPE_STRUCT_NAMED || t->kind == LAGFX_AIR_TYPE_STRUCT_ANON) {
                uint64_t mo; uint32_t mt;
                if (ix < 0 || !struct_off(s, ty, (uint64_t)ix, &mo, &mt)) return;
                off += mo; ty = mt;
            } else if (t->kind == LAGFX_AIR_TYPE_ARRAY && t->num_op >= 2u) {
                uint64_t sz, al; if (!lay(s, t->op[1], &sz, &al, 0)) return;
                off += (uint64_t)ix * (al ? ((sz + al - 1u) / al) * al : sz); ty = t->op[1];
            } else return;
        }
        memset(r, 0, sizeof *r); r->st = S_PTR; r->v[0] = off; r->sup = sup; return;
    }
    case 20: {  /* load [ptr, ty, align, vol] */
        const lv_t *p = LV(s, OPD(0));
        if (p->st == S_TOP) { r->st = S_TOP; return; }
        if (p->st != S_PTR || x->t.kind != K_INT || x->n < 4u || x->ops[3] != 0u || (x->t.w & 7u)) return;
        const uint32_t eb = x->t.w / 8u, nn = nl(x->t);
        if (p->v[0] > s->cfg_len || (uint64_t)eb * nn > s->cfg_len - p->v[0]) return;
        memset(r, 0, sizeof *r); r->st = S_CONST; r->n = (uint8_t)nn; r->sup = p->sup;
        for (uint32_t k = 0; k < nn; k++) {
            uint64_t v = 0;
            for (uint32_t b = 0; b < eb; b++) { const uint64_t o = p->v[0] + (uint64_t)k * eb + b; v |= (uint64_t)s->cfg[o] << (8u * b); r->sup |= 1ull << o; }
            r->v[k] = v;
        }
        return;
    }
    case 34: {  /* call: air.any / air.all of a constant i1 vector */
        const char *nm = callee_name(s, x);
        if (!nm || x->t.kind != K_INT || x->t.w != 1u || x->t.lanes) return;
        const bool any = !strncmp(nm, "air.any.", 8), all = !strncmp(nm, "air.all.", 8);
        if (!any && !all) return;
        const lv_t *a = LV(s, OPD(x->argpos));
        if (a->st == S_TOP) { r->st = S_TOP; return; }
        if (a->st != S_CONST) return;
        bool acc = all;
        for (uint32_t k = 0; k < a->n; k++) { const bool b = (a->v[k] & 1u) != 0u; acc = any ? (acc || b) : (acc && b); }
        memset(r, 0, sizeof *r); r->st = S_CONST; r->n = 1; r->v[0] = acc; r->sup = a->sup; return;
    }
    case 58: {  /* freeze */
        const lv_t *a = LV(s, OPD(0));
        if (a->st == S_TOP) { r->st = S_TOP; return; }
        if (a->st == S_CONST) *r = *a;
        return;
    }
    default: return;
    }
#undef OPD
}

static bool edge_exec(const S_t *s, uint32_t pred, uint32_t to) {
    for (uint32_t k = s->succ_off[pred]; k < s->succ_off[pred + 1u]; k++) if (s->succ[k] == to && s->edge_ok[k]) return true;
    return false;
}

static void eval_phi(S_t *s, const ix_t *x, lv_t *r) {
    memset(r, 0, sizeof *r);   /* TOP */
    if (x->t.kind == K_OTHER || x->t.kind == K_PTR) { lv_over(r); return; }
    const uint32_t np = (x->n - 1u) / 2u;
    bool have = false;
    for (uint32_t j = 0; j < np; j++) {
        const uint32_t pred = (uint32_t)x->ops[2u + 2u * j];
        if (pred >= s->nbb || !edge_exec(s, pred, x->bb)) continue;
        const uint32_t v = (uint32_t)((int64_t)x->num - sign_rot(x->ops[1u + 2u * j]));
        const lv_t *l = LV(s, v);
        if (l->st == S_TOP) continue;
        if (l->st != S_CONST) { lv_over(r); return; }
        if (!have) { *r = *l; have = true; }
        else if (!lv_same(r, l)) { lv_over(r); return; }
        else r->sup |= l->sup;
    }
    if (have) r->sup |= s->mextra;
}

/* ---- SCCP run ---------------------------------------------------------------------------------------------------------------------------------------------- */
static bool run_sccp(S_t *s) {
    memset(s->edge_ok, 0, s->nsucc); memset(s->bb_exec, 0, s->nbb);
    for (uint32_t i = 0; i < s->nx; i++) if (s->x[i].produces) memset(&s->lat[s->x[i].id], 0, sizeof(lv_t));   /* TOP */
    s->bb_exec[0] = 1;
    for (int iter = 0; iter < 400; iter++) {
        bool changed = false;
        for (uint32_t b = 0; b < s->nbb; b++) {
            if (!s->bb_exec[b]) continue;
            for (uint32_t i = s->bb_first[b]; i <= s->bb_term[b]; i++) {
                const ix_t *x = &s->x[i];
                if (!x->produces) continue;
                lv_t nw;
                if (x->raw == 16u) eval_phi(s, x, &nw); else eval_inst(s, x, &nw);
                if (lv_join(&s->lat[x->id], &nw)) changed = true;
            }
            const ix_t *t = &s->x[s->bb_term[b]];
            const uint32_t so = s->succ_off[b], ns = s->succ_off[b + 1u] - so;
            int only = -2;   /* -2 all, -1 none, k one */
            if (t->raw == 11u && t->n == 3u) {
                const lv_t *c = LV(s, rel_abs(t->num, t->ops[2]));
                if (c->st == S_TOP) only = -1; else if (c->st == S_CONST && c->n == 1u) only = (c->v[0] & 1u) ? 0 : 1;
            } else if (t->raw == 12u) {
                const lv_t *c = LV(s, rel_abs(t->num, t->ops[1])); const vt_t ct = VT(s, rel_abs(t->num, t->ops[1]));
                if (c->st == S_TOP) only = -1;
                else if (c->st == S_CONST && c->n == 1u && ct.kind == K_INT) {
                    only = 0; bool ok = true;
                    for (uint32_t p = 3, k = 1; p + 1u < t->n; p += 2u, k++) {
                        const lv_t *cv = LV(s, (uint32_t)t->ops[p]);
                        if (cv->st != S_CONST || cv->n != 1u) { ok = false; break; }
                        if ((cv->v[0] & wmask(ct.w)) == (c->v[0] & wmask(ct.w))) { only = (int)k; break; }
                    }
                    if (!ok) only = -2;
                }
            }
            for (uint32_t k = 0; k < ns; k++) {
                if (only == -1 || (only >= 0 && (uint32_t)only != k)) continue;
                if (!s->edge_ok[so + k]) { s->edge_ok[so + k] = 1; changed = true; }
                if (!s->bb_exec[s->succ[so + k]]) { s->bb_exec[s->succ[so + k]] = 1; changed = true; }
            }
        }
        if (!changed) return true;
    }
    fail(s, "constant propagation did not converge");
    return false;
}

/* After a converged run: which terminators are decided (decided[b] = 1 + successor slot) and the union of their dependency sets. */
static uint64_t collect_decisions(S_t *s, uint32_t *nbr, uint32_t *nsw) {
    uint64_t m = 0;
    memset(s->decided, 0, s->nbb);
    if (nbr) *nbr = 0;
    if (nsw) *nsw = 0;
    for (uint32_t b = 0; b < s->nbb; b++) {
        if (!s->bb_exec[b]) continue;
        const ix_t *t = &s->x[s->bb_term[b]];
        if (t->raw == 11u && t->n == 3u) {
            const lv_t *c = LV(s, rel_abs(t->num, t->ops[2]));
            if (c->st == S_CONST && c->n == 1u) { s->decided[b] = (uint8_t)(1u + ((c->v[0] & 1u) ? 0u : 1u)); m |= c->sup; if (nbr) (*nbr)++; }
        } else if (t->raw == 12u) {
            const lv_t *c = LV(s, rel_abs(t->num, t->ops[1])); const vt_t ct = VT(s, rel_abs(t->num, t->ops[1]));
            if (c->st == S_CONST && c->n == 1u && ct.kind == K_INT) {
                uint32_t pick = 0; bool ok = true;
                for (uint32_t p = 3, k = 1; p + 1u < t->n; p += 2u, k++) {
                    const lv_t *cv = LV(s, (uint32_t)t->ops[p]);
                    if (cv->st != S_CONST || cv->n != 1u) { ok = false; break; }
                    if ((cv->v[0] & wmask(ct.w)) == (c->v[0] & wmask(ct.w))) { pick = k; break; }
                }
                if (ok) { s->decided[b] = (uint8_t)(1u + pick); m |= c->sup; if (nsw) (*nsw)++; }
            }
        }
    }
    return m;
}

/* ---- scan ------------------------------------------------------------------------------------------------------------------------------------------------- */
static bool call_pure(const char *nm) {
    if (!nm) return false;
    if (!strncmp(nm, "air.", 4)) {
        static const char *const bad[] = { "discard", "atomic", "write", "barrier", "fence", "simdgroup", "ballot", "printf", "demote", "kill", "terminate", "set_", "raster", "threadgroup", "wg_", "tg_" };
        for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) if (strstr(nm, bad[i])) return false;
        return true;
    }
    static const char *const ok[] = { "llvm.fma", "llvm.fmuladd", "llvm.fabs", "llvm.sqrt", "llvm.maxnum", "llvm.minnum", "llvm.floor", "llvm.ceil", "llvm.trunc", "llvm.round", "llvm.rint",
                                      "llvm.copysign", "llvm.smin", "llvm.smax", "llvm.umin", "llvm.umax", "llvm.abs", "llvm.ctpop", "llvm.exp", "llvm.log", "llvm.pow", "llvm.sin", "llvm.cos" };
    for (size_t i = 0; i < sizeof ok / sizeof *ok; i++) if (!strncmp(nm, ok[i], strlen(ok[i]))) return true;
    return false;
}
static bool is_lifetime(const char *nm) { return nm && !strncmp(nm, "llvm.lifetime.", 14); }

static bool scan(S_t *s, const lagfx_air_inst_t *ins, uint32_t nins, uint32_t fn_idx) {
    s->x = (ix_t *)calloc(nins ? nins : 1u, sizeof(ix_t)); s->nx = nins;
    if (!s->x) { fail(s, "oom"); return false; }
    uint32_t num = s->inst_base, bb = 0; bool term_last = false;
    uint32_t nvals = 0;
    for (uint32_t i = 0; i < nins; i++) {
        ix_t *x = &s->x[i];
        x->raw = ins[i].raw_code; x->code = ins[i].code; x->n = ins[i].num_ops; x->ops = ins[i].ops; x->bb = bb; x->num = num; x->id = NOID;
        if (x->n && !x->ops) { fail(s, "record without operands"); return false; }
        term_last = false;
        switch (x->raw) {
        case 1: if (i != 0u || x->n < 1u) { fail(s, "DECLAREBLOCKS not first"); return false; } s->nbb = (uint32_t)x->ops[0]; break;
        case 10: case 11: case 12: case 15: bb++; term_last = true; break;
        case 44: break;
        case 2: case 3: case 6: case 7: case 8: case 16: case 19: case 20: case 26: case 27: case 28: case 29: case 43: case 56: case 58: x->produces = true; break;
        case 34: {
            if (x->n < 4u) { fail(s, "short call"); return false; }
            const uint32_t cc = (uint32_t)x->ops[1];
            if (!(cc & 0x8000u)) { fail(s, "call without explicit type"); return false; }
            const uint32_t slf = 2u + ((cc >> 17) & 1u);
            if (x->n < slf + 2u) { fail(s, "short call"); return false; }
            x->fnty = (uint32_t)x->ops[slf]; x->argpos = slf + 2u;
            if (x->fnty >= s->nt || s->ts[x->fnty].kind != LAGFX_AIR_TYPE_FUNCTION || s->ts[x->fnty].num_op < 2u) { fail(s, "call function type"); return false; }
            x->callee = rel_abs(num, x->ops[slf + 1u]);
            const uint32_t rt = s->ts[x->fnty].op[1];
            x->produces = rt < s->nt && s->ts[rt].kind != LAGFX_AIR_TYPE_VOID;
            break;
        }
        default: { char w[64]; snprintf(w, sizeof w, "record %u not supported", x->raw); fail(s, w); return false; }
        }
        if (x->produces) { x->id = num++; nvals++; }
    }
    if (nins == 0u || !term_last || bb != s->nbb) { fail(s, "block structure"); return false; }
    /* tables indexed by absolute id */
    s->nlat = s->inst_base + nvals;
    s->lat = (lv_t *)calloc(s->nlat ? s->nlat : 1u, sizeof(lv_t)); s->vt = (vt_t *)calloc(s->nlat ? s->nlat : 1u, sizeof(vt_t));
    if (!s->lat || !s->vt) { fail(s, "oom"); return false; }
    for (uint32_t i = 0; i < s->nlat; i++) lv_over(&s->lat[i]);
    uint32_t n_mc = 0; const lagfx_air_constant_t *mc = lagfx_air_module_constants(s->m, &n_mc);
    uint32_t n_lc = 0; const lagfx_air_constant_t *lc = lagfx_air_function_body_local_constants(s->body, &n_lc);
    for (uint32_t g = 0; g < s->ng; g++) s->vt[g].kind = K_PTR;
    for (uint32_t k = 0; k < n_mc + n_lc; k++) {
        const lagfx_air_constant_t *c = k < n_mc ? &mc[k] : &lc[k - n_mc];
        const uint32_t id = k < n_mc ? s->mod_base + k : s->lc_base + (k - n_mc);
        if (id >= s->nlat) continue;
        const vt_t t = vt_of(s, c->type_index); s->vt[id] = t;
        if (t.kind != K_INT) continue;
        lv_t *l = &s->lat[id]; memset(l, 0, sizeof *l);
        const uint8_t n = nl(t);
        if (c->kind == LAGFX_AIR_CONST_INTEGER && !t.lanes) { l->st = S_CONST; l->n = 1; l->v[0] = (uint64_t)c->payload.i64 & wmask(t.w); }
        else if (c->kind == LAGFX_AIR_CONST_NULL) { l->st = S_CONST; l->n = n; }
        else if (c->kind == LAGFX_AIR_CONST_DATA && t.lanes && t.w <= 32u && c->payload.bytes.len >= n * sizeof(uint32_t)) {
            const uint32_t *p = k < n_mc ? (const uint32_t *)(c->payload.bytes.offset ? lagfx_air_module_string(s->m, c->payload.bytes.offset) : NULL)
                                         : (const uint32_t *)lagfx_air_function_body_payload_ptr(s->body, c->payload.bytes.offset);
            if (p) { l->st = S_CONST; l->n = n; for (uint32_t q = 0; q < n; q++) l->v[q] = (uint64_t)p[q] & wmask(t.w); }
            else lv_over(l);
        } else lv_over(l);
    }
    {   /* arguments */
        const uint32_t fty = s->fns[fn_idx].type_index;
        for (uint32_t a = 0; a < s->nargs; a++) {
            const uint32_t id = s->arg_base + a;
            s->vt[id] = vt_of(s, s->ts[fty].op[2u + a]);
            lv_over(&s->lat[id]);
        }
        if (s->cfg_arg >= s->nargs || s->vt[s->arg_base + s->cfg_arg].kind != K_PTR) { fail(s, "config argument is not a pointer"); return false; }
        lv_t *l = &s->lat[s->arg_base + s->cfg_arg]; memset(l, 0, sizeof *l); l->st = S_PTR;
    }
    /* result shapes, operand checks, block table */
    s->bb_first = (uint32_t *)calloc(s->nbb + 1u, sizeof(uint32_t)); s->bb_term = (uint32_t *)calloc(s->nbb + 1u, sizeof(uint32_t));
    s->succ_off = (uint32_t *)calloc(s->nbb + 2u, sizeof(uint32_t));
    if (!s->bb_first || !s->bb_term || !s->succ_off) { fail(s, "oom"); return false; }
    for (uint32_t i = 0; i < nins; i++) {
        ix_t *x = &s->x[i];
        if (x->raw == 1u) { s->bb_first[0] = i + 1u; continue; }
        if (i == 0u || s->x[i - 1u].raw == 1u || s->x[i - 1u].raw == 10u || s->x[i - 1u].raw == 11u || s->x[i - 1u].raw == 12u || s->x[i - 1u].raw == 15u) s->bb_first[x->bb] = i;
        if (x->raw == 10u || x->raw == 11u || x->raw == 12u || x->raw == 15u) s->bb_term[x->bb] = i;
        slot_t sl[300];
        if (x->raw != 16u) {
            if (x->n > 290u) { fail(s, "record too long"); return false; }
            const int ns = slots_of(s, x, sl);
            if (ns < 0) { char w[64]; snprintf(w, sizeof w, "record %u not understood", x->raw); fail(s, w); return false; }
            for (int k = 0; k < ns; k++) if (sl[k].kind == R_REL && rel_abs(x->num, x->ops[sl[k].pos]) >= x->num) { fail(s, "forward reference"); return false; }
        } else {
            if (x->n < 1u) { fail(s, "short phi"); return false; }
            const uint32_t np = (x->n - 1u) / 2u;
            for (uint32_t j = 0; j < np; j++) if ((uint32_t)x->ops[2u + 2u * j] >= s->nbb) { fail(s, "phi block"); return false; }
        }
        vt_t t = { K_OTHER, 0, 0 };
        switch (x->raw) {
        case 2: case 29: case 58: case 7: t = VT(s, rel_abs(x->num, x->ops[0])); break;
        case 3: if (x->n < 3u) { fail(s, "short cast"); return false; } t = vt_of(s, (uint32_t)x->ops[1]); break;
        case 6: t = VT(s, rel_abs(x->num, x->ops[0])); t.lanes = 0; break;
        case 16: t = vt_of(s, (uint32_t)x->ops[0]); break;
        case 19: case 43: t.kind = K_PTR; break;
        case 20: if (x->n < 4u) { fail(s, "short load"); return false; } t = vt_of(s, (uint32_t)x->ops[1]); break;
        case 28: { const vt_t a = VT(s, rel_abs(x->num, x->ops[0])); if (a.kind == K_INT) { t.kind = K_INT; t.w = 1; t.lanes = a.lanes; } break; }
        case 34: t = vt_of(s, s->ts[x->fnty].op[1]); break;
        default: break;
        }
        x->t = t;
        if (x->produces) s->vt[x->id] = t;
        if (x->raw == 12u && x->n < 3u) { fail(s, "short switch"); return false; }
    }
    /* successors */
    uint32_t cnt = 0;
    for (uint32_t b = 0; b < s->nbb; b++) {
        const ix_t *t = &s->x[s->bb_term[b]];
        s->succ_off[b] = cnt;
        if (t->raw == 11u) cnt += t->n == 3u ? 2u : 1u;
        else if (t->raw == 12u) cnt += 1u + (t->n - 3u) / 2u;
    }
    s->succ_off[s->nbb] = cnt; s->nsucc = cnt;
    s->succ = (uint32_t *)calloc(cnt ? cnt : 1u, sizeof(uint32_t));
    s->edge_ok = (uint8_t *)calloc(cnt ? cnt : 1u, 1); s->bb_exec = (uint8_t *)calloc(s->nbb ? s->nbb : 1u, 1); s->decided = (uint8_t *)calloc(s->nbb ? s->nbb : 1u, 1);
    if (!s->succ || !s->edge_ok || !s->bb_exec || !s->decided) { fail(s, "oom"); return false; }
    for (uint32_t b = 0; b < s->nbb; b++) {
        const ix_t *t = &s->x[s->bb_term[b]]; uint32_t o = s->succ_off[b];
        if (t->raw == 11u) { s->succ[o++] = (uint32_t)t->ops[0]; if (t->n == 3u) s->succ[o++] = (uint32_t)t->ops[1]; }
        else if (t->raw == 12u) { s->succ[o++] = (uint32_t)t->ops[2]; for (uint32_t p = 4; p < t->n; p += 2u) s->succ[o++] = (uint32_t)t->ops[p]; }
        for (uint32_t k = s->succ_off[b]; k < o; k++) if (s->succ[k] >= s->nbb) { fail(s, "branch target"); return false; }
    }
    return true;
}

/* ---- rewrite ---------------------------------------------------------------------------------------------------------------------------------------------- */
typedef struct { lagfx_air_inst_t *in; uint64_t **ops; uint32_t n; } out_t;

static uint32_t rs(const uint32_t *repl, uint32_t id) { for (int g = 0; g < 64 && repl[id] != id; g++) id = repl[id]; return id; }

/* Is entry j of phi x a live incoming edge in the rewritten CFG? One entry per remaining edge from its predecessor (duplicates of a deleted multi-edge are dropped). */
static bool phi_entry_kept(const S_t *s, const uint8_t *reach, const ix_t *x, uint32_t j) {
    const uint32_t pred = (uint32_t)x->ops[2u + 2u * j];
    if (!reach[pred]) return false;
    uint32_t ne = 0;
    for (uint32_t k = s->succ_off[pred]; k < s->succ_off[pred + 1u]; k++) if (s->succ[k] == x->bb && (!s->decided[pred] || s->decided[pred] == k - s->succ_off[pred] + 1u)) ne++;
    uint32_t before = 0;
    for (uint32_t q = 0; q < j; q++) if ((uint32_t)x->ops[2u + 2u * q] == pred) before++;
    return before < ne;
}

static bool rewrite(S_t *s, uint32_t fn_idx, lagfx_air_spec_info_t *info) {
    const uint32_t nx = s->nx, nbb = s->nbb;
    uint32_t *repl = (uint32_t *)malloc(sizeof(uint32_t) * (s->nlat ? s->nlat : 1u));
    uint8_t *reach = (uint8_t *)calloc(nbb ? nbb : 1u, 1);
    uint32_t *new_bb = (uint32_t *)malloc(sizeof(uint32_t) * (nbb ? nbb : 1u));
    uint32_t *def = (uint32_t *)malloc(sizeof(uint32_t) * (s->nlat ? s->nlat : 1u));
    uint32_t *nid = (uint32_t *)malloc(sizeof(uint32_t) * (s->nlat ? s->nlat : 1u));
    uint8_t *drop = (uint8_t *)calloc(nx ? nx : 1u, 1);
    uint32_t *work = (uint32_t *)malloc(sizeof(uint32_t) * (nx ? nx : 1u));
    bool ok = false; out_t o = { NULL, NULL, 0 };
    if (!repl || !reach || !new_bb || !def || !nid || !drop || !work) { fail(s, "oom"); goto done; }
    for (uint32_t i = 0; i < s->nlat; i++) { repl[i] = i; def[i] = NOID; nid[i] = NOID; }
    for (uint32_t i = 0; i < nx; i++) if (s->x[i].produces) def[s->x[i].id] = i;
    /* new CFG reachability */
    {
        uint32_t *q = (uint32_t *)malloc(sizeof(uint32_t) * (nbb + 1u)); uint32_t qh = 0, qt = 0;
        if (!q) { fail(s, "oom"); goto done; }
        reach[0] = 1; q[qt++] = 0;
        while (qh < qt) {
            const uint32_t b = q[qh++]; const uint32_t so = s->succ_off[b], ns = s->succ_off[b + 1u] - so;
            for (uint32_t k = 0; k < ns; k++) {
                if (s->decided[b] && s->decided[b] != k + 1u) continue;
                const uint32_t d = s->succ[so + k];
                if (!reach[d]) { reach[d] = 1; q[qt++] = d; }
            }
        }
        free(q);
        uint32_t c = 0; for (uint32_t b = 0; b < nbb; b++) new_bb[b] = reach[b] ? c++ : NOID;
        info->blocks_out = c;
    }
    /* kept phi entries and trivial-phi replacement */
    for (int pass = 0; pass < 64; pass++) {
        bool changed = false;
        for (uint32_t i = 0; i < nx; i++) {
            const ix_t *x = &s->x[i];
            if (x->raw != 16u || !reach[x->bb] || drop[i]) continue;
            const uint32_t np = (x->n - 1u) / 2u;
            uint32_t val = NOID; bool uniform = true; uint32_t kept = 0;
            for (uint32_t j = 0; j < np; j++) {
                if (!phi_entry_kept(s, reach, x, j)) continue;
                kept++;
                uint32_t v = rs(repl, (uint32_t)((int64_t)x->num - sign_rot(x->ops[1u + 2u * j])));
                if (v == x->id) continue;
                if (val == NOID) val = v; else if (val != v) uniform = false;
            }
            if (kept && uniform && val != NOID) { repl[x->id] = val; drop[i] = 1; changed = true; info->phis_replaced++; }
        }
        if (!changed) break;
    }
    /* liveness */
    uint32_t nw = 0;
#define MARK(id_) do { uint32_t id__ = rs(repl, (id_)); if (id__ >= s->inst_base && id__ < s->nlat) { uint32_t d_ = def[id__]; if (d_ == NOID || !reach[s->x[d_].bb]) { fail(s, "use of a deleted value"); goto done; } if (!s->x[d_].live) { s->x[d_].live = true; work[nw++] = d_; } } } while (0)
    for (uint32_t i = 0; i < nx; i++) {
        ix_t *x = &s->x[i];
        if (!reach[x->bb] && x->raw != 1u) continue;
        bool root = false;
        switch (x->raw) {
        case 1: case 10: case 11: case 12: case 15: case 44: root = true; break;
        case 34: { const char *nm = callee_name(s, x); root = is_lifetime(nm) ? false : !(x->produces && call_pure(nm)); break; }
        default: break;
        }
        if (root && !x->live) { x->live = true; work[nw++] = i; }
    }
    while (nw) {
        const uint32_t i = work[--nw]; const ix_t *x = &s->x[i];
        if (x->raw == 16u) {
            const uint32_t np = (x->n - 1u) / 2u;
            for (uint32_t j = 0; j < np; j++) {
                if (phi_entry_kept(s, reach, x, j)) MARK((uint32_t)((int64_t)x->num - sign_rot(x->ops[1u + 2u * j])));
            }
            continue;
        }
        if ((x->raw == 11u || x->raw == 12u) && s->decided[x->bb]) continue;   /* becomes an unconditional br: no operand */
        slot_t sl[300]; const int ns = slots_of(s, x, sl);
        for (int k = 0; k < ns; k++) if (sl[k].kind == R_REL) MARK(rel_abs(x->num, x->ops[sl[k].pos]));
    }
    /* lifetime markers whose pointer is live stay */
    for (uint32_t i = 0; i < nx; i++) {
        ix_t *x = &s->x[i];
        if (x->raw != 34u || !reach[x->bb] || x->live || x->produces || !is_lifetime(callee_name(s, x))) continue;
        slot_t sl[300]; const int ns = slots_of(s, x, sl);
        bool ptr_live = ns > 0;
        for (int k = 0; k < ns; k++) if (sl[k].kind == R_REL && sl[k].pos >= x->argpos) { const uint32_t a = rs(repl, rel_abs(x->num, x->ops[sl[k].pos])); if (a >= s->inst_base && a < s->nlat && (def[a] == NOID || !s->x[def[a]].live)) ptr_live = false; }
        if (ptr_live) x->live = true;
    }
#undef MARK
    /* numbering */
    uint32_t cnt = 0, nkeep = 0;
    for (uint32_t i = 0; i < nx; i++) {
        const ix_t *x = &s->x[i];
        if (!reach[x->bb] && x->raw != 1u) continue;
        if (drop[i] || !x->live) continue;
        nkeep++;
        if (x->produces) nid[x->id] = s->inst_base + cnt++;
    }
    for (uint32_t i = 0; i < s->inst_base; i++) nid[i] = i;
    o.in = (lagfx_air_inst_t *)calloc(nkeep ? nkeep : 1u, sizeof(lagfx_air_inst_t)); o.ops = (uint64_t **)calloc(nkeep ? nkeep : 1u, sizeof(uint64_t *));
    if (!o.in || !o.ops) { fail(s, "oom"); goto done; }
    uint32_t nn = s->inst_base;
    for (uint32_t i = 0; i < nx; i++) {
        const ix_t *x = &s->x[i];
        if (!reach[x->bb] && x->raw != 1u) continue;
        if (drop[i] || !x->live) continue;
        uint64_t *ops = (uint64_t *)malloc(sizeof(uint64_t) * (x->n ? x->n : 1u)); uint32_t n = x->n;
        if (!ops) { fail(s, "oom"); goto done; }
        memcpy(ops, x->ops, sizeof(uint64_t) * x->n);
#define NEWREL(abs_, dst_) do { uint32_t a_ = rs(repl, (abs_)); uint32_t na_ = a_ < s->inst_base ? a_ : nid[a_]; if (na_ == NOID || na_ >= nn) { free(ops); fail(s, "forward reference after rewrite"); goto done; } (dst_) = (uint64_t)(uint32_t)(nn - na_); } while (0)
        uint32_t raw = x->raw;
        if (raw == 1u) ops[0] = info->blocks_out;
        else if (raw == 16u) {
            const uint32_t np = (x->n - 1u) / 2u; uint32_t w = 1u;
            const bool flags = (x->n & 1u) == 0u;
            for (uint32_t j = 0; j < np; j++) {
                const uint32_t pred = (uint32_t)x->ops[2u + 2u * j];
                if (!phi_entry_kept(s, reach, x, j)) continue;
                const uint32_t a = rs(repl, (uint32_t)((int64_t)x->num - sign_rot(x->ops[1u + 2u * j])));
                const uint32_t na = a < s->inst_base ? a : nid[a];
                if (na == NOID) { free(ops); fail(s, "phi value deleted"); goto done; }
                ops[w++] = sign_rot_enc((int64_t)nn - (int64_t)na); ops[w++] = new_bb[pred];
            }
            if (flags) ops[w++] = x->ops[x->n - 1u];
            n = w;
        } else if ((raw == 11u || raw == 12u) && s->decided[x->bb]) {
            raw = 11u; ops[0] = new_bb[s->succ[s->succ_off[x->bb] + s->decided[x->bb] - 1u]]; n = 1u;
        } else if (raw == 11u) {
            ops[0] = new_bb[x->ops[0]]; if (x->n == 3u) { ops[1] = new_bb[x->ops[1]]; NEWREL(rel_abs(x->num, x->ops[2]), ops[2]); }
        } else if (raw == 12u) {
            NEWREL(rel_abs(x->num, x->ops[1]), ops[1]); ops[2] = new_bb[x->ops[2]];
            for (uint32_t p = 4; p < x->n; p += 2u) ops[p] = new_bb[x->ops[p]];
        } else {
            slot_t sl[300]; const int ns = slots_of(s, x, sl);
            for (int k = 0; k < ns; k++) if (sl[k].kind == R_REL) NEWREL(rel_abs(x->num, x->ops[sl[k].pos]), ops[sl[k].pos]);
        }
#undef NEWREL
        const uint32_t k = o.n++;
        o.in[k].raw_code = raw; o.in[k].code = (lagfx_air_inst_code_t)(raw == 11u ? LAGFX_AIR_INST_BR : x->code); o.in[k].num_ops = n; o.in[k].ops = ops; o.ops[k] = ops;
        if (x->produces) nn++;
    }
    info->insts_out = o.n;
    {
        lagfx_air_function_body_t *nb = NULL;
        if (lagfx_air_function_body_build_from(s->body, o.in, o.n, info->blocks_out, &nb) != LAGFX_OK) { fail(s, "body build"); goto done; }
        if (lagfx_air_module_set_body_override((lagfx_air_module_t *)s->m, fn_idx, nb) != LAGFX_OK) { fail(s, "override"); goto done; }
    }
    ok = true;
done:
    if (o.ops) for (uint32_t k = 0; k < o.n; k++) free(o.ops[k]);
    free(o.in); free(o.ops);
    free(repl); free(reach); free(new_bb); free(def); free(nid); free(drop); free(work);
    return ok;
}

/* ---- entry ------------------------------------------------------------------------------------------------------------------------------------------------ */
static void s_free(S_t *s) {
    free(s->x); free(s->bb_first); free(s->bb_term); free(s->succ_off); free(s->succ); free(s->edge_ok); free(s->bb_exec); free(s->decided); free(s->lat); free(s->vt);
}

lagfx_status_t lagfx_air_specialize_config(lagfx_air_module_t *m, uint32_t fn_idx, uint32_t cfg_arg, const uint8_t *cfg, uint32_t cfg_len, lagfx_air_spec_info_t *info) {
    lagfx_air_spec_info_t local; if (!info) info = &local;
    memset(info, 0, sizeof *info);
    if (!m || !cfg || !cfg_len || cfg_len > LAGFX_AIR_SPEC_MAX_CFG) { snprintf(info->why, sizeof info->why, "bad arguments"); return LAGFX_ERR_INVALID_ARG; }
    S_t s; memset(&s, 0, sizeof s);
    s.m = m; s.cfg = cfg; s.cfg_len = cfg_len; s.cfg_arg = cfg_arg;
    s.ts = lagfx_air_module_types(m, &s.nt); s.fns = lagfx_air_module_functions(m, &s.nfn);
    lagfx_status_t st = LAGFX_ERR_PROTOCOL;
    lagfx_air_function_body_t *body = NULL;
    if (fn_idx >= s.nfn || s.fns[fn_idx].is_proto) { snprintf(info->why, sizeof info->why, "no such function"); return LAGFX_ERR_INVALID_ARG; }
    if (lagfx_air_module_has_body_override(m, fn_idx)) { snprintf(info->why, sizeof info->why, "already specialized"); return LAGFX_ERR_INVALID_ARG; }
    if (lagfx_air_function_body_open(m, fn_idx, &body) != LAGFX_OK || !body) { snprintf(info->why, sizeof info->why, "body decode"); return LAGFX_ERR_PROTOCOL; }
    s.body = body;
    {
        const uint32_t fty = s.fns[fn_idx].type_index;
        if (fty >= s.nt || s.ts[fty].kind != LAGFX_AIR_TYPE_FUNCTION) { fail(&s, "function type"); goto out; }
        s.nargs = s.ts[fty].num_op - 2u;
        uint32_t n_mc = 0; (void)lagfx_air_module_constants(m, &n_mc);
        s.ng = lagfx_air_module_num_globalvars(m); s.mod_base = s.ng + s.nfn;
        s.arg_base = s.mod_base + n_mc; s.lc_base = s.arg_base + s.nargs;
        (void)lagfx_air_function_body_local_constants(body, &s.nlc);
        s.inst_base = s.lc_base + s.nlc;
    }
    uint32_t nins = 0; const lagfx_air_inst_t *ins = lagfx_air_function_body_instructions(body, &nins);
    info->insts_in = nins;
    if (!scan(&s, ins, nins, fn_idx)) goto out;
    info->blocks_in = s.nbb;
    {   /* analysis to a fixed point of the dependency set */
        uint32_t nbr = 0, nsw = 0;
        for (int round = 0; round < 70; round++) {
            if (!run_sccp(&s)) goto out;
            const uint64_t mnew = collect_decisions(&s, &nbr, &nsw);
            if ((mnew & ~s.mextra) == 0u) { s.mfinal = mnew; break; }
            s.mextra |= mnew;
            if (round == 69) { fail(&s, "dependency set did not settle"); goto out; }
        }
        info->br_decided = nbr; info->switch_decided = nsw;
        for (uint32_t b = 0; b < cfg_len && b < 64u; b++) if ((s.mfinal >> b) & 1u) info->mask[b] = 0xff;
        for (uint32_t i = 0; i < s.nx; i++) if (s.x[i].raw == 20u && s.bb_exec[s.x[i].bb] && s.lat[s.x[i].id].st == S_CONST) s.cfg_loads++;
        info->cfg_loads = s.cfg_loads;
    }
    if (info->br_decided + info->switch_decided == 0u) { st = LAGFX_OK; goto out; }
    if (!rewrite(&s, fn_idx, info)) goto out;
    info->changed = true; st = LAGFX_OK;
out:
    if (st != LAGFX_OK) snprintf(info->why, sizeof info->why, "%s", s.why[0] ? s.why : "not specialized");
    lagfx_air_function_body_free(body);
    s_free(&s);
    return st;
}

lagfx_status_t lagfx_air_specialize_buffer(lagfx_air_module_t *m, int metal_index, const uint8_t *cfg, uint32_t cfg_len, lagfx_air_spec_info_t *info) {
    lagfx_air_spec_info_t local; if (!info) info = &local;
    memset(info, 0, sizeof *info);
    const uint32_t fn = m ? lagfx_air_entry_function(m) : (uint32_t)-1;
    if (fn == (uint32_t)-1) { snprintf(info->why, sizeof info->why, "no entry function"); return LAGFX_ERR_INVALID_ARG; }
    uint32_t nf = 0; const lagfx_air_function_t *fns = lagfx_air_module_functions(m, &nf);
    uint32_t nt = 0; const lagfx_air_type_t *ts = lagfx_air_module_types(m, &nt);
    const uint32_t fty = fns[fn].type_index;
    if (fty >= nt || ts[fty].kind != LAGFX_AIR_TYPE_FUNCTION) { snprintf(info->why, sizeof info->why, "entry type"); return LAGFX_ERR_INVALID_ARG; }
    for (uint32_t a = 0; a + 2u < ts[fty].num_op; a++) {
        int kind = 0, loc = -1;
        if (lagfx_air_entry_arg_meta(m, a, &kind, &loc) && kind == 1 && loc == metal_index) return lagfx_air_specialize_config(m, fn, a, cfg, cfg_len, info);
    }
    snprintf(info->why, sizeof info->why, "no buffer(%d) argument", metal_index);
    return LAGFX_ERR_INVALID_ARG;
}
