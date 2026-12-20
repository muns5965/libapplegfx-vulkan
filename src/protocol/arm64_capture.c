/*
 * libapplegfx-vulkan — ARM64 render replay capture: writer. Format and sync assumptions: arm64_capture.h. Recorder interface: arm64_capture_rec.h.
 */
#include "arm64_capture.h"
#include "arm64_capture_rec.h"
#include "arm64_ccap.h"
#include "arm64_dump.h"
#include "arm64_pipeline.h"
#include "../common/log.h"

#include "arm64_hold.h"
#include "gap_diag.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

bool lagfx_a64_capture_enabled(void) {
    const char *e = getenv("LAGFX_ARM64_DUMP_DATA");
    return lagfx_a64_dump_enabled() && e && e[0] == '1' && !e[1];
}



#include "arm64_capq.inc"

bool lagfx_a64_capture_async_enabled(void) { const char *e = getenv("LAGFX_CAPTURE_ASYNC"); return e && e[0] == '1' && !e[1]; }

/* ---------------------------------------------------------------- always-on census + optional metadata trace ---- */
/* Cheap counters only (no blobs): independent of every LAGFX_ARM64_DUMP_DATA limit, so a report can always state the capture rate. */
/* capture-context bookkeeping lives with the recorder state below (stubbed without Vulkan) */
typedef struct { uint32_t begun, done, failed, last_begin, recorded, written; char run_id[56]; } cap_stats_t;
static void cap_stats_get(cap_stats_t *o);
int lagfx_a64_exec_census_line(lagfx_protocol_t *p, char *buf, size_t n) {
    if (!p || !buf || !n) return 0;
    const __typeof__(p->diag2.exec) *X = &p->diag2.exec;
    const __typeof__(X->run) *R = &X->run;
    const __typeof__(X->pipe) *P = &X->pipe;
    cap_stats_t cs;
    cap_stats_get(&cs);
    char rhs[200];
    lagfx_a64_reshist_flush();                    /* rh_sum lines of keys over their line budget (no-op unless LAGFX_RES_HISTORY) */
    lagfx_a64_reshist_summary(rhs, sizeof rhs);
    uint64_t dreq = R->draws + R->draws_skipped;
    double dpct = dreq ? 100.0 * (double)P->cap_draws / (double)dreq : 0.0;
    double ppct = R->passes ? 100.0 * (double)P->cap_passes / (double)R->passes : 0.0;
    return snprintf(buf, n,
        "g7-exec-census: draw_total=%llu draw_executed=%llu draw_skipped=%llu draw_captured=%llu draw_pct=%.1f pass_total=%llu pass_captured=%llu pass_pct=%.1f "
        "compute_dispatches=%llu compute_segments=%llu tile_dispatches=%llu blit_segments=%llu swaps=%llu "
        "pso_resolved=%llu pso_resolve_failed=%llu pso_built=%llu pso_build_failed=%llu shader_translated_air2spv=%llu shader_translate_failed=%llu "
        "mapped_created=%llu mapped_uploaded=%llu mapped_written_back=%llu mapped_unsupported=%llu objects_created=%llu objects_live=%llu "
        "st_surr=%llu img_created=%llu img_trimmed=%llu %s "
        "cap_skipped_cap=%llu cap_failed=%llu trace_dropped=%llu cap_run_id=%s cap_execs_total=%llu cap_execs_begun=%u cap_execs_done=%u cap_execs_failed=%u cap_last_begin_exec=%u cap_draws_recorded=%u cap_draws_written=%u cap_never_called=%s (pct = captured/total; the pixel dump budget does not limit these counters)",
        (unsigned long long)dreq, (unsigned long long)R->draws, (unsigned long long)R->draws_skipped, (unsigned long long)P->cap_draws, dpct,
        (unsigned long long)R->passes, (unsigned long long)P->cap_passes, ppct,
        (unsigned long long)X->cmp.dispatches, (unsigned long long)X->cmp.segments, (unsigned long long)X->tile.dispatches, (unsigned long long)R->seg_blit, (unsigned long long)R->swap_events,
        (unsigned long long)P->resolved, (unsigned long long)P->resolve_failed, (unsigned long long)P->pipes_built, (unsigned long long)P->pipe_build_failed,
        (unsigned long long)P->xlate_air2spv, (unsigned long long)P->rf_translate,
        (unsigned long long)R->mapped_created, (unsigned long long)R->mapped_uploaded, (unsigned long long)R->mapped_written_back, (unsigned long long)R->mapped_unsupported,
        (unsigned long long)P->obj_created, (unsigned long long)P->obj_live,
        (unsigned long long)X->fmt.st_surr, (unsigned long long)X->fmt.img_created, (unsigned long long)X->fmt.img_trimmed, rhs,
        (unsigned long long)P->cap_skipped_cap, (unsigned long long)P->cap_failed, (unsigned long long)lagfx_a64_exec_trace_dropped(),
        cs.run_id, (unsigned long long)R->execs, cs.begun, cs.done, cs.failed, cs.last_begin, cs.recorded, cs.written,
        lagfx_a64_capture_enabled() && R->execs > cs.begun ? "yes(execs without capture context)" : "no");
}

