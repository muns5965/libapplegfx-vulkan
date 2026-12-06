/*
 * libapplegfx-vulkan -- write-back audit (see wb_audit.h). No Vulkan, no guest access: pure bookkeeping, unit-testable.
 * SPDX-License-Identifier: MIT
 */
#include "wb_audit.h"
#include "../common/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <time.h>
static uint64_t now_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
#define RL(x) __atomic_load_n(&(x), __ATOMIC_RELAXED)
#define ADD(x, n) ((void)__atomic_fetch_add(&(x), (uint64_t)(n), __ATOMIC_RELAXED))
#define ST(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELAXED)

void lagfx_wba_init(lagfx_wba_t *a) {
    if (!a || a->inited) return;
    const char *e = getenv("LAGFX_WB_AUDIT");
    a->audit = e && e[0] == '1' && !e[1];
    a->inited = 1;
}
bool lagfx_wba_audit(lagfx_wba_t *a) { lagfx_wba_init(a); return a && a->audit; }

static const char *const cause_nm[LAGFX_PERF_WB_CAUSES] = { "fb_draw", "fb_clear", "blit_dst", "compute", "resolve", "other_target", "upload_rt", "no_writer", "buffer" };
const char *lagfx_wba_cause_name(unsigned c) { return c < LAGFX_PERF_WB_CAUSES ? cause_nm[c] : "?"; }

unsigned lagfx_wba_primary(uint32_t m) {
    static const unsigned prio[] = { LAGFX_PERF_WBC_RESOLVE, LAGFX_PERF_WBC_COMPUTE, LAGFX_PERF_WBC_BLIT_DST, LAGFX_PERF_WBC_FB_CLEAR, LAGFX_PERF_WBC_FB_DRAW,
                                     LAGFX_PERF_WBC_OTHER_TARGET, LAGFX_PERF_WBC_UPLOAD_RT, LAGFX_PERF_WBC_BUFFER };
    for (size_t i = 0; i < sizeof prio / sizeof prio[0]; i++) if (m & (1u << prio[i])) return prio[i];
    return LAGFX_PERF_WBC_NO_WRITER;
}

/* 64-bit content hash: four independent lanes over whole LE u64 words (fast enough for 16 MB per copy: diagnosis only), tail bytes folded in */
uint64_t lagfx_wba_hash(const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t h0 = 0x9E3779B97F4A7C15ull ^ n, h1 = 0xC2B2AE3D27D4EB4Full, h2 = 0x165667B19E3779F9ull, h3 = 0x27D4EB2F165667C5ull;
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        uint64_t w[4]; memcpy(w, b + i, 32);
        h0 = (h0 ^ w[0]) * 0x100000001B3ull; h0 ^= h0 >> 29;
        h1 = (h1 ^ w[1]) * 0x100000001B3ull; h1 ^= h1 >> 29;
        h2 = (h2 ^ w[2]) * 0x100000001B3ull; h2 ^= h2 >> 29;
        h3 = (h3 ^ w[3]) * 0x100000001B3ull; h3 ^= h3 >> 29;
    }
    for (; i + 8 <= n; i += 8) { uint64_t w; memcpy(&w, b + i, 8); h0 = (h0 ^ w) * 0x100000001B3ull; h0 ^= h0 >> 29; }
    uint64_t t = 0; for (size_t k = 0; i < n; i++, k += 8) t |= (uint64_t)b[i] << k;
    h1 = (h1 ^ t) * 0x100000001B3ull;
    uint64_t h = h0 ^ (h1 * 3u) ^ (h2 * 5u) ^ (h3 * 7u);
    h ^= h >> 32; h *= 0xD6E8FEB86659FD93ull; h ^= h >> 32;
    return h;
}

void lagfx_wba_exec_begin(lagfx_wba_t *a) {
    if (!a) return;
    lagfx_wba_init(a);
    if (a->exec_n) {   /* the previous exec is complete: roll its copy count into the histogram */
        const uint64_t c = a->cur_copies;
        ADD(a->hist[c > 7 ? 7 : c], 1);
        if (c) ADD(a->exec_copy_n, 1);
        if (c > RL(a->max_per_exec)) ST(a->max_per_exec, c);
    }
    a->cur_copies = 0;
    ADD(a->exec_n, 1);
}

