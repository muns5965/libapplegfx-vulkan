/*
 * libapplegfx-vulkan — post-REDEFINE observation. See redef_obs.h. Logging and counters only; nothing here can change what the guest sees or when.
 * SPDX-License-Identifier: MIT
 */
#include "redef_obs.h"
#include "state.h"
#include "arm64_completion.h"
#include "arm64_exec_run.h"
#include "arm64_resources.h"
#include "drop_task_operand.h"
#include "../common/log.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOG_LINE_OVERHEAD 14u   /* "LAGFX [INFO] " + "\n" written around every LAGFX_LOG line */

typedef struct { uint64_t seq, ms, n; uint32_t stamp, len; uint16_t op, arg8; uint8_t src, ch, nw; uint32_t w[4]; } ent_t;

/* Cleanup burst = consecutive 0x25 remove-object / 0x22 unmap / 0x20 drop-task-cache commands (source 1) at most LAGFX_ROBS_BURST_MAX_GAP_MS apart, at least LAGFX_ROBS_BURST_MIN_CMDS of them. */
typedef struct { uint32_t k[8], n[8], other; } tab_t;
typedef struct {
    bool active, have_pre, swap_known; uint32_t n, op25, op22, op20, pre_snap_no;
    uint64_t seq0, seq1, ns0, ns1, ms0, ms1, swap_seq, swap_ms;
    tab_t rm, drop;
    char pre[4096];
} burst_t;

static struct {
    _Atomic int cmd_on, census_on;                 /* -1 = not read yet */
    pthread_mutex_t mu;
    uint32_t max_lines; uint64_t max_bytes, gapms;
    ent_t ring[LAGFX_ROBS_RING]; uint64_t ring_total; uint32_t ring_cap;   /* ring_cap = LAGFX_ROBS_RING env value (1..512) */
    bool armed, stopped; uint64_t lines, bytes;
    uint64_t last_ns, gap_idx; bool gap_start_done;
    uint32_t ring_dumps, census_lines, census_extra;
    bool train; uint32_t train_req, train_hit0, train_forgot0, trains;
    bool final_done;
    /* last swap (src 1 ch 4 op 0x08), redefine count, cleanup burst state */
    bool swap_seen; uint64_t swap_seq, swap_ns, swap_ms, cmds_since_swap;
    uint32_t redefines, redef_short; uint64_t last_burst_end_ms, last_burst_cmds, last_burst_seq;
    uint32_t bursts_logged, bursts_total, snaps;
    burst_t burst;
    lagfx_robs_sink_t sink;
    _Atomic int drop_mode;                         /* lagfx_drop_operand_mode_t of the protocol that fed the last command (0 = none yet: the default); only used to NAME the 0x20 task in lines */
} G = { .cmd_on = -1, .census_on = -1, .ring_cap = LAGFX_ROBS_RING, .mu = PTHREAD_MUTEX_INITIALIZER };

static _Atomic uint32_t CNT[LAGFX_ROBS_MAX_TASK_ID][LAGFX_ROBS_EV_COUNT];

static uint64_t env_u64(const char *n, uint64_t d) { const char *e = getenv(n); uint64_t v = e && *e ? strtoull(e, NULL, 10) : 0; return v ? v : d; }
static bool env_off(const char *n) { const char *e = getenv(n); return e && e[0] == '0' && !e[1]; }
bool lagfx_robs_cmd_enabled(void) {
    int v = atomic_load_explicit(&G.cmd_on, memory_order_relaxed);
    if (v < 0) {
        G.max_lines = (uint32_t)env_u64("LAGFX_CMD_FULL_MAX_LINES", LAGFX_ROBS_DEFAULT_MAX_LINES);   /* written before cmd_on is published */
        G.max_bytes = env_u64("LAGFX_CMD_FULL_MAX_BYTES", LAGFX_ROBS_DEFAULT_MAX_BYTES);
        G.gapms = env_u64("LAGFX_GAPDIAG_GAP_MS", 20000u);
        { uint64_t rc = env_u64("LAGFX_ROBS_RING", LAGFX_ROBS_RING); G.ring_cap = (uint32_t)(rc > LAGFX_ROBS_RING ? LAGFX_ROBS_RING : rc); }
        v = !env_off("LAGFX_CMD_FULL_AFTER_REDEFINE"); atomic_store_explicit(&G.cmd_on, v, memory_order_release);
    }
    return v != 0;
}
bool lagfx_robs_census_enabled(void) {
    int v = atomic_load_explicit(&G.census_on, memory_order_relaxed);
    if (v < 0) { v = !env_off("LAGFX_TASK_CENSUS"); atomic_store_explicit(&G.census_on, v, memory_order_relaxed); }
    return v != 0;
}
static uint64_t gap_ms(void) { return G.gapms ? G.gapms : 20000u; }   /* the same threshold as the g7-gap lines */

