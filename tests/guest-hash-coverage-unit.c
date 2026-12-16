/* The guest-surface content hash (ms_hash_band, used by ms_pages_hash / ms_stage_hash) must change when ANY single byte changes. Regression for the original Henge bug d3e3659
 * (hash read 8 of every 64 bytes: 582 of the 4096 flips below were invisible). Every byte of buffers of awkward lengths is flipped one at a time, with two flip values; a band split
 * (as ms_pages_hash does for big surfaces) is checked too: flips on both sides of the split must move the final hash. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
uint64_t lagfx_a64_hash_band_for_test(uint64_t h, const uint8_t *buf, size_t nb);
#define SEED 1469598103934665603ull
static int fails;
static void check_len(size_t n) {
    uint8_t *b = malloc(n ? n : 1);
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(i * 131u + 7u);
    const uint64_t base = lagfx_a64_hash_band_for_test(SEED, b, n);
    size_t missed = 0;
    for (size_t i = 0; i < n; i++) for (int k = 0; k < 2; k++) {
        const uint8_t old = b[i];
        b[i] = k ? (uint8_t)(old ^ 0x80u) : (uint8_t)(old + 1u);
        if (lagfx_a64_hash_band_for_test(SEED, b, n) == base) missed++;
        b[i] = old;
    }
    printf("len %zu: %zu of %zu single-byte changes not seen\n", n, missed, n * 2);
    if (missed) fails++;
    /* two bands: flips in either must move the combined hash */
    if (n >= 16) {
        const size_t cut = (n / 2) & ~(size_t)7u ? (n / 2) & ~(size_t)7u : 8;
        const uint64_t two = lagfx_a64_hash_band_for_test(lagfx_a64_hash_band_for_test(SEED, b, cut), b + cut, n - cut);
        size_t m2 = 0;
        for (size_t i = 0; i < n; i++) {
            b[i] ^= 0x01u;
            if (lagfx_a64_hash_band_for_test(lagfx_a64_hash_band_for_test(SEED, b, cut), b + cut, n - cut) == two) m2++;
            b[i] ^= 0x01u;
        }
        if (m2) { printf("len %zu banded at %zu: %zu not seen\n", n, cut, m2); fails++; }
    }
    free(b);
}
int main(void) {
    static const size_t lens[] = {1, 7, 8, 9, 63, 64, 65, 512, 4095, 4096, 4099, 70000};
    for (size_t i = 0; i < sizeof lens / sizeof *lens; i++) check_len(lens[i]);
    if (fails) { puts("FAIL: the hash misses single-byte changes"); return 1; }
    puts("PASS: every single-byte change moves the guest-surface hash (whole range, tails, band split)");
    return 0;
}
