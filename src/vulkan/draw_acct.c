/* SPDX-License-Identifier: MIT */
/* Draw accounting ledger: see draw_acct.h. Pure C, no Vulkan, single-threaded (exec thread). */
#include "draw_acct.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint8_t key[LAGFX_DA_KEY_MAX]; uint32_t klen; lagfx_da_outcome_t out; lagfx_da_why_t why; int32_t vr; uint64_t n; } row_t;

struct lagfx_draw_acct {
    lagfx_da_key_t keys[LAGFX_DA_KEYS]; uint32_t nkeys;
    lagfx_da_totals_t tot;
    row_t att[LAGFX_DA_ATTEMPT_MAX]; uint32_t natt; int in_attempt;
};

lagfx_draw_acct_t *lagfx_draw_acct_new(void) { return calloc(1, sizeof(lagfx_draw_acct_t)); }
void lagfx_draw_acct_free(lagfx_draw_acct_t *a) { free(a); }

/* keys longer than the table width are folded (FNV-1a over everything, the first bytes are replaced by the 8-byte hash) so two long keys that share a prefix stay apart */
static void norm_key(const void *key, size_t klen, uint8_t out[LAGFX_DA_KEY_MAX], uint32_t *olen) {
    memset(out, 0, LAGFX_DA_KEY_MAX);
    if (klen <= LAGFX_DA_KEY_MAX) { if (klen) memcpy(out, key, klen); *olen = (uint32_t)klen; return; }
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < klen; i++) h = (h ^ ((const uint8_t *)key)[i]) * 1099511628211ull;
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)(h >> (8 * i));
    memcpy(out + 8, key, LAGFX_DA_KEY_MAX - 8u);
    *olen = LAGFX_DA_KEY_MAX;
}

static lagfx_da_key_t *key_slot(lagfx_draw_acct_t *a, const uint8_t k[LAGFX_DA_KEY_MAX], uint32_t klen) {
    for (uint32_t i = 0; i < a->nkeys; i++) if (a->keys[i].klen == klen && !memcmp(a->keys[i].key, k, LAGFX_DA_KEY_MAX)) return &a->keys[i];
    if (a->nkeys >= LAGFX_DA_KEYS) return NULL;
    lagfx_da_key_t *s = &a->keys[a->nkeys++];
    memset(s, 0, sizeof *s); memcpy(s->key, k, LAGFX_DA_KEY_MAX); s->klen = klen;
    a->tot.nkeys = a->nkeys;
    return s;
}

void lagfx_draw_acct_attempt_begin(lagfx_draw_acct_t *a) {
    if (!a) return;
    a->natt = 0, a->in_attempt = 1;   /* a begin without an end drops the unfinished attempt's rows (it neither committed nor was re-run) */
}

void lagfx_draw_acct_note(lagfx_draw_acct_t *a, const void *key, size_t klen, lagfx_da_outcome_t outcome, lagfx_da_why_t why, int32_t vk_result) {
    if (!a || !a->in_attempt) return;
    if ((unsigned)why >= LAGFX_DA_WHY_COUNT) why = LAGFX_DA_WHY_OTHER;
    if (outcome != LAGFX_DA_DROPPED) why = LAGFX_DA_WHY_NONE_SET, vk_result = 0;
    uint8_t k[LAGFX_DA_KEY_MAX]; uint32_t kl; norm_key(key, klen, k, &kl);
    row_t *last_same_kind = NULL;
    for (uint32_t i = 0; i < a->natt; i++) {
        row_t *r = &a->att[i];
        if (r->out == outcome) last_same_kind = r;
        if (r->out == outcome && r->why == why && r->klen == kl && !memcmp(r->key, k, LAGFX_DA_KEY_MAX)) { r->n++; if (vk_result) r->vr = vk_result; return; }
    }
    if (a->natt >= LAGFX_DA_ATTEMPT_MAX) { if (last_same_kind) last_same_kind->n++; else a->att[a->natt - 1u].n++; return; }   /* full: fold (the totals stay right per outcome kind when one exists) */
    row_t *r = &a->att[a->natt++];
    memcpy(r->key, k, LAGFX_DA_KEY_MAX), r->klen = kl, r->out = outcome, r->why = why, r->vr = vk_result, r->n = 1;
}

/* a committed row of `n` draws that were NOT deferred any more (executed / dropped): they resolve earlier deferrals of the same key, oldest first */
static void resolve(lagfx_draw_acct_t *a, lagfx_da_key_t *s, uint64_t n, int lost) {
    const uint64_t m = n < s->unresolved ? n : s->unresolved;
    s->unresolved -= m, a->tot.unresolved -= m;
    if (lost) s->rerun_lost += m, a->tot.rerun_lost += m; else s->rerun_ok += m, a->tot.rerun_ok += m;
}

