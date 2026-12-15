/* SPDX-License-Identifier: MIT */
#include "spv_variants.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const uint32_t lagfx_stub_vs_spv[67] = {
    0x07230203,0x00010600,0x00070000,0x0000000c,0x00000000,0x00020011,0x00000001,0x0003000e,0x00000000,0x00000001,0x0006000f,0x00000000,0x00000001,0x6e69616d,0x00000000,0x00000002,0x00040047,0x00000002,0x0000000b,0x00000000,
    0x00020013,0x00000003,0x00030021,0x00000004,0x00000003,0x00030016,0x00000005,0x00000020,0x00040017,0x00000006,0x00000005,0x00000004,0x00040020,0x00000007,0x00000003,0x00000006,0x0004003b,0x00000007,0x00000002,0x00000003,
    0x0004002b,0x00000005,0x00000008,0x00000000,0x0004002b,0x00000005,0x00000009,0x3f800000,0x0007002c,0x00000006,0x0000000a,0x00000008,0x00000008,0x00000008,0x00000009,0x00050036,0x00000003,0x00000001,0x00000000,0x00000004,
    0x000200f8,0x0000000b,0x0003003e,0x00000002,0x0000000a,0x000100fd,0x00010038 };
const uint32_t lagfx_stub_fs_spv[32] = {
    0x07230203,0x00010600,0x00070000,0x00000005,0x00000000,0x00020011,0x00000001,0x0003000e,0x00000000,0x00000001,0x0005000f,0x00000004,0x00000001,0x6e69616d,0x00000000,0x00030010,0x00000001,0x00000007,
    0x00020013,0x00000002,0x00030021,0x00000003,0x00000002,0x00050036,0x00000002,0x00000001,0x00000000,0x00000003,0x000200f8,0x00000004,0x000100fd,0x00010038 };

#define OP_UNDEF 1u
#define OP_CAPABILITY 17u
#define OP_TYPE_INT 21u
#define OP_TYPE_FLOAT 22u
#define OP_TYPE_VECTOR 23u
#define OP_TYPE_MATRIX 24u
#define OP_TYPE_ARRAY 28u
#define OP_TYPE_STRUCT 30u
#define OP_TYPE_POINTER 32u
#define OP_CONST_NULL 46u
#define OP_FUNCTION 54u
#define OP_FUNCTION_END 56u
#define OP_VEC_EXTRACT_DYN 77u
#define OP_VEC_INSERT_DYN 78u
#define OP_UCONVERT 113u

typedef struct { uint32_t *w; size_t n, cap; } wbuf_t;
static int wput(wbuf_t *b, const uint32_t *src, size_t n) {
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap * 2 : 4096;
        while (c < b->n + n) c *= 2;
        uint32_t *p = realloc(b->w, c * 4);
        if (!p) return -1;
        b->w = p, b->cap = c;
    }
    memcpy(b->w + b->n, src, n * 4);
    b->n += n;
    return 0;
}
static void note(char *info, size_t cap, const char *fmt, unsigned a, unsigned b) { if (info && cap) snprintf(info, cap, fmt, a, b); }

/* instruction walk; returns 0 on a malformed module */
static int walk_ok(const uint32_t *in, size_t words) {
    if (words < 5 || in[0] != 0x07230203u) return 0;
    for (size_t w = 5; w < words;) { uint32_t wc = in[w] >> 16; if (!wc || w + wc > words) return 0; w += wc; }
    return 1;
}
/* word index of the first OpFunction (end of the module-scope declarations), or `words` */
static size_t first_function(const uint32_t *in, size_t words) {
    for (size_t w = 5; w < words; w += in[w] >> 16) if ((in[w] & 0xffffu) == OP_FUNCTION) return w;
    return words;
}
/* Is the result of this opcode typed (word1 = result type, word2 = result id)? Only used to find the TYPE of an id that is an integer index, so a coarse rule is enough. */
static int typed(uint32_t op) {
    if (op == 1 || op == 12 || (op >= 41 && op <= 55 && op != 53) || op == 57 || op == 59 || op == 61 || (op >= 65 && op <= 70)) return 1;
    if (op >= 77 && op <= 217) return 1;
    if ((op >= 222 && op <= 223) || op == 226 || op == 227 || (op >= 229 && op <= 242) || op == 245) return 1;
    return 0;
}

int lagfx_spv_variant_index32(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    uint32_t bound = in[3];
    uint32_t *tyof = calloc((size_t)bound + 1, 4), *width = calloc((size_t)bound + 1, 4);
    if (!tyof || !width) { free(tyof); free(width); return -1; }
    uint32_t u32 = 0;
    for (size_t w = 5; w < words; w += in[w] >> 16) {
        uint32_t op = in[w] & 0xffffu, wc = in[w] >> 16;
        if (op == OP_TYPE_INT && wc >= 4 && in[w + 1] < bound) { width[in[w + 1]] = in[w + 2]; if (in[w + 2] == 32 && in[w + 3] == 0 && !u32) u32 = in[w + 1]; }
        else if (typed(op) && wc >= 3 && in[w + 2] < bound) tyof[in[w + 2]] = in[w + 1];
    }
    int changes = 0;
    for (size_t w = 5; w < words; w += in[w] >> 16) {
        uint32_t op = in[w] & 0xffffu;
        size_t ix = op == OP_VEC_EXTRACT_DYN ? w + 4 : op == OP_VEC_INSERT_DYN ? w + 5 : 0;   /* extract: type res vec index; insert: type res vec component index */
        if (ix && (in[w] >> 16) > (ix - w) && in[ix] < bound && tyof[in[ix]] < bound && width[tyof[in[ix]]] == 64) changes++;
    }
    int rc = changes;
    if (!changes) { note(info, cap, "no OpVectorExtractDynamic / OpVectorInsertDynamic with a 64-bit index (%u)", 0, 0); goto done; }
    {
        wbuf_t b = { 0 };
        uint32_t next = bound, newty = 0;
        size_t ff = first_function(in, words);
        if (wput(&b, in, 5) < 0) { rc = -1; goto done; }
        for (size_t w = 5; w < words;) {
            uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu;
            if (w == ff && !u32) { newty = next++; u32 = newty; uint32_t t[4] = { (21u) | (4u << 16), newty, 32, 0 }; if (wput(&b, t, 4) < 0) { rc = -1; break; } }
            size_t ix = op == OP_VEC_EXTRACT_DYN ? w + 4 : op == OP_VEC_INSERT_DYN ? w + 5 : 0;
            if (ix && wc > ix - w && in[ix] < bound && tyof[in[ix]] < bound && width[tyof[in[ix]]] == 64) {
                uint32_t nid = next++, cv[4] = { OP_UCONVERT | (4u << 16), u32, nid, in[ix] };
                if (wput(&b, cv, 4) < 0) { rc = -1; break; }
                uint32_t tmp[16];
                if (wc > 16) { rc = -1; break; }
                memcpy(tmp, in + w, wc * 4u), tmp[ix - w] = nid;
                if (wput(&b, tmp, wc) < 0) { rc = -1; break; }
            } else if (wput(&b, in + w, wc) < 0) { rc = -1; break; }
            w += wc;
        }
        if (rc < 0) { free(b.w); goto done; }
        b.w[3] = next;
        *out = b.w, *out_words = b.n;
        note(info, cap, "%u 64-bit dynamic index(es) converted to 32 bit (%u new ids)", (unsigned)changes, (unsigned)(next - bound));
    }
done:
    free(tyof); free(width);
    return rc;
}

static int cap_is(uint32_t c, const uint32_t *list, size_t n) { for (size_t i = 0; i < n; i++) if (list[i] == c) return 1; return 0; }

int lagfx_spv_variant_strip_caps(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    int has8 = 0, has16 = 0, hasf16 = 0, has64 = 0;
    for (size_t w = 5; w < words; w += in[w] >> 16) {
        uint32_t op = in[w] & 0xffffu;
        if (op == OP_TYPE_INT) { uint32_t b = in[w + 2]; has8 |= b == 8; has16 |= b == 16; has64 |= b == 64; }
        else if (op == OP_TYPE_FLOAT && in[w + 2] == 16) hasf16 = 1;
    }
    static const uint32_t c8[] = { 39, 4448, 4449, 4450 }, c16[] = { 22 }, cf16[] = { 9 }, c16s[] = { 4433, 4434, 4435, 4436 }, c64[] = { 11, 12 };
    /* the 16-bit STORAGE capabilities serve both Int16 and Float16 data: dropped only when neither is used */
    wbuf_t b = { 0 };
    int removed = 0;
    if (wput(&b, in, 5) < 0) return -1;
    for (size_t w = 5; w < words;) {
        uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu, c = op == OP_CAPABILITY ? in[w + 1] : 0;
        int drop = op == OP_CAPABILITY && ((!has8 && cap_is(c, c8, 4)) || (!has16 && cap_is(c, c16, 1)) || (!hasf16 && cap_is(c, cf16, 1)) || (!has16 && !hasf16 && cap_is(c, c16s, 4)) || (!has64 && cap_is(c, c64, 2)));
        if (drop) removed++; else if (wput(&b, in + w, wc) < 0) { free(b.w); return -1; }
        w += wc;
    }
    if (!removed) {
        free(b.w);
        if (info && cap) snprintf(info, cap, "nothing to strip; in use: %s%s%s%s", has8 ? "Int8 " : "", has16 ? "Int16 " : "", hasf16 ? "Float16 " : "", has64 ? "Int64" : "");
        return 0;
    }
    *out = b.w, *out_words = b.n;
    if (info && cap) snprintf(info, cap, "%d unused capability declaration(s) dropped; still in use: %s%s%s%s", removed, has8 ? "Int8 " : "", has16 ? "Int16 " : "", hasf16 ? "Float16 " : "", has64 ? "Int64" : "(none)");
    return removed;
}