void lagfx_robs_set_sink(lagfx_robs_sink_t s) { G.sink = s; }
void lagfx_robs_reset(void) {
    pthread_mutex_lock(&G.mu);
    lagfx_robs_sink_t s = G.sink;
    memset(&G.ring, 0, sizeof G.ring);
    G.ring_total = 0; G.armed = G.stopped = false; G.lines = G.bytes = 0; G.last_ns = 0; G.gap_idx = 0; G.gap_start_done = false;
    G.ring_cap = LAGFX_ROBS_RING; G.swap_seen = false; G.swap_seq = G.swap_ns = G.swap_ms = G.cmds_since_swap = 0; G.redefines = G.redef_short = 0; G.last_burst_end_ms = G.last_burst_cmds = G.last_burst_seq = 0;
    G.bursts_logged = G.bursts_total = G.snaps = 0; memset(&G.burst, 0, sizeof G.burst);
    G.ring_dumps = G.census_lines = G.census_extra = 0; G.train = false; G.train_req = G.train_hit0 = G.train_forgot0 = G.trains = 0; G.final_done = false;
    G.sink = s; atomic_store(&G.drop_mode, 0);
    atomic_store(&G.cmd_on, -1); atomic_store(&G.census_on, -1);
    memset((void *)CNT, 0, sizeof CNT);
    pthread_mutex_unlock(&G.mu);
}
uint64_t lagfx_robs_full_lines(void) { pthread_mutex_lock(&G.mu); uint64_t v = G.lines; pthread_mutex_unlock(&G.mu); return v; }
uint64_t lagfx_robs_full_bytes(void) { pthread_mutex_lock(&G.mu); uint64_t v = G.bytes; pthread_mutex_unlock(&G.mu); return v; }

void lagfx_robs_note(uint32_t task, lagfx_robs_ev_t ev, uint32_t n) {
    if (task >= LAGFX_ROBS_MAX_TASK_ID || (unsigned)ev >= LAGFX_ROBS_EV_COUNT || !lagfx_robs_census_enabled()) return;
    atomic_fetch_add_explicit(&CNT[task][ev], n, memory_order_relaxed);
}
uint32_t lagfx_robs_counter(uint32_t task, lagfx_robs_ev_t ev) {
    return task < LAGFX_ROBS_MAX_TASK_ID && (unsigned)ev < LAGFX_ROBS_EV_COUNT ? atomic_load_explicit(&CNT[task][ev], memory_order_relaxed) : 0;
}

/* Output is only worth producing when the log would take it (or a test sink is installed): with LAGFX_LOG off nothing is formatted or counted against a budget. */
static bool out_open(void) { return G.sink || lagfx_log_level() >= LAGFX_LOG_LVL_INFO; }
static void emit(const char *line) { if (G.sink) G.sink(line); else LAGFX_LOG("%s", line); }

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static char src_ch(int s) { return s == 0 ? 'R' : s == 1 ? 'C' : 'D'; }
#define LLU(x) ((unsigned long long)(x))

/* ---- command line / ring entry ---- */
static lagfx_drop_operand_mode_t drop_mode(void) { return (lagfx_drop_operand_mode_t)atomic_load_explicit(&G.drop_mode, memory_order_relaxed); }
static size_t fmt_full(char *b, size_t cap, const ent_t *e) {
    size_t o = (size_t)snprintf(b, cap, "g7-cmdfull: #%llu +%llums %c ch=%u op=0x%04x n=%llu st=0x%08x len=%u b=%u a=", LLU(e->seq), LLU(e->ms), src_ch(e->src), e->ch, e->op, LLU(e->n), e->stamp, e->len, e->arg8);
    if (!e->nw && o < cap) o += (size_t)snprintf(b + o, cap - o, "-");
    for (uint32_t i = 0; i < e->nw && o < cap; i++) o += (size_t)snprintf(b + o, cap - o, "%s%x", i ? "," : "", e->w[i]);
    if (o < cap) {   /* named arguments of the ops whose layout the host code already decodes (same positions as the handlers) */
        if (e->op == 0x38 && e->nw >= 4) o += (size_t)snprintf(b + o, cap - o, " define[slot=%u task=%u root_pfn=0x%x]", e->w[0], e->w[0] >> 1, e->w[3]);
        else if (e->op == 0x20 && e->src == 1 && e->nw >= 1) o += (size_t)snprintf(b + o, cap - o, " drop_task_cache[slot=%u task=%u]%s", e->w[0], lagfx_drop_task_from_operand_mode(drop_mode(), e->w[0]), drop_mode() == LAGFX_DROP_OPERAND_TASK ? " operand=task (LAGFX_DROP_TASK_OPERAND: slot= is the raw operand = the task id)" : "");
        else if (e->op == 0x25 && e->src == 1 && e->nw >= 2) o += (size_t)snprintf(b + o, cap - o, " remove_object[task=%u ref=0x%x]", e->w[0], e->w[1]);
        else if (e->op == 0x44 && e->nw >= 1) o += (size_t)snprintf(b + o, cap - o, " set_lists[task=%u]", e->w[0]);
    }
    return o < cap ? o : cap - 1;
}
static size_t fmt_ring_entry(char *b, size_t cap, const ent_t *e) {
    size_t o = (size_t)snprintf(b, cap, "#%llu+%llums %c%u 0x%04x n%llu st=0x%x a=", LLU(e->seq), LLU(e->ms), src_ch(e->src), e->ch, e->op, LLU(e->n), e->stamp);
    for (uint32_t i = 0; i < e->nw && i < 2u && o < cap; i++) o += (size_t)snprintf(b + o, cap - o, "%s%x", i ? "," : "", e->w[i]);
    if (!e->nw && o < cap) o += (size_t)snprintf(b + o, cap - o, "-");
    return o < cap ? o : cap - 1;
}

static const ent_t *ring_at(uint64_t i) { return &G.ring[i % G.ring_cap]; }
static uint64_t ring_have(void) { return G.ring_total < G.ring_cap ? G.ring_total : G.ring_cap; }

/* under G.mu. Dumps the last entries in chunks of LAGFX_ROBS_DUMP_CHUNK per line ("chunk=i/k"). Two kinds:
 * reserved (pre-redefine, final): always the whole ring, never counted against LAGFX_ROBS_MAX_RING_DUMPS, once per run each (the callers guard that);
 * normal (gap-start / gap-end): counted against LAGFX_ROBS_MAX_RING_DUMPS; only the first LAGFX_ROBS_FULL_GAP_DUMPS of them are the whole ring, later ones the last chunk (64). */
