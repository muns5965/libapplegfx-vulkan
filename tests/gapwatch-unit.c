/*
 * Gap watch (src/protocol/gapwatch.c): default OFF = silent, trigger rules (min age, period, per-gap and total caps, new gap restarts), line contents (per-channel stamp
 * cell vs last stamp, last MMIO), the redefinition before/after diff. Pure: synthetic times and states, no device.
 * SPDX-License-Identifier: MIT
 */
#include "protocol/gapwatch.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_lines[512][2048];
static int g_n;
static void sink(const char *l) { if (g_n < 512) snprintf(g_lines[g_n++], sizeof g_lines[0], "%s", l); }
static int fills;
static void fill(void *ctx, lagfx_gapwatch_snap_t *s) {
    (void)ctx; fills++;
    s->mmio_reads = 6467, s->mmio_writes = 3812, s->cmd_seq = 3804, s->irq_raised = 3803;
    s->ch[3].ring_ok = true, s->ch[3].rp = 0x6e50, s->ch[3].wp = 0x6e50, s->ch[3].cell_ok = true, s->ch[3].cell = 0x38800;
    s->ch[2].ring_ok = true, s->ch[2].rp = 0xc188, s->ch[2].wp = 0xc190, s->ch[2].cell_ok = true, s->ch[2].cell = 0x83800;
}
#define MS 1000000ull
static void reset(void) { lagfx_gapwatch_reset(); g_n = 0; fills = 0; }

