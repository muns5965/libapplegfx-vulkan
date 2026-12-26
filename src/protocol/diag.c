/*
 * libapplegfx-vulkan — command diagnostics. See diag.h. Logging and counters only.
 */
#include "../vulkan/filter_cubic.h"
#include "../vulkan/planar422.h"
#include "diag.h"
#include "seg_census.h"
#include "draw_diag.h"
#include "state.h"
#include "arm64_completion.h"
#include "arm64_compute.h"
#include "arm64_resources.h"
#include "arm64_blit_glue.h"
#include "arm64_capture.h"
#include "../device.h"
#include "../vulkan/instance.h"
#include "../vulkan/command.h"
#include "../vulkan/render_pass.h"
#include "../vulkan/caps.h"
#include "../vulkan/pipeline_build.h"
#include "../vulkan/sampler_cache.h"
#include "display_diag.h"
#include "gap_diag.h"
#include "gapwatch.h"
#include "redef_obs.h"
#include "../dispatchers/ring_common.h"
#include "gamma_diag.h"
#include "arm64_exec_decode.h"
#include "handlers/compute/task_translate.h"
#include "object_resolver.h"
#include "../air2spv/msaa_air_scan.h"
#include "../common/log.h"
#include "arm64_pipeline.h"   /* lagfx_a64_dep_cost_line */

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static const char *src_name(int src) { return src == LAGFX_DIAG_ROOT ? "root" : src == LAGFX_DIAG_COMPUTE ? "compute" : "display"; }

void lagfx_diag_note_0x44(lagfx_protocol_t *p, uint32_t chan, uint32_t task) {
    if (!p) return;
    if (chan < LAGFX_MAX_CHANNELS) { p->diag2.last44_task[chan] = task; p->diag2.last44_valid[chan] = 1; }
    p->diag2.last44_global_task = task; p->diag2.last44_global_seq = p->diag2.seq; p->diag2.last44_global_valid = 1;
}

/* First observer starts the clocks (several threads may race here): last_stats is stored BEFORE t0 is published, and only one thread's t0 wins.
 * Returns true if this call started them. */
static bool diag_init_clock(lagfx_protocol_t *p, uint64_t t) {
    if (__atomic_load_n(&p->diag2.t0_ns, __ATOMIC_ACQUIRE)) return false;
    uint64_t zero = 0;
    __atomic_store_n(&p->diag2.last_stats_ns, t, __ATOMIC_RELAXED);
    return __atomic_compare_exchange_n(&p->diag2.t0_ns, &zero, t, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
}

/* Status-returning diagnostic task read (gamma_diag.h). It follows the page-table geometry of the real path (lagfx_proto_arm64): 16 KiB pages / root pfn << 14 for arm64-vmapple,
 * the legacy 4 KiB reader only for x86. dd_read_region used to call lagfx_task_read_virtual unconditionally, which cannot translate anything on an arm64 device. */
int lagfx_gd_task_read(lagfx_protocol_t *p, uint32_t task_id, uint64_t va, uint32_t len, uint8_t *out) {
    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, task_id);
    if (!t || !out) return LAGFX_GD_RD_NO_TASK;
    if (!len) return LAGFX_GD_RD_OK;
    if (va + len < va) return LAGFX_GD_RD_UNMAPPED;
    const bool a64 = lagfx_proto_arm64(p);   /* the switch every real arm64 path uses */
    if (a64 ? lagfx_arm64_task_read(p, t, va, out, len) : lagfx_task_read_virtual(p, t, va, len, out)) return LAGFX_GD_RD_OK;
    /* Classify the failure with the same geometry: some page does not translate (unmapped), or all translate and the guest-physical read failed. */
    const uint64_t pg = a64 ? 0x4000u : 0x1000u;
    for (uint64_t cur = va; cur < va + len; cur = (cur & ~(pg - 1u)) + pg) {
        uint64_t gpa;
        if (!(a64 ? lagfx_arm64_task_translate(p, t, cur, &gpa) : lagfx_task_translate(p, t, cur, &gpa))) return LAGFX_GD_RD_UNMAPPED;
    }
    return LAGFX_GD_RD_PHYS_FAIL;
}
bool lagfx_gd_task_read_bool(lagfx_protocol_t *p, uint32_t task_id, uint64_t va, uint32_t len, uint8_t *out) { return lagfx_gd_task_read(p, task_id, va, len, out) == LAGFX_GD_RD_OK; }

static bool dd_read_region(lagfx_protocol_t *p, uint32_t task_id, uint64_t va, uint32_t len, uint8_t *out) {
    return lagfx_gd_task_read_bool(p, task_id, va, len, out);
}

static bool dd_owner(lagfx_protocol_t *p, uint64_t mapping, uint32_t *task) { return lagfx_a64_res_display_owner(p, mapping, task); }

void lagfx_diag_cmd(lagfx_protocol_t *p, int src, uint32_t chan, uint32_t rp, const uint8_t *raw, uint32_t length) {
    if (!p || !raw || length < 12u || src < 0 || src > 2) return;
    uint64_t t = now_ns();
    diag_init_clock(p, t);
    p->diag2.last_cmd_ns = t;
    uint64_t seq = ++p->diag2.seq;
    uint16_t op = (uint16_t)(raw[0] | raw[1] << 8);
    uint16_t arg8 = (uint16_t)(raw[2] | raw[3] << 8);
    uint32_t stamp = (uint32_t)raw[8] | (uint32_t)raw[9] << 8 | (uint32_t)raw[10] << 16 | (uint32_t)raw[11] << 24;
    p->diag2.src_cmds[src]++;
    uint64_t n = ++p->diag2.op_count[src][op & 0xff];
    if (src == LAGFX_DIAG_COMPUTE && op == 0x20) p->diag2.exec_20++;
    if (op == 0x43 || op == 0x45) p->diag2.exec_43_45++;
    lagfx_dd_set_reader(dd_read_region);
    lagfx_gd_set_reader(lagfx_gd_task_read);
    lagfx_dd_set_owner_lookup(dd_owner);
    lagfx_dd_note_cmd(p, src, chan, raw, length);   /* display diagnostics: counts / read-only captures, no effect on dispatch */
    lagfx_gapwatch_note_cmd(t, src, chan, op, stamp);   /* LAGFX_GAPWATCH=1 (default off): last command per channel for the gap sampler, nothing else */
    lagfx_gap_note_cmd(t, p->diag2.t0_ns, src, chan, seq, n, raw, length);   /* idle-gap diagnostics (default on; LAGFX_GAPDIAG=0 off): lines only, no effect on dispatch */
    lagfx_robs_cmd(p, t, p->diag2.t0_ns, src, chan, seq, n, raw, length);   /* full record after the first REDEFINE + last-64 ring (LAGFX_CMD_FULL_AFTER_REDEFINE, default ON, "0" off): lines only, before the sampling cut below */
    /* Bounded: the first 64 of each (source, opcode) and every 64th after that; root commands only the first 16. Counters above never stop. */
    uint64_t cap = src == LAGFX_DIAG_ROOT ? 16u : 64u;
    if (n > cap && (n % 64u) != 0u) return;
    char hex[3 * 64 + 8]; uint32_t shown = length < 64u ? length : 64u, o = 0;
    for (uint32_t i = 0; i < shown; i++) o += (uint32_t)snprintf(hex + o, sizeof hex - o, "%02x ", raw[i]);
    if (shown < length) snprintf(hex + o, sizeof hex - o, "...");
    LAGFX_LOG("diag cmd #%llu t=+%llums src=%s ch=%u rp=0x%x op=0x%04x n=%llu len=%u arg8=%u (barrier bytes %u) stamp=0x%08x raw: %s",
              (unsigned long long)seq, (unsigned long long)((t - p->diag2.t0_ns) / 1000000ull), src_name(src), chan, rp, op,
              (unsigned long long)n, length, arg8, (unsigned)arg8 * 8u, stamp, hex);
}

void lagfx_diag_stats(lagfx_protocol_t *p, uint64_t t, bool final);

/* g7-ring-state: is the silence the guest's or the host's? Per channel 1..4 the FIFO read/write pointers (pending = bytes the guest queued that the host has not consumed),
 * plus what could make the host hold a command (barrier / pipeline-build / exec-resource hold), the GPU fault flag and the interrupt count. Logging only, read-only.
 * Printed once at the end of the run and, while the guest has been silent for 20 s, at most 6 times (one per stats interval). */
static void lagfx_diag_ring_state(lagfx_protocol_t *p, uint64_t age_cmd_ms, bool final) {
    static _Atomic unsigned printed;
    if (!final) {
        if (age_cmd_ms < 20000ull) return;
        if (atomic_fetch_add(&printed, 1u) >= 6u) return;
    }
    char ln[600]; size_t o = 0;
    o += (size_t)snprintf(ln, sizeof ln, "g7-ring-state: %s last_command_age_ms=%llu", final ? "final" : "silent", (unsigned long long)age_cmd_ms);
    for (uint32_t ch = 1; ch <= 4u && o + 90 < sizeof ln; ch++) {
        uint64_t dg = 0, pg = 0; uint32_t wp = 0, rp = 0;
        if (lagfx_ring_fifo_descriptor_read(p, ch, &dg, &wp, &rp, &pg))
            o += (size_t)snprintf(ln + o, sizeof ln - o, " ch%u[rp=0x%x wp=0x%x pending=0x%x]", ch, rp, wp, (unsigned)(wp - rp));
        else
            o += (size_t)snprintf(ln + o, sizeof ln - o, " ch%u[no_descriptor]", ch);
    }
    snprintf(ln + o, sizeof ln - o, " held_chan_mask=0x%x pipe_wait_mask=0x%x pipe_inflight=%u res_pending=%d gpu_faulted=%d irq_raised=%llu unknown_opcodes=%llu holds_total=%llu pipe_wait_timeouts=%llu",
             (unsigned)p->a64_held_chan_mask, (unsigned)p->a64_pipe_wait_mask, (unsigned)lagfx_a64_exec_pipe_inflight(p), (int)lagfx_a64_res_is_pending(p),
             (int)lagfx_arm64_gpu_faulted(p), (unsigned long long)p->diag2.irq_raised, (unsigned long long)p->unknown_opcode_count,
             (unsigned long long)p->diag2.exec.run.held, (unsigned long long)p->diag2.exec.run.pipe_wait_timeouts);
    fprintf(stderr, "%s\n", ln);
    LAGFX_LOG("%s", ln);
}


