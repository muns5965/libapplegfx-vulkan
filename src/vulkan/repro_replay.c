/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — pipeline repro: REAL draw inputs restored from a Render Replay capture (host memory only). See repro_replay.h.
 */
#include "repro_replay.h"

#ifdef LAGFX_HAVE_VULKAN

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIM_BYTES (64ull << 20)   /* what one restored vertex / index / buffer may need */
#define LIM_DIM 4096u

uint32_t lagfx_replay_fmt_bpp(uint32_t f) {
    switch (f) {
    case 9: case 14: return 1;                      /* R8_UNORM, R8_UINT */
    case 16: case 21: case 70: case 76: return 2;   /* R8G8_UNORM, R8G8_UINT, R16_UNORM, R16_SFLOAT */
    case 37: case 38: case 43: case 44: case 50: case 64: case 77: case 83: case 100: return 4;   /* RGBA8_UNORM/SNORM/SRGB, BGRA8_UNORM/SRGB, A2B10G10R10, RG16_UNORM, RG16_SFLOAT, R32_SFLOAT */
    case 91: case 97: return 8;                     /* RGBA16_UNORM, RGBA16_SFLOAT */
    case 109: return 16;                            /* RGBA32_SFLOAT */
    default: return 0;
    }
}

bool lagfx_replay_dir_has_capture(const char *dir) {
    if (!dir || !dir[0]) return false;
    char p[600];
    snprintf(p, sizeof p, "%s/index.txt", dir);
    FILE *f = fopen(p, "r");
    if (!f) return false;
    char l[512];
    bool has = false;
    while (!has && fgets(l, sizeof l, f)) has = !strncmp(l, "cap_header", 10);
    fclose(f);
    return has;
}

void lagfx_replay_free(lagfx_replay_t *r) {
    if (!r) return;
    for (uint32_t i = 0; i < r->nbind; i++) free(r->bind[i].data);
    for (uint32_t i = 0; i < r->natt; i++) free(r->att[i].data);
    free(r->bind), free(r->vtx), free(r->idx);
    for (uint32_t j = 1; j < r->nvs && j < LAGFX_VTX_MAX_BINDINGS; j++) free(r->vs[j].p);
    lagfx_cap_free(r->cap);
    memset(r, 0, sizeof *r);
}

const lagfx_replay_bind_t *lagfx_replay_find_bind(const lagfx_replay_t *r, uint32_t binding) {
    if (!r || !r->ok) return NULL;
    for (uint32_t i = 0; i < r->nbind; i++) if (r->bind[i].binding == binding) return &r->bind[i];
    return NULL;
}

const lagfx_replay_att_t *lagfx_replay_find_att(const lagfx_replay_t *r, uint32_t slot) {
    if (!r || !r->ok) return NULL;
    for (uint32_t i = 0; i < r->natt; i++) if (r->att[i].slot == slot) return &r->att[i];
    return NULL;
}

static bool blob_equals(const lagfx_cap_t *c, uint32_t id, const uint8_t *want, size_t n) {
    size_t len = 0;
    uint8_t *p = id ? lagfx_cap_read_blob(c, id, &len) : NULL;
    bool same = p && len == n && !memcmp(p, want, n);
    free(p);
    return same;
}

/* Copies bytes [from, from+want) of an object whose blob holds [woff, woff+n): the result is zero-filled where the window does not reach; *present = how many bytes were really there. */
static uint8_t *window_copy(const uint8_t *blob, size_t n, uint64_t woff, uint64_t from, uint64_t want, uint64_t *present) {
    uint8_t *o = calloc(1, want ? (size_t)want : 1u);
    *present = 0;
    if (!o || !blob) return o;
    const uint64_t wend = woff + n;
    if (from >= woff && from < wend) {
        uint64_t take = wend - from < want ? wend - from : want;
        memcpy(o, blob + (from - woff), (size_t)take);
        *present = take;
    } else if (from < woff && from + want > woff) {   /* the window starts inside the wanted range: the head is unknown, the rest is present */
        uint64_t skip = woff - from, take = want - skip < n ? want - skip : n;
        memcpy(o + skip, blob, (size_t)take);
        *present = take;
    }
    return o;
}

