/*
 * Post-REDEFINE observation, part 2 (src/protocol/redef_obs.c), no device: the 512-entry ring (wrap boundary, multi-line dumps that the dump cap cannot cut), the
 * reserved pre-redefine dump + g7-prestop-summary at the first REDEFINE, the cleanup-burst detector (the 46 remove-object + 48 unmap + 1 drop-task-cache scenario of
 * the real run, census lines before / after), thresholds, caps, and OFF = silent. Synthetic clock, fake protocol (no executor state: live counts read "n/a").
 * SPDX-License-Identifier: MIT
 */
#include "protocol/redef_obs.h"
#include "protocol/state.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXL 4000
static char *g_l[MAXL];
static int g_n;
static uint64_t g_bytes, g_maxline;
static void sink(const char *l) {
    assert(g_n < MAXL);
    free(g_l[g_n]); g_l[g_n++] = strdup(l);
    uint64_t n = strlen(l); g_bytes += n + 14u; if (n > g_maxline) g_maxline = n;
}
static int count(const char *pfx) { int c = 0; for (int i = 0; i < g_n; i++) if (!strncmp(g_l[i], pfx, strlen(pfx))) c++; return c; }
static int count2(const char *a, const char *b) { int c = 0; for (int i = 0; i < g_n; i++) if (strstr(g_l[i], a) && strstr(g_l[i], b)) c++; return c; }
static int find(const char *needle, int from) { for (int i = from; i < g_n; i++) if (strstr(g_l[i], needle)) return i; return -1; }
#define MS 1000000ull

static lagfx_protocol_t *P;
static uint64_t seq, T;
static void cmd(int src, uint32_t ch, uint16_t op, const uint32_t *w, int nw) {
    uint8_t raw[128]; memset(raw, 0, sizeof raw);
    uint32_t len = 12u + (uint32_t)nw * 4u;
    raw[0] = op & 0xff; raw[1] = op >> 8; memcpy(raw + 4, &len, 4);
    if (nw) memcpy(raw + 12, w, (size_t)nw * 4u);
    seq++; P->diag2.seq = seq;
    lagfx_robs_cmd(P, T, 1000ull * MS, src, ch, seq, seq, raw, len);
}
static void fresh(const char *cmd_on, const char *census_on, const char *ring, const char *gap) {
    if (cmd_on) setenv("LAGFX_CMD_FULL_AFTER_REDEFINE", cmd_on, 1); else unsetenv("LAGFX_CMD_FULL_AFTER_REDEFINE");
    if (census_on) setenv("LAGFX_TASK_CENSUS", census_on, 1); else unsetenv("LAGFX_TASK_CENSUS");
    if (ring) setenv("LAGFX_ROBS_RING", ring, 1); else unsetenv("LAGFX_ROBS_RING");
    if (gap) setenv("LAGFX_GAPDIAG_GAP_MS", gap, 1); else unsetenv("LAGFX_GAPDIAG_GAP_MS");
    unsetenv("LAGFX_CMD_FULL_MAX_LINES"); unsetenv("LAGFX_CMD_FULL_MAX_BYTES");
    lagfx_robs_reset(); lagfx_robs_set_sink(sink);
    for (int i = 0; i < g_n; i++) { free(g_l[i]); g_l[i] = NULL; }
    g_n = 0; g_bytes = g_maxline = 0; seq = 0; T = 2000ull * MS;
    memset(P, 0, sizeof *P); P->magic = LAGFX_PROTOCOL_MAGIC;
}
static void tasks12(void) {
    lagfx_task_entry_t *t = lagfx_protocol_alloc_task_slot(P); t->id = 1; t->live = true; t->root_page_pfn = 0x500;
    t = lagfx_protocol_alloc_task_slot(P); t->id = 2; t->live = true; t->root_page_pfn = 0x1000;
}
static void rm(uint32_t task, uint32_t ref) { uint32_t w[2] = { task, ref }; cmd(1, 2, 0x25, w, 2); }
static void unmap(uint32_t a) { uint32_t w[2] = { a, 0 }; cmd(1, 2, 0x22, w, 2); }
static void drop(uint32_t slot) { uint32_t w[1] = { slot }; cmd(1, 2, 0x20, w, 1); }
static void swap(void) { uint32_t w[1] = { 7 }; cmd(1, 4, 0x08, w, 1); }
static void redefine38(uint32_t task) { uint32_t w[4] = { task * 2, 0, 0x40, 0x1000 }; cmd(1, 3, 0x38, w, 4); lagfx_robs_redefine(P, task, 0x30288, 0x1000); }
/* ent #N in a dump chunk line, as "#N+" */
static bool has_seq(const char *l, uint64_t n) { char b[32]; snprintf(b, sizeof b, "#%llu+", (unsigned long long)n); return strstr(l, b) != NULL; }