/* LAGFX_EXEC_TRACE=1 (file exec_trace.txt in the dump directory) or =/abs/path: one metadata line per pass / draw / compute / blit / swap, bounded at 8 MiB (drops counted). */
#define TRACE_CAP (8ull << 20)
static struct { int fd; bool tried; uint64_t bytes, dropped, lines; } T;
void lagfx_a64_exec_trace(const char *kind, const char *fmt, ...) {
    const char *e = getenv("LAGFX_EXEC_TRACE");
    if (!e || !e[0] || !strcmp(e, "0")) return;
    if (!T.tried) {
        T.tried = true; T.fd = -1;
        if (e[0] == '/') T.fd = open(e, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
        else { int dfd = lagfx_a64_dump_dir_fd(); if (dfd >= 0) T.fd = openat(dfd, "exec_trace.txt", O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600); }
    }
    if (T.fd < 0) return;
    char l[320];
    int o = snprintf(l, sizeof l, "%llu %s ", (unsigned long long)++T.lines, kind);
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(l + o, sizeof l - (size_t)o - 1, fmt, ap);
    va_end(ap);
    if (m < 0) return;
    int len = o + (m > (int)(sizeof l - (size_t)o - 2) ? (int)(sizeof l - (size_t)o - 2) : m);
    l[len++] = '\n';
    if (T.bytes + (uint64_t)len > TRACE_CAP) {
        if (!T.dropped++) { static const char msg[] = "# trace cap reached: further lines dropped (count: trace_dropped in g7-exec-census)\n"; if (write(T.fd, msg, sizeof msg - 1) < 0) { /* best effort */ } }
        return;
    }
    if (write(T.fd, l, (size_t)len) > 0) T.bytes += (uint64_t)len;
}
uint64_t lagfx_a64_exec_trace_dropped(void) { return T.dropped; }


/* ---------------------------------------------------------------- resource-history trace (LAGFX_RES_HISTORY) ---- */
/* One line per resource event, keyed by (task, ref, gen) + format + size, with the exec and pass id current at the time. Independent of the pixel capture and of its budget: LAGFX_RES_HISTORY=1
 * (file res_history.txt in the dump dir) or =/abs/path. Bounded: LAGFX_RES_HISTORY_MAX bytes in total (default 4 MiB), LAGFX_RES_HISTORY_PER_KEY lines per key (default 24; refs listed in
 * LAGFX_RES_HISTORY_WATCH or matching LAGFX_RES_HISTORY_WATCH_SIG=fmt:WxH are exempt, with 128 reserved of the 512 keys and an extra 1 MiB byte budget). Events beyond a bound are COUNTED (rh_sum lines / census), never silently lost. Off (no file, no cost beyond a getenv) when unset.
 * Event names: create upload download blit_src blit_dst att att_load compute_w sample bind write (anything else is counted as "other"). A key whose first event is not "create" is
 * tagged first=no_create (its creation predates this trace / the process window); a key whose (task, ref) was seen with another gen is tagged gen_from=<old gen> (recreated). */
#define RH_KEYS 512u
#define RH_N 12
static const char *const rh_kind[RH_N] = { "create", "upload", "download", "blit_src", "blit_dst", "att", "att_load", "compute_w", "sample", "bind", "write", "other" };
static struct {
    int fd; bool tried; uint64_t bytes, lines, dropped_cap, dropped_keys, dropped_keys_watched, watched_extra_bytes, gen_changes, no_create_keys, suppressed;
    uint32_t exec, pass, nk;
    struct { uint32_t task, ref; uint64_t gen; int vkfmt; uint32_t w, h, n[RH_N], lines, sum_at, events; } k[RH_KEYS];
} RH;
static uint64_t rh_env(const char *name, uint64_t def) {
    const char *e = getenv(name);
    if (!e || !e[0]) return def;
    char *end = NULL;
    unsigned long long v = strtoull(e, &end, 0);
    return end && end != e ? (uint64_t)v : def;
}
/* Watched = a ref in LAGFX_RES_HISTORY_WATCH, or a (vkfmt, size) signature in LAGFX_RES_HISTORY_WATCH_SIG ("97:800x600,44:800x600"): refs are recycled between runs, so the signature is the
 * stable handle. Watched resources have 128 reserved key slots and an extra byte budget (LAGFX_RES_HISTORY_WATCH_EXTRA, default 1 MiB) so ordinary traffic cannot starve them. */
#define RH_KEYS_WATCH_RESERVE 128u
static bool rh_watched_sig(int vkfmt, uint32_t w, uint32_t h) {
    for (const char *e = getenv("LAGFX_RES_HISTORY_WATCH_SIG"); e && *e;) {
        char *end = NULL;
        unsigned long f = strtoul(e, &end, 10);
        if (end == e || *end != ':') break;
        unsigned long ww = strtoul(end + 1, &end, 10);
        if (*end != 'x') break;
        unsigned long hh = strtoul(end + 1, &end, 10);
        if ((int)f == vkfmt && (uint32_t)ww == w && (uint32_t)hh == h) return true;
        if (*end != ',') break;
        e = end + 1;
    }
    return false;
}
static bool rh_watched_ref(uint32_t ref) {
    for (const char *e = getenv("LAGFX_RES_HISTORY_WATCH"); e && *e;) {
        char *end = NULL;
        unsigned long v = strtoul(e, &end, 10);
        if (end == e) break;
        if ((uint32_t)v == ref) return true;
        if (*end != ',') break;
        e = end + 1;
    }
    return false;
}
static bool rh_watched(uint32_t ref, int vkfmt, uint32_t w, uint32_t h) { return rh_watched_ref(ref) || rh_watched_sig(vkfmt, w, h); }
bool lagfx_a64_reshist_on(void) {
    const char *e = getenv("LAGFX_RES_HISTORY");
    if (!e || !e[0] || !strcmp(e, "0")) return false;
    if (!RH.tried) {
        RH.tried = true; RH.fd = -1;
        if (e[0] == '/') RH.fd = open(e, O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
        else { int dfd = lagfx_a64_dump_dir_fd(); if (dfd >= 0) RH.fd = openat(dfd, "res_history.txt", O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600); }
    }
    return RH.fd >= 0;
}
void lagfx_a64_reshist_ctx(uint32_t exec, uint32_t pass) { RH.exec = exec, RH.pass = pass; }
void lagfx_a64_reshist_reset(void) { if (RH.tried && RH.fd >= 0) close(RH.fd); memset(&RH, 0, sizeof RH); RH.fd = -1; }
static bool rh_put(const char *l, int len, bool watched, bool is_sum) {
    const uint64_t cap = rh_env("LAGFX_RES_HISTORY_MAX", 4ull << 20);
    if (RH.bytes + (uint64_t)len > cap && watched && RH.watched_extra_bytes + (uint64_t)len <= rh_env("LAGFX_RES_HISTORY_WATCH_EXTRA", 1ull << 20) + (is_sum ? 65536u : 0u)) {   /* a watched key's rh_sum has its own 64 KiB on top, so the explanation of dropped events survives */
        if (write(RH.fd, l, (size_t)len) <= 0) return false;
        RH.bytes += (uint64_t)len, RH.watched_extra_bytes += (uint64_t)len, RH.lines++;
        return true;
    }
    if (RH.bytes + (uint64_t)len > cap) {
        if (!RH.dropped_cap++) { static const char m[] = "# res history byte cap reached: further lines dropped (count: reshist_dropped_cap in the census)\n"; if (write(RH.fd, m, sizeof m - 1) < 0) { /* best effort */ } }
        return false;
    }
    if (write(RH.fd, l, (size_t)len) <= 0) return false;
    RH.bytes += (uint64_t)len, RH.lines++;
    return true;
}
void lagfx_a64_reshist(const char *ev, uint32_t task, uint32_t ref, uint64_t gen, int vkfmt, uint32_t w, uint32_t h, const char *fmt, ...) {
    if (!lagfx_a64_reshist_on()) return;
    int ki = RH_N - 1;
    for (int i = 0; i < RH_N - 1; i++) if (ev && !strcmp(ev, rh_kind[i])) { ki = i; break; }
    int idx = -1, prev = -1;
    for (uint32_t i = 0; i < RH.nk; i++) if (RH.k[i].task == task && RH.k[i].ref == ref) { if (RH.k[i].gen == gen) idx = (int)i; else prev = (int)i; }
    char tag[64]; tag[0] = 0;
    if (idx < 0) {
        const bool wnew = rh_watched(ref, vkfmt, w, h);
        if (RH.nk >= RH_KEYS || (!wnew && RH.nk >= RH_KEYS - RH_KEYS_WATCH_RESERVE)) { RH.dropped_keys++; if (wnew) RH.dropped_keys_watched++; return; }
        idx = (int)RH.nk++;
        memset(&RH.k[idx], 0, sizeof RH.k[idx]);
        RH.k[idx].task = task, RH.k[idx].ref = ref, RH.k[idx].gen = gen;
        int o = 0;
        if (ki != 0) { o += snprintf(tag + o, sizeof tag - (size_t)o, " first=no_create"); RH.no_create_keys++; }
        if (prev >= 0) { snprintf(tag + o, sizeof tag - (size_t)o, " gen_from=%llu", (unsigned long long)RH.k[prev].gen); RH.gen_changes++; }
    }
    __typeof__(RH.k[0]) *k = &RH.k[idx];
    if (vkfmt || !k->vkfmt) k->vkfmt = vkfmt;
    if (w) k->w = w, k->h = h;
    k->n[ki]++, k->events++;
    if (k->lines >= rh_env("LAGFX_RES_HISTORY_PER_KEY", 24) && !rh_watched(ref, k->vkfmt, k->w, k->h)) { RH.suppressed++; return; }
    char l[384];
    int o = snprintf(l, sizeof l, "rh %llu %s task=%u ref=%u gen=%llu vkfmt=%d %ux%u exec=%u pass=%u%s", (unsigned long long)(RH.lines + 1), rh_kind[ki], task, ref, (unsigned long long)gen, vkfmt, w, h, RH.exec, RH.pass, tag);
    if (o < 0 || (size_t)o >= sizeof l - 2) o = (int)sizeof l - 2;
    if (fmt && fmt[0] && o < (int)sizeof l - 4) {
        l[o++] = ' ';
        va_list ap;
        va_start(ap, fmt);
        int m = vsnprintf(l + o, sizeof l - (size_t)o - 1, fmt, ap);
        va_end(ap);
        if (m > 0) o += m > (int)(sizeof l - (size_t)o - 2) ? (int)(sizeof l - (size_t)o - 2) : m;
    }
    l[o++] = '\n';
    if (rh_put(l, o, rh_watched(ref, k->vkfmt, k->w, k->h), false)) k->lines++;
}
/* rh_sum line for every key that had events beyond its line budget (once per change): the per-kind totals, so a suppressed event is still counted per key. */
void lagfx_a64_reshist_flush(void) {
    if (!lagfx_a64_reshist_on()) return;
    for (uint32_t i = 0; i < RH.nk; i++) {
        __typeof__(RH.k[0]) *k = &RH.k[i];
        if (k->events <= k->lines || k->events == k->sum_at) continue;
        k->sum_at = k->events;
        char l[384];
        int o = snprintf(l, sizeof l, "rh_sum task=%u ref=%u gen=%llu vkfmt=%d %ux%u events=%u lines=%u", k->task, k->ref, (unsigned long long)k->gen, k->vkfmt, k->w, k->h, k->events, k->lines);
        for (int j = 0; j < RH_N && o < (int)sizeof l - 24; j++) if (k->n[j]) o += snprintf(l + o, sizeof l - (size_t)o, " %s=%u", rh_kind[j], k->n[j]);
        l[o++] = '\n';
        rh_put(l, o, rh_watched(k->ref, k->vkfmt, k->w, k->h), true);   /* the summary of a watched key explains its dropped events: it has its own reserve */
    }
}
int lagfx_a64_reshist_summary(char *buf, size_t n) {
    if (!buf || !n) return 0;
    if (!lagfx_a64_reshist_on()) return snprintf(buf, n, "reshist=off");
    return snprintf(buf, n, "reshist_lines=%llu reshist_keys=%u reshist_suppressed=%llu reshist_dropped_cap=%llu reshist_dropped_keys=%llu reshist_dropped_keys_watched=%llu reshist_watched_extra_bytes=%llu reshist_gen_changes=%llu reshist_no_create_keys=%llu",
                    (unsigned long long)RH.lines, RH.nk, (unsigned long long)RH.suppressed, (unsigned long long)RH.dropped_cap, (unsigned long long)RH.dropped_keys, (unsigned long long)RH.dropped_keys_watched, (unsigned long long)RH.watched_extra_bytes, (unsigned long long)RH.gen_changes, (unsigned long long)RH.no_create_keys);
}


/* ---------------------------------------------------------------- frame-linked RAW FP16 margin probe (pure; see rec.h) ---- */
static float mp_h2f(uint16_t h) {
    const uint32_t e = (h >> 10) & 31u, m = h & 1023u;
    float v = e == 0 ? (float)m * (1.0f / 16777216.0f) : e == 31 ? (m ? NAN : INFINITY) : (1.0f + (float)m / 1024.0f) * ldexpf(1.0f, (int)e - 15);
    return (h & 0x8000u) ? -v : v;
}
static bool mp_rpos(uint16_t r) { return !(r & 0x8000u) && (r & 0x7fffu) != 0 && (r & 0x7fffu) <= 0x7c00u; }   /* R > 0 (finite or +inf, not NaN) */
static bool mp_zero(uint16_t v) { return (v & 0x7fffu) == 0; }                                                      /* +0 or -0 */
bool lagfx_a64_cap_margin_probe(uint32_t w, uint32_t h, const void *rgba16f, uint64_t row_bytes, uint64_t buf_bytes, const uint32_t rect[4], lagfx_a64_margin_probe_t *o) {
    if (!o) return false;
    memset(o, 0, sizeof *o);
    o->minx = o->miny = UINT32_MAX;
    if (!rgba16f || !w || !h || row_bytes < (uint64_t)w * 8u) return false;
    {   /* the whole image must lie inside the buffer the caller owns; division form, no multiplication that can wrap */
        const uint64_t row = (uint64_t)w * 8u;
        if (buf_bytes < row) return false;
        if (h > 1u && row_bytes > (buf_bytes - row) / (uint64_t)(h - 1u)) return false;
    }
    uint32_t x0 = rect ? rect[0] : 0, y0 = rect ? rect[1] : 0, rw = rect && rect[2] ? rect[2] : w, rh = rect && rect[3] ? rect[3] : h;
    if (x0 >= w || y0 >= h) return false;
    if (rw > w - x0) rw = w - x0;
    if (rh > h - y0) rh = h - y0;
    o->w = w, o->h = h, o->rx = x0, o->ry = y0, o->rw = rw, o->rh = rh;
    const uint8_t *b = rgba16f;
    for (uint32_t y = y0; y < y0 + rh; y++) for (uint32_t x = x0; x < x0 + rw; x++) {
        uint16_t t[4];
        memcpy(t, b + (uint64_t)y * row_bytes + (uint64_t)x * 8u, 8);
        const bool a0 = mp_zero(t[3]);
        if (a0) o->a0++;
        for (int c = 0; c < 4; c++) { if ((t[c] & 0x7fffu) > 0x7c00u) o->nan_c[c]++; else if ((t[c] & 0x7fffu) == 0x7c00u) o->inf_c[c]++; }
        {   /* alpha-independent statistics (a composited frame may already have A=1) */
            const float fr = mp_h2f(t[0]), fg = mp_h2f(t[1]), fb = mp_h2f(t[2]), fa = mp_h2f(t[3]);
            if (fr >= 1.0f) o->r_sat++;                                       /* +inf counts; NaN compares false */
            if (fr > 1.0f) o->r_gt1++;
            if (fr > 0.0f && fr > fg && fr > fb) o->r_dom++;                  /* red-dominant, any alpha */
            if (!mp_zero(t[3]) && fa == fa && fabsf(fa) < (0.5f / 255.0f)) o->a_tiny++;   /* alpha that rounds to 0 in 8 bit but is not exactly 0 */
        }
        if (a0 && mp_rpos(t[0])) {
            o->r_gt0_a0++;
            if (mp_zero(t[1]) && mp_zero(t[2])) o->r_only_a0++;
            if (x < o->minx) o->minx = x;
            if (y < o->miny) o->miny = y;
            if (x > o->maxx) o->maxx = x;
            if (y > o->maxy) o->maxy = y;
        }
    }
    const uint32_t sx[8] = { x0, x0 + rw - 1, x0, x0 + rw - 1, x0 + rw / 2, x0 + rw / 2, x0, x0 + rw - 1 };
    const uint32_t sy[8] = { y0, y0, y0 + rh - 1, y0 + rh - 1, y0, y0 + rh - 1, y0 + rh / 2, y0 + rh / 2 };
    for (int i = 0; i < 8; i++) { o->px[i].x = sx[i], o->px[i].y = sy[i]; memcpy(o->px[i].v, b + (uint64_t)sy[i] * row_bytes + (uint64_t)sx[i] * 8u, 8); }
    return true;
}
/* One log line. frame / swap / mapping / page_hash are the Henge-side identity of the frame (HvPvgCapMeta, frame_capture set number); pass 0 where unknown. */
int lagfx_a64_cap_margin_line(const lagfx_a64_margin_probe_t *m, uint64_t frame_id, uint64_t swap_id, uint64_t mapping_id, uint64_t page_hash, char *buf, size_t n) {
    if (!m || !buf || !n) return 0;
    int o = snprintf(buf, n, "g7-margin-probe: frame=%llu swap=%llu mapping=%llu page_hash=%016llx surface=%ux%u rect=%u,%u,%u,%u a0=%u r_gt0_a0=%u r_only_a0=%u r_sat=%u r_gt1=%u r_dom=%u a_tiny=%u nan=%u/%u/%u/%u inf=%u/%u/%u/%u bbox=%u,%u-%u,%u",
                     (unsigned long long)frame_id, (unsigned long long)swap_id, (unsigned long long)mapping_id, (unsigned long long)page_hash, m->w, m->h, m->rx, m->ry, m->rw, m->rh, m->a0, m->r_gt0_a0, m->r_only_a0, m->r_sat, m->r_gt1, m->r_dom, m->a_tiny,
                     m->nan_c[0], m->nan_c[1], m->nan_c[2], m->nan_c[3], m->inf_c[0], m->inf_c[1], m->inf_c[2], m->inf_c[3],
                     m->r_gt0_a0 ? m->minx : 0u, m->r_gt0_a0 ? m->miny : 0u, m->r_gt0_a0 ? m->maxx : 0u, m->r_gt0_a0 ? m->maxy : 0u);
    for (int i = 0; i < 8 && o > 0 && (size_t)o < n; i++)
        o += snprintf(buf + o, n - (size_t)o, " px%d=(%u,%u):%04x,%04x,%04x,%04x=%g/%g/%g/%g", i, m->px[i].x, m->px[i].y, m->px[i].v[0], m->px[i].v[1], m->px[i].v[2], m->px[i].v[3],
                      (double)mp_h2f(m->px[i].v[0]), (double)mp_h2f(m->px[i].v[1]), (double)mp_h2f(m->px[i].v[2]), (double)mp_h2f(m->px[i].v[3]));
    return o;
}

#ifndef LAGFX_HAVE_VULKAN
void lagfx_a64_capture_reset(void) { lagfx_a64_reshist_reset(); }
bool lagfx_a64_capture_flush(lagfx_protocol_t *p, uint32_t timeout_ms) { (void)p; (void)timeout_ms; return true; }
void lagfx_a64_capture_end_run(lagfx_protocol_t *p, const char *reason) { (void)p; (void)reason; }
static void cap_stats_get(cap_stats_t *o) { memset(o, 0, sizeof *o); snprintf(o->run_id, sizeof o->run_id, "none"); }
#else

#include "arm64_capture_rec.h"

/* log lines of the capture are charged to their own hook sub-phase (the logger's own sub-phase only exists inside a drain) */
#define CAP_WARN(...) do { lagfx_capsub_enter(LAGFX_CAPSUB_LOG); LAGFX_WARN(__VA_ARGS__); lagfx_capsub_leave(); } while (0)
#define CAP_LOG(...)  do { lagfx_capsub_enter(LAGFX_CAPSUB_LOG); LAGFX_LOG(__VA_ARGS__); lagfx_capsub_leave(); } while (0)

#define BLOB_TAB 4096u

static struct {
    bool header;   /* write side (single writer: the lock thread when sync, the worker when async) */
    uint32_t next_blob, next_img, next_buf, next_samp, next_pass;
    uint32_t next_n;            /* process-wide draw number (survives header; reset only by lagfx_a64_capture_reset) */
    _Atomic uint32_t recorded;  /* draws recorded (cap MAX_DRAWS); read by the writer */
    uint32_t focus_passes, focus_recorded; uint64_t focus_bytes; bool blob_focus;
    uint32_t gap_drop, gap_ess_drop, gap_passes; _Atomic uint32_t gap_recorded; uint64_t gap_ess_bytes, gap_ess_snap; bool blob_gap_ess; uint32_t pass_rec, named_passes; _Atomic uint32_t named_recorded; uint64_t named_bytes, named_snap, gap_bytes, gap_snap; bool blob_named, blob_gap;   /* LAGFX_ARM64_DUMP_PASS: passes closed with >= 1 recorded draw (= the cap_pass id the next such pass gets); the named passes' own draw / byte budget */
      /* focus render target (LAGFX_ARM64_DUMP_FOCUS): its own pass / draw / byte budget, independent of the caps above */
    /* composite-pass priority (LAGFX_ARM64_DUMP_COMPOSITE, default 1920x1080): render targets of the dependency sizes seen so far, and what the composite selection decided */
    struct { uint32_t task, ref, prod_pass_n; uint64_t gen; uint32_t w, h; } dep[32]; uint32_t ndep, depw; uint32_t comp_passes, comp_drop_budget, comp_drop_nodep, comp_deps_seen, comp_draws_dephit, comp_draws_nodephit;
    /* LAGFX_ARM64_DUMP_FINAL (final display-mapped pass dump): own byte budget and counters (see fin_* below) */
    bool blob_xspv; uint64_t xspv_bytes; uint32_t xspv_drop;   /* the blob being written is an executed fragment module: own budget (LAGFX_ARM64_DUMP_EXEC_SPV_MAX) */
    bool blob_final; uint64_t fin_bytes; uint32_t fin_budget_drop, fin_trunc, fin_ring_hits, fin_no_match, fin_written, fin_old_draws; _Atomic uint32_t fin_passes_seen; uint64_t fin_swaps;   /* fin_passes_seen: bumped by the record side (fin_decide, no F_mu) and printed by the writer thread (fin_suffix, F_mu held) */
    uint32_t execs;
    uint64_t total;             /* new blob bytes written */
    struct { uint64_t hash, bytes, full; uint32_t id, variant; } blobs[BLOB_TAB];
    uint32_t nblobs;
    /* capture-window diagnostics (index.txt `cap_window*`, log `g7-capture-window`) */
    _Atomic int stop;           /* STOP_*, set at first occurrence (CAS: both the record and the write side set it) */
    _Atomic uint32_t drop_total, drop_exec, drop_obj;   /* blobs skipped: max_total / max_exec / truncated by max_obj */
    _Atomic uint32_t key_blobs; _Atomic uint64_t key_bytes;   /* buffers admitted only through LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE (count / bytes), summed over all execs */
    bool win;                   /* a draw was written */
    uint32_t start_n, start_pass, start_exec, end_n, end_pass, end_exec;
    _Atomic uint32_t exec_begun, exec_done, exec_failed, exec_dropped, last_begin_exec;   /* exec_dropped: async queue refused / could not copy: its capture is lost, counted */
      /* capture contexts opened / finished ok (records written) / finished failed (records LOST but they used the draw quota) */
    _Atomic uint32_t written_draws;     /* cap_draw lines actually written to index.txt (C.recorded counts at record time, before the exec finishes) */
    char run_id[56];
    uint32_t pass_n;            /* process-wide pass number (1-based) of every pass the executor reached while capture is on (selection LAGFX_ARM64_DUMP_DATA_PASSES) */
} C;

enum { STOP_NONE = 0, STOP_DRAW_CAP, STOP_TOTAL_CAP, STOP_EXEC_CAP, STOP_RANGE_END, STOP_SEL_END, STOP_FILE_ERR, STOP_EXEC_LOST };
/* total_cap / exec_cap are PER-BLOB skips (draw recording continues); draw_cap / range_end / selection_end end draw recording; file_write_error and exec_lost are failures */
static const char *const stop_names[] = { "still_running", "draw_cap", "total_cap", "exec_cap", "range_end", "selection_end", "file_write_error", "exec_lost" };
static const char *stop_scope(int w) { return w == STOP_TOTAL_CAP || w == STOP_EXEC_CAP ? "per_blob_skip" : w == STOP_NONE ? "none" : w == STOP_FILE_ERR || w == STOP_EXEC_LOST ? "failure" : "draw_recording_ended"; }
static const char *run_id(void) {
    if (!C.run_id[0]) {
        const char *e = getenv("LAGFX_RUN_ID");
        if (e && e[0]) { size_t i = 0; for (; e[i] && i < 48; i++) C.run_id[i] = (e[i] >= 33 && e[i] < 127 && e[i] != 32) ? e[i] : '_'; C.run_id[i] = 0; }
        else snprintf(C.run_id, sizeof C.run_id, "%llx-%d", (unsigned long long)time(NULL), (int)getpid());
    }
    return C.run_id;
}
static void set_stop(int why) { int z = 0; atomic_compare_exchange_strong(&C.stop, &z, why); }

/* Counters the WRITE side bumps. It never touches the protocol object (the worker may outlive nothing it owns): deltas are merged into p->diag2 by the next record-side call (merge_deltas),
 * and the cumulative skipped / failed numbers the cap_window line prints come from G_tot (record-side bumps add to both). */
static struct { _Atomic uint64_t bytes, truncated, dedup, skipped_cap, failed; } G_d;
static _Atomic uint64_t G_collisions, G_force_hash;   /* G_collisions: same content key, DIFFERENT bytes (found by comparing with the file); G_force_hash: tests, nonzero = every blob key is this value */
static _Atomic uint64_t G_tot_skipped_cap, G_tot_failed;
#define W_CNT(f, n) ({ atomic_fetch_add_explicit(&G_d.f, (n), memory_order_relaxed); (void)0; })
#define W_SKIP() ({ W_CNT(skipped_cap, 1); atomic_fetch_add_explicit(&G_tot_skipped_cap, 1, memory_order_relaxed); (void)0; })
#define W_FAIL() ({ W_CNT(failed, 1); atomic_fetch_add_explicit(&G_tot_failed, 1, memory_order_relaxed); (void)0; })
#define R_SKIP(p) ({ (p)->diag2.exec.pipe.cap_skipped_cap++; atomic_fetch_add_explicit(&G_tot_skipped_cap, 1, memory_order_relaxed); (void)0; })
#define R_FAIL(p) ({ (p)->diag2.exec.pipe.cap_failed++; atomic_fetch_add_explicit(&G_tot_failed, 1, memory_order_relaxed); (void)0; })
static void merge_deltas(lagfx_protocol_t *p) {
    if (!p) return;
    p->diag2.exec.pipe.cap_bytes += atomic_exchange_explicit(&G_d.bytes, 0, memory_order_relaxed);
    p->diag2.exec.pipe.cap_truncated += atomic_exchange_explicit(&G_d.truncated, 0, memory_order_relaxed);
    p->diag2.exec.pipe.cap_blobs_dedup += atomic_exchange_explicit(&G_d.dedup, 0, memory_order_relaxed);
    p->diag2.exec.pipe.cap_skipped_cap += atomic_exchange_explicit(&G_d.skipped_cap, 0, memory_order_relaxed);
    p->diag2.exec.pipe.cap_failed += atomic_exchange_explicit(&G_d.failed, 0, memory_order_relaxed);
}

/* The writer's descriptors and role. Sync: the dump's own descriptors. Async: the job's dup()s, so closing / resetting the dump while a job is queued cannot redirect a write. */
static _Thread_local int t_idx_fd = -1, t_dir_fd = -1;
static _Thread_local bool t_worker;
static _Thread_local bool t_job_failed;   /* a file write of the running job failed (async: counted as capq fail) */
static _Atomic int G_pause, G_poison;   /* test seams: hold the worker before it starts a job; overwrite the source staging bytes after the hand-off copy */
static _Atomic int G_inject_fail;   /* tests: >0 = the next N blob/png file writes fail (ENOSPC) */
static int idx_fd(void) { return t_idx_fd >= 0 ? t_idx_fd : lagfx_a64_dump_index_fd(); }
static int dir_fd(void) { return t_dir_fd >= 0 ? t_dir_fd : lagfx_a64_dump_dir_fd(); }
void lagfx_a64_capture_test_fail_writes(int n) { atomic_store(&G_inject_fail, n); }

static lagfx_cq_t *_Atomic G_q;
static _Atomic bool G_ended;
static uint32_t flush_ms(void);
static uint64_t env_u64(const char *name, uint64_t def);
/* coordinate-lite records (see arm64_capture_rec.h); functions below, before emit_window */
typedef struct { uint64_t mono0, mono1, seq0; uint32_t exec, rep; lagfx_a64_cap_lite_in_t g; } lrec_t;
static struct { lrec_t *a; uint32_t n, cap, written; uint64_t seen, merged, dropped, wr_seen, first_drop_ms, first_drop_seq; } L;
static pthread_mutex_t L_mu = PTHREAD_MUTEX_INITIALIZER;
static void final_reset(void);
void lagfx_a64_capture_reset(void) {
    lagfx_cq_t *q = atomic_exchange(&G_q, NULL);   /* drain + join the worker first: it uses C */
    if (q) lagfx_cq_free(q, flush_ms());
    final_reset();
    memset(&C, 0, sizeof C);
    pthread_mutex_lock(&L_mu); free(L.a); memset(&L, 0, sizeof L); pthread_mutex_unlock(&L_mu);
    memset(&G_d, 0, sizeof G_d);
    atomic_store(&G_tot_skipped_cap, 0), atomic_store(&G_tot_failed, 0);
    lagfx_a64_reshist_reset();
    lagfx_a64_ccap_reset();
}
static void cap_stats_get(cap_stats_t *o) {
    o->begun = C.exec_begun, o->done = C.exec_done, o->failed = C.exec_failed, o->last_begin = C.last_begin_exec, o->recorded = C.recorded, o->written = C.written_draws;
    snprintf(o->run_id, sizeof o->run_id, "%s", run_id());
}

static uint64_t env_u64(const char *name, uint64_t def) {
    const char *e = getenv(name);
    if (!e || !e[0]) return def;
    char *end = NULL;
    unsigned long long v = strtoull(e, &end, 0);
    return end && !*end && v ? v : def;
}
static uint64_t max_obj(void) { return env_u64("LAGFX_ARM64_DUMP_DATA_MAX_OBJ", 32ull << 20); }
/* Small blobs (default <= 4 MiB: window-sized render targets, small textures) may use an extra reserve once the total cap is spent, so that a late pass's attachments (the S26 800x600 window pass 74
 * came after 128 MiB of full-screen captures and its pre/post images were lost) are still stored. An explicit LAGFX_ARM64_DUMP_DATA_MAX_TOTAL turns the reserve off unless LAGFX_ARM64_DUMP_SMALL_RESERVE is also given. */
static uint64_t env_u64(const char *name, uint64_t def);
static uint64_t small_max(void) { return env_u64("LAGFX_ARM64_DUMP_SMALL_MAX", 4ull << 20); }
static uint64_t small_reserve(void) { const char *t = getenv("LAGFX_ARM64_DUMP_DATA_MAX_TOTAL"), *r = getenv("LAGFX_ARM64_DUMP_SMALL_RESERVE"); return env_u64("LAGFX_ARM64_DUMP_SMALL_RESERVE", (t && t[0] && !(r && r[0])) ? 0 : (48ull << 20)); }
static uint64_t max_total(void) { return env_u64("LAGFX_ARM64_DUMP_DATA_MAX_TOTAL", 128ull << 20); }
static bool on_gap_mode(void) { const char *e = getenv("LAGFX_ARM64_DUMP_DATA_ON_GAP"); return e && e[0] == '1' && !e[1]; }
/* Gap reserve (default ON; LAGFX_GAPCAP_RESERVE=0 = off = the behaviour before it): bytes of the ORDINARY total (max_total) set aside for the passes of a post-gap window (gap_diag.c: a gap after op 0x44 with
 * op 0x38 shortly before), so that the first passes after the stall are captured even when the ordinary draw / composite / total budgets were spent long before. It is carved OUT of max_total, never added:
 * ordinary blobs see max_total - reserve; post-gap pass blobs are charged to the reserve and to nothing else (not to the named-pass budget). Default 64 MiB (LAGFX_GAPCAP_RESERVE_MB; of which 4 MiB are the essential-data share below, the rest images): the first three post-gap
 * passes of the S26 run (1920x1080 RGBA16F, 16,588,800 B per image) chain pre/post into 4 distinct images (63.3 MiB) plus a few KB of vertex / binding data. At most half of max_total. Not returned to the
 * ordinary capture when no gap happens (a gap cannot be predicted; returning it on a guess would be a new heuristic). Off in LAGFX_ARM64_DUMP_DATA_ON_GAP=1 mode (preset 3: the whole named budget is already for the window) and
 * with LAGFX_GAPDIAG=0 (no window can open). */
static uint64_t gap_reserve(void) {
    const char *e = getenv("LAGFX_GAPCAP_RESERVE");
    if ((e && e[0] == '0' && !e[1]) || on_gap_mode() || !lagfx_gap_enabled()) return 0;
    uint64_t r = env_u64("LAGFX_GAPCAP_RESERVE_MB", 64) << 20, half = max_total() / 2u;
    return r < half ? r : half;
}
/* Inside the gap reserve (the total is NOT raised) the essential data of a post-gap draw has its own budget, so that the (large) attachment / texture images can never starve it: vertex / index / constant
 * (binding) buffers and the vertex / fragment SPIR-V. Default 4 MiB (LAGFX_GAPCAP_ESS_MB): the S26 post-gap passes carried only a few KB of vertex / binding data (earlier captures); SPIR-V modules are KBs each, so 4 MiB
 * holds the 8-pass allowance with a wide margin (estimate, not measured on a device), yet is 6 % of the reserve. Images use reserve - essential. Never more than half of the reserve. */
static uint64_t gap_ess_reserve(void) { uint64_t r = gap_reserve(), e = env_u64("LAGFX_GAPCAP_ESS_MB", 4) << 20; return e < r / 2u ? e : r / 2u; }
static uint64_t gap_img_reserve(void) { return gap_reserve() - gap_ess_reserve(); }
/* Own pass / draw allowance of the gap passes (not shared with the ordinary named allowance LAGFX_ARM64_DUMP_PASS_DRAWS, which an earlier capture can have spent): 8 passes (the gap window itself offers
 * LAGFX_GAPCAP_PASSES, 3 swaps' worth, per window; 8 covers a few windows) and 256 draws (LAGFX_GAPCAP_DRAWS; S26 post-gap passes hold a handful of draws each). */
static uint32_t gap_passes_max(void) { return (uint32_t)env_u64("LAGFX_GAPCAP_MAX_PASSES", 8); }
static uint64_t gap_draws_max(void) { return env_u64("LAGFX_GAPCAP_DRAWS", 256); }
static uint64_t max_exec(void) { return env_u64("LAGFX_ARM64_DUMP_DATA_MAX_EXEC", 64ull << 20); }
/* The EXECUTED fragment SPIR-V of every draw (fs_run=) is stored as a blob when LAGFX_ARM64_DUMP_EXEC_SPV=1 or LAGFX_ARM64_DUMP_COMPUTE is set (default off). It has its OWN budget
 * (LAGFX_ARM64_DUMP_EXEC_SPV_MAX, default 16 MiB of new blob bytes per run) so that the render total cap can never drop it. */
bool lagfx_a64_capture_xspv_on(void) { const char *e = getenv("LAGFX_ARM64_DUMP_EXEC_SPV"), *c = getenv("LAGFX_ARM64_DUMP_COMPUTE"); return (e && e[0] == '1' && !e[1]) || (c && c[0] && !(c[0] == '0' && !c[1])); }
static bool xspv_on(void) { return lagfx_a64_capture_xspv_on(); }
static uint64_t xspv_max(void) { return env_u64("LAGFX_ARM64_DUMP_EXEC_SPV_MAX", 16ull << 20); }
/* Per-exec key-buffer reserve (default 0 = off, old behaviour): once an exec has spent max_exec on large textures, buffers (vertex/index/uniform data, each <= LAGFX_ARM64_DUMP_SMALL_MAX) are still
 * admitted up to this many extra bytes per exec. Textures never use it. The total cap (with its small reserve) still applies in put_blob. */
static uint64_t key_reserve(void) { return env_u64("LAGFX_ARM64_DUMP_EXEC_KEY_RESERVE", 0); }
/* Focus render target: passes whose first colour attachment is exactly WxH (default 800x600 = the S26 installer window backing; LAGFX_ARM64_DUMP_FOCUS=WxH, 0 = off). Their pre/post images, bound
 * resources and draws are recorded from a separate budget: first FOCUS_PASSES passes, FOCUS_DRAWS draws, FOCUS_BYTES blob bytes, blobs <= 16 MiB, per-exec +64 MiB. */
static bool focus_size(uint32_t *w, uint32_t *h) { const char *e = getenv("LAGFX_ARM64_DUMP_FOCUS"); if (!e) e = "800x600"; unsigned a = 0, b = 0; if (e[0] == '0' && !e[1]) return false; if (sscanf(e, "%ux%u", &a, &b) != 2 || !a || !b) return false; *w = a, *h = b; return true; }
static uint64_t focus_max_passes(void) { return env_u64("LAGFX_ARM64_DUMP_FOCUS_PASSES", 16); }
static uint64_t focus_max_draws(void) { return env_u64("LAGFX_ARM64_DUMP_FOCUS_DRAWS", 320); }
static uint64_t focus_max_bytes(void) { return env_u64("LAGFX_ARM64_DUMP_FOCUS_BYTES", 128ull << 20); }
static uint64_t focus_blob_max(void) { return 16ull << 20; }
/* LAGFX_ARM64_DUMP_PASS=<list>: the named passes get their own budget (draws, blob bytes) and bypass the draw range / draw cap / pipeline filter / total cap, so the ordinary window can never be
 * exhausted before them. An entry N names the cap_pass id N of index.txt (= the id the pass gets when its exec is written: the count of earlier passes with a recorded draw + 1, PREDICTED here;
 * a mismatch is reported as g7-pass-focus-mismatch), an entry pN names the process-wide pass number (every pass the executor reached, 1-based, as LAGFX_ARM64_DUMP_DATA_PASSES). Defaults of the
 * other knobs are unchanged; LAGFX_ARM64_DUMP_PASS_BYTES (default 64 MiB; per-blob limit is max_obj) and LAGFX_ARM64_DUMP_PASS_DRAWS (default 2048) bound the named passes in total. */
static uint64_t named_bytes_max(void) { return env_u64("LAGFX_ARM64_DUMP_PASS_BYTES", 64ull << 20); }
static uint64_t named_draws_max(void) { return env_u64("LAGFX_ARM64_DUMP_PASS_DRAWS", 2048); }
static bool named_match(uint32_t pred_id, uint32_t pass_n) {
    const char *e = getenv("LAGFX_ARM64_DUMP_PASS");
    while (e && *e) {
        bool pn = *e == 'p' || *e == 'P';
        if (pn) e++;
        char *end = NULL;
        unsigned long v = strtoul(e, &end, 10);
        if (end == e) break;
        if (v && (uint32_t)v == (pn ? pass_n : pred_id)) return true;
        if (*end != ',') break;
        e = end + 1;
    }
    return false;
}
static uint32_t norm_recorded(void) { return C.recorded - C.focus_recorded - C.named_recorded - C.gap_recorded; }   /* draws against LAGFX_ARM64_DUMP_DATA_MAX_DRAWS */
static uint64_t max_draws(void) { return env_u64("LAGFX_ARM64_DUMP_DATA_MAX_DRAWS", 256); }

/* LAGFX_ARM64_DUMP_FINAL=1 (default OFF; needs LAGFX_ARM64_EXEC=1, LAGFX_ARM64_DUMP=1 and an open dump dir; it does NOT need LAGFX_ARM64_DUMP_DATA): the last passes whose colour target is a
 * display-mapped surface (type 11, mapping id) are kept in a small in-memory ring and written only when a display swap names that mapping (lagfx_a64_cap_final_swap). Format: the ordinary
 * cap_pass / cap_draw / cap_bind / cap_buf / cap_blob lines (additive `cap_final` line). Unset: nothing is recorded, snapshotted or held. Details: docs/final-composite-buffer-dump-design.md. */
static bool final_on(void) { const char *e = getenv("LAGFX_ARM64_DUMP_FINAL"); return e && e[0] == '1' && !e[1] && lagfx_a64_dump_enabled(); }
static uint32_t fin_ring_n(void) { uint64_t v = env_u64("LAGFX_ARM64_DUMP_FINAL_RING", 4); return v > 16 ? 16u : (uint32_t)v; }
static uint32_t fin_draws_n(void) { uint64_t v = env_u64("LAGFX_ARM64_DUMP_FINAL_DRAWS", 8); return v > 64 ? 64u : (uint32_t)v; }
static uint64_t fin_buf_max(void) { uint64_t v = env_u64("LAGFX_ARM64_DUMP_FINAL_BUF_MAX", 64u << 10); return v > (1u << 20) ? (1u << 20) : v; }   /* hard ceiling 1 MiB per bind */
static uint64_t fin_total(void) { return env_u64("LAGFX_ARM64_DUMP_FINAL_TOTAL", 4ull << 20); }
static uint64_t fin_swaps_max(void) { return env_u64("LAGFX_ARM64_DUMP_FINAL_SWAPS", 1); }
static uint64_t fin_from(void) { const char *e = getenv("LAGFX_ARM64_DUMP_FINAL_FROM"); return e && e[0] ? strtoull(e, NULL, 0) : 0; }

/* draw number filter: "a-b", "a-", "a" ; false = no filter */
static bool draw_range(uint64_t *lo, uint64_t *hi) {
    const char *e = getenv("LAGFX_ARM64_DUMP_DATA_DRAWS");
    *lo = 0, *hi = UINT64_MAX;
    if (!e || !e[0]) return false;
    char *end;
    *lo = strtoull(e, &end, 10);
    if (*end == '-') { end++; if (*end) *hi = strtoull(end, NULL, 10); }
    else *hi = *lo;
    return true;
}

/* "a-b" / "a-" / "a" from an env var; false = unset */
static bool env_range(const char *name, uint64_t *lo, uint64_t *hi) {
    const char *e = getenv(name);
    *lo = 0, *hi = UINT64_MAX;
    if (!e || !e[0]) return false;
    char *end;
    *lo = strtoull(e, &end, 10);
    if (*end == '-') { end++; if (*end) *hi = strtoull(end, NULL, 10); }
    else *hi = *lo;
    return true;
}
/* LAGFX_ARM64_DUMP_DATA_REFS="r1,r2": true when unset or any of refs[] is listed */
static bool refs_filter_ok(const uint32_t *refs, uint32_t n) {
    const char *e = getenv("LAGFX_ARM64_DUMP_DATA_REFS");
    if (!e || !e[0]) return true;
    for (uint32_t i = 0; i < n; i++) {
        if (!refs[i]) continue;
        for (const char *q = e; *q;) {
            char *end;
            if ((uint32_t)strtoul(q, &end, 10) == refs[i]) return true;
            if (end == q) break;
            q = *end == ',' ? end + 1 : end;
            if (end == q && *q) break;
        }
    }
    return false;
}
static bool pipe_filter_ok(uint32_t ref) {
    const char *e = getenv("LAGFX_ARM64_DUMP_DATA_PIPE");
    if (!e || !e[0]) return true;
    while (*e) {
        char *end;
        if ((uint32_t)strtoul(e, &end, 10) == ref) return true;
        if (end == e) break;
        e = *end == ',' ? end + 1 : end;
        if (end == e && *e) break;
    }
    return false;
}
/* 0 executed only, 1 executed + skipped, 2 skipped only */
static int fail_mode(void) {
    const char *e = getenv("LAGFX_ARM64_DUMP_DATA_FAIL");
    if (!e || !e[0]) return 0;
    return !strcmp(e, "only") ? 2 : strcmp(e, "0") ? 1 : 0;
}

/* ---------------------------------------------------------------- in-memory record ---- */

enum { M_BUF = 0, M_TEX_MIRROR = 1, M_TEX_TIGHT = 2 };
/* Value copy of the fields of an executor object the WRITER reads (same names as lagfx_a64_obj_t, so the writer code is unchanged). Filled by freeze(); after that the capture holds no
 * pointer to an executor object (csnap_t.o, catt_t.in.o, cdraw_t.in.{vb,ib,vs,fs,binds[].obj} are set NULL: a stray use crashes in the tests instead of reading freed memory). */
typedef struct {
    uint32_t ref; uint64_t gen; VkFormat format; VkImageType img_type; uint32_t mtl_format, width, height, depth, mips, layers, bpp; uint64_t length;
    uint64_t tex_base, tex_stride; uint32_t tex_block_h, tex_mip_count;
    struct { uint64_t off, row; uint32_t w, h, d; } mip[LAGFX_A64_MAX_MIPS];
} cobj_t;
typedef struct {
    lagfx_a64_obj_t *o; cobj_t ov; bool own; uint64_t gen; uint32_t ref, task; int mode; uint32_t pass;   /* pass index (0-based within this cap), UINT32_MAX = pre snapshot not yet owned */
    uint64_t minoff; bool used;
    bool done, ok; lagfx_a64_snap_t s;
    uint32_t blob_id;                                                                   /* blob written for it (0 = none: budget / readback) */
    uint32_t out_id;                                                                    /* id written to the index (0 = not written yet) */
    bool focus;                                                                         /* taken for a focus pass: exempt from max_total / max_exec up to the focus budget */
    bool named;                                                                         /* taken for a LAGFX_ARM64_DUMP_PASS pass: exempt up to the named budget */
    bool gap;                                                                           /* taken for a post-gap pass of the gap reserve (gap_reserve()): charged to the reserve, not to the named budget */
    bool fin;                                                                           /* LAGFX_ARM64_DUMP_FINAL: size-capped buffer snapshot (LAGFX_ARM64_DUMP_FINAL_BUF_MAX) */
} csnap_t;

typedef struct { lagfx_a64_cap_att_in_t in; cobj_t ov; int pre, post; } catt_t;
typedef struct {
    uint32_t seq; lagfx_a64_cap_pass_in_t in; catt_t att[4]; uint32_t natt;
    uint32_t ndraw, first_draw;
    uint32_t id; bool focus, named, gap; uint32_t pred_id, pass_n;
    bool fin; uint64_t fin_map;   /* LAGFX_ARM64_DUMP_FINAL candidate: the target is a display-mapped surface (mapping id) */
} cpass_t;
typedef struct { uint32_t binding, ref, prod_pass_n, w, h; uint64_t gen; bool gen_ok; } cdep_hit_t;
typedef struct {
    uint32_t pass, n, seq; char skip[24];
    lagfx_a64_cap_draw_in_t in;
    int vs_spv, fs_spv, fsrun_spv, vb_snap, ib_snap, bind_snap[LAGFX_A64_MAX_BINDINGS];
    bool comp; uint64_t mono_ms; uint32_t ntex, ndephit; cdep_hit_t dh[4];   /* composite pass: textures this draw samples that are recorded dependency targets */
} cdraw_t;
typedef struct { uint64_t hash; uint32_t *w; size_t bytes; } cspv_t;

struct lagfx_a64_cap {
    lagfx_protocol_t *p; lagfx_a64_rexec_t *x; uint32_t task, exec, seq;
    uint64_t mem;
    uint64_t key_mem;   /* bytes admitted through the per-exec key-buffer reserve (beyond max_exec) */
    csnap_t *snaps; uint32_t nsnaps, capsnaps;
    cpass_t *passes; uint32_t npasses, cappasses; bool pass_open;
    cdraw_t *draws; uint32_t ndraws, capdraws;
    cspv_t *spv; uint32_t nspv, capspv; bool focus, focus_counted, named, gap, comp, fin; uint64_t fin_map; uint32_t named_pred, named_pn;   /* the open / being decided pass is a focus pass */
    struct { uint32_t ref; uint64_t gen; float lo, hi; uint32_t id; } samp[64]; uint32_t nsamp;
    bool lost;   /* job kind: the exec finished not-done (only the cap_exec_lost line is left to write) */
};

#define GROW(arr, cnt, cap_) do { if ((cnt) == (cap_)) { uint32_t nc_ = (cap_) ? (cap_) * 2u : 16u; void *t_ = realloc((arr), nc_ * sizeof *(arr)); if (!t_) return -1; (arr) = t_; (cap_) = nc_; } } while (0)

static void cap_free(lagfx_a64_cap_t *c) {
    if (!c) return;
    for (uint32_t i = 0; i < c->nspv; i++) free(c->spv[i].w);
    for (uint32_t i = 0; i < c->nsnaps; i++) if (c->snaps[i].own) free((void *)c->snaps[i].s.data);   /* async: the copies made by freeze() */
    free(c->spv), free(c->snaps), free(c->passes), free(c->draws), free(c);
}

typedef struct { lagfx_a64_cap_t *m; uint64_t map, bytes; uint32_t pass_n, exec, ndraw; } fin_ent_t;
static struct { fin_ent_t e[16]; uint32_t n; bool pend; uint64_t pend_map, pend_swap; } F;
static pthread_mutex_t F_mu = PTHREAD_MUTEX_INITIALIZER;
/* ---------------------------------------------------------------- index / blob output ---- */

static void iline(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void iline(const char *fmt, ...) {
    int fd = idx_fd();
    if (fd < 0) return;
    LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_INDEX);
    char l[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(l, sizeof l - 1, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n > sizeof l - 2) n = (int)sizeof l - 2;
    l[n++] = '\n';
    if (write(fd, l, (size_t)n) < 0) { /* best effort */ }
}

static bool write_file(const char *name, const void *data, uint64_t bytes, bool *existed) {
    int dfd = dir_fd();
    *existed = false;
    if (dfd < 0) return false;
    LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_BLOB_IO);
    if (atomic_load_explicit(&G_inject_fail, memory_order_relaxed) > 0) { atomic_fetch_sub(&G_inject_fail, 1); errno = ENOSPC; return false; }   /* test seam */
    int fd = openat(dfd, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) { if (errno == EEXIST) { *existed = true; return true; } return false; }
    uint64_t done = 0;
    while (done < bytes) {
        ssize_t w = write(fd, (const uint8_t *)data + done, (size_t)(bytes - done));
        if (w <= 0) break;
        done += (uint64_t)w;
    }
    close(fd);
    lagfx_capsub_bytes(LAGFX_CAPSUB_BLOB_IO, done);
    return done == bytes;
}

uint64_t lagfx_a64_capture_collisions(void) { return atomic_load_explicit(&G_collisions, memory_order_relaxed); }
void lagfx_a64_capture_test_force_hash(uint64_t v) { atomic_store(&G_force_hash, v); }

/* The file `name` in the dump directory holds exactly these `bytes` bytes. The content key is only a name: two different buffers can in principle share it, and a file of an earlier run
 * can sit under the same name, so a name hit is never trusted without comparing the bytes (a wrong dedup would show one resource's pixels as another's in a replay). */
static bool file_equals(const char *name, const void *data, uint64_t bytes) {
    int dfd = dir_fd();
    if (dfd < 0) return false;
    LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_BLOB_IO);
    int fd = openat(dfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st; bool eq = fstat(fd, &st) == 0 && (uint64_t)st.st_size == bytes;
    static __thread uint8_t buf[64 * 1024];
    for (uint64_t off = 0; eq && off < bytes;) {
        size_t want = (size_t)(bytes - off < sizeof buf ? bytes - off : sizeof buf);
        ssize_t r = read(fd, buf, want);
        if (r <= 0 || memcmp(buf, (const uint8_t *)data + off, (size_t)r)) eq = false; else off += (uint64_t)r;
    }
    close(fd);
    return eq;
}
static void keyed_name(char *name, size_t n, const char *pre, uint64_t h, uint32_t variant, const char *ext) {
    if (variant) snprintf(name, n, "%s%016llx_%u%s", pre, (unsigned long long)h, variant, ext);
    else snprintf(name, n, "%s%016llx%s", pre, (unsigned long long)h, ext);
}
/* Writes `data` under the first name of the key that is free or already holds the same bytes (cap_<key>.bin, then cap_<key>_1.bin ...). Returns the variant used, or -1 (file error). */
static int write_unique(char *name, size_t n, const char *pre, uint64_t h, const char *ext, const void *data, uint64_t bytes, bool *existed) {
    for (uint32_t v = 0; v < 64u; v++) {
        keyed_name(name, n, pre, h, v, ext);
        bool ex;
        if (!write_file(name, data, bytes, &ex)) return -1;
        if (!ex) { *existed = false; return (int)v; }
        if (file_equals(name, data, bytes)) { *existed = true; return (int)v; }
        atomic_fetch_add_explicit(&G_collisions, 1, memory_order_relaxed);
    }
    errno = EEXIST; return -1;
}

/* 0 = no data (empty, cap reached or write failed). Identical content (hash + sizes) is written once per run and reuses its blob id. */
static uint32_t put_blob(const void *data, uint64_t bytes, uint64_t full) {
    if (!data || !bytes) return 0;
    uint64_t h;
    { LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_HASH);
      h = atomic_load_explicit(&G_force_hash, memory_order_relaxed);
      if (!h) h = lagfx_a64_hash64_fast(data, (size_t)bytes); }
    for (uint32_t i = 0; i < C.nblobs; i++) {
        if (C.blobs[i].hash != h || C.blobs[i].bytes != bytes || C.blobs[i].full != full) continue;
        char nm[96]; keyed_name(nm, sizeof nm, "cap_", h, C.blobs[i].variant, ".bin");
        if (file_equals(nm, data, bytes)) { W_CNT(dedup, 1); return C.blobs[i].id; }   /* same key AND the same bytes */
        atomic_fetch_add_explicit(&G_collisions, 1, memory_order_relaxed);             /* same key, other bytes: not the same blob; keep looking, else it gets its own file */
    }
    const bool fok = C.blob_focus && bytes <= focus_blob_max() && C.focus_bytes + bytes <= focus_max_bytes();
    const bool gok = C.blob_gap && (C.blob_gap_ess ? C.gap_ess_bytes + bytes <= gap_ess_reserve() : C.gap_bytes + bytes <= gap_img_reserve());   /* post-gap pass: its own reserve, carved out of the ordinary total below */
    const bool nok = C.blob_named && !C.blob_gap && C.named_bytes + bytes <= named_bytes_max();
    const bool finok = C.blob_final && C.fin_bytes + bytes <= fin_total();
    const bool xok = C.blob_xspv && C.xspv_bytes + bytes <= xspv_max();
    if (C.blob_xspv && !xok) { C.xspv_drop++; return 0; }   /* own budget spent: not charged to (and never rescued by) the render total */
    if (C.blob_final && !finok) { C.fin_budget_drop++; return 0; }   /* final dump: its own budget; the record is still written, with blob=0 */
    if (C.blob_gap && !gok) { if (C.blob_gap_ess) C.gap_ess_drop++; else C.gap_drop++; W_SKIP(); return 0; }   /* reserve spent: the record is still written, with blob=0; never rescued by the ordinary total */
    const uint64_t ctot = C.total - C.gap_bytes - C.gap_ess_bytes, ctot_max = max_total() - gap_reserve();   /* the ordinary total excludes the reserve and what the reserve holds */
    if (!gok && ctot + bytes > ctot_max && !fok && !nok && !finok && !xok && !(bytes <= small_max() && ctot + bytes <= ctot_max + small_reserve())) { W_SKIP(); C.drop_total++; set_stop(STOP_TOTAL_CAP); return 0; }
    char name[96];
    bool existed;
    int variant = write_unique(name, sizeof name, "cap_", h, ".bin", data, bytes, &existed);
    if (variant < 0) { W_FAIL(); set_stop(STOP_FILE_ERR); t_job_failed = true; return 0; }
    if (!existed) { if (!C.blob_xspv) C.total += bytes; W_CNT(bytes, bytes); if (C.blob_focus) C.focus_bytes += bytes; if (C.blob_gap) { if (C.blob_gap_ess) C.gap_ess_bytes += bytes; else C.gap_bytes += bytes; } else if (C.blob_named) C.named_bytes += bytes; if (C.blob_final) C.fin_bytes += bytes; if (C.blob_xspv) C.xspv_bytes += bytes; }
    uint32_t id = ++C.next_blob;
    if (C.nblobs < BLOB_TAB) C.blobs[C.nblobs].hash = h, C.blobs[C.nblobs].bytes = bytes, C.blobs[C.nblobs].full = full, C.blobs[C.nblobs].id = id, C.blobs[C.nblobs].variant = (uint32_t)variant, C.nblobs++;
    iline("cap_blob id=%u file=%s bytes=%llu full=%llu trunc=%d hash=%016llx", id, name, (unsigned long long)bytes, (unsigned long long)full, bytes < full, (unsigned long long)h);
    if (bytes < full) W_CNT(truncated, 1);
    return id;
}
uint32_t lagfx_a64_capture_test_put_blob(const void *data, uint64_t bytes, uint64_t full) { return put_blob(data, bytes, full); }

/* ---------------------------------------------------------------- PNG (optional, stored deflate) ---- */

static uint32_t crc_tab[256]; static bool crc_init;
static uint32_t crc32_upd(uint32_t crc, const uint8_t *d, size_t n) {
    if (!crc_init) { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; crc_tab[i] = c; } crc_init = true; }
    crc = ~crc;
    while (n--) crc = crc_tab[(crc ^ *d++) & 255u] ^ (crc >> 8);
    return ~crc;
}
static void be32(uint8_t *d, uint32_t v) { d[0] = (uint8_t)(v >> 24), d[1] = (uint8_t)(v >> 16), d[2] = (uint8_t)(v >> 8), d[3] = (uint8_t)v; }
static size_t png_chunk(uint8_t *out, const char *type, const uint8_t *data, uint32_t n) {
    be32(out, n); memcpy(out + 4, type, 4); if (n) memcpy(out + 8, data, n);
    be32(out + 8 + n, crc32_upd(0, out + 4, 4 + (size_t)n));
    return 12u + n;
}
static float cap_h2f(uint16_t h) {
    uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
    float f = !e ? ldexpf((float)m, -24) : e == 31u ? (m ? NAN : INFINITY) : ldexpf((float)(m | 1024u), (int)e - 25);
    return s ? -f : f;
}
static uint8_t q8(float v) { return v != v || v <= 0.0f ? 0 : v >= 1.0f ? 255 : (uint8_t)(v * 255.0f + 0.5f); }

