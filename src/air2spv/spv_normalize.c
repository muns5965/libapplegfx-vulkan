/* SPDX-License-Identifier: MIT */
/* libapplegfx-vulkan — see spv_normalize.h. Pure C, no dependencies. */
#include "spv_normalize.h"

#include <stdlib.h>
#include <string.h>

#define OPC(w) ((w) & 0xffffu)
#define WCN(w) ((w) >> 16)
enum { T_INT = 21, T_FLOAT = 22, T_VEC = 23, O_COPY = 83, O_BITCAST = 124, O_UCONV = 113, O_SCONV = 114, O_FCONV = 115 };

/* 2 = result type at word 1 and result id at word 2 (the only shape the type tracking needs); 0 / 1 = no typed result */
static int typed_result(uint32_t op) {
    switch (op) {
    case 0: case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 10: case 11: case 14: case 15: case 16: case 17: case 39: case 56: case 62: case 63: case 64: case 71: case 72: case 73: case 74:
    case 99: case 218: case 219: case 220: case 221: case 224: case 225: case 228: case 246: case 247: case 248: case 249: case 250: case 251: case 252: case 253: case 254: case 255: case 256:
    case 317: case 330: case 332: case 4416: case 5380: case 5632: case 5633: return 0;
    default: return !(op >= 19 && op <= 38);
    }
}

int lagfx_spv_normalize(uint8_t *spv, size_t bytes, lagfx_spv_normalize_stats_t *st) {
    if (st) memset(st, 0, sizeof *st);
    if (!spv || bytes < 20u || (bytes & 3u) || getenv("LAGFX_NO_SPV_NORMALIZE")) return 0;
    uint32_t *w = (uint32_t *)(void *)spv;   /* the module comes from malloc: word aligned */
    const size_t n = bytes / 4u;
    if (w[0] != 0x07230203u || w[3] == 0u || w[3] > 0x3fffffffu) return 0;
    const uint32_t bound = w[3];
    uint32_t *tyof = calloc((size_t)bound + 1u, 4), *tkind = calloc((size_t)bound + 1u, 4), *tw = calloc((size_t)bound + 1u, 4), *tn = calloc((size_t)bound + 1u, 4), *tel = calloc((size_t)bound + 1u, 4);
    if (!tyof || !tkind || !tw || !tn || !tel) { free(tyof); free(tkind); free(tw); free(tn); free(tel); return 0; }
    int rc = 0;
    for (size_t i = 5; i < n;) {   /* pass 1: type table + the type of every typed result id (a module that does not walk cleanly is left alone) */
        uint32_t wc = WCN(w[i]), op = OPC(w[i]);
        if (!wc || i + wc > n) goto done;
        if (op == T_INT && wc >= 4 && w[i + 1] < bound) { tkind[w[i + 1]] = T_INT; tw[w[i + 1]] = w[i + 2]; tn[w[i + 1]] = 1; tel[w[i + 1]] = w[i + 1]; }
        else if (op == T_FLOAT && wc >= 3 && w[i + 1] < bound) { tkind[w[i + 1]] = T_FLOAT; tw[w[i + 1]] = w[i + 2]; tn[w[i + 1]] = 1; tel[w[i + 1]] = w[i + 1]; }
        else if (op == T_VEC && wc >= 4 && w[i + 1] < bound && w[i + 2] < bound && tkind[w[i + 2]]) { tkind[w[i + 1]] = T_VEC; tel[w[i + 1]] = w[i + 2]; tn[w[i + 1]] = w[i + 3]; tw[w[i + 1]] = tw[w[i + 2]]; }
        else if (typed_result(op) && wc >= 3 && w[i + 2] < bound && w[i + 1] < bound) tyof[w[i + 2]] = w[i + 1];
        i += wc;
    }
    for (size_t i = 5; i < n;) {   /* pass 2: the rewrites */
        uint32_t wc = WCN(w[i]), op = OPC(w[i]);
        if ((op == O_UCONV || op == O_SCONV || op == O_FCONV) && wc == 4 && w[i + 1] < bound && w[i + 3] < bound) {
            const uint32_t rt = w[i + 1], st_ = tyof[w[i + 3]];
            if (st_ && tkind[rt] && tkind[st_]) {
                const uint32_t re = tel[rt], se = tel[st_];
                const int is_int = op != O_FCONV;
                if (is_int && tkind[re] != T_INT) { i += wc; continue; }
                if (!is_int && tkind[re] != T_FLOAT) { i += wc; continue; }
                if (rt == st_) {   /* N1 / N3: identity */
                    w[i] = O_COPY | (4u << 16), rc = 1;
                    if (is_int) { if (st) st->same_type_int++; } else if (st) st->same_type_float++;
                } else if (is_int && tkind[se] == T_INT && tn[rt] == tn[st_] && tw[re] == tw[se] && tkind[rt] == tkind[st_]) {   /* N2: same shape, same width, other signedness */
                    w[i] = O_BITCAST | (4u << 16), rc = 1;
                    if (st) st->same_width_int++;
                }
            }
        }
        i += wc;
    }
done:
    free(tyof); free(tkind); free(tw); free(tn); free(tel);
    return rc;
}