void lagfx_draw_acct_attempt_end(lagfx_draw_acct_t *a, int committed) {
    if (!a || !a->in_attempt) return;
    a->in_attempt = 0;
    if (committed) a->tot.attempts_committed++; else a->tot.attempts_discarded++;
    for (uint32_t i = 0; i < a->natt; i++) {
        const row_t *r = &a->att[i];
        lagfx_da_key_t *s = key_slot(a, r->key, r->klen);
        if (!committed) {
            /* thrown away: only the deferred draws are remembered (they will be seen again); executed / dropped draws of a discarded attempt are NOT outcomes */
            if (r->out != LAGFX_DA_DEFERRED) continue;
            a->tot.deferred += r->n, a->tot.unresolved += r->n;
            if (s) s->deferred += r->n, s->unresolved += r->n; else a->tot.overflow_draws += r->n;
            continue;
        }
        if (r->out == LAGFX_DA_DEFERRED) {   /* a committed attempt with a deferred draw (the exec was force-committed): the draw is lost for good, reason "deferred" is OTHER */
            a->tot.lost_total += r->n, a->tot.lost[LAGFX_DA_WHY_OTHER] += r->n;
            if (s) { s->lost[LAGFX_DA_WHY_OTHER] += r->n; resolve(a, s, r->n, 1); } else a->tot.overflow_draws += r->n;
            continue;
        }
        if (r->out == LAGFX_DA_EXECUTED) {
            a->tot.executed += r->n;
            if (s) { s->executed += r->n; resolve(a, s, r->n, 0); } else a->tot.overflow_draws += r->n;
        } else {
            a->tot.lost_total += r->n, a->tot.lost[r->why] += r->n;
            if (s) { s->lost[r->why] += r->n; if (r->why == LAGFX_DA_WHY_BUILD_FAILED && r->vr) s->vk_result = r->vr; resolve(a, s, r->n, 1); } else a->tot.overflow_draws += r->n;
        }
    }
    a->natt = 0;
}

void lagfx_draw_acct_totals(const lagfx_draw_acct_t *a, lagfx_da_totals_t *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (a) *out = a->tot;
}

int lagfx_draw_acct_key(const lagfx_draw_acct_t *a, uint32_t i, lagfx_da_key_t *out) {
    if (!a || !out || i >= a->nkeys) return 0;
    *out = a->keys[i];
    return 1;
}

const char *lagfx_da_why_name(lagfx_da_why_t w) {
    static const char *const n[LAGFX_DA_WHY_COUNT] = { "none_set", "unresolved", "build_failed", "bind_failed", "other" };
    return (unsigned)w < LAGFX_DA_WHY_COUNT ? n[w] : "?";
}

size_t lagfx_draw_acct_format(const lagfx_draw_acct_t *a, char *buf, size_t cap) {
    if (!buf || !cap) return 0;
    buf[0] = 0;
    if (!a) return 0;
    const lagfx_da_totals_t *t = &a->tot;
    size_t n = (size_t)snprintf(buf, cap, "g7-draw-acct: executed=%llu deferred=%llu rerun_ok=%llu rerun_lost=%llu unresolved=%llu lost=%llu [", (unsigned long long)t->executed, (unsigned long long)t->deferred,
                                (unsigned long long)t->rerun_ok, (unsigned long long)t->rerun_lost, (unsigned long long)t->unresolved, (unsigned long long)t->lost_total);
    for (unsigned w = 0; w < LAGFX_DA_WHY_COUNT && n < cap; w++) n += (size_t)snprintf(buf + n, cap - n, "%s%s=%llu", w ? " " : "", lagfx_da_why_name((lagfx_da_why_t)w), (unsigned long long)t->lost[w]);
    if (n < cap) n += (size_t)snprintf(buf + n, cap - n, "] keys=%u overflow=%llu attempts[committed=%llu discarded=%llu]", t->nkeys, (unsigned long long)t->overflow_draws, (unsigned long long)t->attempts_committed, (unsigned long long)t->attempts_discarded);
    for (uint32_t i = 0; i < a->nkeys && n < cap; i++) {   /* every key that lost a draw or still has an unresolved deferral, with its numbers: the lines that name the failing pipeline */
        const lagfx_da_key_t *s = &a->keys[i];
        uint64_t lost = 0; for (unsigned w = 0; w < LAGFX_DA_WHY_COUNT; w++) lost += s->lost[w];
        if (!lost && !s->unresolved) continue;
        n += (size_t)snprintf(buf + n, cap - n, " key=");
        for (uint32_t b = 0; b < s->klen && b < 12u && n < cap; b++) n += (size_t)snprintf(buf + n, cap - n, "%02x", s->key[b]);
        char vkbuf[16]; if (s->vk_result) snprintf(vkbuf, sizeof vkbuf, "%d", (int)s->vk_result); else snprintf(vkbuf, sizeof vkbuf, "unknown");
        if (n < cap) n += (size_t)snprintf(buf + n, cap - n, "{exec=%llu deferred=%llu rerun_ok=%llu rerun_lost=%llu unresolved=%llu lost=%llu vk=%s}", (unsigned long long)s->executed, (unsigned long long)s->deferred,
                                           (unsigned long long)s->rerun_ok, (unsigned long long)s->rerun_lost, (unsigned long long)s->unresolved, (unsigned long long)lost, vkbuf);   /* 0 = no VkResult was noted: shown as "unknown", never as VK_SUCCESS */
    }
    if (n >= cap) n = cap - 1u, buf[n] = 0;
    return n;
}
