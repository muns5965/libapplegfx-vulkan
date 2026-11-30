/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — pipeline repro: REAL draw inputs restored from a Render Replay capture.
 * src/vulkan/repro_replay.h
 *
 * A Render Replay capture (LAGFX_ARM64_DUMP=1 + LAGFX_ARM64_DUMP_DATA=1, format: src/protocol/arm64_capture.h) holds, per executed draw, the FINAL draw arguments, viewport,
 * scissor, vertex / index buffer bytes, every set-0 binding (buffer bytes, texture level 0, sampler state) and the encoder state. This module picks the capture draw that belongs to a
 * pipeline bundle and turns it into plain host memory (NO Vulkan, no GPU): `pipeline-repro --draw` (repro_draw.c) uploads it instead of inventing inputs.
 *
 * Which draw: bundle exec.pipe_ref (+ the SPIR-V of the capture draw must be byte-identical to the bundle's; otherwise the binding table could differ and nothing is restored),
 * the smallest process-wide draw number >= exec.first_draw; or an explicit draw number. Build-failure bundles (no exec.*) match by SPIR-V alone.
 * NOT restored (stays SYNTHETIC in lagfx_repro_inputs): push constants (the capture does not record any; Metal constant data arrives as buffer bindings), attachment initial contents
 * (cap_att pre= exists but is not used yet), depth / stencil state, blend constant, storage images / input attachments, textures with mips / layers / 3D / block formats (level 0 only here).
 */
#ifndef LAGFX_VULKAN_REPRO_REPLAY_H
#define LAGFX_VULKAN_REPRO_REPLAY_H

#include "pipeline_bundle.h"

#ifdef LAGFX_HAVE_VULKAN
#include "protocol/arm64_capture.h"

typedef enum { LAGFX_RB_BUFFER = 0, LAGFX_RB_IMAGE, LAGFX_RB_SAMPLER, LAGFX_RB_OTHER } lagfx_rb_kind_t;

typedef struct {
    uint32_t binding, stage;          /* Vulkan binding; stage 0 vertex / 1 fragment */
    lagfx_rb_kind_t kind;
    bool ok;                          /* the data below is complete and usable as REAL */
    char why[96];                     /* !ok: the reason */
    uint8_t *data; size_t len;        /* BUFFER: the bytes the draw bound ([off, off+range) of the object); IMAGE: tight level 0 pixels (w*h*bpp) */
    uint32_t vkfmt, w, h, bpp;        /* IMAGE */
    lagfx_cap_samp_t samp;            /* SAMPLER */
} lagfx_replay_bind_t;

typedef struct lagfx_replay {
    bool ok;                          /* a capture draw was found and matches the bundle */
    char why[200];                    /* !ok: the reason; ok: which draw */
    lagfx_cap_t *cap;
    lagfx_cap_draw_t draw;            /* copy; draw.first_bind / nbind index cap->binds */
    uint32_t pass_w, pass_h;          /* the render area of the draw's pass */
    uint8_t *vtx; size_t vtx_len, vtx_need; bool vtx_ok;   /* bytes from the bound vertex offset; need = what the draw reads (0 = unknown / not applicable) */
    uint8_t *idx; size_t idx_len, idx_need; bool idx_ok;   /* from index_off + index_start * size */
    lagfx_replay_bind_t *bind; uint32_t nbind;
} lagfx_replay_t;

/* want_draw < 0 = automatic. Always fills *r (ok=false + why on failure). Free with lagfx_replay_free. */
bool lagfx_replay_load(const char *capture_dir, const lagfx_bundle_t *b, int64_t want_draw, lagfx_replay_t *r);
void lagfx_replay_free(lagfx_replay_t *r);
const lagfx_replay_bind_t *lagfx_replay_find_bind(const lagfx_replay_t *r, uint32_t binding);
/* Bytes per texel of the VkFormats this module restores (0 = not restored). */
uint32_t lagfx_replay_fmt_bpp(uint32_t vkfmt);
/* true when `dir` holds a capture index (index.txt with a cap_header line). */
bool lagfx_replay_dir_has_capture(const char *dir);
#endif
#endif
