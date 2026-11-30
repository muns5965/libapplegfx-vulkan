/* lagfx_progress.h: journal, resume, torn last line, blobs, heartbeat, and a REAL kill/resume: a child process runs five stages and is SIGKILLed in the middle of the third;
 * the second run must skip stages 1-2, redo stage 3, and finish 4-5. Same for the reduction-ladder row journal (LAGFX_PIPELINE_REDUCE_RESUME) in pipeline-reduce-unit. SPDX-License-Identifier: MIT */
#include "common/lagfx_progress.h"
#include <signal.h>
#include <sys/wait.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

/* the "long tool": five stages; a finished one is recorded; log = file where each stage that actually RAN appends its name */
static void tool(const char *journal, const char *ranlog, int hang_in) {
    lprog_t p; lprog_init(&p, "unit-tool", journal, 0); p.quiet = 1;
    for (int i = 1; i <= 5; i++) {
        char key[32], val[32]; snprintf(key, sizeof key, "stage%d", i);
        if (lprog_get(&p, key, val, sizeof val)) continue;
        lprog_begin(&p, "stage %d", i);
        FILE *f = fopen(ranlog, "a"); fprintf(f, "%d\n", i); fclose(f);
        if (i == hang_in) { for (;;) sleep(1); }   /* killed here by the parent */
        snprintf(val, sizeof val, "result-%d", i * i);
        lprog_end(&p);
        lprog_put(&p, key, val);
    }
    lprog_close(&p);
}
static void slurp(const char *path, char *o, size_t cap) { FILE *f = fopen(path, "r"); size_t n = f ? fread(o, 1, cap - 1, f) : 0; o[n] = 0; if (f) fclose(f); }

