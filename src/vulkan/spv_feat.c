/* libapplegfx-vulkan — compact structural summary of one SPIR-V module (see spv_feat.h). SPDX-License-Identifier: MIT */
#include "vulkan/spv_feat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OP_EXTENSION = 10, OP_EXT_INST = 12, OP_ENTRY_POINT = 15, OP_CAPABILITY = 17, OP_UNDEF = 1, OP_FUNCTION_CALL = 57, OP_VARIABLE = 59, OP_LOAD = 61,
       OP_ACCESS_CHAIN = 65, OP_IN_BOUNDS_ACCESS_CHAIN = 66, OP_PTR_ACCESS_CHAIN = 67, OP_IN_BOUNDS_PTR_ACCESS_CHAIN = 70, OP_DECORATE = 71,
       OP_COPY_OBJECT = 83, OP_FUNCTION = 54, OP_FUNCTION_PARAMETER = 55, OP_LABEL = 248, OP_PHI = 245, OP_SELECT = 169, OP_LOOP_MERGE = 246, OP_SELECTION_MERGE = 247,
       OP_SWITCH = 251, OP_F_CONVERT = 115, OP_QUANTIZE_F16 = 116, OP_IMAGE_READ = 98, OP_IMAGE_WRITE = 99,
       DEC_BUILTIN = 11, DEC_LOCATION = 30, SC_INPUT = 1, SC_OUTPUT = 3 };

void lagfx_spv_feat_scan(const void *spv, size_t bytes, struct lagfx_spv_feat *o) {
    memset(o, 0, sizeof *o);
    if (!spv || bytes < 20u || (bytes & 3u)) return;
    const uint32_t *w = (const uint32_t *)spv;
    const size_t n = bytes / 4u;
    if (w[0] != 0x07230203u) return;
    o->valid = 1; o->version = w[1]; o->bound = w[3]; o->words = (uint32_t)n;
    if (w[3] < 2u || w[3] > 0x1fffffffu) { o->valid = 0; return; }
    const uint32_t bound = w[3];
    uint8_t *kind = (uint8_t *)calloc(bound, 1);   /* 1 = Location input variable, 2 = BuiltIn-decorated, 4 = read */
    if (!kind) { o->valid = 0; return; }
    int in_fn = 0;
    /* pass 1: decorations (they precede the variables in a valid module, but a second pass keeps this independent of order) */
    uint8_t *has_loc = (uint8_t *)calloc(bound, 1), *has_bi = (uint8_t *)calloc(bound, 1);
    uint32_t *loc_no = (uint32_t *)calloc(bound, sizeof(uint32_t));   /* the Location NUMBER of each Location input (logging only) */
    if (!has_loc || !has_bi || !loc_no) { free(kind); free(has_loc); free(has_bi); free(loc_no); o->valid = 0; return; }
    for (size_t i = 5; i < n; ) {
        const uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        if (!wc || i + wc > n) break;
        if (op == OP_DECORATE && wc >= 3u && w[i + 1] < bound) { if (w[i + 2] == DEC_LOCATION) { has_loc[w[i + 1]] = 1u; if (wc >= 4u) loc_no[w[i + 1]] = w[i + 3]; } else if (w[i + 2] == DEC_BUILTIN) has_bi[w[i + 1]] = 1u; }
        i += wc;
    }
    for (size_t i = 5; i < n; ) {
        const uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        if (!wc || i + wc > n) { o->bad++; break; }
        o->instrs++;
        switch (op) {
        case OP_CAPABILITY: o->cap_total++; if (o->ncap < LAGFX_SPV_FEAT_MAXCAP && wc >= 2u) o->caps[o->ncap++] = w[i + 1]; break;
        case OP_EXTENSION: o->extensions++; break;
        case OP_ENTRY_POINT:
            if (!o->entry_points++ && wc >= 4u) {   /* execution model, id, name (NUL terminated literal string), interface ids */
                size_t k = i + 3u; int done = 0;
                while (k < i + wc && !done) { const uint32_t v = w[k++]; if (!(v & 0xffu) || !(v & 0xff00u) || !(v & 0xff0000u) || !(v & 0xff000000u)) done = 1; }
                o->entry_iface = (uint32_t)(i + wc - k);
            }
            break;
        case OP_FUNCTION: o->functions++; in_fn = 1; break;
        case OP_FUNCTION_PARAMETER: o->func_params++; break;
        case OP_LABEL: o->blocks++; break;
        case OP_FUNCTION_CALL: o->calls++; if (in_fn) for (uint32_t a = 4; a < wc; a++) if (w[i + a] < bound && (kind[w[i + a]] & 1u)) kind[w[i + a]] |= 4u; break;
        case OP_LOOP_MERGE: o->loops++; break;
        case OP_SELECTION_MERGE: o->selection_merges++; break;
        case OP_SWITCH: o->switches++; break;
        case OP_PHI: o->phis++; break;
        case OP_SELECT: o->selects++; break;
        case OP_UNDEF: o->undefs++; break;
        case OP_EXT_INST: o->ext_inst++; break;
        case OP_F_CONVERT: o->fconvert++; break;
        case OP_QUANTIZE_F16: o->quantize_f16++; break;
        case OP_ACCESS_CHAIN: case OP_IN_BOUNDS_ACCESS_CHAIN: o->access_chains++; goto base_read;
        case OP_PTR_ACCESS_CHAIN: case OP_IN_BOUNDS_PTR_ACCESS_CHAIN: o->ptr_access_chains++; goto base_read;
        case OP_LOAD: case OP_COPY_OBJECT:
        base_read:
            if (in_fn && wc >= 4u && w[i + 3] < bound && (kind[w[i + 3]] & 1u)) kind[w[i + 3]] |= 4u;
            break;
        case OP_IMAGE_READ: case OP_IMAGE_WRITE: o->image_read_write++; break;
        case OP_VARIABLE:
            if (!in_fn && wc >= 4u && w[i + 2] < bound) {
                const uint32_t id = w[i + 2], sc = w[i + 3];
                if (sc == SC_INPUT) { if (has_bi[id]) o->in_builtin_vars++; else if (has_loc[id]) { kind[id] |= 1u; o->in_loc_vars++; } }
                else if (sc == SC_OUTPUT) o->out_vars++;
            }
            break;
        default:
            if (op >= 87u && op <= 94u) o->image_sample++;                      /* OpImageSample{Implicit,Explicit}Lod, Dref..., Proj... */
            else if (op == 95u || op == 96u || op == 97u) o->image_fetch_gather++;
            else if (op >= 103u && op <= 107u) o->image_query++;                /* OpImageQuerySizeLod .. OpImageQuerySamples (103..107) */
            break;
        }
        i += wc;
    }
    for (uint32_t id = 1; id < bound; id++) {
        if (!(kind[id] & 1u)) continue;
        if (o->n_in_loc < LAGFX_SPV_FEAT_MAXLOC) o->in_loc_no[o->n_in_loc++] = loc_no[id];
        if (!(kind[id] & 4u)) { o->in_loc_unread++; if (o->n_unread_loc < LAGFX_SPV_FEAT_MAXLOC) o->unread_loc_no[o->n_unread_loc++] = loc_no[id]; }
    }
    free(kind); free(has_loc); free(has_bi); free(loc_no);
}

