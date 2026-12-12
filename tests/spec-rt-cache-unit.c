/* The process-wide cache of runtime-specialized fragment modules (src/protocol/spec_rt.c) and the binding conformance of such a module (arm64_pipeline.c):
 * mask semantics (one entry answers every config that agrees on its mask), exact entries for failed / declined results, LRU eviction under the entry cap and the byte cap,
 * replacement of an equal key, and that nothing in the cache refers to the caller's memory (entries are copies: lifetime-safe across pipeline / task drop and re-creation).
 * SPDX-License-Identifier: MIT */
#include "protocol/spec_rt.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_bad++; } } while (0)

static void *hammer(void *a) {
    const unsigned t = (unsigned)(uintptr_t)a;
    for (unsigned i = 0; i < 2000; i++) {
        uint8_t cfg[52]; memset(cfg, 0, sizeof cfg); cfg[0] = (uint8_t)(i % 40u); cfg[1] = (uint8_t)t;
        uint8_t mask[52]; memset(mask, 0, sizeof mask); mask[0] = mask[1] = 0xff;
        uint8_t spv[400]; memset(spv, (int)(i & 0xff), sizeof spv);
        lagfx_specrt_hit_t h; uint8_t *cp = NULL;
        if (!lagfx_specrt_find(7, cfg, 52, &h, &cp)) lagfx_specrt_put(7, cfg, 52, mask, 1, spv, sizeof spv);
        else if (h.status == 1) { if (!cp || h.spv_bytes != sizeof spv) g_bad++; }
        free(cp);
    }
    return NULL;
}

int main(void) {
    uint8_t cfg[52], mask[52], spv[1000]; memset(cfg, 0, sizeof cfg); memset(mask, 0, sizeof mask); memset(spv, 0xab, sizeof spv);
    lagfx_specrt_hit_t h; uint8_t *cp;
    lagfx_specrt_clear();
    /* mask semantics */
    cfg[0] = 0x15; mask[0] = 0xff;
    CHECK(!lagfx_specrt_find(1, cfg, 52, &h, NULL), "empty cache hit");
    CHECK(lagfx_specrt_put(1, cfg, 52, mask, 1, spv, sizeof spv), "put");
    uint8_t c2[52]; memcpy(c2, cfg, 52); c2[49] = 0x77;
    CHECK(lagfx_specrt_find(1, c2, 52, &h, &cp) && h.status == 1 && h.spv_bytes == sizeof spv && cp && !memcmp(cp, spv, sizeof spv), "a config that differs outside the mask must hit with a copy");
    free(cp);
    c2[0] = 0x14; CHECK(!lagfx_specrt_find(1, c2, 52, &h, NULL), "a config that differs on a masked byte hit");
    CHECK(!lagfx_specrt_find(2, cfg, 52, &h, NULL), "another context hit");
    CHECK(!lagfx_specrt_find(1, cfg, 51, &h, NULL), "another config length hit");
    /* the stored bytes are a copy: changing the caller's buffer later does not change the entry */
    memset(spv, 0, sizeof spv);
    CHECK(lagfx_specrt_find(1, cfg, 52, &h, &cp) && cp && cp[0] == 0xab, "the cache kept a pointer to the caller's SPIR-V"); free(cp);
    /* failed / declined: exact entries without SPIR-V */
    CHECK(lagfx_specrt_put(1, c2, 52, NULL, -1, NULL, 0), "put failed");
    CHECK(lagfx_specrt_find(1, c2, 52, &h, &cp) && h.status == -1 && cp == NULL, "failed entry");
    c2[3] = 1; CHECK(!lagfx_specrt_find(1, c2, 52, &h, NULL), "a failed entry is exact: another config hit it");
    /* entry cap + LRU */
    lagfx_specrt_clear();
    memset(spv, 1, sizeof spv);
    for (unsigned i = 0; i < LAGFX_SPECRT_MAX_ENTRIES; i++) { uint8_t c[52] = { 0 }; c[0] = (uint8_t)i; mask[0] = 0xff; lagfx_specrt_put(9, c, 52, mask, 1, spv, sizeof spv); }
    { uint8_t c[52] = { 0 }; CHECK(lagfx_specrt_find(9, c, 52, &h, NULL), "entry 0 missing before eviction"); }   /* entry 0 is now the most recently used */
    { uint8_t c[52] = { 0 }; c[0] = 200; lagfx_specrt_put(9, c, 52, mask, 1, spv, sizeof spv); }   /* evicts entry 1, the least recently used */
    { uint8_t c[52] = { 0 }; c[0] = 1; CHECK(!lagfx_specrt_find(9, c, 52, &h, NULL), "the least recently used entry survived"); }
    { uint8_t c[52] = { 0 }; CHECK(lagfx_specrt_find(9, c, 52, &h, NULL), "the recently used entry was evicted"); }
    unsigned n; size_t by; uint64_t ev;
    lagfx_specrt_stats(&n, &by, &ev);
    CHECK(n == LAGFX_SPECRT_MAX_ENTRIES && ev == 1 && by == (size_t)LAGFX_SPECRT_MAX_ENTRIES * sizeof spv, "stats: %u entries %zu bytes %llu evicted", n, by, (unsigned long long)ev);
    /* byte cap */
    lagfx_specrt_clear();
    { const size_t big = LAGFX_SPECRT_MAX_BYTES / 3u + 1u; uint8_t *b = calloc(1, big);
      for (unsigned i = 0; i < 4; i++) { uint8_t c[52] = { 0 }; c[0] = (uint8_t)i; lagfx_specrt_put(3, c, 52, mask, 1, b, big); }
      lagfx_specrt_stats(&n, &by, &ev);
      CHECK(by <= LAGFX_SPECRT_MAX_BYTES && n == 2 && ev == 2, "byte cap: %u entries %zu bytes (cap %u) %llu evicted", n, by, LAGFX_SPECRT_MAX_BYTES, (unsigned long long)ev);
      uint8_t c[52] = { 0 }; CHECK(!lagfx_specrt_put(3, c, 52, mask, 1, b, (size_t)LAGFX_SPECRT_MAX_BYTES + 1u), "an over-cap module was stored");
      free(b); }
    /* an equal key replaces, it does not duplicate */
    lagfx_specrt_clear();
    { uint8_t c[52] = { 0 }; mask[0] = 0xff; lagfx_specrt_put(5, c, 52, mask, 1, spv, 10); lagfx_specrt_put(5, c, 52, mask, 1, spv, 20); lagfx_specrt_stats(&n, &by, NULL);
      CHECK(n == 1 && by == 20, "replace: %u entries %zu bytes", n, by); }
    /* threads: no crash, bounds hold */
    lagfx_specrt_clear();
    { pthread_t t[4]; for (uintptr_t i = 0; i < 4; i++) pthread_create(&t[i], NULL, hammer, (void *)i); for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
      lagfx_specrt_stats(&n, &by, NULL); CHECK(n <= LAGFX_SPECRT_MAX_ENTRIES && by <= LAGFX_SPECRT_MAX_BYTES, "bounds after threads: %u %zu", n, by); }
    lagfx_specrt_clear();
    puts(g_bad ? "FAIL spec-rt-cache" : "PASS spec-rt-cache");
    return g_bad != 0;
}