static void why_set(lagfx_replay_t *r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void why_set(lagfx_replay_t *r, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->why, sizeof r->why, fmt, ap);
    va_end(ap);
}

/* Restores the texels of a snapshot into o->data / len / vkfmt / w / h / bpp / nmip / mip_*: level 0 of a plain 2D image, plus every mip level when want_mips and the snapshot is layout=mirror with a
 * complete miptab. Levels are packed tightly (w*h*bpp each), level 0 first. false + why when anything is missing (the object is then not REAL). */
static bool restore_img(const lagfx_cap_t *c, const lagfx_cap_img_t *im, bool want_mips, lagfx_replay_bind_t *o, char *why, size_t wn) {
    if (!im || !im->blob) { snprintf(why, wn, "no texture snapshot"); return false; }
    if (im->layers > 1 || im->d > 1) { snprintf(why, wn, "%u layers / depth %u: only a plain 2D texture (with mips) is restored", im->layers, im->d); return false; }
    if (im->mips > 1 && !want_mips) { snprintf(why, wn, "%u mips: only level 0 is restored here", im->mips); return false; }
    if (im->block_h > 1) { snprintf(why, wn, "block-compressed format"); return false; }
    uint32_t bpp = lagfx_replay_fmt_bpp(im->vkfmt);
    if (!bpp || bpp != im->bpp) { snprintf(why, wn, "VkFormat %u (bpp %u) not restored", im->vkfmt, im->bpp); return false; }
    if (!im->w || !im->h || im->w > LIM_DIM || im->h > LIM_DIM) { snprintf(why, wn, "size %ux%u", im->w, im->h); return false; }
    uint32_t nl = 1;
    if (im->mips > 1) {
        if (!im->mirror || im->nmip_tab < im->mips || im->mips > 16) { snprintf(why, wn, "%u mips but the snapshot holds level 0 only (layout=tight / no miptab)", im->mips); return false; }
        nl = im->mips;
    }
    uint32_t lw[16], lh[16];
    size_t total = 0;
    for (uint32_t l = 0; l < nl; l++) {
        lw[l] = l ? (im->mip[l].w ? im->mip[l].w : 1u) : im->w, lh[l] = l ? (im->mip[l].h ? im->mip[l].h : 1u) : im->h;
        uint32_t ew = im->w >> l ? im->w >> l : 1u, eh = im->h >> l ? im->h >> l : 1u;
        if (lw[l] != ew || lh[l] != eh) { snprintf(why, wn, "mip %u is %ux%u, a Vulkan chain needs %ux%u", l, lw[l], lh[l], ew, eh); return false; }
        total += (size_t)lw[l] * lh[l] * bpp;
    }
    if (total > LIM_BYTES) { snprintf(why, wn, "texture needs %zu bytes", total); return false; }
    size_t n = 0;
    uint8_t *blob = lagfx_cap_read_blob(c, im->blob, &n);
    o->data = calloc(1, total);
    o->len = total, o->vkfmt = im->vkfmt, o->w = im->w, o->h = im->h, o->bpp = bpp, o->nmip = nl;
    bool full = blob && o->data;
    size_t acc = 0;
    for (uint32_t l = 0; l < nl; l++) {
        const size_t rowb = (size_t)lw[l] * bpp;
        o->mip_off[l] = acc, o->mip_w[l] = lw[l], o->mip_h[l] = lh[l];
        for (uint32_t y = 0; full && y < lh[l]; y++) {
            uint64_t off = im->mirror ? im->tex_base + im->mip[l].off + (uint64_t)y * im->mip[l].row : (uint64_t)y * rowb;
            if (im->mirror && im->mip[l].row < rowb) { full = false; break; }
            if (off + rowb <= n) memcpy(o->data + acc + (size_t)y * rowb, blob + off, rowb);
            else full = false;
        }
        acc += rowb * lh[l];
    }
    free(blob);
    if (!full) { snprintf(why, wn, "snapshot does not cover every row (cut by the capture cap)"); return false; }
    return true;
}

