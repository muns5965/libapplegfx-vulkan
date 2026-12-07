/* libapplegfx-vulkan — ARM64 dispatcher <-> generic Blit recorders glue + Blit-segment barrier planner switch. SPDX-License-Identifier: MIT. See arm64_blit_glue.h. */
#include "arm64_blit_glue.h"
#include <stdlib.h>
#include <string.h>

#include "arm64_capture_rec.h"
/* resource-history hook (LAGFX_RES_HISTORY): free when off. Blit source / destination objects are only known here. */
#define RH_EV(ev, o, ...) do { if (lagfx_a64_reshist_on()) lagfx_a64_reshist((ev), (o)->task, (o)->ref, (o)->gen, (int)(o)->format, (o)->width, (o)->height, __VA_ARGS__); } while (0)


static int g_mode_override = -1;   /* tests */
static int g_env_mode = -1;        /* cached LAGFX_SYNC_PLANNER */
static lagfx_a64g_sync_stats_t g_st;
#define STAT(f) __atomic_add_fetch(&g_st.f, 1, __ATOMIC_RELAXED)

bool lagfx_a64g_sync_planner_enabled(void) {
    int o = __atomic_load_n(&g_mode_override, __ATOMIC_RELAXED);
    if (o >= 0) return o != 0;
    int e = __atomic_load_n(&g_env_mode, __ATOMIC_RELAXED);
    if (e < 0) { const char *v = getenv("LAGFX_SYNC_PLANNER"); e = v && !strcmp(v, "1"); __atomic_store_n(&g_env_mode, e, __ATOMIC_RELAXED); }
    return e != 0;
}
void lagfx_a64g_sync_set_planner(int mode) { __atomic_store_n(&g_mode_override, mode < 0 ? -1 : mode ? 1 : 0, __ATOMIC_RELAXED); if (mode < 0) __atomic_store_n(&g_env_mode, -1, __ATOMIC_RELAXED); }
void lagfx_a64g_sync_stats_get(lagfx_a64g_sync_stats_t *o) { if (o) { lagfx_a64g_sync_stats_t s; memcpy(&s, &g_st, sizeof s); *o = s; } }
void lagfx_a64g_sync_stats_reset(void) { memset(&g_st, 0, sizeof g_st); }


#ifdef LAGFX_HAVE_VULKAN

/* ---------------------------------------------------------------- described images ---------------------------------------------------------------- */
static void to_img(const lagfx_a64_obj_t *t, lagfx_blit_image_t *i) {
    const bool d3 = t->img_type == VK_IMAGE_TYPE_3D;
    *i = (lagfx_blit_image_t){ .image = t->img, .format = t->format, .type = t->img_type, .width = t->width, .height = t->height, .depth = d3 ? (t->depth ? t->depth : 1u) : 1u,
                               .mip_levels = t->mips, .array_layers = d3 ? 1u : t->layers, .samples = VK_SAMPLE_COUNT_1_BIT };
}
static lagfx_a64g_why_t why_of(lagfx_blit_status_t s) {
    switch (s) {
    case LAGFX_BLIT_OK: return LAGFX_A64G_OK;
    case LAGFX_BLIT_REFUSED_PITCH: return LAGFX_A64G_PITCH;
    case LAGFX_BLIT_REFUSED_FIT: return LAGFX_A64G_FIT;
    case LAGFX_BLIT_REFUSED_SAMPLES: return LAGFX_A64G_MS;
    case LAGFX_BLIT_REFUSED_FORMAT: case LAGFX_BLIT_REFUSED_ASPECT: return LAGFX_A64G_FORMAT;
    case LAGFX_BLIT_REFUSED_OVERLAP: return LAGFX_A64G_OVERLAP;
    default: return LAGFX_A64G_BOX;   /* args, subresource, bounds, alignment */
    }
}
#define H(x) ((uint64_t)(uintptr_t)(x))
#define LIM 65536ull   /* the dispatcher has always refused coordinates / extents beyond this */

static bool coords_ok(const uint64_t o[3], const uint64_t s[3]) {
    for (int k = 0; k < 3; k++) if (!s[k] || s[k] > LIM || o[k] > LIM) return false;
    return true;
}

