/* libapplegfx-vulkan — pre-built AIR-specialized fragment modules (the A2Xghfc uber-shader folded for one exact 52-byte Buffer0 config).
 * src/protocol/spec_fs.h
 *
 * The product path (arm64_exec_run.c prepare_pipeline) uses an entry ONLY when (1) the draw's ORIGINAL VkPipeline could not be built, (2) the pipeline's vertex / fragment
 * bitcode hashes equal the ones the module was specialized against, and (3) the 52 bytes of fragment buffer 0 read for this draw agree with the entry's config on every byte the specialization folded (its mask).
 * Anything else keeps the old failure path. Entries come from tools/spec-config (host-verified pixel-identical against the original module, lavapipe only).
 * SPDX-License-Identifier: MIT */
#ifndef LAGFX_SPEC_FS_H
#define LAGFX_SPEC_FS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LAGFX_SPECFS_CFG_BYTES 52u
/* cfg + mask: the entry matches a draw's 52 bytes when they agree with cfg on every byte where mask is 0xff (the bytes the specialization folded into constants; the module is the
 * same for any config that agrees there, because every other byte is still read from the buffer at run time). An all-zero mask never matches. canon = 1-based index of the first
 * entry that carries the identical SPIR-V: the pipeline's variant slot is keyed by it, so two configs with one module use one slot. */
typedef struct { const char *name; uint8_t cfg[LAGFX_SPECFS_CFG_BYTES]; uint8_t mask[LAGFX_SPECFS_CFG_BYTES]; unsigned canon; const uint32_t *spv; size_t spv_bytes; } lagfx_specfs_t;

/* the generated table (spec_fs_data.c); read it through the accessors below */
extern const lagfx_specfs_t lagfx_specfs_table[];
extern const unsigned       lagfx_specfs_count;
extern const uint64_t       lagfx_specfs_vs_hash, lagfx_specfs_fs_hash;

/* LAGFX_SPEC_FS=0 turns the fallback off (default on: it only ever acts on a draw whose original pipeline failed). */
bool lagfx_specfs_enabled(void);
/* The pipeline pair (lagfx_a64_hash64 of the vertex / fragment bitcode) the table was built for. */
bool lagfx_specfs_pair_known(uint64_t vs_hash, uint64_t fs_hash);
/* Index + 1 of the first entry whose config equals cfg[52] on all of the entry's masked bytes, 0 = none. */
unsigned lagfx_specfs_match(const uint8_t cfg[LAGFX_SPECFS_CFG_BYTES]);
/* Entry m (1-based, as lagfx_specfs_match returns it). */
const lagfx_specfs_t *lagfx_specfs_entry(unsigned m);
/* Number of entries / the pair they belong to (the generated table, or the test override). */
unsigned lagfx_specfs_n(void);
/* TEST HOOKS (unit tests only; nothing in the product sets them): replace the table; force every ORIGINAL pipeline build to fail so the fallback path runs on lavapipe. */
void lagfx_specfs_test_override(const lagfx_specfs_t *t, unsigned n, uint64_t vs_hash, uint64_t fs_hash);   /* t == NULL restores the generated table */
extern int lagfx_specfs_test_fail_original;
#endif