/* RGBA8 PNG of a tight-layout image; false if the format is not convertible. */
static bool write_png(uint32_t vkfmt, uint32_t w, uint32_t h, const uint8_t *src, uint64_t have, char *name, size_t cap) {
    uint32_t bpp = vkfmt == VK_FORMAT_R16G16B16A16_SFLOAT ? 8u : (vkfmt == VK_FORMAT_B8G8R8A8_UNORM || vkfmt == VK_FORMAT_B8G8R8A8_SRGB || vkfmt == VK_FORMAT_R8G8B8A8_UNORM || vkfmt == VK_FORMAT_R8G8B8A8_SRGB) ? 4u : 0u;
    if (!bpp || !w || !h || w > 16384 || h > 16384 || have < (uint64_t)w * h * bpp) return false;
    LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_PNG);
    size_t rowb = (size_t)w * 4u + 1u, raw = rowb * h;
    uint8_t *rawb = malloc(raw);
    if (!rawb) return false;
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *o = rawb + y * rowb;
        *o++ = 0;
        const uint8_t *s = src + (size_t)y * w * bpp;
        for (uint32_t x = 0; x < w; x++, s += bpp, o += 4) {
            if (bpp == 8) { for (int c = 0; c < 4; c++) o[c] = q8(cap_h2f((uint16_t)(s[2 * c] | s[2 * c + 1] << 8))); }
            else if (vkfmt == VK_FORMAT_B8G8R8A8_UNORM || vkfmt == VK_FORMAT_B8G8R8A8_SRGB) o[0] = s[2], o[1] = s[1], o[2] = s[0], o[3] = s[3];
            else memcpy(o, s, 4);
        }
    }
    size_t nblk = (raw + 65534) / 65535, zl = 2 + raw + 5 * nblk + 4;
    uint8_t *z = malloc(zl), *png = malloc(8 + 25 + 12 + zl + 12);
    if (!z || !png) { free(rawb), free(z), free(png); return false; }
    size_t zo = 0;
    z[zo++] = 0x78, z[zo++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t off = 0; off < raw; off += 65535) {
        size_t n = raw - off < 65535 ? raw - off : 65535;
        z[zo++] = off + n >= raw, z[zo++] = (uint8_t)n, z[zo++] = (uint8_t)(n >> 8), z[zo++] = (uint8_t)~n, z[zo++] = (uint8_t)(~n >> 8);
        memcpy(z + zo, rawb + off, n), zo += n;
        for (size_t i = 0; i < n; i++) a = (a + rawb[off + i]) % 65521u, b = (b + a) % 65521u;
    }
    be32(z + zo, b << 16 | a), zo += 4;
    size_t po = 0;
    memcpy(png, "\x89PNG\r\n\x1a\n", 8), po = 8;
    uint8_t ihdr[13]; be32(ihdr, w), be32(ihdr + 4, h), ihdr[8] = 8, ihdr[9] = 6, ihdr[10] = ihdr[11] = ihdr[12] = 0;
    po += png_chunk(png + po, "IHDR", ihdr, 13);
    po += png_chunk(png + po, "IDAT", z, (uint32_t)zo);
    po += png_chunk(png + po, "IEND", NULL, 0);
    uint64_t hh;
    LAGFX_CAPSUB_VOID(LAGFX_CAPSUB_HASH, hh = lagfx_a64_hash64(png, po));
    bool existed = false, ok = C.total + po <= max_total() && write_unique(name, cap, "cap_", hh, ".png", png, po, &existed) >= 0;
    if (C.total + po > max_total()) { C.drop_total++; set_stop(STOP_TOTAL_CAP); }
    else if (!ok) set_stop(STOP_FILE_ERR), t_job_failed = true;
    if (ok && !existed) C.total += po, W_CNT(bytes, po);
    free(rawb), free(z), free(png);
    return ok;
}

