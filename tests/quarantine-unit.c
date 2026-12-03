/*
 * Learned pipeline quarantine: file format and file handling (no Vulkan device needed)
 * tests/quarantine-unit.c
 *
 *   1. format -> parse round trip; strict parser (wrong tag, short / long hex, upper case, trailing bytes, embedded NUL, bad why).
 *   2. record -> a new object on the same file matches; an entry of another device / driverVersion / driver name does NOT apply.
 *   3. duplicates are not written twice; no device set = nothing matches, nothing written; NULL path = inert.
 *   4. corrupt file (binary garbage, half lines, NUL bytes) is ignored line by line, valid lines among garbage still apply; a torn last line does not swallow the next append.
 *   5. oversized file / directory / unwritable path: ignored as a whole, nothing written, no crash.
 *   6. the file is capped at LAGFX_QUAR_MAX_ENTRIES lines.
 *   7. concurrent records from several threads: every line is whole.
 *   8. version 2 policy: version-1 lines are counted and never applied; the descriptor hash is part of the key; why=compile (strong) applies at once; a suspect applies with n=1 or after
 *      a second RUN recorded it, not before; another library build id is another device; what is (not) written twice; the per-verdict counters.
 *   9. LAGFX_QUARANTINE_MODE: unset / "record" / unknown = record, "apply" = apply, file unset = off.
 * SPDX-License-Identifier: MIT
 */
#include "vulkan/quarantine.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_fail;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL: %s (line %d)\n", m, __LINE__); g_fail++; } else printf("PASS: %s\n", m); } while (0)

static char g_dir[256], g_path[320];
static const lagfx_quar_dev_t DEV = { 0x5143u, 0x44050a31u, 0x06400003u, 0x1122334455667788ull, 0x0badc0de0badc0deull };

static size_t slurp(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    size_t n = fread(buf, 1, cap - 1, f); fclose(f); buf[n] = 0; return n;
}
static void spit(const char *path, const void *d, size_t n) { FILE *f = fopen(path, "wb"); if (!f) abort(); if (n && fwrite(d, 1, n, f) != n) abort(); fclose(f); }
static unsigned count_lines(const char *path) { static char b[200000]; size_t n = slurp(path, b, sizeof b); unsigned c = 0; for (size_t i = 0; i < n; i++) c += b[i] == '\n'; return c; }
/* The tests of the file handling (1..7) use one descriptor hash and "the only pipeline of its exec" (n = 1): such an entry applies at once, like every entry of format 1 did. */
#define DESC 0x0d0d0d0d0d0d0d0dull
#define K(vs, fs) (&(lagfx_quar_key_t){ (vs), (fs), DESC })
#define lagfx_quar_match(q, path, vs, fs) (lagfx_quar_match)((q), (path), K(vs, fs))
#define lagfx_quar_record(q, path, vs, fs, why) (lagfx_quar_record)((q), (path), K(vs, fs), (why), 1u)
#define ENTRY(vs_, fs_, why_) { .dev = DEV, .run = 0x7001ull, .key = { (vs_), (fs_), DESC }, .why = why_, .n = 1u }
static lagfx_quar_t *mkq(const lagfx_quar_dev_t *d) { lagfx_quar_t *q = lagfx_quar_new(); if (!q) abort(); if (d) lagfx_quar_set_device(q, d); return q; }

