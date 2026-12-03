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
static const lagfx_quar_dev_t DEV = { 0x5143u, 0x44050a31u, 0x06400003u, 0x1122334455667788ull };

static size_t slurp(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "rb"); if (!f) return 0;
    size_t n = fread(buf, 1, cap - 1, f); fclose(f); buf[n] = 0; return n;
}
static void spit(const char *path, const void *d, size_t n) { FILE *f = fopen(path, "wb"); if (!f) abort(); if (n && fwrite(d, 1, n, f) != n) abort(); fclose(f); }
static unsigned count_lines(const char *path) { static char b[200000]; size_t n = slurp(path, b, sizeof b); unsigned c = 0; for (size_t i = 0; i < n; i++) c += b[i] == '\n'; return c; }
static lagfx_quar_t *mkq(const lagfx_quar_dev_t *d) { lagfx_quar_t *q = lagfx_quar_new(); if (!q) abort(); if (d) lagfx_quar_set_device(q, d); return q; }

static void test_format(void) {
    lagfx_quar_entry_t e = { DEV, 0xdeadbeef00112233ull, 0x0123456789abcdefull, "exec" }, o;
    char line[256];
    size_t n = lagfx_quar_format_line(line, sizeof line, &e);
    CHECK(n && line[n - 1] == '\n' && n - 1 <= LAGFX_QUAR_LINE_MAX, "format: one line with a newline, within the line bound");
    CHECK(!strcmp(line, "lagfx-quarantine-1 vendor=00005143 device=44050a31 driver_version=06400003 driver_name=1122334455667788 vs=deadbeef00112233 fs=0123456789abcdef why=exec\n"), "format: the documented text");
    memset(&o, 0xff, sizeof o);
    CHECK(lagfx_quar_parse_line(line, n - 1, &o) && o.dev.vendor == DEV.vendor && o.dev.device == DEV.device && o.dev.driver_version == DEV.driver_version && o.dev.driver_name == DEV.driver_name && o.vs == e.vs && o.fs == e.fs && !strcmp(o.why, "exec"), "parse: round trip");
    CHECK(!lagfx_quar_parse_line(line, n, &o), "parse: the newline is not part of a line");
    CHECK(!lagfx_quar_parse_line(line, n - 2, &o) || !strcmp(o.why, "exe"), "parse: a shorter why is still a why (only [a-z]{1,8})");
    char t[256];
    memcpy(t, line, n); t[16] = '2'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: another format version is refused");
    memcpy(t, line, n); t[26] = 'G'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: non-hex digit refused");
    memcpy(t, line, n); t[30] = 'A'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: upper-case hex refused (format_line never writes it)");
    memcpy(t, line, n); t[n - 2] = '7'; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: why outside [a-z] refused");
    memcpy(t, line, n); t[n - 3] = 0; CHECK(!lagfx_quar_parse_line(t, n - 1, &o), "parse: embedded NUL refused");
    snprintf(t, sizeof t, "%.*s extra", (int)(n - 1), line); CHECK(!lagfx_quar_parse_line(t, strlen(t), &o), "parse: trailing bytes refused");
    CHECK(!lagfx_quar_parse_line(line, 40, &o) && !lagfx_quar_parse_line("", 0, &o) && !lagfx_quar_parse_line(NULL, 0, &o), "parse: truncated / empty / NULL refused");
    lagfx_quar_entry_t bad = e; snprintf(bad.why, sizeof bad.why, "a b");
    CHECK(lagfx_quar_format_line(line, sizeof line, &bad) == 0 && lagfx_quar_format_line(line, 20, &e) == 0, "format: bad why / too small buffer -> 0");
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
    lagfx_quar_stats(q, &st); CHECK(st.entries == 2 && st.applicable == 0, "...the entries are read but none is applicable"); lagfx_quar_free(q);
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
    lagfx_quar_entry_t e = { DEV, 0x111, 0x222, "exec" };
    char good[256], buf[4096]; size_t gn = lagfx_quar_format_line(good, sizeof good, &e), n = 0;
    static const unsigned char junk[] = { 0x00, 0xff, 0x7f, 'E', 'L', 'F', 0x00, '\n', 0x80, 0x81, '\n', '\n' };
    memcpy(buf + n, junk, sizeof junk); n += sizeof junk;
    n += (size_t)snprintf(buf + n, sizeof buf - n, "lagfx-quarantine-1 vendor=00005143 device=44050a31\n# a comment\nlagfx-quarantine-1 vendor=zz\n");
    memcpy(buf + n, good, gn); n += gn;
    memset(buf + n, 'x', 500); n += 500; buf[n++] = '\n';                       /* an over-long line */
    n += (size_t)snprintf(buf + n, sizeof buf - n, "lagfx-quarantine-1 vendor=00005143 device=44050a31 driver_version=06400003 driver_name=1122334455667788 vs=0000000000000333 fs=00000000000");   /* torn last line, no newline */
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
    lagfx_quar_entry_t e = { DEV, 0x111, 0x222, "exec" };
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

static void test_env(void) {
    unsetenv("LAGFX_QUARANTINE_FILE"); CHECK(lagfx_quar_env_path() == NULL, "env unset: off");
    setenv("LAGFX_QUARANTINE_FILE", "", 1); CHECK(lagfx_quar_env_path() == NULL, "env empty: off");
    setenv("LAGFX_QUARANTINE_FILE", "/x/y", 1); CHECK(lagfx_quar_env_path() && !strcmp(lagfx_quar_env_path(), "/x/y"), "env set: the path");
    unsetenv("LAGFX_QUARANTINE_FILE");
}

int main(void) {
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
    unlink(g_path); rmdir(g_dir);
    if (g_fail) { fprintf(stderr, "quarantine-unit: %d FAILED\n", g_fail); return 1; }
    puts("quarantine-unit: all passed");
    return 0;
}