static void load_bind(const lagfx_cap_t *c, const lagfx_cap_bind_t *bd, lagfx_replay_bind_t *o) {
    memset(o, 0, sizeof *o);
    o->binding = bd->binding, o->stage = !strcmp(bd->stage, "fs") ? 1u : 0u;
    if (!strcmp(bd->kind, "buffer")) {
        o->kind = LAGFX_RB_BUFFER;
        const lagfx_cap_buf_t *bf = lagfx_cap_find_buf(c, bd->buf);
        if (!bf || !bf->blob) { snprintf(o->why, sizeof o->why, "no buffer snapshot"); return; }
        if (!bd->range || bd->range > LIM_BYTES) { snprintf(o->why, sizeof o->why, "bound range %llu", (unsigned long long)bd->range); return; }
        size_t n = 0;
        uint8_t *blob = lagfx_cap_read_blob(c, bf->blob, &n);
        uint64_t present = 0;
        o->data = window_copy(blob, n, bf->off, bd->off, bd->range, &present);
        o->len = (size_t)bd->range;
        free(blob);
        if (present < bd->range) snprintf(o->why, sizeof o->why, "snapshot covers %llu of %llu bytes (cut by the capture cap)", (unsigned long long)present, (unsigned long long)bd->range);
        else o->ok = true;
    } else if (!strcmp(bd->kind, "image")) {
        o->kind = LAGFX_RB_IMAGE;
        const lagfx_cap_img_t *im = lagfx_cap_find_img(c, bd->img);
        o->ok = restore_img(c, im, true, o, o->why, sizeof o->why);
    } else if (!strcmp(bd->kind, "sampler")) {
        o->kind = LAGFX_RB_SAMPLER;
        const lagfx_cap_samp_t *sp = bd->samp ? lagfx_cap_find_samp(c, bd->samp) : NULL;
        if (!sp) { snprintf(o->why, sizeof o->why, "no sampler bound (idx %d)", (int)bd->idx); return; }
        o->samp = *sp, o->ok = true;
    } else {
        o->kind = LAGFX_RB_OTHER;
        snprintf(o->why, sizeof o->why, "%s: no data in the capture", bd->kind);
    }
}

/* The automatic / explicit draw choice, shared by lagfx_replay_load and the capture list (so the list names exactly the draw the load takes). */
static const lagfx_cap_draw_t *select_draw(const lagfx_cap_t *c, const lagfx_bundle_t *b, int64_t want_draw, uint32_t *pnref, uint32_t *pnspv) {
    const lagfx_cap_draw_t *best = NULL;
    uint32_t nref = 0, nspv = 0;
    const bool by_ref = b->have_exec && b->exec.pipe_ref;
    for (size_t i = 0; i < c->ndraws; i++) {
        const lagfx_cap_draw_t *d = &c->draws[i];
        if (d->skip[0]) continue;
        if (want_draw >= 0) { if ((int64_t)d->n != want_draw) continue; }
        else if (by_ref && d->pipe_ref != b->exec.pipe_ref) continue;
        nref++;
        if (!blob_equals(c, d->vs_spv, b->vs_spv, b->vs_bytes) || !blob_equals(c, d->fs_spv, b->fs_spv, b->fs_bytes)) continue;
        nspv++;
        if (!best) { best = d; continue; }
        if (want_draw >= 0) continue;
        const uint32_t fd = b->have_exec ? b->exec.first_draw : 0u;   /* the first draw of the failed exec: take the first matching draw at or after it */
        const bool cur_ge = best->n >= fd, new_ge = d->n >= fd;
        if ((new_ge && !cur_ge) || (new_ge == cur_ge && d->n < best->n)) best = d;
    }
    *pnref = nref, *pnspv = nspv;
    return best;
}