int main(void) {
    char dir[] = "/tmp/lagfx-progress-XXXXXX";
    if (!mkdtemp(dir)) return 77;
    char jr[300], ran[300], buf[200], v[64];
    snprintf(jr, sizeof jr, "%s/journal", dir); snprintf(ran, sizeof ran, "%s/ran", dir);

    /* basic journal */
    lprog_t p; lprog_init(&p, "unit", jr, 0); p.quiet = 1;
    CHECK(!lprog_get(&p, "a", v, sizeof v), "empty journal has nothing");
    CHECK(lprog_put(&p, "a", "1") == 0 && lprog_get(&p, "a", v, sizeof v) && !strcmp(v, "1"), "put then get");
    lprog_put(&p, "a", "2");
    CHECK(lprog_get(&p, "a", v, sizeof v) && !strcmp(v, "2"), "the LAST value of a key wins");
    lprog_put(&p, "tab\tkey", "val\nue");
    CHECK(lprog_get(&p, "tab\tkey", v, sizeof v) && !strcmp(v, "val ue"), "TAB / newline in key or value are sanitized, not able to forge a line");
    CHECK(!lprog_get(&p, "b", v, sizeof v), "other key absent");
    /* a torn last line (killed while writing) is ignored */
    FILE *f = fopen(jr, "a"); fputs("J\tc\tpartial", f); fclose(f);
    CHECK(!lprog_get(&p, "c", v, sizeof v), "a line without its newline is not a result");
    lprog_put(&p, "d", "4");   /* appended after the torn text: the torn fragment must not swallow it */
    CHECK(!lprog_get(&p, "c", v, sizeof v), "still no c");
    CHECK(lprog_get(&p, "d", v, sizeof v) && !strcmp(v, "4"), "d, written after the torn line, is intact");
    { FILE *g = fopen(jr, "a"); fputs("J\tf\twrong\t0000000000000000\n", g); fclose(g); }
    CHECK(!lprog_get(&p, "f", v, sizeof v), "a complete line with a wrong checksum is not a result");
    lprog_put(&p, "e", "5");
    CHECK(lprog_get(&p, "e", v, sizeof v) && !strcmp(v, "5"), "later complete lines are read");
    /* blobs */
    unsigned char big[100000]; for (size_t i = 0; i < sizeof big; i++) big[i] = (unsigned char)(i * 7 + 3);
    void *got = NULL; size_t gn = 0;
    CHECK(lprog_blob_save(&p, "img", big, sizeof big) == 0 && lprog_blob_load(&p, "img", &got, &gn) && gn == sizeof big && !memcmp(got, big, gn), "blob round trip");
    free(got); got = NULL;
    char bp[400]; lprog_blob_path(&p, "img", bp, sizeof bp);
    { FILE *b = fopen(bp, "r+b"); fseek(b, 5000, SEEK_SET); fputc(0xff ^ big[5000 - 16], b); fclose(b); }
    CHECK(!lprog_blob_load(&p, "img", &got, &gn), "a damaged blob is refused (checksum)");
    { FILE *b = fopen(bp, "wb"); fwrite(big, 1, 100, b); fclose(b); }
    CHECK(!lprog_blob_load(&p, "img", &got, &gn), "a truncated blob is refused");
    CHECK(!lprog_blob_load(&p, "nothing", &got, &gn), "an absent blob is absent");
    lprog_close(&p);
    /* no journal configured: all misses, puts are no-ops */
    lprog_t q; lprog_init(&q, "unit", "", 0); q.quiet = 1;
    CHECK(lprog_put(&q, "x", "1") == 0 && !lprog_get(&q, "x", v, sizeof v) && lprog_blob_save(&q, "x", big, 4) == 0 && !lprog_blob_load(&q, "x", &got, &gn), "without a journal nothing is kept and nothing fails");
    lprog_close(&q);

    /* heartbeat: 1 s period, ~2.5 s in one stage -> at least 2 'still in' lines on stderr (captured through a pipe) */
    { int pf[2]; if (pipe(pf) == 0) {
        int save = dup(2); dup2(pf[1], 2);
        lprog_t h; lprog_init(&h, "hb", "", 1);
        lprog_begin(&h, "slow stage"); usleep(2600 * 1000); double d = lprog_end(&h); lprog_close(&h);
        dup2(save, 2); close(save); close(pf[1]);
        char out[4000]; ssize_t n = read(pf[0], out, sizeof out - 1); out[n < 0 ? 0 : n] = 0; close(pf[0]);
        int still = 0; for (char *s = out; (s = strstr(s, "still in slow stage")); s++) still++;
        CHECK(still >= 2 && strstr(out, "begin slow stage") && strstr(out, "end slow stage (took 2.") && d > 2.5, "heartbeat lines (%d) and begin/end timing:\n%s", still, out);
    } }

    /* kill / resume of a tool run, for real */
    char j2[300]; snprintf(j2, sizeof j2, "%s/j2", dir); unlink(ran);
    pid_t c = fork();
    if (c == 0) { tool(j2, ran, 3); _exit(0); }
    for (int i = 0; i < 100; i++) { slurp(ran, buf, sizeof buf); if (strstr(buf, "3\n")) break; usleep(50000); }
    kill(c, SIGKILL); int st; waitpid(c, &st, 0);
    slurp(ran, buf, sizeof buf);
    CHECK(!strcmp(buf, "1\n2\n3\n") && WIFSIGNALED(st), "first run reached stage 3 and was killed: ran=%s", buf);
    unlink(ran);
    c = fork();
    if (c == 0) { tool(j2, ran, 0); _exit(0); }
    waitpid(c, &st, 0);
    slurp(ran, buf, sizeof buf);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0 && !strcmp(buf, "3\n4\n5\n"), "second run skipped stages 1-2 (done before the kill) and ran 3, 4, 5: ran=%s", buf);
    unlink(ran);
    c = fork();
    if (c == 0) { tool(j2, ran, 0); _exit(0); }
    waitpid(c, &st, 0);
    slurp(ran, buf, sizeof buf);
    CHECK(buf[0] == 0, "a third run has nothing left to do: ran=%s", buf);

    char cmd[400]; snprintf(cmd, sizeof cmd, "rm -rf %s", dir); if (system(cmd)) {}
    printf("%s\n", g_fail ? "FAILED" : "OK");
    return g_fail ? 1 : 0;
}