/* Gap watch collector (gapwatch.c): READ-ONLY accessors of the state the existing g7-ring-state / g7-gpu-idle lines already read, plus a 4-byte read of each channel's stamp cell. */
static void gapwatch_fill(void *ctx, lagfx_gapwatch_snap_t *s) {
    lagfx_protocol_t *p = (lagfx_protocol_t *)ctx;
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    s->mmio_reads = p->diag2.mmio_reads, s->mmio_writes = p->diag2.mmio_writes, s->cmd_seq = p->diag2.seq, s->irq_raised = p->diag2.irq_raised;
    s->total_completed = p->total_cmds_completed, s->last_completed_stamp = p->last_completed_stamp;
    s->pending_stamps = (uint32_t)atomic_load_explicit(&p->pending_stamps_bitmask, memory_order_relaxed);
    s->pending_displays = (uint32_t)atomic_load_explicit(&p->pending_displays_bitmask, memory_order_relaxed);
    s->held_chan_mask = (uint32_t)p->a64_held_chan_mask, s->pipe_wait_mask = (uint32_t)p->a64_pipe_wait_mask;
    s->pipe_inflight = lagfx_a64_exec_pipe_inflight(p), s->deferred = lagfx_a64_exec_deferred_count(p);
    s->res_pending = lagfx_a64_res_is_pending(p), s->gpu_faulted = lagfx_arm64_gpu_faulted(p);
    uint64_t lp = __atomic_load_n(&p->diag2.last_poll_ns, __ATOMIC_RELAXED), t = now_ns();
    s->last_poll_age_ms = lp && t > lp ? (t - lp) / 1000000ull : 0;
    lagfx_arm64_cq_stats_t q; lagfx_arm64_cq_stats(p, &q);
    s->cq_ok = q.ok, s->cq_failed_pre = q.failed_pre, s->cq_hard_timeouts = q.hard_timeouts;
    for (uint32_t ch = 1; ch <= 4u; ch++) {
        uint64_t dg = 0, pg = 0; uint32_t wp = 0, rp = 0;
        if (lagfx_ring_fifo_descriptor_read(p, ch, &dg, &wp, &rp, &pg)) s->ch[ch].ring_ok = true, s->ch[ch].rp = rp, s->ch[ch].wp = wp;
        uint32_t cell = 0;
        if (p->ring_base_pfn && dev && dev->desc.shell.read_memory && dev->desc.shell.read_memory(dev->desc.shell.opaque, lagfx_pfn_to_gpa(p, p->ring_base_pfn) + ch * 4u, 4, &cell))
            s->ch[ch].cell_ok = true, s->ch[ch].cell = cell;
    }
}
static void gapwatch_tick(lagfx_protocol_t *p, uint64_t t) {
    lagfx_robs_tick(p, t);   /* gap-start ring dump + census while the guest is silent (lines only) */
    if (lagfx_gapwatch_enabled()) lagfx_gapwatch_tick(t, p->diag2.last_cmd_ns, gapwatch_fill, p);
}

void lagfx_diag_mmio_at(lagfx_protocol_t *p, uint32_t offset, bool is_write) {
    if (p && lagfx_gapwatch_enabled()) lagfx_gapwatch_note_mmio(now_ns(), offset, is_write);
    lagfx_diag_mmio(p, is_write);
}

void lagfx_diag_gapwatch_redef(lagfx_protocol_t *p, int phase, const void *task_entry, uint64_t new_root_pfn) {
    const lagfx_task_entry_t *t = (const lagfx_task_entry_t *)task_entry;
    if (!p || !t || !lagfx_gapwatch_enabled()) return;
    lagfx_gapwatch_redef_t r; memset(&r, 0, sizeof r);
    uint32_t live = 0; lagfx_a64_exec_object_counts(p, &live, NULL, NULL);
    r.task = t->id, r.lists_set = t->lists_set, r.lists_fallback = t->lists_fallback, r.active_objects = (uint32_t)t->active_objects.count, r.objects_len = t->objects_len, r.placement_len = t->placement_len;
    r.root_pfn = t->root_page_pfn, r.new_root_pfn = new_root_pfn, r.objects_addr = t->objects_addr, r.placement_addr = t->placement_addr, r.a64_live_objects = live;
    r.pending_stamps = (uint32_t)atomic_load_explicit(&p->pending_stamps_bitmask, memory_order_relaxed), r.held_chan_mask = (uint32_t)p->a64_held_chan_mask;
    lagfx_gapwatch_redef(now_ns(), phase, &r);
}

void lagfx_diag_mmio(lagfx_protocol_t *p, bool is_write) {
    if (!p) return;
    /* two vCPU threads can arrive here: relaxed atomics keep the counts honest */
    if (is_write) __atomic_fetch_add(&p->diag2.mmio_writes, 1, __ATOMIC_RELAXED); else __atomic_fetch_add(&p->diag2.mmio_reads, 1, __ATOMIC_RELAXED);
    /* The clock is looked at only every 256th access. */
    if (((p->diag2.mmio_reads + p->diag2.mmio_writes) & 0xffu) != 0u) return;
    uint64_t t = now_ns();
    p->diag2.last_mmio_ns = t;
    if (diag_init_clock(p, t)) return;
    gapwatch_tick(p, t);
    lagfx_diag_stats(p, t, false);
}

void lagfx_diag_tick(lagfx_protocol_t *p) {
    if (!p || !p->diag2.t0_ns) return;   /* nothing seen yet */
    uint64_t t = now_ns();
    gapwatch_tick(p, t);
    lagfx_diag_stats(p, t, false);
}

void lagfx_diag_final(lagfx_protocol_t *p) {
    if (!p || !p->diag2.t0_ns) return;
    lagfx_robs_final(p, now_ns());   /* ring dump + census + totals (lines only) */
    lagfx_diag_stats(p, now_ns(), true);
}

