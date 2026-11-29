/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — pipeline repro: a SYNTHETIC draw of a bundle's pipeline.
 * src/vulkan/repro_draw.h
 *
 * The repro runner (pipeline_repro.c) so far only REBUILT the pipeline. This adds the next stage: build -> targets -> one resource per descriptor binding -> record a
 * 3-vertex draw -> vkQueueSubmit -> bounded fence wait -> readback of colour 0. The verdicts are separate from the build result: "the pipeline builds" and "the draw completes" are
 * different facts. The inputs are SYNTHETIC (a 64x64 target, a covering triangle in every 16-byte vertex slot, zeroed buffers, a grey texture, zero push constants): a COMPLETED
 * draw here does NOT mean the guest's real draw would complete, and a hang / DEVICE_LOST here is a finding about this pipeline on this driver, not a reproduction of the guest's
 * recorded failure (which also depends on the real vertex / descriptor / texture / target state). Resources of a draw that did not complete are NOT destroyed.
 */
#ifndef LAGFX_VULKAN_REPRO_DRAW_H
#define LAGFX_VULKAN_REPRO_DRAW_H

#include "pipeline_bundle.h"

#ifdef LAGFX_HAVE_VULKAN
struct lagfx_vk_state;

typedef enum {
    LAGFX_RD_NOT_RUN = 0,
    LAGFX_RD_OK,             /* submit OK, fence signalled, readback done */
    LAGFX_RD_SKIPPED,        /* something this runner does not model (the report names it) */
    LAGFX_RD_BUILD_FAILED,   /* the pipeline did not build: no draw was attempted */
    LAGFX_RD_SUBMIT_FAILED,
    LAGFX_RD_FENCE_TIMEOUT,  /* submitted, the fence did not signal in time */
    LAGFX_RD_DEVICE_LOST
} lagfx_rd_verdict_t;

typedef struct { void (*emit)(void *user, const char *line); void *user; uint32_t timeout_ms; /* 0 = 10000 */ } lagfx_repro_draw_io_t;
typedef struct { lagfx_rd_verdict_t verdict; int32_t build_result, submit_result; uint32_t center_nonclear, out_known_mask /* bit k: attachment k's format is checked */, out_changed_mask /* bit k: attachment k differs from the clear colour */; /* 1 output changed, 0 every pixel is still the clear colour, 2 format not checked */ } lagfx_repro_draw_result_t;

uint32_t lagfx_repro_count_off_clear(const uint8_t *px, size_t npix, VkFormat fmt, int *known);
void lagfx_repro_draw(struct lagfx_vk_state *vk, const lagfx_bundle_t *b, VkPipelineLayout layout, VkDescriptorSetLayout dsl, const lagfx_repro_draw_io_t *io, lagfx_repro_draw_result_t *res);
#endif
#endif