static void test_format(void) {
    lagfx_quar_entry_t e = { .dev = { 0x5143u, 0x44050a31u, 0x06400003u, 0x1122334455667788ull, 0x99aabbccddeeff00ull }, .run = 0x0102030405060708ull, .key = { 0xdeadbeef00112233ull, 0x0123456789abcdefull, 0xfeedfacecafef00dull }, .why = "exec", .n = 3u }, o;
    char line[320];
    size_t n = lagfx_quar_format_line(line, sizeof line, &e);
    CHECK(n && line[n - 1] == '\n' && n - 1 <= LAGFX_QUAR_LINE_MAX, "format: one line with a newline, within the line bound");
    CHECK(!strcmp(line, "lagfx-quarantine-2 vendor=00005143 device=44050a31 driver_version=06400003 driver_name=1122334455667788 lib=99aabbccddeeff00 run=0102030405060708 vs=deadbeef00112233 fs=0123456789abcdef desc=feedfacecafef00d why=exec n=3\n"), "format: the documented text");
    memset(&o, 0xff, sizeof o);
    CHECK(lagfx_quar_parse_line(line, n - 1, &o) && o.dev.vendor == e.dev.vendor && o.dev.device == e.dev.device && o.dev.driver_version == e.dev.driver_version && o.dev.driver_name == e.dev.driver_name && o.dev.lib == e.dev.lib &&
          o.run == e.run && o.key.vs == e.key.vs && o.key.fs == e.key.fs && o.key.desc == e.key.desc && !strcmp(o.why, "exec") && o.n == 3u, "parse: round trip (device, lib, run, vs, fs, desc, why, n)");
    CHECK(!lagfx_quar_parse_line(line, n, &o), "parse: the newline is not part of a line");
    char t[320];
    char *w = strstr(line, " why=exec"); size_t wo = (size_t)(w - line) + 5u;   /* offset of the why text */
    memcpy(t, line, n); t[17] = '1'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: the version-1 tag is refused");
    memcpy(t, line, n); t[17] = '3'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: another format version is refused");
    memcpy(t, line, n); t[26] = 'G'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: non-hex digit refused");
    memcpy(t, line, n); t[30] = 'A'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: upper-case hex refused (format_line never writes it)");
    memcpy(t, line, n); t[wo + 1] = '7'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: why outside [a-z] refused");
    memcpy(t, line, n); t[wo + 2] = 0; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: embedded NUL refused");
    snprintf(t, sizeof t, "%.*s extra", (int)(n - 1), line); CHECK(!lagfx_quar_parse_line(t, strlen(t), &o), "parse: trailing bytes refused");
    CHECK(!lagfx_quar_parse_line(line, 40, &o) && !lagfx_quar_parse_line("", 0, &o) && !lagfx_quar_parse_line(NULL, 0, &o), "parse: truncated / empty / NULL refused");
    CHECK(!lagfx_quar_parse_line(line, n - 2, &o) && !lagfx_quar_parse_line(line, n - 4, &o), "parse: a line without its n value / without the n field is refused");
    memcpy(t, line, n); t[n - 2] = '0'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: n=0 refused");
    snprintf(t, sizeof t, "%.*s03", (int)(n - 2), line); CHECK(!lagfx_quar_parse_line(t, strlen(t), &o), "parse: n with a leading zero refused");
    snprintf(t, sizeof t, "%.*s12345", (int)(n - 2), line); CHECK(!lagfx_quar_parse_line(t, strlen(t), &o), "parse: n of 5 digits refused");
    snprintf(t, sizeof t, "%.*s9999", (int)(n - 2), line); CHECK(lagfx_quar_parse_line(t, strlen(t), &o) && o.n == 9999u, "parse: n=9999 accepted");
    snprintf(t, sizeof t, "%.*s3x", (int)(n - 2), line); CHECK(!lagfx_quar_parse_line(t, strlen(t), &o), "parse: n with a non-digit refused");
    lagfx_quar_entry_t bad = e; snprintf(bad.why, sizeof bad.why, "a b");
    CHECK(lagfx_quar_format_line(line, sizeof line, &bad) == 0 && lagfx_quar_format_line(line, 20, &e) == 0, "format: bad why / too small buffer -> 0");
    bad = e; bad.n = 0; CHECK(lagfx_quar_format_line(line, sizeof line, &bad) == 0, "format: n=0 -> 0");
    bad = e; bad.n = 10000u; CHECK(lagfx_quar_format_line(line, sizeof line, &bad) == 0, "format: n=10000 -> 0");
    bad = e; snprintf(bad.why, sizeof bad.why, "abcdefgh"); bad.n = 9999u; bad.dev.vendor = bad.dev.device = bad.dev.driver_version = 0xffffffffu;
    n = lagfx_quar_format_line(line, sizeof line, &bad);
    CHECK(n && n <= 256u && n - 1u <= LAGFX_QUAR_LINE_MAX && lagfx_quar_parse_line(line, n - 1, &o) && o.n == 9999u && !strcmp(o.why, "abcdefgh"), "format: the longest line fits LAGFX_QUAR_LINE_MAX and 256 bytes with its newline");
}