/* Statistics block. Timer/teardown callers are why this is not tied to guest MMIO any more: an idle guest (WFI) makes no MMIO accesses. */
void lagfx_diag_stats(lagfx_protocol_t *p, uint64_t t, bool final) {
    uint64_t last = __atomic_load_n(&p->diag2.last_stats_ns, __ATOMIC_RELAXED);
    if (!final) {
        if (t <= last || t - last < 10ull * 1000000000ull) return;   /* t <= last: another thread already stored a newer stamp — never underflow */
        /* only one of several callers (two vCPU threads + timer) prints for a given interval */
        if (!__atomic_compare_exchange_n(&p->diag2.last_stats_ns, &last, t, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) return;
    } else {
        __atomic_store_n(&p->diag2.last_stats_ns, t, __ATOMIC_RELAXED);
        LAGFX_LOG("g7-gpu-final: cumulative statistics at VM end follow (log_bytes=%llu log_write_errors=%llu; the log has no size limit of its own)",
                  (unsigned long long)lagfx_log_bytes_written(), (unsigned long long)lagfx_log_write_errors());
    }
    char line[2400], tags[400];
    if (final && lagfx_wba_audit((lagfx_wba_t *)&p->diag2.exec.wba)) { char wl[1800]; lagfx_wba_format_line((lagfx_wba_t *)&p->diag2.exec.wba, wl, sizeof wl, 0, true); LAGFX_LOG("%s", wl); }   /* LAGFX_WB_AUDIT=1: totals once at the end */
    const __typeof__(p->diag2.exec) *X = &p->diag2.exec;
    {   /* up to 24 busiest inner tags as type:tag=count (cumulative) */
        static const char tn[4] = {'0', '1', '2', '4'};
        size_t o = 0; bool used[4][512] = {{false}};
        tags[0] = 0;
        for (int n = 0; n < 24; n++) {
            int br = -1, bt = -1; uint64_t bc = 0;
            for (int r = 0; r < 4; r++) for (int g = 0; g < 512; g++) if (!used[r][g] && X->tag_hist[r][g] > bc) bc = X->tag_hist[r][g], br = r, bt = g;
            if (br < 0 || o + 24 >= sizeof tags) break;
            used[br][bt] = true;
            o += (size_t)snprintf(tags + o, sizeof tags - o, "%st%c:%d=%llu", n ? " " : "", tn[br], bt, (unsigned long long)bc);
        }
    }
    uint64_t age_cmd = p->diag2.last_cmd_ns ? (t - p->diag2.last_cmd_ns) / 1000000ull : 0;
    if (p->diag2.last_cmd_ns) lagfx_diag_ring_state(p, age_cmd, final);
    snprintf(line, sizeof line,
             "g7-gpu: t=+%llus mmio_reads=%llu mmio_writes=%llu root_commands=%llu compute_commands=%llu display_commands=%llu unknown_commands=%llu "
             "exec20=%llu exec43_45=%llu display_submits=%llu display_submit_no_object=%llu display_submit_index_ignored=%llu display_submit_rendered=%llu "
             "irq_raised=%llu last_command_age_ms=%llu log_bytes=%llu log_write_errors=%llu "
             "ignored_known=%llu exec_received=%llu exec_decoded=%llu exec_decode_failed=%llu exec_bad_size=%llu exec_read_failed=%llu exec_bad_seg=%llu exec_no_task=%llu "
             "exec_bufs=%llu exec_bytes=%llu exec_capped=%llu exec_clamped=%llu exec_tail_bytes=%llu seg_t0=%llu seg_t1=%llu seg_t2=%llu seg_t4=%llu seg_t5=%llu seg_other=%llu "
             "seg_cont=%llu seg_more=%llu exec_res=%llu res_f1=%llu res_f2=%llu res_f4=%llu res_fhi=%llu res_noobj=%llu exec_inner=%llu exec_inner_bad=%llu tags[%s]",
             (unsigned long long)((t - p->diag2.t0_ns) / 1000000000ull), (unsigned long long)p->diag2.mmio_reads, (unsigned long long)p->diag2.mmio_writes,
             (unsigned long long)p->diag2.src_cmds[0], (unsigned long long)p->diag2.src_cmds[1], (unsigned long long)p->diag2.src_cmds[2],
             (unsigned long long)p->unknown_opcode_count, (unsigned long long)p->diag2.exec_20, (unsigned long long)p->diag2.exec_43_45,
             (unsigned long long)p->diag2.display_submits, (unsigned long long)p->diag2.display_submit_skipped_null,
             (unsigned long long)p->diag2.display_submit_ignored_index, (unsigned long long)p->diag2.display_submit_rendered,
             (unsigned long long)p->diag2.irq_raised, (unsigned long long)age_cmd,
             (unsigned long long)lagfx_log_bytes_written(), (unsigned long long)lagfx_log_write_errors(),
             (unsigned long long)p->diag2.ignored_known, (unsigned long long)X->received, (unsigned long long)X->decoded, (unsigned long long)X->failed,
             (unsigned long long)X->bad_size, (unsigned long long)X->read_failed, (unsigned long long)X->bad_seg, (unsigned long long)X->no_task,
             (unsigned long long)X->bufs, (unsigned long long)X->bytes_read, (unsigned long long)X->bytes_capped, (unsigned long long)X->seg_clamped,
             (unsigned long long)X->tail_bytes, (unsigned long long)X->seg_t[0], (unsigned long long)X->seg_t[1], (unsigned long long)X->seg_t[2],
             (unsigned long long)X->seg_t[4], (unsigned long long)X->seg_t[5], (unsigned long long)X->seg_other, (unsigned long long)X->seg_cont,
             (unsigned long long)X->seg_more, (unsigned long long)X->res, (unsigned long long)X->res_flag[0], (unsigned long long)X->res_flag[1],
             (unsigned long long)X->res_flag[2], (unsigned long long)X->res_flag_hi, (unsigned long long)X->obj_missing, (unsigned long long)X->inner,
             (unsigned long long)X->inner_bad, tags);
    fprintf(stderr, "%s\n", line);
    LAGFX_LOG("%s", line);
    #define DBC(f) ((unsigned long long)atomic_load_explicit(&p->f, memory_order_relaxed))
    if (p->diag2.disp.op_setpage || p->diag2.disp.op_ack || p->diag2.disp.op_swap || DBC(db_reads) || DBC(sig_total)) {   /* also when the guest only polls the doorbell */   /* arm64 display ops, stage by stage (display_submit_rendered is the legacy vchan path only) */
        const __typeof__(p->diag2.disp) *D = &p->diag2.disp;
        snprintf(line, sizeof line, "g7-gpu-display: op_setpage=%llu op_ack=%llu op_swap=%llu swap_short=%llu surface_resolved=%llu surface_unresolved=%llu gpu_content=%llu written_back=%llu gpu_unwritten=%llu handed_to_shell=%llu not_handed=%llu swap_events=%llu db_reads=%llu db_nonzero=%llu db_bit0=%llu db_bit1=%llu db_bit2=%llu db_bit3=%llu sig_total=%llu sig_bit0=%llu sig_bit1=%llu sig_bit2=%llu sig_bit3=%llu",
                 (unsigned long long)D->op_setpage, (unsigned long long)D->op_ack, (unsigned long long)D->op_swap, (unsigned long long)D->swap_short, (unsigned long long)D->surface_resolved,
                 (unsigned long long)D->surface_unresolved, (unsigned long long)D->gpu_content, (unsigned long long)D->written_back, (unsigned long long)D->gpu_unwritten,
                 (unsigned long long)D->handed_to_shell, (unsigned long long)D->not_handed, (unsigned long long)X->run.swap_events,
                 DBC(db_reads), DBC(db_nonzero), DBC(db_bit[0]), DBC(db_bit[1]), DBC(db_bit[2]), DBC(db_bit[3]),
                 DBC(sig_total), DBC(sig_bit[0]), DBC(sig_bit[1]), DBC(sig_bit[2]), DBC(sig_bit[3]));
        fprintf(stderr, "%s\n", line);
        LAGFX_LOG("%s", line);
    }
    {   /* arm64 deferred completion + GPU wait failures (separate line: the line above keeps its format) */
        uint64_t wt = 0, wf = 0, sf = 0;
        lagfx_arm64_cq_stats_t q;
        lagfx_arm64_cq_stats(p, &q);
        lagfx_vk_gpu_fail_stats(&wt, &wf, &sf);
        if (p->a64cq || wt || wf || sf || X->run.mapped_written_back) {
            snprintf(line, sizeof line, "g7-gpu-sync: cq_ok=%llu cq_failed_pre=%llu cq_fault_completed=%llu cq_fault_rejected=%llu cq_slow=%llu cq_hard_timeouts=%llu barrier_holds=%llu barrier_drains=%llu barrier_timeouts=%llu barrier_pipe_holds=%llu fault=%d cq_pending=%llu vk_wait_timeouts=%llu vk_wait_failed=%llu vk_submit_failed=%llu mapped_written_back=%llu mapped_bytes_down=%llu",
                     (unsigned long long)q.ok, (unsigned long long)q.failed_pre, (unsigned long long)q.fault_completed, (unsigned long long)q.fault_rejected,
                     (unsigned long long)q.slow, (unsigned long long)q.hard_timeouts, (unsigned long long)q.barrier_holds, (unsigned long long)q.barrier_drains, (unsigned long long)q.barrier_timeouts, (unsigned long long)q.barrier_pipe_holds, (int)q.fault, (unsigned long long)lagfx_arm64_cq_pending(p),
                     (unsigned long long)wt, (unsigned long long)wf, (unsigned long long)sf, (unsigned long long)X->run.mapped_written_back, (unsigned long long)X->run.mapped_bytes_down);
            {   /* dirty-row write-back (LAGFX_WB_DIRTY): appended to the same line; actual == equiv with the switch off (mode 2: actual is the projection, the copies stay full) */
                size_t n = strlen(line);
                const char *wbe = getenv("LAGFX_WB_DIRTY");
                n += (size_t)snprintf(line + n, sizeof line - n, " wb_dirty=%s bytes_down_full_equiv=%llu bytes_down_actual=%llu bytes_img_full_equiv=%llu bytes_img_actual=%llu wbd_rows_full_equiv=%llu wbd_rows_actual=%llu wbd_bands=%llu wbd_full=%llu wbd_full_cover=%llu wbd_skip_clean=%llu wbd_violations=%llu wbd_full_why=",
                                      wbe && wbe[0] ? wbe : "0", (unsigned long long)X->run.wbd_down_equiv, (unsigned long long)X->run.wbd_down_actual, (unsigned long long)X->run.wbd_img_equiv, (unsigned long long)X->run.wbd_img_actual,
                                      (unsigned long long)X->run.wbd_rows_equiv, (unsigned long long)X->run.wbd_rows_actual, (unsigned long long)X->run.wbd_bands, (unsigned long long)X->run.wbd_full, (unsigned long long)X->run.wbd_full_cover,
                                      (unsigned long long)X->run.wbd_skip_clean, (unsigned long long)X->run.wbd_violations);
                for (unsigned k = 1; k < 16u && n + 40u < sizeof line; k++) if (X->run.wbd_full_why[k]) n += (size_t)snprintf(line + n, sizeof line - n, "%s%s:%llu", k > 1u && line[n - 1] != '=' ? "," : "", lagfx_a64_wbd_why_name(k), (unsigned long long)X->run.wbd_full_why[k]);
                if (line[n - 1] == '=') snprintf(line + n, sizeof line - n, "-");
                n = strlen(line);
                n += (size_t)snprintf(line + n, sizeof line - n, " full_copy_bytes_by_reason=");   /* bytes (not counts) of the whole-surface copies, per reason: what an optimisation can actually save */
                { const size_t b0 = n; for (unsigned k = 1; k < 16u && n + 48u < sizeof line; k++) if (X->run.wbd_full_why_bytes[k]) n += (size_t)snprintf(line + n, sizeof line - n, "%s%s:%llu", n > b0 ? "," : "", lagfx_a64_wbd_why_name(k), (unsigned long long)X->run.wbd_full_why_bytes[k]); if (n == b0) snprintf(line + n, sizeof line - n, "-"); }
                n = strlen(line);   /* LAGFX_WB_DIRTY_DIFF=1: full copies narrowed to the rows that differ from what the last write-back left in the guest pages */
                n += (size_t)snprintf(line + n, sizeof line - n, " wbd_diff=%s wbd_diff_copies=%llu wbd_diff_rows_total=%llu wbd_diff_rows_written=%llu wbd_diff_bytes_saved=%llu", getenv("LAGFX_WB_DIRTY_DIFF") && getenv("LAGFX_WB_DIRTY_DIFF")[0] == '1' ? "1" : "0",
                                      (unsigned long long)X->run.wbd_diff_copies, (unsigned long long)X->run.wbd_diff_rows_total, (unsigned long long)X->run.wbd_diff_rows_written, (unsigned long long)X->run.wbd_diff_bytes_saved);
                { const char *g1e = getenv("LAGFX_WB_G1"); n = strlen(line);   /* G1 counters (LAGFX_WB_G1=1): skipped copies and the reasons the full copy stayed */
                  n += (size_t)snprintf(line + n, sizeof line - n, " g1=%s g1_skipped=%llu g1_skipped_bytes=%llu g1_recheck_changed=%llu g1_fallback_reason=", g1e && g1e[0] == '1' ? "1" : "0", (unsigned long long)X->run.g1_skipped, (unsigned long long)X->run.g1_skipped_bytes, (unsigned long long)X->run.g1_recheck_changed);
                  const size_t b1 = n;
                  for (unsigned k = 1; k < 12u && n + 48u < sizeof line; k++) if (X->run.g1_fallback[k]) n += (size_t)snprintf(line + n, sizeof line - n, "%s%s:%llu", n > b1 ? "," : "", lagfx_a64_g1_why_name(k), (unsigned long long)X->run.g1_fallback[k]);
                  if (n == b1) snprintf(line + n, sizeof line - n, "-"); }
            }
            fprintf(stderr, "%s\n", line);
            LAGFX_LOG("%s", line);
        }
    }
    if (p->a64cq) {   /* stall triage, lock-free: completions == commands plus an old last poll means an idle guest, not a stuck queue */
        uint64_t lp = __atomic_load_n(&p->diag2.last_poll_ns, __ATOMIC_RELAXED);
        snprintf(line, sizeof line, "g7-gpu-idle: last_poll_age_ms=%llu last_cmd_age_ms=%llu held_chan_mask=0x%x held_exec_mask=0x%x drain_depth=%u display_cause_pending=0x%x stamp_pending=0x%x",
                 (unsigned long long)(lp && t > lp ? (t - lp) / 1000000ull : 0), (unsigned long long)age_cmd,
                 (unsigned)lagfx_arm64_held_channels(p), (unsigned)p->a64_held_chan_mask, (unsigned)p->a64_drain_depth,
                 (unsigned)atomic_load_explicit(&p->pending_displays_bitmask, memory_order_relaxed), (unsigned)atomic_load_explicit(&p->pending_stamps_bitmask, memory_order_relaxed));
        fprintf(stderr, "%s\n", line);
        LAGFX_LOG("%s", line);
    }
    if (X->run.execs) {   /* ARM64 render exec extensions (draw variants, sampler fidelity, misaligned buffer binds, no-op tags) */
        const __typeof__(X->run) *R = &X->run;
        char el[1600];
        snprintf(el, sizeof el,
                 "g7-gpu-ext: draw[instanced=%llu base=%llu wide=%llu indirect=%llu indirect_bad=%llu zero=%llu] noop[hint=%llu fence=%llu barrier_partial=%llu] "
                 "sampler[compare_ignored=%llu unnorm_applied=%llu mirror_clamp_approx=%llu lod_binds=%llu lod_dropped=%llu] buf[gathered=%llu gather_failed=%llu range_clamped=%llu writable_skipped=%llu] storage_img_unsupported=%llu vs_tex_binds=%llu unnorm_lod0=%llu unnorm_skipped=%llu gather_why[nomap=%llu range=%llu cache=%llu scratch=%llu budget=%llu] gather[bytes=%llu reused=%llu] no_pipeline_why[none=%llu unresolved=%llu build=%llu bind=%llu] linear_stale=%llu tex_prepared=%llu cxs_binds=%llu tex3d_binds=%llu tex_dim_mismatch=%llu",
                 (unsigned long long)R->ext_draw_instanced, (unsigned long long)R->ext_draw_base, (unsigned long long)R->ext_draw_wide, (unsigned long long)R->ext_draw_indirect,
                 (unsigned long long)R->ext_draw_indirect_bad, (unsigned long long)R->ext_draw_zero, (unsigned long long)R->ext_noop_hint, (unsigned long long)R->ext_noop_fence,
                 (unsigned long long)R->ext_barrier, (unsigned long long)R->ext_samp_compare, (unsigned long long)R->ext_samp_unnorm, (unsigned long long)R->ext_samp_mirror_clamp,
                 (unsigned long long)R->ext_samp_lod_binds, (unsigned long long)R->ext_samp_lod_dropped, (unsigned long long)R->ext_gathered, (unsigned long long)R->ext_gather_failed,
                 (unsigned long long)R->ext_range_clamped, (unsigned long long)R->ext_wsb_skipped, (unsigned long long)R->ext_storage_img_unsupported,
                 (unsigned long long)R->ext_vs_tex_binds, (unsigned long long)R->ext_unnorm_lod0, (unsigned long long)R->ext_unnorm_skipped,
                 (unsigned long long)R->ext_gather_why[0], (unsigned long long)R->ext_gather_why[1], (unsigned long long)R->ext_gather_why[2], (unsigned long long)R->ext_gather_why[3], (unsigned long long)R->ext_gather_why[4], (unsigned long long)R->ext_gather_bytes, (unsigned long long)R->ext_gather_reused,
                 (unsigned long long)R->no_pipeline_why[0], (unsigned long long)R->no_pipeline_why[1], (unsigned long long)R->no_pipeline_why[2], (unsigned long long)R->no_pipeline_why[3], (unsigned long long)X->pipe.desc_linear_stale, (unsigned long long)R->ext_tex_prepared,
                 (unsigned long long)R->ext_cxs_binds, (unsigned long long)R->ext_tex3d_binds, (unsigned long long)R->ext_tex_dim_mismatch);
        fprintf(stderr, "%s\n", el);
        LAGFX_LOG("%s", el);
        lagfx_sampler_diag_t sd;
        lagfx_sampler_diag_get(&sd);
        snprintf(el, sizeof el,
                 "g7-gpu-cxs: cxs_state_builds[bicubic_as_linear=%llu clamp_zero_as_border=%llu addr_outside_table=%llu filter_outside_table=%llu mip_outside_table=%llu compare_field_not8=%llu] cxs_testpath_state_builds[unnorm_illegal_addr=%llu] cxs_log[distinct_words_logged=%llu words_log_suppressed=%llu] rt_sampler_objs[addr_out_of_range=%llu mip_out_of_range=%llu]",
                 (unsigned long long)sd.cxs_state_builds_bicubic_as_linear, (unsigned long long)sd.cxs_state_builds_clamp_zero_as_border, (unsigned long long)sd.cxs_state_builds_addr_outside_table, (unsigned long long)sd.cxs_state_builds_filter_outside_table,
                 (unsigned long long)sd.cxs_state_builds_mip_outside_table, (unsigned long long)sd.cxs_state_builds_compare_field_not8, (unsigned long long)sd.cxs_testpath_state_builds_unnorm_illegal_addr, (unsigned long long)sd.cxs_distinct_words_logged, (unsigned long long)sd.cxs_words_log_suppressed,
                 (unsigned long long)R->ext_samp_addr_unknown, (unsigned long long)R->ext_samp_mip_unknown);
        fprintf(stderr, "%s\n", el);
        LAGFX_LOG("%s", el);
        snprintf(el, sizeof el,
                 "g7-gpu-unnorm: draws[rewritten=%llu unused_not_skipped=%llu skipped=%llu] variants[built=%llu failed=%llu] uses[implicit_to_lod0=%llu bias_dropped=%llu offset_folded=%llu explicit_kept=%llu grad_kept=%llu gather_kept=%llu unresolved=%llu] "
                 "unsupported[dref=%llu proj=%llu sparse=%llu image_dim=%llu other=%llu] samp_filter_unknown=%llu tex_view_base_only[mips=%llu layers=%llu] tex_views[mip_chain=%llu array=%llu]",
                 (unsigned long long)R->ext_unnorm_lod0, (unsigned long long)R->ext_unnorm_unused, (unsigned long long)R->ext_unnorm_skipped, (unsigned long long)R->ext_unnorm_variants, (unsigned long long)R->ext_unnorm_variant_fail,
                 (unsigned long long)R->ext_unnorm_use_implicit0, (unsigned long long)R->ext_unnorm_use_bias_dropped, (unsigned long long)R->ext_unnorm_use_offset_folded, (unsigned long long)R->ext_unnorm_use_explicit_kept,
                 (unsigned long long)R->ext_unnorm_use_grad_kept, (unsigned long long)R->ext_unnorm_use_gather_kept, (unsigned long long)R->ext_unnorm_use_unresolved,
                 (unsigned long long)R->ext_unnorm_unsup[0], (unsigned long long)R->ext_unnorm_unsup[1], (unsigned long long)R->ext_unnorm_unsup[2], (unsigned long long)R->ext_unnorm_unsup[3], (unsigned long long)R->ext_unnorm_unsup[4],
                 (unsigned long long)R->ext_samp_filter_unknown, (unsigned long long)R->ext_tex_mips_base_only, (unsigned long long)R->ext_tex_layers_base_only,
                 (unsigned long long)R->ext_tex_mip_views, (unsigned long long)R->ext_tex_array_views);
        fprintf(stderr, "%s\n", el);
        LAGFX_LOG("%s", el);
        if (lagfx_cubic_optin() || R->ext_cubic_requested) {   /* the opt-in cubic path (LAGFX_CUBIC=1); silent without it */
            snprintf(el, sizeof el, "g7-gpu-cubic: optin=%d requested=%llu used=%llu fallback_linear[no_ext=%llu no_format=%llu no_viewtype=%llu no_combo=%llu] (value 2 = bicubic is INFER; the kernel / Adreno result are NOT verified)",
                     lagfx_cubic_optin() ? 1 : 0, (unsigned long long)R->ext_cubic_requested, (unsigned long long)R->ext_cubic_used, (unsigned long long)R->ext_cubic_fallback[LAGFX_CUBIC_NO_EXT],
                     (unsigned long long)R->ext_cubic_fallback[LAGFX_CUBIC_NO_FORMAT], (unsigned long long)R->ext_cubic_fallback[LAGFX_CUBIC_NO_VIEWTYPE], (unsigned long long)R->ext_cubic_fallback[LAGFX_CUBIC_NO_COMBO]);
            fprintf(stderr, "%s\n", el);
            LAGFX_LOG("%s", el);
        }
    }
    lagfx_a64_res_life_log(p);
    { char ol[640]; if (lagfx_a64_res_worig_line(ol, sizeof ol) > 0) LAGFX_LOG("%s", ol); if (lagfx_a64_dep_cost_line(ol, sizeof ol) > 0) LAGFX_LOG("%s", ol); }
    if (X->run.execs) {   /* ARM64 render execution (LAGFX_ARM64_EXEC=1): totals, then the per-tag outcome of every tag seen */
        const __typeof__(X->run) *R = &X->run;
        char rl[2400], tg[900];
        size_t o = 0;
        tg[0] = 0;
        for (int g = 0; g < 512 && o + 40 < sizeof tg; g++)
            if (R->tag_done[g] || R->tag_partial[g] || R->tag_unsup[g])
                o += (size_t)snprintf(tg + o, sizeof tg - o, "%s%d=%llu/%llu/%llu", o ? " " : "", g, (unsigned long long)R->tag_done[g],
                                      (unsigned long long)R->tag_partial[g], (unsigned long long)R->tag_unsup[g]);
        snprintf(rl, sizeof rl,
                 "g7-gpu-run: execs=%llu passes=%llu draws=%llu draws_skipped=%llu submits=%llu submit_failed=%llu submit_pending=%llu seg_render=%llu seg_unsupported=%llu no_vulkan=%llu "
                 "bad_rec=%llu no_pass=%llu no_target=%llu(pass_events=%llu draw_skipped=%llu) no_pipeline=%llu no_vertex_buf=%llu no_index_buf=%llu prim_unsupported=%llu extra_attach_ignored=%llu multi_attach=%llu indep_mismatch=%llu "
                 "load_uninit_cleared=%llu pipeline_unresolved=%llu obj_unsupported=%llu tag_over=%llu "
                 "vtx_step[unsupported_pipes=%llu unsupported_draws=%llu base_instance_skipped=%llu split_skipped=%llu] "
                 "mapped_created=%llu mapped_shared=%llu mapped_uploaded=%llu mapped_written_back=%llu mapped_unsupported=%llu mapped_no_desc=%llu mapped_bytes_up=%llu mapped_bytes_down=%llu mapped_pages_skipped=%llu swap_events=%llu swap_flushed=%llu swap_deferred=%llu swap_failed=%llu swap_dropped=%llu mapped_remapped=%llu swap_partial=%llu swap_idle_flushes=%llu "
                 "tags(done/partial/unsupported)[%s]",
                 (unsigned long long)R->execs, (unsigned long long)R->passes, (unsigned long long)R->draws, (unsigned long long)R->draws_skipped,
                 (unsigned long long)R->submits, (unsigned long long)R->submit_failed, (unsigned long long)R->submit_pending, (unsigned long long)R->seg_render, (unsigned long long)R->seg_unsupported,
                 (unsigned long long)R->no_vulkan, (unsigned long long)R->bad_rec, (unsigned long long)R->no_pass, (unsigned long long)R->no_target, (unsigned long long)R->no_target_pass, (unsigned long long)R->no_target_draw,
                 (unsigned long long)R->no_pipeline, (unsigned long long)R->no_vertex_buf, (unsigned long long)R->no_index_buf,
                 (unsigned long long)R->prim_unsupported, (unsigned long long)R->extra_attach_ignored, (unsigned long long)R->multi_attach, (unsigned long long)R->blend_indep_mismatch, (unsigned long long)R->load_uninit_cleared,
                 (unsigned long long)R->pipeline_unresolved, (unsigned long long)R->obj_unsupported, (unsigned long long)R->tag_over,
                 (unsigned long long)R->vtx_step_unsupported_pipes, (unsigned long long)R->vtx_step_unsupported_draws, (unsigned long long)R->vtx_step_base_instance_skipped, (unsigned long long)R->vtx_step_split_skipped,
                 (unsigned long long)R->mapped_created, (unsigned long long)R->mapped_shared, (unsigned long long)R->mapped_uploaded, (unsigned long long)R->mapped_written_back,
                 (unsigned long long)R->mapped_unsupported, (unsigned long long)R->mapped_no_desc, (unsigned long long)R->mapped_bytes_up, (unsigned long long)R->mapped_bytes_down,
                 (unsigned long long)R->mapped_pages_skipped, (unsigned long long)R->swap_events, (unsigned long long)R->swap_flushed, (unsigned long long)R->swap_deferred, (unsigned long long)R->swap_failed, (unsigned long long)R->swap_dropped, (unsigned long long)R->mapped_remapped, (unsigned long long)R->swap_partial, (unsigned long long)R->swap_idle_flushes, tg);
        fprintf(stderr, "%s\n", rl);
        LAGFX_LOG("%s", rl);
        if (p->rel_in || R->rel_applied || R->rel_no_surface) {   /* only when LAGFX_ARM64_MAPPED_RELEASE=1 delivered an event: a default run prints nothing new */
            char rr[600]; snprintf(rr, sizeof rr, "g7-mapped-release: events=%llu applied=%llu no_surface=%llu overflow=%llu owed_discarded=%llu in_flight=%llu wb_dropped=%llu recorded_skipped=%llu reregistered=%llu desc_unreadable=%llu",
                                   (unsigned long long)p->rel_in, (unsigned long long)R->rel_applied, (unsigned long long)R->rel_no_surface, (unsigned long long)p->rel_overflow, (unsigned long long)R->rel_owed_discarded, (unsigned long long)R->rel_inflight,
                                   (unsigned long long)R->rel_wb_dropped, (unsigned long long)R->rel_recorded_skipped, (unsigned long long)R->rel_rereg, (unsigned long long)R->rel_desc_unreadable);
            fprintf(stderr, "%s\n", rr); LAGFX_LOG("%s", rr);
        }
        { char cl[1500]; if (lagfx_a64_exec_census_line(p, cl, sizeof cl) > 0) { fprintf(stderr, "%s\n", cl); LAGFX_LOG("%s", cl); } }   /* g7-exec-census: totals vs captured, independent of the dump budget */
        {   /* WHY the unsupported counters above counted: exec segments by type (1 compute, 4 information; 0 render and 2 blit are handled) and mapped_unsupported by the site that refused */
            char ul[700]; size_t uo = (size_t)snprintf(ul, sizeof ul, "g7-gpu-unsup: seg_unsupported=%llu by_type[1(compute)=%llu 4(info)=%llu other=%llu] mapped_unsupported=%llu by_site[",
                (unsigned long long)R->seg_unsupported, (unsigned long long)R->seg_unsup_type[1], (unsigned long long)R->seg_unsup_type[4],
                (unsigned long long)(R->seg_unsupported - R->seg_unsup_type[1] - R->seg_unsup_type[4]), (unsigned long long)R->mapped_unsupported);
            for (int i = 0; i < 12 && uo < sizeof ul; i++) uo += (size_t)snprintf(ul + uo, sizeof ul - uo, "%s%d=%llu", i ? " " : "", i, (unsigned long long)R->mapped_unsup_site[i]);
            if (uo < sizeof ul) uo += (size_t)snprintf(ul + uo, sizeof ul - uo, "] pipe_fallback_built=%llu storage_img_unsupported=%llu why[linear=%llu usage_missing_format_unsupported=%llu usage_missing_format_supported=%llu view_failed=%llu] log_overflow=%llu",
                (unsigned long long)p->diag2.exec.pipe.pipe_fallback_built, (unsigned long long)R->ext_storage_img_unsupported, (unsigned long long)R->ext_storage_img_why[0], (unsigned long long)R->ext_storage_img_why[1], (unsigned long long)R->ext_storage_img_why[2],
                (unsigned long long)R->ext_storage_img_why[3], (unsigned long long)R->ext_storage_img_log_overflow);
            fprintf(stderr, "%s\n", ul); LAGFX_LOG("%s", ul);
            LAGFX_LOG("g7-unwritten-mask: masked_pipes=%llu masked_attachments=%llu skipped_no_independent_blend=%llu scan_gave_up=%llu (colour attachments the fragment shader never writes get colorWriteMask 0; 0/0 = the fix never applied in this run)", (unsigned long long)lagfx_pipeline_unwritten_masked_pipes, (unsigned long long)lagfx_pipeline_unwritten_masked_attachments, (unsigned long long)lagfx_pipeline_unwritten_skipped_no_indep_blend, (unsigned long long)lagfx_pipeline_unwritten_scan_gave_up);
            if (R->spec_draws || R->spec_built || R->spec_build_failed || R->spec_variant_full || R->spec_cap_rejected || R->spec_module_failed || R->spec_pair_miss || R->spec_cfg_unread || R->spec_cfg_nomatch || R->spec_cfg_dirty || R->spec_rt_built || R->spec_rt_hit || R->spec_rt_declined || R->spec_rt_failed) {   /* fallback to a pre-built specialized fragment module after the original pipeline failed (spec_fs.h) */
                char sl[760]; snprintf(sl, sizeof sl, "g7-spec-fs: draws_with_specialized_module=%llu modules_built=%llu pipeline_create_failed=%llu variant_slots_full=%llu capability_rejected=%llu module_create_failed=%llu variant_reused=%llu other_pair=%llu cfg_unreadable_or_unbound=%llu cfg_no_exact_match=%llu cfg_buffer_gpu_dirty_or_stale=%llu (a draw counted in the last three kept the old skipped-draw path) runtime[built=%llu reused=%llu declined=%llu failed=%llu]",
                    (unsigned long long)R->spec_draws, (unsigned long long)R->spec_built, (unsigned long long)R->spec_build_failed, (unsigned long long)R->spec_variant_full, (unsigned long long)R->spec_cap_rejected, (unsigned long long)R->spec_module_failed, (unsigned long long)R->spec_variant_hit, (unsigned long long)R->spec_pair_miss, (unsigned long long)R->spec_cfg_unread, (unsigned long long)R->spec_cfg_nomatch, (unsigned long long)R->spec_cfg_dirty, (unsigned long long)R->spec_rt_built, (unsigned long long)R->spec_rt_hit, (unsigned long long)R->spec_rt_declined, (unsigned long long)R->spec_rt_failed);
                fprintf(stderr, "%s\n", sl); LAGFX_LOG("%s", sl); }
            if (R->uber_skip_pipes || R->uber_skip_draws) { char ul2[200]; snprintf(ul2, sizeof ul2, "g7-uber-skip: draws=%llu pipes=%llu (LAGFX_SKIP_UBER=1: TEMPORARY compatibility path, not a fix)", (unsigned long long)R->uber_skip_draws, (unsigned long long)R->uber_skip_pipes); fprintf(stderr, "%s\n", ul2); LAGFX_LOG("%s", ul2); }
            if (R->quar_mode) { char ul3[640]; snprintf(ul3, sizeof ul3, "g7-quarantine: mode=%s loaded[strong=%llu suspect_qualified=%llu suspect_pending=%llu ignored_old_or_other_device=%llu unparsable=%llu] this_run[pipelines_skipped=%llu draws_skipped=%llu would_skip_pipelines=%llu suspect_pending_pipelines_drawn=%llu recorded=%llu] io_errors=%llu (LAGFX_QUARANTINE_FILE; mode record never skips; apply skips strong + qualified suspects of this device + driver + library build)",
                R->quar_mode == 2 ? "apply" : "record", (unsigned long long)R->quar_file_strong, (unsigned long long)R->quar_file_suspect_qualified, (unsigned long long)R->quar_file_suspect_pending, (unsigned long long)R->quar_file_ignored, (unsigned long long)R->quar_bad_lines,
                (unsigned long long)R->quar_skip_pipes, (unsigned long long)R->quar_skip_draws, (unsigned long long)R->quar_would_skip_pipes, (unsigned long long)R->quar_suspect_pending, (unsigned long long)R->quar_recorded, (unsigned long long)R->quar_io_errors); fprintf(stderr, "%s\n", ul3); LAGFX_LOG("%s", ul3); }
            {   /* information segments (type 4) are executed since the ARM64 InfoDecoder wiring: replies written / records with no reply / reply due but not writable / tags outside 450..464 */
                char il[240]; snprintf(il, sizeof il, "g7-gpu-info: info_segments=%llu replied=%llu noreply=%llu failed=%llu unknown_tag=%llu",
                    (unsigned long long)R->seg_info, (unsigned long long)R->info_replied, (unsigned long long)R->info_noreply, (unsigned long long)R->info_failed, (unsigned long long)R->info_unknown);
                fprintf(stderr, "%s\n", il); LAGFX_LOG("%s", il);
            }
            {   /* create_image failures by stage (g7-img-fail lines give the shapes) */
                char fl[200]; snprintf(fl, sizeof fl, "g7-img-fail-count: create=%llu alloc=%llu bind=%llu init=%llu fmtcap=%llu device_lost=%llu",
                    (unsigned long long)R->img_fail_stage[0], (unsigned long long)R->img_fail_stage[1], (unsigned long long)R->img_fail_stage[2], (unsigned long long)R->img_fail_stage[3], (unsigned long long)R->img_fail_stage[4], (unsigned long long)R->img_fail_lost);
                fprintf(stderr, "%s\n", fl); LAGFX_LOG("%s", fl);
            }
            lagfx_seg_census_summary();
        }
        {   /* mapped write-back host-sync counters (read-only): HOST_READ barriers recorded / failed-exec clears / finishes skipped / unreadable descriptors */
            char wl[420];
            snprintf(wl, sizeof wl, "g7-wb-sync: wb_host_barriers_recorded=%llu wb_down_pending_cleared_on_fail=%llu wb_down_skipped_not_recorded=%llu wb_finish_desc_unreadable_owed=%llu wb_retry_owed=%llu wb_retry_exhausted=%llu wb_after_refused_pass=%llu",
                     (unsigned long long)R->wb_host_barriers_recorded, (unsigned long long)R->wb_down_pending_cleared_on_fail, (unsigned long long)R->wb_down_skipped_not_recorded, (unsigned long long)R->wb_finish_desc_unreadable_owed, (unsigned long long)R->wb_retry_owed, (unsigned long long)R->wb_retry_exhausted, (unsigned long long)R->wb_after_refused_pass);
            fprintf(stderr, "%s\n", wl);
            LAGFX_LOG("%s", wl);
        }
        if (R->blend_color_set || R->blend_const_draws) {   /* setBlendColor records (tag 101) and draws that took them through vkCmdSetBlendConstants */
            char bl[160];
            snprintf(bl, sizeof bl, "g7-gpu-blendc: set=%llu draws_with_constants=%llu", (unsigned long long)R->blend_color_set, (unsigned long long)R->blend_const_draws);
            fprintf(stderr, "%s\n", bl);
            LAGFX_LOG("%s", bl);
        }
        if (R->dss_decoded || R->dss_bad || R->ds_passes || R->cull_set || R->winding_set || R->bias_set || R->stencil_ref_set || R->viewport_depth_set || R->viewport_degenerate) {
            char dl[700];
            snprintf(dl, sizeof dl,
                     "g7-gpu-ds: dss[decoded=%llu bad=%llu bound=%llu unresolved=%llu] passes[ds=%llu depth_only=%llu attach_unsupported=%llu split_ignored=%llu no_device_support=%llu] draws_ds=%llu "
                     "stencil_ref=%llu cull=%llu winding=%llu bias=%llu bias_clamp_dropped=%llu viewport_depth=%llu viewport_degenerate=%llu",
                     (unsigned long long)R->dss_decoded, (unsigned long long)R->dss_bad, (unsigned long long)R->dss_bound, (unsigned long long)R->dss_unresolved,
                     (unsigned long long)R->ds_passes, (unsigned long long)R->ds_depth_only_passes, (unsigned long long)R->ds_attach_unsupported, (unsigned long long)R->ds_split_ignored,
                     (unsigned long long)R->ds_no_device_support, (unsigned long long)R->ds_draws, (unsigned long long)R->stencil_ref_set, (unsigned long long)R->cull_set,
                     (unsigned long long)R->winding_set, (unsigned long long)R->bias_set, (unsigned long long)R->bias_clamp_dropped, (unsigned long long)R->viewport_depth_set, (unsigned long long)R->viewport_degenerate);
            fprintf(stderr, "%s\n", dl);
            LAGFX_LOG("%s", dl);
        }
        if (R->raster_fill_set || R->raster_clip_set || R->raster_ext_unsup || R->raster_default_noop || R->scissor_multi || R->viewport_multi) {
            char rl[300];
            snprintf(rl, sizeof rl, "g7-gpu-raster: fill_set=%llu clip_set=%llu unsupported_nondefault=%llu default_noop=%llu scissor_multi_first_only=%llu viewport_multi_first_only=%llu",
                     (unsigned long long)R->raster_fill_set, (unsigned long long)R->raster_clip_set, (unsigned long long)R->raster_ext_unsup, (unsigned long long)R->raster_default_noop,
                     (unsigned long long)R->scissor_multi, (unsigned long long)R->viewport_multi);
            fprintf(stderr, "%s\n", rl);
            LAGFX_LOG("%s", rl);
        }
        if (R->vbs_tags || R->vbs_bad) {
            char rl[300];
            snprintf(rl, sizeof rl, "g7-gpu-vbstride: tags=%llu slots=%llu bad=%llu draws_stride_equal=%llu draws_stride_differs=%llu draws_pipeline_stride_unknown=%llu (tags 165/166: buffer and offset applied, stride compared only)",
                     (unsigned long long)R->vbs_tags, (unsigned long long)R->vbs_slots, (unsigned long long)R->vbs_bad, (unsigned long long)R->vbs_draws_equal, (unsigned long long)R->vbs_draws_diff, (unsigned long long)R->vbs_draws_unknown);
            fprintf(stderr, "%s\n", rl);
            LAGFX_LOG("%s", rl);
        }
        {   /* format / usage / blend / MSAA / framebuffer-fetch ordering compat (read-only; only when something happened) */
            const __typeof__(X->fmt) *F = &X->fmt;
            uint64_t any = F->img_trimmed | F->blend_off_format | F->target_not_attachable | F->fbf_class_mismatch | F->fbf_split_draws | F->fbf_split_capped | F->fbf_split_unsupported | F->fbf_ibr_draws | F->fbf_ibr_variants | F->fbf_ibr_refused | F->msaa_refused | F->devinfo_msaa_clamped;
            for (int i = 0; i < 6; i++) any |= F->refused[i];
            if (any) {
                char fl[900];
                snprintf(fl, sizeof fl,
                         "g7-gpu-fmt: images[created=%llu trimmed=%llu dropped(storage=%llu input=%llu color=%llu sampled=%llu dst=%llu src=%llu) refused(required=%llu extent=%llu mips=%llu layers=%llu samples=%llu)] "
                         "blend_off_format=%llu target_not_attachable=%llu fbf_class_mismatch=%llu fbf_split[draws=%llu subdraws=%llu capped=%llu unsupported=%llu] fbf_ibr[draws=%llu variants=%llu refused=%llu] msaa_refused=%llu devinfo_msaa_clamped=%llu",
                         (unsigned long long)F->img_created, (unsigned long long)F->img_trimmed, (unsigned long long)F->dropped[0], (unsigned long long)F->dropped[1], (unsigned long long)F->dropped[2],
                         (unsigned long long)F->dropped[3], (unsigned long long)F->dropped[4], (unsigned long long)F->dropped[5], (unsigned long long)F->refused[1], (unsigned long long)F->refused[2],
                         (unsigned long long)F->refused[3], (unsigned long long)F->refused[4], (unsigned long long)F->refused[5], (unsigned long long)F->blend_off_format,
                         (unsigned long long)F->target_not_attachable, (unsigned long long)F->fbf_class_mismatch, (unsigned long long)F->fbf_split_draws, (unsigned long long)F->fbf_split_subdraws,
                         (unsigned long long)F->fbf_split_capped, (unsigned long long)F->fbf_split_unsupported, (unsigned long long)F->fbf_ibr_draws, (unsigned long long)F->fbf_ibr_variants, (unsigned long long)F->fbf_ibr_refused, (unsigned long long)F->msaa_refused, (unsigned long long)F->devinfo_msaa_clamped);
                fprintf(stderr, "%s\n", fl);
                LAGFX_LOG("%s", fl);
            }
        }
        lagfx_air_msaa_totals_t at;   /* process-wide AIR scan (translator): multisample reads / sample builtins seen in translated modules, never translated */
        lagfx_air2spv_msaa_totals(&at);
        lagfx_msaa_stats_t ms = X->msaa;
        ms.air_ms_ops = at.ms_ops, ms.air_sample_builtins = at.sample_builtins;
        if (lagfx_msaa_stats_any(&ms)) {   /* multisample path: one line, every refusal / downgrade counted (src/vulkan/msaa_stats.h) */
            char ml[1024];
            lagfx_msaa_stats_line(&ms, ml, sizeof ml);
            fprintf(stderr, "%s\n", ml);
            LAGFX_LOG("%s", ml);
#undef U
        }
        {   /* blit census (src/protocol/arm64_resources.c): commands not executed (no payload layout / lowering) and commands refused by validation, per wire tag 300..331. One line, only when something was seen. */
            const lagfx_a64_stats_t *B = lagfx_a64_res_stats(p);
            uint64_t unsup = 0, rej = 0;
            for (unsigned i = 0; i < 32u; i++) unsup += B->blit_unsup_tag[i], rej += B->blit_rej_tag[i];
            if (unsup || rej) {
                char bl[640]; size_t n = (size_t)snprintf(bl, sizeof bl, "g7-gpu-blit: seen=%llu done=%llu rejected=%llu noop=%llu unsupported=%llu |", (unsigned long long)B->blit_seen, (unsigned long long)B->blit_done, (unsigned long long)B->blit_rejected, (unsigned long long)B->blit_noop, (unsigned long long)B->blit_unsupported);
                for (unsigned i = 0; i < 32u && n < sizeof bl; i++) {
                    if (B->blit_unsup_tag[i]) n += (size_t)snprintf(bl + n, sizeof bl - n, " unsup[%u]=%llu", 300u + i, (unsigned long long)B->blit_unsup_tag[i]);
                    if (B->blit_rej_tag[i] && n < sizeof bl) n += (size_t)snprintf(bl + n, sizeof bl - n, " rej[%u]=%llu", 300u + i, (unsigned long long)B->blit_rej_tag[i]);
                }
                { static const char *const wn[14] = { "other", "short", "obj_a", "obj_b", "kind", "box", "pitch", "fit", "lin", "overlap", "format", "ms", "scratch", "range" };
                  if (n < sizeof bl) n += (size_t)snprintf(bl + n, sizeof bl - n, " | rej_why[");
                  for (unsigned i = 0; i < 14u && n < sizeof bl; i++) if (B->blit_rej_why[i]) n += (size_t)snprintf(bl + n, sizeof bl - n, "%s=%llu ", wn[i], (unsigned long long)B->blit_rej_why[i]);
                  if (n < sizeof bl) n += (size_t)snprintf(bl + n, sizeof bl - n, "]"); }
                fprintf(stderr, "%s\n", bl);
                LAGFX_LOG("%s", bl);
            }
        }
        {   /* barriers after executed blit commands (src/protocol/arm64_blit_glue.c): the debug counters of the LAGFX_SYNC_PLANNER switch (off = the old ALL_COMMANDS barrier after every command) */
            lagfx_a64g_sync_stats_t S; lagfx_a64g_sync_stats_get(&S);
            if (S.commands) {
                char sl[256];
                snprintf(sl, sizeof sl, "g7-blit-sync: planner=%d commands=%llu barrier_all=%llu barrier_planned=%llu barrier_exit=%llu elided=%llu segments=%llu (DEVICE-UNVERIFIED when planner=1)", lagfx_a64g_sync_planner_enabled() ? 1 : 0,
                         (unsigned long long)S.commands, (unsigned long long)S.barrier_all, (unsigned long long)S.barrier_planned, (unsigned long long)S.barrier_exit, (unsigned long long)S.elided, (unsigned long long)S.segments);
                fprintf(stderr, "%s\n", sl);
                LAGFX_LOG("%s", sl);
            }
        }
    }
    {   /* opt-in -13 retry ladder (LAGFX_PIPE_RETRY=1): process-wide counters, printed only when the ladder did anything */
        const lagfx_pipe_retry_stats_t *R = &lagfx_pipe_retry_stats;
#define RV(f) (unsigned long long)atomic_load(&R->f)
        if (RV(ladders) || RV(cache_hits) || RV(cache_skips) || RV(rungs_na)) {
            char rl[360];
            snprintf(rl, sizeof rl, "g7-pipe-retry-sum: ladders=%llu rungs_tried=%llu rungs_na=%llu built=%llu exhausted=%llu cache_hits=%llu cache_skips=%llu stop[lost=%llu other=%llu bound=%llu]",
                     RV(ladders), RV(rungs_tried), RV(rungs_na), RV(built), RV(exhausted), RV(cache_hits), RV(cache_skips), RV(stop_lost), RV(stop_other), RV(stop_bound));
            fprintf(stderr, "%s\n", rl);
            LAGFX_LOG("%s", rl);
        }
#undef RV
    }
    bool legacy_begin_any = false;
    for (unsigned c = 1; c < 12u; c++) if (X->pipe.legacy_begin_why[c]) legacy_begin_any = true;
    if (legacy_begin_any || X->pipe.resolved || X->pipe.resolve_failed || X->pipe.legacy_shape_refused || X->pipe.legacy_draws_dropped_pipe || X->pipe.legacy_gap_passes || X->pipe.obj_created || X->pipe.dump_objects || X->pipe.cap_draws || X->pipe.cap_failed || X->pipe.rf_missing_cap) {   /* ARM64 pipeline resolver / descriptor binding / capture */
        const __typeof__(X->pipe) *Q = &X->pipe;
#define U(f) (unsigned long long)Q->f
        char pl[4800];
        snprintf(pl, sizeof pl,
                 "g7-gpu-pipe: resolved=%llu failed=%llu[no_blob=%llu bad_tag=%llu no_refs=%llu no_lib=%llu no_stage=%llu module=%llu translate=%llu layout=%llu multi_stream=%llu vertex_res=%llu bindings=%llu no_vk=%llu root[malformed=%llu missing=%llu same=%llu bad_type=%llu wrong_stage=%llu]] "
                 "xlate[air2spv=%llu] stage_link[mismatch_fixed=%llu missing_zeroed=%llu unlinked=%llu] blend[decoded=%llu off=%llu color1=%llu] fbfetch[pipes=%llu draws=%llu stub=%llu(vertex=%llu no_local_read=%llu attachment_index=%llu too_many=%llu)] stubs[blend=%llu depth_stencil=%llu color_fmt_from_pass=%llu raster=%llu vertex_tex=%llu] built=%llu build_failed=%llu replaced=%llu topo[%llu %llu %llu %llu %llu] "
                 "desc[sets=%llu unbound=%llu(buf=%llu input=%llu simg=%llu tex=%llu texview=%llu samp=%llu) unaligned=%llu feedback=%llu failed=%llu] point_no_size=%llu samplers=%llu/%llu dump[objs=%llu bytes=%llu files=%llu dropped=%llu truncated=%llu draws=%llu table_full=%llu] cap[draws=%llu passes=%llu snaps=%llu bytes=%llu truncated=%llu skipped_filter=%llu skipped_cap=%llu failed=%llu dedup=%llu]",
                 U(resolved), U(resolve_failed), U(rf_no_blob), U(rf_bad_tag), U(rf_no_refs), U(rf_no_lib), U(rf_no_stage), U(rf_module), U(rf_translate), U(rf_layout), U(rf_multi_stream), U(rf_vertex_res),
                 U(rf_bindings), U(rf_no_vulkan), U(rf_root[2]), U(rf_root[3]), U(rf_root[4]), U(rf_root[5]), U(rf_root_stage), U(xlate_air2spv), U(link_mismatch_fixed), U(link_missing_zeroed), U(link_unlinked), U(blend_decoded), U(blend_off), U(color1_seen), U(fbfetch_pipes), U(fbfetch_draws), U(stub_fbfetch), U(stub_fbfetch_why[1]), U(stub_fbfetch_why[2]), U(stub_fbfetch_why[3]), U(stub_fbfetch_why[4]), U(stub_blend), U(stub_depth_stencil), U(stub_color_format_from_pass), U(stub_raster_state), U(stub_vertex_textures),
                 U(pipes_built), U(pipe_build_failed), U(pipe_replaced), U(topo[0]), U(topo[1]), U(topo[2]), U(topo[3]), U(topo[4]),
                 U(desc_sets), U(desc_unbound), U(desc_unbound_why[0]), U(desc_unbound_why[1]), U(desc_unbound_why[2]), U(desc_unbound_why[3]), U(desc_unbound_why[4]), U(desc_unbound_why[5]), U(desc_unaligned), U(desc_feedback), U(desc_failed), U(point_no_size), U(samplers), U(sampler_failed),
                 U(dump_objects), U(dump_bytes), U(dump_files), U(dump_skipped_cap), U(dump_truncated), U(dump_draws), U(dump_table_full),
                 U(cap_draws), U(cap_passes), U(cap_snaps), U(cap_bytes), U(cap_truncated), U(cap_skipped_filter), U(cap_skipped_cap), U(cap_failed), U(cap_blobs_dedup));
        {
            size_t po = strlen(pl);
            for (unsigned c = 0; c < LAGFX_VK_CAP_COUNT && po + 40 < sizeof pl; c++)
                if (Q->stub_missing_cap[c]) po += (size_t)snprintf(pl + po, sizeof pl - po, " stub_missing_cap_%s=%llu", lagfx_vk_cap_name(c), U(stub_missing_cap[c]));
        }
        if (Q->discard_demote || Q->discard_kill || Q->discard_dropped) {
            size_t po = strlen(pl);
            if (po + 120 < sizeof pl) snprintf(pl + po, sizeof pl - po, " discard_fragment[demote=%llu kill=%llu dropped=%llu]", U(discard_demote), U(discard_kill), U(discard_dropped));
        }
        {   /* VkRenderPass (legacy) backend refusals by cause, only when something was refused or a gap pass ran; indices = lagfx_legacy_refuse_t */
            static const char *const ln[12] = { "none", "args", "msaa", "resolve", "slot", "ds", "no_color", "ds_mixed", "no_ds", "pass", "begin", "?" };
            size_t po = strlen(pl);
            if ((Q->legacy_shape_refused || Q->legacy_draws_dropped_pipe || Q->legacy_gap_passes) && po + 60 < sizeof pl)
                po += (size_t)snprintf(pl + po, sizeof pl - po, " legacy[pipes_refused=%llu draws_dropped=%llu gap_passes=%llu", U(legacy_shape_refused), U(legacy_draws_dropped_pipe), U(legacy_gap_passes));
            else po = 0;
            if (po) {
                for (unsigned c = 1; c < 12u && po + 40 < sizeof pl; c++) if (Q->legacy_pipe_why[c]) po += (size_t)snprintf(pl + po, sizeof pl - po, " pipe_%s=%llu", ln[c], U(legacy_pipe_why[c]));
            }
            size_t pb = strlen(pl);
            for (unsigned c = 1; c < 12u && pb + 40 < sizeof pl; c++) if (Q->legacy_begin_why[c]) {
                if (!po) pb += (size_t)snprintf(pl + pb, sizeof pl - pb, " legacy[");
                po = 1; pb += (size_t)snprintf(pl + pb, sizeof pl - pb, " begin_%s=%llu", ln[c], U(legacy_begin_why[c]));
            }
            if (po) { pb = strlen(pl); if (pb + 2 < sizeof pl) pl[pb++] = ']', pl[pb] = 0; }
        }
        {   /* mirror object table, cumulative per run (arm64_resources.c); live <= 4096, full = creations refused because all slots were live */
            size_t po = strlen(pl);
            {   /* legacy backend framebuffer cache (render_pass.c): live must stay near the number of live attachment views; full > 0 = passes were refused */
                lagfx_device_t *fd = (lagfx_device_t *)p->dev; lagfx_render_cache_stats_t fs; lagfx_vk_render_cache_stats(fd ? fd->vk : NULL, &fs);
                if (fs.fb_created && po + 160 < sizeof pl) { po += (size_t)snprintf(pl + po, sizeof pl - po, " fb_cache[created=%llu destroyed=%llu hits=%llu live=%u peak=%llu full=%llu rp=%u forget_waits=%llu forget_wait_ms=%llu forget_wait_max_ms=%llu forget_deferred=%llu]",
                    (unsigned long long)fs.fb_created, (unsigned long long)fs.fb_destroyed, (unsigned long long)fs.fb_hits, fs.fb_live, (unsigned long long)fs.fb_peak, (unsigned long long)fs.fb_full, fs.rp_live, (unsigned long long)fs.forget_waits, (unsigned long long)(fs.forget_wait_us / 1000u), (unsigned long long)(fs.forget_wait_max_us / 1000u), (unsigned long long)fs.forget_deferred); }
            }
            if (po + 200 < sizeof pl)
                snprintf(pl + po, sizeof pl - po, " obj_table[created=%llu destroyed=%llu reused=%llu live=%llu peak_live=%llu high_water=%llu full=%llu lookup_miss=%llu deferred=%llu]",
                         U(obj_created), U(obj_destroyed), U(obj_reused), U(obj_live), U(obj_peak_live), U(obj_high_water), U(obj_full), U(obj_lookup_miss), U(obj_deferred));
            if ((po = strlen(pl)) + 200 < sizeof pl)   /* why objects left the table (replaced entry / 0x25 / task drop) and what was made: tells whether render targets are re-made by the guest every exec */
                snprintf(pl + po, sizeof pl - po, " obj_rel[replaced=%llu forget_0x25=%llu drop_task=%llu] obj_made[tex=%llu other=%llu]",
                         U(obj_rel_replaced), U(obj_rel_forget), U(obj_rel_drop_task), U(obj_made_tex), U(obj_made_other));
            {   /* objects kept whole because their framebuffers could not be proven idle (WaitIdle failed): parked -> reclaimed on a later flush, leaked only at shutdown / when the list cannot grow */
                const lagfx_a64_stats_t *L = lagfx_a64_res_stats(p); size_t lo = strlen(pl);
                if (lo + 100 < sizeof pl) snprintf(pl + lo, sizeof pl - lo, " limbo[parked=%llu reclaimed=%llu leaked=%llu live=%u]", (unsigned long long)L->limbo_parked, (unsigned long long)L->limbo_reclaimed, (unsigned long long)L->limbo_leaked, L->limbo_live);
            }
        }
        {   /* desc[... tex=N ...] by reason (only the non-zero ones); the first 8 distinct textures of each are logged as g7-gpu-tex-unbound lines when they happen */
            size_t po = strlen(pl);
            bool first = true;
            for (unsigned c = 0; c < LAGFX_A64_TEXWHY_COUNT && po + 40 < sizeof pl; c++)
                if (Q->desc_tex_why[c]) po += (size_t)snprintf(pl + po, sizeof pl - po, "%s%s=%llu", first ? " texwhy[" : " ", lagfx_a64_texwhy_name(c), U(desc_tex_why[c])), first = false;
            if (!first && po + 2 < sizeof pl) pl[po++] = ']', pl[po] = 0;
        }
        {   /* desc[... buf=N ...] by cause (non-zero only): the first 8 distinct are logged as g7-gpu-buf-unbound lines */
            size_t po = strlen(pl);
            static const char *const bn[7] = { "no_metal_slot", "slot_range", "never_bound", "unresolved", "not_buffer", "?", "offset" };
            bool first = true;
            for (unsigned c = 0; c < 7u && po + 40 < sizeof pl; c++)
                if (Q->desc_buf_why[c]) po += (size_t)snprintf(pl + po, sizeof pl - po, "%s%s=%llu", first ? " bufwhy[" : " ", bn[c], U(desc_buf_why[c])), first = false;
            if (!first && po + 2 < sizeof pl) pl[po++] = ']', pl[po] = 0;
        }
        {   /* REDEFINE / stale-object observation, appended at the end (behaviour is not changed by reading these): render objects rebuilt, mirror objects rebuilt on a root change, guest write-backs of a
             * stale-root object refused, read-only lookups refused for a root mismatch (arm64_resources.c lagfx_a64_res_lookup), render pipeline objects replaced because what their payload points at changed
             * (dep stamp) / not verifiable / never stamped. */
            const lagfx_a64_stats_t *L = lagfx_a64_res_stats(p); size_t po = strlen(pl);
            if (po + 300 < sizeof pl)
                snprintf(pl + po, sizeof pl - po, " stale[a64_objects_recreated=%llu mirror_root_changed=%llu root_wb_refused=%llu lookup_root_refused=%llu pipe_dep_replaced=%llu pipe_dep_unverifiable=%llu pipe_dep_unstamped=%llu pipe_dep_late_replaced=%llu]",
                         (unsigned long long)lagfx_a64_exec_objects_recreated(p), (unsigned long long)L->root_changed, (unsigned long long)L->root_wb_refused, (unsigned long long)L->lookup_root_refused,
                         U(pipe_dep_replaced), U(pipe_dep_unverifiable), U(pipe_dep_unstamped), U(pipe_dep_late_replaced));
        }
#undef U
        fprintf(stderr, "%s\n", pl);
        LAGFX_LOG("%s", pl);
    }
    {   /* compute on / off and the diagnostic switches, in the counters: with LAGFX_ARM64_COMPUTE unset or 0 every type 1 segment is counted seg_unsupported (by_type[1(compute)]) and none runs */
        const char *ce = getenv("LAGFX_ARM64_COMPUTE"), *ks = getenv("LAGFX_ARM64_COMPUTE_SKIP_KERNEL"), *dc = getenv("LAGFX_ARM64_DUMP_COMPUTE");
        if (X->cmp.segments || X->cmp.records || X->run.seg_unsup_type[1] || (ks && ks[0]) || (dc && dc[0])) {
            char ml[420];
            snprintf(ml, sizeof ml, "g7-gpu-compute-mode: LAGFX_ARM64_COMPUTE=%s enabled=%d segments_run=%llu segments_not_run=%llu dispatches=%llu skip_kernel=%s skip_kernel_diag=%llu dump_compute=%s",
                     ce ? ce : "(unset)", lagfx_a64_cmp_enabled() ? 1 : 0, (unsigned long long)X->cmp.segments, (unsigned long long)X->run.seg_unsup_type[1], (unsigned long long)X->cmp.dispatches, ks && ks[0] ? ks : "-",
                     (unsigned long long)X->cmp.skip_tex_why[LAGFX_A64_SKT_KERNEL_DIAG], dc && dc[0] ? dc : "-");
            fprintf(stderr, "%s\n", ml);
            LAGFX_LOG("%s", ml);
        }
    }
    if (X->cmp.segments || X->cmp.records) {   /* ARM64 compute segments (arm64_compute.c; only with LAGFX_ARM64_COMPUTE=1) */
        const __typeof__(X->cmp) *C = &X->cmp;
#define U(f) (unsigned long long)C->f
        char cl[520];
        snprintf(cl, sizeof cl, "g7-gpu-compute: segments=%llu records=%llu[known=%llu assumed=%llu ignored=%llu unsupported=%llu bad=%llu aux=%llu] pipes=%llu pipe_failed=%llu[imageblock=%llu] dispatches=%llu groups=%llu skipped[no_pipe=%llu unbound=%llu unaligned=%llu local=%llu nonuniform=%llu tgmem=%llu pipe_build=%llu desc=%llu bad_rec=%llu tex=%llu mapped_view=%llu]",
                 U(segments), U(records), U(rec_known), U(rec_assumed), U(rec_ignored), U(rec_unsupported), U(rec_bad), U(rec_aux), U(pipes), U(pipe_failed), U(pipe_imageblock), U(dispatches), U(groups),
                 U(skip_no_pipe), U(skip_unbound), U(skip_unaligned), U(skip_local), U(skip_nonuniform), U(skip_tgmem), U(skip_pipe_build), U(skip_desc), U(skip_bad_rec), U(skip_tex), U(skip_mapped_view));
#undef U
        fprintf(stderr, "%s\n", cl);
        LAGFX_LOG("%s", cl);
        if (C->mv_binds || C->mv_created || C->skip_mapped_view) {   /* RGBA32Uint view of a BGRA8 mapped surface: used or refused */
            char ml[400];
#define U(f) (unsigned long long)C->f
            snprintf(ml, sizeof ml, "g7-gpu-compute-mapview: binds=%llu created=%llu copy_in=%llu copy_out=%llu refused[class=%llu format=%llu geometry=%llu alias=%llu device=%llu] (mtl_format 123 over BGRA8: ASSUMED byte mapping, not verified against Metal)",
                     U(mv_binds), U(mv_created), U(mv_copy_in), U(mv_copy_out), U(mv_refuse_class), U(mv_refuse_format), U(mv_refuse_geometry), U(mv_refuse_alias), U(mv_refuse_device));
            fprintf(stderr, "%s\n", ml);
            LAGFX_LOG("%s", ml);
        }
        {   /* the fmt 53 (Metal R32Uint) binding mode in force and what happened to it: views made, vkCreateImageView failures, bindings REFUSED (no BGRA8 UNORM fallback) */
            char lf[300];
            snprintf(lf, sizeof lf, "g7-gpu-fmt53: uintview=%s rawhalf=%s views_made=%llu view_create_failed=%llu bindings_refused=%llu (a refused binding skips its dispatch, counted in skip_tex; bound view format with uintview=ON is R32_UINT)",
                     lagfx_fmt53_uintview() ? "ON" : lagfx_fmt53_auto() ? "AUTO" : "OFF", lagfx_fmt53_rawhalf() ? "ON" : "OFF", U(f53_views), U(f53_view_fail), U(f53_refused));
            fprintf(stderr, "%s\n", lf);
            LAGFX_LOG("%s", lf);
        }
        {   /* the 541 mode that was ACTUALLY in force (OFF / RGB / RAW; the env is read at each use) and what the compute dispatches did with it */
            const int m541 = lagfx_p422_rgb541_mode();
            const __typeof__(X->run) *R5 = &X->run;
            char l5[420];
            snprintf(l5, sizeof l5, "g7-gpu-compute-541: mode=%s (LAGFX_422F_RGB541) dispatches=%llu skip_tex=%llu skipped_prepare_sampled=%llu mv_copy_out=%llu p541_created=%llu p541_uploads=%llu p541_rejected_layout=%llu mapped_unsupported=%llu",
                     m541 == 2 ? "RAW" : m541 == 1 ? "RGB" : "OFF", U(dispatches), U(skip_tex), U(skip_tex_why[LAGFX_A64_SKT_PREPARE]), U(mv_copy_out), (unsigned long long)R5->p541_created, (unsigned long long)R5->p541_uploads, (unsigned long long)R5->p541_rejected_layout, (unsigned long long)R5->mapped_unsupported);
            fprintf(stderr, "%s\n", l5);
            LAGFX_LOG("%s", l5);
        }
        if (C->skip_tex) {   /* skip_tex by reason: which of the ~12 refusal sites fired (observation only) */
            char kl[400]; size_t ko = (size_t)snprintf(kl, sizeof kl, "g7-gpu-compute-skip: skip_tex=%llu by_reason[", U(skip_tex));
            for (int w = 0; w < LAGFX_A64_SKT_COUNT && ko + 40u < sizeof kl; w++) ko += (size_t)snprintf(kl + ko, sizeof kl - ko, "%s%s=%llu", w ? " " : "", lagfx_a64_cmp_skip_tex_name(w), U(skip_tex_why[w]));
            snprintf(kl + ko, sizeof kl - ko, "] (first %u skips: g7-gpu-compute-skip-first)", LAGFX_A64_SKT_LOG);
            fprintf(stderr, "%s\n", kl);
            LAGFX_LOG("%s", kl);
        }
        {   /* runtime sampler table (tag 204): did the new path apply on this device? (layouts ASSUMED) */
            const lagfx_a64_cmp_sampler_stats_t *ss = lagfx_a64_cmp_sampler_stats();
            char sl[260];
            snprintf(sl, sizeof sl, "g7-gpu-compute-sampler: compute_tex=%s table_binds=%llu samplers_created=%llu unnormalized=%llu default_unset=%llu default_unreadable=%llu cache_full=%llu", lagfx_a64_cmp_tex_enabled() ? "ON" : "OFF",
                     (unsigned long long)ss->table_binds, (unsigned long long)ss->samplers_created, (unsigned long long)ss->unnormalized, (unsigned long long)ss->default_unset, (unsigned long long)ss->default_unreadable, (unsigned long long)ss->cache_full);
            fprintf(stderr, "%s\n", sl);
            LAGFX_LOG("%s", sl);
        }
        {   /* bounded histogram (<= 3 x 64 tags + overflow) of the compute records that were NOT applied, by inner tag: answers "which opcodes are missing" from one device run */
            static const char *const cn[3] = { "unsup", "taint", "bad" };
            char hl[900]; size_t ho = (size_t)snprintf(hl, sizeof hl, "g7-gpu-compute-unsup:");
            bool any = false;
            for (int c = 0; c < 3; c++) {
                for (unsigned t = 0; t < 64u && ho + 40u < sizeof hl; t++)
                    if (C->rec_cls_tag[c][t]) any = true, ho += (size_t)snprintf(hl + ho, sizeof hl - ho, " %s[%u]=%llu", cn[c], 200u + t, (unsigned long long)C->rec_cls_tag[c][t]);
                if (C->rec_cls_over[c] && ho + 40u < sizeof hl) any = true, ho += (size_t)snprintf(hl + ho, sizeof hl - ho, " %s[other]=%llu", cn[c], (unsigned long long)C->rec_cls_over[c]);
            }
            if (any) { fprintf(stderr, "%s\n", hl); LAGFX_LOG("%s", hl); }
        }
    }
    if (lagfx_fmt53_auto() || X->cmp.f53_auto_uint || X->cmp.f53_auto_float) {   /* LAGFX_FMT53_UINTVIEW=auto: what each binding got, and every refusal (a refused dispatch / draw leaves its region unwritten: look here before blaming the picture) */
        const __typeof__(X->cmp) *C = &X->cmp;
        uint64_t ref = 0; for (unsigned w = 1; w < 8u; w++) ref += C->f53_auto_refuse[w];
        char la[360];
#define U(f) (unsigned long long)C->f
        snprintf(la, sizeof la, "g7-gpu-fmt53-auto: decided_uint=%llu decided_float=%llu refused[sint=%llu class_unknown=%llu unnorm_uint=%llu m16_off=%llu view_create_failed=%llu] by_site[compute=%llu draw=%llu tile=%llu] fmt53 refused=%llu (per binding, per dispatch / draw; refused = no view, nothing forced)",
                 U(f53_auto_uint), U(f53_auto_float), U(f53_auto_refuse[1]), U(f53_auto_refuse[2]), U(f53_auto_refuse[3]), U(f53_auto_refuse[4]), U(f53_auto_refuse[5]), U(f53_auto_site[0]), U(f53_auto_site[1]), U(f53_auto_site[2]), (unsigned long long)ref);
#undef U
        fprintf(stderr, "%s\n", la);
        LAGFX_LOG("%s", la);
    }
    if (X->tile.pipes || X->tile.pipe_failed || X->tile.dispatches || X->tile.binds_buf || X->tile.binds_tex || X->tile.draws_ignored) {   /* ARM64 tile shaders (arm64_tile.c) */
        const __typeof__(X->tile) *T = &X->tile;
#define U(f) (unsigned long long)T->f
        char tl[900];
        snprintf(tl, sizeof tl,
                 "g7-gpu-tile: pipes=%llu failed=%llu[no_kernel=%llu missing_cap=%llu bindings=%llu unsupported_simd=%llu] binds[buf=%llu tex=%llu ignored=%llu] dispatches=%llu groups=%llu whole=%llu region=%llu(unaligned=%llu empty=%llu) "
                 "sg[pinned32=%llu override=%llu emulated=%llu] rt_index_ignored=%llu draws_ignored=%llu skipped[no_pass=%llu no_pipe=%llu bad_rec=%llu local=%llu no_sg32=%llu rt=%llu unbound=%llu unaligned=%llu feedback=%llu desc=%llu pipe_build=%llu] resume_failed=%llu",
                 U(pipes), U(pipe_failed), U(pipe_no_kernel), U(pipe_missing_cap), U(pipe_bindings), U(pipe_unsupported_simd), U(binds_buf), U(binds_tex), U(binds_ignored), U(dispatches), U(groups), U(whole), U(region), U(region_unaligned), U(region_empty),
                 U(sg_pinned), U(sg_override), U(sg_emulated), U(rt_index_ignored), U(draws_ignored), U(skip_no_pass), U(skip_no_pipe), U(skip_bad_rec), U(skip_local), U(skip_no_sg32), U(skip_rt), U(skip_unbound), U(skip_unaligned), U(skip_feedback),
                 U(skip_desc), U(skip_pipe_build), U(resume_failed));
#undef U
        fprintf(stderr, "%s\n", tl);
        LAGFX_LOG("%s", tl);
        {   /* VK_QCOM_tile_shading opt-in: the base line of lagfx_vk_init + what the tile dispatches actually used (always the compute emulation today) */
            lagfx_device_t *qd = (lagfx_device_t *)p->dev;
            struct lagfx_vk_state *qv = qd ? qd->vk : NULL;
            char ql[1100];
            snprintf(ql, sizeof ql, "%s use[emul_dispatches=%llu emul_while_qcom_enabled=%llu qcom_native_dispatches=0]", qv && qv->qcomtile.line[0] ? qv->qcomtile.line : "g7-gpu-qcomtile: not-recorded",
                     (unsigned long long)X->qcomtile.emul_dispatches, (unsigned long long)X->qcomtile.emul_while_enabled);
            fprintf(stderr, "%s\n", ql);
            LAGFX_LOG("%s", ql);
        }
        if (T->bgra8_dispatches || T->bgra8_surr_dispatches || T->bgra8_variants || T->bgra8_variant_failed) {
            char bl[200];
            snprintf(bl, sizeof bl, "g7-gpu-tile-bgra8: surr_dispatches=%llu dispatches=%llu variants_built=%llu variant_failed=%llu", (unsigned long long)T->bgra8_surr_dispatches, (unsigned long long)T->bgra8_dispatches, (unsigned long long)T->bgra8_variants, (unsigned long long)T->bgra8_variant_failed);
            fprintf(stderr, "%s\n", bl);
            LAGFX_LOG("%s", bl);
        }
        if (T->skip_rt) {   /* why imageblock attachments were refused (the g7-gpu-tile line only counts skipped[rt=N]) */
            char rl[520];
            snprintf(rl, sizeof rl, "g7-gpu-tile-rt: skip_rt=%llu why[no_attachment=%llu format_not_rgba16f=%llu no_storage_usage=%llu no_view_or_linear=%llu bgra8_no_nofmt_device=%llu bgra8_no_nofmt_format=%llu] first_refused{vkformat=%u usage=0x%x linear=%d}",
                     (unsigned long long)T->skip_rt, (unsigned long long)T->skip_rt_why[0], (unsigned long long)T->skip_rt_why[1], (unsigned long long)T->skip_rt_why[2], (unsigned long long)T->skip_rt_why[3], (unsigned long long)T->skip_rt_why[4], (unsigned long long)T->skip_rt_why[5],
                     T->skip_rt_first.valid ? T->skip_rt_first.format : 0u, T->skip_rt_first.valid ? T->skip_rt_first.usage : 0u, (int)T->skip_rt_first.linear);
            fprintf(stderr, "%s\n", rl);
            LAGFX_LOG("%s", rl);
        }
        char gl[900]; int gn = snprintf(gl, sizeof gl, "g7-gpu-tile-detail: gathered=%llu gather_failed=%llu unaligned_written=%llu geom[", (unsigned long long)T->gathered, (unsigned long long)T->gather_failed, (unsigned long long)T->unaligned_written);
        for (uint32_t i = 0; i < T->n_geom && gn > 0 && (size_t)gn < sizeof gl; i++)
            gn += snprintf(gl + gn, sizeof gl - (size_t)gn, "%s{%s o=%u,%u r=%ux%u tg=%ux%ux%u tgt=%ux%u}", i ? " " : "", T->geom[i].region ? "region" : "whole", T->geom[i].ox, T->geom[i].oy, T->geom[i].rw, T->geom[i].rh, T->geom[i].tw, T->geom[i].th, T->geom[i].td, T->geom[i].tgt_w, T->geom[i].tgt_h);
        if (gn > 0 && (size_t)gn < sizeof gl) gn += snprintf(gl + gn, sizeof gl - (size_t)gn, "] unaligned_binds[");
        for (uint32_t i = 0; i < T->n_unal && gn > 0 && (size_t)gn < sizeof gl; i++)
            gn += snprintf(gl + gn, sizeof gl - (size_t)gn, "%s{buffer(%u) off=%llu len=%llu align=%llu %s}", i ? " " : "", T->unal[i].metal_index, (unsigned long long)T->unal[i].off, (unsigned long long)T->unal[i].len, (unsigned long long)T->unal[i].align, T->unal[i].written ? "WRITTEN" : "read-only");
        if (gn > 0 && (size_t)gn < sizeof gl - 1u) strcat(gl, "]");
        fprintf(stderr, "%s\n", gl);
        LAGFX_LOG("%s", gl);
    }
    lagfx_dd_log_stats(final);   /* g7-pvg-ops: display-path counters (capped) */
    if (final) lagfx_gap_final(t);   /* g7-gap-final: gaps, longest gap, op 0x0009 events, last command age */
    lagfx_draw_diag_flush(p, final);   /* per-draw tuples seen since the last statistics (bounded; formats and logs outside the draw path) */
}