int main(void) {
    lagfx_gapwatch_set_sink(sink);
    /* OFF (default): no line, no fill call, notes ignored */
    unsetenv("LAGFX_GAPWATCH"); reset();
    assert(!lagfx_gapwatch_enabled());
    lagfx_gapwatch_note_cmd(1000 * MS, 1, 3, 0x38, 0x38800); lagfx_gapwatch_note_mmio(1000 * MS, 0x1020, true);
    assert(!lagfx_gapwatch_tick(60000 * MS, 1000 * MS, fill, NULL) && g_n == 0 && fills == 0);
    lagfx_gapwatch_redef_t r = { .task = 2, .root_pfn = 0x236c9, .new_root_pfn = 0x2ebf9, .lists_set = 1, .objects_addr = 0x4000, .placement_addr = 0x104000 };
    lagfx_gapwatch_redef(1 * MS, 0, &r); lagfx_gapwatch_redef(2 * MS, 1, &r);
    assert(g_n == 0);
    setenv("LAGFX_GAPWATCH", "0", 1); reset(); assert(!lagfx_gapwatch_enabled());
    setenv("LAGFX_GAPWATCH", "yes", 1); reset(); assert(!lagfx_gapwatch_enabled());   /* only "1" */

    /* ON: below the min age nothing; no command yet = nothing */
    setenv("LAGFX_GAPWATCH", "1", 1); reset(); assert(lagfx_gapwatch_enabled());
    assert(lagfx_gapwatch_min_ms() == 10000 && lagfx_gapwatch_period_ms() == 2000);
    lagfx_gapwatch_note_cmd(100000 * MS, 1, 3, 0x38, 0x38800); lagfx_gapwatch_note_cmd(100001 * MS, 1, 2, 0x44, 0x83900); lagfx_gapwatch_note_mmio(100002 * MS, 0x1020, true);
    assert(!lagfx_gapwatch_tick(105000 * MS, 100001 * MS, fill, NULL) && g_n == 0 && fills == 0);
    assert(!lagfx_gapwatch_tick(105000 * MS, 0, fill, NULL));
    /* age >= 10 s: first sample at once, then one per 2 s */
    assert(lagfx_gapwatch_tick(110001 * MS, 100001 * MS, fill, NULL) && g_n == 1);
    assert(!lagfx_gapwatch_tick(111000 * MS, 100001 * MS, fill, NULL) && g_n == 1);
    assert(lagfx_gapwatch_tick(112001 * MS, 100001 * MS, fill, NULL) && g_n == 2);
    const char *l = g_lines[0];
    assert(strstr(l, "g7-gapwatch: sample=1 last_command_age_ms=10000"));
    assert(strstr(l, "last_mmio[off=0x1020 write age_ms=9999"));
    assert(strstr(l, "mmio_reads=6467 mmio_writes=3812"));
    assert(strstr(l, "ch2[rp=0xc188 wp=0xc190 pend=0x8 last_op=0x44 last_stamp=0x83900 cmds=1 age_ms=10000 cell=0x83800(!=last_stamp)]"));   /* a stamp the host did not publish shows */
    assert(strstr(l, "ch3[rp=0x6e50 wp=0x6e50 pend=0x0 last_op=0x38 last_stamp=0x38800 cmds=1 age_ms=10001 cell=0x38800(=last_stamp)]"));
    assert(strstr(l, "ch1[no_ring last_op=0x0") && strstr(l, "cell=unread]"));
    assert(strstr(l, "read-only; nothing answered, held, dropped or raised"));
    assert(strstr(g_lines[1], "sample=2"));
    /* the gap closes (a command arrives), the next gap restarts at sample=1 */
    assert(!lagfx_gapwatch_tick(113000 * MS, 112900 * MS, fill, NULL));
    assert(lagfx_gapwatch_tick(125000 * MS, 112900 * MS, fill, NULL) && strstr(g_lines[2], "sample=1"));
    /* per-gap cap 40 */
    reset();
    for (int i = 0; i < 100; i++) lagfx_gapwatch_tick((20000 + 3000ull * (uint64_t)i) * MS, 1 * MS, fill, NULL);
    assert(g_n == (int)LAGFX_GAPWATCH_MAX_PER_GAP && fills == (int)LAGFX_GAPWATCH_MAX_PER_GAP);
    /* env tuning */
    setenv("LAGFX_GAPWATCH_MIN_MS", "500", 1); setenv("LAGFX_GAPWATCH_PERIOD_MS", "100", 1); reset();
    assert(lagfx_gapwatch_tick(1000 * MS, 100 * MS, fill, NULL) && !lagfx_gapwatch_tick(1050 * MS, 100 * MS, fill, NULL) && lagfx_gapwatch_tick(1101 * MS, 100 * MS, fill, NULL));
    unsetenv("LAGFX_GAPWATCH_MIN_MS"); unsetenv("LAGFX_GAPWATCH_PERIOD_MS");

    /* redefinition: before / after + diff; only the root changed */
    reset();
    lagfx_gapwatch_note_cmd(70000 * MS, 1, 3, 0x20, 0x38700); lagfx_gapwatch_note_cmd(71200 * MS, 1, 2, 0x44, 0x83800);
    r.a64_live_objects = 12;
    lagfx_gapwatch_redef(72270 * MS, 0, &r);
    lagfx_gapwatch_redef_t a = r; a.root_pfn = r.new_root_pfn;
    lagfx_gapwatch_redef(72271 * MS, 1, &a);
    assert(g_n == 2);
    assert(strstr(g_lines[0], "g7-gapwatch-redef: before task=2 root_pfn=0x236c9") && strstr(g_lines[0], "new_root_pfn=0x2ebf9") && strstr(g_lines[0], "a64_live_objects=12"));
    assert(strstr(g_lines[0], "since_last_ms[0x20=2270 0x22=0 0x25=0 0x44=1070 "));
    assert(strstr(g_lines[1], "g7-gapwatch-redef: after task=2 root_pfn=0x2ebf9") && strstr(g_lines[1], "changed=[root_pfn(0x236c9->0x2ebf9)]"));
    /* a handler that also dropped something shows it */
    reset(); lagfx_gapwatch_redef(1 * MS, 0, &r); a = r; a.root_pfn = r.new_root_pfn; a.lists_set = 0; a.active_objects = 0; a.objects_addr = 0;
    lagfx_gapwatch_redef(2 * MS, 1, &a);
    assert(strstr(g_lines[1], "root_pfn(0x236c9->0x2ebf9)") && strstr(g_lines[1], "lists_set(1->0)") && strstr(g_lines[1], "objects_addr(0x4000->0x0)"));
    printf("gapwatch-unit OK\n");
    return 0;
}