/* ---------------------------------------------------------------- recording ---- */

static void on_finish(void *ctx, bool done);

lagfx_a64_cap_t *lagfx_a64_cap_begin(lagfx_protocol_t *p, lagfx_a64_rexec_t *x, uint32_t task, uint32_t exec_seq) {
    if (!p || !x || (!lagfx_a64_capture_enabled() && !final_on())) return NULL;
    if (lagfx_a64_dump_dir_fd() < 0 || lagfx_a64_dump_index_fd() < 0) return NULL;   /* no directory: nothing to write to */
    lagfx_a64_cap_t *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    if (atomic_exchange(&G_ended, false)) lagfx_a64_capture_reset();   /* a previous VM of this process ended: new run, ids from 1, no queue left */
    (void)run_id();       /* fixed here: the writer may run on another thread */
    merge_deltas(p);
    c->p = p, c->x = x, c->task = task, c->exec = exec_seq ? exec_seq : ++C.execs;
    C.exec_begun++; C.last_begin_exec = c->exec;
    lagfx_a64_reshist_ctx(c->exec, 0);
    lagfx_a64_res_set_finish_hook(x, on_finish, c);
    return c;
}

bool lagfx_a64_cap_pass_wanted(lagfx_a64_cap_t *c) {
    if (!c) return false;
    for (uint32_t i = 0; i < c->nsnaps; i++) if (c->snaps[i].pass == UINT32_MAX) c->snaps[i].pass = UINT32_MAX - 1u;   /* pre snapshots of an earlier pass that never opened: orphans */
    uint64_t lo, hi;
    draw_range(&lo, &hi);
    if (C.next_n > hi) { set_stop(STOP_RANGE_END); return false; }
    if (norm_recorded() >= max_draws()) { set_stop(STOP_DRAW_CAP); return false; }
    return true;
}


/* Selective capture (AND with the draw range): LAGFX_ARM64_DUMP_DATA_SWAPS="a-b" (swaps completed so far = display op 8 commands seen, diag2.disp.op_swap), LAGFX_ARM64_DUMP_DATA_PASSES="a-b"
 * (process-wide pass number, 1-based), LAGFX_ARM64_DUMP_DATA_REFS="r,.." (a pass whose colour / depth attachment texture ref is listed). Sampled refs are not known yet. */
/* Composite pass = a pass whose target is LAGFX_ARM64_DUMP_COMPOSITE (default 1920x1080; "0" = off) AFTER a render target of a dependency size (LAGFX_ARM64_DUMP_COMPOSITE_DEPS, default
 * 800x600,1600x1200) was rendered in this run: chosen by that resource relation, not by size alone (sampled refs are not known at pass start, so the relation is "a dependency-size target exists").
 * It uses the named-pass budget (own draws / bytes, independent of the ordinary and focus caps) and is capped by LAGFX_ARM64_DUMP_COMPOSITE_PASSES (default 16); every refusal is counted. */
static bool wh_env(const char *name, const char *def, uint32_t *w, uint32_t *h) { const char *e = getenv(name); if (!e) e = def; unsigned a = 0, b = 0; if (e[0] == '0' && !e[1]) return false; if (sscanf(e, "%ux%u", &a, &b) != 2 || !a || !b) return false; *w = a, *h = b; return true; }
static bool dep_size(uint32_t w, uint32_t h) {
    const char *e = getenv("LAGFX_ARM64_DUMP_COMPOSITE_DEPS"); if (!e) e = "800x600,1600x1200";
    for (const char *q = e; *q;) { unsigned a = 0, b = 0; int n = 0; if (sscanf(q, "%ux%u%n", &a, &b, &n) != 2) break; if (a == w && b == h) return true; q += n; if (*q == ',') q++; }
    return false;
}
static bool lagfx_a64_cap_dep_known(const lagfx_a64_cap_t *c, uint32_t ref) { for (uint32_t i = 0; i < C.ndep; i++) if (C.dep[i].ref == ref && C.dep[i].task == c->task) return true; return false; }
static bool composite_decide(lagfx_a64_cap_t *c, const uint32_t *refs, uint32_t nrefs, uint32_t w0, uint32_t h0) {
    uint32_t cw, ch;
    if (!w0 || !h0 || !nrefs) return false;
    const bool iscomp = wh_env("LAGFX_ARM64_DUMP_COMPOSITE", "1920x1080", &cw, &ch) && w0 == cw && h0 == ch;
    const bool known = lagfx_a64_cap_dep_known(c, refs[0]);
    bool take = false;
    if (iscomp && !known) {   /* a composite-size target that is not itself a dependency target */
        if (!C.ndep) C.comp_drop_nodep++;
        else if (C.comp_passes >= env_u64("LAGFX_ARM64_DUMP_COMPOSITE_PASSES", 16) || C.named_recorded >= named_draws_max()) C.comp_drop_budget++;
        else take = true;
    }
    if (dep_size(w0, h0) && !known && !take) {   /* remember what a later pass may composite */
        const lagfx_a64_obj_t *po = lagfx_a64_res_lookup(c->p, c->task, refs[0]);
        C.dep[C.depw % 32u].task = c->task, C.dep[C.depw % 32u].ref = refs[0], C.dep[C.depw % 32u].gen = po ? po->gen : 0, C.dep[C.depw % 32u].prod_pass_n = C.pass_n + 1u, C.dep[C.depw % 32u].w = w0, C.dep[C.depw % 32u].h = h0; C.depw++; if (C.ndep < 32u) C.ndep++; C.comp_deps_seen++;
    }
    if (!take) return false;
    C.comp_passes++;
    c->named = true, c->comp = true; c->named_pred = C.pass_rec + 1u; c->named_pn = ++C.pass_n; C.named_passes++;
    return true;
}
/* LAGFX_ARM64_DUMP_DATA_ON_GAP=1: the only passes captured are those of the window a qualifying idle gap opened (gap_diag.c: a gap after op 0x44 with op 0x38 shortly before). They use the named-pass
 * budget (own draws / bytes; bypasses the draw range, the draw cap and the focus / composite budgets), so nothing earlier in the run can use it up. Off (unset) = no change to any other mode. */
/* LAGFX_ARM64_DUMP_FINAL: a pass is a candidate when one of its attachments is a display-mapped surface (mirror object with mapping != 0): selected by that relation, not by size or pass number. */
static bool fin_decide(lagfx_a64_cap_t *c, const uint32_t *refs, uint32_t nrefs) {
    if (!final_on()) return false;
    for (uint32_t i = 0; i < nrefs; i++) {
        if (!refs[i]) continue;
        const lagfx_a64_obj_t *o = lagfx_a64_res_lookup(c->p, c->task, refs[i]);
        if (!o || !o->mapping) continue;
        ++C.pass_n; c->fin = true, c->fin_map = o->mapping; C.fin_passes_seen++;
        return true;
    }
    return false;
}
static bool wanted_focus_impl(lagfx_a64_cap_t *c, const uint32_t *refs, uint32_t nrefs, uint32_t w0, uint32_t h0) {
    c->focus = false, c->named = false, c->gap = false, c->comp = false, c->fin = false, c->fin_map = 0;
    if (!lagfx_a64_capture_enabled()) return fin_decide(c, refs, nrefs);   /* FINAL only: no other pass is captured */
    if (fin_decide(c, refs, nrefs)) return true;
    if (on_gap_mode()) {
        ++C.pass_n;
        if (C.named_recorded >= named_draws_max() || !lagfx_gap_capture_take_pass()) return false;
        c->named = true; C.named_passes++;
        c->named_pred = C.pass_rec + 1u, c->named_pn = C.pass_n;
        return true;
    }
    if (gap_reserve() && C.gap_passes < gap_passes_max() && lagfx_gap_capture_take_pass()) {   /* a pass of the post-gap window: the reserve and its own pass / draw allowance, whatever the ordinary budgets are */
        ++C.pass_n; c->named = true, c->gap = true; C.named_passes++; C.gap_passes++;
        c->named_pred = C.pass_rec + 1u, c->named_pn = C.pass_n;
        return true;
    }
    {   /* LAGFX_ARM64_DUMP_PASS: decided first; a named pass uses its own budget and leaves the focus / ordinary counters alone */
        uint32_t pred = C.pass_rec + 1u;
        if (named_match(pred, C.pass_n + 1u) && C.named_recorded < named_draws_max()) {
            ++C.pass_n; c->named = true; C.named_passes++;
            c->named_pred = pred, c->named_pn = C.pass_n;
            return true;
        }
    }
    if (composite_decide(c, refs, nrefs, w0, h0)) return true;
    uint32_t fw, fh;
    if (focus_size(&fw, &fh) && w0 == fw && h0 == fh && C.focus_passes < focus_max_passes() && C.focus_recorded < focus_max_draws()) {
        ++C.pass_n; c->focus_counted = false;   /* the pass is counted against focus_max_passes only once a draw is recorded (an 800x600 pass without a selected draw no longer uses the allowance) */
        c->focus = true;   /* decided here; the draw / pass-number / byte caps below do not apply to it */
        return true;
    }
    return lagfx_a64_cap_pass_wanted_sel(c, refs, nrefs);
}
bool lagfx_a64_cap_pass_wanted_focus(lagfx_a64_cap_t *c, const uint32_t *refs, uint32_t nrefs, uint32_t w0, uint32_t h0) {
    if (!c) return false;
    bool w = wanted_focus_impl(c, refs, nrefs, w0, h0);
    lagfx_a64_reshist_ctx(c->exec, C.pass_n);
    if (lagfx_a64_reshist_on())   /* every pass the executor reaches (capture on): which resources it renders to, before anything is decided about their pixels */
        for (uint32_t i = 0; i < nrefs; i++) {
            if (!refs[i]) continue;
            const lagfx_a64_obj_t *o = lagfx_a64_res_lookup(c->p, c->task, refs[i]);
            if (o) lagfx_a64_reshist("att", o->task, o->ref, o->gen, (int)o->format, o->width, o->height, "idx=%u of=%u captured=%d named=%d", i, nrefs, w ? 1 : 0, c->named ? 1 : 0);
            else lagfx_a64_reshist("att", c->task, refs[i], 0, 0, 0, 0, "idx=%u of=%u unresolved=1", i, nrefs);
        }
    return w;
}
bool lagfx_a64_cap_pass_wanted_sel(lagfx_a64_cap_t *c, const uint32_t *refs, uint32_t nrefs) {
    if (!c) return false;
    uint32_t pn = ++C.pass_n;
    if (!lagfx_a64_cap_pass_wanted(c)) return false;
    uint64_t lo, hi;
    if (env_range("LAGFX_ARM64_DUMP_DATA_SWAPS", &lo, &hi)) {
        /* Swaps completed so far = display swap commands (op 8) the dispatcher has seen. run.swap_events is NOT usable here: in the default immediate write-back mode
         * nothing is owed at a display command and display_swap_impl returns before counting, so it stays 0 for the whole run (g7-gpu-display swap_events=0 in the 12-12 / 12-13 / 12-13b logs)
         * and every pass was refused by a range that starts above 0. */
        uint64_t sw = c->p->diag2.disp.op_swap;
        if (sw > hi) { set_stop(STOP_SEL_END); return false; }
        if (sw < lo) return false;
    }
    if (env_range("LAGFX_ARM64_DUMP_DATA_PASSES", &lo, &hi)) {
        if (pn > hi) { set_stop(STOP_SEL_END); return false; }
        if (pn < lo) return false;
    }
    return refs_filter_ok(refs, nrefs);
}

static int snap_find(lagfx_a64_cap_t *c, lagfx_a64_obj_t *o, int mode, uint32_t pass) {
    for (uint32_t i = 0; i < c->nsnaps; i++)
        if (c->snaps[i].o == o && c->snaps[i].gen == o->gen && c->snaps[i].mode == mode && c->snaps[i].pass == pass) return (int)i;
    return -1;
}
static int snap_new(lagfx_a64_cap_t *c, lagfx_a64_obj_t *o, int mode, uint32_t pass) {
    GROW(c->snaps, c->nsnaps, c->capsnaps);
    csnap_t *s = &c->snaps[c->nsnaps];
    memset(s, 0, sizeof *s);
    s->o = o, s->gen = o->gen, s->ref = o->ref, s->task = o->task, s->mode = mode, s->pass = pass, s->minoff = UINT64_MAX, s->focus = c->focus, s->named = c->named, s->gap = c->gap, s->fin = c->fin;
    return (int)c->nsnaps++;
}

/* record the GPU copy now (outside a pass) if the per-exec memory allows */

/* Per-image "R-only saturation" statistics, computed from the snapshot bytes at capture time so that EVERY repeated focus pass is characterised even when the byte budget only
 * stores some of them (the analysis never has to guess from a missing blob). BGRA8 (vk 44) and RGBA16F (vk 97); rsat = R >= 0.98 && G < 0.02 && B < 0.02,
 * rsat_a0 = rsat && A < 0.02 (the signature of the red border: premultiplied (>=1,0,0,~0)). */
