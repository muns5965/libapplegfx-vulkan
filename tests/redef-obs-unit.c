/*
 * Post-REDEFINE observation (src/protocol/redef_obs.c), no device: the full command record starts only at the first REDEFINE and writes one line per command; its line / byte limits
 * stop it with ONE stop line; the last-64 ring is dumped at gap start / gap end / final; the census counters, the drop-task split and the remove-object train summary have the values the
 * injected events imply; both switches OFF = no line at all. Synthetic times, a fake protocol (no executor state: live counts read "n/a").
 * SPDX-License-Identifier: MIT
 */
#include "protocol/redef_obs.h"
#include "protocol/state.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_l[1200][9000];
static int g_n, g_full_skipped;
/* the 6000-line runs would not fit: past 300 stored command lines only the other lines are kept */
static void sink(const char *l) {
    if (!strncmp(l, "g7-cmdfull: #", 13)) { int c = 0; for (int i = 0; i < g_n; i++) c += !strncmp(g_l[i], "g7-cmdfull: #", 13); if (c >= 300) { g_full_skipped++; return; } }
    assert(g_n < 1200); snprintf(g_l[g_n++], sizeof g_l[0], "%s", l);
}
static int count(const char *pfx) { int c = 0; for (int i = 0; i < g_n; i++) if (!strncmp(g_l[i], pfx, strlen(pfx))) c++; return c; }
static int count2(const char *a, const char *b) { int c = 0; for (int i = 0; i < g_n; i++) if (strstr(g_l[i], a) && strstr(g_l[i], b)) c++; return c; }
static int find(const char *needle, int from) { for (int i = from; i < g_n; i++) if (strstr(g_l[i], needle)) return i; return -1; }
#define MS 1000000ull

static lagfx_protocol_t *P;
static uint64_t seq, T;   /* synthetic clock (ns) and sequence */
static void cmd(int src, uint32_t ch, uint16_t op, uint16_t arg8, const uint32_t *w, int nw) {
    uint8_t raw[128]; memset(raw, 0, sizeof raw);
    uint32_t len = 12u + arg8 * 8u + (uint32_t)nw * 4u;
    raw[0] = op & 0xff; raw[1] = op >> 8; raw[2] = arg8 & 0xff; raw[3] = arg8 >> 8; memcpy(raw + 4, &len, 4);
    uint32_t st = (uint32_t)seq << 8; memcpy(raw + 8, &st, 4);
    if (nw) memcpy(raw + 12 + arg8 * 8u, w, (size_t)nw * 4u);
    seq++; P->diag2.seq = seq;
    lagfx_robs_cmd(P, T, 1000ull * MS, src, ch, seq, seq, raw, len);
}
static void fresh(const char *cmd_on, const char *census_on, const char *maxl, const char *maxb, const char *gap) {
    if (cmd_on) setenv("LAGFX_CMD_FULL_AFTER_REDEFINE", cmd_on, 1); else unsetenv("LAGFX_CMD_FULL_AFTER_REDEFINE");
    if (census_on) setenv("LAGFX_TASK_CENSUS", census_on, 1); else unsetenv("LAGFX_TASK_CENSUS");
    if (maxl) setenv("LAGFX_CMD_FULL_MAX_LINES", maxl, 1); else unsetenv("LAGFX_CMD_FULL_MAX_LINES");
    if (maxb) setenv("LAGFX_CMD_FULL_MAX_BYTES", maxb, 1); else unsetenv("LAGFX_CMD_FULL_MAX_BYTES");
    if (gap) setenv("LAGFX_GAPDIAG_GAP_MS", gap, 1); else unsetenv("LAGFX_GAPDIAG_GAP_MS");
    lagfx_robs_reset(); lagfx_robs_set_sink(sink); g_n = 0; g_full_skipped = 0; seq = 0; T = 2000ull * MS;
    memset(P, 0, sizeof *P); P->magic = LAGFX_PROTOCOL_MAGIC;
}

