/* SPDX-License-Identifier: MIT */
/* Learned pipeline quarantine: file format, load, match, append. See quarantine.h. No Vulkan types here (host-testable without a device). */
#include "quarantine.h"
#include "../common/log.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct lagfx_quar {
    pthread_mutex_t mu;
    bool have_dev, loaded, ignored, need_nl, said_full, said_io;   /* need_nl: the file does not end with a newline (torn last line): the next append starts with one */
    lagfx_quar_dev_t dev;
    uint64_t run;
    lagfx_quar_entry_t e[LAGFX_QUAR_MAX_ENTRIES]; uint32_t n;
    lagfx_quar_stats_t st;
};

static uint64_t fnv(const void *d, size_t n) { const uint8_t *b = d; uint64_t h = 1469598103934665603ull; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull; return h; }   /* = lagfx_pipeline_spv_hash (kept local: this file links without the pipeline builder) */

const char *lagfx_quar_env_path(void) { const char *e = getenv("LAGFX_QUARANTINE_FILE"); return e && *e ? e : NULL; }
lagfx_quar_mode_t lagfx_quar_env_mode(void) {
    if (!lagfx_quar_env_path()) return LAGFX_QUAR_OFF;
    const char *m = getenv("LAGFX_QUARANTINE_MODE");
    if (m && !strcmp(m, "apply")) return LAGFX_QUAR_APPLY;
    if (m && *m && strcmp(m, "record")) {
        static _Atomic int said;
        if (!atomic_exchange(&said, 1)) LAGFX_WARN("g7-quarantine: LAGFX_QUARANTINE_MODE=%s is not 'record' or 'apply': treated as 'record' (nothing is skipped)", m);
    }
    return LAGFX_QUAR_RECORD;
}
const char *lagfx_quar_mode_name(lagfx_quar_mode_t m) { return m == LAGFX_QUAR_APPLY ? "apply" : m == LAGFX_QUAR_RECORD ? "record" : "off"; }

/* One random id per process (a process = a run): /dev/urandom, else clock + pid. */
static uint64_t g_proc_run;
static pthread_once_t g_run_once = PTHREAD_ONCE_INIT;
static void run_init(void) {
    uint64_t v = 0;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) { if (read(fd, &v, sizeof v) != (ssize_t)sizeof v) v = 0; close(fd); }
    if (!v) { struct timespec ts = { 0, 0 }; clock_gettime(CLOCK_REALTIME, &ts); const uint64_t mix[3] = { (uint64_t)ts.tv_sec, (uint64_t)ts.tv_nsec, (uint64_t)getpid() }; v = fnv(mix, sizeof mix); }
    g_proc_run = v ? v : 1u;
}

lagfx_quar_t *lagfx_quar_new(void) {
    lagfx_quar_t *q = calloc(1, sizeof *q);
    if (!q) return NULL;
    pthread_mutex_init(&q->mu, NULL);
    const char *rid = getenv("LAGFX_RUN_ID");
    if (rid && *rid) q->run = fnv(rid, strlen(rid));
    else { pthread_once(&g_run_once, run_init); q->run = g_proc_run; }
    if (!q->run) q->run = 1u;
    return q;
}
void lagfx_quar_free(lagfx_quar_t *q) { if (!q) return; pthread_mutex_destroy(&q->mu); free(q); }

static bool dev_eq(const lagfx_quar_dev_t *a, const lagfx_quar_dev_t *b) { return a->vendor == b->vendor && a->device == b->device && a->driver_version == b->driver_version && a->driver_name == b->driver_name && a->lib == b->lib; }
static bool key_eq(const lagfx_quar_key_t *a, const lagfx_quar_key_t *b) { return a->vs == b->vs && a->fs == b->fs && a->desc == b->desc; }
static bool why_ok(const char *w) { size_t n = w ? strlen(w) : 0; if (n < 1 || n > 8) return false; for (size_t i = 0; i < n; i++) if (w[i] < 'a' || w[i] > 'z') return false; return true; }
static bool why_strong(const char *w) { return !strcmp(w, "compile"); }

