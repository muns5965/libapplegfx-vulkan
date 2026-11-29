/* g7-mapdesc-undecoded: one line per distinct kind, count lines at 10/100/1000, OVERFLOW line for the 17th+ kind, thread safety. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>

void lagfx_a64_mdu_test(const uint8_t *d, size_t n, uint32_t mtl, uint32_t plane, int rc, unsigned *kinds, unsigned *overflow);

static int fails;
#define EXPECT(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
static const uint8_t D[64] = { 'B','G','R','A' };
static unsigned count_str(const char *buf, const char *needle) { unsigned c = 0; for (const char *q = buf; (q = strstr(q, needle)); q += strlen(needle)) c++; return c; }

static void *worker(void *a) { (void)a; for (int i = 0; i < 2000; i++) lagfx_a64_mdu_test(D, sizeof D, 500u + (unsigned)(i % 40), 0, -1, NULL, NULL); return NULL; }

int main(void) {
    char path[] = "/tmp/mdu-unit-XXXXXX"; int fd = mkstemp(path);
    setenv("LAGFX_LOG_LEVEL", "info", 1); setenv("LAGFX_LOG_FILE", path, 1);
    unsigned kinds = 0, ovf = 0;
    for (int i = 0; i < 1500; i++) lagfx_a64_mdu_test(D, sizeof D, 1, 0, -1, &kinds, &ovf);   /* one kind, repeated */
    for (uint32_t m = 2; m <= 20; m++) lagfx_a64_mdu_test(D, sizeof D, m, 0, -1, &kinds, &ovf); /* 19 more kinds: 15 fit, 4 overflow */
    for (int i = 0; i < 1100; i++) lagfx_a64_mdu_test(D, sizeof D, 99, 0, -1, &kinds, &ovf);    /* one overflow kind repeated */
    char *buf = calloc(1, 1 << 20); int rfd = open(path, O_RDONLY); ssize_t r = read(rfd, buf, (1 << 20) - 1); (void)r; close(fd); unlink(path);
    EXPECT(kinds == 16u);
    EXPECT(ovf == 4u + 1100u);
    EXPECT(count_str(buf, "NEW-KIND") == 16u);
    EXPECT(count_str(buf, "g7-mapdesc-undecoded: count") == 3u);       /* 10/100/1000 of kind 1 */
    EXPECT(count_str(buf, "OVERFLOW") == 4u);                          /* overflow 1, 10, 100, 1000 */
    free(buf);
    pthread_t t[4]; for (int i = 0; i < 4; i++) pthread_create(&t[i], NULL, worker, NULL);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    lagfx_a64_mdu_test(D, sizeof D, 1, 0, -1, &kinds, &ovf);
    EXPECT(kinds == 16u);
    EXPECT(ovf == 1104u + 4u * 2000u);   /* every call of every thread is a new (17th+) kind: none may be lost */
    printf(fails ? "mapdesc-undecoded-unit: %d FAILED\n" : "mapdesc-undecoded-unit: all passed\n", fails);
    return fails ? 1 : 0;
}
