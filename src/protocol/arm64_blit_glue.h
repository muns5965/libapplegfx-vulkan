/*
 * libapplegfx-vulkan — ARM64 dispatcher <-> generic Blit recorders (src/translate/blit_ops.[ch]) glue, and the Blit-segment barrier planner switch.
 * src/protocol/arm64_blit_glue.h
 *
 * SPDX-License-Identifier: MIT
 *
 * Tags 300 / 301 / 302 / 303 / 306 / 319 of the ARM64 dispatcher (arm64_resources.c) describe their request in mirror objects (lagfx_a64_obj_t); this file turns those into the
 * described images / buffers lagfx_blit_* validates and records, keeps the old per-command refusal classes, and owns the LAGFX_SYNC_PLANNER switch for the barriers between
 * executed blit commands. Rules and status: docs/blit-sync-matrix.md section 4. Host-verified only.
 */
#ifndef LAGFX_PROTOCOL_ARM64_BLIT_GLUE_H
#define LAGFX_PROTOCOL_ARM64_BLIT_GLUE_H

#include <stdbool.h>
#include <stdint.h>
#include "arm64_resources.h"

/* ---- LAGFX_SYNC_PLANNER: barriers between executed blit commands ----
 * Default (switch off): every executed blit command is followed by the ALL_COMMANDS / MEMORY_WRITE -> ALL_COMMANDS / MEMORY_READ|WRITE barrier, exactly as before.
 * LAGFX_SYNC_PLANNER=1: inside one Blit segment the per-command barrier is replaced by (a) a planned TRANSFER -> TRANSFER barrier (lagfx_sync_plan) only where the command's
 * source / destination handles hit a RAW / WAW / WAR hazard against an earlier command of the segment, and (b) one TRANSFER write -> ALL_COMMANDS read|write barrier when the
 * segment ends (the consumers after it are not known here). A command that did not announce its accesses, a command outside a segment, a segment-tracker overflow: all fall back
 * to the old barrier. Barriers of other code (Render / Compute / uploads / linear pull-push) are untouched and stay conservative. Device-unverified. */
typedef struct {
    uint64_t barrier_all;       /* ALL_COMMANDS barriers emitted after a blit command (the old behaviour; also every fallback) */
    uint64_t barrier_planned;   /* planned TRANSFER -> TRANSFER hazard barriers between commands of a segment */
    uint64_t barrier_exit;      /* TRANSFER -> ALL_COMMANDS barriers at the end of a segment */
    uint64_t elided;            /* per-command barriers the old path would have emitted that the planner mode did not (no hazard / folded into the exit barrier) */
    uint64_t segments, commands;
} lagfx_a64g_sync_stats_t;
bool lagfx_a64g_sync_planner_enabled(void);
void lagfx_a64g_sync_set_planner(int mode);              /* tests: 0 off, 1 on, -1 back to the environment */
void lagfx_a64g_sync_stats_get(lagfx_a64g_sync_stats_t *out);
void lagfx_a64g_sync_stats_reset(void);

#ifdef LAGFX_HAVE_VULKAN
#include <vulkan/vulkan.h>
#include "translate/blit_ops.h"

/* Why a request was refused, in the dispatcher's own vocabulary (arm64_resources.c maps these onto its BW_* counters). */
typedef enum { LAGFX_A64G_OK = 0, LAGFX_A64G_BOX, LAGFX_A64G_PITCH, LAGFX_A64G_FIT, LAGFX_A64G_MS, LAGFX_A64G_FORMAT, LAGFX_A64G_OVERLAP, LAGFX_A64G_RANGE } lagfx_a64g_why_t;

/* ---- 300 / 302 buffer <-> texture. org / sz are the wire's u64 fields (x,y,z / w,h,d). Colour textures (any format lagfx_blit_format_info knows, incl. BC / ETC2 / EAC / ASTC
 * block sizes), and single-aspect depth / stencil textures (D16, D32, S8) whose image has the needed transfer usage. Nothing is recorded by plan. ---- */