size_t lagfx_spv_feat_format(const struct lagfx_spv_feat *f, char *buf, size_t cap) {
    if (!buf || !cap) return 0;
    buf[0] = 0;
    if (!f->valid) return (size_t)snprintf(buf, cap, "invalid");
    char cl[160]; size_t cn = 0; cl[0] = 0;
    for (uint32_t c = 0; c < f->ncap && cn + 8u < sizeof cl; c++) cn += (size_t)snprintf(cl + cn, sizeof cl - cn, "%s%u", c ? "," : "", f->caps[c]);
    char ll[96], ul[96]; size_t a = 0, b = 0; ll[0] = ul[0] = 0;
    for (uint32_t k = 0; k < f->n_in_loc && a + 8u < sizeof ll; k++) a += (size_t)snprintf(ll + a, sizeof ll - a, "%s%u", k ? "," : "", f->in_loc_no[k]);
    for (uint32_t k = 0; k < f->n_unread_loc && b + 8u < sizeof ul; k++) b += (size_t)snprintf(ul + b, sizeof ul - b, "%s%u", k ? "," : "", f->unread_loc_no[k]);
    return (size_t)snprintf(buf, cap, "spv=%u.%u instrs=%u functions=%u blocks=%u calls=%u fparams=%u loops=%u switch=%u phi=%u select=%u undef=%u chain=%u ptrchain=%u fconvert=%u qf16=%u extinst=%u "
                            "img_sample=%u img_fetch=%u img_rw=%u img_query=%u entry_iface=%u in_loc=%u in_loc_unread=%u in_builtin=%u out=%u ext=%u caps=[%s%s] in_locs=[%s] unread_locs=[%s]%s",
                            (f->version >> 16) & 0xffu, (f->version >> 8) & 0xffu, f->instrs, f->functions, f->blocks, f->calls, f->func_params, f->loops, f->switches, f->phis, f->selects,
                            f->undefs, f->access_chains, f->ptr_access_chains, f->fconvert, f->quantize_f16, f->ext_inst, f->image_sample, f->image_fetch_gather, f->image_read_write,
                            f->image_query, f->entry_iface, f->in_loc_vars, f->in_loc_unread, f->in_builtin_vars, f->out_vars, f->extensions, cl, f->cap_total > f->ncap ? ",..." : "", ll, ul,
                            f->bad ? " TRUNCATED" : "");
}
