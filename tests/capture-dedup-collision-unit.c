/* Capture blob dedup under FORCED key collisions: different bytes with the same key and the same size must never be merged, the same bytes still are, and a file of an earlier run
 * that sits under the same name is compared, not trusted. Also the blob key itself: unaligned starts, lengths around the 8 / 32 byte steps, an empty buffer, the last byte. */
#include "protocol/arm64_capture.h"
#include "protocol/arm64_dump.h"
#include "protocol/arm64_pipeline.h"
#include <assert.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char g_dir[256];
static void fresh(void) {
    snprintf(g_dir, sizeof g_dir, "/tmp/lagfx-dedup-%d-XXXXXX", (int)getpid());
    assert(mkdtemp(g_dir));
    setenv("LAGFX_ARM64_DUMP_DIR", g_dir, 1); setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP", "1", 1); setenv("LAGFX_ARM64_DUMP_DATA", "1", 1);
    lagfx_a64_dump_reset(); lagfx_a64_capture_reset();
}
static size_t nfiles(void) { size_t n = 0; DIR *d = opendir(g_dir); for (struct dirent *e; d && (e = readdir(d));) if (!strncmp(e->d_name, "cap_", 4)) n++; if (d) closedir(d); return n; }
static int read_file(const char *name, uint8_t *b, size_t n) { char p[400]; snprintf(p, sizeof p, "%s/%s", g_dir, name); int fd = open(p, O_RDONLY); if (fd < 0) return -1; ssize_t r = read(fd, b, n); close(fd); return (int)r; }
static void idx_has(const char *needle, int *count) { char p[400]; snprintf(p, sizeof p, "%s/index.txt", g_dir); FILE *f = fopen(p, "r"); char l[512]; *count = 0; while (f && fgets(l, sizeof l, f)) if (strstr(l, needle)) (*count)++; if (f) fclose(f); }

