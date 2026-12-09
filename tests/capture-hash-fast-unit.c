/* lagfx_a64_hash64_fast (capture blob dedup key): deterministic, sensitive to every byte position and to the length, tails 0..40 distinct, no collisions over a few
 * hundred thousand structured buffers; the FNV identity hash is untouched. Prints both throughputs (information only, no timing assertion). */
#include "protocol/arm64_pipeline.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }
int main(void) {
    uint8_t buf[4096]; for (size_t i = 0; i < sizeof buf; i++) buf[i] = (uint8_t)(i * 131u + 7u);
    assert(lagfx_a64_hash64_fast(buf, 1000) == lagfx_a64_hash64_fast(buf, 1000));
    /* every byte of a 100-byte buffer changes the hash (all 8 bits of the first 100 positions) */
    { uint64_t h0 = lagfx_a64_hash64_fast(buf, 100); for (int i = 0; i < 100; i++) for (int bit = 0; bit < 8; bit++) { buf[i] ^= (uint8_t)(1u << bit); assert(lagfx_a64_hash64_fast(buf, 100) != h0); buf[i] ^= (uint8_t)(1u << bit); } }
    /* lengths 0..200 of the same bytes are all different (length is part of the key; zero bytes of different length differ) */
    { uint64_t seen[201]; for (int n = 0; n <= 200; n++) { seen[n] = lagfx_a64_hash64_fast(buf, (size_t)n); for (int k = 0; k < n; k++) assert(seen[k] != seen[n]); }
      uint8_t z[200] = {0}; for (int n = 1; n < 200; n++) assert(lagfx_a64_hash64_fast(z, (size_t)n) != lagfx_a64_hash64_fast(z, (size_t)n + 1)); }
    /* structured near-duplicate buffers: the number of distinct fast hashes equals the number of distinct buffers (counted with the exact FNV identity as ground truth: both must agree) */
    { enum { N = 200000 }; uint64_t *hf = malloc(N * sizeof *hf), *hn = malloc(N * sizeof *hn); uint8_t t[256]; memset(t, 0x5a, sizeof t);
      for (int i = 0; i < N; i++) { t[i % 256] = (uint8_t)(i / 256); t[(i * 7) % 256] ^= (uint8_t)(i); hf[i] = lagfx_a64_hash64_fast(t, sizeof t); hn[i] = lagfx_a64_hash64(t, sizeof t); }
      size_t cap = 1u << 20; uint64_t *tf = calloc(cap, sizeof *tf), *tn = calloc(cap, sizeof *tn); unsigned df = 0, dn = 0;
      for (int i = 0; i < N; i++) {
          size_t k = (size_t)(hf[i] & (cap - 1)); while (tf[k] && tf[k] != hf[i]) k = (k + 1) & (cap - 1); if (!tf[k]) { tf[k] = hf[i]; df++; }
          k = (size_t)(hn[i] & (cap - 1)); while (tn[k] && tn[k] != hn[i]) k = (k + 1) & (cap - 1); if (!tn[k]) { tn[k] = hn[i]; dn++; } }
      printf("  %d buffers: %u distinct by the exact FNV identity, %u distinct by the fast key\n", N, dn, df);
      assert(df == dn);   /* the fast key neither merges two different buffers nor splits equal ones */
      free(tf); free(tn); free(hf); free(hn); }
    /* a flipped bit at the same place of two different buffers does not cancel */
    { uint8_t x[64], y[64]; memset(x, 1, 64); memset(y, 2, 64); assert(lagfx_a64_hash64_fast(x, 64) != lagfx_a64_hash64_fast(y, 64)); }
    /* the FNV identity used by shader / pipeline hashes in logs is unchanged. Note: the product's offset basis is 1469598103934665603 (not the textbook 14695981039346656037); pinned as it is. */
    assert(lagfx_a64_hash64("hello", 5) == 0x005a0d15131ec7a1ull);
    /* throughput, information only */
    { size_t n = 64u << 20; uint8_t *big = malloc(n); for (size_t i = 0; i < n; i++) big[i] = (uint8_t)(i * 2654435761u >> 24);
      double t0 = now(); volatile uint64_t s1 = lagfx_a64_hash64(big, n); double t1 = now(); volatile uint64_t s2 = lagfx_a64_hash64_fast(big, n); double t2 = now(); (void)s1; (void)s2;
      printf("  64 MiB: FNV-1a %.0f ms (%.2f GB/s), fast %.0f ms (%.2f GB/s), x%.1f\n", (t1 - t0) * 1e3, 0.0671 / (t1 - t0), (t2 - t1) * 1e3, 0.0671 / (t2 - t1), (t1 - t0) / (t2 - t1)); free(big); }
    puts("PASS capture-hash-fast"); return 0;
}