/* kinds of OpUndef result type that undef_rewrite() converts: bit 0 = vector / matrix / array, bit 1 = struct, bit 2 = pointer */
enum { UK_ARRAYLIKE = 1, UK_STRUCT = 2, UK_POINTER = 4 };
static int undef_rewrite(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap, unsigned kinds, const char *what) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    uint32_t bound = in[3];
    uint8_t *comp = calloc((size_t)bound + 1, 1);
    if (!comp) return -1;
    for (size_t w = 5; w < words; w += in[w] >> 16) {
        uint32_t op = in[w] & 0xffffu;
        if ((in[w] >> 16) < 2u || in[w + 1] >= bound) continue;
        if ((op == OP_TYPE_VECTOR || op == OP_TYPE_MATRIX || op == OP_TYPE_ARRAY) && (kinds & UK_ARRAYLIKE)) comp[in[w + 1]] = 1;
        else if (op == OP_TYPE_STRUCT && (kinds & UK_STRUCT)) comp[in[w + 1]] = 1;
        else if (op == OP_TYPE_POINTER && (kinds & UK_POINTER)) comp[in[w + 1]] = 1;
    }
    size_t ff = first_function(in, words);
    int changes = 0, inside = 0;
    wbuf_t b = { 0 }, hoist = { 0 };
    int rc = 0;
    if (wput(&b, in, 5) < 0) { free(comp); return -1; }
    for (size_t w = 5; w < words && rc >= 0;) {
        uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu;
        if (op == OP_FUNCTION) inside = 1;
        int hit = op == OP_UNDEF && wc == 3 && in[w + 1] < bound && comp[in[w + 1]];
        if (hit) {
            changes++;
            uint32_t n[3] = { OP_CONST_NULL | (3u << 16), in[w + 1], in[w + 2] };
            if (!inside || w < ff) rc = wput(&b, n, 3); else rc = wput(&hoist, n, 3);   /* in a function: hoisted to the module scope (a constant instruction cannot live in a block) */
        } else rc = wput(&b, in + w, wc);
        if (op == OP_FUNCTION_END) inside = 0;
        w += wc;
    }
    free(comp);
    if (rc < 0) { free(b.w); free(hoist.w); return -1; }
    if (!changes) { free(b.w); free(hoist.w); if (info && cap) snprintf(info, cap, "no OpUndef of %s", what); return 0; }
    if (hoist.n) {   /* insert before the first OpFunction of the NEW buffer */
        size_t at = first_function(b.w, b.n);
        uint32_t *nw = malloc((b.n + hoist.n) * 4);
        if (!nw) { free(b.w); free(hoist.w); return -1; }
        memcpy(nw, b.w, at * 4), memcpy(nw + at, hoist.w, hoist.n * 4), memcpy(nw + at + hoist.n, b.w + at, (b.n - at) * 4);
        free(b.w);
        b.w = nw, b.n += hoist.n;
    }
    size_t hoist_n = hoist.n;
    free(hoist.w);
    *out = b.w, *out_words = b.n;
    if (info && cap) snprintf(info, cap, "%u OpUndef of %s replaced by OpConstantNull (%u of them hoisted out of a function)", (unsigned)changes, what, (unsigned)(hoist_n / 3u));
    return changes;
}

/* (g) every composite type */
int lagfx_spv_variant_undef_composites(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    return undef_rewrite(in, words, out, out_words, info, cap, UK_ARRAYLIKE | UK_STRUCT, "a composite type");
}
/* (h) ONLY the struct- and pointer-typed ones (the vector / scalar ones are left alone) */
int lagfx_spv_variant_undef_struct_ptr(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    return undef_rewrite(in, words, out, out_words, info, cap, UK_STRUCT | UK_POINTER, "a struct or pointer type");
}

/* (j) ONLY the struct-typed ones (no pointer): with (h) and (i) this separates "pointer-typed OpUndef" from "struct-typed OpUndef" */
int lagfx_spv_variant_undef_struct(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    return undef_rewrite(in, words, out, out_words, info, cap, UK_STRUCT, "a struct type");
}

/* (i) drops every OpUndef whose id no other instruction mentions (any word equal to the id counts as a mention, so a literal that collides keeps the OpUndef: conservative).
 * Value-preserving: nothing consumed those values. */
int lagfx_spv_variant_drop_dead_undef(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    uint32_t bound = in[3];
    uint8_t *ref = calloc((size_t)bound + 1, 1);
    if (!ref) return -1;
    for (size_t w = 5; w < words; w += in[w] >> 16) {
        uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu;
        for (uint32_t k = 1; k < wc; k++) if (in[w + k] < bound && !(op == OP_UNDEF && k == 2)) ref[in[w + k]] = 1;
    }
    wbuf_t b = { 0 };
    int dropped = 0, rc = wput(&b, in, 5);
    for (size_t w = 5; w < words && rc >= 0;) {
        uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu;
        if (op == OP_UNDEF && wc == 3 && in[w + 2] < bound && !ref[in[w + 2]]) dropped++;
        else rc = wput(&b, in + w, wc);
        w += wc;
    }
    free(ref);
    if (rc < 0) { free(b.w); return -1; }
    if (!dropped) { free(b.w); if (info && cap) snprintf(info, cap, "no unreferenced OpUndef"); return 0; }
    *out = b.w, *out_words = b.n;
    if (info && cap) snprintf(info, cap, "%d unreferenced OpUndef dropped", dropped);
    return dropped;
}

/* ---- rows of the -13 matrix (src/vulkan/pipeline_matrix.c) ---- */
#define OP_ENTRY_POINT 15u
#define OP_VARIABLE 59u
#define OP_SELECT 169u
#define OP_DECORATE 71u
#define OP_RETURN_VALUE 254u
#define OP_COPY_LOGICAL 400u
#define OP_PTR_EQUAL 401u
#define OP_PTR_NOT_EQUAL 402u
#define OP_PTR_DIFF 403u
#define OP_DECORATE_STRING 5632u
#define OP_MEMBER_DECORATE_STRING 5633u
#define OP_EXTENSION 10u
#define OP_EXECUTION_MODE 16u
#define DEC_BINDING 33u
#define DEC_DESCRIPTOR_SET 34u

/* (M9k) ONLY the OpReturnValue operands that are an OpUndef become a fresh OpConstantNull of the same type (hoisted to the module scope); the OpUndef itself and every other
 * use of it stay. CHANGES MEANING for a returned undef (undefined -> zero). */
int lagfx_spv_variant_undef_returns(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    uint32_t bound = in[3];
    uint32_t *undef_ty = calloc((size_t)bound + 1, 4);
    if (!undef_ty) return -1;
    for (size_t w = 5; w < words; w += in[w] >> 16)
        if ((in[w] & 0xffffu) == OP_UNDEF && (in[w] >> 16) == 3 && in[w + 2] < bound) undef_ty[in[w + 2]] = in[w + 1];
    uint32_t *nullid = calloc((size_t)bound + 1, 4);   /* per type id */
    if (!nullid) { free(undef_ty); return -1; }
    wbuf_t b = { 0 }, hoist = { 0 };
    int rc = wput(&b, in, 5), changes = 0;
    uint32_t next = bound;
    for (size_t w = 5; w < words && rc >= 0;) {
        uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu;
        if (op == OP_RETURN_VALUE && wc == 2 && in[w + 1] < bound && undef_ty[in[w + 1]]) {
            uint32_t ty = undef_ty[in[w + 1]];
            if (!nullid[ty]) { nullid[ty] = next++; uint32_t n[3] = { OP_CONST_NULL | (3u << 16), ty, nullid[ty] }; rc = wput(&hoist, n, 3); }
            uint32_t r[2] = { OP_RETURN_VALUE | (2u << 16), nullid[ty] };
            if (rc >= 0) rc = wput(&b, r, 2);
            changes++;
        } else rc = wput(&b, in + w, wc);
        w += wc;
    }
    free(undef_ty); free(nullid);
    if (rc < 0) { free(b.w); free(hoist.w); return -1; }
    if (!changes) { free(b.w); free(hoist.w); if (info && cap) snprintf(info, cap, "no OpReturnValue of an OpUndef"); return 0; }
    size_t at = first_function(b.w, b.n);
    uint32_t *nw = malloc((b.n + hoist.n) * 4);
    if (!nw) { free(b.w); free(hoist.w); return -1; }
    memcpy(nw, b.w, at * 4), memcpy(nw + at, hoist.w, hoist.n * 4), memcpy(nw + at + hoist.n, b.w + at, (b.n - at) * 4);
    nw[3] = next;
    size_t nn = b.n + hoist.n;
    free(b.w); free(hoist.w);
    *out = nw, *out_words = nn;
    if (info && cap) snprintf(info, cap, "%d OpReturnValue(OpUndef) operand(s) -> OpConstantNull (%u new null constant(s))", changes, (unsigned)(next - bound));
    return changes;
}

/* (M2) SPIR-V 1.4 -> 1.3 for a module that uses no 1.4-only feature: the version word, and the OpEntryPoint interface lists, which in 1.4+ name EVERY global variable but in
 * 1.3 may only name Input / Output ones (the others are dropped from the list). Refused (0, reason in info) for a module that is not exactly 1.4 or that uses OpCopyLogical, OpPtrEqual /
 * NotEqual / Diff, OpSelect of a struct / array, OpDecorateString (no extension) or a float-controls execution mode (no extension). */
