/*
 * libapplegfx-vulkan — lagfx_device_perf_snapshot(): a lock-free, read-only copy of counters the library already keeps (hold ledger, dirty-row write-back, framebuffer cache).
 * See the contract in include/libapplegfx-vulkan.h. Nothing here measures anything or changes what a drain does.
 *
 * LOCKS: none. Not the exec lock (a drain holds it across a fence wait of up to 2 s), not lagfx_mu (the shell's), not the render-cache mutex. Each field is one relaxed load.
 * Writers: the hold ledger cells are relaxed atomics; the write-back counters (diag2.exec.run.*) are plain uint64 increments by the single exec thread, read here with a relaxed
 * atomic load (no tearing on the 64-bit targets this library supports; a value may be a little behind). Teardown (lagfx_device_free) must not race this call.
 * SPDX-License-Identifier: MIT
 */
#include "../device.h"
#include "libapplegfx-vulkan.h"
#include "state.h"
#include "arm64_hold.h"
#include "arm64_resources.h"
#ifdef LAGFX_HAVE_VULKAN
#include "../vulkan/instance.h"
#include "../vulkan/render_pass.h"
#endif

#include <string.h>

/* the public phase / sub-phase indices are the ledger's, by construction */
_Static_assert((int)LAGFX_PERF_PH_COUNT == (int)LAGFX_HOLD_COUNT, "perf phase table must match lagfx_hold_phase_t");
_Static_assert((int)LAGFX_PERF_SUB_COUNT == (int)LAGFX_SUB_COUNT, "perf sub-phase table must match lagfx_sub_phase_t");
_Static_assert((int)LAGFX_PERF_PH_F_FREE == (int)LAGFX_HOLD_F_FREE && (int)LAGFX_PERF_PH_X_WAIT == (int)LAGFX_HOLD_X_WAIT && (int)LAGFX_PERF_PH_PIPE_FAIL == (int)LAGFX_HOLD_PIPE_FAIL, "phase order");
_Static_assert((int)LAGFX_PERF_SUB_EXEC_END == (int)LAGFX_SUB_EXEC_END, "sub-phase order");

#define RL(x) __atomic_load_n(&(x), __ATOMIC_RELAXED)

int lagfx_device_perf_snapshot(lagfx_device_t *device, lagfx_perf_snapshot_t *out) {
    if (!out) return -1;
    uint32_t cap = out->struct_size;
    if (cap < LAGFX_PERF_SNAPSHOT_MIN_SIZE) return -1;
    lagfx_perf_snapshot_t s;
    memset(&s, 0, sizeof s);
    s.version = LAGFX_PERF_SNAPSHOT_VERSION;

    lagfx_hold_stats_t h;
    lagfx_hold_get(&h);   /* relaxed loads of the ledger's atomics */
    for (int i = 0; i < LAGFX_HOLD_COUNT; i++) { s.phase_n[i] = h.ph[i].n; s.phase_ns[i] = h.ph[i].total_ns; s.phase_bytes[i] = h.ph[i].bytes; }
    for (int i = 0; i < LAGFX_SUB_COUNT; i++) { s.sub_n[i] = h.sub_n[i]; s.sub_ns[i] = h.sub_ns[i]; }
    s.pipe_create_n = h.ph[LAGFX_HOLD_PIPE_BUILD].n;
    s.pipe_fail_n = h.ph[LAGFX_HOLD_PIPE_FAIL].n;
    s.valid |= LAGFX_PERF_V_HOLD | LAGFX_PERF_V_SUB;

    if (lagfx_device_is_valid(device)) {
        lagfx_protocol_t *p = (lagfx_protocol_t *)device->protocol_state;
        if (p && lagfx_proto_arm64(p)) {
            const __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
            s.wb_count = RL(R->mapped_written_back);
            s.wb_bytes_actual = RL(R->mapped_bytes_down);
            s.wb_bytes_full_equiv = RL(R->wbd_down_equiv);
            s.wb_ns = h.ph[LAGFX_HOLD_F_WB].total_ns;
            s.valid |= LAGFX_PERF_V_WB;
            int mode = lagfx_a64_wbd_mode();
            s.wb_dirty_mode = (uint64_t)mode;
            s.valid |= LAGFX_PERF_V_WB_MODE;
            if (mode == 1 || mode == 2) {
                s.wb_rows_full_equiv = RL(R->wbd_rows_equiv);
                s.wb_rows_target = RL(R->wbd_rows_actual);
                s.valid |= LAGFX_PERF_V_WB_ROWS;
            }
            if (mode == 2) {   /* in mode 2 wbd_down_actual is the PROJECTION of the band copy; the real copies stay full (wb_bytes_actual) */
                s.wb_bytes_predicted = RL(R->wbd_down_actual);
                s.valid |= LAGFX_PERF_V_WB_PREDICTED;
            }
        }
#ifdef LAGFX_HAVE_VULKAN
        if (lagfx_vk_render_cache_counts_nolock(device->vk, &s.fb_created, &s.fb_reuse_hits, &s.fb_full)) s.valid |= LAGFX_PERF_V_FB;
#endif
    }

    s.struct_size = cap < (uint32_t)sizeof s ? cap : (uint32_t)sizeof s;
    memset(out, 0, cap);   /* the caller's whole struct: bytes beyond ours read 0, with their valid bits clear */
    memcpy(out, &s, s.struct_size);
    return 0;
}