static void ring_dump(const char *reason, uint64_t extra_ms, bool only_last, bool reserved) {
    char tag[16];
    if (!reserved) {
        if (G.ring_dumps >= LAGFX_ROBS_MAX_RING_DUMPS) return;
    }
    uint64_t have = ring_have();
    if (!have) return;
    uint64_t n = only_last ? 1u : have;
    if (!reserved) { G.ring_dumps++; if (!only_last && G.ring_dumps > LAGFX_ROBS_FULL_GAP_DUMPS && n > LAGFX_ROBS_DUMP_CHUNK) n = LAGFX_ROBS_DUMP_CHUNK; snprintf(tag, sizeof tag, "%u", G.ring_dumps); }
    else snprintf(tag, sizeof tag, "R");
    const uint64_t chunks = (n + LAGFX_ROBS_DUMP_CHUNK - 1u) / LAGFX_ROBS_DUMP_CHUNK, first = G.ring_total - n;
    char b[8192];
    for (uint64_t c = 0; c < chunks; c++) {
        const uint64_t lo = first + c * LAGFX_ROBS_DUMP_CHUNK, hi = lo + LAGFX_ROBS_DUMP_CHUNK < G.ring_total ? lo + LAGFX_ROBS_DUMP_CHUNK : G.ring_total;
        size_t o = (size_t)snprintf(b, sizeof b, "g7-cmdring: reason=%s idle_or_gap_ms=%llu entries=%llu of_total_cmds=%llu ring=%u dump=%s chunk=%llu/%llu [", reason, LLU(extra_ms), LLU(n), LLU(G.ring_total), G.ring_cap, tag, LLU(c + 1u), LLU(chunks));
        for (uint64_t i = lo; i < hi && o + 120 < sizeof b; i++) {
            o += (size_t)snprintf(b + o, sizeof b - o, "%s", i == lo ? "" : " | ");
            o += fmt_ring_entry(b + o, sizeof b - o, ring_at(i));
        }
        snprintf(b + o, sizeof b - o, "]");
        emit(b);
    }
}

/* under G.mu: one full line, with the budget. */
static void full_line(const ent_t *e) {
    if (!G.armed || G.stopped) return;
    char b[512]; size_t n = fmt_full(b, sizeof b, e);
    const char *why = G.lines + 1u > G.max_lines ? "max_lines" : G.bytes + n + LOG_LINE_OVERHEAD > G.max_bytes ? "max_bytes" : NULL;
    if (why) {
        G.stopped = true;
        char s[400]; snprintf(s, sizeof s, "g7-cmdfull-stop: reason=%s lines=%llu bytes=%llu limit_lines=%u limit_bytes=%llu stopped_before_seq=%llu (later commands: only the g7-cmdring dumps, the sampled diag cmd lines and the counters; nothing is dropped from execution)",
                 why, LLU(G.lines), LLU(G.bytes), G.max_lines, LLU(G.max_bytes), LLU(e->seq));
        emit(s);
        return;
    }
    G.lines++; G.bytes += n + LOG_LINE_OVERHEAD;
    emit(b);
}