int lagfx_spv_variant_downgrade13(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    if (in[1] != 0x00010400u) { if (info && cap) snprintf(info, cap, "module is SPIR-V %u.%u, not 1.4: nothing to downgrade", (in[1] >> 16) & 0xffu, (in[1] >> 8) & 0xffu); return 0; }
    uint32_t bound = in[3];
    uint8_t *agg = calloc((size_t)bound + 1, 1);
    uint8_t *sclass = calloc((size_t)bound + 1, 1);   /* storage class + 1 of each OpVariable id */
    uint32_t *tyof = calloc((size_t)bound + 1, 4), *vecn = calloc((size_t)bound + 1, 4);   /* result type of an id; component count of a vector type id */
    if (!agg || !sclass || !tyof || !vecn) { free(agg); free(sclass); free(tyof); free(vecn); return -1; }
    int fc_ext = 0, has_hlsl_ext = 0, rc = 0;
    uint32_t booltype = 0, boolvec[5] = { 0 };
    uint8_t needvec[5] = { 0 };
    unsigned n_copylogical = 0, n_ptrcmp = 0, n_selagg = 0, n_decstr = 0, n_fc_mode = 0, n_selvec = 0;
    for (size_t w = 5; w < words; w += in[w] >> 16) {
        uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu;
        if ((op == 30u || op == 28u) && wc >= 2 && in[w + 1] < bound) agg[in[w + 1]] = 1;   /* OpTypeStruct / OpTypeArray */
        else if (op == 20u && wc >= 2 && !booltype) booltype = in[w + 1];                    /* OpTypeBool */
        else if (op == OP_TYPE_VECTOR && wc >= 4 && in[w + 1] < bound) { vecn[in[w + 1]] = in[w + 3]; if (booltype && in[w + 2] == booltype && in[w + 3] >= 2 && in[w + 3] <= 4) boolvec[in[w + 3]] = in[w + 1]; }
        else if (op == OP_VARIABLE && wc >= 4 && in[w + 2] < bound) { sclass[in[w + 2]] = (uint8_t)(in[w + 3] + 1u); tyof[in[w + 2]] = in[w + 1]; }
        else if (op == OP_EXTENSION) {
            const char *e = (const char *)(in + w + 1);
            if (!strncmp(e, "SPV_KHR_float_controls", 22)) fc_ext = 1;
            if (!strncmp(e, "SPV_GOOGLE_hlsl_functionality1", 30) || !strncmp(e, "SPV_GOOGLE_user_type", 20)) has_hlsl_ext = 1;
        } else if (op == OP_COPY_LOGICAL) n_copylogical++;
        else if (op == OP_PTR_EQUAL || op == OP_PTR_NOT_EQUAL || op == OP_PTR_DIFF) n_ptrcmp++;
        else if (op == OP_SELECT && wc == 6 && in[w + 1] < bound && agg[in[w + 1]]) n_selagg++;
        else if (op == OP_DECORATE_STRING || op == OP_MEMBER_DECORATE_STRING) n_decstr++;
        else if (op == OP_EXECUTION_MODE && wc >= 3 && in[w + 2] >= 4459u && in[w + 2] <= 4463u) n_fc_mode++;
        if (typed(op) && wc >= 3 && in[w + 2] < bound) tyof[in[w + 2]] = in[w + 1];
        if (op == OP_SELECT && wc == 6 && in[w + 1] < bound && vecn[in[w + 1]] && in[w + 3] < bound && booltype && tyof[in[w + 3]] == booltype) { n_selvec++; if (vecn[in[w + 1]] <= 4) needvec[vecn[in[w + 1]]] = 1; }   /* scalar condition, vector result: 1.4 only */
    }
    if (n_copylogical || n_ptrcmp || n_selagg || (n_decstr && !has_hlsl_ext) || (n_fc_mode && !fc_ext)) {
        if (info && cap) snprintf(info, cap, "uses 1.4-only features: OpCopyLogical x%u, OpPtrEqual/NotEqual/Diff x%u, OpSelect of struct/array x%u, OpDecorateString x%u, float-controls modes x%u", n_copylogical, n_ptrcmp, n_selagg, n_decstr, n_fc_mode);
        free(agg); free(sclass); free(tyof); free(vecn);
        return 0;
    }
    /* a scalar-condition OpSelect of a vector (1.4 only) becomes OpCompositeConstruct of a bool vector + the vector-condition OpSelect (valid in 1.3); needs bool-vector types, added at the module scope when absent */
    wbuf_t b = { 0 }, newtypes = { 0 };
    uint32_t next = bound;
    if (n_selvec) {
        for (uint32_t n = 2; n <= 4; n++) if (needvec[n] && !boolvec[n]) { boolvec[n] = next++; uint32_t t[4] = { OP_TYPE_VECTOR | (4u << 16), boolvec[n], booltype, n }; if (wput(&newtypes, t, 4) < 0) rc = -1; }
    }
    if (rc >= 0) rc = wput(&b, in, 5);
    int dropped = 0;
    if (rc >= 0) b.w[1] = 0x00010300u;
    for (size_t w = 5; w < words && rc >= 0;) {
        uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu;
        if (op == OP_ENTRY_POINT && wc >= 4) {
            size_t k = w + 3;   /* the name: a nul-terminated string in whole words */
            while (k < w + wc) { const char *p = (const char *)(in + k); k++; if (!p[0] || !p[1] || !p[2] || !p[3]) break; }
            uint32_t *tmp = malloc((size_t)wc * 4);
            if (!tmp) { rc = -1; break; }
            size_t o = k - w;
            memcpy(tmp, in + w, o * 4);
            for (size_t i = k; i < w + wc; i++) {
                uint32_t id = in[i];
                uint32_t sc = id < bound ? sclass[id] : 0u;   /* storage class + 1 */
                if (sc && sc != 2u /* Input */ && sc != 4u /* Output */) { dropped++; continue; }
                tmp[o++] = id;
            }
            tmp[0] = OP_ENTRY_POINT | ((uint32_t)o << 16);
            rc = wput(&b, tmp, o);
            free(tmp);
        } else if (op == OP_SELECT && wc == 6 && in[w + 1] < bound && vecn[in[w + 1]] && in[w + 3] < bound && booltype && tyof[in[w + 3]] == booltype) {
            uint32_t n = vecn[in[w + 1]], cv = next++;
            uint32_t cc[7] = { 80u /* OpCompositeConstruct */ | ((3u + n) << 16), boolvec[n], cv, in[w + 3], in[w + 3], in[w + 3], in[w + 3] };
            rc = wput(&b, cc, 3u + n);
            uint32_t sel[6] = { OP_SELECT | (6u << 16), in[w + 1], in[w + 2], cv, in[w + 4], in[w + 5] };
            if (rc >= 0) rc = wput(&b, sel, 6);
        } else rc = wput(&b, in + w, wc);
        w += wc;
    }
    free(agg); free(sclass); free(tyof); free(vecn);
    if (rc >= 0 && newtypes.n) {
        size_t at = first_function(b.w, b.n);
        uint32_t *nw = malloc((b.n + newtypes.n) * 4);
        if (!nw) rc = -1;
        else { memcpy(nw, b.w, at * 4), memcpy(nw + at, newtypes.w, newtypes.n * 4), memcpy(nw + at + newtypes.n, b.w + at, (b.n - at) * 4); free(b.w); b.w = nw, b.n += newtypes.n; }
    }
    free(newtypes.w);
    if (rc < 0) { free(b.w); return -1; }
    b.w[3] = next;
    *out = b.w, *out_words = b.n;
    if (info && cap) snprintf(info, cap, "SPIR-V 1.4 -> 1.3, %d non-Input/Output id(s) dropped from the OpEntryPoint interface list(s), %u scalar-condition OpSelect of a vector rewritten with a bool-vector condition", dropped, n_selvec);
    return 1 + dropped + (int)n_selvec;
}

/* (M3b / M4a) input-attachment renumbering, read from the module itself. A variable with an InputAttachmentIndex k is an input attachment.
 *   mode 0 (IAFIRST): input attachments get Binding = k (set unchanged); every other descriptor variable of set 0 is shifted up by `nia`.
 *   mode 1 (IASET1):  input attachments move to DescriptorSet 1, Binding = k; nothing else changes.
 * `nia` = the number of input attachments of the FRAGMENT module (the vertex module has none but its bindings shift all the same). The pipeline layout must be renumbered the same way. */
#define DEC_INPUT_ATTACHMENT_INDEX 43u
int lagfx_spv_variant_ia_rebind(const uint32_t *in, size_t words, unsigned mode, uint32_t nia, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    uint32_t bound = in[3];
    uint32_t *iai = calloc((size_t)bound + 1, 4);   /* InputAttachmentIndex + 1 */
    uint8_t *has_b = calloc((size_t)bound + 1, 1);
    if (!iai || !has_b) { free(iai); free(has_b); return -1; }
    unsigned n_ia = 0;
    for (size_t w = 5; w < words; w += in[w] >> 16) {
        if ((in[w] & 0xffffu) != OP_DECORATE || (in[w] >> 16) < 4 || in[w + 1] >= bound) continue;
        if (in[w + 2] == DEC_INPUT_ATTACHMENT_INDEX) { iai[in[w + 1]] = in[w + 3] + 1u; n_ia++; }
        else if (in[w + 2] == DEC_BINDING) has_b[in[w + 1]] = 1;
    }
    wbuf_t b = { 0 };
    int rc = wput(&b, in, 5), changes = 0;
    for (size_t w = 5; w < words && rc >= 0;) {
        uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu;
        uint32_t tmp[4];
        if (op == OP_DECORATE && wc == 4 && in[w + 1] < bound && has_b[in[w + 1]] && (in[w + 2] == DEC_DESCRIPTOR_SET || in[w + 2] == DEC_BINDING)) {
            memcpy(tmp, in + w, 16);
            uint32_t k = iai[in[w + 1]];
            if (mode == 0) { if (in[w + 2] == DEC_BINDING) tmp[3] = k ? k - 1u : in[w + 3] + nia; }
            else if (k) tmp[3] = in[w + 2] == DEC_DESCRIPTOR_SET ? 1u : k - 1u;
            if (tmp[3] != in[w + 3]) changes++;
            rc = wput(&b, tmp, 4);
        } else rc = wput(&b, in + w, wc);
        w += wc;
    }
    free(iai); free(has_b);
    if (rc < 0) { free(b.w); return -1; }
    if (!changes) { free(b.w); if (info && cap) snprintf(info, cap, "no descriptor variable to renumber"); return 0; }
    *out = b.w, *out_words = b.n;
    if (info && cap) snprintf(info, cap, "%d descriptor decoration(s) renumbered (%u input attachment variable(s))", changes, n_ia);
    return changes;
}