/* THE POLICY (mu held). Over the entries of device d only. */
static lagfx_quar_verdict_t classify(const lagfx_quar_t *q, const lagfx_quar_dev_t *d, const lagfx_quar_key_t *k) {
    bool any = false, alone = false, have_run = false, two_runs = false; uint64_t run0 = 0;
    for (uint32_t i = 0; i < q->n; i++) {
        const lagfx_quar_entry_t *e = &q->e[i];
        if (!key_eq(&e->key, k) || !dev_eq(&e->dev, d)) continue;
        if (why_strong(e->why)) return LAGFX_QUAR_STRONG;
        any = true;
        if (e->n == 1u) alone = true;                       /* (a) the only pipeline of its failing exec */
        if (!have_run) have_run = true, run0 = e->run;
        else if (e->run != run0) two_runs = true;           /* (b) a suspect in at least 2 separate runs */
    }
    if (!any) return LAGFX_QUAR_CLEAN;
    return alone || two_runs ? LAGFX_QUAR_SUSPECT_QUALIFIED : LAGFX_QUAR_SUSPECT_PENDING;
}
/* The per-verdict key counts of this device (mu held). */
static void recount(lagfx_quar_t *q) {
    q->st.strong = q->st.suspect_qualified = q->st.suspect_pending = q->st.other = 0;
    for (uint32_t i = 0; i < q->n; i++) {
        if (!q->have_dev || !dev_eq(&q->e[i].dev, &q->dev)) { q->st.other++; continue; }
        bool first = true;
        for (uint32_t j = 0; j < i && first; j++) if (key_eq(&q->e[j].key, &q->e[i].key) && dev_eq(&q->e[j].dev, &q->dev)) first = false;
        if (!first) continue;
        switch (classify(q, &q->dev, &q->e[i].key)) {
        case LAGFX_QUAR_STRONG: q->st.strong++; break;
        case LAGFX_QUAR_SUSPECT_QUALIFIED: q->st.suspect_qualified++; break;
        case LAGFX_QUAR_SUSPECT_PENDING: q->st.suspect_pending++; break;
        default: break;
        }
    }
    q->st.applicable = q->st.strong + q->st.suspect_qualified;
}

void lagfx_quar_set_device(lagfx_quar_t *q, const lagfx_quar_dev_t *dev) {
    if (!q || !dev) return;
    pthread_mutex_lock(&q->mu);
    q->dev = *dev, q->have_dev = true;
    recount(q);
    pthread_mutex_unlock(&q->mu);
}
void lagfx_quar_set_run(lagfx_quar_t *q, uint64_t run) { if (!q || !run) return; pthread_mutex_lock(&q->mu); q->run = run; pthread_mutex_unlock(&q->mu); }
uint64_t lagfx_quar_run(lagfx_quar_t *q) { if (!q) return 0; pthread_mutex_lock(&q->mu); const uint64_t r = q->run; pthread_mutex_unlock(&q->mu); return r; }

#define QUAR_TAG  "lagfx-quarantine-2 "
#define QUAR_TAG1 "lagfx-quarantine-1 "
size_t lagfx_quar_format_line(char *buf, size_t cap, const lagfx_quar_entry_t *e) {
    if (!buf || !e || !why_ok(e->why) || e->n < 1u || e->n > 9999u) return 0;
    int n = snprintf(buf, cap, QUAR_TAG "vendor=%08x device=%08x driver_version=%08x driver_name=%016llx lib=%016llx run=%016llx vs=%016llx fs=%016llx desc=%016llx why=%s n=%u\n", e->dev.vendor, e->dev.device, e->dev.driver_version,
                     (unsigned long long)e->dev.driver_name, (unsigned long long)e->dev.lib, (unsigned long long)e->run, (unsigned long long)e->key.vs, (unsigned long long)e->key.fs, (unsigned long long)e->key.desc, e->why, e->n);
    return n > 0 && (size_t)n < cap && (size_t)n - 1u <= LAGFX_QUAR_LINE_MAX ? (size_t)n : 0;
}

/* Fixed-width lower-case hex field "<key>=<digits>" at *pp; advances past it. */
static bool hexfield(const char **pp, const char *end, const char *key, unsigned digits, uint64_t *out) {
    const char *p = *pp; size_t kl = strlen(key);
    if ((size_t)(end - p) < kl + 1u + digits || memcmp(p, key, kl) || p[kl] != '=') return false;
    p += kl + 1u;
    uint64_t v = 0;
    for (unsigned i = 0; i < digits; i++) {
        char c = p[i]; unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0'); else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a') + 10u; else return false;
        v = v << 4 | d;
    }
    *out = v, *pp = p + digits;
    return true;
}
static bool lit(const char **pp, const char *end, const char *s) { size_t n = strlen(s); if ((size_t)(end - *pp) < n || memcmp(*pp, s, n)) return false; *pp += n; return true; }

