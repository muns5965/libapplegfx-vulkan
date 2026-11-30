/* See repro-judge.h. SPDX-License-Identifier: MIT */
#include "repro-judge.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int have_build, reproduced, recorded, vk, consistent;
    int have_draw, verdict; unsigned known, changed, w, h, ncol, off[4]; int fmt[4];
} obs_t;

static const char *find_line(const char *rep, const char *tag) {   /* the LAST line starting with tag */
    const char *last = NULL, *p = rep;
    size_t n = strlen(tag);
    while (p && *p) {
        if (!strncmp(p, tag, n)) last = p;
        p = strchr(p, '\n'); if (p) p++;
    }
    return last;
}
static int kv_int(const char *line, const char *key, long long *out) {   /* "key=<int>" as a whole token on the line */
    size_t n = strlen(key);
    const char *p = line, *e = strchr(line, '\n');
    size_t len = e ? (size_t)(e - line) : strlen(line);
    for (; p < line + len; p++) if ((p == line || p[-1] == ' ') && !strncmp(p, key, n) && p[n] == '=') { char *end; *out = strtoll(p + n + 1, &end, 0); return end != p + n + 1; }
    return 0;
}
static int kv_list(const char *line, const char *key, long long *out, int n) {   /* "key=a,b,c,d" */
    size_t kn = strlen(key);
    const char *p = line, *e = strchr(line, '\n');
    size_t len = e ? (size_t)(e - line) : strlen(line);
    for (; p < line + len; p++) if ((p == line || p[-1] == ' ') && !strncmp(p, key, kn) && p[kn] == '=') {
        const char *q = p + kn + 1; int i = 0;
        while (i < n) { char *end; out[i] = strtoll(q, &end, 0); if (end == q) return 0; i++; q = end; if (*q == ',') q++; else break; }
        return i == n;
    }
    return 0;
}
static void parse_obs(const char *rep, obs_t *o) {
    memset(o, 0, sizeof *o);
    const char *l = find_line(rep, "REPRO-OBS-BUILD:");
    long long v;
    if (l) {
        o->have_build = 1;
        if (kv_int(l, "reproduced", &v)) o->reproduced = (int)v;
        if (kv_int(l, "recorded", &v)) o->recorded = (int)v;
        if (kv_int(l, "vk", &v)) o->vk = (int)v;
        if (kv_int(l, "consistent", &v)) o->consistent = (int)v;
    }
    l = find_line(rep, "REPRO-OBS-DRAW:");
    if (l) {
        long long a[4];
        o->have_draw = 1;
        if (kv_int(l, "verdict", &v)) o->verdict = (int)v;
        if (kv_int(l, "known", &v)) o->known = (unsigned)v;
        if (kv_int(l, "changed", &v)) o->changed = (unsigned)v;
        if (kv_int(l, "w", &v)) o->w = (unsigned)v;
        if (kv_int(l, "h", &v)) o->h = (unsigned)v;
        if (kv_int(l, "ncol", &v)) o->ncol = (unsigned)v;
        if (kv_list(l, "off", a, 4)) for (int i = 0; i < 4; i++) o->off[i] = (unsigned)a[i];
        if (kv_list(l, "fmt", a, 4)) for (int i = 0; i < 4; i++) o->fmt[i] = (int)a[i];
    }
}

/* key == prefix <digit> suffix exactly (sscanf alone also "matches" when the literal suffix differs) */
static int keyk(const char *key, const char *prefix, const char *suffix, unsigned *k) {
    size_t pl = strlen(prefix);
    if (strncmp(key, prefix, pl) || !isdigit((unsigned char)key[pl])) return 0;
    *k = (unsigned)(key[pl] - '0');
    return !strcmp(key + pl + 1, suffix);
}
static const char *vname(int v) {
    static const char *n[] = { "not_run", "completed", "skipped", "build_failed", "submit_failed", "fence_timeout", "device_lost" };
    return v >= 0 && v < 7 ? n[v] : "?";
}