/* (n) D2 candidate: GLSL.std.450 FMin / FMax / FClamp (37 / 40 / 43) -> NMin / NMax / NClamp (79 / 80 / 81) in every OpExtInst of the module's "GLSL.std.450" import. Same operand layout, no new
 * capability. CHANGES MEANING only for a NaN operand (FMin / FMax / FClamp: undefined which operand is the result; NMin / NMax / NClamp: the other operand is the result). */
int lagfx_spv_variant_nanmax(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    uint32_t glsl = 0;
    for (size_t w = 5; w < words; w += in[w] >> 16)
        if ((in[w] & 0xffffu) == 11u && (in[w] >> 16) >= 3 && !strncmp((const char *)&in[w + 2], "GLSL.std.450", 13)) glsl = in[w + 1];   /* OpExtInstImport: result id, name */
    if (!glsl) { if (info && cap) snprintf(info, cap, "no GLSL.std.450 import"); return 0; }
    wbuf_t b = { 0 };
    int rc = wput(&b, in, words) , n37 = 0, n40 = 0, n43 = 0;
    if (rc < 0) return -1;
    for (size_t w = 5; w < words; w += b.w[w] >> 16) {
        if ((b.w[w] & 0xffffu) != 12u || (b.w[w] >> 16) < 6 || b.w[w + 3] != glsl) continue;   /* OpExtInst: type, result, set, instruction, operands */
        uint32_t *ins = &b.w[w + 4];
        if (*ins == 37u) *ins = 79u, n37++; else if (*ins == 40u) *ins = 80u, n40++; else if (*ins == 43u) *ins = 81u, n43++;
    }
    const int changes = n37 + n40 + n43;
    if (!changes) { free(b.w); if (info && cap) snprintf(info, cap, "no FMin / FMax / FClamp"); return 0; }
    *out = b.w, *out_words = b.n;
    if (info && cap) snprintf(info, cap, "FMin->NMin %d, FMax->NMax %d, FClamp->NClamp %d", n37, n40, n43);
    return changes;
}

/* (o) Input-variable OpLoads sunk to their use. Every OpLoad of an Input-class variable whose result is used only inside ONE other block of the same function (and never by an OpPhi) is moved to just before its first
 * use there. An Input variable is read-only, so the load can happen anywhere the variable is visible; the moved definition still dominates its uses (same block, earlier). Value-preserving. Operand scan is by
 * raw word equality (no per-opcode operand tables), so a literal that happens to equal the id can only keep a load where it is (two "blocks") or place it before a harmless earlier word in the same block. */
int lagfx_spv_variant_sink_input_loads(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    uint32_t nin = 0, *inputs = NULL;
    for (size_t w = 5; w < words; w += in[w] >> 16)
        if ((in[w] & 0xffffu) == 59u && (in[w] >> 16) >= 4 && in[w + 3] == 1u) nin++;   /* OpVariable with storage class Input */
    if (!nin) { if (info && cap) snprintf(info, cap, "no Input variable"); return 0; }
    inputs = malloc(nin * sizeof *inputs);
    size_t nmv = 0, mvcap = 64;
    size_t *mv_from = malloc(mvcap * sizeof(size_t)), *mv_to = malloc(mvcap * sizeof(size_t));
    if (!inputs || !mv_from || !mv_to) { free(inputs); free(mv_from); free(mv_to); return -1; }
    nin = 0;
    for (size_t w = 5; w < words; w += in[w] >> 16)
        if ((in[w] & 0xffffu) == 59u && (in[w] >> 16) >= 4 && in[w + 3] == 1u) inputs[nin++] = in[w + 2];
    int rc = 0;
    for (size_t w = first_function(in, words); w < words && rc == 0;) {
        if ((in[w] & 0xffffu) != OP_FUNCTION) { w += in[w] >> 16; continue; }
        size_t fend = w;
        while (fend < words && (in[fend] & 0xffffu) != OP_FUNCTION_END) fend += in[fend] >> 16;
        uint32_t blk = 0;
        for (size_t p = w; p < fend; p += in[p] >> 16) {
            const uint32_t op = in[p] & 0xffffu, wc = in[p] >> 16;
            if (op == 248u) { blk++; continue; }
            if (op != 61u || wc < 4) continue;   /* OpLoad: type, result, pointer */
            int isin = 0;
            for (uint32_t k = 0; k < nin; k++) if (inputs[k] == in[p + 3]) { isin = 1; break; }
            if (!isin) continue;
            const uint32_t res = in[p + 2];
            uint32_t ub = 0, cb = blk;   /* ub = the single using block (0 = none yet), cb = running block while scanning */
            size_t first = 0;
            int bad = 0;
            for (size_t q = p + wc; q < fend && !bad; q += in[q] >> 16) {
                const uint32_t qop = in[q] & 0xffffu, qwc = in[q] >> 16;
                if (qop == 248u) { cb++; continue; }
                for (uint32_t k = 1; k < qwc; k++) if (in[q + k] == res) {
                    if (qop == 245u) { bad = 1; break; }   /* OpPhi use */
                    if (!ub) ub = cb, first = q; else if (ub != cb) bad = 1;
                    break;
                }
            }
            if (bad || !ub || ub == blk) continue;
            if (nmv == mvcap) {
                mvcap *= 2;
                size_t *a = realloc(mv_from, mvcap * sizeof(size_t)), *b2 = realloc(mv_to, mvcap * sizeof(size_t));
                if (!a || !b2) { free(a ? a : mv_from); free(b2 ? b2 : mv_to); free(inputs); return -1; }
                mv_from = a, mv_to = b2;
            }
            mv_from[nmv] = p, mv_to[nmv] = first, nmv++;
        }
        w = fend + (in[fend] >> 16 ? (in[fend] >> 16) : 1);
    }
    free(inputs);
    if (!nmv) { free(mv_from); free(mv_to); if (info && cap) snprintf(info, cap, "no Input load with all uses in one other block"); return 0; }
    wbuf_t b = { 0 };
    for (size_t w = 0; w < 5; w++) if (wput(&b, &in[w], 1) < 0) rc = -1;
    for (size_t w = 5; w < words && rc == 0; w += in[w] >> 16) {
        int skip = 0;
        for (size_t m = 0; m < nmv; m++) if (mv_to[m] == w && wput(&b, &in[mv_from[m]], in[mv_from[m]] >> 16) < 0) rc = -1;
        for (size_t m = 0; m < nmv; m++) if (mv_from[m] == w) skip = 1;
        if (!skip && wput(&b, &in[w], in[w] >> 16) < 0) rc = -1;
    }
    free(mv_from); free(mv_to);
    if (rc < 0) { free(b.w); return -1; }
    *out = b.w, *out_words = b.n;
    if (info && cap) snprintf(info, cap, "%zu Input load(s) moved to their use", nmv);
    return (int)nmv;
}

/* ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------
 * Shader-BODY variants (M17..M21): aggregate flattening, half round trip -> OpQuantizeToF16, unused global / type / capability cascade, splat shuffle -> OpVectorTimesScalar.
 * All work on a copy; none touches the normal pipeline path.
 * ------------------------------------------------------------------------------------------------------------------------------------------------------------------------- */
#define OP_NOP 0u
#define OP_EXTRACT 81u
#define OP_INSERT 82u
#define OP_COPYOBJ 83u
#define OP_CONSTRUCT 80u
#define OP_SHUFFLE 79u
#define OP_FCONVERT 115u
#define OP_QUANT16 116u
#define OP_FMUL 133u
#define OP_VTIMESS 142u
#define OP_ENTRYPOINT 15u
#define OP_VARIABLE 59u

static uint32_t result_pos(uint32_t op) { return ((op >= 19 && op <= 38) || op == 248 || op == 7 || op == 11) ? 1 : typed(op) ? 2 : 0; }
static int is_name_or_decor(uint32_t op) { return op == 5 || op == 6 || op == 71 || op == 72 || op == 332 || op == 5632 || op == 5633; }
/* end of the literal string that starts at word `s` (index of the first word after it) */
static size_t str_end(const uint32_t *m, size_t s, size_t limit) {
    for (; s < limit; s++) { uint32_t v = m[s]; if (!(v & 0xffu) || !(v & 0xff00u) || !(v & 0xff0000u) || !(v & 0xff000000u)) return s + 1; }
    return limit;
}
static void build_defs(const uint32_t *m, size_t n, uint32_t bound, uint32_t *defw) {
    memset(defw, 0, ((size_t)bound + 1) * 4);
    for (size_t w = 5; w < n; w += m[w] >> 16) { uint32_t op = m[w] & 0xffffu, p = result_pos(op); if (p && (m[w] >> 16) > p && m[w + p] < bound) defw[m[w + p]] = (uint32_t)w; }
}
/* follows OpCopyObject and OpCompositeExtract-of-OpCompositeInsert/Construct chains to the value actually stored */
static uint32_t resolve_value(const uint32_t *m, const uint32_t *defw, uint32_t id) {
    for (int guard = 0; guard < 64; guard++) {
        uint32_t d = id < 0xffffffffu ? defw[id] : 0;
        if (!d) return id;
        uint32_t op = m[d] & 0xffffu, wc = m[d] >> 16;
        if (op == OP_COPYOBJ && wc == 4) { id = m[d + 3]; continue; }
        if (op == OP_EXTRACT && wc == 5) {
            uint32_t cur = m[d + 3], idx = m[d + 4], found = 0;
            for (int g2 = 0; g2 < 64 && !found; g2++) {
                uint32_t e = defw[cur];
                if (!e) break;
                uint32_t eo = m[e] & 0xffffu, ew = m[e] >> 16;
                if (eo == OP_INSERT && ew == 6) { if (m[e + 5] == idx) found = m[e + 3]; else cur = m[e + 4]; }
                else if (eo == OP_CONSTRUCT && ew > 3u + idx) found = m[e + 3 + idx];
                else if (eo == OP_COPYOBJ && ew == 4) cur = m[e + 3];
                else break;
            }
            if (!found) return id;
            id = found;
            continue;
        }
        return id;
    }
    return id;
}

