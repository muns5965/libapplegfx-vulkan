/*
 * LAGFX_DROP_TASK_OPERAND, no device: the one place that turns a compute 0x20 operand into a task id (drop_task_operand.c) and the diagnostics that use it (redef_obs.c: command record,
 * by_task of the pre-redefine summary, cleanup-burst line). Default = slot_shr1 (operand >> 1, unchanged); "task" = the operand is the task id; anything else = default.
 * SPDX-License-Identifier: MIT
 */
#undef NDEBUG
#include "protocol/drop_task_operand.h"
#include "protocol/redef_obs.h"
#include "protocol/state.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXL 400
static char *g_l[MAXL];
static int g_n;
static void sink(const char *l) { assert(g_n < MAXL); free(g_l[g_n]); g_l[g_n++] = strdup(l); }
static int find(const char *needle) { for (int i = 0; i < g_n; i++) if (strstr(g_l[i], needle)) return i; return -1; }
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
static void fresh(const char *mode) {
    if (mode) setenv("LAGFX_DROP_TASK_OPERAND", mode, 1); else unsetenv("LAGFX_DROP_TASK_OPERAND");
    unsetenv("LAGFX_CMD_FULL_AFTER_REDEFINE"); unsetenv("LAGFX_TASK_CENSUS"); unsetenv("LAGFX_ROBS_RING");
    lagfx_robs_reset(); lagfx_robs_set_sink(sink);
    for (int i = 0; i < g_n; i++) { free(g_l[i]); g_l[i] = NULL; } g_n = 0; seq = 0; T = 2000ull * MS;
    memset(P, 0, sizeof *P); P->magic = LAGFX_PROTOCOL_MAGIC;
}