bool lagfx_quar_parse_line(const char *line, size_t n, lagfx_quar_entry_t *out) {
    if (!line || !out || n > LAGFX_QUAR_LINE_MAX) return false;
    const char *p = line, *end = line + n;
    uint64_t ve, de, dv, dn, lib, run, vs, fs, ds;
    if (!lit(&p, end, QUAR_TAG) || !hexfield(&p, end, "vendor", 8, &ve) || !lit(&p, end, " ") || !hexfield(&p, end, "device", 8, &de) || !lit(&p, end, " ") ||
        !hexfield(&p, end, "driver_version", 8, &dv) || !lit(&p, end, " ") || !hexfield(&p, end, "driver_name", 16, &dn) || !lit(&p, end, " ") || !hexfield(&p, end, "lib", 16, &lib) || !lit(&p, end, " ") ||
        !hexfield(&p, end, "run", 16, &run) || !lit(&p, end, " ") || !hexfield(&p, end, "vs", 16, &vs) || !lit(&p, end, " ") || !hexfield(&p, end, "fs", 16, &fs) || !lit(&p, end, " ") ||
        !hexfield(&p, end, "desc", 16, &ds) || !lit(&p, end, " why=")) return false;
    lagfx_quar_entry_t e;
    memset(&e, 0, sizeof e);
    size_t wl = 0;
    while (p + wl < end && wl < 8u && p[wl] >= 'a' && p[wl] <= 'z') wl++;
    if (wl < 1u) return false;
    memcpy(e.why, p, wl); p += wl;
    if (!lit(&p, end, " n=")) return false;
    const size_t dl = (size_t)(end - p);
    if (dl < 1u || dl > 4u || p[0] == '0') return false;   /* 1..9999, no leading zero, nothing after it */
    uint32_t cnt = 0;
    for (size_t i = 0; i < dl; i++) { if (p[i] < '0' || p[i] > '9') return false; cnt = cnt * 10u + (uint32_t)(p[i] - '0'); }
    e.dev.vendor = (uint32_t)ve, e.dev.device = (uint32_t)de, e.dev.driver_version = (uint32_t)dv, e.dev.driver_name = dn, e.dev.lib = lib, e.run = run, e.key.vs = vs, e.key.fs = fs, e.key.desc = ds, e.n = cnt;
    *out = e;
    return true;
}

/* Once per object (mu held). A missing file is the normal first run: loaded, empty. */
static void load(lagfx_quar_t *q, const char *path) {
    if (q->loaded) return;
    q->loaded = q->st.loaded = true;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) {
        if (errno != ENOENT) { q->ignored = q->st.ignored = true; q->st.io_errors++; LAGFX_WARN("g7-quarantine: cannot open %s (errno %d): ignored, nothing is recorded", path, errno); }
        return;
    }
    struct stat sb;
    char *buf = NULL; size_t len = 0;
    if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0 || (uint64_t)sb.st_size > LAGFX_QUAR_MAX_BYTES) {
        q->ignored = q->st.ignored = true;
        LAGFX_WARN("g7-quarantine: %s is not a regular file of at most %u bytes: ignored as a whole (nothing applied, nothing recorded)", path, (unsigned)LAGFX_QUAR_MAX_BYTES);
        close(fd);
        return;
    }
    buf = malloc(LAGFX_QUAR_MAX_BYTES + 1u);
    if (!buf) { q->ignored = q->st.ignored = true; close(fd); return; }
    while (len <= LAGFX_QUAR_MAX_BYTES) {   /* one byte more than allowed is asked for: a file that grew past the limit since fstat is refused too */
        ssize_t r = read(fd, buf + len, LAGFX_QUAR_MAX_BYTES + 1u - len);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) { q->ignored = q->st.ignored = true; q->st.io_errors++; break; }
        if (r == 0) break;
        len += (size_t)r;
    }
    close(fd);
    if (len > LAGFX_QUAR_MAX_BYTES) q->ignored = q->st.ignored = true;
    if (q->ignored) { free(buf); LAGFX_WARN("g7-quarantine: %s could not be read within %u bytes: ignored as a whole", path, (unsigned)LAGFX_QUAR_MAX_BYTES); return; }
    q->need_nl = len && buf[len - 1u] != '\n';
    for (size_t off = 0; off < len; ) {
        const char *nl = memchr(buf + off, '\n', len - off);
        size_t ll = nl ? (size_t)(nl - (buf + off)) : len - off;
        lagfx_quar_entry_t e;
        q->st.lines++;
        if (lagfx_quar_parse_line(buf + off, ll, &e)) {
            if (q->n < LAGFX_QUAR_MAX_ENTRIES) q->e[q->n++] = e, q->st.entries++;
        } else if (ll >= sizeof QUAR_TAG1 - 1u && !memcmp(buf + off, QUAR_TAG1, sizeof QUAR_TAG1 - 1u)) q->st.old_lines++;   /* the shader-pair-only format: never applied */
        else q->st.bad_lines++;
        off += ll + (nl ? 1u : 0u);
    }
    free(buf);
    recount(q);
    LAGFX_WARN("g7-quarantine: file=%s lines=%u entries=%u this_device_driver_lib[strong=%u suspect_qualified=%u suspect_pending=%u] ignored[other_device_driver_or_lib=%u old_format=%u unparsable=%u] (strong = device lost while compiling that pipeline; suspect = device lost under an exec that drew with it, qualified when it was that exec's only pipeline or seen in 2 runs; only mode 'apply' skips strong + qualified)",
               path, q->st.lines, q->st.entries, q->st.strong, q->st.suspect_qualified, q->st.suspect_pending, q->st.other, q->st.old_lines, q->st.bad_lines);
}

