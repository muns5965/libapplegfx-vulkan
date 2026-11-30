/* libapplegfx-vulkan — progress, per-stage timing and resumable results for the long host tools and tests (lavapipe runs of minutes).
 *
 * Why: a big lavapipe run (LAGFX_SSA_TEST_BIG=1, the 255 KB fragment shader in pipeline-repro) once died with no information. With this header:
 *   - every stage prints "[tool +T s] begin <stage>" / "end <stage> (took D s)" to stderr (unbuffered, so a killed run shows how far it got),
 *   - a heartbeat thread prints "[tool +T s] still in <stage> for D s" every LAGFX_PROGRESS_SEC seconds (default 30, 0 = off),
 *   - finished results are appended to a journal (LAGFX_RESUME_FILE, or the path given to lprog_init) and fsync'd; a restarted run asks lprog_get() and skips what is done,
 *   - bigger results (reference images) go to blob files next to the journal (written to a temp name, checksummed, renamed): lprog_blob_save / lprog_blob_load.
 * A journal line is "J<TAB>key<TAB>value<TAB>fnv64-hex\n"; a line without its newline or with a wrong checksum (killed while writing) is ignored. Keys and values must not contain TAB or newline (they are sanitized).
 * Header-only (static functions); needs -pthread. SPDX-License-Identifier: MIT */
#ifndef LAGFX_PROGRESS_H
#define LAGFX_PROGRESS_H

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    char tool[48], journal[512], stage[128];
    double t_start, t_stage;
    unsigned heartbeat_s;
    int quiet;                 /* 1 = no stderr lines (unit tests that count output) */
    pthread_t hb; int hb_run, hb_on;
    pthread_mutex_t mu; pthread_cond_t cv;
    unsigned resumed, recorded;
} lprog_t;

static inline double lprog_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }

