/* Process-wide cache of RUNTIME-specialized fragment modules (src/air2spv/air_spec.h): the SPIR-V of a config-specialized uber fragment shader, keyed by the shader/pipeline
 * context and the config bytes the specialization depended on.
 *
 * An entry is {ctx, mask, masked cfg, SPIR-V}. It answers any later config that agrees with it on every byte where mask is 0xff (the bytes the specialization folded; every other
 * byte is still read from the buffer at run time), exactly as the pre-built table does (spec_fs.h). A failed / declined specialization is cached as an entry with an exact config
 * (full mask) and no SPIR-V, so a failing config is not translated again on every draw.
 *
 * Bounds: at most LAGFX_SPECRT_MAX_ENTRIES entries and LAGFX_SPECRT_MAX_BYTES of SPIR-V in total (one module is 7-14 KB, the 75 KB source module is not stored); least recently
 * used entries are evicted first. A SPIR-V larger than the byte cap is not stored. The cache holds copies only: no pointer to a pipeline, task or Vulkan object, so it is safe
 * across pipeline / task drop and re-creation (a guest task drop frees the pipeline objects, not these bytes); it is guarded by one mutex.
 * These two limits belong to this PROCESS-WIDE cache only. They are NOT the per-pipeline limit of 48 fragment-variant slots (A64_FS_VARIANTS, arm64_exec_run.c): a slot owns its VkShaderModule and is never freed by an
 * eviction here; an entry evicted here makes the next draw of that config translate again (the cache is how a slot's module identity is looked up), it does not make the pipeline use another slot; a pipeline with 48 slots
 * in use refuses a 49th module identity (counter spec_variant_full, draw skipped) however empty this cache is.
 * LAGFX_SPEC_RT=0 turns runtime specialization off (the only switch; default on: it only ever acts on a draw whose original pipeline failed).
 * SPDX-License-Identifier: MIT */
#ifndef LAGFX_SPEC_RT_H
#define LAGFX_SPEC_RT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LAGFX_SPECRT_CFG_MAX 64u
#define LAGFX_SPECRT_MAX_ENTRIES 24u
#define LAGFX_SPECRT_MAX_BYTES (1u << 20)

typedef struct { int status; uint64_t spv_hash; size_t spv_bytes; } lagfx_specrt_hit_t;   /* status: 1 module, 0 declined (specialization not applicable), -1 failed */

bool lagfx_specrt_enabled(void);
/* Look up cfg[len] under ctx. true = an entry applies (hit filled; when `copy` is non-NULL and the entry has SPIR-V, *copy = a malloc'ed copy the caller frees). Marks the entry used. */
bool lagfx_specrt_find(uint64_t ctx, const uint8_t *cfg, uint32_t len, lagfx_specrt_hit_t *hit, uint8_t **copy);
/* Store a result: status 1 with spv (copied; mask = the bytes the module depends on), status 0 / -1 without (the mask is ignored: an exact entry). false = not stored. */
bool lagfx_specrt_put(uint64_t ctx, const uint8_t *cfg, uint32_t len, const uint8_t *mask, int status, const uint8_t *spv, size_t spv_bytes);
/* Occupancy / evictions (tests, diagnostics). */
void lagfx_specrt_stats(unsigned *entries, size_t *bytes, uint64_t *evicted);
void lagfx_specrt_clear(void);
uint64_t lagfx_specrt_hash(const void *data, size_t n);   /* the module identity used for hit.spv_hash (FNV-1a 64) */
#endif