static void test_roundtrip_and_device_key(void) {
    unlink(g_path);
    lagfx_quar_t *q = mkq(&DEV);
    CHECK(!lagfx_quar_match(q, g_path, 1, 2), "no file: nothing matches (and the file is not created by a match)");
    CHECK(access(g_path, F_OK) != 0, "match never creates the file");
    CHECK(lagfx_quar_record(q, g_path, 0xaaa, 0xbbb, "exec") == 1 && lagfx_quar_record(q, g_path, 0xccc, 0xddd, "compile") == 1, "two keys recorded");
    CHECK(lagfx_quar_record(q, g_path, 0xaaa, 0xbbb, "pending") == 0 && count_lines(g_path) == 2, "a known key is not written twice");
    CHECK(lagfx_quar_match(q, g_path, 0xaaa, 0xbbb), "the recording object knows its own entries");
    lagfx_quar_stats_t st; lagfx_quar_stats(q, &st);
    CHECK(st.recorded == 2 && st.record_dup == 1 && st.lines == 2 && st.io_errors == 0, "stats after recording");
    lagfx_quar_free(q);

    q = mkq(&DEV);   /* "the next run" */
    CHECK(lagfx_quar_match(q, g_path, 0xaaa, 0xbbb) && lagfx_quar_match(q, g_path, 0xccc, 0xddd), "new object, same device + driver: both entries apply");
    CHECK(!lagfx_quar_match(q, g_path, 0xaaa, 0xddd) && !lagfx_quar_match(q, g_path, 0xbbb, 0xaaa), "only the exact (vs, fs) pair matches");
    lagfx_quar_stats(q, &st); CHECK(st.entries == 2 && st.applicable == 2 && st.bad_lines == 0, "loaded: 2 entries, 2 applicable");
    lagfx_quar_free(q);

    lagfx_quar_dev_t d;
    d = DEV; d.driver_version++;      q = mkq(&d); CHECK(!lagfx_quar_match(q, g_path, 0xaaa, 0xbbb), "another driverVersion: NOT applied (a driver update gets a fresh chance)");
    lagfx_quar_stats(q, &st); CHECK(st.entries == 2 && st.applicable == 0 && st.other == 2, "...the entries are read but none is applicable (counted as another device's)"); lagfx_quar_free(q);
    d = DEV; d.device ^= 1u;          q = mkq(&d); CHECK(!lagfx_quar_match(q, g_path, 0xaaa, 0xbbb), "another deviceID: NOT applied"); lagfx_quar_free(q);
    d = DEV; d.vendor ^= 1u;          q = mkq(&d); CHECK(!lagfx_quar_match(q, g_path, 0xaaa, 0xbbb), "another vendorID: NOT applied"); lagfx_quar_free(q);
    d = DEV; d.driver_name ^= 1u;     q = mkq(&d); CHECK(!lagfx_quar_match(q, g_path, 0xaaa, 0xbbb), "another driver name: NOT applied");
    CHECK(lagfx_quar_record(q, g_path, 0xaaa, 0xbbb, "exec") == 1 && count_lines(g_path) == 3, "the same pipeline on another driver is its own entry");
    lagfx_quar_free(q);
    q = mkq(&DEV); CHECK(lagfx_quar_match(q, g_path, 0xaaa, 0xbbb), "...and the original device's entry still applies"); lagfx_quar_free(q);

    q = mkq(NULL);
    CHECK(!lagfx_quar_match(q, g_path, 0xaaa, 0xbbb) && lagfx_quar_record(q, g_path, 7, 8, "exec") == 0 && count_lines(g_path) == 3, "no device set: nothing matches, nothing written");
    CHECK(!lagfx_quar_match(q, NULL, 0xaaa, 0xbbb) && lagfx_quar_record(q, NULL, 7, 8, "exec") == 0 && !lagfx_quar_match(NULL, g_path, 1, 2) && lagfx_quar_record(NULL, g_path, 1, 2, "exec") == 0, "NULL path / NULL object: inert");
    lagfx_quar_free(q); lagfx_quar_free(NULL);
}