static lagfx_wba_entry_t *find_slot(lagfx_wba_t *a, const lagfx_wba_copy_t *c) {
    lagfx_wba_entry_t *e = &a->e[a->last_slot % LAGFX_WBA_SLOTS];
    if (e->used && e->kind == c->kind && e->task == c->task && e->id == c->id && e->gen == c->gen) return e;
    lagfx_wba_entry_t *free_e = NULL, *min_e = NULL;
    for (uint32_t i = 0; i < LAGFX_WBA_SLOTS; i++) {
        e = &a->e[i];
        if (e->used) { if (e->kind == c->kind && e->task == c->task && e->id == c->id && e->gen == c->gen) { a->last_slot = i; return e; } if (!min_e || e->bytes < min_e->bytes) min_e = e; }
        else if (!free_e) free_e = e;
    }
    e = free_e ? free_e : min_e;
    if (!free_e) ADD(a->evictions, 1);
    uint64_t *rowh = e->rowh;   /* keep the allocation: a recycled slot reuses it when it is big enough */
    uint32_t rowh_n = e->rowh_n;
    ST(e->seq, e->seq + 1u);   /* odd: rewriting */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    memset((char *)e + sizeof e->seq, 0, sizeof *e - sizeof e->seq);
    e->rowh = rowh, e->rowh_n = rowh_n;
    e->used = 1, e->kind = c->kind, e->task = c->task, e->id = c->id, e->gen = c->gen;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    ST(e->seq, e->seq + 1u);
    a->last_slot = (uint32_t)(e - a->e);
    return e;
}

void lagfx_wba_copy(lagfx_wba_t *a, const lagfx_wba_copy_t *c) {
    if (!a || !c) return;
    lagfx_wba_init(a);
    const unsigned cause = c->cause < LAGFX_PERF_WB_CAUSES ? c->cause : LAGFX_PERF_WBC_NO_WRITER;
    lagfx_wba_entry_t *e = find_slot(a, c);
    e->w = c->w, e->h = c->h, e->bpp = c->bpp;
    { const uint32_t dr = c->dirty_y1 > c->dirty_y0 ? c->dirty_y1 - c->dirty_y0 : 0; ADD(e->dirty_rows, dr); ST(e->last_y0, c->dirty_y0); ST(e->last_y1, c->dirty_y1); }
    if (c->fallback) { ADD(e->full_fallbacks, 1); ADD(a->fallbacks, 1); }
    ADD(e->copies, 1); ADD(e->bytes, c->bytes); ADD(e->full_bytes, c->full_bytes); ST(e->last_bytes, c->bytes);
    ADD(e->cause_copies[cause], 1); ADD(e->cause_bytes[cause], c->bytes);
    ADD(a->cause_copies[cause], 1); ADD(a->cause_bytes[cause], c->bytes);
    if (a->in_exec_finish) { ADD(a->copies_in_exec, 1); a->cur_copies++; } else ADD(a->copies_outside_exec, 1);
    if (e->have_swap && e->last_swap == c->swap_seq) { ADD(e->no_swap_copies, 1); ADD(a->no_swap, 1); }
    ST(e->last_swap, c->swap_seq); e->have_swap = 1;
    { uint64_t best = 0; unsigned bi = cause; for (unsigned k = 0; k < LAGFX_PERF_WB_CAUSES; k++) if (e->cause_bytes[k] > best) best = e->cause_bytes[k], bi = k; e->primary = bi; }
    if (c->list_valid) { e->list_pages = c->list_pages, e->list_runs = c->list_runs, e->list_max_run = c->list_max_run; ST(e->list_valid, 1u); }
    if (!a->audit || !c->content || !c->nrows || !c->row_bytes) return;
    const uint64_t tb0 = now_ns();   /* audit cost: book_ns = this call after the counters above, minus the hashing */
    uint64_t hns = 0;
    /* audit: hash every row, compare with the previous copy of this resource */
    if (e->rowh_n < c->nrows) {
        uint64_t *r = realloc(e->rowh, (size_t)c->nrows * sizeof *r);
        if (!r) return;   /* audit is best effort */
        e->rowh = r, e->rowh_n = c->nrows; e->have_hash = 0;
    }
    const uint64_t th0 = now_ns();
    uint64_t total = 0xCBF29CE484222325ull; uint32_t changed = 0;
    for (uint32_t y = 0; y < c->nrows; y++) {
        const uint64_t h = lagfx_wba_hash(c->content + (size_t)y * c->row_bytes, c->row_bytes);
        if (!e->have_hash || e->rowh[y] != h) changed++;
        e->rowh[y] = h;
        total = (total ^ h) * 0x100000001B3ull; total ^= total >> 31;
    }
    { const uint64_t dt = now_ns() - th0, hb = (uint64_t)c->nrows * c->row_bytes; ADD(e->hash_ns, dt); ADD(e->hashed_bytes, hb); ADD(a->hash_ns, dt); ADD(a->hashed_bytes, hb); hns = dt; }
    const bool same = e->have_hash && e->last_hash == total && changed == 0;
    ADD(e->hashed, 1); ADD(a->hashed, 1);
    if (e->have_hash) {   /* rows of a first copy have no predecessor: not counted as changed or unchanged */
        ADD(e->rows_total, c->nrows); ADD(e->rows_changed, changed); ADD(a->rows_total, c->nrows); ADD(a->rows_changed, changed);
        if (same) {
            ADD(e->identical, 1); ADD(e->identical_bytes, c->bytes); ADD(a->identical, 1); ADD(a->identical_bytes, c->bytes);
            e->run++; if (e->run > e->max_run) e->max_run = e->run;
        } else e->run = 0;
    }
    ST(e->last_hash, total); e->have_hash = 1;
    { const uint64_t tt = now_ns() - tb0; ADD(a->book_ns, tt > hns ? tt - hns : 0); }
}