static inline void lprog_say(lprog_t *p, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static inline void lprog_say(lprog_t *p, const char *fmt, ...) {
    if (p->quiet) return;
    char b[700]; int n = snprintf(b, sizeof b, "[%s +%.1fs] ", p->tool, lprog_now() - p->t_start);
    va_list ap; va_start(ap, fmt); vsnprintf(b + n, sizeof b - (size_t)n - 2, fmt, ap); va_end(ap);
    size_t l = strlen(b); b[l++] = '\n';
    if (write(2, b, l) < 0) {}
}

static inline void *lprog_hb_main(void *arg) {
    lprog_t *p = arg;
    pthread_mutex_lock(&p->mu);
    while (p->hb_run) {
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += p->heartbeat_s;
        pthread_cond_timedwait(&p->cv, &p->mu, &ts);
        if (!p->hb_run) break;
        if (p->stage[0]) lprog_say(p, "still in %s for %.0fs", p->stage, lprog_now() - p->t_stage);
        else lprog_say(p, "alive (between stages)");
    }
    pthread_mutex_unlock(&p->mu);
    return NULL;
}

/* journal: NULL = LAGFX_RESUME_FILE (unset = no journal: lprog_get always misses, lprog_put does nothing). heartbeat_s: <0 = LAGFX_PROGRESS_SEC (default 30). */
static inline void lprog_init(lprog_t *p, const char *tool, const char *journal, int heartbeat_s) {
    memset(p, 0, sizeof *p);
    snprintf(p->tool, sizeof p->tool, "%s", tool);
    if (!journal) journal = getenv("LAGFX_RESUME_FILE");
    if (journal && journal[0]) snprintf(p->journal, sizeof p->journal, "%s", journal);
    if (heartbeat_s < 0) { const char *e = getenv("LAGFX_PROGRESS_SEC"); heartbeat_s = e && e[0] ? atoi(e) : 30; }
    p->heartbeat_s = (unsigned)(heartbeat_s < 0 ? 0 : heartbeat_s);
    p->t_start = lprog_now();
    pthread_mutex_init(&p->mu, NULL); pthread_cond_init(&p->cv, NULL);
    if (p->heartbeat_s) { p->hb_run = 1; if (pthread_create(&p->hb, NULL, lprog_hb_main, p) == 0) p->hb_on = 1; else p->hb_run = 0; }
    if (p->journal[0]) lprog_say(p, "journal %s (finished results are saved here; rerun with the same LAGFX_RESUME_FILE to continue)", p->journal);
}

static inline void lprog_close(lprog_t *p) {
    if (p->hb_on) { pthread_mutex_lock(&p->mu); p->hb_run = 0; pthread_cond_signal(&p->cv); pthread_mutex_unlock(&p->mu); pthread_join(p->hb, NULL); p->hb_on = 0; }
    lprog_say(p, "done: %.1fs total, %u results taken from the journal, %u new results saved", lprog_now() - p->t_start, p->resumed, p->recorded);
    pthread_mutex_destroy(&p->mu); pthread_cond_destroy(&p->cv);
}

static inline void lprog_begin(lprog_t *p, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static inline void lprog_begin(lprog_t *p, const char *fmt, ...) {
    char s[128]; va_list ap; va_start(ap, fmt); vsnprintf(s, sizeof s, fmt, ap); va_end(ap);
    pthread_mutex_lock(&p->mu); snprintf(p->stage, sizeof p->stage, "%s", s); p->t_stage = lprog_now(); pthread_mutex_unlock(&p->mu);
    lprog_say(p, "begin %s", s);
}
/* returns the stage's duration in seconds */
static inline double lprog_end(lprog_t *p) {
    pthread_mutex_lock(&p->mu); double d = lprog_now() - p->t_stage; char s[128]; snprintf(s, sizeof s, "%s", p->stage); p->stage[0] = 0; pthread_mutex_unlock(&p->mu);
    lprog_say(p, "end %s (took %.2fs)", s, d);
    return d;
}

static inline uint64_t lprog_fnv(const void *d, size_t n) { const unsigned char *b = d; uint64_t h = 1469598103934665603ULL; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ULL; return h; }
static inline void lprog_clean(char *o, size_t cap, const char *s) {
    size_t n = 0; for (; *s && n + 1 < cap; s++) o[n++] = (*s == '\t' || *s == '\n' || *s == '\r') ? ' ' : *s; o[n] = 0;
}

/* The value of the LAST complete line for key; 1 = found (copied into val, NUL-terminated, cut at cap-1), 0 = not there. Counts as a resumed result. */
static inline int lprog_get(lprog_t *p, const char *key, char *val, size_t cap) {
    if (!p->journal[0]) return 0;
    FILE *f = fopen(p->journal, "r");
    if (!f) return 0;
    char k[256]; lprog_clean(k, sizeof k, key);
    char *line = NULL; size_t lc = 0; ssize_t n; int found = 0;
    while ((n = getline(&line, &lc, f)) > 0) {
        if (line[n - 1] != '\n') continue;   /* killed while writing */
        line[n - 1] = 0;
        if (line[0] != 'J' || line[1] != '\t') continue;
        char *kk = line + 2, *tab = strchr(kk, '\t'), *last = strrchr(line, '\t');
        if (!tab || last == tab) continue;
        char want[20]; snprintf(want, sizeof want, "%016llx", (unsigned long long)lprog_fnv(line, (size_t)(last - line)));
        if (strcmp(last + 1, want)) continue;   /* torn or damaged line */
        *tab = 0; *last = 0;
        if (!strcmp(kk, k)) { if (val && cap) { snprintf(val, cap, "%s", tab + 1); } found = 1; }
    }
    free(line); fclose(f);
    if (found) p->resumed++;
    return found;
}

/* appends "key -> value" and forces it to disk. 0 = ok. */
static inline int lprog_put(lprog_t *p, const char *key, const char *val) {
    if (!p->journal[0]) return 0;
    FILE *f = fopen(p->journal, "a");
    if (!f) return -1;
    char k[256], v[512]; lprog_clean(k, sizeof k, key); lprog_clean(v, sizeof v, val);
    char body[800]; snprintf(body, sizeof body, "J\t%s\t%s", k, v);
    long end = (fseek(f, 0, SEEK_END), ftell(f));
    if (end > 0) { FILE *r = fopen(p->journal, "r"); if (r) { fseek(r, end - 1, SEEK_SET); if (fgetc(r) != '\n') fputc('\n', f); fclose(r); } }   /* a torn last line stays torn: it must not swallow this one */
    int rc = fprintf(f, "%s\t%016llx\n", body, (unsigned long long)lprog_fnv(body, strlen(body))) < 0 ? -1 : 0;
    fflush(f); fsync(fileno(f)); fclose(f);
    if (!rc) p->recorded++;
    return rc;
}

static inline void lprog_blob_path(lprog_t *p, const char *key, char *o, size_t cap) { snprintf(o, cap, "%s.blob-%016llx", p->journal, (unsigned long long)lprog_fnv(key, strlen(key))); }

/* blob = [u64 size][u64 fnv][bytes]; temp name + rename, so a killed run leaves no half blob under the real name. 0 = ok. */
static inline int lprog_blob_save(lprog_t *p, const char *key, const void *data, size_t n) {
    if (!p->journal[0]) return 0;
    char path[640], tmp[660]; lprog_blob_path(p, key, path, sizeof path); snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    uint64_t hd[2] = { n, lprog_fnv(data, n) };
    int ok = fwrite(hd, sizeof hd, 1, f) == 1 && (n == 0 || fwrite(data, 1, n, f) == n);
    fflush(f); fsync(fileno(f)); ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}
/* malloc'd copy (caller frees), or 0 when absent / truncated / checksum differs. */
static inline int lprog_blob_load(lprog_t *p, const char *key, void **data, size_t *n) {
    if (!p->journal[0]) return 0;
    char path[640]; lprog_blob_path(p, key, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint64_t hd[2]; void *b = NULL; int ok = 0;
    if (fread(hd, sizeof hd, 1, f) == 1 && hd[0] < ((uint64_t)1 << 32) && (b = malloc(hd[0] ? hd[0] : 1)) && fread(b, 1, hd[0], f) == hd[0] && lprog_fnv(b, hd[0]) == hd[1]) ok = 1;
    fclose(f);
    if (!ok) { free(b); return 0; }
    *data = b; *n = hd[0];
    return 1;
}
#endif