bool lagfx_a64_cap_rstat(int vkfmt, uint32_t w, uint32_t h, const uint8_t *d, uint64_t bytes, lagfx_a64_cap_rstat_t *o) {
    memset(o, 0, sizeof *o); o->minx = o->miny = UINT32_MAX;
    const uint32_t bpp = vkfmt == 44 ? 4u : vkfmt == 97 ? 8u : 0u;
    if (!bpp || !d || bytes < (uint64_t)w * h * bpp) return false;
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
        const uint8_t *q = d + ((uint64_t)y * w + x) * bpp; float r, g, b, a;
        if (vkfmt == 44) { b = q[0] / 255.0f; g = q[1] / 255.0f; r = q[2] / 255.0f; a = q[3] / 255.0f; }
        else { uint16_t t[4]; memcpy(t, q, 8); r = cap_h2f(t[0]); g = cap_h2f(t[1]); b = cap_h2f(t[2]); a = cap_h2f(t[3]); }
        const float v[4] = { r, g, b, a };
        bool nf = false;
        for (int k = 0; k < 4; k++) {
            if (v[k] != v[k]) { o->nan_n++; nf = true; }
            else if (isinf(v[k])) { nf = true; if (k == 0) o->inf_r++; else if (k == 1) o->inf_g++; else if (k == 2) o->inf_b++; else o->inf_a++; }
        }
        if (nf) { o->nonfinite++; continue; }          /* a pixel with any non-finite channel is classified only as non-finite */
        if (a == 0.0f) o->a0++;
        if (r < 0.0f || g < 0.0f || b < 0.0f) o->neg_rgb++;
        if (a < 0.0f) o->neg_a++;
        if (a > 1.0f) o->a_gt1++;
        if (r > 1.0f) o->r_over1++;
        if (!o->nfin || r > o->maxr) o->maxr = r; if (!o->nfin || g > o->maxg) o->maxg = g; if (!o->nfin || b > o->maxb) o->maxb = b; if (!o->nfin || a > o->maxa) o->maxa = a;
        o->nfin++;
        if (r >= 0.98f) { o->r_high++; if (fabsf(a) < 0.02f) o->r_high_a0++; }
        if (r >= 0.5f && g < 0.25f * r && b < 0.25f * r && g >= 0.0f && b >= 0.0f) o->red_dom++;
        if (r >= 0.98f && g >= 0.0f && g < 0.02f && b >= 0.0f && b < 0.02f) {
            o->rsat++; if (fabsf(a) < 0.02f) o->rsat_a0++;
            if (x < o->minx) o->minx = x; if (y < o->miny) o->miny = y; if (x > o->maxx) o->maxx = x; if (y > o->maxy) o->maxy = y;
        }
    }
    return true;
}
/* Called from the finish path (emit_window) only: the staging data is valid after the fence, and pass id / slot / pre-post role are known there. */
static void focus_stat_emit(lagfx_a64_cap_t *c, const cpass_t *q, uint32_t slot, const csnap_t *s, const char *use, const cobj_t *o) {
    if (!q->focus && !q->named) return;
    LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_FOCUS);
    if (!s) { CAP_WARN("g7-focus-stat-missing: run=%s exec=%u task=%u pass=%u seq=%u slot=%u use=%s ref=%u gen=%llu (no snapshot object was created)", run_id(), c->exec, c->task, q->id, q->seq, slot, use, o ? o->ref : 0u, (unsigned long long)(o ? o->gen : 0ull)); return; }
    if (s->mode != M_TEX_TIGHT) { CAP_WARN("g7-focus-stat-missing: run=%s exec=%u task=%u pass=%u seq=%u slot=%u use=%s ref=%u gen=%llu (snapshot mode %d is not a tight image)", run_id(), c->exec, c->task, q->id, q->seq, slot, use, s->ref, (unsigned long long)s->gen, s->mode); return; }
    lagfx_a64_cap_rstat_t st;
    if (!s->ok) { CAP_WARN("g7-focus-stat-missing: run=%s exec=%u task=%u pass=%u seq=%u slot=%u use=%s ref=%u gen=%llu (snapshot not retained: budget/limit)", run_id(), c->exec, c->task, q->id, q->seq, slot, use, s->ref, (unsigned long long)s->gen); return; }
    if (!lagfx_a64_cap_rstat((int)s->ov.format, s->ov.width, s->ov.height, s->s.data, s->s.bytes, &st)) {
        CAP_WARN("g7-focus-stat-missing: run=%s exec=%u task=%u pass=%u seq=%u slot=%u use=%s ref=%u gen=%llu vkfmt=%d %ux%u (%s)", run_id(), c->exec, c->task, q->id, q->seq, slot, use, s->ref, (unsigned long long)s->gen, (int)s->ov.format, s->ov.width, s->ov.height,
                   (s->ov.format == 44 || s->ov.format == 97) ? "bytes truncated (max_obj) or short" : "unsupported format (only vk 44 / 97)");
        return;
    }
    CAP_WARN("g7-focus-stat: run=%s exec=%u task=%u pass=%u seq=%u slot=%u use=%s ref=%u gen=%llu vkfmt=%d %ux%u rsat=%u rsat_a0=%u a0=%u r_high=%u r_high_a0=%u r_over1=%u red_dom=%u neg_rgb=%u neg_a=%u a_gt1=%u nan=%u inf_rgba=%u/%u/%u/%u nfin=%u max_rgba=%g/%g/%g/%g bbox=%u,%u-%u,%u",
               run_id(), c->exec, c->task, q->id, q->seq, slot, use, s->ref, (unsigned long long)s->gen, (int)s->ov.format, s->ov.width, s->ov.height,
               st.rsat, st.rsat_a0, st.a0, st.r_high, st.r_high_a0, st.r_over1, st.red_dom, st.neg_rgb, st.neg_a, st.a_gt1, st.nan_n, st.inf_r, st.inf_g, st.inf_b, st.inf_a,
               st.nfin, (double)st.maxr, (double)st.maxg, (double)st.maxb, (double)st.maxa, st.rsat ? st.minx : 0u, st.rsat ? st.miny : 0u, st.rsat ? st.maxx : 0u, st.rsat ? st.maxy : 0u);
}

static void snap_take(lagfx_a64_cap_t *c, csnap_t *s, uint64_t off) {
    const uint64_t omax = s->fin ? fin_buf_max() : max_obj();   /* final dump: per-bind byte cap */
    uint64_t want = s->mode == M_BUF ? (s->o->length - off < omax ? s->o->length - off : omax) : 0;
    if (s->mode != M_BUF) {
        uint64_t full = s->mode == M_TEX_TIGHT ? (uint64_t)s->o->width * s->o->height * (s->o->img_type == VK_IMAGE_TYPE_3D ? s->o->depth : 1u) * s->o->bpp : s->o->length;
        want = full < max_obj() ? full : max_obj();
    }
    s->done = true;
    const bool fx = s->focus && want <= focus_blob_max() && c->mem + want <= max_exec() + (64ull << 20);
    const bool nx = s->gap ? (s->mode == M_BUF ? C.gap_ess_snap + want <= gap_ess_reserve() : C.gap_snap + want <= gap_img_reserve()) : s->named && C.named_snap + want <= named_bytes_max();   /* named pass: its own memory budget (counted when the copy is recorded; deduped blobs cost less on disk) */
    const bool kx = s->mode == M_BUF && want <= small_max() && c->key_mem + want <= key_reserve();
    const bool over = c->mem + want > max_exec();
    if (!want || (over && !fx && !nx && !kx && !s->fin)) {
        R_SKIP(c->p);
        if (want) { C.drop_exec++; set_stop(STOP_EXEC_CAP); }
        return;
    }
    bool ok = s->mode == M_BUF ? lagfx_a64_res_snap_buffer(c->x, s->o, off, omax, &s->s)
                               : lagfx_a64_res_snap_texture(c->x, s->o, s->mode == M_TEX_TIGHT, max_obj(), &s->s);
    if (!ok) { R_FAIL(c->p); return; }
    if (s->s.bytes < s->s.full && !s->fin) C.drop_obj++;   /* truncated by max_obj (the final dump counts its own cap in cap_final trunc) */
    c->mem += s->s.bytes;
    if (over && !fx && !nx && kx) { c->key_mem += s->s.bytes; C.key_blobs++; C.key_bytes += s->s.bytes; }
    if (s->gap) { if (s->mode == M_BUF) C.gap_ess_snap += s->s.bytes; else C.gap_snap += s->s.bytes; } else if (s->named) C.named_snap += s->s.bytes;
    s->ok = true;
    c->p->diag2.exec.pipe.cap_snaps++;
}

void lagfx_a64_cap_pre(lagfx_a64_cap_t *c, lagfx_a64_obj_t *o) {
    if (!c || c->fin || !o || o->kind != LAGFX_A64_TEXTURE || o->ds_aspects) return;   /* final dump: never an image snapshot */
    if (snap_find(c, o, M_TEX_TIGHT, UINT32_MAX) >= 0) return;
    int i = snap_new(c, o, M_TEX_TIGHT, UINT32_MAX);
    if (i >= 0) snap_take(c, &c->snaps[i], 0);
}

void lagfx_a64_cap_pass_open(lagfx_a64_cap_t *c, const lagfx_a64_cap_pass_in_t *pi, const lagfx_a64_cap_att_in_t *atts, uint32_t natt) {
    if (!c || !pi) return;
    if (c->npasses == c->cappasses) {
        uint32_t nc = c->cappasses ? c->cappasses * 2u : 8u;
        void *t = realloc(c->passes, nc * sizeof *c->passes);
        if (!t) return;
        c->passes = t, c->cappasses = nc;
    }
    cpass_t *q = &c->passes[c->npasses];
    memset(q, 0, sizeof *q);
    q->seq = ++c->seq, q->in = *pi, q->first_draw = c->ndraws, q->fin = c->fin, q->fin_map = c->fin_map, q->focus = c->focus, q->named = c->named, q->gap = c->gap, q->pred_id = c->named_pred, q->pass_n = C.pass_n;
    for (uint32_t i = 0; i < natt && i < 4u; i++) {
        q->att[i].in = atts[i], q->att[i].post = -1;
        int k = snap_find(c, atts[i].o, M_TEX_TIGHT, UINT32_MAX);
        q->att[i].pre = k;
        if (k >= 0) c->snaps[k].pass = c->npasses;   /* owned by this pass now (a later pass snapshots again) */
    }
    q->natt = natt < 4u ? natt : 4u;
    if (lagfx_a64_reshist_on())
        for (uint32_t i = 0; i < q->natt; i++) {
            const lagfx_a64_obj_t *o = q->att[i].in.o;
            lagfx_a64_reshist("att_load", o->task, o->ref, o->gen, (int)o->format, o->width, o->height, "slot=%u load=%u clear=%.9g,%.9g,%.9g,%.9g", q->att[i].in.slot, q->att[i].in.load,
                              (double)q->att[i].in.clear[0], (double)q->att[i].in.clear[1], (double)q->att[i].in.clear[2], (double)q->att[i].in.clear[3]);
        }
    c->npasses++;
    c->pass_open = true;
    c->p->diag2.exec.pipe.cap_passes++;
}

uint32_t lagfx_a64_cap_draw_enter(lagfx_a64_cap_t *c, uint32_t pipe_ref, bool *selected) {
    uint32_t n = C.next_n++;
    uint64_t lo, hi;
    draw_range(&lo, &hi);
    bool sel = c && c->pass_open && (c->fin ? true : c->gap ? C.gap_recorded < gap_draws_max() : c->named ? C.named_recorded < named_draws_max()
               : n >= lo && n <= hi && pipe_filter_ok(pipe_ref) && (c->focus ? C.focus_recorded < focus_max_draws() : norm_recorded() < max_draws()));
    if (c && c->pass_open && !c->fin && !c->named && n > hi) set_stop(STOP_RANGE_END);
    else if (c && c->pass_open && !c->fin && !c->focus && !c->named && n >= lo && norm_recorded() >= max_draws()) set_stop(STOP_DRAW_CAP);
    if (c && !sel) c->p->diag2.exec.pipe.cap_skipped_filter++;
    *selected = sel;
    return n;
}

static int spv_get(lagfx_a64_cap_t *c, const uint32_t *w, size_t bytes) {
    if (!w || !bytes) return -1;
    uint64_t h = lagfx_a64_hash64(w, bytes);
    for (uint32_t i = 0; i < c->nspv; i++) if (c->spv[i].hash == h && c->spv[i].bytes == bytes) return (int)i;
    GROW(c->spv, c->nspv, c->capspv);
    uint32_t *cp = malloc(bytes);
    if (!cp) return -1;
    memcpy(cp, w, bytes);
    c->spv[c->nspv] = (cspv_t){ h, cp, bytes };
    return (int)c->nspv++;
}

/* sampled textures of one draw (image bindings) that are recorded dependency targets: same task + ref; gen_ok = the sampled generation is the one the producer pass rendered */
static uint32_t comp_match(uint32_t task, const lagfx_a64_cap_bind_in_t *binds, uint32_t nbind, cdep_hit_t *out, uint32_t *ntex) {
    uint32_t n = 0; *ntex = 0;
    for (uint32_t i = 0; i < nbind; i++) {
        const lagfx_a64_cap_bind_in_t *b = &binds[i];
        if (b->kind != LAGFX_A64_BIND_IMAGE || !b->obj || b->obj->kind != LAGFX_A64_TEXTURE) continue;
        ++*ntex;
        for (uint32_t k = 0; k < C.ndep && n < 4u; k++)
            if (C.dep[k].task == task && C.dep[k].ref == b->obj->ref) {
                out[n++] = (cdep_hit_t){ b->binding, b->obj->ref, C.dep[k].prod_pass_n, C.dep[k].w, C.dep[k].h, b->obj->gen, C.dep[k].gen == b->obj->gen };
                break;
            }
    }
    return n;
}
uint32_t lagfx_a64_cap_test_comp_match(uint32_t task, const lagfx_a64_cap_bind_in_t *binds, uint32_t nbind, uint32_t *gen_ok_mask) {
    cdep_hit_t h[4]; uint32_t nt; uint32_t n = comp_match(task, binds, nbind, h, &nt); *gen_ok_mask = 0;
    for (uint32_t i = 0; i < n; i++) if (h[i].gen_ok) *gen_ok_mask |= 1u << i;
    return n;
}
void lagfx_a64_cap_test_comp_dep_set(uint32_t task, uint32_t ref, uint64_t gen, uint32_t prod_pass_n) { memset(&C.dep, 0, sizeof C.dep); C.ndep = 1, C.depw = 1; C.dep[0].task = task, C.dep[0].ref = ref, C.dep[0].gen = gen, C.dep[0].prod_pass_n = prod_pass_n; }
void lagfx_a64_cap_draw(lagfx_a64_cap_t *c, uint32_t n, const char *skip, const lagfx_a64_cap_draw_in_t *d) {
    if (!c || !d || !c->pass_open) return;
    int fm = fail_mode();
    if ((skip && fm == 0) || (!skip && fm == 2)) { c->p->diag2.exec.pipe.cap_skipped_filter++; return; }
    if (!c->fin && (c->gap ? C.gap_recorded >= gap_draws_max() : c->named ? C.named_recorded >= named_draws_max() : c->focus ? C.focus_recorded >= focus_max_draws() : norm_recorded() >= max_draws())) { R_SKIP(c->p); set_stop(STOP_DRAW_CAP); return; }
    if (c->ndraws == c->capdraws) {
        uint32_t nc = c->capdraws ? c->capdraws * 2u : 16u;
        void *t = realloc(c->draws, nc * sizeof *c->draws);
        if (!t) return;
        c->draws = t, c->capdraws = nc;
    }
    cdraw_t *q = &c->draws[c->ndraws];
    memset(q, 0, sizeof *q);
    q->pass = c->npasses - 1u, q->n = n, q->seq = ++c->seq, q->in = *d;
    snprintf(q->skip, sizeof q->skip, "%s", skip ? skip : "-");
    if (skip) q->in.nbind = 0;   /* skipped draw: no data (its bindings may be unresolved) */
    { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); q->mono_ms = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u; }
    if (c->comp) {   /* the REAL relation: which recorded dependency targets does this draw sample (ref + generation, per binding)? */
        q->comp = true;
        { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); q->mono_ms = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u; }
        q->ndephit = comp_match(c->task, d->binds, d->nbind, q->dh, &q->ntex);
        if (!q->ndephit) C.comp_draws_nodephit++; else C.comp_draws_dephit++;
    }
    q->vs_spv = spv_get(c, d->vs, d->vs_bytes), q->fs_spv = spv_get(c, d->fs, d->fs_bytes);
    q->fsrun_spv = xspv_on() && d->fs_run_spv ? spv_get(c, d->fs_run_spv, (size_t)d->fs_run_bytes) : -1;
    q->vb_snap = q->ib_snap = -1;
    for (uint32_t i = 0; i < LAGFX_A64_MAX_BINDINGS; i++) q->bind_snap[i] = -1;
    c->passes[c->npasses - 1u].ndraw++;
    c->ndraws++;
    if (c->fin) {   /* keeps only the newest draws of the pass (bounded memory): the older half is dropped once 2 * D are held */
        cpass_t *fq = &c->passes[c->npasses - 1u]; const uint32_t D = fin_draws_n();
        if (D && fq->ndraw >= 2u * D) {
            memmove(&c->draws[fq->first_draw], &c->draws[fq->first_draw + D], (size_t)(fq->ndraw - D) * sizeof *c->draws);
            fq->ndraw -= D, c->ndraws -= D, C.fin_old_draws += D;
        }
        c->p->diag2.exec.pipe.cap_draws++;
        return;
    }
    C.recorded++; if (c->gap) C.gap_recorded++; else if (c->named) C.named_recorded++; else if (c->focus) { C.focus_recorded++; if (!c->focus_counted) { c->focus_counted = true; C.focus_passes++; } }
    c->p->diag2.exec.pipe.cap_draws++;
}

/* register use of an object by a draw of pass `pi`: returns the csnap index */
static int use_obj(lagfx_a64_cap_t *c, lagfx_a64_obj_t *o, int mode, uint32_t pi, uint64_t off) {
    if (!o) return -1;
    int k = snap_find(c, o, mode, pi);
    if (k < 0) k = snap_new(c, o, mode, pi);
    if (k < 0) return -1;
    c->snaps[k].used = true;
    if (off < c->snaps[k].minoff) c->snaps[k].minoff = off;
    return k;
}

static const char *kind_name(uint32_t k);
void lagfx_a64_cap_pass_close(lagfx_a64_cap_t *c) {
    if (!c || !c->pass_open) return;
    c->pass_open = false;
    uint32_t pi = c->npasses - 1u;
    cpass_t *q = &c->passes[pi];
    if (!q->ndraw) return;
    if (q->fin) {   /* keep the newest D draws only */
        const uint32_t D = fin_draws_n();
        if (q->ndraw > D) { memmove(&c->draws[q->first_draw], &c->draws[q->first_draw + (q->ndraw - D)], (size_t)D * sizeof *c->draws); C.fin_old_draws += q->ndraw - D; c->ndraws -= q->ndraw - D; q->ndraw = D; }
    } else C.pass_rec++;   /* this pass will get a cap_pass id when its exec is written */
    /* what the pass's draws bind, grouped per object */
    for (uint32_t di = q->first_draw; di < c->ndraws; di++) {
        cdraw_t *d = &c->draws[di];
        if (d->pass != pi) continue;
        d->vb_snap = use_obj(c, d->in.vb, M_BUF, pi, d->in.vb_off);
        d->ib_snap = use_obj(c, d->in.ib, M_BUF, pi, d->in.index_off);
        for (uint32_t b = 0; b < d->in.nbind; b++) {
            const lagfx_a64_cap_bind_in_t *bi = &d->in.binds[b];
            if (!bi->obj) continue;
            if (bi->kind == LAGFX_A64_BIND_BUFFER || bi->kind == LAGFX_A64_BIND_VERTEX) d->bind_snap[b] = use_obj(c, bi->obj, M_BUF, pi, bi->off);
            else if (bi->kind == LAGFX_A64_BIND_IMAGE && !q->fin) d->bind_snap[b] = use_obj(c, bi->obj, bi->obj->has_pages ? M_TEX_MIRROR : M_TEX_TIGHT, pi, 0);
            if (lagfx_a64_reshist_on() && (bi->kind == LAGFX_A64_BIND_IMAGE || bi->kind == LAGFX_A64_BIND_BUFFER || bi->kind == LAGFX_A64_BIND_VERTEX))
                lagfx_a64_reshist("bind", bi->obj->task, bi->obj->ref, bi->obj->gen, (int)bi->obj->format, bi->obj->width, bi->obj->height, "kind=%s stage=%s binding=%u off=%llu range=%llu draw=%u",
                                  kind_name(bi->kind), bi->stage ? "fs" : "vs", bi->binding, (unsigned long long)bi->off, (unsigned long long)bi->range, d->n);
        }
    }
    for (uint32_t k = 0; k < c->nsnaps; k++) {
        csnap_t *s = &c->snaps[k];
        if (s->pass != pi || !s->used || s->done) continue;
        uint64_t off = s->mode == M_BUF ? (s->o->length <= (s->fin ? fin_buf_max() : max_obj()) ? 0 : (s->minoff < s->o->length ? s->minoff & ~15ull : 0)) : 0;
        snap_take(c, s, off);
    }
    for (uint32_t i = 0; !q->fin && i < q->natt; i++) {   /* post: tight copy of every attachment of the pass (never for the final dump) */
        int k = snap_new(c, q->att[i].in.o, M_TEX_TIGHT, pi);
        if (k < 0) continue;
        snap_take(c, &c->snaps[k], 0);
        q->att[i].post = k;
    }
}

/* ---------------------------------------------------------------- writing (fence signalled) ---- */