int main(void) {
    P = calloc(1, sizeof *P);
    const uint32_t d0[1] = { 0 };

    /* ---- ring 512: wrap boundary, whole ring in one reserved dump of 8 lines ---- */
    for (int total = 511; total <= 513; total++) {
        fresh(NULL, NULL, NULL, NULL);
        for (int i = 0; i < total - 1; i++) { T += MS; cmd(1, 1, 0x40, d0, 1); }
        T += MS; redefine38(2);   /* the 0x38 is command number `total`; the ring holds min(total, 512) */
        uint64_t have = total < 512 ? (uint64_t)total : 512u, first = (uint64_t)total - have + 1u;
        assert(count("g7-cmdring: reason=pre-redefine") == (int)((have + 63) / 64));
        int i0 = find("g7-cmdring: reason=pre-redefine", 0);
        char key[64]; snprintf(key, sizeof key, "entries=%llu of_total_cmds=%d ring=512 dump=R chunk=1/", (unsigned long long)have, total);
        assert(strstr(g_l[i0], key) && has_seq(g_l[i0], first) && (first == 1 || !has_seq(g_l[i0], first - 1)));
        assert(has_seq(g_l[find("g7-cmdring: reason=pre-redefine", i0 + (int)((have + 63) / 64) - 1)], (uint64_t)total));   /* the last line ends with the REDEFINE command */
        assert(g_maxline < 8000);
        assert(count("g7-prestop-summary:") == 1 && count("g7-cmdfull-start:") == 1);
    }
    /* LAGFX_ROBS_RING lowers the ring */
    fresh(NULL, NULL, "100", NULL);
    for (int i = 0; i < 300; i++) { T += MS; cmd(1, 1, 0x40, d0, 1); }
    T += MS; redefine38(2);
    assert(count2("g7-cmdring: reason=pre-redefine", "entries=100 of_total_cmds=301 ring=100") == 2 && !has_seq(g_l[find("g7-cmdring: reason=pre-redefine", 0)], 201) && has_seq(g_l[find("g7-cmdring: reason=pre-redefine", 0)], 202));
    fresh(NULL, NULL, "9999", NULL); T += MS; redefine38(2); assert(count2("g7-cmdring: reason=pre-redefine", "ring=512") == 1);   /* clamped to 512 */

    /* ---- the dump cap cannot cut the important dumps: 40 gap dumps used up, pre-redefine + final still complete ---- */
    fresh(NULL, NULL, NULL, "10");
    for (int i = 0; i < 100; i++) { T += 100 * MS; cmd(1, 2, 0x40, d0, 1); }   /* 100 gaps: gap dumps stop at 16 gaps / 40 dumps */
    int gap_lines = count("g7-cmdring:");
    assert(gap_lines <= 40);
    for (int i = 0; i < 700; i++) { T += MS; cmd(1, 1, 0x41, d0, 1); }
    T += MS; redefine38(2);
    assert(count2("g7-cmdring: reason=pre-redefine", "entries=512 ") == 8 && count2("g7-cmdring: reason=pre-redefine", "chunk=8/8") == 1);
    lagfx_robs_final(P, T + MS);
    assert(count2("g7-cmdring: reason=final", "entries=512 ") == 8);
    lagfx_robs_final(P, T + 2 * MS); assert(count2("g7-cmdring: reason=final", "chunk=1/") == 1);   /* once */
    fprintf(stderr, "gap dump lines before pre-redefine: %d (<= 40)\n", gap_lines);

    /* ---- the real-run scenario: swap, 46 remove-object (task 2), 48 unmap, 1 drop-task-cache (slot 2 = task 1), 1.28 s later REDEFINE of task 2 ---- */
    fresh(NULL, NULL, NULL, NULL); tasks12();
    for (int i = 0; i < 20; i++) { T += 4 * MS; cmd(1, 1, 0x44, d0, 1); }
    T += 4 * MS; swap();
    const uint64_t swap_seq = seq;
    T += 2 * MS; cmd(1, 4, 0x09, d0, 1);                     /* a non-cleanup command right after the swap */
    T += 3 * MS;
    for (int i = 0; i < 46; i++) { T += 300000ull; rm(2, 0x10 + (uint32_t)i); }
    for (int i = 0; i < 48; i++) { T += 300000ull; unmap(0x1000u + (uint32_t)i); }
    T += 300000ull; drop(2);
    const uint64_t last_cleanup_seq = seq;
    assert(count("g7-cleanup-burst:") == 0);                 /* still open: ends at the next other command */
    T += 1280 * MS;
    redefine38(2);
    assert(count("g7-cleanup-burst:") == 1);
    int ipre = find("g7-task-census: when=cleanup-burst-pre", 0), ib = find("g7-cleanup-burst:", 0), ipost = find("g7-task-census: when=cleanup-burst-post", 0), ist = find("g7-cmdfull-start:", 0);
    assert(ipre >= 0 && ib > ipre && ipost > ib && ist > ipost);   /* pre census, burst line, post census, then the REDEFINE's own lines */
    { char key[64]; snprintf(key, sizeof key, "burst_start_seq=%llu ", (unsigned long long)(swap_seq + 2)); assert(strstr(g_l[ipre], key) && strstr(g_l[ipre], "task=1[entry=1") && strstr(g_l[ipre], "task=2[entry=1")); }
    { char *l = g_l[ib];
      assert(strstr(l, "burst=1 cmds=95 "));
      assert(strstr(l, "by_op[remove_object_0x25=46 unmap_0x22=48 drop_task_cache_0x20=1]"));
      assert(strstr(l, "task_object_remove_0x25[task2=46]") && strstr(l, "task_cache_drop_0x20[task1(slot=2)=1]"));   /* task 1 cache drop and task 2 object remove counted apart */
      assert(strstr(l, "ended_by=next-command(op=0x0038 C ch=3)") && strstr(l, "unmap_0x22_task=n/a"));
      char key[64]; snprintf(key, sizeof key, "start_seq=%llu end_seq=%llu ", (unsigned long long)(swap_seq + 2), (unsigned long long)last_cleanup_seq); assert(strstr(l, key));
      assert(strstr(l, "since_last_swap_ms=5 ") && strstr(l, "span_ms=28"));   /* swap +5 ms before the first cleanup command (2 + 3 ms, then the first +0.3 ms is floored) */
      fprintf(stderr, "%s\n", l); }
    assert(strstr(g_l[ipost], "burst_end_seq=") && strstr(g_l[ipost], "cmds=95"));
    { int isum = find("g7-prestop-summary:", 0); assert(isum > ist);
      char *l = g_l[isum];
      assert(strstr(l, "redefine=1 task=2 ") && strstr(l, "short=0") && strstr(l, "cmds_since_last_swap=97 "));   /* 1 (0x09) + 95 cleanup + the 0x38 */
      assert(strstr(l, "by_op[C:0x0009=1 C:0x0025=46 C:0x0022=48 C:0x0020=1 C:0x0038=1]"));
      fprintf(stderr, "%s\n", l);
      assert(strstr(l, "task2=47 task1=1") && strstr(l, "no_task_cmds=49"));   /* 46 removes + the 0x38 -> task 2; the drop -> task 1; unmaps + 0x09 have none */
      assert(strstr(l, "last_cleanup_burst[cmds=95 ") && strstr(l, "ended_ms_before_redefine=1280") && strstr(l, "swap_in_ring=1"));
      fprintf(stderr, "%s\n", l); }
    /* 2nd REDEFINE: only the short summary */
    T += 50 * MS; redefine38(2);
    assert(count("g7-prestop-summary:") == 2 && count2("g7-prestop-summary:", "short=1") == 1);
    assert(count("g7-cmdring: reason=pre-redefine") == count2("g7-cmdring: reason=pre-redefine", "of_total_cmds=") && count2("g7-cmdring: reason=pre-redefine", "chunk=1/") == 1);   /* the dump is for the FIRST REDEFINE only */
    for (int i = 0; i < 20; i++) { T += MS; redefine38(2); }
    assert(count("g7-prestop-summary:") == 1 + LAGFX_ROBS_MAX_REDEF_SUMMARIES);   /* capped */

    /* ---- thresholds: 7 never, 8 yes; 200 ms apart continues, 201 splits; a non-cleanup command splits ---- */
    fresh(NULL, NULL, NULL, NULL); tasks12();
    for (int i = 0; i < 7; i++) { T += MS; rm(2, (uint32_t)i); }
    T += MS; cmd(1, 1, 0x44, d0, 1);
    assert(count("g7-cleanup-burst:") == 0 && count("g7-task-census: when=cleanup-burst") == 0);   /* 7 = below the threshold: silent (pre snapshot dropped) */
    for (int i = 0; i < 8; i++) { T += MS; rm(2, (uint32_t)i); }
    T += MS; cmd(1, 1, 0x44, d0, 1);
    assert(count("g7-cleanup-burst:") == 1 && count2("g7-cleanup-burst:", "cmds=8 ") == 1);
    for (int i = 0; i < 10; i++) { T += 200 * MS; unmap((uint32_t)i); }   /* exactly 200 ms apart: one burst */
    T += 200 * MS; cmd(1, 1, 0x44, d0, 1);
    assert(count2("g7-cleanup-burst:", "burst=2 cmds=10 ") == 1);
    for (int i = 0; i < 12; i++) { T += (i == 6 ? 201 : 200) * MS; unmap((uint32_t)i); }   /* a 201 ms step splits 6 + 6 */
    T += MS; cmd(1, 1, 0x44, d0, 1);
    assert(count("g7-cleanup-burst:") == 2);   /* 6 + 6 are below the threshold */
    for (int i = 0; i < 9; i++) { T += MS; unmap((uint32_t)i); if (i == 3) { cmd(1, 1, 0x44, d0, 1); } }   /* interrupted: 4 + 5 */
    T += MS; cmd(1, 1, 0x44, d0, 1);
    assert(count("g7-cleanup-burst:") == 2);
    /* the timer closes a burst when the guest goes quiet; the end of the run closes the last one */
    for (int i = 0; i < 9; i++) { T += MS; drop(2); }
    lagfx_robs_tick(P, T + 100 * MS); assert(count("g7-cleanup-burst:") == 2);
    lagfx_robs_tick(P, T + 300 * MS); assert(count("g7-cleanup-burst:") == 3 && strstr(g_l[find("burst=3 ", 0)], "ended_by=timer"));
    lagfx_robs_tick(P, T + 900 * MS); assert(count("g7-cleanup-burst:") == 3);
    for (int i = 0; i < 9; i++) { T += MS; rm(1, (uint32_t)i); }
    lagfx_robs_final(P, T + MS); assert(count("g7-cleanup-burst:") == 4 && strstr(g_l[find("burst=4 ", 0)], "ended_by=end-of-run") && strstr(g_l[find("burst=4 ", 0)], "task_object_remove_0x25[task1=9]"));
    /* cap: at most LAGFX_ROBS_MAX_BURSTS bursts logged, each with its own pre / post census */
    fresh(NULL, NULL, NULL, NULL); tasks12();
    for (int b = 0; b < 20; b++) { for (int i = 0; i < 9; i++) { T += MS; rm(2, (uint32_t)i); } T += 500 * MS; cmd(1, 1, 0x44, d0, 1); }
    assert(count("g7-cleanup-burst:") == (int)LAGFX_ROBS_MAX_BURSTS && count("g7-task-census: when=cleanup-burst-pre") == (int)LAGFX_ROBS_MAX_BURSTS && count("g7-task-census: when=cleanup-burst-post") == (int)LAGFX_ROBS_MAX_BURSTS);

    /* ---- OFF switches ---- */
    for (int mode = 0; mode < 3; mode++) {
        fresh(mode == 0 ? "0" : NULL, mode == 1 ? "0" : NULL, NULL, "10");
        tasks12();
        for (int i = 0; i < 10; i++) { T += 100 * MS; cmd(1, 1, 0x44, d0, 1); }
        swap(); for (int i = 0; i < 30; i++) { T += MS; rm(2, (uint32_t)i); }
        T += 50 * MS; if (mode == 2) { /* both ON again: sanity that the scenario does print */ }
        redefine38(2); lagfx_robs_tick(P, T + 100000 * MS); lagfx_robs_final(P, T + 100001 * MS);
        if (mode == 0) assert(count("g7-cmdfull") == 0 && count("g7-cmdring") == 0 && count("g7-prestop-summary") == 0 && count("g7-cleanup-burst") == 0 && count("g7-task-census: when=cleanup") == 0);   /* CMD_FULL=0: no record / ring / summary / burst (the old redefine + final census lines stay, as before) */
        if (mode == 1) {
            assert(count("g7-cleanup-burst:") == 0 && count("g7-task-census:") == 0);   /* LAGFX_TASK_CENSUS=0: no census, no burst line */
            assert(count("g7-prestop-summary:") == 1 && count("g7-cmdring: reason=pre-redefine") >= 1);
        }
        if (mode == 2) assert(count("g7-cleanup-burst:") == 1 && count("g7-prestop-summary:") == 1);
    }
    /* the census switch alone off: the redefine itself gets no census and no burst, nothing else changes */
    fresh("0", "0", NULL, NULL); for (int i = 0; i < 30; i++) { T += MS; rm(2, (uint32_t)i); } redefine38(2); lagfx_robs_final(P, T); assert(g_n == 0);

    /* ---- log size: worst case (gaps used up + whole ring pre-redefine + 8 bursts + 4-word payload lines to the 768 KiB cap is the existing cmdfull budget, not counted here) ---- */
    fresh(NULL, NULL, NULL, "10"); tasks12();
    for (int i = 0; i < 700; i++) { T += 100 * MS; uint32_t w[4] = { 0xdeadbeefu, 0xcafebabeu, 0x12345678u, 0x9abcdef0u }; cmd(1, 15, 0x7fff, w, 4); }
    for (int b = 0; b < 10; b++) { for (int i = 0; i < 9; i++) { T += MS; rm(2, 0xfffffff0u); } T += 500 * MS; cmd(1, 1, 0x44, d0, 1); }
    redefine38(2); lagfx_robs_final(P, T + MS);
    uint64_t other = 0; for (int i = 0; i < g_n; i++) if (strncmp(g_l[i], "g7-cmdfull: #", 13)) other += strlen(g_l[i]) + 14;
    fprintf(stderr, "worst case observed: %d non-cmdfull lines = %llu bytes (cmdring %d lines), longest line %llu bytes\n", g_n - count("g7-cmdfull: #"), (unsigned long long)other, count("g7-cmdring:"), (unsigned long long)g_maxline);
    assert(g_maxline < 8000 && other < 400u * 1024u);

    puts("PASS: ring 512 + chunked dumps, pre-redefine dump + prestop summary, cleanup burst (46 + 48 + 1 scenario), thresholds, caps, OFF = silent");
    return 0;
}