/* Is word k (1-based inside the instruction) an <id> operand? Literal positions of the opcodes this module sweeps are listed; any opcode not listed counts every operand as an id, which can only
 * OVER-count references (code is kept, never wrongly removed). Needed because e.g. the lane count 4 of OpTypeVector must not keep %4 alive. */
static int operand_is_id(uint32_t op, uint32_t k) {
    switch (op) {
    case 21: case 22: return 0;
    case 23: case 24: case 29: case 25: return k == 2;
    case 28: return k == 2 || k == 3;
    case 30: case 33: return k >= 2;
    case 32: return k == 3;
    case 43: case 48: case 49: return k == 1;
    case 59: return k == 1 || k == 4;
    case 54: return k == 1 || k == 4;
    case 61: return k == 1 || k == 3;
    case 62: return k <= 2;
    case 81: return k == 1 || k == 3;
    case 82: case 79: return k <= 4;
    case 12: return k == 1 || k == 3 || k >= 5;
    default: return 1;
    }
}

/* One dead-code sweep (repeated to a fixpoint). Function scope: unused pure instructions. Module scope: unused OpUndef always; with `globals` also unused types, constants and unused Uniform / StorageBuffer variables
 * (then also dropped from the OpEntryPoint interface lists, with their OpName / OpDecorate lines). OpNop is removed. Returns the number of removed instructions, -1 on OOM. */
static int dce_run(wbuf_t *mod, int globals, char *what, size_t wcap) {
    int total = 0, nstore = 0, nssbo = 0, ntype = 0, nin = 0;
    /* globals bit 0: unused types / constants / Uniform + StorageBuffer variables; bit 1: unused Input variables that carry a Location (never BuiltIn ones) */
    if (globals) for (size_t w = 5; w < mod->n; w += mod->w[w] >> 16) { uint32_t op = mod->w[w] & 0xffffu; if (op == 73 || op == 74 || op == 75) { globals = 0; break; } }   /* decoration groups: the targets are not tracked, keep every global */
    for (int iter = 0; iter < 32; iter++) {
        uint32_t bound = mod->w[3];
        uint32_t *cnt = calloc((size_t)bound + 1, 4), *dead = calloc((size_t)bound + 1, 4);
        if (!cnt || !dead) { free(cnt); free(dead); return -1; }
        size_t ff = first_function(mod->w, mod->n);
        for (size_t w = 5; w < mod->n; w += mod->w[w] >> 16) {
            uint32_t op = mod->w[w] & 0xffffu, wc = mod->w[w] >> 16, p = result_pos(op);
            if (is_name_or_decor(op) || op == OP_ENTRYPOINT || op == 16u) continue;
            for (uint32_t k = 1; k < wc; k++) if (k != p && operand_is_id(op, k) && mod->w[w + k] < bound) cnt[mod->w[w + k]]++;
        }
        int killed = 0;
        uint8_t *hasloc = (globals & 2) ? calloc((size_t)bound + 1, 1) : NULL;
        if ((globals & 2) && !hasloc) { free(cnt); free(dead); return -1; }
        if (hasloc) for (size_t w = 5; w < mod->n; w += mod->w[w] >> 16) if ((mod->w[w] & 0xffffu) == 71 && (mod->w[w] >> 16) >= 4 && mod->w[w + 2] == 30 && mod->w[w + 1] < bound) hasloc[mod->w[w + 1]] = 1;
        for (size_t w = 5; w < mod->n; w += mod->w[w] >> 16) {
            uint32_t op = mod->w[w] & 0xffffu, wc = mod->w[w] >> 16, p = result_pos(op), id = p && wc > p ? mod->w[w + p] : 0;
            if (id >= bound || cnt[id]) continue;
            int kill = 0;
            if (w >= ff) kill = op == 1 || op == OP_SHUFFLE || op == OP_CONSTRUCT || op == OP_EXTRACT || op == OP_INSERT || op == OP_COPYOBJ || op == OP_FCONVERT || op == OP_QUANT16 || op == OP_VTIMESS || (op == 61 && wc == 4) || (op == 65);
            else if (op == 1) kill = 1;
            else if (globals) {
                if (op == OP_VARIABLE && wc >= 4 && mod->w[w + 3] == 1u && hasloc && hasloc[id]) { kill = 1; nin++; }
                else if (!(globals & 1)) kill = 0;
                else if ((op >= 19 && op <= 38) || (op >= 41 && op <= 52 && op != 45)) { kill = 1; ntype++; }
                else if (op == OP_VARIABLE && wc >= 4 && (mod->w[w + 3] == 2u || mod->w[w + 3] == 12u)) { kill = 1; nssbo++; }
            }
            if (kill) { dead[id] = 1; killed++; }
        }
        if (!killed) { free(cnt); free(dead); free(hasloc); break; }
        wbuf_t o = { 0 };
        int bad = wput(&o, mod->w, 5) < 0;
        for (size_t w = 5; w < mod->n && !bad;) {
            uint32_t op = mod->w[w] & 0xffffu, wc = mod->w[w] >> 16, p = result_pos(op), id = p && wc > p ? mod->w[w + p] : 0;
            int drop = (id < bound && dead[id]) || (is_name_or_decor(op) && wc > 1 && mod->w[w + 1] < bound && dead[mod->w[w + 1]]) || (op == OP_NOP && wc == 1);
            if (drop) { if (op != OP_NOP) { total++; nstore++; } }
            else if (op == OP_ENTRYPOINT && wc > 3) {
                size_t se = str_end(mod->w, w + 3, w + wc);
                uint32_t keep[1024], nk = 0;
                for (size_t k = se; k < w + wc; k++) if (!(mod->w[k] < bound && dead[mod->w[k]])) { if (nk >= 1024) { bad = 1; break; } keep[nk++] = mod->w[k]; }
                if (bad) break;
                uint32_t hdr[64];
                size_t hl = se - w;
                if (hl > 64) { bad = 1; break; }
                memcpy(hdr, mod->w + w, hl * 4);
                hdr[0] = (uint32_t)(hl + nk) << 16 | OP_ENTRYPOINT;
                bad = wput(&o, hdr, hl) < 0 || wput(&o, keep, nk) < 0;
            } else bad = wput(&o, mod->w + w, wc) < 0;
            w += wc;
        }
        free(cnt); free(dead); free(hasloc);
        if (bad) { free(o.w); return -1; }
        free(mod->w);
        *mod = o;
    }
    if (what && wcap) snprintf(what, wcap, "%d instruction(s) removed (%d type/const, %d buffer variable(s), %d unused Location input(s))", total, ntype, nssbo, nin);
    (void)nstore;
    return total;
}

static wbuf_t copy_module(const uint32_t *in, size_t words) { wbuf_t b = { 0 }; if (wput(&b, in, words) < 0) { free(b.w); b.w = NULL; b.n = 0; } return b; }

/* (M17) CompositeExtract of a value built by CompositeInsert / CompositeConstruct -> OpCopyObject of the stored value, then dead aggregates (the OpUndef, the Inserts) are swept. Value-preserving
 * (only chains whose every link is a plain single-index Insert are followed). */
int lagfx_spv_variant_flatten_agg(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    wbuf_t m = copy_module(in, words);
    if (!m.w) return -1;
    uint32_t *defw = malloc(((size_t)m.w[3] + 1) * 4);
    if (!defw) { free(m.w); return -1; }
    build_defs(m.w, m.n, m.w[3], defw);
    size_t ff = first_function(m.w, m.n);
    int changes = 0;
    for (size_t w = ff; w < m.n; w += m.w[w] >> 16) {
        if ((m.w[w] & 0xffffu) != OP_EXTRACT || (m.w[w] >> 16) != 5) continue;
        uint32_t src = m.w[w + 3], r = resolve_value(m.w, defw, m.w[w + 2]);
        uint32_t d = defw[src];
        if (!d || ((m.w[d] & 0xffffu) != OP_INSERT && (m.w[d] & 0xffffu) != OP_CONSTRUCT && (m.w[d] & 0xffffu) != OP_COPYOBJ)) continue;
        if (r == m.w[w + 2]) continue;
        m.w[w] = OP_COPYOBJ | (4u << 16), m.w[w + 3] = r, m.w[w + 4] = OP_NOP | (1u << 16);
        changes++;
    }
    free(defw);
    char what[120] = "";
    int rc = changes ? dce_run(&m, 0, what, sizeof what) : 0;
    if (rc < 0) { free(m.w); return -1; }
    if (!changes) { free(m.w); note(info, cap, "no CompositeExtract of a CompositeInsert / Construct chain (%u)", 0, 0); return 0; }
    *out = m.w, *out_words = m.n;
    if (info && cap) snprintf(info, cap, "%d aggregate extract(s) flattened; %s", changes, what);
    return changes;
}

/* (M18) FConvert(float N -> half N) feeding FConvert(half N -> float N) (through copies / insert-extract chains) -> OpQuantizeToF16 on the original float. Value-preserving for finite values except possibly
 * denormal handling and the rounding mode, which the spec leaves to the implementation for QuantizeToF16: DIAGNOSTIC. */