static void floats(char *dst, size_t cap, const float *v, unsigned n) {
    size_t o = 0;
    for (unsigned i = 0; i < n && o + 20 < cap; i++) o += (size_t)snprintf(dst + o, cap - o, "%s%.9g", i ? "," : "", (double)v[i]);
    if (!n && cap) dst[0] = 0;
}

static uint32_t emit_img(lagfx_a64_cap_t *c, csnap_t *s, const char *use, uint32_t pass_id) {
    if (s->out_id) return s->out_id;
    if (!s->ok) return 0;
    const cobj_t *o = &s->ov;
    C.blob_focus = s->focus, C.blob_named = s->named, C.blob_gap = s->gap;
    uint32_t blob = put_blob(s->s.data, s->s.bytes, s->s.full);
    C.blob_focus = C.blob_named = C.blob_gap = false;
    s->blob_id = blob;
    uint32_t id = ++C.next_img;
    char mt[LAGFX_A64_MAX_MIPS * 48 + 8];
    mt[0] = 0;
    bool mirror = s->mode == M_TEX_MIRROR;
    uint32_t nm = o->mips < o->tex_mip_count ? o->mips : o->tex_mip_count;
    if (mirror) {
        size_t po = 0;
        for (uint32_t l = 0; l < nm && l < LAGFX_A64_MAX_MIPS && po + 48 < sizeof mt; l++)
            po += (size_t)snprintf(mt + po, sizeof mt - po, "%s%llu:%llu:%u:%u:%u", l ? "," : "", (unsigned long long)o->mip[l].off, (unsigned long long)o->mip[l].row, o->mip[l].w, o->mip[l].h, o->mip[l].d);
    }
    bool is3d = o->img_type == VK_IMAGE_TYPE_3D;
    iline("cap_img id=%u task=%u ref=%u gen=%llu vkfmt=%u mtlfmt=%u w=%u h=%u d=%u mips=%u layers=%u bpp=%u layout=%s row=%llu tex_base=%llu tex_stride=%llu block_h=%u miptab=%s blob=%u len=%llu pass=%u use=%s",
          id, s->task, s->ref, (unsigned long long)s->gen, (unsigned)o->format, o->mtl_format, o->width, o->height, mirror || is3d ? o->depth : 1u, mirror ? nm : 1u, mirror ? (is3d ? 1u : o->layers) : 1u, o->bpp,
          mirror ? "mirror" : "tight", (unsigned long long)(mirror && o->tex_mip_count ? o->mip[0].row : (uint64_t)o->width * o->bpp),
          (unsigned long long)(mirror ? o->tex_base : 0), (unsigned long long)(mirror ? o->tex_stride : 0), mirror ? o->tex_block_h : 0u, mirror ? mt : "-", blob, (unsigned long long)s->s.bytes, pass_id, use);
    s->out_id = id;
    return id;
}

static uint32_t emit_buf(lagfx_a64_cap_t *c, csnap_t *s, uint32_t pass_id) {
    if (s->out_id) return s->out_id;
    if (!s->ok) return 0;
    C.blob_focus = s->focus, C.blob_named = s->named, C.blob_gap = s->gap, C.blob_gap_ess = s->gap;   /* a gap pass's buffers are essential data: their own budget */
    uint32_t blob = put_blob(s->s.data, s->s.bytes, s->s.full);
    C.blob_focus = C.blob_named = C.blob_gap = C.blob_gap_ess = false;
    s->blob_id = blob;
    uint32_t id = ++C.next_buf;
    iline("cap_buf id=%u task=%u ref=%u gen=%llu length=%llu off=%llu len=%llu blob=%u pass=%u", id, s->task, s->ref, (unsigned long long)s->gen, (unsigned long long)s->ov.length,
          (unsigned long long)s->s.off, (unsigned long long)s->s.bytes, blob, pass_id);
    s->out_id = id;
    return id;
}

static uint32_t emit_samp(lagfx_a64_cap_t *c, const lagfx_a64_cap_samp_in_t *a) {
    for (uint32_t i = 0; i < c->nsamp; i++)
        if (c->samp[i].ref == a->ref && c->samp[i].gen == a->gen && c->samp[i].lo == a->lod_lo && c->samp[i].hi == a->lod_hi) return c->samp[i].id;
    uint32_t id = ++C.next_samp;
    if (c->nsamp < 64) c->samp[c->nsamp].ref = a->ref, c->samp[c->nsamp].gen = a->gen, c->samp[c->nsamp].lo = a->lod_lo, c->samp[c->nsamp].hi = a->lod_hi, c->samp[c->nsamp].id = id, c->nsamp++;
    const VkSamplerCreateInfo *ci = &a->ci;
    iline("cap_samp id=%u ref=%u gen=%llu min=%u mag=%u mip=%u mip_enabled=%d addr_u=%u addr_v=%u addr_w=%u lod_min=%.9g lod_max=%.9g lod_bias=%.9g aniso=%d compare_enable=%d compare_op=%u border=%u unnorm=%d",
          id, a->ref, (unsigned long long)a->gen, (unsigned)ci->minFilter, (unsigned)ci->magFilter, (unsigned)ci->mipmapMode, a->mip, (unsigned)ci->addressModeU, (unsigned)ci->addressModeV, (unsigned)ci->addressModeW,
          (double)a->lod_lo, (double)a->lod_hi, (double)ci->mipLodBias, ci->anisotropyEnable ? (int)ci->maxAnisotropy : 0, (int)ci->compareEnable, (unsigned)ci->compareOp, (unsigned)ci->borderColor, (int)ci->unnormalizedCoordinates);
    return id;
}

static const char *kind_name(uint32_t k) {
    switch (k) { case LAGFX_A64_BIND_IMAGE: return "image"; case LAGFX_A64_BIND_SAMPLER: return "sampler"; case LAGFX_A64_BIND_BUFFER: return "buffer"; case LAGFX_A64_BIND_VERTEX: return "vertex";
                 case LAGFX_A64_BIND_INPUT: return "input"; case LAGFX_A64_BIND_STORAGE_IMAGE: return "storage_image"; default: return "unknown"; }
}

static pthread_mutex_t G_hdr_mu = PTHREAD_MUTEX_INITIALIZER;   /* the header is written once per run by whoever comes first: the render writer, or the compute dispatch capture (arm64_ccap.c) */
static void header_once(void) {
    pthread_mutex_lock(&G_hdr_mu);
    if (!C.header) {
        C.header = true;
        C.next_blob = C.next_img = C.next_buf = C.next_samp = C.next_pass = 0, C.nblobs = 0;
        iline("cap_header version=%d byte_order=le", LAGFX_CAP_VERSION);
        iline("cap_run id=%s", run_id());
        uint64_t rlo, rhi;
        bool rng = draw_range(&rlo, &rhi);
        iline("cap_window_cfg max_obj=%llu max_total=%llu max_exec=%llu max_draws=%llu draw_range=%s draw_lo=%llu draw_hi=%llu key_reserve=%llu gap_reserve=%llu", (unsigned long long)max_obj(), (unsigned long long)max_total(),
              (unsigned long long)max_exec(), (unsigned long long)max_draws(), rng ? "set" : "none", (unsigned long long)rlo, rng && rhi != UINT64_MAX ? (unsigned long long)rhi : 0ull, (unsigned long long)key_reserve(), (unsigned long long)gap_reserve());
        {
            uint64_t slo, shi, plo, phi;
            bool sw = env_range("LAGFX_ARM64_DUMP_DATA_SWAPS", &slo, &shi), ps = env_range("LAGFX_ARM64_DUMP_DATA_PASSES", &plo, &phi);
            const char *rf = getenv("LAGFX_ARM64_DUMP_DATA_REFS");
            iline("cap_window_sel swaps=%s swap_lo=%llu swap_hi=%llu passes=%s pass_lo=%llu pass_hi=%llu refs=%s (selection = AND with draw_range; swap_hi/pass_hi 0 = open end)",
                  sw ? "set" : "none", (unsigned long long)slo, sw && shi != UINT64_MAX ? (unsigned long long)shi : 0ull, ps ? "set" : "none", (unsigned long long)plo,
                  ps && phi != UINT64_MAX ? (unsigned long long)phi : 0ull, rf && rf[0] ? rf : "none");
        }
    }
    pthread_mutex_unlock(&G_hdr_mu);
}
/* ---- helpers for the compute dispatch capture (arm64_ccap.c): same index.txt, same directory, own blob namespace (ccap_<hash>.bin) and own budget (kept by the caller) ---- */
bool lagfx_a64_capture_sink_ready(void) { return lagfx_a64_dump_dir_fd() >= 0 && lagfx_a64_dump_index_fd() >= 0; }
void lagfx_a64_capture_run_check(void) { if (atomic_exchange(&G_ended, false)) lagfx_a64_capture_reset(); (void)run_id(); }
void lagfx_a64_capture_header(void) { header_once(); }
void lagfx_a64_capture_line(const char *l) { iline("%s", l); }
/* Writes data as <prefix><fnv64 of the bytes>.bin in the dump directory (identical bytes: one file; a same-key file with other bytes gets a _N suffix). 0 = ok, existed says whether it was already there. -1 = write error. */
int lagfx_a64_capture_put_named(const char *prefix, const void *data, uint64_t bytes, char *name, size_t n, uint64_t *hash, bool *existed) {
    if (!data || !bytes) return -1;
    uint64_t h = lagfx_a64_hash64_fast(data, (size_t)bytes);
    if (hash) *hash = h;
    return write_unique(name, n, prefix, h, ".bin", data, bytes, existed) < 0 ? -1 : 0;
}

static void write_all(lagfx_a64_cap_t *c) {
    header_once();
    bool png = getenv("LAGFX_ARM64_DUMP_DATA_PNG") && getenv("LAGFX_ARM64_DUMP_DATA_PNG")[0] == '1';
    for (uint32_t pi = 0; pi < c->npasses; pi++) {
        cpass_t *q = &c->passes[pi];
        if (!q->ndraw) continue;
        q->id = ++C.next_pass;
        if (!C.win) C.win = true, C.start_pass = q->id, C.start_exec = c->exec, C.start_n = UINT32_MAX;
        C.end_pass = q->id, C.end_exec = c->exec;
        if (!t_worker) lagfx_a64_reshist_ctx(c->exec, q->id);   /* a process-global label for the record-side events: only meaningful when the writer runs in the finish hook */
        C.blob_final = q->fin;
        uint32_t nm_buf = 0, nm_buf_ok = 0, nm_vb = 0, nm_vb_ok = 0;   /* named pass: buffer snapshots / vertex-buffer blobs actually written */
        if (q->named) {
            iline("cap_pass_named pass=%u predicted=%u match=%d process_pass=%u", q->id, q->pred_id, q->id == q->pred_id, q->pass_n);
            if (q->id != q->pred_id) CAP_WARN("g7-pass-focus-mismatch: run=%s exec=%u pass=%u predicted=%u (an earlier exec was lost or wrote fewer passes than recorded; the named pass is the one at process pass %u)", run_id(), c->exec, q->id, q->pred_id, q->pass_n);
        }
        iline("cap_pass id=%u seq=%u exec=%u task=%u w=%u h=%u ncolor=%u depth=%d depth_ref=%u depth_vkfmt=%u depth_load=%u depth_clear=%.9g stencil=%d stencil_load=%u stencil_clear=%u",
              q->id, q->seq, c->exec, c->task, q->in.w, q->in.h, q->natt, q->in.depth, q->in.depth_ref, q->in.depth_vkfmt, q->in.depth_load, (double)q->in.depth_clear, q->in.stencil, q->in.stencil_load, q->in.stencil_clear);
        for (uint32_t i = 0; i < q->natt; i++) {
            catt_t *a = &q->att[i];
            const cobj_t *o = &a->ov;
            uint32_t pre = a->pre >= 0 ? emit_img(c, &c->snaps[a->pre], "pre", q->id) : 0;
            uint32_t post = a->post >= 0 ? emit_img(c, &c->snaps[a->post], "post", q->id) : 0;
            focus_stat_emit(c, q, a->in.slot, a->pre >= 0 ? &c->snaps[a->pre] : NULL, "pre", &a->ov);
            focus_stat_emit(c, q, a->in.slot, a->post >= 0 ? &c->snaps[a->post] : NULL, "post", &a->ov);
            char pn[96], cl[160];
            snprintf(pn, sizeof pn, "-");
            if (png && a->post >= 0 && c->snaps[a->post].ok) { char t[96]; if (write_png(o->format, o->width, o->height, c->snaps[a->post].s.data, c->snaps[a->post].s.bytes, t, sizeof t)) snprintf(pn, sizeof pn, "%s", t); }
            floats(cl, sizeof cl, a->in.clear, 4);
            iline("cap_att pass=%u slot=%u ref=%u gen=%llu vkfmt=%u mtlfmt=%u w=%u h=%u bpp=%u load=%u clear=%s pre=%u post=%u post_png=%s", q->id, a->in.slot, o->ref, (unsigned long long)o->gen, (unsigned)o->format,
                  o->mtl_format, o->width, o->height, o->bpp, a->in.load, cl, pre, post, pn);
        }
        for (uint32_t di = q->first_draw; di < c->ndraws; di++) {
            cdraw_t *d = &c->draws[di];
            if (d->pass != pi) continue;
            if (!q->fin) C.written_draws++;
            if (d->n < C.start_n) C.start_n = d->n;
            if (d->n > C.end_n) C.end_n = d->n;
            const lagfx_a64_cap_draw_in_t *in = &d->in;
            uint32_t vb = d->vb_snap >= 0 ? emit_buf(c, &c->snaps[d->vb_snap], q->id) : 0, ib = d->ib_snap >= 0 ? emit_buf(c, &c->snaps[d->ib_snap], q->id) : 0;
            uint32_t bid[LAGFX_A64_MAX_BINDINGS], sid[LAGFX_A64_MAX_BINDINGS];
            for (uint32_t b = 0; b < in->nbind; b++) {
                bid[b] = sid[b] = 0;
                if (d->bind_snap[b] >= 0) { csnap_t *s = &c->snaps[d->bind_snap[b]]; bid[b] = s->mode == M_BUF ? emit_buf(c, s, q->id) : emit_img(c, s, "tex", q->id); }
                if (in->binds[b].has_samp) sid[b] = emit_samp(c, &in->binds[b].samp);
            }
            C.blob_named = q->named; C.blob_gap = q->gap; C.blob_gap_ess = q->gap;   /* SPIR-V: essential data */
            uint32_t vs = d->vs_spv >= 0 ? put_blob(c->spv[d->vs_spv].w, c->spv[d->vs_spv].bytes, c->spv[d->vs_spv].bytes) : 0;
            uint32_t fs = d->fs_spv >= 0 ? put_blob(c->spv[d->fs_spv].w, c->spv[d->fs_spv].bytes, c->spv[d->fs_spv].bytes) : 0;
            C.blob_named = C.blob_gap = C.blob_gap_ess = false;
            uint32_t fsrun_blob = 0;
            if (d->fsrun_spv >= 0) { C.blob_xspv = true; fsrun_blob = put_blob(c->spv[d->fsrun_spv].w, c->spv[d->fsrun_spv].bytes, c->spv[d->fsrun_spv].bytes); C.blob_xspv = false; }
            char fsr[120];
            if (in->fs_run_src[0]) snprintf(fsr, sizeof fsr, "%016llx:%llu:%s", (unsigned long long)in->fs_run_id, (unsigned long long)in->fs_run_bytes, in->fs_run_src); else snprintf(fsr, sizeof fsr, "-");
            if (q->named) {
                if (d->vb_snap >= 0) { nm_vb++; if (c->snaps[d->vb_snap].blob_id) nm_vb_ok++; }
                for (uint32_t b = 0; b < in->nbind; b++) if ((in->binds[b].kind == LAGFX_A64_BIND_BUFFER || in->binds[b].kind == LAGFX_A64_BIND_VERTEX) && d->bind_snap[b] >= 0) { nm_buf++; if (c->snaps[d->bind_snap[b]].blob_id) nm_buf_ok++; }
            }
            char vi[160], vc[40], at[160], vp[200], bias[100], cf[80], bcs[100];
            size_t o1 = 0, o2 = 0;
            vi[0] = at[0] = vc[0] = 0;
            { size_t o3 = 0; for (uint32_t i = 0; i < in->n_vtx_in && i < 8u; i++) o3 += (size_t)snprintf(vc + o3, sizeof vc - o3, "%s%u", i ? "," : "", in->vtx_in_class[i]); }
            for (uint32_t i = 0; i < in->n_vtx_in; i++) o1 += (size_t)snprintf(vi + o1, sizeof vi - o1, "%s%u:%u", i ? "," : "", in->vtx_in_loc[i], in->vtx_in_comp[i]);
            for (uint32_t i = 0; i < in->n_attr; i++) o2 += (size_t)snprintf(at + o2, sizeof at - o2, "%s%u:%u", i ? "," : "", in->attr_fmt[i], in->attr_off[i]);
            char vns[16] = "", vst[200] = "", vas[100] = ""; const char *vns_k = "", *vst_k = "";
            if (in->n_stream >= 2u) {   /* several vertex streams: the count, every stream's layout (stream 0 first), and the buffer slot of each decoded attribute (the buffers of streams 1.. are the cap_bind kind=vertex lines) */
                snprintf(vns, sizeof vns, "%u", in->n_stream), vns_k = " vtx_nstream=";
                size_t o4 = 0; for (uint32_t i = 0; i < in->n_stream && i < 4u; i++) o4 += (size_t)snprintf(vst + o4, sizeof vst - o4, "%s%u:%u:%u:%u", i ? "," : "", in->stream[i].slot, in->stream[i].stride, in->stream[i].step_func, in->stream[i].step_rate);
                vst_k = " vtx_stream=";
                size_t o5 = 0; snprintf(vas, sizeof vas, " vtx_attr_slot="); o5 = strlen(vas); for (uint32_t i = 0; i < in->n_attr && i < 8u; i++) o5 += (size_t)snprintf(vas + o5, sizeof vas - o5, "%s%u", i ? "," : "", in->attr_slot[i]);
            }
            floats(vp, sizeof vp, in->vp, 6), floats(bias, sizeof bias, in->bias, 3), floats(bcs, sizeof bcs, in->blend_color, 4);
            snprintf(cf, sizeof cf, "%u,%u,%u,%u", in->color_fmts[0], in->color_fmts[1], in->color_fmts[2], in->color_fmts[3]);
            iline("cap_draw n=%u seq=%u skip=%s pass=%u task=%u tag=%u prim=%u indexed=%u count=%llu instances=%llu first_vertex=%llu base_vertex=%lld base_instance=%llu index_start=%u index_type=%u index_off=%llu index_buf=%u "
                  "pipe_ref=%u pipe_gen=%llu pipe_hash=%016llx vs_spv=%u fs_spv=%u vtx_buf_slot=%u vtx_buf=%u vtx_off=%llu vtx_stride=%u vtx_in=%s vtx_cls=%s vtx_fmt=%016llx,%u vtx_attrs=%s vp=%s sc=%u,%u,%u,%u cull=%u winding=%u bias=%s "
                  "blend_set=%u blend=%u blend_rgb=%u,%u,%u blend_a=%u,%u,%u write_mask=%u ncolor_fmts=%u color_fmts=%s depth_test=%u depth_write=%u depth_cmp=%u stencil_test=%u sref=%u,%u nbind=%u blend_const=%s stencil_f=%u,%u,%u,%u,%u,%u stencil_b=%u,%u,%u,%u,%u,%u vtx_step=%u,%u%s%s%s%s%s fs_run=%s fs_run_spv=%u",
                  d->n, d->seq, d->skip, q->id, c->task, in->tag, in->prim, in->indexed, (unsigned long long)in->count, (unsigned long long)in->instances, (unsigned long long)in->first_vertex, (long long)in->base_vertex,
                  (unsigned long long)in->base_instance, in->index_start, in->index_type, (unsigned long long)in->index_off, ib, in->pipe_ref, (unsigned long long)in->pipe_gen, (unsigned long long)in->pipe_hash, vs, fs,
                  in->vtx_slot, vb, (unsigned long long)in->vb_off, in->vtx_stride, vi, vc, (unsigned long long)in->vtx_fmt_mask, in->vtx_fmt_valid, at, vp, in->sc[0], in->sc[1], in->sc[2], in->sc[3], in->cull, in->winding, bias, in->blend_set, in->blend, in->blend_rgb[0], in->blend_rgb[1],
                  in->blend_rgb[2], in->blend_a[0], in->blend_a[1], in->blend_a[2], in->write_mask, in->ncolor_fmts, cf, in->depth_test, in->depth_write, in->depth_cmp, in->stencil_test, in->sref[0], in->sref[1], in->nbind, bcs, in->stencil_f[0], in->stencil_f[1], in->stencil_f[2], in->stencil_f[3], in->stencil_f[4], in->stencil_f[5], in->stencil_b[0], in->stencil_b[1], in->stencil_b[2], in->stencil_b[3], in->stencil_b[4], in->stencil_b[5],
                  in->vtx_step_func, in->vtx_step_rate, vns_k, vns, vst_k, vst, vas, fsr, fsrun_blob);
            if (q->named || q->focus || q->fin)   /* coordinates, one line per draw of a focus / named / composite pass: guest (Metal) values, what Vulkan got, the target; mono_ms = CLOCK_MONOTONIC ms */
                iline("cap_draw_coord draw=%u pass=%u process_pass=%u exec=%u rt=%ux%u mono_ms=%llu swap_events=%llu guest_vp_set=%u guest_vp=%.9g,%.9g,%.9g,%.9g guest_sc_set=%u guest_sc=%u,%u,%u,%u vk_status=%u vk_vp=%.9g,%.9g,%.9g,%.9g,%.9g,%.9g vk_sc=%d,%d,%d,%d",
                      d->n, q->id, q->pass_n, c->exec, in->rt_w, in->rt_h, (unsigned long long)d->mono_ms, (unsigned long long)in->swap_events, in->mvp_set, (double)in->vp[0], (double)in->vp[1], (double)in->vp[2], (double)in->vp[3],
                      in->msc_set, in->sc[0], in->sc[1], in->sc[2], in->sc[3], in->vk_status, (double)in->vk_vp[0], (double)in->vk_vp[1], (double)in->vk_vp[2], (double)in->vk_vp[3], (double)in->vk_vp[4], (double)in->vk_vp[5],
                      in->vk_sc[0], in->vk_sc[1], in->vk_sc[2], in->vk_sc[3]);
            if (d->comp) {   /* composite pass draw: what it samples of the recorded dependency targets (mono_ms = CLOCK_MONOTONIC ms at record time, NOT Unix time) */
                iline("cap_draw_dep draw=%u pass=%u mono_ms=%llu sampled_textures=%u dependency_hits=%u", d->n, q->id, (unsigned long long)d->mono_ms, d->ntex, d->ndephit);
                for (uint32_t k = 0; k < d->ndephit; k++)
                    iline("cap_draw_dep_hit draw=%u binding=%u ref=%u gen=%llu producer_process_pass=%u producer_size=%ux%u generation_matches_producer=%d", d->n, d->dh[k].binding, d->dh[k].ref,
                          (unsigned long long)d->dh[k].gen, d->dh[k].prod_pass_n, d->dh[k].w, d->dh[k].h, d->dh[k].gen_ok ? 1 : 0);
            }
            for (uint32_t b = 0; b < in->nbind; b++) {
                const lagfx_a64_cap_bind_in_t *bi = &in->binds[b];
                bool buf = bi->kind == LAGFX_A64_BIND_BUFFER || bi->kind == LAGFX_A64_BIND_VERTEX;
                iline("cap_bind draw=%u binding=%u kind=%s stage=%s idx=%u writable=%u buf=%u off=%llu range=%llu img=%u samp=%u", d->n, bi->binding, kind_name(bi->kind), bi->stage ? "fs" : "vs", bi->idx, bi->writable,
                      buf ? bid[b] : 0, (unsigned long long)bi->off, (unsigned long long)bi->range, bi->kind == LAGFX_A64_BIND_IMAGE ? bid[b] : 0, sid[b]);
            }
        }
        C.blob_final = false;
        if (q->named) {   /* proof, per named pass, of what its own budget bought (blob ids are the index.txt cap_blob ids; 0 = not written) */
            for (uint32_t i = 0; i < q->natt; i++) {
                const catt_t *a = &q->att[i];
                CAP_WARN("g7-pass-focus: run=%s exec=%u pass=%u predicted=%u process_pass=%u draws=%u att_slot=%u ref=%u gen=%llu vkfmt=%u %ux%u pre_blob=%u post_blob=%u vtx_buf_blobs=%u/%u buffer_bind_blobs=%u/%u named_bytes=%llu named_draws=%u",
                           run_id(), c->exec, q->id, q->pred_id, q->pass_n, q->ndraw, a->in.slot, a->ov.ref, (unsigned long long)a->ov.gen, (unsigned)a->ov.format, a->ov.width, a->ov.height,
                           a->pre >= 0 ? c->snaps[a->pre].blob_id : 0u, a->post >= 0 ? c->snaps[a->post].blob_id : 0u, nm_vb_ok, nm_vb, nm_buf_ok, nm_buf, (unsigned long long)C.named_bytes, C.named_recorded);
            }
        }
    }
}