/* ---- census ---- */
typedef struct { bool locked, have; uint32_t mirror, render, render_empty, compute, compute_dead; uint64_t created, destroyed, deferred; } live_t;
static void live_read(lagfx_protocol_t *p, uint32_t task, bool locked, live_t *o) {
    memset(o, 0, sizeof *o);
    o->locked = locked;
    if (!locked) return;
    lagfx_a64_task_census_t c;
    o->have = lagfx_a64_exec_task_census(p, task, &c);
    if (o->have) o->mirror = c.mirror, o->render = c.render, o->render_empty = c.render_empty, o->compute = c.compute, o->compute_dead = c.compute_dead;
}
static size_t fmt_task(char *b, size_t cap, lagfx_protocol_t *p, uint32_t t, bool locked) {
    const lagfx_task_entry_t *te = lagfx_protocol_find_task(p, t);
    live_t l; live_read(p, t, locked, &l);
#define C(ev) lagfx_robs_counter(t, LAGFX_ROBS_##ev)
    size_t o = (size_t)snprintf(b, cap, " task=%u[entry=%d root_pfn=0x%llx", t, te && te->live ? 1 : 0, LLU(te ? te->root_page_pfn : 0));
    if (l.have) o += (size_t)snprintf(b + o, cap - o, " live_mirror=%u live_render=%u render_nodes_without_object=%u live_compute_kernels=%u compute_kernels_invalid_parked=%u", l.mirror, l.render, l.render_empty, l.compute, l.compute_dead);
    else o += (size_t)snprintf(b + o, cap - o, " live=n/a(%s)", locked ? "no executor state" : "executor lock busy");
    o += (size_t)snprintf(b + o, cap - o, " created[mirror=%u render=%u compute=%u]", C(MIRROR_CREATED), C(RENDER_CREATED), C(COMPUTE_CREATED));
    o += (size_t)snprintf(b + o, cap - o, " removed[mirror_by_0x25=%u mirror_by_0x20=%u render_by_0x20=%u render_nodes_empty_by_0x20=%u compute_by_0x20=%u render_invalidated=%u]", C(MIRROR_FORGOT_0X25), C(MIRROR_DROPPED_0X20), C(RENDER_DROPPED_0X20), C(RENDER_EMPTY_DROPPED_0X20), C(COMPUTE_DROPPED_0X20), C(RENDER_INVALIDATED));
    o += (size_t)snprintf(b + o, cap - o, " rebuilt[mirror_root=%u mirror_entry=%u render_root=%u render_entry=%u compute_replaced=%u]", C(MIRROR_REBUILT_ROOT), C(MIRROR_REPLACED), C(RENDER_REBUILT_ROOT), C(RENDER_REBUILT_ENTRY), C(COMPUTE_REPLACED));
    o += (size_t)snprintf(b + o, cap - o, " requests[remove_0x25=%u of_which_ref_in_active_set=%u drop_0x20=%u]]", C(REQ_REMOVE_0X25), C(REQ_REMOVE_ACTIVE_HIT), C(REQ_DROP_0X20));
#undef C
    return o < cap ? o : cap - 1;
}
/* tasks worth a mention: a live task entry or any non-zero counter. Returns how many were put into ids (max 8); *more = how many were left out. */
static uint32_t census_tasks(lagfx_protocol_t *p, uint32_t *ids, uint32_t *more) {
    uint32_t n = 0, extra = 0;
    for (uint32_t t = 0; t < LAGFX_ROBS_MAX_TASK_ID; t++) {
        bool any = false;
        const lagfx_task_entry_t *te = lagfx_protocol_find_task(p, t);
        if (te && te->live) any = true;
        for (uint32_t e = 0; e < LAGFX_ROBS_EV_COUNT && !any; e++) any = lagfx_robs_counter(t, (lagfx_robs_ev_t)e) != 0;
        if (!any) continue;
        if (n < 8u) ids[n++] = t; else extra++;
    }
    *more = extra;
    return n;
}
/* Formats one census line into b (no budget, no emit). Takes the executor lock only with a try: a census must never make the drain wait. The lock is recursive for the thread that holds it. */
static bool census_fmt(lagfx_protocol_t *p, const char *when, const char *detail, char *b, size_t cap) {
    if (!p || !lagfx_robs_census_enabled() || !out_open()) return false;
    bool locked = lagfx_a64_exec_trylock(p);
    uint32_t ids[8], more = 0, n = census_tasks(p, ids, &more);
    size_t o = (size_t)snprintf(b, cap, "g7-task-census: when=%s %s locked=%d tasks=%u", when, detail ? detail : "", locked ? 1 : 0, n + more);
    uint32_t listed = 0;
    for (uint32_t i = 0; i < n && o + 1000 < cap; i++, listed++) o += fmt_task(b + o, cap - o, p, ids[i], locked);
    if (n + more > listed && o + 40 < cap) snprintf(b + o, cap - o, " more_tasks_not_listed=%u", n + more - listed);
    if (locked) lagfx_a64_exec_unlock(p);
    return true;
}
static void census(lagfx_protocol_t *p, const char *when, const char *detail) {
    if (!p || !lagfx_robs_census_enabled() || !out_open()) return;
    pthread_mutex_lock(&G.mu);
    /* the REDEFINE and the final census have 8 lines of their own: gaps / drops earlier in the run cannot use them up */
    const bool own = !strcmp(when, "redefine") || !strcmp(when, "final");
    bool room = G.census_lines < LAGFX_ROBS_MAX_CENSUS; if (room) G.census_lines++; else if (own && G.census_extra < 8u) { room = true; G.census_extra++; G.census_lines++; }
    pthread_mutex_unlock(&G.mu);
    if (!room) return;
    char b[4096];
    if (census_fmt(p, when, detail, b, sizeof b)) emit(b);
}

static uint32_t sum_ev(lagfx_robs_ev_t ev) { uint32_t n = 0; for (uint32_t t = 0; t < LAGFX_ROBS_MAX_TASK_ID; t++) n += lagfx_robs_counter(t, ev); return n; }

/* ---- remove-object train: the 0x25 commands in a row are summarised once, when the next other command arrives ---- */
static void train_end(lagfx_protocol_t *p, const char *why) {   /* called WITHOUT G.mu */
    pthread_mutex_lock(&G.mu);
    bool had = G.train; uint32_t req = G.train_req, hit = sum_ev(LAGFX_ROBS_REQ_REMOVE_ACTIVE_HIT) - G.train_hit0, fg = sum_ev(LAGFX_ROBS_MIRROR_FORGOT_0X25) - G.train_forgot0, k = G.trains + 1u;
    G.train = false; G.train_req = 0;
    if (had) G.trains = k;
    pthread_mutex_unlock(&G.mu);
    if (!had || !lagfx_robs_census_enabled() || !out_open() || k > 16u) return;
    char d[320]; snprintf(d, sizeof d, "train=%u ended_by=%s remove_0x25_requests=%u ref_in_active_set(old 'removed=1')=%u mirror_objects_released_by_0x25=%u (0x25 releases mirror objects only; render / compute objects are not touched by it)", k, why, req, hit, fg);
    census(p, "remove-train-end", d);
}