bool lagfx_replay_load(const char *dir, const lagfx_bundle_t *b, int64_t want_draw, lagfx_replay_t *r) {
    memset(r, 0, sizeof *r);
    const char *err = NULL;
    r->cap = lagfx_cap_load(dir, &err);
    if (!r->cap) { why_set(r, "cannot load the capture %s: %s", dir, err ? err : "?"); return false; }
    const lagfx_cap_t *c = r->cap;
    uint32_t nref = 0, nspv = 0;
    const bool by_ref = b->have_exec && b->exec.pipe_ref;
    const lagfx_cap_draw_t *best = select_draw(c, b, want_draw, &nref, &nspv);
    if (!best) {
        if (!nref) why_set(r, "no executed capture draw %s", want_draw >= 0 ? "with that draw number" : by_ref ? "with the bundle's exec.pipe_ref" : "at all");
        else why_set(r, "%u candidate draw(s) but none has the bundle's exact vertex + fragment SPIR-V (the pipeline differs from the captured one)", nref);
        return false;
    }
    r->draw = *best;
    const lagfx_cap_draw_t *d = &r->draw;
    {   /* the capture's vertex layout (step function / rate / stream count) must be the bundle's pipeline's: a replay never reads a per-instance stream per vertex, nor binds one stream for a layout with several */
        const lagfx_pipeline_desc_t *bd = &b->desc;
        if (d->has_vtx_step && bd->n_vtx_inputs) {
            const uint32_t nb = bd->vtx_nbind >= 2u ? bd->vtx_nbind : 1u, nc = d->n_stream >= 2u ? d->n_stream : 1u;
            bool bad = nb != nc;
            for (uint32_t j = 0; !bad && j < nb && j < LAGFX_VTX_MAX_BINDINGS; j++) {
                const uint32_t bf = lagfx_pdesc_step_func_plus1(bd, j) ? lagfx_pdesc_step_func_plus1(bd, j) - 1u : 1u, brt = lagfx_pdesc_step_rate_plus1(bd, j) ? lagfx_pdesc_step_rate_plus1(bd, j) - 1u : 1u;
                const uint32_t cf = nc >= 2u ? d->stream[j].step_func : d->vtx_step_func, crt = nc >= 2u ? d->stream[j].step_rate : d->vtx_step_rate;
                if (bf != cf || brt != crt) bad = true;
            }
            if (bad) { why_set(r, "draw %u: the capture's vertex layout (%u stream(s), stream 0 step function %u rate %u) is not the bundle pipeline's (%u stream(s), stream 0 step function %u rate %u): not replayed", d->n, nc, d->vtx_step_func, d->vtx_step_rate, nb,
                             lagfx_pdesc_step_func_plus1(bd, 0) ? lagfx_pdesc_step_func_plus1(bd, 0) - 1u : 1u, lagfx_pdesc_step_rate_plus1(bd, 0) ? lagfx_pdesc_step_rate_plus1(bd, 0) - 1u : 1u); return false; }
        }
    }
    const lagfx_cap_pass_t *ps = lagfx_cap_find_pass(c, d->pass);
    if (!ps || !ps->w || !ps->h) { why_set(r, "draw %u: its pass %u has no render area", d->n, d->pass); return false; }
    r->pass_w = ps->w, r->pass_h = ps->h;
    /* index data first: the vertex range depends on the largest index */
    int64_t max_vertex = -1;   /* the highest vertex index the draw reads */
    if (d->indexed) {
        const uint64_t isz = d->index_type ? 4u : 2u;
        r->idx_need = (size_t)(d->count * isz);
        const lagfx_cap_buf_t *ib = lagfx_cap_find_buf(c, d->index_buf);
        if (ib && ib->blob && d->count && d->count * isz <= LIM_BYTES) {
            size_t n = 0;
            uint8_t *blob = lagfx_cap_read_blob(c, ib->blob, &n);
            uint64_t present = 0;
            r->idx = window_copy(blob, n, ib->off, d->index_off + (uint64_t)d->index_start * isz, d->count * isz, &present);
            r->idx_len = (size_t)(d->count * isz);
            r->idx_ok = present == d->count * isz;
            free(blob);
            for (uint64_t k = 0; r->idx_ok && k < d->count; k++) {
                int64_t v = 0;
                if (isz == 2) { uint16_t t; memcpy(&t, r->idx + k * 2, 2); v = t; } else { uint32_t t; memcpy(&t, r->idx + k * 4, 4); v = t; }
                v += d->base_vertex;
                if (v < 0) { r->idx_ok = false; break; }
                if (v > max_vertex) max_vertex = v;
            }
        }
    } else if (d->count) max_vertex = (int64_t)(d->first_vertex + d->count) - 1;
    {   /* vertex data, one window per stream of the bundle's pipeline: a perVertex stream is read up to the highest vertex, a perInstance stream up to element base_instance + (instances - 1) / step rate (Vulkan's formula) */
        const lagfx_pipeline_desc_t *bd = &b->desc;
        const uint32_t ns = bd->n_vtx_inputs ? (bd->vtx_nbind >= 2u ? (bd->vtx_nbind < LAGFX_VTX_MAX_BINDINGS ? bd->vtx_nbind : LAGFX_VTX_MAX_BINDINGS) : 1u) : 1u;
        r->nvs = ns;
        for (uint32_t j = 0; j < ns; j++) {
            const uint32_t sf = lagfx_pdesc_step_func_plus1(bd, j), sr = lagfx_pdesc_step_rate_plus1(bd, j) ? lagfx_pdesc_step_rate_plus1(bd, j) - 1u : 1u;
            uint32_t stride = d->vtx_stride, bufid = d->vtx_buf; uint64_t off = d->vtx_off;
            if (d->n_stream >= 2u && j < d->n_stream) stride = d->stream[j].stride;   /* the capture's own stream table, else stream 0's vtx_stride, else (a capture that does not list the streams) the bundle's */
            else if (j >= 1u) stride = bd->vtx_b_stride[j];
            if (j >= 1u) {   /* the buffer of stream j: the cap_bind line kind=vertex binding=j of this draw */
                bufid = 0, off = 0;
                for (uint32_t q = 0; q < d->nbind && d->first_bind + q < c->nbinds; q++) {
                    const lagfx_cap_bind_t *cb = &c->binds[d->first_bind + q];
                    if (!strcmp(cb->kind, "vertex") && cb->binding == j) { bufid = cb->buf, off = cb->off; break; }
                }
            }
            uint64_t elems = 0;   /* elements the stream is read up to (exclusive) */
            if (sf == 3u) elems = d->base_instance + (d->instances ? (d->instances - 1u) / sr : 0u) + 1u;
            else if (sf == 0u || sf == 2u) elems = max_vertex >= 0 ? (uint64_t)max_vertex + 1u : 0u;
            if (bufid && stride && elems && elems * stride <= LIM_BYTES) {
                r->vs[j].need = (size_t)(elems * stride);
                const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, bufid);
                if (vb && vb->blob) {
                    size_t n = 0;
                    uint8_t *blob = lagfx_cap_read_blob(c, vb->blob, &n);
                    uint64_t present = 0;
                    r->vs[j].p = window_copy(blob, n, vb->off, off, r->vs[j].need, &present);
                    r->vs[j].len = r->vs[j].need;
                    r->vs[j].ok = present == r->vs[j].need;
                    free(blob);
                }
            }
        }
        r->vtx = r->vs[0].p, r->vtx_len = r->vs[0].len, r->vtx_need = r->vs[0].need;
        r->vtx_ok = true;
        for (uint32_t j = 0; j < ns; j++) r->vtx_ok = r->vtx_ok && r->vs[j].ok;
    }
    r->pass = *ps;
    for (size_t i = 0; i < c->natts && r->natt < 4; i++) {
        const lagfx_cap_att_t *ca = &c->atts[i];
        if (ca->pass != d->pass || ca->slot >= 4) continue;
        lagfx_replay_att_t *a = &r->att[r->natt++];
        a->slot = ca->slot, a->load = ca->load, a->vkfmt = ca->vkfmt, a->w = ca->w, a->h = ca->h, a->bpp = ca->bpp;
        memcpy(a->clear, ca->clear, sizeof a->clear);
        if (ca->load == 2u) { a->use_clear = true, a->ok = true; continue; }
        lagfx_replay_bind_t tmp;
        memset(&tmp, 0, sizeof tmp);
        const lagfx_cap_img_t *im = ca->pre ? lagfx_cap_find_img(c, ca->pre) : NULL;
        if (!ca->pre) snprintf(a->why, sizeof a->why, "pre= image not captured (load action %u keeps the old contents)", ca->load);
        else if (im && im->mips > 1) snprintf(a->why, sizeof a->why, "pre image has %u mips", im->mips);
        else if (restore_img(c, im, false, &tmp, a->why, sizeof a->why)) {
            if (tmp.w != ca->w || tmp.h != ca->h || tmp.vkfmt != ca->vkfmt) snprintf(a->why, sizeof a->why, "pre image %ux%u fmt %u differs from the attachment %ux%u fmt %u", tmp.w, tmp.h, tmp.vkfmt, ca->w, ca->h, ca->vkfmt);
            else { a->data = tmp.data, a->len = tmp.len, a->ok = true; tmp.data = NULL; }
        }
        free(tmp.data);
    }
    for (size_t i = 0; i < c->ndraws; i++) {
        const lagfx_cap_draw_t *e = &c->draws[i];
        if (!e->skip[0] && e->pass == d->pass && e->seq < d->seq) r->earlier_draws++;
    }
    r->bind = calloc(d->nbind ? d->nbind : 1u, sizeof *r->bind);
    if (!r->bind) { why_set(r, "out of memory"); return false; }
    for (uint32_t i = 0; i < d->nbind && d->first_bind + i < c->nbinds; i++) {
        if (!strcmp(c->binds[d->first_bind + i].kind, "vertex")) continue;   /* a vertex stream (restored above), not a descriptor binding */
        load_bind(c, &c->binds[d->first_bind + i], &r->bind[r->nbind++]);
    }
    r->ok = true;
    why_set(r, "capture draw n=%u (pass %u, pipe_ref %u, %llu %s, %llu instance(s)) from %s%s", d->n, d->pass, d->pipe_ref, (unsigned long long)d->count, d->indexed ? "indices" : "vertices",
            (unsigned long long)d->instances, dir, nspv > 1 ? "; several draws use this pipeline, the first at/after exec.first_draw was taken (--capture-draw N selects another)" : "");
    return true;
}