void lagfx_wba_fill_perf(const lagfx_wba_t *a, lagfx_perf_snapshot_t *s) {
    s->wb_exec_n = RL(a->exec_n); s->wb_exec_copy_n = RL(a->exec_copy_n);
    s->wb_copies_in_exec = RL(a->copies_in_exec); s->wb_copies_outside_exec = RL(a->copies_outside_exec);
    s->wb_copy_max_per_exec = RL(a->max_per_exec);
    for (int i = 0; i < 8; i++) s->wb_copies_per_exec_hist[i] = RL(a->hist[i]);
    for (int i = 0; i < LAGFX_PERF_WB_CAUSES; i++) s->wb_cause_copies[i] = RL(a->cause_copies[i]), s->wb_cause_bytes[i] = RL(a->cause_bytes[i]);
    s->wb_full_fallbacks = RL(a->fallbacks);
    s->wb_no_swap_between = RL(a->no_swap); s->wb_tab_evictions = RL(a->evictions);
    s->valid |= LAGFX_PERF_V_WB_SPLIT;
    const bool audit = RL(a->audit) != 0;
    if (audit) {
        s->wb_audit_hashed = RL(a->hashed); s->wb_audit_identical = RL(a->identical); s->wb_audit_identical_bytes = RL(a->identical_bytes);
        s->wb_audit_rows_total = RL(a->rows_total); s->wb_audit_rows_changed = RL(a->rows_changed);
        s->wb_audit_book_ns = RL(a->book_ns); s->wb_audit_hash_ns = RL(a->hash_ns); s->wb_audit_hashed_bytes = RL(a->hashed_bytes);
        s->valid |= LAGFX_PERF_V_WB_AUDIT;
    }
    /* top N by bytes: a small selection over a copy of each stable entry */
    lagfx_perf_wb_res_t top[LAGFX_PERF_WB_TOP]; uint32_t n = 0, used = 0;
    for (uint32_t i = 0; i < LAGFX_WBA_SLOTS; i++) {
        const lagfx_wba_entry_t *e = &a->e[i];
        const uint32_t q0 = RL(e->seq);
        if ((q0 & 1u) || !RL(e->used)) continue;
        lagfx_perf_wb_res_t r;
        memset(&r, 0, sizeof r);
        r.id = RL(e->id); r.gen = RL(e->gen); r.dirty_rows = RL(e->dirty_rows); r.full_fallbacks = RL(e->full_fallbacks); r.last_y0 = e->last_y0; r.last_y1 = e->last_y1; r.kind = e->kind; r.task = e->task; r.w = e->w; r.h = e->h; r.bpp = e->bpp; r.primary_cause = e->primary;
        r.copies = RL(e->copies); r.bytes = RL(e->bytes); r.full_bytes = RL(e->full_bytes); r.no_swap_between = RL(e->no_swap_copies);
        for (int k = 0; k < LAGFX_PERF_WB_CAUSES; k++) r.cause_copies[k] = RL(e->cause_copies[k]), r.cause_bytes[k] = RL(e->cause_bytes[k]);
        if (audit) r.hashed_copies = RL(e->hashed), r.identical_copies = RL(e->identical), r.identical_bytes = RL(e->identical_bytes), r.rows_total = RL(e->rows_total), r.rows_changed = RL(e->rows_changed), r.hash_ns = RL(e->hash_ns), r.hashed_bytes = RL(e->hashed_bytes), r.list_pages = e->list_pages, r.list_runs = e->list_runs, r.list_max_run = e->list_max_run, r.list_valid = RL(e->list_valid);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (RL(e->seq) != q0) continue;   /* rewritten while read */
        used++;
        uint32_t pos = n;
        if (n < LAGFX_PERF_WB_TOP) n++;
        else if (r.bytes <= top[LAGFX_PERF_WB_TOP - 1].bytes) continue;
        else pos = LAGFX_PERF_WB_TOP - 1;
        while (pos > 0 && top[pos - 1].bytes < r.bytes) { top[pos] = top[pos - 1]; pos--; }
        top[pos] = r;
    }
    s->wb_tab_used = used;
    s->wb_top_n = n;
    for (uint32_t i = 0; i < n; i++) s->wb_top[i] = top[i];
    if (n) s->valid |= LAGFX_PERF_V_WB_TOP;
}