static void test_corrupt(void) {
    lagfx_quar_entry_t e = ENTRY(0x111, 0x222, "exec");
    char good[256], buf[4096]; size_t gn = lagfx_quar_format_line(good, sizeof good, &e), n = 0;
    static const unsigned char junk[] = { 0x00, 0xff, 0x7f, 'E', 'L', 'F', 0x00, '\n', 0x80, 0x81, '\n', '\n' };
    memcpy(buf + n, junk, sizeof junk); n += sizeof junk;
    n += (size_t)snprintf(buf + n, sizeof buf - n, "lagfx-quarantine-2 vendor=00005143 device=44050a31\n# a comment\nlagfx-quarantine-2 vendor=zz\n");
    memcpy(buf + n, good, gn); n += gn;
    memset(buf + n, 'x', 500); n += 500; buf[n++] = '\n';                       /* an over-long line */
    n += (size_t)snprintf(buf + n, sizeof buf - n, "lagfx-quarantine-2 vendor=00005143 device=44050a31 driver_version=06400003 driver_name=1122334455667788 lib=0000000000000000 run=0000000000007001 vs=0000000000000333 fs=00000000000");   /* torn last line, no newline */
    spit(g_path, buf, n);
    lagfx_quar_t *q = mkq(&DEV);
    CHECK(lagfx_quar_match(q, g_path, 0x111, 0x222), "garbage around it: the one valid line still applies");
    CHECK(!lagfx_quar_match(q, g_path, 0x333, 0), "the torn line is not an entry");
    lagfx_quar_stats_t st; lagfx_quar_stats(q, &st);
    CHECK(st.entries == 1 && st.bad_lines >= 6 && !st.ignored, "unparsable lines are counted, the file is not refused");
    CHECK(lagfx_quar_record(q, g_path, 0x444, 0x555, "exec") == 1, "an entry can still be appended");
    lagfx_quar_free(q);
    q = mkq(&DEV);
    CHECK(lagfx_quar_match(q, g_path, 0x444, 0x555) && lagfx_quar_match(q, g_path, 0x111, 0x222), "the append after a torn line starts its own line (readable by the next run)");
    lagfx_quar_free(q);

    unsigned char bin[3000]; for (size_t i = 0; i < sizeof bin; i++) bin[i] = (unsigned char)(i * 131u + 7u);
    spit(g_path, bin, sizeof bin);
    q = mkq(&DEV); CHECK(!lagfx_quar_match(q, g_path, 0x111, 0x222), "pure binary file: nothing applies, no crash"); lagfx_quar_free(q);
    spit(g_path, "", 0);
    q = mkq(&DEV); CHECK(!lagfx_quar_match(q, g_path, 0x111, 0x222) && lagfx_quar_record(q, g_path, 1, 2, "exec") == 1, "empty file: nothing applies, recording works"); lagfx_quar_free(q);
}

static void test_refused_files(void) {
    lagfx_quar_entry_t e = ENTRY(0x111, 0x222, "exec");
    char good[256]; size_t gn = lagfx_quar_format_line(good, sizeof good, &e);
    size_t big = LAGFX_QUAR_MAX_BYTES + 4096u; char *b = malloc(big); size_t n = 0;
    while (n + gn <= big) { memcpy(b + n, good, gn); n += gn; }
    spit(g_path, b, n); free(b);
    struct stat s0; stat(g_path, &s0);
    lagfx_quar_t *q = mkq(&DEV);
    CHECK(!lagfx_quar_match(q, g_path, 0x111, 0x222), "oversized file: ignored as a whole (even its valid lines)");
    CHECK(lagfx_quar_record(q, g_path, 0x999, 0x888, "exec") == 0, "oversized file: nothing is appended");
    struct stat s1; stat(g_path, &s1);
    lagfx_quar_stats_t st; lagfx_quar_stats(q, &st);
    CHECK(s0.st_size == s1.st_size && st.ignored && st.record_full == 1, "oversized file: untouched, counted");
    lagfx_quar_free(q);

    q = mkq(&DEV);
    CHECK(!lagfx_quar_match(q, g_dir, 1, 2) && lagfx_quar_record(q, g_dir, 1, 2, "exec") == 0, "a directory as the file: ignored, no crash");
    lagfx_quar_free(q);
    char nope[400]; snprintf(nope, sizeof nope, "%s/no-such-dir/q.txt", g_dir);
    q = mkq(&DEV);
    CHECK(!lagfx_quar_match(q, nope, 1, 2) && lagfx_quar_record(q, nope, 1, 2, "exec") == 0, "unwritable path: record fails softly");
    lagfx_quar_stats(q, &st); CHECK(st.io_errors == 1 && st.recorded == 0, "...and is counted as an I/O error");
    CHECK(lagfx_quar_record(q, nope, 1, 2, "exec") == 0 && (lagfx_quar_stats(q, &st), st.io_errors == 1), "...once per key (no retry storm)");
    lagfx_quar_free(q);
    unlink(g_path);
}

