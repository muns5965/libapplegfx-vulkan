/* SPDX-License-Identifier: MIT */
/*
 * Draw accounting ledger (src/vulkan/draw_acct.c): "deferred, then re-run successfully" vs "finally dropped", per pipeline key, with reason. Pure unit test, no GPU.
 * The expected numbers are written out by hand from the scenario (not computed by the code under test), and the OLD global counters (draws_skipped, draws_deferred_pend, no_pipeline)
 * are modelled next to it to show what they cannot say: draws that are dropped in an attempt that is then thrown away are counted again by the re-run.
 */
#include "vulkan/draw_acct.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t KA[] = { 0xa1, 1, 2, 3 }, KB[] = { 0xb2, 9 }, KC[] = { 0xc3 };
#define N(a, k, o, w, vr, cnt) do { for (int _i = 0; _i < (cnt); _i++) lagfx_draw_acct_note((a), (k), sizeof (k), (o), (w), (vr)); } while (0)

/* the old counters of arm64_exec_run.c as a model: every non-executed draw of EVERY attempt is draws_skipped; deferred ones also draws_deferred_pend; real drops also no_pipeline */
typedef struct { uint64_t skipped, deferred_pend, no_pipeline; } old_t;
static void old_note(old_t *o, lagfx_da_outcome_t out, lagfx_da_why_t w) {
    if (out == LAGFX_DA_EXECUTED) return;
    o->skipped++;
    if (out == LAGFX_DA_DEFERRED) o->deferred_pend++; else if (w <= LAGFX_DA_WHY_BIND_FAILED) o->no_pipeline++;
}
static void both(lagfx_draw_acct_t *a, old_t *o, const void *k, size_t kl, lagfx_da_outcome_t out, lagfx_da_why_t w, int32_t vr, int cnt) {
    for (int i = 0; i < cnt; i++) { lagfx_draw_acct_note(a, k, kl, out, w, vr); old_note(o, out, w); }
}
static void check_invariant(lagfx_draw_acct_t *a) {
    lagfx_da_totals_t t; lagfx_draw_acct_totals(a, &t);
    assert(t.deferred == t.rerun_ok + t.rerun_lost + t.unresolved);
    uint64_t sum = 0; for (unsigned w = 0; w < LAGFX_DA_WHY_COUNT; w++) sum += t.lost[w];
    assert(sum == t.lost_total);
    for (uint32_t i = 0; i < t.nkeys; i++) { lagfx_da_key_t k; assert(lagfx_draw_acct_key(a, i, &k)); assert(k.deferred == k.rerun_ok + k.rerun_lost + k.unresolved); }
}
static lagfx_da_key_t get(lagfx_draw_acct_t *a, const void *key, size_t kl) {
    lagfx_da_key_t k;
    for (uint32_t i = 0; lagfx_draw_acct_key(a, i, &k); i++) if (k.klen == kl && !memcmp(k.key, key, kl)) return k;
    assert(!"key not found"); return k;
}