/* 8-bit formats the PPM comparison understands: returns the byte index of R, G, B in a pixel, 0 = not supported */
static int rgb_order(int vkfmt, int *r, int *g, int *b) {
    if (vkfmt == 37 || vkfmt == 43) { *r = 0; *g = 1; *b = 2; return 1; }   /* R8G8B8A8_UNORM / _SRGB */
    if (vkfmt == 44 || vkfmt == 50) { *r = 2; *g = 1; *b = 0; return 1; }   /* B8G8R8A8_UNORM / _SRGB */
    return 0;
}

static uint8_t *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return NULL; }
    uint8_t *b = malloc((size_t)sz + 1);
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[sz] = 0; *n = (size_t)sz; }
    return b;
}
static int load_dump(const char *dir, unsigned k, uint8_t **px, unsigned *w, unsigned *h, int *fmt, unsigned *bpp, char *err, size_t en) {
    char p[1300]; size_t n = 0;
    if (!dir || !dir[0]) { snprintf(err, en, "image%u: no draw dump directory (the draw did not run, or LAGFX_REPRO_DRAW_DUMP is unset)", k); return -1; }
    snprintf(p, sizeof p, "%s/colour%u.txt", dir, k);
    FILE *f = fopen(p, "r");
    if (!f || fscanf(f, "%u %u %d %u", w, h, fmt, bpp) != 4) { if (f) fclose(f); snprintf(err, en, "image%u: no readback of attachment %u in the dump (%s)", k, k, p); return -1; }
    fclose(f);
    snprintf(p, sizeof p, "%s/colour%u.raw", dir, k);
    *px = read_file(p, &n);
    if (!*px || n != (size_t)*w * *h * *bpp) { free(*px); *px = NULL; snprintf(err, en, "image%u: dump %s is missing or has the wrong size", k, p); return -1; }
    return 0;
}

int lagfx_repro_judge_write_ppm(const char *dir, unsigned k, const char *path) {
    uint8_t *px; unsigned w, h, bpp; int fmt, r, g, b; char e[200];
    if (load_dump(dir, k, &px, &w, &h, &fmt, &bpp, e, sizeof e) || !rgb_order(fmt, &r, &g, &b)) { free(px); return -1; }
    FILE *f = fopen(path, "wb");
    if (!f) { free(px); return -1; }
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (size_t i = 0; i < (size_t)w * h; i++) { const uint8_t *q = px + i * bpp; uint8_t c[3] = { q[r], q[g], q[b] }; fwrite(c, 1, 3, f); }
    fclose(f); free(px);
    return 0;
}