static uint64_t mono_ms_now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u; }
bool lagfx_a64_cap_coord_lite_on(void) {
    static atomic_int on = -1;
    int v = atomic_load_explicit(&on, memory_order_relaxed);
    if (v < 0) { const char *e = getenv("LAGFX_ARM64_DUMP_COORD"); v = !(e && e[0] == '0' && !e[1]); atomic_store_explicit(&on, v, memory_order_relaxed); }
    return v != 0;
}
void lagfx_a64_cap_coord_lite(lagfx_a64_cap_t *c, const lagfx_a64_cap_lite_in_t *d) {
    if (!c || !d || !lagfx_a64_cap_coord_lite_on()) return;
    const uint64_t t = mono_ms_now(), max = env_u64("LAGFX_ARM64_DUMP_COORD_MAX", 8000);
    pthread_mutex_lock(&L_mu);
    L.seen++;
    lrec_t *q = L.n ? &L.a[L.n - 1u] : NULL;
    if (q && !memcmp(&q->g, d, sizeof *d)) { q->rep++; q->mono1 = t; L.merged++; }
    else if (L.n >= max) { if (!L.dropped) L.first_drop_ms = t, L.first_drop_seq = L.seen; L.dropped++; }
    else {
        if (L.n == L.cap) { uint32_t nc = L.cap ? L.cap * 2u : 256u; void *tmp = realloc(L.a, nc * sizeof *L.a); if (!tmp) { L.dropped++; pthread_mutex_unlock(&L_mu); return; } L.a = tmp, L.cap = nc; }
        q = &L.a[L.n++];
        memset(q, 0, sizeof *q);
        q->mono0 = q->mono1 = t, q->seq0 = L.seen, q->exec = c->exec, q->rep = 1, q->g = *d;
    }
    pthread_mutex_unlock(&L_mu);
}
/* writes the records that are complete (all but the newest, which may still grow) and the running totals; the last cap_coord_lite_summary line is the final one. At the end of a run the newest record is written by emit_lite(true). */
static void emit_lite(bool all) {
    pthread_mutex_lock(&L_mu);
    uint32_t n = L.n > 0 && !all ? L.n - 1u : L.n, from = L.written;
    lrec_t *snap = n > from ? malloc((size_t)(n - from) * sizeof *snap) : NULL;
    if (snap) { memcpy(snap, L.a + from, (size_t)(n - from) * sizeof *snap); L.written = n; }
    const uint64_t seen = L.seen, merged = L.merged, dropped = L.dropped, fdm = L.first_drop_ms, fds = L.first_drop_seq; const uint32_t total = L.n; const bool changed = seen != L.wr_seen || snap;
    L.wr_seen = seen;
    pthread_mutex_unlock(&L_mu);
    for (uint32_t i = 0; snap && i < n - from; i++) {
        const lrec_t *r = &snap[i]; const lagfx_a64_cap_lite_in_t *g = &r->g;
        iline("cap_coord_lite seq=%llu repeat=%u exec=%u swap_events=%llu pass=%llu rt_ref=%u pipe=%u mono_ms=%llu..%llu rt=%ux%u guest_vp_set=%u guest_vp=%.9g,%.9g,%.9g,%.9g guest_sc_set=%u guest_sc=%u,%u,%u,%u vk_status=%u vk_vp=%.9g,%.9g,%.9g,%.9g vk_sc=%d,%d,%d,%d",
              (unsigned long long)r->seq0, r->rep, r->exec, (unsigned long long)g->swap_events, (unsigned long long)g->pass_n, g->rt_ref, g->pipe_ref, (unsigned long long)r->mono0, (unsigned long long)r->mono1, g->rt_w, g->rt_h, g->mvp_set, g->vp[0], g->vp[1], g->vp[2], g->vp[3],
              g->msc_set, g->sc[0], g->sc[1], g->sc[2], g->sc[3], g->vk_status, g->vk_vp[0], g->vk_vp[1], g->vk_vp[2], g->vk_vp[3], g->vk_sc[0], g->vk_sc[1], g->vk_sc[2], g->vk_sc[3]);
    }
    free(snap);
    if (changed) iline("cap_coord_lite_summary draws_seen=%llu records=%u merged_into_previous=%llu dropped_after_max=%llu first_dropped_mono_ms=%llu first_dropped_seq=%llu max=%llu (mono_ms is CLOCK_MONOTONIC ms like cap_draw_coord; the newest record is written with the next exec or at the end of the run)", (unsigned long long)seen, total, (unsigned long long)merged, (unsigned long long)dropped, (unsigned long long)fdm, (unsigned long long)fds, (unsigned long long)env_u64("LAGFX_ARM64_DUMP_COORD_MAX", 8000));
}

/* " final[...]" counters of LAGFX_ARM64_DUMP_FINAL (empty when the switch is unset). A swap that arrives after the last written exec is only visible here at the end of the run (cap_end / g7-capture-end). */
static void fin_suffix(char *b, size_t n) {
    b[0] = 0;
    if (final_on()) snprintf(b, n, " final[ring_hits=%u no_match=%u budget_drop=%u trunc=%u written=%u older_draws_dropped=%u passes_seen=%u swaps=%llu]", C.fin_ring_hits, C.fin_no_match + (F.pend ? 1u : 0u), C.fin_budget_drop, C.fin_trunc, C.fin_written, C.fin_old_draws, C.fin_passes_seen, (unsigned long long)C.fin_swaps);
}
/* cumulative window summary after every written exec: the last `cap_window` line of index.txt is the final one */
static void emit_window(lagfx_a64_cap_t *c) {
    emit_lite(false);   /* before the window check: the coordinate records exist even when no data window did */
    if (!C.win) return;
    LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_INDEX);   /* the cap_window line + log line (their log part is charged to LOG) */
    const uint64_t sk_cap = atomic_load(&G_tot_skipped_cap), sk_fail = atomic_load(&G_tot_failed);
    const char *why = stop_names[C.stop];
    uint32_t dropped = C.drop_total + C.drop_exec + C.drop_obj;
    iline("cap_window capture_start_draw=%u capture_start_pass=%u capture_end_draw=%u capture_end_pass=%u capture_start_exec=%u capture_end_exec=%u capture_bytes=%llu capture_stop_reason=%s capture_stop_scope=%s run_id=%s "
          "execs_begun=%u execs_done=%u execs_failed=%u execs_in_flight=%u execs_dropped=%u last_begin_exec=%u draws_recorded=%u draws_written=%u draws_lost=%u "
          "dropped_blobs=%u dropped_total=%u dropped_exec=%u dropped_obj=%u skipped_resources=%llu failed_resources=%llu key_reserve_blobs=%u key_reserve_bytes=%llu",
          C.start_n, C.start_pass, C.end_n, C.end_pass, C.start_exec, C.end_exec, (unsigned long long)C.total, why, stop_scope(C.stop), run_id(),
          C.exec_begun, C.exec_done, C.exec_failed, C.exec_begun - C.exec_done - C.exec_failed - C.exec_dropped, C.exec_dropped, C.last_begin_exec, C.recorded, C.written_draws, C.recorded - C.written_draws,
          dropped, C.drop_total, C.drop_exec, C.drop_obj,
          (unsigned long long)sk_cap, (unsigned long long)sk_fail, (unsigned)C.key_blobs, (unsigned long long)C.key_bytes);
    iline("cap_composite passes_selected=%u dropped_no_dependency=%u dropped_budget=%u dependency_targets_seen=%u draws_sampling_dependency=%u draws_not_sampling_dependency=%u (composite = target LAGFX_ARM64_DUMP_COMPOSITE after a dependency-size target; dropped_no_dependency = a composite-size pass came before any dependency target; dropped_budget = pass cap or named draw budget)",
          C.comp_passes, C.comp_drop_nodep, C.comp_drop_budget, C.comp_deps_seen, C.comp_draws_dephit, C.comp_draws_nodephit);
    CAP_LOG("g7-capture-composite: run_id=%s selected=%u dropped_no_dependency=%u dropped_budget=%u dependency_targets_seen=%u", run_id(), C.comp_passes, C.comp_drop_nodep, C.comp_drop_budget, C.comp_deps_seen);
    CAP_LOG("g7-capture-gap-reserve: run_id=%s reserve_bytes=%llu used_bytes=%llu essential_reserve_bytes=%llu essential_used_bytes=%llu passes_taken=%u draws_taken=%u blobs_dropped_over_reserve=%u essential_blobs_dropped=%u (post-gap passes; carved out of max_total=%llu; LAGFX_GAPCAP_RESERVE=0 turns it off)", run_id(), (unsigned long long)gap_reserve(), (unsigned long long)C.gap_bytes, (unsigned long long)gap_ess_reserve(), (unsigned long long)C.gap_ess_bytes, C.gap_passes, (unsigned)C.gap_recorded, C.gap_drop, C.gap_ess_drop, (unsigned long long)max_total());
    if (xspv_on()) iline("cap_xspv enabled=1 bytes=%llu max=%llu dropped=%u", (unsigned long long)C.xspv_bytes, (unsigned long long)xspv_max(), C.xspv_drop);   /* executed fragment SPIR-V blobs (fs_run_spv=): their own budget, cumulative, last line wins */
    uint64_t rlo, rhi;
    bool rng = draw_range(&rlo, &rhi);
    char finsfx[160]; fin_suffix(finsfx, sizeof finsfx);
    CAP_LOG("g7-capture-window: run_id=%s scope=%s execs[begun=%u done=%u failed=%u in_flight=%u dropped=%u last_begin=%u] draws[recorded=%u written=%u lost=%u] start_draw=%u start_pass=%u end_draw=%u end_pass=%u start_exec=%u end_exec=%u bytes=%llu stop_reason=%s dropped_blobs=%u (total=%u exec=%u obj=%u) skipped_resources=%llu failed_resources=%llu "
              "limits: max_obj=%llu max_total=%llu max_exec=%llu max_draws=%llu draw_range=%s%llu-%llu%s",
              run_id(), stop_scope(C.stop), C.exec_begun, C.exec_done, C.exec_failed, C.exec_begun - C.exec_done - C.exec_failed - C.exec_dropped, C.exec_dropped, C.last_begin_exec, C.recorded, C.written_draws, C.recorded - C.written_draws,
              C.start_n, C.start_pass, C.end_n, C.end_pass, C.start_exec, C.end_exec, (unsigned long long)C.total, why, dropped, C.drop_total, C.drop_exec, C.drop_obj,
              (unsigned long long)sk_cap, (unsigned long long)sk_fail, (unsigned long long)max_obj(), (unsigned long long)max_total(), (unsigned long long)max_exec(),
              (unsigned long long)max_draws(), rng ? "" : "none:", (unsigned long long)rlo, (unsigned long long)(rhi == UINT64_MAX ? 0 : rhi), finsfx);
}

/* ---------------------------------------------------------------- hand-off (freeze) + finish hook ---- */

static void cobj_from(cobj_t *d, const lagfx_a64_obj_t *o) {
    memset(d, 0, sizeof *d);
    d->ref = o->ref, d->gen = o->gen, d->format = o->format, d->img_type = o->img_type, d->mtl_format = o->mtl_format, d->width = o->width, d->height = o->height, d->depth = o->depth;
    d->mips = o->mips, d->layers = o->layers, d->bpp = o->bpp, d->length = o->length, d->tex_base = o->tex_base, d->tex_stride = o->tex_stride, d->tex_block_h = o->tex_block_h, d->tex_mip_count = o->tex_mip_count;
    for (uint32_t l = 0; l < LAGFX_A64_MAX_MIPS; l++) d->mip[l].off = o->mip[l].off, d->mip[l].row = o->mip[l].row, d->mip[l].w = o->mip[l].w, d->mip[l].h = o->mip[l].h, d->mip[l].d = o->mip[l].d;
}

/* Which snapshots does the writer actually read? (An orphan pre snapshot that no pass / draw refers to is never written: it is not copied.) */
static bool *snap_refs(const lagfx_a64_cap_t *c) {
    bool *r = calloc(c->nsnaps ? c->nsnaps : 1u, sizeof *r);
    if (!r) return NULL;
    for (uint32_t pi = 0; pi < c->npasses; pi++) {
        const cpass_t *q = &c->passes[pi];
        if (!q->ndraw) continue;
        for (uint32_t i = 0; i < q->natt; i++) { if (q->att[i].pre >= 0) r[q->att[i].pre] = true; if (q->att[i].post >= 0) r[q->att[i].post] = true; }
    }
    for (uint32_t di = 0; di < c->ndraws; di++) {
        const cdraw_t *d = &c->draws[di];
        if (d->vb_snap >= 0) r[d->vb_snap] = true;
        if (d->ib_snap >= 0) r[d->ib_snap] = true;
        for (uint32_t b = 0; b < d->in.nbind; b++) if (d->bind_snap[b] >= 0) r[d->bind_snap[b]] = true;
    }
    return r;
}

/* Payload bytes the job holds once frozen (admission input): the copied snapshot data + SPIR-V + the record arrays. */
static uint64_t job_bytes(const lagfx_a64_cap_t *c, const bool *refs) {
    uint64_t b = sizeof *c + (uint64_t)c->nsnaps * sizeof *c->snaps + (uint64_t)c->npasses * sizeof *c->passes + (uint64_t)c->ndraws * sizeof *c->draws;
    for (uint32_t i = 0; i < c->nsnaps; i++) if (refs[i] && c->snaps[i].ok) b += c->snaps[i].s.bytes;
    for (uint32_t i = 0; i < c->nspv; i++) b += c->spv[i].bytes;
    return b;
}

/* Turns the capture into something that owns everything the writer needs: object fields by value; with copy_data also the snapshot bytes (malloc'd, the staging buffers belong to the exec
 * and are freed right after the hook). Every executor pointer is cleared. false = allocation failed (nothing usable left: the caller drops the capture). */
static bool freeze(lagfx_a64_cap_t *c, bool copy_data, const bool *refs) {
    LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_COPY);
    bool ok = true;
    for (uint32_t i = 0; i < c->nsnaps; i++) {
        csnap_t *s = &c->snaps[i];
        if (s->o) cobj_from(&s->ov, s->o);
        s->o = NULL;
        if (!copy_data) continue;
        if (!refs[i] || !s->ok || !s->s.data || !s->s.bytes) {
            if (!refs[i] && s->ok && s->s.bytes) { lagfx_capq_add(LAGFX_CAPQ_ORPHAN_SKIPPED, 1); lagfx_capq_add(LAGFX_CAPQ_ORPHAN_BYTES, s->s.bytes); }   /* nothing in the index refers to it: not copied, not counted against the budget */
            s->s.data = NULL; if (!refs[i]) s->ok = false; continue;
        }
        uint8_t *cp = malloc((size_t)s->s.bytes);
        if (!cp) { ok = false; s->s.data = NULL; s->ok = false; continue; }
        memcpy(cp, s->s.data, (size_t)s->s.bytes);
        if (atomic_load_explicit(&G_poison, memory_order_relaxed)) memset((void *)s->s.data, 0xDD, (size_t)s->s.bytes);   /* test seam: anything still reading the original sees garbage */
        lagfx_capsub_bytes(LAGFX_CAPSUB_COPY, s->s.bytes);
        lagfx_capq_add(LAGFX_CAPQ_COPIED, s->s.bytes);
        s->s.data = cp, s->own = true;
    }
    for (uint32_t pi = 0; pi < c->npasses; pi++) {
        cpass_t *q = &c->passes[pi];
        for (uint32_t i = 0; i < q->natt; i++) { if (q->att[i].in.o) cobj_from(&q->att[i].ov, q->att[i].in.o); q->att[i].in.o = NULL; }
    }
    for (uint32_t di = 0; di < c->ndraws; di++) {
        cdraw_t *d = &c->draws[di];
        d->in.vb = d->in.ib = NULL, d->in.vs = d->in.fs = NULL;
        for (uint32_t b = 0; b < LAGFX_A64_MAX_BINDINGS; b++) d->in.binds[b].obj = NULL;
    }
    c->x = NULL;   /* the exec dies right after the hook */
    return ok;
}