size_t lagfx_wba_format_line(lagfx_wba_t *a, char *line, size_t cap, uint64_t now_ns, bool total) {
    lagfx_perf_snapshot_t s;
    memset(&s, 0, sizeof s);
    lagfx_wba_fill_perf(a, &s);
    uint64_t copies = 0, bytes = 0;
    for (int i = 0; i < LAGFX_PERF_WB_CAUSES; i++) copies += s.wb_cause_copies[i], bytes += s.wb_cause_bytes[i];
    const uint64_t t0 = total ? 0 : a->prev.exec_n;
    const uint64_t d_exec = s.wb_exec_n - (total ? 0 : a->prev.exec_n), d_copies = copies - (total ? 0 : a->prev.copies), d_bytes = bytes - (total ? 0 : a->prev.bytes);
    const uint64_t d_hashed = s.wb_audit_hashed - (total ? 0 : a->prev.hashed), d_ident = s.wb_audit_identical - (total ? 0 : a->prev.identical);
    const uint64_t d_ib = s.wb_audit_identical_bytes - (total ? 0 : a->prev.identical_bytes);
    const uint64_t d_rt = s.wb_audit_rows_total - (total ? 0 : a->prev.rows_total), d_rc = s.wb_audit_rows_changed - (total ? 0 : a->prev.rows_changed);
    const uint64_t d_ns = total ? 0 : (a->log_t0_ns && now_ns > a->log_t0_ns ? now_ns - a->log_t0_ns : 0);
    (void)t0;
    const double secs = (double)d_ns / 1e9;
    size_t n = (size_t)snprintf(line, cap, "g7-wb-audit: scope=%s window_s=%.1f execs=%llu execs_per_s=%.1f copies=%llu copies_per_exec=%.2f bytes=%llu MB_per_s=%.1f no_swap_between=%llu(total) hashed=%llu identical=%llu identical_bytes=%llu rows_changed=%llu/%llu evictions=%llu fallbacks=%llu hash_ms=%.1f hash_MBps=%.0f causes=",
                                total ? "total" : "window", secs, (unsigned long long)d_exec, secs > 0 ? (double)d_exec / secs : 0.0, (unsigned long long)d_copies,
                                d_exec ? (double)d_copies / (double)d_exec : 0.0, (unsigned long long)d_bytes, secs > 0 ? (double)d_bytes / 1e6 / secs : 0.0,
                                (unsigned long long)s.wb_no_swap_between, (unsigned long long)d_hashed, (unsigned long long)d_ident, (unsigned long long)d_ib,
                                (unsigned long long)d_rc, (unsigned long long)d_rt, (unsigned long long)s.wb_tab_evictions, (unsigned long long)s.wb_full_fallbacks, (double)s.wb_audit_hash_ns / 1e6, s.wb_audit_hash_ns ? (double)s.wb_audit_hashed_bytes * 1e3 / (double)s.wb_audit_hash_ns : 0.0);
    for (int i = 0; i < LAGFX_PERF_WB_CAUSES && n + 64 < cap; i++)
        if (s.wb_cause_copies[i]) n += (size_t)snprintf(line + n, cap - n, "%s%s:%llu/%llu", line[n - 1] == '=' ? "" : ",", cause_nm[i], (unsigned long long)s.wb_cause_copies[i], (unsigned long long)s.wb_cause_bytes[i]);
    if (n + 40 < cap) n += (size_t)snprintf(line + n, cap - n, " (causes are cumulative copies/bytes) top=");
    for (uint32_t i = 0; i < s.wb_top_n && i < 4 && n + 220 < cap; i++) {
        const lagfx_perf_wb_res_t *r = &s.wb_top[i];
        n += (size_t)snprintf(line + n, cap - n, "%s%s:%llu#g%llu/%ux%u/b%u copies=%llu bytes=%llu dirty_rows=%llu fallbacks=%llu cause=%s ident=%llu/%llu rows_changed=%llu/%llu", i ? " | " : "", r->kind == 0 ? "img" : r->kind == 1 ? "buf" : "tex", (unsigned long long)r->id, (unsigned long long)r->gen, r->w, r->h, r->bpp,
                              (unsigned long long)r->copies, (unsigned long long)r->bytes, (unsigned long long)r->dirty_rows, (unsigned long long)r->full_fallbacks, lagfx_wba_cause_name(r->primary_cause), (unsigned long long)r->identical_copies, (unsigned long long)r->hashed_copies,
                              (unsigned long long)r->rows_changed, (unsigned long long)r->rows_total);
    }
    if (!total) {
        a->prev.exec_n = s.wb_exec_n; a->prev.copies = copies; a->prev.bytes = bytes; a->prev.hashed = s.wb_audit_hashed; a->prev.identical = s.wb_audit_identical;
        a->prev.identical_bytes = s.wb_audit_identical_bytes; a->prev.rows_total = s.wb_audit_rows_total; a->prev.rows_changed = s.wb_audit_rows_changed;
        a->log_t0_ns = now_ns;
    }
    return n;
}