int lagfx_spv_variant_half_roundtrip(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    wbuf_t m = copy_module(in, words);
    if (!m.w) return -1;
    uint32_t bound = m.w[3];
    uint32_t *defw = malloc(((size_t)bound + 1) * 4), *tyof = calloc((size_t)bound + 1, 4);
    if (!defw || !tyof) { free(defw); free(tyof); free(m.w); return -1; }
    build_defs(m.w, m.n, bound, defw);
    for (size_t w = 5; w < m.n; w += m.w[w] >> 16) if (typed(m.w[w] & 0xffffu) && (m.w[w] >> 16) >= 3 && m.w[w + 2] < bound) tyof[m.w[w + 2]] = m.w[w + 1];
    uint32_t *fw = calloc((size_t)bound + 1, 4), *vc = calloc((size_t)bound + 1, 4);   /* float width of a type id (scalar float, or vector of float) */
    if (!fw || !vc) { free(fw); free(vc); free(defw); free(tyof); free(m.w); return -1; }
    for (size_t w = 5; w < m.n; w += m.w[w] >> 16) { if ((m.w[w] & 0xffffu) == OP_TYPE_FLOAT && m.w[w + 1] < bound) fw[m.w[w + 1]] = m.w[w + 2]; }
    for (size_t w = 5; w < m.n; w += m.w[w] >> 16) { if ((m.w[w] & 0xffffu) == OP_TYPE_VECTOR && m.w[w + 1] < bound && m.w[w + 2] < bound) { fw[m.w[w + 1]] = fw[m.w[w + 2]]; vc[m.w[w + 1]] = m.w[w + 3]; } }
    size_t ff = first_function(m.w, m.n);
    int changes = 0;
    for (size_t w = ff; w < m.n; w += m.w[w] >> 16) {
        if ((m.w[w] & 0xffffu) != OP_FCONVERT || (m.w[w] >> 16) != 4) continue;
        uint32_t o = resolve_value(m.w, defw, m.w[w + 3]), d = o < bound ? defw[o] : 0;
        if (!d || (m.w[d] & 0xffffu) != OP_FCONVERT || (m.w[d] >> 16) != 4) continue;
        uint32_t src = m.w[d + 3];
        if (src >= bound || tyof[src] != m.w[w + 1]) continue;   /* same type back */
        if (m.w[w + 1] >= bound || m.w[d + 1] >= bound || fw[m.w[w + 1]] != 32 || fw[m.w[d + 1]] != 16 || vc[m.w[w + 1]] != vc[m.w[d + 1]]) continue;   /* exactly float32 -> float16 -> float32, same lane count */
        m.w[w] = OP_QUANT16 | (4u << 16), m.w[w + 3] = src;
        changes++;
    }
    free(defw); free(tyof); free(fw); free(vc);
    char what[120] = "";
    int rc = changes ? dce_run(&m, 0, what, sizeof what) : 0;
    if (rc < 0) { free(m.w); return -1; }
    if (!changes) { free(m.w); note(info, cap, "no float -> half -> float FConvert round trip (%u)", 0, 0); return 0; }
    *out = m.w, *out_words = m.n;
    if (info && cap) snprintf(info, cap, "%d half round trip(s) -> OpQuantizeToF16; %s", changes, what);
    return changes;
}

/* (M19) cascade removal of what nothing uses: OpUndef, constants, types, unused Uniform / StorageBuffer variables (and their decorations / names / interface entries). Value-preserving. */
int lagfx_spv_variant_dce_globals(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    wbuf_t m = copy_module(in, words);
    if (!m.w) return -1;
    char what[120] = "";
    int rc = dce_run(&m, 1, what, sizeof what);
    if (rc < 0) { free(m.w); return -1; }
    if (!rc) { free(m.w); note(info, cap, "nothing unused to remove (%u)", 0, 0); return 0; }
    *out = m.w, *out_words = m.n;
    if (info && cap) snprintf(info, cap, "%s", what);
    return rc;
}

/* (M20) OpFMul(x, OpVectorShuffle(s, _, c c c c)) -> OpVectorTimesScalar(x, OpCompositeExtract(s, c)). Value-preserving (a splat times a vector IS a vector times a scalar). */
int lagfx_spv_variant_splat_scalar(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    uint32_t bound = in[3];
    uint32_t *defw = malloc(((size_t)bound + 1) * 4), *vcomp = calloc((size_t)bound + 1, 4), *vcnt = calloc((size_t)bound + 1, 4), *tyof = calloc((size_t)bound + 1, 4);
    if (!defw || !vcomp || !vcnt || !tyof) { free(defw); free(vcomp); free(vcnt); free(tyof); return -1; }
    build_defs(in, words, bound, defw);
    for (size_t w = 5; w < words; w += in[w] >> 16) {
        uint32_t op = in[w] & 0xffffu;
        if (op == OP_TYPE_VECTOR && in[w + 1] < bound) vcomp[in[w + 1]] = in[w + 2], vcnt[in[w + 1]] = in[w + 3];
        else if (typed(op) && (in[w] >> 16) >= 3 && in[w + 2] < bound) tyof[in[w + 2]] = in[w + 1];
    }
    wbuf_t b = { 0 };
    uint32_t next = bound;
    int changes = 0, bad = wput(&b, in, 5) < 0;
    size_t ff = first_function(in, words);
    for (size_t w = 5; w < words && !bad;) {
        uint32_t wc = in[w] >> 16, op = in[w] & 0xffffu;
        int done = 0;
        if (w >= ff && op == OP_FMUL && wc == 5) {
            for (int side = 0; side < 2 && !done; side++) {
                uint32_t sh = in[w + 3 + side], other = in[w + 4 - side], d = sh < bound ? defw[sh] : 0;
                if (!d || (in[d] & 0xffffu) != OP_SHUFFLE || (in[d] >> 16) != 9) continue;
                uint32_t c = in[d + 5];
                if (in[d + 6] != c || in[d + 7] != c || in[d + 8] != c || c == 0xffffffffu) continue;
                uint32_t vty = in[d + 1], comp = vty < bound ? vcomp[vty] : 0;
                if (!comp || in[w + 1] != vty) continue;
                /* the splatted lane may come from the SECOND shuffle operand: indices >= the first operand's lane count select from it */
                uint32_t v1 = in[d + 3], v2 = in[d + 4], t1 = v1 < bound ? tyof[v1] : 0, t2 = v2 < bound ? tyof[v2] : 0;
                uint32_t n1 = t1 < bound ? vcnt[t1] : 0, n2 = t2 < bound ? vcnt[t2] : 0, src, idx;
                if (!n1 || vcomp[t1] != comp) continue;
                if (c < n1) src = v1, idx = c;
                else if (n2 && vcomp[t2] == comp && c - n1 < n2) src = v2, idx = c - n1;
                else continue;
                uint32_t e = next++, ex[5] = { OP_EXTRACT | (5u << 16), comp, e, src, idx };
                uint32_t mul[5] = { OP_VTIMESS | (5u << 16), in[w + 1], in[w + 2], other, e };
                bad = wput(&b, ex, 5) < 0 || wput(&b, mul, 5) < 0;
                done = 1, changes++;
            }
        }
        if (!done && !bad) bad = wput(&b, in + w, wc) < 0;
        w += wc;
    }
    free(defw); free(vcomp); free(vcnt); free(tyof);
    if (bad) { free(b.w); return -1; }
    if (!changes) { free(b.w); note(info, cap, "no FMul with a splat OpVectorShuffle operand (%u)", 0, 0); return 0; }
    b.w[3] = next;
    wbuf_t m = b;
    char what[120] = "";
    if (dce_run(&m, 0, what, sizeof what) < 0) { free(m.w); return -1; }
    *out = m.w, *out_words = m.n;
    if (info && cap) snprintf(info, cap, "%d splat multiply(ies) -> OpVectorTimesScalar; %s", changes, what);
    return changes;
}

/* (M22) Input variables that carry a Location but are never read -> removed (also from the entry-point interface). The pipeline's vertex-input state may keep declaring them: an attribute the shader
 * does not consume is legal. Value-preserving. */
int lagfx_spv_variant_drop_unused_inputs(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (!walk_ok(in, words)) return -1;
    wbuf_t m = copy_module(in, words);
    if (!m.w) return -1;
    char what[140] = "";
    int rc = dce_run(&m, 2, what, sizeof what);
    if (rc < 0) { free(m.w); return -1; }
    if (!rc) { free(m.w); note(info, cap, "no unused Location input variable (%u)", 0, 0); return 0; }
    *out = m.w, *out_words = m.n;
    if (info && cap) snprintf(info, cap, "%s", what);
    return rc;
}

/* ---- PRODUCTION rewrite (not a diagnostic): float vertex inputs fetched as unsigned integers ---------------------------------------------------------------------------------------------------
 * A Metal UChar4 attribute read by a float4 shader input is converted by the fetch to float VALUES (10,20,30,255 -> 10.0,...,255.0). Vulkan expresses that with R8G8B8A8_USCALED, an OPTIONAL vertex
 * format. Without it the attribute stays R8G8B8A8_UINT and the shader does the conversion: every Input variable at a requested Location that is a 32-bit float scalar / vec2..4 is re-declared as the
 * same-width 32-bit unsigned integer scalar / vector (the OpVariable keeps its id, Location decoration and place in the entry point interface), and each OpLoad of it becomes an OpLoad of the uint
 * type followed by OpConvertUToF to the original float type into the ORIGINAL result id (so decorations and uses of the loaded value are untouched). Integer -> float of a value < 2^24 is exact: the
 * result equals what USCALED delivers.
 * Types are looked up before they are added (OpTypeInt 32 0, the uint vector, the Input pointer), so none is declared twice; the re-declared variables are re-emitted behind the new types at the end of the
 * module-scope declarations. Returns the number of variables rewritten; 0 when loc_mask is 0; -1 (no output) when the rewrite does not apply - a requested Location that is absent, not a 32-bit float
 * scalar / vector, carrying Component / BuiltIn, an initializer, or any use of the variable other than OpLoad (OpAccessChain, OpCopyObject, call argument, OpSpecConstantOp ...) - or on a malformed module / OOM.
 * The caller then refuses the pipeline: nothing is guessed. `info` receives the reason / a summary. */
