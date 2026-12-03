/* SPDX-License-Identifier: MIT */
/* Learned pipeline quarantine: file format, load, match, append. See quarantine.h. No Vulkan types here (host-testable without a device). */
#include "quarantine.h"
#include "../common/log.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

struct lagfx_quar {
    pthread_mutex_t mu;
    bool have_dev, loaded, ignored, need_nl, said_full, said_io;   /* need_nl: the file does not end with a newline (torn last line): the next append starts with one */
    lagfx_quar_dev_t dev;
    lagfx_quar_entry_t e[LAGFX_QUAR_MAX_ENTRIES]; uint32_t n;
    lagfx_quar_stats_t st;
};

const char *lagfx_quar_env_path(void) { const char *e = getenv("LAGFX_QUARANTINE_FILE"); return e && *e ? e : NULL; }

lagfx_quar_t *lagfx_quar_new(void) {
    lagfx_quar_t *q = calloc(1, sizeof *q);
    if (!q) return NULL;
    pthread_mutex_init(&q->mu, NULL);
    return q;
}
void lagfx_quar_free(lagfx_quar_t *q) { if (!q) return; pthread_mutex_destroy(&q->mu); free(q); }

static bool dev_eq(const lagfx_quar_dev_t *a, const lagfx_quar_dev_t *b) { return a->vendor == b->vendor && a->device == b->device && a->driver_version == b->driver_version && a->driver_name == b->driver_name; }
static bool why_ok(const char *w) { size_t n = w ? strlen(w) : 0; if (n < 1 || n > 8) return false; for (size_t i = 0; i < n; i++) if (w[i] < 'a' || w[i] > 'z') return false; return true; }

void lagfx_quar_set_device(lagfx_quar_t *q, const lagfx_quar_dev_t *dev) {
    if (!q || !dev) return;
    pthread_mutex_lock(&q->mu);
    q->dev = *dev, q->have_dev = true;
    q->st.applicable = 0;
    for (uint32_t i = 0; i < q->n; i++) if (dev_eq(&q->e[i].dev, dev)) q->st.applicable++;
    pthread_mutex_unlock(&q->mu);
}

size_t lagfx_quar_format_line(char *buf, size_t cap, const lagfx_quar_entry_t *e) {
    if (!buf || !e || !why_ok(e->why)) return 0;
    int n = snprintf(buf, cap, "lagfx-quarantine-1 vendor=%08x device=%08x driver_version=%08x driver_name=%016llx vs=%016llx fs=%016llx why=%s\n", e->dev.vendor, e->dev.device, e->dev.driver_version,
                     (unsigned long long)e->dev.driver_name, (unsigned long long)e->vs, (unsigned long long)e->fs, e->why);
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
    uint64_t ve, de, dv, dn, vs, fs;
    if (!lit(&p, end, "lagfx-quarantine-1 ") || !hexfield(&p, end, "vendor", 8, &ve) || !lit(&p, end, " ") || !hexfield(&p, end, "device", 8, &de) || !lit(&p, end, " ") ||
        !hexfield(&p, end, "driver_version", 8, &dv) || !lit(&p, end, " ") || !hexfield(&p, end, "driver_name", 16, &dn) || !lit(&p, end, " ") || !hexfield(&p, end, "vs", 16, &vs) ||
        !lit(&p, end, " ") || !hexfield(&p, end, "fs", 16, &fs) || !lit(&p, end, " why=")) return false;
    size_t wl = (size_t)(end - p);
    lagfx_quar_entry_t e;
    memset(&e, 0, sizeof e);
    if (wl < 1 || wl > 8) return false;
    memcpy(e.why, p, wl);
    if (strlen(e.why) != wl || !why_ok(e.why)) return false;   /* an embedded NUL or anything but [a-z] */
    e.dev.vendor = (uint32_t)ve, e.dev.device = (uint32_t)de, e.dev.driver_version = (uint32_t)dv, e.dev.driver_name = dn, e.vs = vs, e.fs = fs;
    *out = e;
    return true;
}

static bool known(const lagfx_quar_t *q, const lagfx_quar_dev_t *d, uint64_t vs, uint64_t fs) {
    for (uint32_t i = 0; i < q->n; i++) if (q->e[i].vs == vs && q->e[i].fs == fs && dev_eq(&q->e[i].dev, d)) return true;
    return false;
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
            if (q->n < LAGFX_QUAR_MAX_ENTRIES && !known(q, &e.dev, e.vs, e.fs)) {
                q->e[q->n++] = e, q->st.entries++;
                if (q->have_dev && dev_eq(&e.dev, &q->dev)) q->st.applicable++;
            }
        } else q->st.bad_lines++;
        off += ll + (nl ? 1u : 0u);
    }
    free(buf);
    LAGFX_WARN("g7-quarantine: file=%s lines=%u entries=%u for_this_device_and_driver=%u unparsable=%u (an entry = a pipeline that was in use when the device was lost on an earlier run; it is not built on this device + driver version)",
               path, q->st.lines, q->st.entries, q->st.applicable, q->st.bad_lines);
}

bool lagfx_quar_match(lagfx_quar_t *q, const char *path, uint64_t vs, uint64_t fs) {
    if (!q || !path) return false;
    pthread_mutex_lock(&q->mu);
    load(q, path);
    const bool hit = q->have_dev && !q->ignored && known(q, &q->dev, vs, fs);
    if (hit) q->st.matched++;
    pthread_mutex_unlock(&q->mu);
    return hit;
}

int lagfx_quar_record(lagfx_quar_t *q, const char *path, uint64_t vs, uint64_t fs, const char *why) {
    if (!q || !path) return 0;
    int rc = 0;
    pthread_mutex_lock(&q->mu);
    load(q, path);
    lagfx_quar_entry_t e;
    memset(&e, 0, sizeof e);
    char line[LAGFX_QUAR_LINE_MAX + 3u];
    size_t n = 0;
    if (!q->have_dev || !why_ok(why)) goto out;
    if (known(q, &q->dev, vs, fs)) { q->st.record_dup++; goto out; }
    if (q->ignored || q->st.lines >= LAGFX_QUAR_MAX_ENTRIES || q->n >= LAGFX_QUAR_MAX_ENTRIES) {
        q->st.record_full++;
        if (!q->said_full) { q->said_full = true; LAGFX_WARN("g7-quarantine: %s is %s: no new entry is written", path, q->ignored ? "ignored (see above)" : "full (256 lines)"); }
        goto out;
    }
    e.dev = q->dev, e.vs = vs, e.fs = fs;
    snprintf(e.why, sizeof e.why, "%s", why);
    if (q->need_nl) line[n++] = '\n';   /* ends a torn last line, so this entry starts a line of its own */
    {
        size_t ln = lagfx_quar_format_line(line + n, sizeof line - n, &e);
        if (!ln) goto out;
        n += ln;
    }
    q->e[q->n++] = e, q->st.entries++, q->st.applicable++;   /* remembered even if the write below fails: one attempt per key, never a retry storm on a broken file system */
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
