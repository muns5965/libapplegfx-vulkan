/* Gap watch: see gapwatch.h. Observation only. */
#include "protocol/gapwatch.h"
#include "../common/log.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { _Atomic uint64_t ns, n; _Atomic uint32_t op, stamp; } slot_t;
static struct {
    _Atomic int on;                       /* -1 unknown */
    _Atomic uint64_t mmio_ns; _Atomic uint32_t mmio_off, mmio_wr;
    slot_t chan[LAGFX_GAPWATCH_CHANS];
    _Atomic uint64_t op_ns[3][256];       /* last command time per (source, op) */
    _Atomic uint64_t last_sample_ns, total, in_gap;
    uint32_t gap_samples;                 /* under lk */
    lagfx_gapwatch_redef_t before; uint64_t before_ns; bool have_before;
    lagfx_gapwatch_sink_t sink;
} G = { .on = -1 };
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;

static uint64_t env_ms(const char *n, uint64_t d) { const char *e = getenv(n); return e && *e ? strtoull(e, NULL, 10) : d; }
bool lagfx_gapwatch_enabled(void) {
    int v = atomic_load_explicit(&G.on, memory_order_relaxed);
    if (v < 0) { const char *e = getenv("LAGFX_GAPWATCH"); v = e && e[0] == '1' && !e[1]; atomic_store_explicit(&G.on, v, memory_order_relaxed); }
    return v != 0;
}
uint64_t lagfx_gapwatch_min_ms(void) { return env_ms("LAGFX_GAPWATCH_MIN_MS", LAGFX_GAPWATCH_DEFAULT_MIN_MS); }
uint64_t lagfx_gapwatch_period_ms(void) { return env_ms("LAGFX_GAPWATCH_PERIOD_MS", LAGFX_GAPWATCH_DEFAULT_PERIOD_MS); }

static void emit(const char *line) {
    if (G.sink) { G.sink(line); return; }
    fprintf(stderr, "%s\n", line);
    LAGFX_LOG("%s", line);
}

void lagfx_gapwatch_note_cmd(uint64_t now_ns, int src, uint32_t chan, uint32_t op, uint32_t stamp) {
    if (!lagfx_gapwatch_enabled()) return;
    if (src >= 0 && src < 3) atomic_store_explicit(&G.op_ns[src][op & 0xffu], now_ns, memory_order_relaxed);
    if (chan >= LAGFX_GAPWATCH_CHANS) return;
    slot_t *s = &G.chan[chan];
    atomic_store_explicit(&s->ns, now_ns, memory_order_relaxed); atomic_store_explicit(&s->op, op, memory_order_relaxed);
    atomic_store_explicit(&s->stamp, stamp, memory_order_relaxed); atomic_fetch_add_explicit(&s->n, 1u, memory_order_relaxed);
}
void lagfx_gapwatch_note_mmio(uint64_t now_ns, uint32_t offset, bool is_write) {
    if (!lagfx_gapwatch_enabled()) return;
    atomic_store_explicit(&G.mmio_off, offset, memory_order_relaxed); atomic_store_explicit(&G.mmio_wr, is_write ? 1u : 0u, memory_order_relaxed);
    atomic_store_explicit(&G.mmio_ns, now_ns, memory_order_relaxed);
}

static unsigned long long ms_since(uint64_t now, uint64_t then) { return then && now >= then ? (now - then) / 1000000ull : 0ull; }