int main(void) {
    lagfx_draw_acct_t *a = lagfx_draw_acct_new(); assert(a);
    old_t o = {0};

    /* exec 1: A (still compiling) 3 draws, C executed 4; attempt thrown away; re-run: A executed 3 (built meanwhile), C executed 4 */
    lagfx_draw_acct_attempt_begin(a);
    both(a, &o, KA, sizeof KA, LAGFX_DA_DEFERRED, 0, 0, 3); both(a, &o, KC, sizeof KC, LAGFX_DA_EXECUTED, 0, 0, 4);
    lagfx_draw_acct_attempt_end(a, 0);
    { lagfx_da_totals_t t; lagfx_draw_acct_totals(a, &t); assert(t.deferred == 3 && t.unresolved == 3 && t.executed == 0 && t.lost_total == 0); check_invariant(a); }   /* a discarded attempt has no outcomes of its own */
    lagfx_draw_acct_attempt_begin(a);
    both(a, &o, KA, sizeof KA, LAGFX_DA_EXECUTED, 0, 0, 3); both(a, &o, KC, sizeof KC, LAGFX_DA_EXECUTED, 0, 0, 4);
    lagfx_draw_acct_attempt_end(a, 1);
    { lagfx_da_key_t k = get(a, KA, sizeof KA); assert(k.deferred == 3 && k.rerun_ok == 3 && k.rerun_lost == 0 && k.unresolved == 0 && k.executed == 3); check_invariant(a); }
    assert(o.skipped == 3 && o.deferred_pend == 3 && o.no_pipeline == 0);   /* old counters: 3 "skipped" draws that were all drawn in the end: now visible as rerun_ok */

    /* exec 2: B deferred 2 + A dropped for real (build failed, -13) 2; discarded. re-run: B build failed (-13) 2, A dropped again 2; committed.
     * TRUE losses: A 2 + B 2 = 4 (each draw once). OLD: skipped = 2+2 (attempt 1) + 2+2 (attempt 2) = 8, minus deferred_pend 2 = 6 "real" drops: 2 draws per pipeline counted twice. */
    lagfx_draw_acct_attempt_begin(a);
    both(a, &o, KB, sizeof KB, LAGFX_DA_DEFERRED, 0, 0, 2); both(a, &o, KA, sizeof KA, LAGFX_DA_DROPPED, LAGFX_DA_WHY_BUILD_FAILED, -13, 2);
    lagfx_draw_acct_attempt_end(a, 0);
    check_invariant(a);
    lagfx_draw_acct_attempt_begin(a);
    both(a, &o, KB, sizeof KB, LAGFX_DA_DROPPED, LAGFX_DA_WHY_BUILD_FAILED, -13, 2); both(a, &o, KA, sizeof KA, LAGFX_DA_DROPPED, LAGFX_DA_WHY_BUILD_FAILED, -13, 2);
    lagfx_draw_acct_attempt_end(a, 1);
    check_invariant(a);
    { lagfx_da_key_t b = get(a, KB, sizeof KB), ka = get(a, KA, sizeof KA);
      assert(b.deferred == 2 && b.rerun_lost == 2 && b.rerun_ok == 0 && b.lost[LAGFX_DA_WHY_BUILD_FAILED] == 2 && b.vk_result == -13);
      assert(ka.lost[LAGFX_DA_WHY_BUILD_FAILED] == 2 && ka.deferred == 3 && ka.rerun_ok == 3 && ka.vk_result == -13); }   /* A's earlier deferrals stay "ok": only draws deferred in the discarded attempt of exec 2 are B's */
    { lagfx_da_totals_t t; lagfx_draw_acct_totals(a, &t);
      assert(t.lost_total == 4 && t.lost[LAGFX_DA_WHY_BUILD_FAILED] == 4 && t.rerun_lost == 2 && t.rerun_ok == 3 && t.unresolved == 0 && t.deferred == 5);
      assert(o.no_pipeline == 6 && t.lost_total == 4);   /* old no_pipeline = 6 for 4 real losses: a real drop inside a discarded attempt is counted again by the re-run */ }

    /* exec 3: a deferral whose exec is never re-run in this window: stays unresolved (neither ok nor lost) */
    lagfx_draw_acct_attempt_begin(a);
    N(a, KC, LAGFX_DA_DEFERRED, 0, 0, 5);
    lagfx_draw_acct_attempt_end(a, 0);
    { lagfx_da_key_t c = get(a, KC, sizeof KC); assert(c.deferred == 5 && c.unresolved == 5 && c.rerun_ok == 0); check_invariant(a); }

    /* exec 4: reasons stay apart, a different key with the same prefix as a long key stays apart, other reasons are bucketed */
    lagfx_draw_acct_attempt_begin(a);
    N(a, KC, LAGFX_DA_DROPPED, LAGFX_DA_WHY_NONE_SET, 0, 1); N(a, KC, LAGFX_DA_DROPPED, LAGFX_DA_WHY_UNRESOLVED, 0, 2); N(a, KC, LAGFX_DA_DROPPED, LAGFX_DA_WHY_BIND_FAILED, 0, 3);
    N(a, KC, LAGFX_DA_DROPPED, (lagfx_da_why_t)99, 0, 4);   /* out-of-range reason -> OTHER */
    lagfx_draw_acct_attempt_end(a, 1);
    { lagfx_da_key_t c = get(a, KC, sizeof KC);
      assert(c.lost[LAGFX_DA_WHY_NONE_SET] == 1 && c.lost[LAGFX_DA_WHY_UNRESOLVED] == 2 && c.lost[LAGFX_DA_WHY_BIND_FAILED] == 3 && c.lost[LAGFX_DA_WHY_OTHER] == 4);
      assert(c.rerun_lost == 5 && c.unresolved == 0 && c.deferred == 5);   /* 10 drops resolve the 5 open deferrals (oldest first), the other 5 are plain losses */
      check_invariant(a); }
    { uint8_t l1[100], l2[100]; memset(l1, 7, sizeof l1); memcpy(l2, l1, sizeof l2); l2[99] ^= 1;
      lagfx_draw_acct_attempt_begin(a); lagfx_draw_acct_note(a, l1, sizeof l1, LAGFX_DA_EXECUTED, 0, 0); lagfx_draw_acct_note(a, l2, sizeof l2, LAGFX_DA_EXECUTED, 0, 0); lagfx_draw_acct_attempt_end(a, 1);
      lagfx_da_totals_t t; lagfx_draw_acct_totals(a, &t); assert(t.nkeys == 5); }   /* A B C + two long keys that differ only after the table width */

    /* begin without end: the unfinished attempt vanishes; note outside an attempt is ignored */
    lagfx_draw_acct_note(a, KA, sizeof KA, LAGFX_DA_EXECUTED, 0, 0);
    lagfx_draw_acct_attempt_begin(a); N(a, KA, LAGFX_DA_EXECUTED, 0, 0, 100); lagfx_draw_acct_attempt_begin(a); lagfx_draw_acct_attempt_end(a, 1);
    { lagfx_da_totals_t t; lagfx_draw_acct_totals(a, &t); assert(t.executed == 9); }   /* exec1 A3 C4 + two long keys 2 = 9 */

    /* key table overflow: totals stay right, overflow counted */
    { lagfx_draw_acct_t *b = lagfx_draw_acct_new();
      lagfx_draw_acct_attempt_begin(b);
      for (unsigned i = 0; i < LAGFX_DA_KEYS + 5u; i++) { uint32_t k = i; lagfx_draw_acct_note(b, &k, sizeof k, LAGFX_DA_EXECUTED, 0, 0); }
      lagfx_draw_acct_attempt_end(b, 1);
      lagfx_da_totals_t t; lagfx_draw_acct_totals(b, &t); assert(t.executed == LAGFX_DA_KEYS + 5u && t.nkeys == LAGFX_DA_KEYS && t.overflow_draws == 5);
      lagfx_draw_acct_free(b); }

    char line[1024]; size_t n = lagfx_draw_acct_format(a, line, sizeof line);
    assert(n > 0 && n < sizeof line && strstr(line, "g7-draw-acct: ") == line && strstr(line, "build_failed=4") && strstr(line, "vk=-13"));
    char tiny[16]; n = lagfx_draw_acct_format(a, tiny, sizeof tiny); assert(n == strlen(tiny) && n < sizeof tiny);
    printf("%s\n", line);
    lagfx_draw_acct_free(a);
    printf("pipe-draw-acct-unit: OK\n");
    return 0;
}