int lagfx_spv_variant_float_inputs_as_int(const uint32_t *in, size_t words, uint32_t u_mask, uint32_t s_mask, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    const uint32_t loc_mask = u_mask | s_mask;
    if (u_mask & s_mask) { if (out) *out = NULL; if (info && cap) snprintf(info, cap, "a Location is requested as both unsigned and signed"); return -1; }
    if (out) *out = NULL;
    if (info && cap) info[0] = 0;
    if (!walk_ok(in, words)) { if (info && cap) snprintf(info, cap, "malformed module"); return -1; }
    if (!loc_mask) { if (info && cap) snprintf(info, cap, "no location requested"); return 0; }
    const uint32_t bound = in[3];
    if (bound < 2u || bound > 0x1fffffffu) { if (info && cap) snprintf(info, cap, "bad id bound"); return -1; }
    const size_t ff = first_function(in, words);
    uint8_t *kind = calloc(bound, 1), *vcnt = calloc(bound, 1), *has_loc = calloc(bound, 1), *has_other = calloc(bound, 1), *tgt = calloc(bound, 1);
    uint32_t *vct = calloc(bound, 4), *pin = calloc(bound, 4), *loc_of = calloc(bound, 4);
    wbuf_t b = { 0 };
    int rc = -1;
    const char *why = "out of memory";
    if (!kind || !vcnt || !has_loc || !has_other || !tgt || !vct || !pin || !loc_of) goto done;
    uint32_t u32 = 0, s32 = 0;
    for (size_t w = 5; w < ff; w += in[w] >> 16) {
        const uint32_t op = in[w] & 0xffffu, wc = in[w] >> 16;
        if (wc < 2u) continue;
        const uint32_t id = in[w + 1];
        if (op == OP_TYPE_FLOAT && wc == 3u && id < bound) kind[id] = in[w + 2] == 32u ? 1u : 0u;
        else if (op == OP_TYPE_INT && wc == 4u && id < bound && in[w + 2] == 32u && in[w + 3] == 0u) { kind[id] = 2u; if (!u32) u32 = id; }
        else if (op == OP_TYPE_INT && wc == 4u && id < bound && in[w + 2] == 32u && in[w + 3] == 1u) { kind[id] = 3u; if (!s32) s32 = id; }
        else if (op == OP_TYPE_VECTOR && wc == 4u && id < bound) vct[id] = in[w + 2], vcnt[id] = in[w + 3] <= 4u ? (uint8_t)in[w + 3] : 0u;
        else if (op == OP_TYPE_POINTER && wc == 4u && id < bound) pin[id] = in[w + 2] == 1u ? in[w + 3] : 0u;   /* Input pointers only */
        else if (op == 71u && wc >= 4u && id < bound) {   /* OpDecorate */
            if (in[w + 2] == 30u) has_loc[id] = 1u, loc_of[id] = in[w + 3];
            else if (in[w + 2] == 31u || in[w + 2] == 11u) has_other[id] = 1u;   /* Component / BuiltIn */
        }
    }
    struct { uint32_t id, ptr, ty, n, loc, sg; size_t w; } t[32];
    unsigned nt = 0; uint32_t found = 0;
    for (size_t w = 5; w < ff; w += in[w] >> 16) {
        const uint32_t wc = in[w] >> 16;
        if ((in[w] & 0xffffu) != OP_VARIABLE || wc < 4u || in[w + 3] != 1u) continue;
        const uint32_t id = in[w + 2], pt = in[w + 1];
        if (id >= bound || pt >= bound || !has_loc[id] || loc_of[id] >= 32u || !((loc_mask >> loc_of[id]) & 1u)) continue;
        const uint32_t lc = loc_of[id], ty = pin[pt];
        if (found & (1u << lc)) { why = "two variables share a requested Location"; goto done; }
        if (has_other[id] || wc != 4u) { why = "requested input has Component / BuiltIn / initializer"; goto done; }
        uint32_t n = 0;
        if (ty && ty < bound && kind[ty] == 1u) n = 1u;
        else if (ty && ty < bound && vct[ty] && vct[ty] < bound && kind[vct[ty]] == 1u && vcnt[ty] >= 1u) n = vcnt[ty];
        if (!n) { why = "requested input is not a 32-bit float scalar / vector"; goto done; }
        if (nt >= 32u) { why = "too many inputs"; goto done; }
        t[nt].id = id, t[nt].ptr = pt, t[nt].ty = ty, t[nt].n = n, t[nt].loc = lc, t[nt].sg = (s_mask >> lc) & 1u, t[nt].w = w, tgt[id] = (uint8_t)(nt + 1u), nt++;
        found |= 1u << lc;
    }
    if ((found & loc_mask) != loc_mask) { why = "a requested Location has no Input variable in the module"; goto done; }
    unsigned nload = 0;
    for (size_t w = 5; w < words; w += in[w] >> 16) {   /* every use of a target must be an OpLoad of its own type */
        const uint32_t op = in[w] & 0xffffu, wc = in[w] >> 16;
        if (w < ff) {
            if (op == 52u) for (uint32_t k = 3u; k < wc; k++) if (in[w + k] < bound && tgt[in[w + k]]) { why = "used by OpSpecConstantOp"; goto done; }
            continue;
        }
        if (op == 61u && wc >= 4u && in[w + 3] < bound && tgt[in[w + 3]]) {
            if (in[w + 1] != t[tgt[in[w + 3]] - 1u].ty) { why = "OpLoad result type differs from the input type"; goto done; }
            nload++;
            continue;
        }
        if (op == 5u || op == 6u || op == 71u || op == 72u) continue;
        for (uint32_t k = 1u; k < wc; k++) if (operand_is_id(op, k) && in[w + k] < bound && tgt[in[w + k]]) { why = "input used by something other than OpLoad (access chain / copy / call ...)"; goto done; }
    }
    uint32_t next = bound, uty[2][5] = { { 0 } }, pty[2][5] = { { 0 } }, newt[20][4]; unsigned nnew = 0;   /* new type instructions, in order (at most 2 int types + 6 vectors + 8 pointers) */
    int need[2][5] = { { 0 } };
    for (unsigned i = 0; i < nt; i++) need[t[i].sg][t[i].n] = 1;
    uint32_t *base32[2] = { &u32, &s32 };
    for (unsigned sg = 0; sg < 2u; sg++) {
        int any = 0; for (unsigned n = 1; n <= 4; n++) any |= need[sg][n];
        if (!any) continue;
        if (!*base32[sg]) { *base32[sg] = next++; newt[nnew][0] = 4u << 16 | OP_TYPE_INT, newt[nnew][1] = *base32[sg], newt[nnew][2] = 32u, newt[nnew++][3] = sg; }
        for (unsigned n = 1; n <= 4; n++) {
            if (!need[sg][n]) continue;
            if (n == 1u) uty[sg][n] = *base32[sg];
            else {
                for (uint32_t id = 1; id < bound && !uty[sg][n]; id++) if (vct[id] == *base32[sg] && vcnt[id] == n && kind[id] == 0u && id != *base32[sg]) uty[sg][n] = id;
                if (!uty[sg][n]) { uty[sg][n] = next++; newt[nnew][0] = 4u << 16 | OP_TYPE_VECTOR, newt[nnew][1] = uty[sg][n], newt[nnew][2] = *base32[sg], newt[nnew++][3] = n; }
            }
            for (uint32_t id = 1; id < bound && !pty[sg][n]; id++) if (pin[id] == uty[sg][n]) pty[sg][n] = id;
            if (!pty[sg][n]) { pty[sg][n] = next++; newt[nnew][0] = 4u << 16 | OP_TYPE_POINTER, newt[nnew][1] = pty[sg][n], newt[nnew][2] = 1u, newt[nnew++][3] = uty[sg][n]; }
        }
    }
    if (wput(&b, in, 5) < 0) goto done;
    for (size_t w = 5; w < ff; w += in[w] >> 16) {   /* module scope without the re-declared variables */
        if ((in[w] & 0xffffu) == OP_VARIABLE && in[w + 2] < bound && tgt[in[w + 2]]) continue;
        if (wput(&b, in + w, in[w] >> 16) < 0) goto done;
    }
    for (unsigned i = 0; i < nnew; i++) if (wput(&b, newt[i], 4) < 0) goto done;
    for (unsigned i = 0; i < nt; i++) { uint32_t v[4] = { 4u << 16 | OP_VARIABLE, pty[t[i].sg][t[i].n], t[i].id, 1u }; if (wput(&b, v, 4) < 0) goto done; }
    for (size_t w = ff; w < words; w += in[w] >> 16) {
        const uint32_t op = in[w] & 0xffffu, wc = in[w] >> 16;
        if (op == 61u && wc >= 4u && in[w + 3] < bound && tgt[in[w + 3]]) {
            const unsigned i = tgt[in[w + 3]] - 1u; const uint32_t tmp = next++;
            uint32_t ld[16]; if (wc > 16u) { why = "OpLoad with too many memory operands"; goto done; }
            memcpy(ld, in + w, wc * 4u), ld[1] = uty[t[i].sg][t[i].n], ld[2] = tmp;
            uint32_t cv[4] = { 4u << 16 | (t[i].sg ? 111u /* OpConvertSToF */ : 112u /* OpConvertUToF */), t[i].ty, in[w + 2], tmp };
            if (wput(&b, ld, wc) < 0 || wput(&b, cv, 4) < 0) goto done;
        } else if (wput(&b, in + w, wc) < 0) goto done;
    }
    b.w[3] = next;
    *out = b.w, *out_words = b.n; b.w = NULL;
    if (info && cap) snprintf(info, cap, "%u float input(s) fetched as uint/sint + OpConvertU/SToF (%u OpLoad, %u new type(s), %u new ids)", nt, nload, nnew, (unsigned)(next - bound));
    rc = (int)nt; why = NULL;
done:
    if (rc < 0 && info && cap && why) snprintf(info, cap, "float input -> uint rewrite does not apply: %s", why);
    free(kind); free(vcnt); free(has_loc); free(has_other); free(tgt); free(vct); free(pin); free(loc_of); free(b.w);
    return rc;
}

int lagfx_spv_variant_float_inputs_as_uint(const uint32_t *in, size_t words, uint32_t loc_mask, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    return lagfx_spv_variant_float_inputs_as_int(in, words, loc_mask, 0u, out, out_words, info, cap);
}