void lagfx_wba_tick(lagfx_wba_t *a, uint64_t now_ns, uint64_t period_ns) {
    if (!lagfx_wba_audit(a)) return;
    if (!a->log_t0_ns) { a->log_t0_ns = now_ns; return; }
    if (now_ns - a->log_t0_ns < period_ns) return;
    char line[1800];
    lagfx_wba_format_line(a, line, sizeof line, now_ns, false);
    LAGFX_LOG("%s", line);
}

void lagfx_wba_free(lagfx_wba_t *a) {
    if (!a) return;
    for (uint32_t i = 0; i < LAGFX_WBA_SLOTS; i++) { free(a->e[i].rowh); a->e[i].rowh = NULL, a->e[i].rowh_n = 0; }
}

size_t lagfx_wba_json(const lagfx_wba_t *a, char *buf, size_t cap) {
    lagfx_perf_snapshot_t s;
    memset(&s, 0, sizeof s);
    lagfx_wba_fill_perf(a, &s);
    size_t n = (size_t)snprintf(buf, cap, "{\"schema\":\"g7_wb_audit/1\",\"audit\":%d,\"exec_n\":%llu,\"exec_copy_n\":%llu,\"copies_in_exec\":%llu,\"copies_outside_exec\":%llu,\"max_copies_per_exec\":%llu,\"full_fallbacks\":%llu,\"no_swap_between\":%llu,\"evictions\":%llu,\"audit_hashed\":%llu,\"audit_identical\":%llu,\"audit_identical_bytes\":%llu,\"audit_rows_total\":%llu,\"audit_rows_changed\":%llu,\"audit_hash_ns\":%llu,\"audit_hashed_bytes\":%llu,\"audit_book_ns\":%llu,\"causes\":{",
        (s.valid & LAGFX_PERF_V_WB_AUDIT) ? 1 : 0, (unsigned long long)s.wb_exec_n, (unsigned long long)s.wb_exec_copy_n, (unsigned long long)s.wb_copies_in_exec, (unsigned long long)s.wb_copies_outside_exec,
        (unsigned long long)s.wb_copy_max_per_exec, (unsigned long long)s.wb_full_fallbacks, (unsigned long long)s.wb_no_swap_between, (unsigned long long)s.wb_tab_evictions,
        (unsigned long long)s.wb_audit_hashed, (unsigned long long)s.wb_audit_identical, (unsigned long long)s.wb_audit_identical_bytes, (unsigned long long)s.wb_audit_rows_total,
        (unsigned long long)s.wb_audit_rows_changed, (unsigned long long)s.wb_audit_hash_ns, (unsigned long long)s.wb_audit_hashed_bytes, (unsigned long long)s.wb_audit_book_ns);
    for (int i = 0; i < LAGFX_PERF_WB_CAUSES && n < cap; i++)
        n += (size_t)snprintf(buf + n, cap - n, "%s\"%s\":{\"copies\":%llu,\"bytes\":%llu}", i ? "," : "", cause_nm[i], (unsigned long long)s.wb_cause_copies[i], (unsigned long long)s.wb_cause_bytes[i]);
    if (n < cap) n += (size_t)snprintf(buf + n, cap - n, "},\"top\":[");
    for (uint32_t i = 0; i < s.wb_top_n && n < cap; i++) {
        const lagfx_perf_wb_res_t *r = &s.wb_top[i];
        n += (size_t)snprintf(buf + n, cap - n, "%s{\"kind\":\"%s\",\"id\":%llu,\"gen\":%llu,\"task\":%u,\"w\":%u,\"h\":%u,\"bpp\":%u,\"copies\":%llu,\"bytes\":%llu,\"full_bytes\":%llu,\"dirty_rows\":%llu,\"full_fallbacks\":%llu,\"last_rows\":[%u,%u],\"no_swap_between\":%llu,\"primary_cause\":\"%s\",\"hashed\":%llu,\"identical\":%llu,\"identical_bytes\":%llu,\"rows_changed\":%llu,\"rows_total\":%llu,\"hash_ns\":%llu,\"list_pages\":%u,\"list_runs\":%u,\"list_max_run\":%u}",
            i ? "," : "", r->kind == 0 ? "image" : r->kind == 1 ? "buffer" : "texture", (unsigned long long)r->id, (unsigned long long)r->gen, r->task, r->w, r->h, r->bpp, (unsigned long long)r->copies,
            (unsigned long long)r->bytes, (unsigned long long)r->full_bytes, (unsigned long long)r->dirty_rows, (unsigned long long)r->full_fallbacks, r->last_y0, r->last_y1, (unsigned long long)r->no_swap_between,
            cause_nm[r->primary_cause < LAGFX_PERF_WB_CAUSES ? r->primary_cause : 0], (unsigned long long)r->hashed_copies, (unsigned long long)r->identical_copies, (unsigned long long)r->identical_bytes,
            (unsigned long long)r->rows_changed, (unsigned long long)r->rows_total, (unsigned long long)r->hash_ns, r->list_valid ? r->list_pages : 0u, r->list_valid ? r->list_runs : 0u, r->list_valid ? r->list_max_run : 0u);
    }
    if (n < cap) n += (size_t)snprintf(buf + n, cap - n, "]}\n");
    return n < cap ? n : 0;
}