/* ---------------------------------------------------------------- 300 / 302 ---------------------------------------------------------------- */
lagfx_a64g_why_t lagfx_a64g_bufimg_plan(const lagfx_a64_obj_t *b, const lagfx_a64_obj_t *t, uint64_t off, uint64_t row, uint64_t img, const uint64_t org[3], const uint64_t sz[3],
                                        uint32_t slice, uint32_t level, bool to_tex, lagfx_a64g_bufimg_t *out) {
    if (t->samples_req > 1u) return LAGFX_A64G_MS;   /* a multisampled texture takes part in no copy */
    if (!coords_ok(org, sz)) return LAGFX_A64G_BOX;
    VkImageAspectFlagBits asp = 0;
    if (t->ds_aspects) {
        /* A depth / stencil mirror image is a device image with TRANSFER_DST usage only. Only the unambiguous single-aspect formats take part: which aspect of a combined
         * format a copy means rides in the wire's `options` word, whose encoding is unverified, so those stay refused. D24 is not mapped (packing in a buffer differs). */
        switch (t->format) {
        case VK_FORMAT_D16_UNORM: case VK_FORMAT_D32_SFLOAT: asp = VK_IMAGE_ASPECT_DEPTH_BIT; break;
        case VK_FORMAT_S8_UINT: asp = VK_IMAGE_ASPECT_STENCIL_BIT; break;
        default: return LAGFX_A64G_BOX;
        }
        if (!(t->usage & (to_tex ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : VK_IMAGE_USAGE_TRANSFER_SRC_BIT))) return LAGFX_A64G_BOX;
    }
    if (row > (1ull << 31)) return LAGFX_A64G_PITCH;   /* unchanged limit of the dispatcher */
    lagfx_a64g_bufimg_t tmp; if (!out) out = &tmp;
    to_img(t, &out->img);
    lagfx_blit_bufimg_t r = { .buffer_offset = off, .bytes_per_row = row, .bytes_per_image = img, .origin = { (uint32_t)org[0], (uint32_t)org[1], (uint32_t)org[2] },
                              .size = { (uint32_t)sz[0], (uint32_t)sz[1], (uint32_t)sz[2] }, .level = level, .first_slice = slice, .slice_count = 1, .aspect = asp };
    const lagfx_blit_status_t st = lagfx_blit_plan_buffer_image(b->length, &out->img, VK_IMAGE_LAYOUT_GENERAL, to_tex, &r, &out->c);
    if (st == LAGFX_BLIT_REFUSED_ALIGN) {   /* for an uncompressed texture the only alignment that can fail is the buffer offset, which the dispatcher has always counted with the pitches */
        lagfx_blit_fmt_t fi;
        if (!lagfx_blit_format_info(t->format, &fi) || !fi.compressed) return LAGFX_A64G_PITCH;
    }
    return why_of(st);
}
void lagfx_a64g_bufimg_record(VkCommandBuffer cb, const lagfx_a64_obj_t *b, const lagfx_a64_obj_t *t, const lagfx_a64g_bufimg_t *p, bool to_tex) {
    RH_EV(to_tex ? "blit_src" : "blit_dst", b, "op=bufimg"); RH_EV(to_tex ? "blit_dst" : "blit_src", t, "op=bufimg");
    const uint64_t buf = H(b->buf), im = H(t->img);
    if (to_tex) lagfx_a64g_bsync_pre(cb, &buf, 1, &im, 1); else lagfx_a64g_bsync_pre(cb, &im, 1, &buf, 1);
    if (to_tex) vkCmdCopyBufferToImage(cb, b->buf, t->img, VK_IMAGE_LAYOUT_GENERAL, 1, &p->c);
    else vkCmdCopyImageToBuffer(cb, t->img, VK_IMAGE_LAYOUT_GENERAL, b->buf, 1, &p->c);
}