/* ---------------------------------------------------------------- LAGFX_ARM64_DUMP_FINAL: ring + swap ---- */
/* One ring entry = a private mini capture (one pass, its newest D draws, the size-capped buffer snapshots, SPIR-V), written with the ordinary writer when a swap names its mapping.
 * F_mu protects the ring, the pending swap, C and the index (the writer thread and the swap caller both write through write_all). */
static void final_reset(void) {
    pthread_mutex_lock(&F_mu);
    for (uint32_t i = 0; i < F.n; i++) cap_free(F.e[i].m);
    memset(&F, 0, sizeof F);
    pthread_mutex_unlock(&F_mu);
}
static void fin_write(fin_ent_t *e, uint64_t swap_no) {   /* F_mu held */
    lagfx_a64_cap_t *m = e->m;
    const uint32_t bd0 = C.fin_budget_drop;
    write_all(m);
    uint32_t trunc = 0; uint64_t bytes = 0;
    for (uint32_t i = 0; i < m->nsnaps; i++) if (m->snaps[i].ok) { bytes += m->snaps[i].s.bytes; if (m->snaps[i].s.bytes < m->snaps[i].s.full) trunc++; }
    C.fin_trunc += trunc; C.fin_written++;
    iline("cap_final swap=%llu mapping=%llu pass=%u process_pass=%u exec=%u draws=%u bytes=%llu trunc=%u budget_drop=%u (draws = the newest of the pass; bytes = buffer bytes captured; trunc = binds cut by LAGFX_ARM64_DUMP_FINAL_BUF_MAX)",
          (unsigned long long)swap_no, (unsigned long long)e->map, m->passes[0].id, e->pass_n, e->exec, m->passes[0].ndraw, (unsigned long long)bytes, trunc, C.fin_budget_drop - bd0);
    emit_window(m);
    cap_free(m); e->m = NULL;
}
/* Called with the exec's capture before it is written: moves every final-candidate pass into the ring (deep copies; nothing refers to the exec) and hides it from write_all. */
static void fin_extract(lagfx_a64_cap_t *c) {
    for (uint32_t pi = 0; pi < c->npasses; pi++) {
        cpass_t *q = &c->passes[pi];
        if (!q->fin || !q->ndraw) continue;
        lagfx_a64_cap_t *m = calloc(1, sizeof *m);
        int *smap = calloc(c->nsnaps ? c->nsnaps : 1u, sizeof *smap), *vmap = calloc(c->nspv ? c->nspv : 1u, sizeof *vmap);
        if (!m || !smap || !vmap) { free(m); free(smap); free(vmap); q->ndraw = 0; continue; }
        for (uint32_t i = 0; i < c->nsnaps; i++) smap[i] = -1;
        for (uint32_t i = 0; i < c->nspv; i++) vmap[i] = -1;
        m->exec = c->exec, m->task = c->task;
        m->passes = calloc(1, sizeof *m->passes); m->draws = calloc(q->ndraw, sizeof *m->draws);
        if (!m->passes || !m->draws) { cap_free(m); free(smap); free(vmap); q->ndraw = 0; continue; }
        m->npasses = m->cappasses = 1; m->passes[0] = *q; m->passes[0].first_draw = 0; m->passes[0].ndraw = 0;
        uint64_t bytes = 0;
        for (uint32_t di = q->first_draw; di < c->ndraws; di++) {
            const cdraw_t *d = &c->draws[di];
            if (d->pass != pi) continue;
            cdraw_t *nd = &m->draws[m->ndraws++];
            *nd = *d; nd->pass = 0;
            int *refs[2 + LAGFX_A64_MAX_BINDINGS] = { &nd->vb_snap, &nd->ib_snap };
            for (uint32_t b = 0; b < LAGFX_A64_MAX_BINDINGS; b++) refs[2 + b] = &nd->bind_snap[b];
            for (uint32_t k = 0; k < 2u + LAGFX_A64_MAX_BINDINGS; k++) {
                int o = *refs[k];
                if (o < 0) continue;
                if (smap[o] < 0) {
                    if (m->nsnaps == m->capsnaps) { uint32_t nc = m->capsnaps ? m->capsnaps * 2u : 8u; void *t = realloc(m->snaps, nc * sizeof *m->snaps); if (!t) { *refs[k] = -1; continue; } m->snaps = t, m->capsnaps = nc; }
                    csnap_t *ns = &m->snaps[m->nsnaps]; *ns = c->snaps[o]; ns->o = NULL; ns->own = false;
                    if (ns->ok && ns->s.data && ns->s.bytes) { uint8_t *cp = malloc((size_t)ns->s.bytes); if (cp) { memcpy(cp, ns->s.data, (size_t)ns->s.bytes); ns->s.data = cp, ns->own = true, bytes += ns->s.bytes; } else ns->ok = false; }
                    else ns->ok = false, ns->s.data = NULL;
                    smap[o] = (int)m->nsnaps++;
                }
                *refs[k] = smap[o];
            }
            int *sp[2] = { &nd->vs_spv, &nd->fs_spv };
            for (int k = 0; k < 2; k++) {
                int o = *sp[k];
                if (o < 0) continue;
                if (vmap[o] < 0) {
                    if (m->nspv == m->capspv) { uint32_t nc = m->capspv ? m->capspv * 2u : 4u; void *t = realloc(m->spv, nc * sizeof *m->spv); if (!t) { *sp[k] = -1; continue; } m->spv = t, m->capspv = nc; }
                    uint32_t *cp = malloc(c->spv[o].bytes);
                    if (!cp) { *sp[k] = -1; continue; }
                    memcpy(cp, c->spv[o].w, c->spv[o].bytes);
                    m->spv[m->nspv] = (cspv_t){ c->spv[o].hash, cp, c->spv[o].bytes }; vmap[o] = (int)m->nspv++; bytes += c->spv[o].bytes;
                }
                *sp[k] = vmap[o];
            }
            m->passes[0].ndraw++;
        }
        free(smap); free(vmap);
        q->ndraw = 0;   /* the ordinary writer skips it */
        m->ndraws = m->passes[0].ndraw;
        fin_ent_t ne = { m, q->fin_map, bytes, q->pass_n, c->exec, m->ndraws };
        if (F.n >= fin_ring_n()) { if (!F.n) { cap_free(m); continue; } cap_free(F.e[0].m); memmove(&F.e[0], &F.e[1], (F.n - 1u) * sizeof F.e[0]); F.n--; }   /* the oldest entry goes */
        F.e[F.n++] = ne;
        if (F.pend && F.pend_map == ne.map) {   /* the swap came before this exec was written: it names this entry now */
            F.pend = false; C.fin_ring_hits++;
            if (C.fin_written < fin_swaps_max()) fin_write(&F.e[F.n - 1u], F.pend_swap);
            cap_free(F.e[F.n - 1u].m); F.n--;
        }
    }
}
/* A display swap (op 0x08) named `mapping_id`: writes the newest ring entry of that mapping (older entries of the same mapping are superseded and dropped). No match: counted, and the swap stays pending
 * for an exec that is written later. Counted from the first swap at or after LAGFX_ARM64_DUMP_FINAL_FROM, at most LAGFX_ARM64_DUMP_FINAL_SWAPS written. true = something was written. */
bool lagfx_a64_cap_final_swap(lagfx_protocol_t *p, uint64_t mapping_id) {
    (void)p;
    if (!final_on()) return false;
    bool wrote = false;
    pthread_mutex_lock(&F_mu);
    const uint64_t sn = ++C.fin_swaps;
    if (sn - 1u >= fin_from() && C.fin_written < fin_swaps_max()) {
        int hit = -1;
        for (uint32_t i = 0; i < F.n; i++) if (F.e[i].map == mapping_id) hit = (int)i;
        if (hit >= 0) {
            C.fin_ring_hits++;
            fin_write(&F.e[hit], sn); wrote = true;
            uint32_t k = 0;
            for (uint32_t i = 0; i < F.n; i++) {
                if ((int)i == hit || F.e[i].map == mapping_id) { cap_free(F.e[i].m); continue; }   /* the written one and its superseded older twins */
                F.e[k++] = F.e[i];
            }
            F.n = k;
        } else {
            if (F.pend) C.fin_no_match++;   /* the previous pending swap never found an entry */
            F.pend = true, F.pend_map = mapping_id, F.pend_swap = sn;
        }
    }
    pthread_mutex_unlock(&F_mu);
    return wrote;
}

static void write_job(lagfx_a64_cap_t *c) {   /* the writing proper: the same code in both modes */
    pthread_mutex_lock(&F_mu);
    if (c->lost) {
        iline("cap_exec_lost exec=%u task=%u draws_lost=%u (exec finished not-done: its recorded draws are not in this index but used the draw quota)", c->exec, c->task, c->ndraws);
        pthread_mutex_unlock(&F_mu);
        return;
    }
    C.exec_done++;
    fin_extract(c);
    write_all(c);
    emit_window(c);
    pthread_mutex_unlock(&F_mu);
}

/* ---- async worker ---- */
typedef struct { lagfx_a64_cap_t *c; int idx_fd, dir_fd; } cjob_t;
static _Atomic bool G_atexit;
void lagfx_a64_capture_test_pause_worker(int on) { atomic_store(&G_pause, on); }
void lagfx_a64_capture_test_poison_source(int on) { atomic_store(&G_poison, on); }
static uint32_t flush_ms(void) { return (uint32_t)env_u64("LAGFX_CAPTURE_ASYNC_FLUSH_MS", 10000); }

static void cjob_run(void *job, void *ctx, bool discard) {
    (void)ctx;
    cjob_t *j = job;
    while (!discard && atomic_load(&G_pause)) { struct timespec ts = { 0, 1000000 }; nanosleep(&ts, NULL); }
    if (discard) { C.exec_dropped++; lagfx_capq_add(LAGFX_CAPQ_DROP_OTHER, 1); }
    else {
        t_worker = true, t_idx_fd = j->idx_fd, t_dir_fd = j->dir_fd, t_job_failed = false;
        lagfx_capsub_open(1);
        write_job(j->c);
        LAGFX_CAPSUB_VOID(LAGFX_CAPSUB_FREE, cap_free(j->c));
        j->c = NULL;
        lagfx_capsub_close();
        t_idx_fd = t_dir_fd = -1, t_worker = false;
        lagfx_capq_add(LAGFX_CAPQ_DONE, 1);
        if (t_job_failed) lagfx_capq_add(LAGFX_CAPQ_FAIL, 1);
    }
    if (j->c) cap_free(j->c);
    if (j->idx_fd >= 0) close(j->idx_fd);
    if (j->dir_fd >= 0) close(j->dir_fd);
    free(j);
}

static _Atomic bool G_ended;   /* end_run ran: the next cap_begin starts a fresh run */
void lagfx_a64_capture_end_run(lagfx_protocol_t *p, const char *reason) {
    lagfx_cq_t *q = atomic_load(&G_q);
    if (!q && !C.header) { merge_deltas(p); return; }   /* capture never wrote anything: nothing to close */
    bool idle = true; uint64_t discarded = 0;
    if (q) {
        idle = lagfx_cq_flush(q, flush_ms());
        if (!idle) { atomic_store(&G_q, NULL); discarded = lagfx_cq_free(q, 0); }   /* timeout: queued jobs are discarded (counted), the running one finishes, the worker is joined */
        else { lagfx_cq_stats_t st; lagfx_cq_stats(q, &st); discarded = st.discarded; }
    }
    merge_deltas(p);
    if (C.header) {
        emit_lite(true);   /* the newest coordinate record and the final totals, before cap_end */
        const bool complete = C.exec_begun == C.exec_done && !C.exec_dropped && !discarded && C.stop != STOP_FILE_ERR && C.stop != STOP_EXEC_LOST;
        char finsfx[160]; pthread_mutex_lock(&F_mu); fin_suffix(finsfx, sizeof finsfx); pthread_mutex_unlock(&F_mu);
        iline("cap_end reason=%s complete=%d flush=%s execs_begun=%u execs_done=%u execs_failed=%u execs_dropped=%u jobs_discarded=%llu stop_reason=%s%s", reason ? reason : "stop", complete ? 1 : 0,
              idle ? "ok" : "timeout", C.exec_begun, C.exec_done, C.exec_failed, C.exec_dropped, (unsigned long long)discarded, stop_names[C.stop], finsfx);
        CAP_LOG("g7-capture-end: reason=%s complete=%d flush=%s execs[begun=%u done=%u failed=%u dropped=%u] jobs_discarded=%llu stop_reason=%s%s", reason ? reason : "stop", complete ? 1 : 0, idle ? "ok" : "timeout",
                C.exec_begun, C.exec_done, C.exec_failed, C.exec_dropped, (unsigned long long)discarded, stop_names[C.stop], finsfx);
    }
    atomic_store(&G_ended, true);
}

static void capture_atexit(void) { lagfx_a64_capture_flush(NULL, flush_ms()); }   /* NULL: the protocol object may be gone at exit */

static lagfx_cq_t *queue_get(void) {
    lagfx_cq_t *q = atomic_load(&G_q);
    if (q) return q;
    uint64_t mb = env_u64("LAGFX_CAPTURE_ASYNC_MAX_MB", 64), jobs = env_u64("LAGFX_CAPTURE_ASYNC_MAX_JOBS", 8);
    if (mb > (1u << 20)) mb = 1u << 20;
    if (jobs > 4096) jobs = 4096;
    q = lagfx_cq_new(env_u64("LAGFX_CAPTURE_ASYNC_MAX_BYTES", mb << 20), (uint32_t)jobs, cjob_run, NULL);   /* _MAX_BYTES (exact) overrides _MAX_MB; tests and fine tuning */
    if (!q) return NULL;
    lagfx_cq_set_max_job_bytes(q, env_u64("LAGFX_CAPTURE_ASYNC_MAX_EXEC_BYTES", env_u64("LAGFX_CAPTURE_ASYNC_MAX_EXEC_MB", 48) << 20));   /* default 48 MiB: a 16.6 MB attachment pre+post (33 MB) fits */
    lagfx_cq_set_priority_reserve(q, env_u64("LAGFX_CAPTURE_ASYNC_PRIO_MB", 32) << 20, (uint32_t)env_u64("LAGFX_CAPTURE_ASYNC_PRIO_JOBS", 2));   /* bounded allowance for execs that carry the diagnosis (named / composite pass, failed draw); 0 = off */
    atomic_store(&G_q, q);
    bool f = false;
    if (atomic_compare_exchange_strong(&G_atexit, &f, true)) atexit(capture_atexit);
    return q;
}

bool lagfx_a64_capture_flush(lagfx_protocol_t *p, uint32_t timeout_ms) {
    lagfx_cq_t *q = atomic_load(&G_q);
    bool idle = q ? lagfx_cq_flush(q, timeout_ms) : true;
    merge_deltas(p);   /* the worker's counters reach the protocol object here (or at the next record-side call) */
    return idle;
}

/* an exec whose capture holds a named / composite pass (the passes the investigation asked for) or a draw that was skipped / failed */
static bool exec_important(const lagfx_a64_cap_t *c) {
    for (uint32_t i = 0; i < c->npasses; i++) if (c->passes[i].named && c->passes[i].ndraw) return true;
    for (uint32_t i = 0; i < c->ndraws; i++) if (c->draws[i].skip[0] && strcmp(c->draws[i].skip, "-")) return true;
    return false;
}
static void note_drop(lagfx_a64_cap_t *c, lagfx_cq_rc_t why) {
    C.exec_dropped++;
    lagfx_capq_add(why == LAGFX_CQ_E_BYTES ? LAGFX_CAPQ_DROP_BYTES : why == LAGFX_CQ_E_JOBS ? LAGFX_CAPQ_DROP_JOBS : why == LAGFX_CQ_E_EXEC ? LAGFX_CAPQ_DROP_EXEC : LAGFX_CAPQ_DROP_OTHER, 1);
    static _Atomic uint32_t shown;
    uint32_t n = atomic_fetch_add(&shown, 1);
    if (n < 4 || (n & (n - 1)) == 0)   /* log the first few and then every power of two: a saturated queue must not flood the log */
        CAP_WARN("g7-capture-async-drop: exec=%u task=%u important=%d draws=%u passes=%u reason=%s drops_so_far=%u (the capture of this exec is not written; the VM is not delayed)", c->exec, c->task, exec_important(c) ? 1 : 0, c->ndraws, c->npasses,
                 why == LAGFX_CQ_E_BYTES ? "queue_bytes_cap" : why == LAGFX_CQ_E_JOBS ? "queue_jobs_cap" : why == LAGFX_CQ_E_EXEC ? "exec_larger_than_per_exec_cap" : "queue_stopped", n + 1u);
}

static void async_finish(lagfx_a64_cap_t *c, bool done) {
    lagfx_cq_t *q = queue_get();
    bool *refs = NULL;
    uint64_t bytes = 0;
    lagfx_cq_rc_t rc;
    if (!done) {   /* record-side bookkeeping now (no I/O); only the index line goes through the queue */
        C.exec_failed++; R_FAIL(c->p); set_stop(STOP_EXEC_LOST);
        c->lost = true;
    } else {
        LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_QUEUE);
        refs = snap_refs(c);
        if (refs) bytes = job_bytes(c, refs);
    }
    if (!q || (done && !refs)) { note_drop(c, LAGFX_CQ_E_STOPPED); free(refs); LAGFX_CAPSUB_VOID(LAGFX_CAPSUB_FREE, cap_free(c)); return; }
    { LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_QUEUE);
      rc = lagfx_cq_reserve(q, bytes);
      if ((rc == LAGFX_CQ_E_BYTES || rc == LAGFX_CQ_E_JOBS) && !c->lost && exec_important(c)) {   /* the ordinary admission refused an exec that carries the diagnosis: its own bounded reserve */
          rc = lagfx_cq_reserve_prio(q, bytes);
          lagfx_capq_add(rc == LAGFX_CQ_OK ? LAGFX_CAPQ_PRIO_ADMITTED : LAGFX_CAPQ_PRIO_DROPPED, 1);
      } }
    if (rc != LAGFX_CQ_OK) { if (!c->lost) note_drop(c, rc); else lagfx_capq_add(LAGFX_CAPQ_DROP_OTHER, 1); free(refs); LAGFX_CAPSUB_VOID(LAGFX_CAPSUB_FREE, cap_free(c)); return; }
    cjob_t *j = calloc(1, sizeof *j);
    bool ok = j != NULL;
    if (ok && !c->lost) ok = freeze(c, true, refs);
    else if (ok) { c->x = NULL; }
    free(refs);
    if (ok) {
        LAGFX_CAPSUB_GUARD(LAGFX_CAPSUB_QUEUE);
        j->c = c;
        j->idx_fd = fcntl(lagfx_a64_dump_index_fd(), F_DUPFD_CLOEXEC, 3), j->dir_fd = fcntl(lagfx_a64_dump_dir_fd(), F_DUPFD_CLOEXEC, 3);
        ok = j->idx_fd >= 0 && j->dir_fd >= 0;
        if (!ok) { if (j->idx_fd >= 0) close(j->idx_fd); if (j->dir_fd >= 0) close(j->dir_fd); }
    }
    if (!ok) { lagfx_cq_cancel(q, bytes); free(j); note_drop(c, LAGFX_CQ_E_STOPPED); LAGFX_CAPSUB_VOID(LAGFX_CAPSUB_FREE, cap_free(c)); return; }
    lagfx_capq_add(LAGFX_CAPQ_SUBMITTED, 1);
    lagfx_cq_push(q, j, bytes);
    { lagfx_cq_stats_t st; lagfx_cq_stats(q, &st); lagfx_capq_max(LAGFX_CAPQ_BYTES_MAX, st.bytes_max); lagfx_capq_max(LAGFX_CAPQ_JOBS_MAX, st.jobs_max); }
}

static void on_finish(void *ctx, bool done) {
    lagfx_a64_cap_t *c = ctx;
    lagfx_capsub_open(0);
    merge_deltas(c->p);
    if (lagfx_a64_capture_async_enabled() && lagfx_a64_dump_index_fd() >= 0 && lagfx_a64_dump_dir_fd() >= 0) async_finish(c, done);
    else {
        if (done) { bool *refs = NULL; (void)refs; freeze(c, false, NULL); }
        else { C.exec_failed++; R_FAIL(c->p); set_stop(STOP_EXEC_LOST); c->lost = true; }
        write_job(c);
        merge_deltas(c->p);
        LAGFX_CAPSUB_VOID(LAGFX_CAPSUB_FREE, cap_free(c));
    }
    lagfx_capsub_close();
}

#endif /* LAGFX_HAVE_VULKAN */