int main(void) {
    P = calloc(1, sizeof *P);
    const uint32_t def[4] = { 4, 0, 0x40, 0x1000 };   /* 0x38: slot 4 = task 2, root pfn 0x1000 */

    /* ---- defaults: ON; nothing before the first REDEFINE except the ring ---- */
    fresh(NULL, NULL, NULL, NULL, NULL);
    assert(lagfx_robs_cmd_enabled() && lagfx_robs_census_enabled());
    for (int i = 0; i < 10; i++) { T += 5 * MS; cmd(1, 2, 0x25, 0, def, 2); }
    assert(g_n == 0);   /* no REDEFINE yet: no line (the ring is silent until a dump) */
    cmd(1, 3, 0x38, 0, def, 4);
    lagfx_robs_redefine(P, 2, 0x30288, 0x1000);
    assert(count("g7-cmdfull-start:") == 1 && count("g7-task-census: when=redefine") == 1);
    int s0 = find("g7-cmdfull-start:", 0);
    assert(strstr(g_l[s0], "task=2 old_root_pfn=0x30288 new_root_pfn=0x1000") && strstr(g_l[s0], "max 6000 lines / 786432 bytes"));
    assert(count("g7-cmdfull: #") == 1 && strstr(g_l[s0 + 1], "g7-cmdfull: #11 +") && strstr(g_l[s0 + 1], "op=0x0038") && strstr(g_l[s0 + 1], "define[slot=4 task=2 root_pfn=0x1000]"));   /* the REDEFINE's own command is the first line */
    assert(strstr(g_l[s0 + 1], " C ch=3 ") && strstr(g_l[s0 + 1], "a=4,0,40,1000"));
    for (int i = 0; i < 20; i++) { T += 2 * MS; cmd(i & 1, 1, (uint16_t)(0x40 + i), 0, def, 1); }
    assert(count("g7-cmdfull: #") == 21 && lagfx_robs_full_lines() == 21);   /* one line per command, none missing */
    for (int i = 0, k = 12; i < 20; i++, k++) { char b[32]; snprintf(b, sizeof b, "g7-cmdfull: #%d +", k); assert(find(b, 0) >= 0); }
    /* 0x20 / 0x25 / 0x44 named arguments */
    { uint32_t w[2] = { 6, 0x1a }; cmd(1, 2, 0x20, 0, w, 1); cmd(1, 2, 0x25, 0, w, 2); w[0] = 2; cmd(1, 2, 0x44, 0, w, 2);
      assert(find("drop_task_cache[slot=6 task=3]", 0) >= 0 && find("remove_object[task=6 ref=0x1a]", 0) >= 0 && find("set_lists[task=2]", 0) >= 0); }
    /* barrier slots (arg8) are skipped before the payload */
    { uint32_t w[2] = { 0x77, 0x88 }; cmd(1, 2, 0x99, 2, w, 2); assert(find("op=0x0099 n=", 0) >= 0 && find("b=2 a=77,88", 0) >= 0); }
    /* a line is far below 256 bytes */
    for (int i = 0; i < g_n; i++) if (!strncmp(g_l[i], "g7-cmdfull: #", 13)) assert(strlen(g_l[i]) < 256);

    /* ---- limits: line cap -> exactly one stop line, nothing after it ---- */
    fresh(NULL, NULL, "5", NULL, NULL);
    cmd(1, 3, 0x38, 0, def, 4); lagfx_robs_redefine(P, 2, 1, 2);   /* line 1 (the 0x38) */
    for (int i = 0; i < 50; i++) { T += MS; cmd(1, 1, 0x40, 0, def, 1); }
    assert(count("g7-cmdfull: #") == 5 && count("g7-cmdfull-stop:") == 1 && lagfx_robs_full_lines() == 5);
    { int st = find("g7-cmdfull-stop:", 0); assert(strstr(g_l[st], "reason=max_lines lines=5") && strstr(g_l[st], "stopped_before_seq=6")); int last = find("g7-cmdfull: #", 0), l2 = last; while (l2 >= 0) { last = l2; l2 = find("g7-cmdfull: #", l2 + 1); } assert(last < st); }
    /* byte cap: counts the real log bytes (line + 14); never exceeded */
    fresh(NULL, NULL, NULL, "1500", NULL);
    cmd(1, 3, 0x38, 0, def, 4); lagfx_robs_redefine(P, 2, 1, 2);
    for (int i = 0; i < 100; i++) { T += MS; cmd(1, 1, 0x40, 0, def, 1); }
    assert(count("g7-cmdfull-stop:") == 1 && lagfx_robs_full_bytes() <= 1500 && lagfx_robs_full_lines() >= 5 && lagfx_robs_full_lines() < 20);
    assert(strstr(g_l[find("g7-cmdfull-stop:", 0)], "reason=max_bytes"));
    uint64_t sum = 0; for (int i = 0; i < g_n; i++) if (!strncmp(g_l[i], "g7-cmdfull: #", 13)) sum += strlen(g_l[i]) + 14;
    assert(sum == lagfx_robs_full_bytes());
    /* the real defaults: 6000 lines at < 768 KiB */
    fresh(NULL, NULL, NULL, NULL, NULL);
    cmd(1, 3, 0x38, 0, def, 4); lagfx_robs_redefine(P, 2, 1, 2);
    for (int i = 0; i < 9000; i++) { T += MS; uint32_t w[4] = { 0xdeadbeefu, 0xcafebabeu, 0x12345678u, 0x9abcdef0u }; cmd(i % 3, 4, 0x25, 0, w, 4); }
    fprintf(stderr, "4-word payload lines: %llu lines = %llu bytes (limit 786432), stop reason: %s\n", (unsigned long long)lagfx_robs_full_lines(), (unsigned long long)lagfx_robs_full_bytes(), strstr(g_l[find("g7-cmdfull-stop:", 0)], "reason=max_bytes") ? "max_bytes" : "max_lines");
    assert(lagfx_robs_full_bytes() <= 768u * 1024u && count("g7-cmdfull-stop:") == 1 && lagfx_robs_full_lines() > 5000 && lagfx_robs_full_lines() <= 6000);
    fresh(NULL, NULL, NULL, NULL, NULL);   /* short lines (no payload words): the 6000-line cap comes first */
    cmd(1, 3, 0x38, 0, def, 4); lagfx_robs_redefine(P, 2, 1, 2);
    for (int i = 0; i < 9000; i++) { T += MS; cmd(2, 1, 0x0e, 0, def, 0); }
    assert(lagfx_robs_full_lines() == 6000 && count("g7-cmdfull-stop:") == 1 && strstr(g_l[find("g7-cmdfull-stop:", 0)], "reason=max_lines"));
    fprintf(stderr, "short lines: 6000 lines = %llu bytes\n", (unsigned long long)lagfx_robs_full_bytes());
    printf("worst-ish 6000 lines = %llu bytes (%.1f KiB)\n", (unsigned long long)lagfx_robs_full_bytes(), (double)lagfx_robs_full_bytes() / 1024.0);

    /* ---- ring + gaps ---- */
    fresh(NULL, NULL, NULL, NULL, "1000");   /* gap = 1 s */
    for (int i = 0; i < 100; i++) { T += 10 * MS; cmd(1, 2, 0x40, 0, def, 1); }
    lagfx_robs_tick(P, T + 500 * MS);   /* 0.5 s of silence: no gap yet */
    assert(count("g7-cmdring:") == 0);
    lagfx_robs_tick(P, T + 1500 * MS);  /* 1.5 s: gap-start dump from the timer, the last 64 commands */
    /* ring is 512 now (was 64) and a dump is split into lines of 64 entries: 100 commands = ONE dump of 2 lines (chunk=1/2, 2/2), all 100 entries, none cut */
    assert(count2("g7-cmdring: reason=gap-start ", "chunk=1/2") == 1 && count("g7-cmdring: reason=gap-start ") == 2 && count("g7-task-census: when=gap-start") == 1);
    { char *l = g_l[find("g7-cmdring: reason=gap-start", 0)]; assert(strstr(l, "entries=100 of_total_cmds=100") && strstr(l, "#1+") && strstr(l, "#64+") && !strstr(l, "#65+") && strstr(l, "ring=512"));
      l = g_l[find("g7-cmdring: reason=gap-start", find("g7-cmdring: reason=gap-start", 0) + 1)]; assert(strstr(l, "chunk=2/2") && strstr(l, "#100+") && strstr(l, "#65+") && !strstr(l, "#64+")); }
    lagfx_robs_tick(P, T + 3000 * MS); assert(count2("g7-cmdring: reason=gap-start ", "chunk=1/") == 1);   /* once per gap */
    T += 3000 * MS; cmd(1, 2, 0x44, 0, def, 1);   /* the gap ends */
    assert(count("g7-cmdring: reason=gap-end") == 1 && count("g7-task-census: when=gap-end") == 1);
    { char *l = g_l[find("g7-cmdring: reason=gap-end", 0)]; assert(strstr(l, "idle_or_gap_ms=3000 entries=1") && strstr(l, "#101+")); }
    /* a gap the timer never saw: gap-start (late) + gap-end at the first command */
    int before = count2("g7-cmdring:", "chunk=1/"); T += 5000 * MS; cmd(1, 2, 0x40, 0, def, 1);
    assert(count2("g7-cmdring:", "chunk=1/") == before + 2 && find("reason=gap-start(late", 0) >= 0);   /* late gap-start + gap-end: two dumps (each counted by its first line) */
    /* a new gap, tick again: one more dump (not stuck) */
    T += 10 * MS; cmd(1, 2, 0x40, 0, def, 1); lagfx_robs_tick(P, T + 2000 * MS); assert(count2("g7-cmdring: reason=gap-start ", "chunk=1/") == 2);
    /* final */
    lagfx_robs_final(P, T + 2500 * MS); lagfx_robs_final(P, T + 2600 * MS);
    assert(count2("g7-cmdring: reason=final", "chunk=1/") == 1 && count("g7-cmdring: reason=final") == 2 && count("g7-cmdfull-final:") == 1 && count("g7-task-census: when=final") == 1);   /* once only */
    assert(strstr(g_l[find("g7-cmdfull-final:", 0)], "armed=0 lines=0"));
    /* the ring dump cap */
    fresh(NULL, NULL, NULL, NULL, "10");
    for (int i = 0; i < 100; i++) { T += 100 * MS; cmd(1, 2, 0x40, 0, def, 1); }   /* every command follows a 100 ms gap: 100 gap-ends */
    assert(count("g7-cmdring:") <= 2 * 16 && count("g7-cmdring:") <= 40);

    /* ---- census counters, task drop split, remove train ---- */
    fresh(NULL, NULL, NULL, NULL, NULL);
    lagfx_task_entry_t *t = lagfx_protocol_alloc_task_slot(P); t->id = 2; t->live = true; t->root_page_pfn = 0x1000;
    lagfx_robs_note(2, LAGFX_ROBS_MIRROR_CREATED, 7); lagfx_robs_note(2, LAGFX_ROBS_RENDER_CREATED, 5); lagfx_robs_note(2, LAGFX_ROBS_COMPUTE_CREATED, 2);
    lagfx_robs_note(1, LAGFX_ROBS_MIRROR_CREATED, 3); lagfx_robs_note(2, LAGFX_ROBS_MIRROR_REBUILT_ROOT, 4);
    assert(lagfx_robs_counter(2, LAGFX_ROBS_MIRROR_CREATED) == 7 && lagfx_robs_counter(1, LAGFX_ROBS_MIRROR_CREATED) == 3);
    lagfx_robs_note(9999, LAGFX_ROBS_MIRROR_CREATED, 1);   /* out of range: ignored */
    lagfx_robs_redefine(P, 2, 0x30288, 0x1000);
    { char *l = g_l[find("g7-task-census: when=redefine", 0)];
      assert(strstr(l, "locked=1 tasks=2") && strstr(l, " task=1[entry=0") && strstr(l, " task=2[entry=1 root_pfn=0x1000"));
      assert(strstr(l, "live=n/a(no executor state)") && strstr(l, "created[mirror=7 render=5 compute=2]") && strstr(l, "created[mirror=3 render=0 compute=0]") && strstr(l, "rebuilt[mirror_root=4 "));
      assert(strstr(l, "requests[remove_0x25=0 of_which_ref_in_active_set=0 drop_0x20=0]")); }
    { lagfx_robs_drop_t d; lagfx_robs_drop_begin(P, &d, 4, 2);
      lagfx_robs_note(2, LAGFX_ROBS_MIRROR_DROPPED_0X20, 6); lagfx_robs_note(2, LAGFX_ROBS_RENDER_DROPPED_0X20, 3); lagfx_robs_note(2, LAGFX_ROBS_RENDER_EMPTY_DROPPED_0X20, 1); lagfx_robs_note(2, LAGFX_ROBS_COMPUTE_DROPPED_0X20, 2);
      lagfx_robs_drop_end(P, &d, true);
      char *l = g_l[find("g7-task-drop: slot=4 task=2 entry_live=1 ", 0)];
      assert(strstr(l, "released_by_this_0x20[mirror=6 render=3 render_nodes_without_object=1 compute_kernels=2]") && strstr(l, "live=n/a"));
      assert(find("g7-task-census: when=drop-task-cache slot=4 task=2", 0) >= 0 && lagfx_robs_counter(2, LAGFX_ROBS_REQ_DROP_0X20) == 1);
      /* a second drop reports only what ITS call released */
      lagfx_robs_drop_begin(P, &d, 4, 2); lagfx_robs_note(2, LAGFX_ROBS_MIRROR_DROPPED_0X20, 1); lagfx_robs_drop_end(P, &d, false);
      assert(find("task=2 entry_live=0 released_by_this_0x20[mirror=1 render=0 render_nodes_without_object=0 compute_kernels=0]", 0) >= 0); }
    /* the 0x25 train: three removes in a row then another command -> one summary; the hit / forgot values are the deltas of the counters */
    { uint32_t w[2] = { 2, 5 }; int c0 = count("g7-task-census: when=remove-train-end");
      for (int i = 0; i < 3; i++) { T += MS; cmd(1, 2, 0x25, 0, w, 2); lagfx_robs_note(2, LAGFX_ROBS_REQ_REMOVE_0X25, 1); if (i == 1) lagfx_robs_note(2, LAGFX_ROBS_REQ_REMOVE_ACTIVE_HIT, 1); if (i != 2) lagfx_robs_note(2, LAGFX_ROBS_MIRROR_FORGOT_0X25, 1); }
      assert(count("g7-task-census: when=remove-train-end") == c0);   /* still running */
      T += MS; cmd(1, 2, 0x44, 0, w, 2);
      assert(count("g7-task-census: when=remove-train-end") == c0 + 1);
      char *l = g_l[find("g7-task-census: when=remove-train-end", 0)];
      assert(strstr(l, "train=1 ended_by=next-command remove_0x25_requests=3 ref_in_active_set(old 'removed=1')=1 mirror_objects_released_by_0x25=2")); }

    /* ---- OFF: no line at all, counters silent ---- */
    fresh("0", "0", NULL, NULL, "10");
    assert(!lagfx_robs_cmd_enabled() && !lagfx_robs_census_enabled());
    cmd(1, 3, 0x38, 0, def, 4); lagfx_robs_redefine(P, 2, 1, 2);
    for (int i = 0; i < 50; i++) { T += 100 * MS; cmd(1, 2, 0x25, 0, def, 2); }
    lagfx_robs_tick(P, T + 100000 * MS); lagfx_robs_note(2, LAGFX_ROBS_MIRROR_CREATED, 1);
    { lagfx_robs_drop_t d; lagfx_robs_drop_begin(P, &d, 4, 2); lagfx_robs_drop_end(P, &d, true); }
    lagfx_robs_final(P, T);
    assert(g_n == 0 && lagfx_robs_counter(2, LAGFX_ROBS_MIRROR_CREATED) == 0);
    /* only the census off: commands still recorded, no census line */
    fresh(NULL, "0", NULL, NULL, NULL);
    cmd(1, 3, 0x38, 0, def, 4); lagfx_robs_redefine(P, 2, 1, 2);
    assert(count("g7-cmdfull-start:") == 1 && count("g7-task-census:") == 0);
    /* only the commands off: census still there */
    fresh("0", NULL, NULL, NULL, NULL);
    cmd(1, 3, 0x38, 0, def, 4); lagfx_robs_redefine(P, 2, 1, 2);
    assert(count("g7-cmdfull") == 0 && count("g7-task-census: when=redefine") == 1);

    puts("PASS: post-REDEFINE command record (bounded, one stop line), ring dumps, census / drop / train values, OFF = silent");
    return 0;
}
