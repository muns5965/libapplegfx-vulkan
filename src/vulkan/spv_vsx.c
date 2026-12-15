/* SPDX-License-Identifier: MIT */
/* libapplegfx-vulkan - spv_vsx.h: controlled-variable rewrites of the vertex-input interface of one module. DIAGNOSTIC only. */
#include "spv_vsx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OP_NAME = 5, OP_ENTRY = 15, OP_TYPE_INT = 21, OP_TYPE_FLOAT = 22, OP_TYPE_VECTOR = 23, OP_TYPE_POINTER = 32, OP_VARIABLE = 59, OP_FUNCTION = 54, OP_DECORATE = 71, OP_MEMBER_NAME = 6 };
#define MAXV 32u

typedef struct { uint32_t *w; size_t n, cap; } buf_t;
static bool put(buf_t *b, const uint32_t *p, size_t n) {
    if (b->n + n > b->cap) { size_t c = b->cap ? b->cap * 2u : 4096u; while (c < b->n + n) c *= 2u; uint32_t *t = realloc(b->w, c * 4u); if (!t) return false; b->w = t, b->cap = c; }
    memcpy(b->w + b->n, p, n * 4u); b->n += n; return true;
}
static bool put1(buf_t *b, uint32_t op, uint32_t wc, const uint32_t *ops) { uint32_t h = op | wc << 16; return put(b, &h, 1) && (wc <= 1u || put(b, ops, wc - 1u)); }

static bool walk_ok(const uint32_t *w, size_t nw) {
    if (nw < 6u || w[0] != 0x07230203u) return false;
    for (size_t i = 5; i < nw;) { uint32_t wc = w[i] >> 16; if (!wc || i + wc > nw) return false; i += wc; }
    return true;
}
static size_t first_fn(const uint32_t *w, size_t nw) { for (size_t i = 5; i < nw; i += w[i] >> 16) if ((w[i] & 0xffffu) == OP_FUNCTION) return i; return nw; }

typedef struct { uint32_t n; lagfx_vsx_in_t v[MAXV]; size_t var_at[MAXV]; uint32_t ptr[MAXV]; } scan_t;

static void note(char *info, size_t cap, const char *fmt, uint32_t a, uint32_t b) { if (info && cap) snprintf(info, cap, fmt, a, b); }

/* type ids: kind of scalar types and vector shape */
static void type_of_ptr(const uint32_t *w, size_t ff, uint32_t bound, uint32_t ptr, uint32_t *kind, uint32_t *ncomp) {
    *kind = 0, *ncomp = 0;
    uint32_t pointee = 0, comp = 0, n = 1;
    for (size_t i = 5; i < ff; i += w[i] >> 16) if ((w[i] & 0xffffu) == OP_TYPE_POINTER && w[i + 1] == ptr && w[i + 2] == 1u) pointee = w[i + 3];
    if (!pointee || pointee >= bound) return;
    comp = pointee;
    for (size_t i = 5; i < ff; i += w[i] >> 16) if ((w[i] & 0xffffu) == OP_TYPE_VECTOR && w[i + 1] == pointee) { comp = w[i + 2], n = w[i + 3]; }
    for (size_t i = 5; i < ff; i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        if (w[i + 1] != comp) continue;
        if (op == OP_TYPE_FLOAT && wc == 3u && w[i + 2] == 32u) *kind = 1u;
        else if (op == OP_TYPE_INT && wc == 4u && w[i + 2] == 32u) *kind = w[i + 3] ? 3u : 2u;
        if (*kind) { *ncomp = n; return; }
    }
}