/* ---------------------------------------------------------------- 303 ---------------------------------------------------------------- */
lagfx_a64g_why_t lagfx_a64g_imgimg_plan(const lagfx_a64_obj_t *a, const lagfx_a64_obj_t *b, const uint64_t so[3], const uint64_t dofs[3], const uint64_t sz[3],
                                        uint32_t s_slice, uint32_t s_level, uint32_t d_slice, uint32_t d_level, lagfx_a64g_imgimg_t *out) {
    if (a->img_type != b->img_type) return LAGFX_A64G_FORMAT;
    if (a->samples_req > 1u || b->samples_req > 1u) return LAGFX_A64G_MS;
    if (a->ds_aspects || b->ds_aspects) return LAGFX_A64G_BOX;   /* depth / stencil mirror images have no TRANSFER_SRC usage */
    if (!coords_ok(so, sz) || !coords_ok(dofs, sz)) return LAGFX_A64G_BOX;
    if (a->img_type != VK_IMAGE_TYPE_3D && (so[2] || dofs[2] || sz[2] != 1)) return LAGFX_A64G_BOX;   /* the recorder would ignore a z origin of a 2D image: the dispatcher refuses it */
    lagfx_blit_image_t ia, ib; to_img(a, &ia); to_img(b, &ib);
    lagfx_blit_imgimg_t r = { .src_origin = { (uint32_t)so[0], (uint32_t)so[1], (uint32_t)so[2] }, .dst_origin = { (uint32_t)dofs[0], (uint32_t)dofs[1], (uint32_t)dofs[2] },
                              .size = { (uint32_t)sz[0], (uint32_t)sz[1], (uint32_t)sz[2] }, .src_level = s_level, .dst_level = d_level, .src_first_slice = s_slice, .dst_first_slice = d_slice,
                              .slice_count = 1, .level_count = 1 };
    VkImageCopy rg[32]; uint32_t n = 0;
    lagfx_blit_status_t st = lagfx_blit_plan_image(&ia, VK_IMAGE_LAYOUT_GENERAL, &ib, VK_IMAGE_LAYOUT_GENERAL, &r, rg, &n);
    if (st != LAGFX_BLIT_OK || n != 1) return st == LAGFX_BLIT_OK ? LAGFX_A64G_BOX : why_of(st);
    if (out) out->c = rg[0];
    return LAGFX_A64G_OK;
}
void lagfx_a64g_imgimg_record(VkCommandBuffer cb, const lagfx_a64_obj_t *a, const lagfx_a64_obj_t *b, const lagfx_a64g_imgimg_t *p) {
    RH_EV("blit_src", a, "op=imgimg"); RH_EV("blit_dst", b, "op=imgimg");
    const uint64_t s = H(a->img), d = H(b->img);
    lagfx_a64g_bsync_pre(cb, &s, 1, &d, 1);
    vkCmdCopyImage(cb, a->img, VK_IMAGE_LAYOUT_GENERAL, b->img, VK_IMAGE_LAYOUT_GENERAL, 1, &p->c);
}

/* ---------------------------------------------------------------- 301 ---------------------------------------------------------------- */
lagfx_a64g_why_t lagfx_a64g_buffer_copy(VkCommandBuffer cb, const lagfx_a64_obj_t *a, uint64_t so, const lagfx_a64_obj_t *b, uint64_t dof, uint64_t n) {
    if (a->buf == b->buf && so < dof + n && dof < so + n) return LAGFX_A64G_OVERLAP;   /* decided before announcing the access: a refusal records nothing */
    RH_EV("blit_src", a, "op=bufcopy"); RH_EV("blit_dst", b, "op=bufcopy");
    const uint64_t s = H(a->buf), d = H(b->buf);
    lagfx_a64g_bsync_pre(cb, &s, 1, &d, 1);
    lagfx_blit_status_t st = lagfx_blit_copy_buffer(cb, a->buf, a->length, so, b->buf, b->length, dof, n);
    return st == LAGFX_BLIT_OK ? LAGFX_A64G_OK : st == LAGFX_BLIT_REFUSED_OVERLAP ? LAGFX_A64G_OVERLAP : LAGFX_A64G_RANGE;
}

/* ---------------------------------------------------------------- 306 / 319 ---------------------------------------------------------------- */
void lagfx_a64g_fill_plan_byte(uint64_t loc, uint64_t n, lagfx_a64g_fillplan_t *p) {
    const uint64_t end = loc + n; uint64_t a0 = (loc + 3) & ~3ull, a1 = end & ~3ull;
    if (a0 >= a1) a0 = a1 = end;   /* no aligned middle: everything goes through the staging copy (n < 8 then) */
    *p = (lagfx_a64g_fillplan_t){ .loc = loc, .mid_off = a0, .mid_len = a1 - a0, .head_len = a0 - loc, .tail_off = a1, .tail_len = end - a1 };
}
void lagfx_a64g_fill_plan_pattern(uint64_t loc, uint64_t n, lagfx_a64g_fillplan_t *p) {
    const uint64_t mid = n & ~3ull;
    *p = (lagfx_a64g_fillplan_t){ .loc = loc, .mid_off = loc, .mid_len = mid, .head_len = 0, .tail_off = loc + mid, .tail_len = n & 3ull };
}
lagfx_a64g_why_t lagfx_a64g_fill_record(VkCommandBuffer cb, const lagfx_a64_obj_t *b, const lagfx_a64g_fillplan_t *p, uint32_t pattern, VkBuffer stage, uint64_t stage_len) {
    if ((p->head_len || p->tail_len) && (!stage || p->head_len > stage_len || p->tail_len > stage_len)) return LAGFX_A64G_RANGE;
    RH_EV("blit_dst", b, "op=fill");
    const uint64_t d = H(b->buf);
    lagfx_a64g_bsync_pre(cb, NULL, 0, &d, 1);
    if (p->mid_len && lagfx_blit_fill_buffer(cb, b->buf, b->length, p->mid_off, p->mid_len, pattern) != LAGFX_BLIT_OK) return LAGFX_A64G_RANGE;
    if (p->head_len && lagfx_blit_copy_buffer(cb, stage, stage_len, 0, b->buf, b->length, p->loc, p->head_len) != LAGFX_BLIT_OK) return LAGFX_A64G_RANGE;
    if (p->tail_len && lagfx_blit_copy_buffer(cb, stage, stage_len, 0, b->buf, b->length, p->tail_off, p->tail_len) != LAGFX_BLIT_OK) return LAGFX_A64G_RANGE;
    return LAGFX_A64G_OK;
}