int main(void) {
    uint8_t A[4096], B[4096], C3[4096];
    for (int i = 0; i < 4096; i++) A[i] = (uint8_t)(i * 7 + 1), B[i] = A[i], C3[i] = (uint8_t)(i * 13 + 5);
    B[4095] ^= 1;   /* differs in the LAST byte only */

    /* --- 1. the real key: normal dedup of equal bytes, no merge of different bytes --- */
    fresh();
    uint32_t a1 = lagfx_a64_capture_test_put_blob(A, 4096, 4096), a2 = lagfx_a64_capture_test_put_blob(A, 4096, 4096), b1 = lagfx_a64_capture_test_put_blob(B, 4096, 4096);
    assert(a1 && a1 == a2 && b1 && b1 != a1);
    assert(nfiles() == 2 && lagfx_a64_capture_collisions() == 0);
    puts("PASS equal bytes dedup to one file, a last-byte difference is a separate blob");

    /* --- 2. FORCED collision: every key is the same value --- */
    fresh(); lagfx_a64_capture_test_force_hash(0x1234567890abcdefull);
    uint64_t c0 = lagfx_a64_capture_collisions();
    uint32_t x1 = lagfx_a64_capture_test_put_blob(A, 4096, 4096);
    uint32_t y1 = lagfx_a64_capture_test_put_blob(B, 4096, 4096);   /* same key, same size, other bytes */
    uint32_t z1 = lagfx_a64_capture_test_put_blob(C3, 4096, 4096);
    uint32_t x2 = lagfx_a64_capture_test_put_blob(A, 4096, 4096);   /* equal bytes again: must find the FIRST blob, not a new one */
    uint32_t y2 = lagfx_a64_capture_test_put_blob(B, 4096, 4096);
    assert(x1 && y1 && z1 && x1 != y1 && y1 != z1 && x1 != z1);
    assert(x2 == x1 && y2 == y1);
    assert(nfiles() == 3);
    assert(lagfx_a64_capture_collisions() > c0);
    uint8_t buf[4096];
    assert(read_file("cap_1234567890abcdef.bin", buf, 4096) == 4096 && !memcmp(buf, A, 4096));
    assert(read_file("cap_1234567890abcdef_1.bin", buf, 4096) == 4096 && !memcmp(buf, B, 4096));
    assert(read_file("cap_1234567890abcdef_2.bin", buf, 4096) == 4096 && !memcmp(buf, C3, 4096));
    int n1; idx_has("file=cap_1234567890abcdef_1.bin", &n1); assert(n1 == 1);
    puts("PASS forced key collision: three different buffers get three files (cap_<key>.bin, _1, _2); equal bytes still reuse their own blob");

    /* --- 3. a file of an EARLIER run under the same name with other content is not reused --- */
    fresh(); lagfx_a64_capture_test_force_hash(0xfeedfacecafebeefull);
    { char p[400]; snprintf(p, sizeof p, "%s/cap_feedfacecafebeef.bin", g_dir); int fd = open(p, O_WRONLY | O_CREAT, 0600); assert(fd >= 0); assert(write(fd, B, 4096) == 4096); close(fd); }   /* an old file: B's bytes */
    uint32_t o1 = lagfx_a64_capture_test_put_blob(A, 4096, 4096);   /* A under the same key: must not point at B's file */
    assert(o1);
    assert(read_file("cap_feedfacecafebeef.bin", buf, 4096) == 4096 && !memcmp(buf, B, 4096));            /* the old file is untouched */
    assert(read_file("cap_feedfacecafebeef_1.bin", buf, 4096) == 4096 && !memcmp(buf, A, 4096));          /* A got its own */
    uint32_t o2 = lagfx_a64_capture_test_put_blob(B, 4096, 4096);   /* B equals the old file: that file is reused (no new file) */
    assert(o2 && o2 != o1 && nfiles() == 2);
    puts("PASS an earlier run's file under the same name is compared: other bytes get a new name, equal bytes reuse it");

    /* --- 4. size and truncation are part of the identity --- */
    fresh(); lagfx_a64_capture_test_force_hash(0x1111111111111111ull);
    uint32_t s1 = lagfx_a64_capture_test_put_blob(A, 4096, 4096), s2 = lagfx_a64_capture_test_put_blob(A, 4000, 4096), s3 = lagfx_a64_capture_test_put_blob(A, 4096, 8192);
    assert(s1 != s2 && s1 != s3 && s2 != s3);
    puts("PASS same key, different size or different full size: separate blobs");
    assert(lagfx_a64_capture_test_put_blob(A, 0, 0) == 0 && lagfx_a64_capture_test_put_blob(NULL, 4, 4) == 0);
    puts("PASS an empty buffer is no blob");

    /* --- 5. the key function: unaligned starts, every length around the 8 and 32 byte steps, the last byte --- */
    lagfx_a64_capture_test_force_hash(0);
    static uint8_t big[600]; for (int i = 0; i < 600; i++) big[i] = (uint8_t)(i * 29 + 3);
    for (int off = 0; off < 8; off++) {
        for (int len = 0; len <= 100; len++) {
            uint64_t h = lagfx_a64_hash64_fast(big + off, (size_t)len);
            uint8_t copy[128]; memcpy(copy, big + off, (size_t)len);   /* the same bytes at an aligned address give the same key (no alignment dependence) */
            assert(h == lagfx_a64_hash64_fast(copy, (size_t)len));
            if (len > 0) { copy[len - 1] ^= 0x80; assert(lagfx_a64_hash64_fast(copy, (size_t)len) != h); }   /* the very last byte counts, at every length */
        }
    }
    puts("PASS key: no alignment dependence at 8 start offsets, lengths 0..100 incl. the 8 / 32 byte step edges, the last byte always changes it");
    lagfx_a64_capture_reset(); lagfx_a64_dump_reset();
    puts("PASS capture-dedup-collision"); return 0;
}