static void test_cap(void) {
    unlink(g_path);
    lagfx_quar_t *q = mkq(&DEV);
    unsigned ok = 0;
    for (unsigned i = 0; i < LAGFX_QUAR_MAX_ENTRIES + 40u; i++) ok += (unsigned)lagfx_quar_record(q, g_path, 0x1000u + i, 0x2000u + i, "exec");
    lagfx_quar_stats_t st; lagfx_quar_stats(q, &st);
    CHECK(ok == LAGFX_QUAR_MAX_ENTRIES && count_lines(g_path) == LAGFX_QUAR_MAX_ENTRIES && st.record_full == 40, "the file stops at 256 lines");
    lagfx_quar_free(q);
    q = mkq(&DEV);
    CHECK(lagfx_quar_match(q, g_path, 0x1000u, 0x2000u) && lagfx_quar_match(q, g_path, 0x1000u + 255u, 0x2000u + 255u) && !lagfx_quar_match(q, g_path, 0x1000u + 256u, 0x2000u + 256u), "a full file loads: 256 entries apply");
    CHECK(lagfx_quar_record(q, g_path, 0x9999, 0x9999, "exec") == 0 && count_lines(g_path) == LAGFX_QUAR_MAX_ENTRIES, "a full file is not appended to by a later run either");
    struct stat sb; stat(g_path, &sb);
    CHECK((uint64_t)sb.st_size <= LAGFX_QUAR_MAX_BYTES, "256 lines fit the byte limit (a full file is never 'oversized')");
    lagfx_quar_free(q);
    unlink(g_path);
}

static lagfx_quar_t *g_tq;
static void *rec_thread(void *a) { unsigned base = (unsigned)(uintptr_t)a; for (unsigned i = 0; i < 20; i++) lagfx_quar_record(g_tq, g_path, base + i, base, "compile"); return NULL; }
static void test_threads(void) {
    unlink(g_path);
    g_tq = mkq(&DEV);
    pthread_t th[4];
    for (unsigned i = 0; i < 4; i++) pthread_create(&th[i], NULL, rec_thread, (void *)(uintptr_t)(0x10000u * (i + 1u)));
    for (unsigned i = 0; i < 4; i++) pthread_join(th[i], NULL);
    lagfx_quar_free(g_tq);
    lagfx_quar_t *q = mkq(&DEV);
    bool all = true;
    for (unsigned t = 1; t <= 4; t++) for (unsigned i = 0; i < 20; i++) all &= lagfx_quar_match(q, g_path, 0x10000u * t + i, 0x10000u * t);
    lagfx_quar_stats_t st; lagfx_quar_stats(q, &st);
    CHECK(all && st.entries == 80 && st.bad_lines == 0 && count_lines(g_path) == 80, "4 threads x 20 records: 80 whole lines");
    lagfx_quar_free(q);
    unlink(g_path);
}