/* ---------------------------------------------------------------- barrier planner switch ---------------------------------------------------------------- */
#define BS_MAX 32u
typedef struct { VkCommandBuffer cb; bool active, dirty, pre_called; uint32_t nw, nr; uint64_t w[BS_MAX], r[BS_MAX]; } bs_t;
static _Thread_local bs_t g_bs;
static void all_barrier(VkCommandBuffer cb) {   /* identical to arm64_resources.c barrier(): the behaviour of every blit command before the planner existed */
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}
static void bs_clear(bs_t *s) { s->nw = s->nr = 0; s->dirty = false; }
static bool has(const uint64_t *v, uint32_t n, uint64_t h) { for (uint32_t i = 0; i < n; i++) if (v[i] == h) return true; return false; }

void lagfx_a64g_bsync_begin(VkCommandBuffer cb) {
    bs_t *s = &g_bs;
    memset(s, 0, sizeof *s);
    if (!lagfx_a64g_sync_planner_enabled() || !cb) return;
    s->active = true, s->cb = cb;
    STAT(segments);
}
void lagfx_a64g_bsync_end(VkCommandBuffer cb) {
    bs_t *s = &g_bs;
    if (s->active && s->cb == cb && s->dirty) {
        /* The consumers after the segment (Render / Compute / a download copy / the next segment) are not known here: the destination stays ALL_COMMANDS. The source is exactly what the
         * segment's commands wrote (TRANSFER); writes of earlier groups were published by those groups' own trailing barriers, which the planner mode does not touch. */
        lagfx_sync_masks_t m; lagfx_sync_plan(LAGFX_DOM_BLIT, true, LAGFX_DOM_BLIT, &m);
        VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = m.src_access, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
        vkCmdPipelineBarrier(cb, m.src_stage, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        STAT(barrier_exit);
    }
    memset(s, 0, sizeof *s);
}
bool lagfx_a64g_bsync_pre(VkCommandBuffer cb, const uint64_t *reads, uint32_t nr, const uint64_t *writes, uint32_t nw) {
    bs_t *s = &g_bs;
    if (!s->active || s->cb != cb) return false;
    bool hazard = false;
    for (uint32_t i = 0; i < nr; i++) if (has(s->w, s->nw, reads[i])) hazard = true;                                          /* RAW */
    for (uint32_t i = 0; i < nw; i++) if (has(s->w, s->nw, writes[i]) || has(s->r, s->nr, writes[i])) hazard = true;          /* WAW, WAR */
    if (s->nw + nw > BS_MAX || s->nr + nr > BS_MAX) hazard = true;                                                             /* tracker full: a barrier clears it */
    if (hazard && s->dirty) {
        lagfx_sync_masks_t m; lagfx_sync_plan(LAGFX_DOM_BLIT, s->nw > 0, LAGFX_DOM_BLIT, &m);
        VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = m.src_access, .dstAccessMask = m.dst_access };
        vkCmdPipelineBarrier(cb, m.src_stage, m.dst_stage, 0, 1, &mb, 0, NULL, 0, NULL);
        STAT(barrier_planned);
        bs_clear(s);
    }
    if (s->nw + nw > BS_MAX || s->nr + nr > BS_MAX) return false;   /* an operation with more handles than the tracker holds (cannot happen: <= 2) */
    for (uint32_t i = 0; i < nr; i++) s->r[s->nr++] = reads[i];
    for (uint32_t i = 0; i < nw; i++) s->w[s->nw++] = writes[i];
    s->dirty = true, s->pre_called = true;
    return true;
}
void lagfx_a64g_blit_before_op(void) { g_bs.pre_called = false; }
void lagfx_a64g_blit_after_op(VkCommandBuffer cb) {
    bs_t *s = &g_bs;
    if (s->active && s->cb == cb && s->pre_called) { s->pre_called = false; STAT(elided); STAT(commands); return; }
    s->pre_called = false;
    all_barrier(cb);
    STAT(barrier_all); STAT(commands);
    if (s->active && s->cb == cb) bs_clear(s);   /* the barrier just emitted covers every earlier command of the segment */
}

#endif