/* ---- capture draw list (pipeline-repro --list-capture-draws): no Vulkan object is created ---- */
typedef struct { uint32_t vs, fs; bool same; } pair_cache_t;

static bool pair_same(const lagfx_cap_t *c, const lagfx_bundle_t *b, const lagfx_cap_draw_t *d, pair_cache_t **pc, size_t *n, size_t *cap) {
    for (size_t i = 0; i < *n; i++) if ((*pc)[i].vs == d->vs_spv && (*pc)[i].fs == d->fs_spv) return (*pc)[i].same;
    bool same = blob_equals(c, d->vs_spv, b->vs_spv, b->vs_bytes) && blob_equals(c, d->fs_spv, b->fs_spv, b->fs_bytes);
    if (*n == *cap) {
        size_t nc = *cap ? *cap * 2 : 16;
        pair_cache_t *t = realloc(*pc, nc * sizeof **pc);
        if (!t) return same;
        *pc = t, *cap = nc;
    }
    (*pc)[*n] = (pair_cache_t){ d->vs_spv, d->fs_spv, same };
    (*n)++;
    return same;
}

/* true when the module declares an input attachment (OpDecorate ... InputAttachmentIndex = decoration 43): framebuffer fetch */
static bool spv_has_input_att(const uint8_t *p, size_t n) {
    if (!p || n < 20 || (n & 3u)) return false;
    for (size_t w = 5; w < n / 4;) {
        uint32_t h, op, wc;
        memcpy(&h, p + w * 4, 4);
        op = h & 0xffffu, wc = h >> 16;
        if (!wc || w + wc > n / 4) return false;
        if (op == 71 && wc >= 3) { uint32_t dec; memcpy(&dec, p + (w + 2) * 4, 4); if (dec == 43) return true; }   /* OpDecorate target decoration */
        w += wc;
    }
    return false;
}