/* PRODUCTION (framebuffer-fetch split draws, docs/field-audit-fetch-split.md section 7): the vertex module reads InstanceIndex / BaseInstance / BaseVertex from a PushConstant block instead of (only) from Vulkan's
 * draw parameters, so a sub-draw that Vulkan sees as "firstInstance 0, instanceCount 1" still shows the shader the logical values of the ORIGINAL draw.
 *   struct { uint inst_add; uint base_instance; uint base_vertex; }   (12 bytes, offsets 0 / 4 / 8, Block, one range VERTEX stage offset 0 size LAGFX_IBR_PC_BYTES)
 *   OpLoad InstanceIndex  -> (that load) + inst_add         BaseInstance -> base_instance         BaseVertex -> base_vertex
 * The Input variables stay declared (now unused, harmless). A 32-bit unsigned or signed result type is handled (signed: OpBitcast of the 32-bit unsigned member). For SPIR-V 1.4+ the new variable is added to every
 * OpEntryPoint interface. Returns the number of OpLoads rewritten; 0 when the module reads none of the three built-ins (no output); -1 (no output, reason in info) when it does not apply: malformed module, a PushConstant
 * variable already present, a built-in variable of another type, or used other than by OpLoad. The caller must then keep refusing the draw. */
int lagfx_spv_variant_instbase(const uint32_t *in, size_t words, uint32_t **out, size_t *out_words, char *info, size_t cap) {
    if (out) *out = NULL;
    if (out_words) *out_words = 0;
    if (info && cap) info[0] = 0;
    if (!walk_ok(in, words)) { if (info && cap) snprintf(info, cap, "malformed module"); return -1; }
    const uint32_t bound = in[3];
    if (bound < 2u || bound > 0x1fffff00u) { if (info && cap) snprintf(info, cap, "bad id bound"); return -1; }
    const size_t ff = first_function(in, words);
    uint8_t *kind = calloc(bound, 1), *tgt = calloc(bound, 1), *bik = calloc(bound, 1);
    uint32_t *pin = calloc(bound, 4);
    wbuf_t b = { 0 };
    int rc = -1;
    const char *why = "out of memory";
    if (!kind || !tgt || !bik || !pin) goto done;
    uint32_t u32 = 0;
    size_t an = ff;   /* first type / constant / variable declaration = end of the annotation section */
    for (size_t w = 5; w < ff; w += in[w] >> 16) {
        const uint32_t op = in[w] & 0xffffu, wc = in[w] >> 16;
        if (wc < 2u) continue;
        const uint32_t id = in[w + 1];
        if (an == ff && ((op >= 19u && op <= 39u) || (op >= 41u && op <= 52u) || op == 59u)) an = w;
        if (op == OP_TYPE_INT && wc == 4u && id < bound && in[w + 2] == 32u) { kind[id] = in[w + 3] ? 3u : 2u; if (in[w + 3] == 0u && !u32) u32 = id; }
        else if (op == OP_TYPE_POINTER && wc == 4u && id < bound) pin[id] = in[w + 2] == 1u ? in[w + 3] : 0u;   /* Input pointers only */
        else if (op == 71u && wc >= 4u && id < bound && in[w + 2] == 11u) { const uint32_t v = in[w + 3]; bik[id] = v == 43u ? 1u : v == 4425u ? 2u : v == 4424u ? 3u : 0u; }
        else if (op == OP_VARIABLE && wc >= 4u && in[w + 3] == 9u) { why = "the module already has a PushConstant variable"; goto done; }
    }
    uint32_t found = 0;
    for (size_t w = 5; w < ff; w += in[w] >> 16) {
        const uint32_t wc = in[w] >> 16;
        if ((in[w] & 0xffffu) != OP_VARIABLE || wc < 4u || in[w + 3] != 1u) continue;
        const uint32_t id = in[w + 2], pt = in[w + 1];
        if (id >= bound || pt >= bound || !bik[id]) continue;
        const uint32_t ty = pin[pt];
        if (!ty || ty >= bound || (kind[ty] != 2u && kind[ty] != 3u)) { why = "a built-in variable is not a 32-bit integer"; goto done; }
        tgt[id] = bik[id], found |= 1u << bik[id];
    }
    unsigned nload = 0;
    for (size_t w = 5; w < words; w += in[w] >> 16) {
        const uint32_t op = in[w] & 0xffffu, wc = in[w] >> 16;
        if (w < ff) {
            if (op == 52u) for (uint32_t k = 3u; k < wc; k++) if (in[w + k] < bound && tgt[in[w + k]]) { why = "used by OpSpecConstantOp"; goto done; }
            continue;
        }
        if (op == 61u && wc >= 4u && in[w + 3] < bound && tgt[in[w + 3]]) {
            if (in[w + 1] >= bound || (kind[in[w + 1]] != 2u && kind[in[w + 1]] != 3u)) { why = "OpLoad result type is not a 32-bit integer"; goto done; }
            if (wc > 16u) { why = "OpLoad with too many memory operands"; goto done; }
            nload++;
            continue;
        }
        if (op == 5u || op == 6u || op == 71u || op == 72u) continue;
        for (uint32_t k = 1u; k < wc; k++) if (operand_is_id(op, k) && in[w + k] < bound && tgt[in[w + k]]) { why = "built-in used by something other than OpLoad"; goto done; }
    }
    if (!nload) { rc = 0; why = NULL; if (info && cap) snprintf(info, cap, "no OpLoad of InstanceIndex / BaseInstance / BaseVertex"); goto done; }
    uint32_t next = bound;
    const int add_u32 = !u32;
    if (add_u32) u32 = next++;
    const uint32_t pU = next++, S = next++, pS = next++, V = next++, C[3] = { next, next + 1u, next + 2u };
    next += 3u;
    const int v14 = in[1] >= 0x00010400u;
    if (wput(&b, in, 5) < 0) goto done;
    for (size_t w = 5; w < an; w += in[w] >> 16) {
        const uint32_t op = in[w] & 0xffffu, wc = in[w] >> 16;
        if (op == 15u && v14) {   /* OpEntryPoint: SPIR-V 1.4 lists every global variable of the entry point's call tree in the interface */
            uint32_t h = (wc + 1u) << 16 | 15u;
            if (wput(&b, &h, 1) < 0 || wput(&b, in + w + 1, wc - 1u) < 0 || wput(&b, &V, 1) < 0) goto done;
        } else if (wput(&b, in + w, wc) < 0) goto done;
    }
    {   /* annotations of the block */
        const uint32_t dec[] = { 3u << 16 | 71u, S, 2u /* Block */, 5u << 16 | 72u, S, 0u, 35u /* Offset */, 0u, 5u << 16 | 72u, S, 1u, 35u, 4u, 5u << 16 | 72u, S, 2u, 35u, 8u };
        if (wput(&b, dec, sizeof dec / 4u) < 0) goto done;
    }
    for (size_t w = an; w < ff; w += in[w] >> 16) {
        const uint32_t op = in[w] & 0xffffu, wc = in[w] >> 16;
        (void)op;
        if (wput(&b, in + w, wc) < 0) goto done;
    }
    {   /* new declarations */
        if (add_u32) { const uint32_t t[] = { 4u << 16 | OP_TYPE_INT, u32, 32u, 0u }; if (wput(&b, t, 4) < 0) goto done; }
        const uint32_t t1[] = { 4u << 16 | OP_TYPE_POINTER, pU, 9u /* PushConstant */, u32 };
        const uint32_t t2[] = { 5u << 16 | OP_TYPE_STRUCT, S, u32, u32, u32 };
        const uint32_t t3[] = { 4u << 16 | OP_TYPE_POINTER, pS, 9u, S };
        const uint32_t t4[] = { 4u << 16 | OP_VARIABLE, pS, V, 9u };
        if (wput(&b, t1, 4) < 0 || wput(&b, t2, 5) < 0 || wput(&b, t3, 4) < 0 || wput(&b, t4, 4) < 0) goto done;
        for (uint32_t k = 0; k < 3u; k++) { const uint32_t c[] = { 4u << 16 | 43u /* OpConstant */, u32, C[k], k }; if (wput(&b, c, 4) < 0) goto done; }
    }
    for (size_t w = ff; w < words; w += in[w] >> 16) {
        const uint32_t op = in[w] & 0xffffu, wc = in[w] >> 16;
        if (op == 61u && wc >= 4u && in[w + 3] < bound && tgt[in[w + 3]]) {
            const uint32_t k = (uint32_t)tgt[in[w + 3]] - 1u, resty = in[w + 1], rid = in[w + 2];
            const int sg = kind[resty] == 3u, ii = k == 0u;
            const uint32_t ac = next++, pcv = (!sg && !ii) ? rid : next++, pcs = sg ? ((!ii) ? rid : next++) : pcv, tmp = ii ? next++ : 0u;
            const uint32_t a[] = { 5u << 16 | 65u /* OpAccessChain */, pU, ac, V, C[k] }, l[] = { 4u << 16 | 61u, u32, pcv, ac }, bc[] = { 4u << 16 | 124u /* OpBitcast */, resty, pcs, pcv };
            if (wput(&b, a, 5) < 0 || wput(&b, l, 4) < 0) goto done;
            if (sg && wput(&b, bc, 4) < 0) goto done;
            if (ii) {
                uint32_t ld[16]; memcpy(ld, in + w, wc * 4u); ld[2] = tmp;
                const uint32_t add[] = { 5u << 16 | 128u /* OpIAdd */, resty, rid, tmp, pcs };
                if (wput(&b, ld, wc) < 0 || wput(&b, add, 5) < 0) goto done;
            }
        } else if (wput(&b, in + w, wc) < 0) goto done;
    }
    b.w[3] = next;
    *out = b.w, *out_words = b.n; b.w = NULL;
    if (info && cap) snprintf(info, cap, "%u OpLoad of InstanceIndex / BaseInstance / BaseVertex read from a push constant block (built-ins present: 0x%x, %u new ids)", nload, found, (unsigned)(next - bound));
    rc = (int)nload; why = NULL;
done:
    if (rc < 0 && info && cap && why) snprintf(info, cap, "instance / base push-constant rewrite does not apply: %s", why);
    free(kind); free(tgt); free(bik); free(pin); free(b.w);
    return rc;
}
