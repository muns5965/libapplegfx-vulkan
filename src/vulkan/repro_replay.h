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
 * Also restored: the initial contents of every colour attachment (cap_att: load=Clear -> the captured clear value, else the `pre=` image; input attachments / framebuffer fetch read these),
 * the depth / stencil encoder state and depth bias (cap_draw), the depth / stencil clear values of the pass, and 2D textures with a full mip chain (layout=mirror snapshots).
 * NOT restored (stays SYNTHETIC in lagfx_repro_inputs): push constants (the capture format does not record any; Metal constant data arrives as buffer bindings), the blend constant and the
 * stencil operations / masks / compare (not in cap_draw), depth / stencil CONTENTS of a pass that loads them, storage images (kind recorded, no blob), textures with layers / 3D / block formats,
 * tight snapshots with mips (level 0 only). The initial contents are the state BEFORE the pass: draws of the same pass that ran earlier are not replayed (reported via earlier_draws).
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
    uint32_t nmip;                    /* IMAGE: levels held in data (tightly packed, level 0 first); 1 for a plain texture */
    uint64_t mip_off[16]; uint32_t mip_w[16], mip_h[16];
} lagfx_replay_bind_t;

/* Initial contents of colour attachment `slot` as the draw's pass started. ok: usable. use_clear: the pass cleared it (load action 2): the contents are `clear`, data is NULL. Otherwise data =
 * tight w*h*bpp pixels of the `pre=` image (load 0 DontCare also takes it: undefined in Metal, the old content here). */
typedef struct {
    uint32_t slot; bool ok; char why[96];
    uint32_t load; bool use_clear; float clear[4];
    uint32_t vkfmt, w, h, bpp; uint8_t *data; size_t len;
} lagfx_replay_att_t;

typedef struct lagfx_replay {
    bool ok;                          /* a capture draw was found and matches the bundle */
    char why[200];                    /* !ok: the reason; ok: which draw */
    lagfx_cap_t *cap;
    lagfx_cap_draw_t draw;            /* copy; draw.first_bind / nbind index cap->binds */
    uint32_t pass_w, pass_h;          /* the render area of the draw's pass */
    uint8_t *vtx; size_t vtx_len, vtx_need; bool vtx_ok;   /* stream 0 (= vs[0]): bytes from the bound vertex offset; need = what the draw reads (0 = unknown / not applicable). vtx_ok = EVERY stream is complete */
    struct { uint8_t *p; size_t len, need; bool ok; } vs[LAGFX_VTX_MAX_BINDINGS]; uint32_t nvs;   /* every vertex stream of the pipeline (nvs 1 = the single stream above; vs[0].p == vtx, freed once) */
    uint8_t *idx; size_t idx_len, idx_need; bool idx_ok;   /* from index_off + index_start * size */
    lagfx_replay_bind_t *bind; uint32_t nbind;
    lagfx_cap_pass_t pass;            /* copy of the draw's pass (load actions / depth + stencil clear values) */
    lagfx_replay_att_t att[4]; uint32_t natt;   /* colour attachments of the pass (slot < 4), in capture order */
    uint32_t earlier_draws;           /* captured executed draws of the same pass that ran BEFORE this one (their output is part of the real initial contents, NOT replayed) */
} lagfx_replay_t;

/* want_draw < 0 = automatic. Always fills *r (ok=false + why on failure). Free with lagfx_replay_free. */
bool lagfx_replay_load(const char *capture_dir, const lagfx_bundle_t *b, int64_t want_draw, lagfx_replay_t *r);
void lagfx_replay_free(lagfx_replay_t *r);
const lagfx_replay_bind_t *lagfx_replay_find_bind(const lagfx_replay_t *r, uint32_t binding);
const lagfx_replay_att_t *lagfx_replay_find_att(const lagfx_replay_t *r, uint32_t slot);
/* Bytes per texel of the VkFormats this module restores (0 = not restored). */
uint32_t lagfx_replay_fmt_bpp(uint32_t vkfmt);
/* true when `dir` holds a capture index (index.txt with a cap_header line). */
bool lagfx_replay_dir_has_capture(const char *dir);
/* Capture draw list (pipeline-repro --list-capture-draws; no Vulkan, no blob beyond the SPIR-V compare). emit() gets one line at a time (no newline):
 *   CAPLIST: capture= draws= executed= skipped= vs_fn= fs_fn= pipe_ref= first_draw= spirv_match= same_ref= same_ref_other_spirv= fetch_bundle=<0|1|-1 no exec> fetch_spirv=<0|1> auto=<n|none>
 *   CAPDRAW n= pass= pipe_ref= target=WxH count= instances= match=SPIRV fetch=<0|1: fs SPIR-V has an input attachment, or the draw binds one> ref=<1 same pipe_ref|0 other|-1 bundle has none> vs_fn= fs_fn=   (every executed draw whose vs+fs SPIR-V equal the bundle's; at most LAGFX_REPLAY_LIST_MAX)
 *   CAPDRAW (+N more)
 *   CAPAUTO: draw=<n>  |  CAPAUTO: none reason=...      (the draw lagfx_replay_load picks without a draw number)
 * Returns false (after a `CAPLIST: error=` line) when the capture cannot be loaded. */
#define LAGFX_REPLAY_LIST_MAX 64u
typedef void (*lagfx_replay_emit_fn)(void *user, const char *line);
bool lagfx_replay_list_draws(const char *capture_dir, const lagfx_bundle_t *b, lagfx_replay_emit_fn emit, void *user);
#endif
#endif