typedef struct { VkBufferImageCopy c; lagfx_blit_image_t img; } lagfx_a64g_bufimg_t;
lagfx_a64g_why_t lagfx_a64g_bufimg_plan(const lagfx_a64_obj_t *b, const lagfx_a64_obj_t *t, uint64_t off, uint64_t row, uint64_t img, const uint64_t org[3], const uint64_t sz[3],
                                        uint32_t slice, uint32_t level, bool to_tex, lagfx_a64g_bufimg_t *out);
void lagfx_a64g_bufimg_record(VkCommandBuffer cb, const lagfx_a64_obj_t *b, const lagfx_a64_obj_t *t, const lagfx_a64g_bufimg_t *p, bool to_tex);

/* ---- 303 texture -> texture (colour; same type; equal or copy-compatible formats). so / dofs / sz in the source's texels. ---- */
typedef struct { VkImageCopy c; } lagfx_a64g_imgimg_t;
lagfx_a64g_why_t lagfx_a64g_imgimg_plan(const lagfx_a64_obj_t *a, const lagfx_a64_obj_t *b, const uint64_t so[3], const uint64_t dofs[3], const uint64_t sz[3],
                                        uint32_t s_slice, uint32_t s_level, uint32_t d_slice, uint32_t d_level, lagfx_a64g_imgimg_t *out);
void lagfx_a64g_imgimg_record(VkCommandBuffer cb, const lagfx_a64_obj_t *a, const lagfx_a64_obj_t *b, const lagfx_a64g_imgimg_t *p);

/* ---- 301 buffer -> buffer (range already validated by the caller: n > 0, inside both buffers). ---- */
lagfx_a64g_why_t lagfx_a64g_buffer_copy(VkCommandBuffer cb, const lagfx_a64_obj_t *a, uint64_t so, const lagfx_a64_obj_t *b, uint64_t dof, uint64_t n);

/* ---- 306 / 319 fills: the 4-aligned middle by vkCmdFillBuffer, the unaligned head / tail by a copy from a staging buffer of >= 8 bytes whose first bytes the caller filled
 * (306: every byte = the value; 319: the 4 pattern bytes, little endian). `pattern` is the 32-bit fill word of the middle. ---- */
typedef struct { uint64_t loc, mid_off, mid_len, head_len, tail_off, tail_len; } lagfx_a64g_fillplan_t;
void lagfx_a64g_fill_plan_byte(uint64_t loc, uint64_t n, lagfx_a64g_fillplan_t *p);      /* 306: loc / n any alignment (n > 0) */
void lagfx_a64g_fill_plan_pattern(uint64_t loc, uint64_t n, lagfx_a64g_fillplan_t *p);   /* 319: loc multiple of 4 (n > 0) */
lagfx_a64g_why_t lagfx_a64g_fill_record(VkCommandBuffer cb, const lagfx_a64_obj_t *b, const lagfx_a64g_fillplan_t *p, uint32_t pattern, VkBuffer stage, uint64_t stage_len);

void lagfx_a64g_bsync_begin(VkCommandBuffer cb);         /* segment start (no-op unless the planner is enabled) */
void lagfx_a64g_bsync_end(VkCommandBuffer cb);           /* segment end: the exit barrier */
/* A blit command is about to record: its handle sets. Emits the hazard barrier if one is needed. Returns true if the command is tracked (its trailing barrier may be folded). */
bool lagfx_a64g_bsync_pre(VkCommandBuffer cb, const uint64_t *reads, uint32_t nr, const uint64_t *writes, uint32_t nw);
/* After an executed blit command: the old trailing barrier, or nothing when the command was tracked in an active segment. */
void lagfx_a64g_blit_before_op(void);                    /* start of every dispatched blit command: forgets the previous command's announcement */
void lagfx_a64g_blit_after_op(VkCommandBuffer cb);
#endif

#endif