bool lagfx_gapwatch_tick(uint64_t now_ns, uint64_t last_cmd_ns, lagfx_gapwatch_fill_t fill, void *ctx) {
    if (!lagfx_gapwatch_enabled() || !last_cmd_ns || !fill) return false;
    const uint64_t age_ms = now_ns > last_cmd_ns ? (now_ns - last_cmd_ns) / 1000000ull : 0;
    if (age_ms < lagfx_gapwatch_min_ms()) {
        if (atomic_load_explicit(&G.in_gap, memory_order_relaxed)) {   /* the gap closed: the next one starts counting again */
            pthread_mutex_lock(&lk); atomic_store(&G.in_gap, 0); G.gap_samples = 0; atomic_store(&G.last_sample_ns, 0); pthread_mutex_unlock(&lk);
        }
        return false;
    }
    uint64_t last = atomic_load_explicit(&G.last_sample_ns, memory_order_relaxed);
    if (last && now_ns - last < lagfx_gapwatch_period_ms() * 1000000ull) return false;
    if (!atomic_compare_exchange_strong_explicit(&G.last_sample_ns, &last, now_ns, memory_order_relaxed, memory_order_relaxed)) return false;
    pthread_mutex_lock(&lk);
    atomic_store(&G.in_gap, 1);
    bool did = false;
    if (G.gap_samples < LAGFX_GAPWATCH_MAX_PER_GAP && atomic_load(&G.total) < LAGFX_GAPWATCH_MAX_TOTAL) {
        lagfx_gapwatch_snap_t s; memset(&s, 0, sizeof s);
        fill(ctx, &s);
        char ln[1500]; size_t o = 0;
        o += (size_t)snprintf(ln, sizeof ln, "g7-gapwatch: sample=%u last_command_age_ms=%llu last_mmio[off=0x%x %s age_ms=%llu] mmio_reads=%llu mmio_writes=%llu cmd_seq=%llu",
                              G.gap_samples + 1u, (unsigned long long)age_ms, (unsigned)atomic_load(&G.mmio_off), atomic_load(&G.mmio_wr) ? "write" : "read",
                              ms_since(now_ns, atomic_load(&G.mmio_ns)), (unsigned long long)s.mmio_reads, (unsigned long long)s.mmio_writes, (unsigned long long)s.cmd_seq);
        for (uint32_t c = 1; c <= 4u && o + 200 < sizeof ln; c++) {
            slot_t *sl = &G.chan[c];
            o += (size_t)snprintf(ln + o, sizeof ln - o, " ch%u[", c);
            if (s.ch[c].ring_ok) o += (size_t)snprintf(ln + o, sizeof ln - o, "rp=0x%x wp=0x%x pend=0x%x", s.ch[c].rp, s.ch[c].wp, (unsigned)(s.ch[c].wp - s.ch[c].rp));
            else o += (size_t)snprintf(ln + o, sizeof ln - o, "no_ring");
            o += (size_t)snprintf(ln + o, sizeof ln - o, " last_op=0x%x last_stamp=0x%x cmds=%llu age_ms=%llu cell=", (unsigned)atomic_load(&sl->op), (unsigned)atomic_load(&sl->stamp),
                                  (unsigned long long)atomic_load(&sl->n), ms_since(now_ns, atomic_load(&sl->ns)));
            if (s.ch[c].cell_ok) o += (size_t)snprintf(ln + o, sizeof ln - o, "0x%x%s]", s.ch[c].cell, s.ch[c].cell == atomic_load(&sl->stamp) ? "(=last_stamp)" : "(!=last_stamp)");
            else o += (size_t)snprintf(ln + o, sizeof ln - o, "unread]");
        }
        snprintf(ln + o, sizeof ln - o, " held_chan_mask=0x%x pipe_wait_mask=0x%x pipe_inflight=%u deferred=%u res_pending=%d gpu_faulted=%d pending_stamps=0x%x pending_displays=0x%x "
                 "irq_raised=%llu completed=%llu last_completed_stamp=0x%x cq_ok=%llu cq_failed_pre=%llu cq_hard_timeouts=%llu last_poll_age_ms=%llu (read-only; nothing answered, held, dropped or raised)",
                 s.held_chan_mask, s.pipe_wait_mask, s.pipe_inflight, s.deferred, (int)s.res_pending, (int)s.gpu_faulted, s.pending_stamps, s.pending_displays,
                 (unsigned long long)s.irq_raised, (unsigned long long)s.total_completed, s.last_completed_stamp, (unsigned long long)s.cq_ok, (unsigned long long)s.cq_failed_pre,
                 (unsigned long long)s.cq_hard_timeouts, (unsigned long long)s.last_poll_age_ms);
        emit(ln);
        G.gap_samples++; atomic_fetch_add(&G.total, 1u); did = true;
    }
    pthread_mutex_unlock(&lk);
    return did;
}