/* returns 1 pass, 0 fail, -1 error; sets reason */
static int judge_image(const char *dir, unsigned k, const char *file, long tol, long maxdiff, char *why, size_t wn) {
    uint8_t *act = NULL; unsigned w, h, bpp; int fmt, r = 0, g = 0, b = 0;
    if (load_dump(dir, k, &act, &w, &h, &fmt, &bpp, why, wn)) return -1;
    size_t en = 0; uint8_t *ex = read_file(file, &en);
    if (!ex) { free(act); snprintf(why, wn, "image%u: cannot read expected image %s", k, file); return -1; }
    size_t diff = 0, first = (size_t)-1; int maxd = 0;
    if (en >= 2 && ex[0] == 'P' && ex[1] == '6') {
        unsigned ew, eh, mv; int off = 0;
        if (sscanf((const char *)ex, "P6 %u %u %u%n", &ew, &eh, &mv, &off) != 3 || mv != 255) { free(act); free(ex); snprintf(why, wn, "image%u: %s is not a P6 8-bit PPM", k, file); return -1; }
        const uint8_t *d = ex + off + 1;   /* one whitespace after maxval */
        if ((size_t)(d - ex) + (size_t)ew * eh * 3 > en) { free(act); free(ex); snprintf(why, wn, "image%u: %s is truncated", k, file); return -1; }
        if (!rgb_order(fmt, &r, &g, &b)) { free(act); free(ex); snprintf(why, wn, "image%u: attachment format %d cannot be compared with a PPM (use a .raw expectation)", k, fmt); return -1; }
        if (ew != w || eh != h) { free(act); free(ex); snprintf(why, wn, "image%u: size %ux%u, expected %ux%u", k, w, h, ew, eh); return 0; }
        for (size_t i = 0; i < (size_t)w * h; i++) {
            const uint8_t *q = act + i * bpp; const uint8_t *e = d + i * 3;
            int dr = abs((int)q[r] - e[0]), dg = abs((int)q[g] - e[1]), db = abs((int)q[b] - e[2]), m = dr > dg ? dr : dg; if (db > m) m = db;
            if (m > maxd) maxd = m;
            if (m > tol) { if (first == (size_t)-1) first = i; diff++; }
        }
    } else {
        if (en != (size_t)w * h * bpp) { free(act); free(ex); snprintf(why, wn, "image%u: expected %s has %zu bytes, the readback has %zu (%ux%u, %u bytes/pixel)", k, file, en, (size_t)w * h * bpp, w, h, bpp); return 0; }
        for (size_t i = 0; i < (size_t)w * h; i++) {
            int m = 0;
            for (unsigned c = 0; c < bpp; c++) { int d = abs((int)act[i * bpp + c] - (int)ex[i * bpp + c]); if (d > m) m = d; }
            if (m > maxd) maxd = m;
            if (m > tol) { if (first == (size_t)-1) first = i; diff++; }
        }
    }
    free(act); free(ex);
    if ((long long)diff > maxdiff) { snprintf(why, wn, "image%u: %zu of %u pixels differ by more than %ld (max channel difference %d; first at x=%zu y=%zu); allowed %ld", k, diff, w * h, tol, maxd, first % w, first / w, maxdiff); return 0; }
    snprintf(why, wn, "image%u matches (%zu pixel(s) beyond tolerance %ld, allowed %ld, max channel difference %d)", k, diff, tol, maxdiff, maxd);
    return 1;
}