/* ---- cleanup bursts + the pre-REDEFINE summary (observation only) ---- */
#define BURST_GAP_NS ((uint64_t)LAGFX_ROBS_BURST_MAX_GAP_MS * 1000000ull)
static bool is_cleanup_op(int src, uint16_t op) { return src == 1 && (op == 0x25 || op == 0x22 || op == 0x20); }
static bool is_swap_cmd(int src, uint32_t ch, uint16_t op) { return src == 1 && ch == 4u && op == 0x08; }
static void tab_add(tab_t *t, uint32_t key) {
    for (uint32_t i = 0; i < 8u; i++) { if (t->n[i] && t->k[i] == key) { t->n[i]++; return; } }
    for (uint32_t i = 0; i < 8u; i++) { if (!t->n[i]) { t->k[i] = key; t->n[i] = 1; return; } }
    t->other++;
}
static size_t tab_fmt(char *b, size_t cap, const tab_t *t, bool slot_key) {
    size_t o = 0;
    for (uint32_t i = 0; i < 8u && t->n[i] && o + 64 < cap; i++) {
        if (slot_key) o += (size_t)snprintf(b + o, cap - o, "%stask%u(%s=%u)=%u", i ? " " : "", lagfx_drop_task_from_operand_mode(drop_mode(), t->k[i]), drop_mode() == LAGFX_DROP_OPERAND_TASK ? "operand" : "slot", t->k[i], t->n[i]);
        else o += (size_t)snprintf(b + o, cap - o, "%stask%u=%u", i ? " " : "", t->k[i], t->n[i]);
    }
    if (t->other && o + 32 < cap) o += (size_t)snprintf(b + o, cap - o, "%sother_tasks=%u", o ? " " : "", t->other);
    if (!o) o += (size_t)snprintf(b, cap, "-");
    return o;
}
/* the task a command is about, for the ops whose first payload word the handlers decode as a task / slot */
static bool ent_task(const ent_t *e, uint32_t *t) {
    if (e->src != 1 || e->nw < 1) return false;
    switch (e->op) { case 0x25: case 0x44: *t = e->w[0]; return true; case 0x20: *t = lagfx_drop_task_from_operand_mode(drop_mode(), e->w[0]); return true; case 0x38: *t = e->w[0] >> 1; return true; default: return false; }
}
/* under G.mu */
static void burst_add(burst_t *B, const ent_t *e) {
    B->n++; B->seq1 = e->seq; B->ms1 = e->ms;
    if (e->op == 0x25) { B->op25++; tab_add(&B->rm, e->nw ? e->w[0] : 0xffffffffu); }
    else if (e->op == 0x22) B->op22++;
    else { B->op20++; tab_add(&B->drop, e->nw ? e->w[0] : 0xffffffffu); }
}
/* Outside G.mu. Prints the pre census, the summary and the post census of a confirmed burst (the caller checked n >= MIN and the budget). */
static void burst_emit(lagfx_protocol_t *p, const burst_t *B, uint32_t no, const char *why) {
    if (B->have_pre) emit(B->pre);
    else { char u[160]; snprintf(u, sizeof u, "g7-task-census: when=cleanup-burst-pre burst_start_seq=%llu unavailable (census snapshot budget used up)", LLU(B->seq0)); emit(u); }
    char rm[256], dr[256], sw[96];
    tab_fmt(rm, sizeof rm, &B->rm, false); tab_fmt(dr, sizeof dr, &B->drop, true);
    if (B->swap_known) snprintf(sw, sizeof sw, "since_last_swap_ms=%llu last_swap_seq=%llu", LLU(B->ms0 >= B->swap_ms ? B->ms0 - B->swap_ms : 0), LLU(B->swap_seq)); else snprintf(sw, sizeof sw, "since_last_swap_ms=n/a (no swap seen yet)");
    char b[1400];
    snprintf(b, sizeof b, "g7-cleanup-burst: burst=%u cmds=%u start_seq=%llu end_seq=%llu start=+%llums end=+%llums span_ms=%llu %s ended_by=%s by_op[remove_object_0x25=%u unmap_0x22=%u drop_task_cache_0x20=%u] "
             "task_object_remove_0x25[%s] task_cache_drop_0x20[%s] unmap_0x22_task=n/a (the command names no task) (a task-N cache drop and a task-M object remove are separate events; a REDEFINE is a third: see g7-prestop-summary)",
             no, B->n, LLU(B->seq0), LLU(B->seq1), LLU(B->ms0), LLU(B->ms1), LLU(B->ms1 >= B->ms0 ? B->ms1 - B->ms0 : 0), sw, why, B->op25, B->op22, B->op20, rm, dr);
    emit(b);
    char d[160], c[4096]; snprintf(d, sizeof d, "burst_end_seq=%llu cmds=%u (state after the last cleanup command, ended_by=%s)", LLU(B->seq1), B->n, why);
    if (census_fmt(p, "cleanup-burst-post", d, c, sizeof c)) emit(c);
}
/* under G.mu: closes the open candidate; true (and *out filled) when it was a burst worth logging. */
static bool burst_close(burst_t *out) {
    burst_t *B = &G.burst;
    if (!B->active) return false;
    B->active = false;
    if (B->n < LAGFX_ROBS_BURST_MIN_CMDS) return false;
    G.bursts_total++; G.last_burst_end_ms = B->ms1; G.last_burst_cmds = B->n; G.last_burst_seq = B->seq1;
    if (G.bursts_logged >= LAGFX_ROBS_MAX_BURSTS) return false;
    G.bursts_logged++; B->pre_snap_no = G.bursts_logged;
    memcpy(out, B, sizeof *B);
    return true;
}