int main(void) {
    P = calloc(1, sizeof *P);
    /* parse */
    { bool u;
      assert(lagfx_drop_operand_mode_parse(NULL, &u) == LAGFX_DROP_OPERAND_SLOT_SHR1 && !u);
      assert(lagfx_drop_operand_mode_parse("", &u) == LAGFX_DROP_OPERAND_SLOT_SHR1 && !u);
      assert(lagfx_drop_operand_mode_parse("slot_shr1", &u) == LAGFX_DROP_OPERAND_SLOT_SHR1 && !u);
      assert(lagfx_drop_operand_mode_parse("task", &u) == LAGFX_DROP_OPERAND_TASK && !u);
      assert(lagfx_drop_operand_mode_parse("TASK", &u) == LAGFX_DROP_OPERAND_SLOT_SHR1 && u);   /* exact match only: anything else is the default + a warning */
      assert(lagfx_drop_operand_mode_parse("1", &u) == LAGFX_DROP_OPERAND_SLOT_SHR1 && u);
      assert(lagfx_drop_operand_mode_parse("slot", &u) == LAGFX_DROP_OPERAND_SLOT_SHR1 && u); }
    /* mapping table: operand -> (slot_shr1, task) */
    { static const uint32_t T4[][3] = { { 2, 1, 2 }, { 3, 1, 3 }, { 4, 2, 4 }, { 5, 2, 5 }, { 7, 3, 7 }, { 0, 0, 0 }, { 1, 0, 1 }, { 0xffffffffu, 0x7fffffffu, 0xffffffffu } };
      for (unsigned i = 0; i < sizeof T4 / sizeof T4[0]; i++) {
          assert(lagfx_drop_task_from_operand_mode(LAGFX_DROP_OPERAND_SLOT_SHR1, T4[i][0]) == T4[i][1]);
          assert(lagfx_drop_task_from_operand_mode(LAGFX_DROP_OPERAND_TASK, T4[i][0]) == T4[i][2]);
          assert(lagfx_drop_task_from_operand_mode(LAGFX_DROP_OPERAND_UNSET, T4[i][0]) == (T4[i][0] >> 1));   /* the default for anything not "task" */
      } }
    assert(lagfx_drop_task_in_range(0) && lagfx_drop_task_in_range(LAGFX_MAX_TASK_ID - 1u) && !lagfx_drop_task_in_range(LAGFX_MAX_TASK_ID));
    /* stored once per protocol state: later environment changes do not move a state that already resolved; a new state reads again; NULL p never stores */
    { lagfx_protocol_t a, b; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b); a.magic = b.magic = LAGFX_PROTOCOL_MAGIC;
      unsetenv("LAGFX_DROP_TASK_OPERAND");
      assert(lagfx_drop_task_from_operand(&a, 4) == 2 && a.drop_operand_mode == LAGFX_DROP_OPERAND_SLOT_SHR1);
      setenv("LAGFX_DROP_TASK_OPERAND", "task", 1);
      assert(lagfx_drop_task_from_operand(&a, 4) == 2);                      /* read once */
      assert(lagfx_drop_task_from_operand(&b, 4) == 4 && b.drop_operand_mode == LAGFX_DROP_OPERAND_TASK);
      assert(lagfx_drop_task_from_operand(NULL, 4) == 4);
      unsetenv("LAGFX_DROP_TASK_OPERAND");
      assert(lagfx_drop_task_from_operand(&b, 4) == 4);                      /* b keeps its mode */
      lagfx_protocol_t c; memset(&c, 0, sizeof c); c.magic = LAGFX_PROTOCOL_MAGIC;
      assert(lagfx_drop_task_from_operand(&c, 4) == 2);                      /* default -> task -> default restores */
      assert(!strcmp(lagfx_drop_operand_mode_name(LAGFX_DROP_OPERAND_TASK), "task") && !strcmp(lagfx_drop_operand_mode_name(LAGFX_DROP_OPERAND_SLOT_SHR1), "slot_shr1")); }

    /* diagnostics: the command record / summary / burst name the task the handler would drop */
    for (int task_mode = 0; task_mode < 2; task_mode++) {
        fresh(task_mode ? "task" : NULL);
        const uint32_t d38[4] = { 4, 0, 0x40, 0x1000 }, d20[1] = { 4 }, d25[2] = { 2, 0x10 }, d22[1] = { 0x1000 };
        const uint32_t exp_task = task_mode ? 4u : 2u;
        T += 5 * MS; cmd(1, 4, 0x08, d20, 1);                         /* a swap, so the cleanup run is a burst after it */
        for (int i = 0; i < 9; i++) { T += 300000ull; cmd(1, 2, 0x25, d25, 2); }
        for (int i = 0; i < 4; i++) { T += 300000ull; cmd(1, 2, 0x22, d22, 1); }
        T += 300000ull; cmd(1, 2, 0x20, d20, 1);                      /* THE 0x20: operand 4 */
        T += 2 * MS; cmd(1, 3, 0x38, d38, 4);                         /* the REDEFINE is the next command: ends the burst */
        lagfx_robs_redefine(P, 2, 0x30288, 0x1000);
        char e[64];
        { int i = find("g7-cleanup-burst:"); assert(i >= 0);
          snprintf(e, sizeof e, task_mode ? "task_cache_drop_0x20[task%u(operand=4)=1]" : "task_cache_drop_0x20[task%u(slot=4)=1]", exp_task); assert(strstr(g_l[i], e)); }
        { int i = find("g7-prestop-summary:"); assert(i >= 0);
          assert(strstr(g_l[i], "by_task[") && strstr(g_l[i], "task2="));   /* 0x38 slot 4 = task 2 in both */
          assert(strstr(g_l[i], "task4=1") != NULL == (task_mode != 0));                                           /* 0x20 operand 4: task 4 only in task mode */
        }
        /* after the arm, one more 0x20 is in the full record with the same task as the handler's */
        T += 1 * MS; cmd(1, 2, 0x20, d20, 1);
        { snprintf(e, sizeof e, "drop_task_cache[slot=4 task=%u]", exp_task); int i = find(e); assert(i >= 0);
          assert((strstr(g_l[i], "operand=task") != NULL) == (task_mode != 0));
          snprintf(e, sizeof e, "drop_task_cache[slot=4 task=%u]", task_mode ? 2u : 4u); assert(find(e) < 0); }
        printf("  mode=%-9s operand 4: record / summary / burst name task %u\n", task_mode ? "task" : "slot_shr1", exp_task);
    }
    puts("PASS: drop-operand helper (parse, mapping, stored once per state) and the diagnostics agree with it in both modes");
    return 0;
}
