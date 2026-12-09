/* Capture cost per blob, split by what the EXEC-LOCK thread pays: synchronous capture (hash + new-file write, and for a repeated blob hash + byte-compare read of the file) against the
 * asynchronous hand-off (an immutable memcpy of the bytes; hash / compare / write move to the worker). Host numbers (this machine's CPU and filesystem): they show the SHAPE and the
 * ratio of the pieces, NOT the Y700's time. Not a pass/fail timing test: it asserts only that every step worked and that the repeated blob really took the dedup path.
 * Usage: capture-lock-cost-bench [MiB...]   (default 1 8 32). Prints one line per size. */
#include "protocol/arm64_capture.h"
#include "protocol/arm64_dump.h"
#include "protocol/arm64_pipeline.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static double best3(double a, double b, double c) { double m = a < b ? a : b; return m < c ? m : c; }

int main(int argc, char **argv) {
    char dir[256]; snprintf(dir, sizeof dir, "/tmp/lagfx-lockbench-%d-XXXXXX", (int)getpid()); assert(mkdtemp(dir));
    setenv("LAGFX_ARM64_DUMP_DIR", dir, 1); setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP", "1", 1); setenv("LAGFX_ARM64_DUMP_DATA", "1", 1);
    setenv("LAGFX_ARM64_DUMP_DATA_MAX_TOTAL", "4294967296", 1); setenv("LAGFX_ARM64_DUMP_DATA_MAX_OBJ", "268435456", 1);
    lagfx_a64_dump_reset(); lagfx_a64_capture_reset();
    unsigned sizes[8] = { 1, 8, 32 }; int ns = 3;
    if (argc > 1) { ns = 0; for (int i = 1; i < argc && ns < 8; i++) sizes[ns++] = (unsigned)atoi(argv[i]); }
    printf("MiB | sync_new_blob_ms (hash+write) | sync_repeat_blob_ms (hash+read-compare) | hash_only_ms | async_lock_handoff_ms (memcpy) | hash MiB/s\n");
    for (int k = 0; k < ns; k++) {
        const size_t n = (size_t)sizes[k] << 20;
        uint8_t *src = malloc(n), *dst = malloc(n);
        assert(src && dst);
        for (size_t i = 0; i < n; i++) src[i] = (uint8_t)((i * 2654435761u) >> 13);
        double th[3], tc[3];
        for (int r = 0; r < 3; r++) { double t0 = now_ms(); volatile uint64_t h = lagfx_a64_hash64_fast(src, n); (void)h; th[r] = now_ms() - t0; }
        for (int r = 0; r < 3; r++) { double t0 = now_ms(); memcpy(dst, src, n); tc[r] = now_ms() - t0; dst[0] ^= 1; }
        src[0] = (uint8_t)(src[0] + sizes[k]);   /* a blob no earlier size produced */
        double t0 = now_ms(); uint32_t id1 = lagfx_a64_capture_test_put_blob(src, n, n); double t_new = now_ms() - t0;
        double t_rep[3];
        uint32_t id2 = 0;
        for (int r = 0; r < 3; r++) { t0 = now_ms(); id2 = lagfx_a64_capture_test_put_blob(src, n, n); t_rep[r] = now_ms() - t0; }
        assert(id1 && id2 == id1);   /* the repeats took the dedup path (same id, no new file) */
        const double hb = best3(th[0], th[1], th[2]);
        printf("%3u | %8.2f | %8.2f | %8.2f | %8.2f | %8.0f\n", sizes[k], t_new, best3(t_rep[0], t_rep[1], t_rep[2]), hb, best3(tc[0], tc[1], tc[2]), (double)sizes[k] * 1000.0 / hb);
        free(src); free(dst);
    }
    return 0;
}
