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
    free(r->bind), free(r->vtx), free(r->idx);
    lagfx_cap_free(r->cap);
    memset(r, 0, sizeof *r);
}

const lagfx_replay_bind_t *lagfx_replay_find_bind(const lagfx_replay_t *r, uint32_t binding) {
    if (!r || !r->ok) return NULL;
    for (uint32_t i = 0; i < r->nbind; i++) if (r->bind[i].binding == binding) return &r->bind[i];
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
        if (!im || !im->blob) { snprintf(o->why, sizeof o->why, "no texture snapshot"); return; }
        if (im->mips > 1 || im->layers > 1 || im->d > 1) { snprintf(o->why, sizeof o->why, "%u mips / %u layers / depth %u: only level 0 of a plain 2D texture is restored", im->mips, im->layers, im->d); return; }
        if (im->block_h > 1) { snprintf(o->why, sizeof o->why, "block-compressed format"); return; }
        uint32_t bpp = lagfx_replay_fmt_bpp(im->vkfmt);
        if (!bpp || bpp != im->bpp) { snprintf(o->why, sizeof o->why, "VkFormat %u (bpp %u) not restored", im->vkfmt, im->bpp); return; }
        if (!im->w || !im->h || im->w > LIM_DIM || im->h > LIM_DIM) { snprintf(o->why, sizeof o->why, "size %ux%u", im->w, im->h); return; }
        size_t n = 0;
        uint8_t *blob = lagfx_cap_read_blob(c, im->blob, &n);
        size_t tl = (size_t)im->w * im->h * bpp;
        o->data = calloc(1, tl);
        o->len = tl, o->vkfmt = im->vkfmt, o->w = im->w, o->h = im->h, o->bpp = bpp;
        size_t rowb = (size_t)im->w * bpp;
        bool full = blob && o->data;
        for (uint32_t y = 0; full && y < im->h; y++) {
            uint64_t off = im->mirror ? im->tex_base + im->mip[0].off + (uint64_t)y * im->mip[0].row : (uint64_t)y * rowb;
            if (off + rowb <= n) memcpy(o->data + (size_t)y * rowb, blob + off, rowb);
            else full = false;
        }
        free(blob);
        if (!full) snprintf(o->why, sizeof o->why, "snapshot does not cover every row (cut by the capture cap)");
        else o->ok = true;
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

bool lagfx_replay_load(const char *dir, const lagfx_bundle_t *b, int64_t want_draw, lagfx_replay_t *r) {
    memset(r, 0, sizeof *r);
    const char *err = NULL;
    r->cap = lagfx_cap_load(dir, &err);
    if (!r->cap) { why_set(r, "cannot load the capture %s: %s", dir, err ? err : "?"); return false; }
    const lagfx_cap_t *c = r->cap;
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
    if (!best) {
        if (!nref) why_set(r, "no executed capture draw %s", want_draw >= 0 ? "with that draw number" : by_ref ? "with the bundle's exec.pipe_ref" : "at all");
        else why_set(r, "%u candidate draw(s) but none has the bundle's exact vertex + fragment SPIR-V (the pipeline differs from the captured one)", nref);
        return false;
    }
    r->draw = *best;
    const lagfx_cap_draw_t *d = &r->draw;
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
    if (d->vtx_buf && d->vtx_stride && max_vertex >= 0 && (uint64_t)(max_vertex + 1) * d->vtx_stride <= LIM_BYTES) {
        r->vtx_need = (size_t)((uint64_t)(max_vertex + 1) * d->vtx_stride);
        const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, d->vtx_buf);
        if (vb && vb->blob) {
            size_t n = 0;
            uint8_t *blob = lagfx_cap_read_blob(c, vb->blob, &n);
            uint64_t present = 0;
            r->vtx = window_copy(blob, n, vb->off, d->vtx_off, r->vtx_need, &present);
            r->vtx_len = r->vtx_need;
            r->vtx_ok = present == r->vtx_need;
            free(blob);
        }
    }
    r->bind = calloc(d->nbind ? d->nbind : 1u, sizeof *r->bind);
    if (!r->bind) { why_set(r, "out of memory"); return false; }
    for (uint32_t i = 0; i < d->nbind && d->first_bind + i < c->nbinds; i++) load_bind(c, &c->binds[d->first_bind + i], &r->bind[r->nbind++]);
    r->ok = true;
    why_set(r, "capture draw n=%u (pass %u, pipe_ref %u, %llu %s, %llu instance(s)) from %s%s", d->n, d->pass, d->pipe_ref, (unsigned long long)d->count, d->indexed ? "indices" : "vertices",
            (unsigned long long)d->instances, dir, nspv > 1 ? "; several draws use this pipeline, the first at/after exec.first_draw was taken (--capture-draw N selects another)" : "");
    return true;
}

#else
void lagfx_repro_replay_stub_unused(void) {}
#endif