/* under G.mu: g7-prestop-summary. first=1: the composition of everything since the last swap; later REDEFINEs: the short form. */
static void prestop_summary(uint32_t task, bool first) {
    const ent_t *last = G.ring_total ? ring_at(G.ring_total - 1u) : NULL;
    char b[1800]; size_t o;
    const uint64_t now_ms = last ? last->ms : 0;
    char sw[160];
    if (G.swap_seen) snprintf(sw, sizeof sw, "last_swap_seq=%llu last_swap=+%llums since_last_swap_ms=%llu cmds_since_last_swap=%llu", LLU(G.swap_seq), LLU(G.swap_ms), LLU(now_ms >= G.swap_ms ? now_ms - G.swap_ms : 0), LLU(G.cmds_since_swap));
    else snprintf(sw, sizeof sw, "last_swap=none_seen cmds_since_last_swap=n/a");
    char bu[160];
    if (G.bursts_total) snprintf(bu, sizeof bu, "last_cleanup_burst[cmds=%llu end_seq=%llu ended_ms_before_redefine=%llu bursts_seen=%u]", LLU(G.last_burst_cmds), LLU(G.last_burst_seq), LLU(now_ms >= G.last_burst_end_ms ? now_ms - G.last_burst_end_ms : 0), G.bursts_total);
    else snprintf(bu, sizeof bu, "last_cleanup_burst=none");
    o = (size_t)snprintf(b, sizeof b, "g7-prestop-summary: redefine=%u task=%u at=+%llums short=%d %s (counts include the REDEFINE command itself) %s", G.redefines, task, LLU(now_ms), first ? 0 : 1, sw, bu);
    if (first) {
        struct { uint32_t key, n; } ops[16]; uint32_t nops = 0, other_ops = 0; tab_t tk; memset(&tk, 0, sizeof tk); uint32_t no_task = 0, comp = 0;
        uint64_t have = ring_have(); int64_t i = (int64_t)G.ring_total - 1; bool found = false; uint64_t lo = G.ring_total - have;
        for (; i >= (int64_t)lo; i--) { const ent_t *e = ring_at((uint64_t)i); if (is_swap_cmd(e->src, e->ch, e->op)) { found = true; break; } }
        uint64_t from = found ? (uint64_t)i + 1u : lo;
        for (uint64_t k = from; k < G.ring_total; k++) {
            const ent_t *e = ring_at(k); uint32_t key = (uint32_t)e->src << 16 | e->op, t; bool hit = false; comp++;
            for (uint32_t j = 0; j < nops; j++) if (ops[j].key == key) { ops[j].n++; hit = true; break; }
            if (!hit) { if (nops < 16u) { ops[nops].key = key; ops[nops].n = 1; nops++; } else other_ops++; }
            if (ent_task(e, &t)) tab_add(&tk, t); else no_task++;
        }
        o += (size_t)snprintf(b + o, sizeof b - o, " composition[from_ring=%u of_%llu_cmds swap_in_ring=%d%s] by_op[", comp, LLU(G.swap_seen ? G.cmds_since_swap : G.ring_total), found ? 1 : 0, found || !G.swap_seen ? "" : " (older than the ring: composition covers only the last ring entries)");
        for (uint32_t j = 0; j < nops && o + 48 < sizeof b; j++) o += (size_t)snprintf(b + o, sizeof b - o, "%s%c:0x%04x=%u", j ? " " : "", src_ch((int)(ops[j].key >> 16)), ops[j].key & 0xffffu, ops[j].n);
        if (other_ops) o += (size_t)snprintf(b + o, sizeof b - o, " other=%u", other_ops);
        o += (size_t)snprintf(b + o, sizeof b - o, "] by_task[");
        char tb[256]; tab_fmt(tb, sizeof tb, &tk, false);
        o += (size_t)snprintf(b + o, sizeof b - o, "%s no_task_cmds=%u (task = first payload word of 0x25 / 0x44, >>1 of the slot for 0x38; for 0x20 per LAGFX_DROP_TASK_OPERAND, default >>1)]", tb, no_task);
    }
    emit(b);
}