static int scan(const uint32_t *w, size_t nw, scan_t *s) {
    memset(s, 0, sizeof *s);
    if (!walk_ok(w, nw)) return -1;
    const uint32_t bound = w[3];
    if (bound < 2u || bound > 0x1fffffffu) return -1;
    const size_t ff = first_fn(w, nw);
    uint32_t *loc = calloc(bound, 4), *bi = calloc(bound, 4);
    if (!loc || !bi) { free(loc); free(bi); return -1; }
    for (size_t i = 5; i < ff; i += w[i] >> 16) {   /* locations / builtins */
        if ((w[i] & 0xffffu) != OP_DECORATE || (w[i] >> 16) < 4u || w[i + 1] >= bound) continue;
        if (w[i + 2] == 30u) loc[w[i + 1]] = w[i + 3] + 1u;
        else if (w[i + 2] == 11u) bi[w[i + 1]] = 1u;
    }
    for (size_t i = 5; i < ff; i += w[i] >> 16) {
        if ((w[i] & 0xffffu) != OP_VARIABLE || (w[i] >> 16) < 4u || w[i + 3] != 1u) continue;
        const uint32_t id = w[i + 2];
        if (id >= bound || !loc[id] || bi[id]) continue;
        if (s->n >= MAXV) { free(loc); free(bi); return -1; }
        lagfx_vsx_in_t *v = &s->v[s->n];
        v->id = id, v->loc = loc[id] - 1u;
        type_of_ptr(w, ff, bound, w[i + 1], &v->kind, &v->ncomp);
        s->var_at[s->n] = i, s->ptr[s->n] = w[i + 1];
        s->n++;
    }
    for (size_t i = ff; i < nw; i += w[i] >> 16) {   /* any mention in a function body = read (heuristic: a literal equal to the id would be a false 'read', the safe direction) */
        const uint32_t wc = w[i] >> 16;
        for (uint32_t k = 1; k < wc; k++) for (uint32_t q = 0; q < s->n; q++) if (w[i + k] == s->v[q].id) s->v[q].read = true;
    }
    free(loc); free(bi);
    return 0;
}

int lagfx_vsx_inputs(const uint32_t *w, size_t nw, lagfx_vsx_in_t *out, uint32_t max) {
    scan_t *s = malloc(sizeof *s);
    if (!s) return -1;
    int rc = scan(w, nw, s);
    if (rc < 0) { free(s); return -1; }
    for (uint32_t i = 0; i < s->n && i < max; i++) out[i] = s->v[i];
    rc = (int)s->n;
    free(s);
    return rc;
}

/* find an existing type instruction (op, operands) in the global section; 0 = absent */
static uint32_t find_type(const uint32_t *w, size_t ff, uint32_t op, const uint32_t *o, uint32_t no) {
    for (size_t i = 5; i < ff; i += w[i] >> 16)
        if ((w[i] & 0xffffu) == op && (w[i] >> 16) == no + 2u && !memcmp(w + i + 2, o, no * 4u)) return w[i + 1];
    return 0;
}