static void redef_fmt(char *b, size_t n, const lagfx_gapwatch_redef_t *r) {
    snprintf(b, n, "task=%u root_pfn=0x%llx lists_set=%u lists_fallback=%u objects=0x%llx len=0x%x placement=0x%llx len=0x%x active_objects=%u pending_stamps=0x%x held_chan_mask=0x%x",
             r->task, (unsigned long long)r->root_pfn, r->lists_set, r->lists_fallback, (unsigned long long)r->objects_addr, r->objects_len, (unsigned long long)r->placement_addr,
             r->placement_len, r->active_objects, r->pending_stamps, r->held_chan_mask);
}
void lagfx_gapwatch_redef(uint64_t now_ns, int phase, const lagfx_gapwatch_redef_t *r) {
    if (!lagfx_gapwatch_enabled() || !r) return;
    char a[400], ln[1400];
    pthread_mutex_lock(&lk);
    redef_fmt(a, sizeof a, r);
    if (phase == 0) {
        G.before = *r; G.before_ns = now_ns; G.have_before = true;
        snprintf(ln, sizeof ln, "g7-gapwatch-redef: before %s new_root_pfn=0x%llx a64_live_objects=%u since_last_ms[0x20=%llu 0x22=%llu 0x25=%llu 0x44=%llu 0x43=%llu display_0x08=%llu 0x38=%llu]",
                 a, (unsigned long long)r->new_root_pfn, r->a64_live_objects, ms_since(now_ns, atomic_load(&G.op_ns[1][0x20])), ms_since(now_ns, atomic_load(&G.op_ns[1][0x22])),
                 ms_since(now_ns, atomic_load(&G.op_ns[1][0x25])), ms_since(now_ns, atomic_load(&G.op_ns[1][0x44])), ms_since(now_ns, atomic_load(&G.op_ns[1][0x43])),
                 ms_since(now_ns, atomic_load(&G.op_ns[2][0x08])), ms_since(now_ns, atomic_load(&G.op_ns[1][0x38])));
    } else {
        const lagfx_gapwatch_redef_t *b = &G.before;
        char ch[400]; size_t o = 0; ch[0] = 0;
        #define DIFF(f, fmt, T) if (G.have_before && b->f != r->f) o += (size_t)snprintf(ch + o, sizeof ch - o, "%s" #f "(" fmt "->" fmt ")", o ? "," : "", (T)b->f, (T)r->f)
        DIFF(root_pfn, "0x%llx", unsigned long long); DIFF(lists_set, "%u", unsigned); DIFF(lists_fallback, "%u", unsigned); DIFF(objects_addr, "0x%llx", unsigned long long);
        DIFF(placement_addr, "0x%llx", unsigned long long); DIFF(objects_len, "0x%x", unsigned); DIFF(placement_len, "0x%x", unsigned); DIFF(active_objects, "%u", unsigned);
        DIFF(pending_stamps, "0x%x", unsigned); DIFF(held_chan_mask, "0x%x", unsigned); DIFF(a64_live_objects, "%u", unsigned);
        #undef DIFF
        snprintf(ln, sizeof ln, "g7-gapwatch-redef: after %s a64_live_objects=%u changed=[%s] (host cleared nothing else; objects built under the old root are rebuilt on next use) handler_ms=%llu",
                 a, r->a64_live_objects, o ? ch : "none", ms_since(now_ns, G.before_ns));
        G.have_before = false;
    }
    emit(ln);
    pthread_mutex_unlock(&lk);
}

void lagfx_gapwatch_set_sink(lagfx_gapwatch_sink_t sink) { G.sink = sink; }
uint64_t lagfx_gapwatch_lines(void) { return atomic_load(&G.total); }
void lagfx_gapwatch_reset(void) {
    pthread_mutex_lock(&lk);
    lagfx_gapwatch_sink_t s = G.sink;
    memset(&G, 0, sizeof G); G.on = -1; G.sink = s;
    pthread_mutex_unlock(&lk);
}