/* ---- public hooks ---- */
static bool e_is_drop(const uint8_t *raw) { return raw[0] == 0x20 && raw[1] == 0; }
void lagfx_robs_cmd(lagfx_protocol_t *p, uint64_t now_ns, uint64_t t0_ns, int src, uint32_t chan, uint64_t seq, uint64_t op_n, const uint8_t *raw, uint32_t length) {
    if (!raw || length < 12u || !lagfx_robs_cmd_enabled() || !out_open()) return;
    ent_t e; memset(&e, 0, sizeof e);
    if (p && e_is_drop(raw)) atomic_store_explicit(&G.drop_mode, (int)lagfx_drop_operand_mode_peek(p), memory_order_relaxed);   /* the handler resolves (and logs once) the same value; this only mirrors it for the lines, without logging or storing */
    e.seq = seq; e.ms = now_ns > t0_ns ? (now_ns - t0_ns) / 1000000ull : 0; e.n = op_n; e.src = (uint8_t)src; e.ch = (uint8_t)chan;
    e.op = (uint16_t)(raw[0] | raw[1] << 8); e.arg8 = (uint16_t)(raw[2] | raw[3] << 8); e.len = rd32(raw + 4); e.stamp = rd32(raw + 8);
    const uint64_t off = 12u + (uint64_t)e.arg8 * 8u;   /* header, barrier slots, payload */
    if (length > off) { uint64_t nb = length - off; e.nw = nb / 4u > 4u ? 4u : (uint8_t)(nb / 4u); for (uint32_t i = 0; i < e.nw; i++) e.w[i] = rd32(raw + off + 4u * i); }
    bool train_cont = src == 1 && e.op == 0x25, end_train = false, gap_end = false, gap_start_late = false; uint64_t gap_len = 0, gap_no = 0;
    const bool cen = lagfx_robs_census_enabled(), cleanup = is_cleanup_op(src, e.op);
    burst_t done; bool have_done = false, snap = false; char why[64] = "";
    pthread_mutex_lock(&G.mu);
    const uint64_t thr = gap_ms();
    if (G.last_ns && now_ns > G.last_ns && (now_ns - G.last_ns) / 1000000ull >= thr) {
        gap_end = true; gap_len = (now_ns - G.last_ns) / 1000000ull; gap_no = ++G.gap_idx;
        if (gap_no <= LAGFX_ROBS_MAX_GAPS && !G.gap_start_done) { ring_dump("gap-start(late: found when the first command after the gap arrived)", gap_len, false, false); gap_start_late = true; }
    }
    G.gap_start_done = false; G.last_ns = now_ns;
    if (G.train && !train_cont) end_train = true;
    if (train_cont) { if (!G.train) { G.train = true; G.train_req = 0; G.train_hit0 = sum_ev(LAGFX_ROBS_REQ_REMOVE_ACTIVE_HIT); G.train_forgot0 = sum_ev(LAGFX_ROBS_MIRROR_FORGOT_0X25); } G.train_req++; }
    G.ring[G.ring_total % G.ring_cap] = e; G.ring_total++;
    if (gap_end && gap_no <= LAGFX_ROBS_MAX_GAPS) ring_dump("gap-end", gap_len, true, false);
    full_line(&e);
    /* last swap + commands since it (exact counters, independent of the ring size) */
    if (is_swap_cmd(src, chan, e.op)) { G.swap_seen = true; G.swap_seq = seq; G.swap_ns = now_ns; G.swap_ms = e.ms; G.cmds_since_swap = 0; } else if (G.swap_seen) G.cmds_since_swap++;
    /* cleanup burst: consecutive 0x25 / 0x22 / 0x20, each at most LAGFX_ROBS_BURST_MAX_GAP_MS after the previous one */
    if (cen) {
        if (G.burst.active && (!cleanup || now_ns - G.burst.ns1 > BURST_GAP_NS)) {
            if (cleanup) snprintf(why, sizeof why, "gap>%ums", LAGFX_ROBS_BURST_MAX_GAP_MS); else snprintf(why, sizeof why, "next-command(op=0x%04x %c ch=%u)", e.op, src_ch(src), chan);
            have_done = burst_close(&done);
        }
        if (cleanup) {
            burst_t *B = &G.burst;
            if (!B->active) {
                memset(B, 0, sizeof *B); B->active = true; B->seq0 = seq; B->ns0 = now_ns; B->ms0 = e.ms; B->swap_known = G.swap_seen; B->swap_seq = G.swap_seq; B->swap_ms = G.swap_ms;
                if (G.snaps < LAGFX_ROBS_MAX_BURST_SNAPS && G.bursts_logged < LAGFX_ROBS_MAX_BURSTS) { snap = true; G.snaps++; }
            }
            burst_add(B, &e); B->ns1 = now_ns;
        }
    }
    pthread_mutex_unlock(&G.mu);
    (void)gap_start_late;
    if (have_done) burst_emit(p, &done, done.pre_snap_no, why);
    if (snap) {   /* the state just before this first cleanup command is dispatched (this hook runs before the dispatch); kept only if the candidate turns into a burst */
        char d[96], c[4096]; snprintf(d, sizeof d, "burst_start_seq=%llu (state just before the first cleanup command of a possible burst)", LLU(seq));
        bool ok = census_fmt(p, "cleanup-burst-pre", d, c, sizeof c);
        pthread_mutex_lock(&G.mu);
        if (G.burst.active && G.burst.seq0 == seq && ok) { memcpy(G.burst.pre, c, sizeof G.burst.pre); G.burst.have_pre = true; }
        pthread_mutex_unlock(&G.mu);
    }
    if (end_train) train_end(p, "next-command");
    if (gap_end && gap_no <= LAGFX_ROBS_MAX_GAPS) { char d[96]; snprintf(d, sizeof d, "gap=%llu gap_ms=%llu (no command ran during the gap)", LLU(gap_no), LLU(gap_len)); census(p, "gap-end", d); }
}

void lagfx_robs_tick(lagfx_protocol_t *p, uint64_t now_ns) {
    if (!lagfx_robs_cmd_enabled() || !out_open()) return;
    pthread_mutex_lock(&G.mu);
    bool fire = false; uint64_t idle = 0, no = G.gap_idx + 1u;
    if (G.last_ns && now_ns > G.last_ns && !G.gap_start_done && (idle = (now_ns - G.last_ns) / 1000000ull) >= gap_ms() && no <= LAGFX_ROBS_MAX_GAPS) {
        G.gap_start_done = true; fire = true; ring_dump("gap-start", idle, false, false);
    }
    burst_t done; bool have_done = false;
    if (lagfx_robs_census_enabled() && G.burst.active && now_ns > G.burst.ns1 && now_ns - G.burst.ns1 > BURST_GAP_NS) have_done = burst_close(&done);
    pthread_mutex_unlock(&G.mu);
    if (have_done) burst_emit(p, &done, done.pre_snap_no, "timer(no further command)");
    if (fire) { char d[96]; snprintf(d, sizeof d, "gap=%llu idle_ms=%llu (timer)", LLU(no), LLU(idle)); census(p, "gap-start", d); }
}

void lagfx_robs_redefine(lagfx_protocol_t *p, uint32_t task, uint64_t old_root_pfn, uint64_t new_root_pfn) {
    if (!p) return;
    if (lagfx_robs_cmd_enabled() && out_open()) {
        pthread_mutex_lock(&G.mu);
        G.redefines++;
        if (G.armed && G.redef_short < LAGFX_ROBS_MAX_REDEF_SUMMARIES) { G.redef_short++; prestop_summary(task, false); }
        if (!G.armed) {
            G.armed = true;
            char s[360]; snprintf(s, sizeof s, "g7-cmdfull-start: armed by the first REDEFINE (task=%u old_root_pfn=0x%llx new_root_pfn=0x%llx) at cmd_seq=%llu; one g7-cmdfull line per command from here (the REDEFINE's own command first), max %u lines / %llu bytes",
                     task, LLU(old_root_pfn), LLU(new_root_pfn), LLU(p->diag2.seq), G.max_lines, LLU(G.max_bytes));
            emit(s);
            if (G.ring_total) full_line(ring_at(G.ring_total - 1u));   /* the 0x38 that triggered it was recorded just before it was dispatched */
            ring_dump("pre-redefine", 0, false, true);   /* the whole ring (<= 512 commands) including the 0x38 itself: the commands that led to the first REDEFINE */
            prestop_summary(task, true);
        }
        pthread_mutex_unlock(&G.mu);
    }
    char d[160]; snprintf(d, sizeof d, "task=%u old_root_pfn=0x%llx new_root_pfn=0x%llx (before the handler changes anything)", task, LLU(old_root_pfn), LLU(new_root_pfn));
    census(p, "redefine", d);
}