int lagfx_vsx_apply(const uint32_t *w, size_t nw, const lagfx_vsx_op_t *ops, uint32_t nops, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    scan_t *s = malloc(sizeof *s);
    buf_t b = { 0 };
    int rc = -1;
    if (!s) return -1;
    if (scan(w, nw, s) < 0) { note(info, cap, "malformed module%u%u", 0, 0); goto done; }
    const size_t ff = first_fn(w, nw);
    uint32_t bound = w[3];
    uint32_t drop_id[MAXV], nd = 0, new_loc[MAXV], rt_id[MAXV], rt_kind[MAXV], rt_n[MAXV], nrt = 0;
    uint32_t add_loc[MAXV], add_kind[MAXV], add_n[MAXV], nadd = 0;
    for (uint32_t i = 0; i < s->n; i++) new_loc[i] = s->v[i].loc;
    for (uint32_t k = 0; k < nops; k++) {
        const lagfx_vsx_op_t *o = &ops[k];
        int q = -1;
        for (uint32_t i = 0; i < s->n; i++) if (s->v[i].loc == o->loc) q = (int)i;
        if (o->op == LAGFX_VSX_ADD) {
            if (q >= 0 || nadd >= MAXV || o->ncomp < 1u || o->ncomp > 4u || o->kind < 1u || o->kind > 3u) { note(info, cap, "ADD: Location %u already declared or bad type%u", o->loc, 0); goto done; }
            add_loc[nadd] = o->loc, add_kind[nadd] = o->kind, add_n[nadd] = o->ncomp, nadd++;
            continue;
        }
        if (q < 0) { note(info, cap, "no input variable at Location %u%u", o->loc, 0); goto done; }
        if (o->op == LAGFX_VSX_RELOC) { new_loc[q] = o->to_loc; continue; }
        if (s->v[q].read) { note(info, cap, "the body reads the input at Location %u (only unread inputs may be dropped / retyped)%u", o->loc, 0); goto done; }
        if (o->op == LAGFX_VSX_DROP) { if (nd < MAXV) drop_id[nd++] = s->v[q].id; }
        else if (o->op == LAGFX_VSX_RETYPE) {
            if (o->ncomp < 1u || o->ncomp > 4u || o->kind < 1u || o->kind > 3u) { note(info, cap, "bad type for Location %u%u", o->loc, 0); goto done; }
            if (nrt < MAXV) rt_id[nrt] = s->v[q].id, rt_kind[nrt] = o->kind, rt_n[nrt] = o->ncomp, nrt++;
        } else { note(info, cap, "unknown op%u%u", 0, 0); goto done; }
    }
    /* duplicate Locations after the relocation would be invalid SPIR-V: refuse */
    for (uint32_t i = 0; i < s->n; i++) for (uint32_t j = i + 1; j < s->n; j++) {
        bool di = false, dj = false;
        for (uint32_t d = 0; d < nd; d++) { di |= drop_id[d] == s->v[i].id; dj |= drop_id[d] == s->v[j].id; }
        if (!di && !dj && new_loc[i] == new_loc[j]) { note(info, cap, "two inputs would share Location %u%u", new_loc[i], 0); goto done; }
    }
    for (uint32_t a = 0; a < nadd; a++) for (uint32_t i = 0; i < s->n; i++) {
        bool di = false; for (uint32_t d = 0; d < nd; d++) di |= drop_id[d] == s->v[i].id;
        if (!di && new_loc[i] == add_loc[a]) { note(info, cap, "added input collides with Location %u%u", add_loc[a], 0); goto done; }
    }
    /* new variable ids + new types (appended at the end of the global section) */
    uint32_t add_id[MAXV];
    for (uint32_t a = 0; a < nadd; a++) add_id[a] = bound++;
    buf_t gl = { 0 };   /* new global instructions */
    uint32_t ty_s[4], ptr_t[4][5];   /* [kind] scalar type id, [kind][n] pointer type id (0 = not found / created yet) */
    memset(ty_s, 0, sizeof ty_s), memset(ptr_t, 0, sizeof ptr_t);
    uint32_t vec_id[4][5]; memset(vec_id, 0, sizeof vec_id);
    uint32_t want[MAXV][2], nwant = 0;
    for (uint32_t i = 0; i < nrt; i++) want[nwant][0] = rt_kind[i], want[nwant][1] = rt_n[i], nwant++;
    for (uint32_t a = 0; a < nadd; a++) want[nwant][0] = add_kind[a], want[nwant][1] = add_n[a], nwant++;
    uint32_t ptr_of[MAXV];
    for (uint32_t q = 0; q < nwant; q++) {
        const uint32_t kd = want[q][0], n = want[q][1];
        if (!ty_s[kd]) {
            uint32_t o[3] = { 32u, 0u, 0u };
            if (kd == 1u) ty_s[kd] = find_type(w, ff, OP_TYPE_FLOAT, o, 1);
            else { o[1] = kd == 3u ? 1u : 0u; ty_s[kd] = find_type(w, ff, OP_TYPE_INT, o, 2); }
            if (!ty_s[kd]) { ty_s[kd] = bound++; uint32_t o2[3] = { ty_s[kd], 32u, kd == 3u ? 1u : 0u }; if (!put1(&gl, kd == 1u ? OP_TYPE_FLOAT : OP_TYPE_INT, kd == 1u ? 3u : 4u, o2)) { free(gl.w); goto done; } }
        }
        uint32_t tid = ty_s[kd];
        if (n > 1u) {
            if (!vec_id[kd][n]) {
                uint32_t o[2] = { ty_s[kd], n };
                vec_id[kd][n] = find_type(w, ff, OP_TYPE_VECTOR, o, 2);
                if (!vec_id[kd][n]) { vec_id[kd][n] = bound++; uint32_t o2[3] = { vec_id[kd][n], ty_s[kd], n }; if (!put1(&gl, OP_TYPE_VECTOR, 4u, o2)) { free(gl.w); goto done; } }
            }
            tid = vec_id[kd][n];
        }
        if (!ptr_t[kd][n]) {
            uint32_t o[2] = { 1u, tid };
            ptr_t[kd][n] = find_type(w, ff, OP_TYPE_POINTER, o, 2);
            if (!ptr_t[kd][n]) { ptr_t[kd][n] = bound++; uint32_t o2[3] = { ptr_t[kd][n], 1u, tid }; if (!put1(&gl, OP_TYPE_POINTER, 4u, o2)) { free(gl.w); goto done; } }
        }
        ptr_of[q] = ptr_t[kd][n];
    }
    for (uint32_t i = 0; i < nrt; i++) { uint32_t o[3] = { ptr_of[i], rt_id[i], 1u }; if (!put1(&gl, OP_VARIABLE, 4u, o)) { free(gl.w); goto done; } }
    for (uint32_t a = 0; a < nadd; a++) { uint32_t o[3] = { ptr_of[nrt + a], add_id[a], 1u }; if (!put1(&gl, OP_VARIABLE, 4u, o)) { free(gl.w); goto done; } }
    /* last annotation instruction: new decorations go behind it */
    size_t ann_end = 5;
    for (size_t i = 5; i < ff; i += w[i] >> 16) { const uint32_t op = w[i] & 0xffffu; if (op == OP_DECORATE || (op >= 72u && op <= 75u) || op == 82u) ann_end = i + (w[i] >> 16); }
    if (!put(&b, w, 5)) { free(gl.w); goto done; }
    for (size_t i = 5; i < nw;) {
        if (i == ff && gl.n) { if (!put(&b, gl.w, gl.n)) { free(gl.w); goto done; } gl.n = 0; }   /* new types / variables right before the first function */
        const uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        bool skip = false;
        if (op == OP_ENTRY && (w[i + 1] == 0u)) {   /* vertex entry point: rebuild the interface list */
            size_t p = 3; while (p < wc) { const uint32_t x = w[i + p++]; if (!((x & 0xff) && (x & 0xff00) && (x & 0xff0000) && (x & 0xff000000))) break; }
            buf_t e = { 0 }; uint32_t hdr = 0; bool okk = put(&e, &hdr, 1) && put(&e, w + i + 1, p - 1);
            for (size_t k = p; okk && k < wc; k++) {
                bool dropped = false; for (uint32_t d = 0; d < nd; d++) dropped |= w[i + k] == drop_id[d];
                if (!dropped) okk = put(&e, w + i + k, 1);
            }
            for (uint32_t a = 0; okk && a < nadd; a++) okk = put(&e, &add_id[a], 1);
            if (!okk) { free(e.w); free(gl.w); goto done; }
            e.w[0] = OP_ENTRY | (uint32_t)e.n << 16;
            bool pk = put(&b, e.w, e.n); free(e.w);
            if (!pk) { free(gl.w); goto done; }
            skip = true;
        } else if ((op == OP_NAME || op == OP_DECORATE) && wc >= 3u) {
            bool del = false; for (uint32_t d = 0; d < nd; d++) del |= w[i + 1] == drop_id[d];
            if (del) skip = true;
            else if (op == OP_DECORATE && wc == 4u && w[i + 2] == 30u) {   /* relocate */
                uint32_t nl = w[i + 3];
                for (uint32_t q = 0; q < s->n; q++) if (s->v[q].id == w[i + 1]) nl = new_loc[q];
                uint32_t t[4] = { w[i], w[i + 1], w[i + 2], nl };
                if (!put(&b, t, 4)) { free(gl.w); goto done; }
                skip = true;
            }
        } else if (op == OP_VARIABLE && wc >= 4u && w[i + 3] == 1u) {
            bool del = false; for (uint32_t d = 0; d < nd; d++) del |= w[i + 2] == drop_id[d];
            for (uint32_t r = 0; r < nrt; r++) del |= w[i + 2] == rt_id[r];   /* re-emitted behind the new types */
            if (del) skip = true;
        }
        if (!skip && !put(&b, w + i, wc)) { free(gl.w); goto done; }
        i += wc;
        if (i == ann_end && nadd) {   /* new Location decorations */
            for (uint32_t a = 0; a < nadd; a++) { uint32_t o[3] = { add_id[a], 30u, add_loc[a] }; if (!put1(&b, OP_DECORATE, 4u, o)) { free(gl.w); goto done; } }
        }
    }
    free(gl.w);
    b.w[3] = bound;
    *out = b.w, *out_words = b.n; b.w = NULL;
    if (info && cap) snprintf(info, cap, "%u dropped, %u relocated/kept, %u retyped, %u added", nd, s->n - nd, nrt, nadd);
    rc = 1;
done:
    free(b.w); free(s);
    return rc;
}