lagfx_quar_verdict_t lagfx_quar_verdict(lagfx_quar_t *q, const char *path, const lagfx_quar_key_t *key) {
    if (!q || !path || !key) return LAGFX_QUAR_CLEAN;
    pthread_mutex_lock(&q->mu);
    load(q, path);
    const lagfx_quar_verdict_t v = q->have_dev && !q->ignored ? classify(q, &q->dev, key) : LAGFX_QUAR_CLEAN;
    if (v == LAGFX_QUAR_STRONG || v == LAGFX_QUAR_SUSPECT_QUALIFIED) q->st.matched++;
    pthread_mutex_unlock(&q->mu);
    return v;
}
bool lagfx_quar_match(lagfx_quar_t *q, const char *path, const lagfx_quar_key_t *key) {
    const lagfx_quar_verdict_t v = lagfx_quar_verdict(q, path, key);
    return v == LAGFX_QUAR_STRONG || v == LAGFX_QUAR_SUSPECT_QUALIFIED;
}

int lagfx_quar_record(lagfx_quar_t *q, const char *path, const lagfx_quar_key_t *key, const char *why, uint32_t cnt) {
    if (!q || !path || !key) return 0;
    int rc = 0;
    pthread_mutex_lock(&q->mu);
    load(q, path);
    lagfx_quar_entry_t e;
    memset(&e, 0, sizeof e);
    char line[LAGFX_QUAR_LINE_MAX + 3u];
    size_t n = 0;
    if (!q->have_dev || !why_ok(why)) goto out;
    {   /* nothing new: a strong entry exists; or (suspect) the key already applies, or this run already said so */
        const lagfx_quar_verdict_t v = classify(q, &q->dev, key);
        bool dup = v == LAGFX_QUAR_STRONG;
        if (!dup && !why_strong(why)) {
            dup = v == LAGFX_QUAR_SUSPECT_QUALIFIED;
            for (uint32_t i = 0; i < q->n && !dup; i++) dup = q->e[i].run == q->run && key_eq(&q->e[i].key, key) && dev_eq(&q->e[i].dev, &q->dev);
        }
        if (dup) { q->st.record_dup++; goto out; }
    }
    if (q->ignored || q->st.lines >= LAGFX_QUAR_MAX_ENTRIES || q->n >= LAGFX_QUAR_MAX_ENTRIES) {
        q->st.record_full++;
        if (!q->said_full) { q->said_full = true; LAGFX_WARN("g7-quarantine: %s is %s: no new entry is written", path, q->ignored ? "ignored (see above)" : "full (256 lines)"); }
        goto out;
    }
    e.dev = q->dev, e.run = q->run, e.key = *key, e.n = cnt < 1u ? 1u : cnt > 9999u ? 9999u : cnt;
    snprintf(e.why, sizeof e.why, "%s", why);
    if (q->need_nl) line[n++] = '\n';   /* ends a torn last line, so this entry starts a line of its own */
    {
        size_t ln = lagfx_quar_format_line(line + n, sizeof line - n, &e);
        if (!ln) goto out;
        n += ln;
    }
    q->e[q->n++] = e, q->st.entries++;   /* remembered even if the write below fails: one attempt per key, never a retry storm on a broken file system */
    recount(q);
    {
        int fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOCTTY, 0600);
        bool ok = fd >= 0;
        if (ok) {
            ssize_t w;
            do w = write(fd, line, n); while (w < 0 && errno == EINTR);   /* ONE write per line: with O_APPEND a line is never interleaved with another process's line */
            ok = w == (ssize_t)n;
            if (ok && fsync(fd) != 0 && errno != EINVAL && errno != EROFS) ok = false;   /* EINVAL: the file kind has no fsync (a pipe-like test target): the write itself went through */
            if (close(fd) != 0) ok = false;
        }
        if (ok) q->st.recorded++, q->st.lines++, q->need_nl = false, rc = 1;
        else {
            q->st.io_errors++;
            if (fd >= 0) q->need_nl = true;   /* a short write may have left a torn line */
            if (!q->said_io) { q->said_io = true; LAGFX_WARN("g7-quarantine: writing %s failed (errno %d): this entry is not remembered across runs", path, errno); }
        }
    }
out:
    pthread_mutex_unlock(&q->mu);
    return rc;
}

void lagfx_quar_stats(lagfx_quar_t *q, lagfx_quar_stats_t *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!q) return;
    pthread_mutex_lock(&q->mu);
    *out = q->st;
    pthread_mutex_unlock(&q->mu);
}
