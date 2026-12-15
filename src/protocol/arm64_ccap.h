/*
 * libapplegfx-vulkan — compute DISPATCH capture (diagnostic, observation only): what a compute kernel (e.g. VTMTSComputeFunction) was really given.
 * src/protocol/arm64_ccap.h. Format and env: docs/vtmts-capture-extension.md, arm64_capture.h (record kinds cap_ccfg / cap_cdisp / cap_cbuf / cap_ctex / cap_csnap / cap_csamp / cap_ccap_sum).
 *
 * OFF by default. Needs LAGFX_ARM64_EXEC=1, LAGFX_ARM64_COMPUTE=1, LAGFX_ARM64_DUMP=1 with an open LAGFX_ARM64_DUMP_DIR (it does NOT need LAGFX_ARM64_DUMP_DATA) and
 *   LAGFX_ARM64_DUMP_COMPUTE=vtmts | all | <substring>   which dispatches (kernel entry / function name contains it, case-insensitive; "vtmts" = "VTMTS"; "1" = "vtmts"; "all" = every dispatch; unset / "0" = off)
 *   LAGFX_ARM64_DUMP_COMPUTE_MAX=<bytes>        budget of FULL image snapshots / raw planes (default 128 MiB); beyond it a surface is captured as head + tail rows only
 *   LAGFX_ARM64_DUMP_COMPUTE_ROWS=<n>           rows of each band (default 64) of such a head / tail capture
 *   LAGFX_ARM64_DUMP_COMPUTE_ROWS_MAX=<bytes>   budget of the row bands (default 64 MiB)
 *   LAGFX_ARM64_DUMP_COMPUTE_BUF_MAX=<bytes>    bytes stored per buffer binding (default 64 KiB; the hash is of the stored bytes)
 *   LAGFX_ARM64_DUMP_COMPUTE_MARGIN=<K>         (default unset = off) over-budget DESTINATION snapshots = bottom K rows + right K columns instead of head / tail rows; 1 = K 32; repeated bands are not charged again
 *   LAGFX_ARM64_DUMP_COMPUTE_BUF_TOTAL=<bytes>  budget of all buffer bindings (default 32 MiB)
 * These budgets are SEPARATE from the render capture's (LAGFX_ARM64_DUMP_DATA_MAX_*): exhausting one never drops the other. Nothing here changes what executes: the capture only adds read-only GPU
 * copies into the exec's command buffer and writes files / index lines when the exec finished.
 */
#ifndef LAGFX_PROTOCOL_ARM64_CCAP_H
#define LAGFX_PROTOCOL_ARM64_CCAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "state.h"

/* ---- pure (no Vulkan) ---- */
/* LAGFX_ARM64_DUMP_COMPUTE as read now: 0 = off, 1 = a name filter (*filter = the substring), 2 = all. */
int lagfx_a64_ccap_mode(char *filter, size_t n);
/* true when `entry` / `fn` (either may be NULL / empty) match the filter of mode `mode` (2 = always). Case-insensitive substring. */
bool lagfx_a64_ccap_name_match(int mode, const char *filter, const char *entry, const char *fn);
/* LAGFX_ARM64_COMPUTE_SKIP_KERNEL=<substring>: diagnostic switch, the dispatches of a kernel whose entry / function name contains it (case-insensitive) are skipped and counted (reason skip_kernel_diag). Unset / empty = off. */
bool lagfx_a64_cmp_skip_kernel_match(const char *entry, const char *fn, char *filter_out, size_t n);

void lagfx_a64_ccap_reset(void);   /* a new run (called by lagfx_a64_capture_reset): budgets, ids and the cap_ccfg marker start over (no-op without Vulkan) */

#ifdef LAGFX_HAVE_VULKAN
#include "arm64_resources.h"

typedef struct lagfx_a64_ccap lagfx_a64_ccap_t;

typedef struct {
    const char *entry, *fn; uint64_t spv_hash, blob_hash, lib_hash; uint32_t pipe_ref, task, dispatch_type, ndesc_bind;
    uint64_t n[3], tg[3]; bool threads;          /* the raw dispatch record: threadgroup count (or thread count when threads) and threadgroup size */
} lagfx_a64_ccap_kernel_t;

enum { LAGFX_A64_CCAP_SRC_TABLE = 0, LAGFX_A64_CCAP_SRC_CONSTEXPR, LAGFX_A64_CCAP_SRC_DEFAULT_UNSET, LAGFX_A64_CCAP_SRC_DEFAULT_UNREADABLE, LAGFX_A64_CCAP_SRC_DEFAULT_CACHE_FULL, LAGFX_A64_CCAP_SRC_DEFAULT_STATE };
typedef struct {   /* what the executor used for one sampler binding */
    int source; uint32_t table_ref, raw_len, nraw; uint8_t raw[32]; bool decoded;
    uint32_t min_f, mag_f, mip_f, addr_u, addr_v, addr_w, border, unnorm, aniso; float lod_min, lod_max;   /* Vulkan values of the sampler that was bound (VkFilter / VkSamplerMipmapMode / VkSamplerAddressMode / VkBorderColor) */
} lagfx_a64_ccap_samp_t;

enum { LAGFX_A64_CCAP_ROLE_SAMPLED = 0, LAGFX_A64_CCAP_ROLE_STORED, LAGFX_A64_CCAP_ROLE_MVIEW4, LAGFX_A64_CCAP_ROLE_UNRESOLVED };

/* The compute capture context of this exec (created at the first wanted dispatch, owned by itself, written + freed by the exec's finish hook 3). NULL = capture off / no sink / not wanted. */
lagfx_a64_ccap_t *lagfx_a64_ccap_exec(lagfx_protocol_t *p, lagfx_a64_rexec_t *x, uint32_t task, const char *entry, const char *fn);
/* one dispatch (call before the executor decides anything about it); returns its index in this exec, -1 = not recorded (cap of dispatches per exec reached) */
int lagfx_a64_ccap_begin(lagfx_a64_ccap_t *c, const lagfx_a64_ccap_kernel_t *k);
void lagfx_a64_ccap_obs_buf(lagfx_a64_ccap_t *c, int d, uint32_t binding, uint32_t idx, uint32_t ref, lagfx_a64_obj_t *o, uint64_t off, bool writable, const char *note);
/* o NULL = the texture could not be made (role UNRESOLVED; the entry / shell descriptor are still described, note = why) */
void lagfx_a64_ccap_obs_tex(lagfx_a64_ccap_t *c, int d, uint32_t binding, uint32_t idx, uint32_t ref, lagfx_a64_obj_t *o, int role, const char *note);
void lagfx_a64_ccap_obs_samp(lagfx_a64_ccap_t *c, int d, uint32_t binding, uint32_t idx, const lagfx_a64_ccap_samp_t *s);
/* Snapshots BEFORE the dispatch (call right before it is recorded; also used for a skipped dispatch) / AFTER it (call after lagfx_a64_res_mapped_view_post). */
void lagfx_a64_ccap_pre(lagfx_a64_ccap_t *c, int d);
void lagfx_a64_ccap_post(lagfx_a64_ccap_t *c, int d);
void lagfx_a64_ccap_end(lagfx_a64_ccap_t *c, int d, bool ran, const char *reason);

/* tests: cumulative counters of this run */
typedef struct { uint64_t seen, recorded, ran, skipped, snap_full, snap_rows, snap_skipped, bytes_img, bytes_rows, bytes_buf, files_written, lost_execs, snap_dup; } lagfx_a64_ccap_stats_t;
void lagfx_a64_ccap_stats(lagfx_a64_ccap_stats_t *o);
#endif
#endif