int lagfx_repro_judge(const char *report, const char *expect, const char *dump_dir, char *reason, size_t rn) {
    obs_t o; parse_obs(report ? report : "", &o);
    char *text = strdup(expect ? expect : ""); char *save = NULL;
    int nkeys = 0, fails = 0, rc;
    char msg[1500] = "", ok[1500] = "";
    long tol[4] = { 1, 1, 1, 1 }, maxdiff[4] = { 0 };
    char *img[4] = { 0 };
    /* first pass: numeric image options (order independent) */
    for (char *ln = strtok_r(text, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
        char *h = strchr(ln, '#'); if (h) *h = 0;
        while (*ln && isspace((unsigned char)*ln)) ln++;
        char *eq = strchr(ln, '='); if (!eq) continue;
        *eq = 0; char *key = ln, *val = eq + 1;
        for (char *t = key + strlen(key); t > key && isspace((unsigned char)t[-1]); ) *--t = 0;
        while (*val && isspace((unsigned char)*val)) val++;
        for (char *t = val + strlen(val); t > val && isspace((unsigned char)t[-1]); ) *--t = 0;
        unsigned k;
#define BAD(...) do { snprintf(reason, rn, __VA_ARGS__); free(text); for (int z = 0; z < 4; z++) free(img[z]); return -1; } while (0)
#define ADD(buf, ...) do { size_t l_ = strlen(buf); snprintf(buf + l_, sizeof buf - l_, __VA_ARGS__); } while (0)
        nkeys++;
        if (!strcmp(key, "reproduced")) {
            if (!o.have_build) { fails++; ADD(msg, "%sreproduced: no rebuild result in the report (the bundle did not get as far as the as-is rebuild); ", ""); continue; }
            int want = atoi(val);
            if (o.reproduced == want) ADD(ok, "reproduced=%d; ", want); else { fails++; ADD(msg, "reproduced=%d expected %d (recorded %d, rebuilt %d, consistent %d); ", o.reproduced, want, o.recorded, o.vk, o.consistent); }
        } else if (!strcmp(key, "build_result")) {
            if (!o.have_build) { fails++; ADD(msg, "build_result: no rebuild result in the report; "); continue; }
            int want = atoi(val);
            if (o.vk == want) ADD(ok, "build_result=%d; ", want); else { fails++; ADD(msg, "build_result %d expected %d; ", o.vk, want); }
        } else if (!strcmp(key, "draw")) {
            int want = -1; for (int v = 0; v < 7; v++) if (!strcmp(val, vname(v))) want = v;
            if (want < 0) BAD("unknown draw verdict '%s' in the expectation", val);
            if (!o.have_draw) { fails++; ADD(msg, "draw: the draw did not run (pass --draw); "); continue; }
            if (o.verdict == want) ADD(ok, "draw=%s; ", val); else { fails++; ADD(msg, "draw verdict %s expected %s; ", vname(o.verdict), val); }
        } else if (!strcmp(key, "output_changed")) {
            if (!o.have_draw || o.verdict != 1) { fails++; ADD(msg, "output_changed: no completed draw (verdict %s); ", o.have_draw ? vname(o.verdict) : "not run"); continue; }
            unsigned want = 0; int any = 0;
            if (!strcmp(val, "none")) want = 0; else if (!strcmp(val, "any")) any = 1;
            else for (char *p = val; *p; ) { char *e; unsigned long k2 = strtoul(p, &e, 10); if (e == p || k2 > 3) BAD("bad attachment list '%s' in output_changed", val); want |= 1u << k2; p = e; if (*p == ',') p++; }
            if (o.known != (o.ncol >= 4 ? 15u : (1u << o.ncol) - 1u)) { fails++; ADD(msg, "output_changed: attachment format not checked (known mask 0x%x of %u): cannot judge; ", o.known, o.ncol); continue; }
            int good = any ? o.changed != 0 : o.changed == want;
            if (good) ADD(ok, "output_changed=%s (mask 0x%x); ", val, o.changed); else { fails++; ADD(msg, "output changed mask 0x%x, expected %s; ", o.changed, val); }
        } else if (keyk(key, "min_changed_px", "", &k) || keyk(key, "max_changed_px", "", &k)) {
            if (k > 3) BAD("attachment %u out of range in %s", k, key);
            if (!o.have_draw || o.verdict != 1) { fails++; ADD(msg, "%s: no completed draw; ", key); continue; }
            long long n = atoll(val); int is_min = key[1] == 'i';
            if (is_min ? (long long)o.off[k] >= n : (long long)o.off[k] <= n) ADD(ok, "%s=%lld (observed %u); ", key, n, o.off[k]); else { fails++; ADD(msg, "attachment %u: %u changed pixels, %s %lld; ", k, o.off[k], is_min ? "need at least" : "allowed at most", n); }
        } else if (keyk(key, "image", "_tol", &k) && k < 4) { tol[k] = atol(val);
        } else if (keyk(key, "image", "_max_diff_px", &k) && k < 4) { maxdiff[k] = atol(val);
        } else if (keyk(key, "image", "", &k) && k < 4) { free(img[k]); img[k] = strdup(val);
        } else BAD("unknown expectation key '%s'", key);
    }
    for (unsigned k = 0; k < 4; k++) if (img[k]) {
        char why[600];
        if (!o.have_draw || o.verdict != 1) { fails++; ADD(msg, "image%u: no completed draw; ", k); continue; }
        int r = judge_image(dump_dir, k, img[k], tol[k], maxdiff[k], why, sizeof why);
        if (r < 0) BAD("%s", why);
        if (r) ADD(ok, "%s; ", why); else { fails++; ADD(msg, "%s; ", why); }
    }
    if (!nkeys) BAD("the expectation file has no key=value lines: nothing to judge");
    rc = fails ? 0 : 1;
    char *src = rc ? ok : msg; size_t l = strlen(src);
    if (l >= 2 && src[l - 2] == ';') src[l - 2] = 0;
    snprintf(reason, rn, "%s", src);
    free(text); for (int z = 0; z < 4; z++) free(img[z]);
    return rc;
#undef BAD
#undef ADD
}