#undef lagfx_quar_match
#undef lagfx_quar_record
static lagfx_quar_t *mkrun(const lagfx_quar_dev_t *d, uint64_t run) { lagfx_quar_t *q = mkq(d); lagfx_quar_set_run(q, run); return q; }
static void append_text(const char *path, const char *t) { FILE *f = fopen(path, "ab"); if (!f) abort(); fputs(t, f); fclose(f); }
static void test_policy(void) {
    const lagfx_quar_dev_t dev = { 0x5143u, 0x44050a31u, 0x06400003u, 0x1122334455667788ull, 0xaaaa0000bbbb1111ull };
    const lagfx_quar_key_t A = { 0xa1, 0xa2, 0xd1 }, A2 = { 0xa1, 0xa2, 0xd2 }, B = { 0xb1, 0xb2, 0xd1 }, C = { 0xc1, 0xc2, 0xd1 }, D = { 0xe1, 0xe2, 0xd1 }, S = { 0x51, 0x52, 0xd1 };
    lagfx_quar_stats_t st;
    unlink(g_path);
    /* version-1 lines (what commit ccbe279 wrote): counted, never applied, and they do not stop the file from being used */
    append_text(g_path, "lagfx-quarantine-1 vendor=00005143 device=44050a31 driver_version=06400003 driver_name=1122334455667788 vs=00000000000000a1 fs=00000000000000a2 why=exec\n");
    append_text(g_path, "lagfx-quarantine-1 vendor=00005143 device=44050a31 driver_version=06400003 driver_name=1122334455667788 vs=00000000000000b1 fs=00000000000000b2 why=compile\n");
    lagfx_quar_t *q = mkrun(&dev, 0x1001);
    CHECK(lagfx_quar_verdict(q, g_path, &A) == LAGFX_QUAR_CLEAN && lagfx_quar_verdict(q, g_path, &B) == LAGFX_QUAR_CLEAN && !lagfx_quar_match(q, g_path, &A), "version-1 lines are not applied (same device, same shader pair)");
    lagfx_quar_stats(q, &st);
    CHECK(st.old_lines == 2 && st.bad_lines == 0 && st.entries == 0 && st.lines == 2 && st.applicable == 0, "version-1 lines are counted as old, not as unparsable");

    /* run 0x1001: an exec that drew with A and B (n = 2) loses the device; C's compile loses it (strong); D was alone in its exec (n = 1) */
    CHECK(lagfx_quar_record(q, g_path, &A, "exec", 2) == 1 && lagfx_quar_record(q, g_path, &B, "exec", 2) == 1, "suspects A, B recorded (n = 2)");
    CHECK(lagfx_quar_record(q, g_path, &C, "compile", 1) == 1 && lagfx_quar_record(q, g_path, &D, "pending", 1) == 1, "strong C and lone suspect D recorded");
    CHECK(lagfx_quar_record(q, g_path, &A, "exec", 2) == 0 && lagfx_quar_record(q, g_path, &A, "pending", 5) == 0 && count_lines(g_path) == 6, "the same suspect is written once per run");
    CHECK(lagfx_quar_record(q, g_path, &C, "compile", 1) == 0 && lagfx_quar_record(q, g_path, &C, "exec", 3) == 0 && lagfx_quar_record(q, g_path, &D, "exec", 4) == 0, "nothing more is written for a key that already applies");
    CHECK(lagfx_quar_run(q) == 0x1001, "the run id is the one that was set");
    lagfx_quar_free(q);
    {   /* the lines carry run, desc and n */
        static char b[4000]; slurp(g_path, b, sizeof b);
        CHECK(strstr(b, "run=0000000000001001 vs=00000000000000a1 fs=00000000000000a2 desc=00000000000000d1 why=exec n=2\n") && strstr(b, "lib=aaaa0000bbbb1111 run=0000000000001001 vs=00000000000000c1 fs=00000000000000c2 desc=00000000000000d1 why=compile n=1\n"), "the written lines carry lib, run, desc and n");
    }

    /* the next run */
    q = mkrun(&dev, 0x2002);
    CHECK(lagfx_quar_verdict(q, g_path, &C) == LAGFX_QUAR_STRONG && lagfx_quar_match(q, g_path, &C), "strong (why=compile) applies immediately");
    CHECK(lagfx_quar_verdict(q, g_path, &D) == LAGFX_QUAR_SUSPECT_QUALIFIED && lagfx_quar_match(q, g_path, &D), "a suspect that was its exec's only pipeline (n = 1) applies");
    CHECK(lagfx_quar_verdict(q, g_path, &A) == LAGFX_QUAR_SUSPECT_PENDING && !lagfx_quar_match(q, g_path, &A) && lagfx_quar_verdict(q, g_path, &B) == LAGFX_QUAR_SUSPECT_PENDING && !lagfx_quar_match(q, g_path, &B),
          "suspects with n = 2 from ONE run do NOT apply");
    CHECK(lagfx_quar_verdict(q, g_path, &A2) == LAGFX_QUAR_CLEAN && !lagfx_quar_match(q, g_path, &A2), "the same shader pair with another descriptor hash is another pipeline: not applied");
    CHECK(lagfx_quar_verdict(q, g_path, &S) == LAGFX_QUAR_CLEAN, "an unknown key is clean");
    lagfx_quar_stats(q, &st);
    CHECK(st.strong == 1 && st.suspect_qualified == 1 && st.suspect_pending == 2 && st.applicable == 2 && st.other == 0 && st.old_lines == 2 && st.entries == 4 && st.matched == 4, "counters: 1 strong, 1 qualified, 2 pending, 2 old lines");
    /* this second run loses the device under A again (this time with 3 pipelines): A now has two runs */
    CHECK(lagfx_quar_record(q, g_path, &A, "pending", 3) == 1, "the suspect is recorded again by a SECOND run");
    CHECK(lagfx_quar_verdict(q, g_path, &A) == LAGFX_QUAR_SUSPECT_QUALIFIED && lagfx_quar_verdict(q, g_path, &B) == LAGFX_QUAR_SUSPECT_PENDING, "...and qualifies; its companion of the first run does not");
    CHECK(lagfx_quar_record(q, g_path, &A2, "exec", 2) == 1 && lagfx_quar_verdict(q, g_path, &A2) == LAGFX_QUAR_SUSPECT_PENDING, "the other descriptor of the same shaders is its own (pending) entry");
    CHECK(lagfx_quar_record(q, g_path, &B, "compile", 1) == 1 && lagfx_quar_verdict(q, g_path, &B) == LAGFX_QUAR_STRONG, "strong evidence for a pending suspect is written and applies");
    lagfx_quar_free(q);

    q = mkrun(&dev, 0x3003);   /* a third run reads it all back */
    CHECK(lagfx_quar_match(q, g_path, &A) && lagfx_quar_match(q, g_path, &B) && lagfx_quar_match(q, g_path, &C) && lagfx_quar_match(q, g_path, &D) && !lagfx_quar_match(q, g_path, &A2), "third run: the suspect of two run ids applies; the one-run suspect still does not");
    lagfx_quar_stats(q, &st);
    CHECK(st.strong == 2 && st.suspect_qualified == 2 && st.suspect_pending == 1 && st.entries == 7 && st.lines == 9, "counters after the second run's lines");
    CHECK(lagfx_quar_record(q, g_path, &A, "exec", 2) == 0 && count_lines(g_path) == 9, "a qualified suspect gets no third line");
    lagfx_quar_free(q);

    /* the same suspect twice with the SAME run id (two objects of one process / a restart that kept LAGFX_RUN_ID) is still one run */
    unlink(g_path);
    q = mkrun(&dev, 0x4004); CHECK(lagfx_quar_record(q, g_path, &A, "exec", 2) == 1, "suspect A, run 0x4004"); lagfx_quar_free(q);
    q = mkrun(&dev, 0x4004);
    CHECK(lagfx_quar_record(q, g_path, &A, "exec", 2) == 0 && count_lines(g_path) == 1 && lagfx_quar_verdict(q, g_path, &A) == LAGFX_QUAR_SUSPECT_PENDING, "the same run id again: not written, still pending");
    lagfx_quar_free(q);
    {   /* even when such lines ARE in the file (written by hand / another process of the same run): two lines, one run -> pending */
        lagfx_quar_entry_t e = { .dev = dev, .run = 0x4004, .key = A, .why = "pending", .n = 4u }; char l[320]; size_t ln = lagfx_quar_format_line(l, sizeof l, &e); l[ln] = 0; append_text(g_path, l);
        q = mkrun(&dev, 0x5005);
        CHECK(lagfx_quar_verdict(q, g_path, &A) == LAGFX_QUAR_SUSPECT_PENDING && !lagfx_quar_match(q, g_path, &A), "two suspect lines of ONE run id do not qualify");
        lagfx_quar_free(q);
    }

    /* another library build: the entries are another "device" (a translator change gets a fresh chance), like another driverVersion */
    unlink(g_path);
    q = mkrun(&dev, 0x1001); (void)lagfx_quar_record(q, g_path, &C, "compile", 1); (void)lagfx_quar_record(q, g_path, &D, "exec", 1); lagfx_quar_free(q);
    lagfx_quar_dev_t d2 = dev; d2.lib ^= 1u;
    q = mkrun(&d2, 0x2002);
    CHECK(!lagfx_quar_match(q, g_path, &C) && !lagfx_quar_match(q, g_path, &D) && lagfx_quar_verdict(q, g_path, &C) == LAGFX_QUAR_CLEAN, "another library build id: neither the strong nor the lone suspect entry applies");
    lagfx_quar_stats(q, &st); CHECK(st.other == 2 && st.applicable == 0 && st.strong == 0, "...they are counted as ignored (other device / driver / lib)");
    CHECK(lagfx_quar_record(q, g_path, &C, "compile", 1) == 1 && lagfx_quar_match(q, g_path, &C), "...and the new build records its own evidence");
    lagfx_quar_free(q);
    q = mkrun(&dev, 0x3003); CHECK(lagfx_quar_match(q, g_path, &C) && lagfx_quar_match(q, g_path, &D), "the original build's entries still apply to the original build"); lagfx_quar_free(q);

    /* run ids: LAGFX_RUN_ID gives the id; without it one id per process; never 0 */
    setenv("LAGFX_RUN_ID", "run-alpha", 1); lagfx_quar_t *qa = lagfx_quar_new(), *qa2 = lagfx_quar_new();
    setenv("LAGFX_RUN_ID", "run-beta", 1);  lagfx_quar_t *qb = lagfx_quar_new();
    unsetenv("LAGFX_RUN_ID");               lagfx_quar_t *qp = lagfx_quar_new(), *qp2 = lagfx_quar_new();
    CHECK(lagfx_quar_run(qa) && lagfx_quar_run(qa) == lagfx_quar_run(qa2) && lagfx_quar_run(qa) != lagfx_quar_run(qb), "LAGFX_RUN_ID: the same id gives the same run, another id another run");
    CHECK(lagfx_quar_run(qp) && lagfx_quar_run(qp) == lagfx_quar_run(qp2) && lagfx_quar_run(qp) != lagfx_quar_run(qa), "no LAGFX_RUN_ID: one (random, non-zero) run id per process");
    lagfx_quar_set_run(qp, 0); CHECK(lagfx_quar_run(qp) == lagfx_quar_run(qp2), "set_run(0) is ignored");
    lagfx_quar_free(qa); lagfx_quar_free(qa2); lagfx_quar_free(qb); lagfx_quar_free(qp); lagfx_quar_free(qp2);
    unlink(g_path);
}

