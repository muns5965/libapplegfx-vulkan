/* See spec_rt.h. SPDX-License-Identifier: MIT */
#include "spec_rt.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct { bool used; uint64_t ctx, tick, spv_hash; uint32_t len; int status; uint8_t mask[LAGFX_SPECRT_CFG_MAX], cfg[LAGFX_SPECRT_CFG_MAX]; uint8_t *spv; size_t bytes; } ent_t;
static ent_t g_e[LAGFX_SPECRT_MAX_ENTRIES];
static uint64_t g_tick, g_evicted; static size_t g_bytes;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

bool lagfx_specrt_enabled(void) {
    const char *e = getenv("LAGFX_SPEC_RT"), *f = getenv("LAGFX_SPEC_FS");
    return !(e && e[0] == '0') && !(f && f[0] == '0');   /* LAGFX_SPEC_FS=0 (the whole specialized-module fallback) also turns this off */
}
uint64_t lagfx_specrt_hash(const void *data, size_t n) {
    const uint8_t *b = data; uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}
static bool applies(const ent_t *e, uint64_t ctx, const uint8_t *cfg, uint32_t len) {
    if (!e->used || e->ctx != ctx || e->len != len) return false;
    for (uint32_t i = 0; i < len; i++) if ((cfg[i] ^ e->cfg[i]) & e->mask[i]) return false;
    return true;
}
static void drop(ent_t *e) { g_bytes -= e->bytes; free(e->spv); memset(e, 0, sizeof *e); }

bool lagfx_specrt_find(uint64_t ctx, const uint8_t *cfg, uint32_t len, lagfx_specrt_hit_t *hit, uint8_t **copy) {
    if (copy) *copy = NULL;
    if (!cfg || len == 0 || len > LAGFX_SPECRT_CFG_MAX) return false;
    bool found = false;
    pthread_mutex_lock(&g_mu);
    for (unsigned i = 0; i < LAGFX_SPECRT_MAX_ENTRIES && !found; i++) {
        ent_t *e = &g_e[i];
        if (!applies(e, ctx, cfg, len)) continue;
        if (copy && e->status == 1) { *copy = malloc(e->bytes); if (!*copy) break; memcpy(*copy, e->spv, e->bytes); }
        e->tick = ++g_tick;
        if (hit) hit->status = e->status, hit->spv_hash = e->spv_hash, hit->spv_bytes = e->bytes;
        found = true;
    }
    pthread_mutex_unlock(&g_mu);
    return found;
}

bool lagfx_specrt_put(uint64_t ctx, const uint8_t *cfg, uint32_t len, const uint8_t *mask, int status, const uint8_t *spv, size_t spv_bytes) {
    if (!cfg || len == 0 || len > LAGFX_SPECRT_CFG_MAX) return false;
    if (status == 1 && (!spv || !spv_bytes || !mask || spv_bytes > LAGFX_SPECRT_MAX_BYTES)) return false;
    uint8_t *cp = NULL;
    if (status == 1) { cp = malloc(spv_bytes); if (!cp) return false; memcpy(cp, spv, spv_bytes); }
    pthread_mutex_lock(&g_mu);
    for (unsigned i = 0; i < LAGFX_SPECRT_MAX_ENTRIES; i++)   /* an equal key is replaced, not duplicated */
        if (g_e[i].used && g_e[i].ctx == ctx && g_e[i].len == len && !memcmp(g_e[i].cfg, cfg, len) && (status != 1 ? g_e[i].status != 1 : g_e[i].status == 1 && !memcmp(g_e[i].mask, mask, len))) drop(&g_e[i]);
    for (;;) {   /* make room: a free slot and room for the bytes, evicting the least recently used */
        unsigned freei = LAGFX_SPECRT_MAX_ENTRIES, lru = LAGFX_SPECRT_MAX_ENTRIES;
        for (unsigned i = 0; i < LAGFX_SPECRT_MAX_ENTRIES; i++) { if (!g_e[i].used) { if (freei == LAGFX_SPECRT_MAX_ENTRIES) freei = i; } else if (lru == LAGFX_SPECRT_MAX_ENTRIES || g_e[i].tick < g_e[lru].tick) lru = i; }
        if (freei != LAGFX_SPECRT_MAX_ENTRIES && g_bytes + spv_bytes <= LAGFX_SPECRT_MAX_BYTES) {
            ent_t *e = &g_e[freei];
            memset(e, 0, sizeof *e);
            e->used = true, e->ctx = ctx, e->len = len, e->status = status, e->tick = ++g_tick, e->spv = cp, e->bytes = status == 1 ? spv_bytes : 0, e->spv_hash = cp ? lagfx_specrt_hash(cp, spv_bytes) : 0;
            for (uint32_t k = 0; k < len; k++) e->mask[k] = status == 1 ? mask[k] : 0xff, e->cfg[k] = cfg[k] & e->mask[k];
            g_bytes += e->bytes;
            pthread_mutex_unlock(&g_mu);
            return true;
        }
        if (lru == LAGFX_SPECRT_MAX_ENTRIES) break;   /* nothing left to evict (cannot happen: spv_bytes <= cap) */
        drop(&g_e[lru]); g_evicted++;
    }
    pthread_mutex_unlock(&g_mu);
    free(cp);
    return false;
}

void lagfx_specrt_stats(unsigned *entries, size_t *bytes, uint64_t *evicted) {
    pthread_mutex_lock(&g_mu);
    unsigned n = 0; for (unsigned i = 0; i < LAGFX_SPECRT_MAX_ENTRIES; i++) n += g_e[i].used;
    if (entries) *entries = n;
    if (bytes) *bytes = g_bytes;
    if (evicted) *evicted = g_evicted;
    pthread_mutex_unlock(&g_mu);
}
void lagfx_specrt_clear(void) {
    pthread_mutex_lock(&g_mu);
    for (unsigned i = 0; i < LAGFX_SPECRT_MAX_ENTRIES; i++) if (g_e[i].used) drop(&g_e[i]);
    g_tick = g_evicted = 0;
    pthread_mutex_unlock(&g_mu);
}