bool lagfx_replay_list_draws(const char *dir, const lagfx_bundle_t *b, lagfx_replay_emit_fn emit, void *user) {
    char l[800], autos[24];
    const char *err = NULL;
    lagfx_cap_t *c = lagfx_cap_load(dir, &err);
    if (!c) { snprintf(l, sizeof l, "CAPLIST: error=cannot-load capture=%s why=%s", dir, err ? err : "?"); emit(user, l); return false; }
    const bool by_ref = b->have_exec && b->exec.pipe_ref;
    const bool fetch_spv = spv_has_input_att(b->fs_spv, b->fs_bytes), fetch_exec = b->have_exec && b->exec.fetch;
    pair_cache_t *pc = NULL;
    size_t npc = 0, cpc = 0;
    uint32_t nexec = 0, nskip = 0, nmatch = 0, nsame_ref = 0, nref_other = 0;
    for (size_t i = 0; i < c->ndraws; i++) {
        const lagfx_cap_draw_t *d = &c->draws[i];
        if (d->skip[0]) { nskip++; continue; }
        nexec++;
        const bool same = pair_same(c, b, d, &pc, &npc, &cpc);
        if (same) nmatch++;
        if (by_ref && d->pipe_ref == b->exec.pipe_ref) { nsame_ref++; if (!same) nref_other++; }
    }
    uint32_t nref = 0, nspv = 0;
    const lagfx_cap_draw_t *best = select_draw(c, b, -1, &nref, &nspv);
    if (best) snprintf(autos, sizeof autos, "%u", best->n); else snprintf(autos, sizeof autos, "none");
    snprintf(l, sizeof l, "CAPLIST: capture=%s draws=%u executed=%u skipped=%u vs_fn=%s fs_fn=%s pipe_ref=%u first_draw=%u spirv_match=%u same_ref=%u same_ref_other_spirv=%u fetch_bundle=%d fetch_spirv=%d auto=%s",
             dir, (unsigned)c->ndraws, nexec, nskip, b->vs_fn[0] ? b->vs_fn : "-", b->fs_fn[0] ? b->fs_fn : "-", by_ref ? b->exec.pipe_ref : 0u, b->have_exec ? b->exec.first_draw : 0u, nmatch, nsame_ref, nref_other, b->have_exec ? (int)fetch_exec : -1, (int)fetch_spv, autos);
    emit(user, l);
    uint32_t shown = 0, more = 0;
    for (size_t i = 0; i < c->ndraws; i++) {
        const lagfx_cap_draw_t *d = &c->draws[i];
        if (d->skip[0] || !pair_same(c, b, d, &pc, &npc, &cpc)) continue;
        if (shown >= LAGFX_REPLAY_LIST_MAX) { more++; continue; }
        const lagfx_cap_pass_t *ps = lagfx_cap_find_pass(c, d->pass);
        bool fetch = fetch_spv || fetch_exec;
        for (uint32_t k = 0; !fetch && k < d->nbind && d->first_bind + k < c->nbinds; k++) fetch = !strcmp(c->binds[d->first_bind + k].kind, "input");
        snprintf(l, sizeof l, "CAPDRAW n=%u pass=%u pipe_ref=%u target=%ux%u count=%llu instances=%llu match=SPIRV fetch=%d ref=%d vs_fn=%s fs_fn=%s", d->n, d->pass, d->pipe_ref, ps ? ps->w : 0u, ps ? ps->h : 0u,
                 (unsigned long long)d->count, (unsigned long long)d->instances, (int)fetch, by_ref ? (d->pipe_ref == b->exec.pipe_ref) : -1, b->vs_fn[0] ? b->vs_fn : "-", b->fs_fn[0] ? b->fs_fn : "-");
        emit(user, l);
        shown++;
    }
    if (more) { snprintf(l, sizeof l, "CAPDRAW (+%u more)", more); emit(user, l); }
    if (!best) snprintf(l, sizeof l, "CAPAUTO: none reason=%s", !nexec ? "no-executed-draw" : !nmatch ? "no-draw-with-the-bundle-spirv" : "spirv-match-but-other-pipe_ref");
    else snprintf(l, sizeof l, "CAPAUTO: draw=%u", best->n);
    emit(user, l);
    free(pc);
    lagfx_cap_free(c);
    return true;
}

#else
void lagfx_repro_replay_stub_unused(void) {}
#endif