static void test_env(void) {
    unsetenv("LAGFX_QUARANTINE_FILE"); CHECK(lagfx_quar_env_path() == NULL, "env unset: off");
    setenv("LAGFX_QUARANTINE_MODE", "apply", 1); CHECK(lagfx_quar_env_mode() == LAGFX_QUAR_OFF, "mode apply without a file: off");
    unsetenv("LAGFX_QUARANTINE_MODE");
    setenv("LAGFX_QUARANTINE_FILE", "", 1); CHECK(lagfx_quar_env_path() == NULL && lagfx_quar_env_mode() == LAGFX_QUAR_OFF, "env empty: off");
    setenv("LAGFX_QUARANTINE_FILE", "/x/y", 1); CHECK(lagfx_quar_env_path() && !strcmp(lagfx_quar_env_path(), "/x/y"), "env set: the path");
    CHECK(lagfx_quar_env_mode() == LAGFX_QUAR_RECORD, "file set, mode unset: record (the safe default)");
    setenv("LAGFX_QUARANTINE_MODE", "record", 1); CHECK(lagfx_quar_env_mode() == LAGFX_QUAR_RECORD, "mode record");
    setenv("LAGFX_QUARANTINE_MODE", "apply", 1); CHECK(lagfx_quar_env_mode() == LAGFX_QUAR_APPLY, "mode apply");
    setenv("LAGFX_QUARANTINE_MODE", "APPLY", 1); CHECK(lagfx_quar_env_mode() == LAGFX_QUAR_RECORD, "an unknown mode value is record, never apply");
    setenv("LAGFX_QUARANTINE_MODE", "", 1); CHECK(lagfx_quar_env_mode() == LAGFX_QUAR_RECORD, "an empty mode is record");
    CHECK(!strcmp(lagfx_quar_mode_name(LAGFX_QUAR_APPLY), "apply") && !strcmp(lagfx_quar_mode_name(LAGFX_QUAR_RECORD), "record") && !strcmp(lagfx_quar_mode_name(LAGFX_QUAR_OFF), "off"), "mode names");
    unsetenv("LAGFX_QUARANTINE_MODE"); unsetenv("LAGFX_QUARANTINE_FILE");
}

int main(void) {
    unsetenv("LAGFX_RUN_ID"); unsetenv("LAGFX_QUARANTINE_MODE");
    snprintf(g_dir, sizeof g_dir, "/tmp/lagfx-quar-unit-XXXXXX");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); return 1; }
    snprintf(g_path, sizeof g_path, "%s/quarantine.txt", g_dir);
    test_format();
    test_env();
    test_roundtrip_and_device_key();
    test_corrupt();
    test_refused_files();
    test_cap();
    test_threads();
    test_policy();
    unlink(g_path); rmdir(g_dir);
    if (g_fail) { fprintf(stderr, "quarantine-unit: %d FAILED\n", g_fail); return 1; }
    puts("quarantine-unit: all passed");
    return 0;
}