void lagfx_robs_drop_begin(lagfx_protocol_t *p, lagfx_robs_drop_t *d, uint32_t slot, uint32_t task) {
    if (!d) return;
    memset(d, 0, sizeof *d);
    d->task = task; d->slot = slot;
    lagfx_robs_note(task, LAGFX_ROBS_REQ_DROP_0X20, 1);
    if (!p || !lagfx_robs_census_enabled()) return;
    for (uint32_t e = 0; e < LAGFX_ROBS_EV_COUNT; e++) d->c0[e] = lagfx_robs_counter(task, (lagfx_robs_ev_t)e);
    const lagfx_a64_stats_t *st = lagfx_a64_res_stats(p);
    d->res_deferred0 = st->deferred_frees; d->res_created0 = st->created; d->res_destroyed0 = st->destroyed;
    bool locked = lagfx_a64_exec_trylock(p);
    live_t l; live_read(p, task, locked, &l);
    if (locked) lagfx_a64_exec_unlock(p);
    d->live_ok = l.have; d->mirror0 = l.mirror; d->render0 = l.render; d->render_empty0 = l.render_empty; d->compute0 = l.compute; d->compute_dead0 = l.compute_dead;
}

void lagfx_robs_drop_end(lagfx_protocol_t *p, const lagfx_robs_drop_t *d, bool task_live) {
    if (!p || !d || !lagfx_robs_census_enabled() || !out_open()) return;
    const uint32_t t = d->task;
    bool locked = lagfx_a64_exec_trylock(p);
    live_t l; live_read(p, t, locked, &l);
    if (locked) lagfx_a64_exec_unlock(p);
    const lagfx_a64_stats_t *st = lagfx_a64_res_stats(p);
#define D(ev) (lagfx_robs_counter(t, LAGFX_ROBS_##ev) - d->c0[LAGFX_ROBS_##ev])
    char b[1400]; size_t o = (size_t)snprintf(b, sizeof b, "g7-task-drop: slot=%u task=%u entry_live=%d released_by_this_0x20[mirror=%u render=%u render_nodes_without_object=%u compute_kernels=%u] mirror_frees_parked_until_fence=%llu mirror_frees_done_now=%llu",
                                              d->slot, t, task_live ? 1 : 0, D(MIRROR_DROPPED_0X20), D(RENDER_DROPPED_0X20), D(RENDER_EMPTY_DROPPED_0X20), D(COMPUTE_DROPPED_0X20),
                                              LLU(st->deferred_frees - d->res_deferred0), LLU(st->destroyed - d->res_destroyed0));
#undef D
    if (d->live_ok && l.have) o += (size_t)snprintf(b + o, sizeof b - o, " live_before[mirror=%u render=%u compute=%u] live_after[mirror=%u render=%u compute=%u compute_invalid_parked=%u]",
                                                    d->mirror0, d->render0, d->compute0, l.mirror, l.render, l.compute, l.compute_dead);
    else o += (size_t)snprintf(b + o, sizeof b - o, " live=n/a");
    snprintf(b + o, sizeof b - o, " (released = left the table now; a mirror object may stay allocated until the in-flight fence signalled)");
    pthread_mutex_lock(&G.mu);
    bool room = G.census_lines < LAGFX_ROBS_MAX_CENSUS; if (room) G.census_lines++;
    pthread_mutex_unlock(&G.mu);
    if (!room) return;
    emit(b);
    char dd[80]; snprintf(dd, sizeof dd, "slot=%u task=%u (after the drop)", d->slot, t);
    census(p, "drop-task-cache", dd);
}

void lagfx_robs_final(lagfx_protocol_t *p, uint64_t now_ns) {
    if (!lagfx_robs_cmd_enabled() && !lagfx_robs_census_enabled()) return;
    if (!out_open()) return;
    train_end(p, "end-of-run");
    { burst_t done; bool have_done = false; pthread_mutex_lock(&G.mu); if (lagfx_robs_census_enabled()) have_done = burst_close(&done); pthread_mutex_unlock(&G.mu); if (have_done) burst_emit(p, &done, done.pre_snap_no, "end-of-run"); }
    pthread_mutex_lock(&G.mu);
    if (G.final_done) { pthread_mutex_unlock(&G.mu); return; }
    G.final_done = true;
    uint64_t idle = G.last_ns && now_ns > G.last_ns ? (now_ns - G.last_ns) / 1000000ull : 0;
    if (lagfx_robs_cmd_enabled()) {
        ring_dump("final", idle, false, true);
        char s[360]; snprintf(s, sizeof s, "g7-cmdfull-final: armed=%d lines=%llu bytes=%llu stopped=%d limit_lines=%u limit_bytes=%llu ring_dumps=%u census_lines=%u gaps_seen=%llu cmds_seen=%llu",
                 G.armed ? 1 : 0, LLU(G.lines), LLU(G.bytes), G.stopped ? 1 : 0, G.max_lines, LLU(G.max_bytes), G.ring_dumps, G.census_lines, LLU(G.gap_idx), LLU(G.ring_total));
        emit(s);
    }
    pthread_mutex_unlock(&G.mu);
    census(p, "final", "(end of run)");
}
