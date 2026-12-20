/*
 * Post-REDEFINE observation wired into the protocol (diag.c, CmdDefineHostTask, the drain hooks): the same command sequence run in a child process with both switches OFF and with the
 * defaults leaves identical host state; the log of the OFF run has no g7-cmdfull / g7-cmdring / g7-task line, the log of the default run has them, and every OTHER line of the two logs
 * (the existing "diag cmd" / REDEFINED / g7-gpu lines) is byte-identical once the wall-clock "t=+Nms" and the log's own running log_bytes= are blanked. The new lines never reach stderr (the runner's 2 MiB run log).
 * SPDX-License-Identifier: MIT
 */
#include "dispatchers/channel_0_dispatcher.h"
#include "protocol/diag.h"
#include "protocol/state.h"
#include "protocol/redef_obs.h"
#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void scenario(const char *state_path) {
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC;
    uint8_t c20[16] = {0x20, 0, 0, 0, 16, 0, 0, 0, 0x00, 0x87, 3, 0};
    uint8_t c38[28] = {0x38, 0, 0, 0, 28, 0, 0, 0, 0x00, 0x88, 3, 0};
    uint8_t c25[20] = {0x25, 0, 0, 0, 20, 0, 0, 0, 0x00, 0x89, 3, 0, 2, 0, 0, 0, 0x1a, 0, 0, 0};
    lagfx_diag_mmio_at(p, 0x1020, true);   /* starts the clock */
    lagfx_diag_cmd(p, LAGFX_DIAG_COMPUTE, 3, 0x6e24, c20, sizeof c20);
    uint32_t w[4] = {4, 0, 0x40, 0x1000};
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h); h.opcode = 0x38; h.payload = (const uint8_t *)w; h.payload_size = 16;
    assert(lagfx_define_host_task(p, &h));
    uint32_t l[7] = {2, 0x4000, 0, 0x104000, 0, 0xc000, 0x10000};
    h.opcode = 0x44; h.payload = (const uint8_t *)l; h.payload_size = 28;
    assert(lagfx_define_task_lists(p, &h));
    lagfx_diag_cmd(p, LAGFX_DIAG_COMPUTE, 3, 0x6e34, c38, sizeof c38);
    w[3] = 0x2000; h.opcode = 0x38; h.payload = (const uint8_t *)w; h.payload_size = 16;
    assert(lagfx_define_host_task(p, &h));   /* the REDEFINITION */
    for (int i = 0; i < 5; i++) lagfx_diag_cmd(p, LAGFX_DIAG_COMPUTE, 2, 0x100 + 0x14u * i, c25, sizeof c25);
    lagfx_diag_cmd(p, LAGFX_DIAG_COMPUTE, 3, 0x6e44, c20, sizeof c20);
    for (int i = 0; i < 3; i++) { lagfx_diag_tick(p); usleep(1000); }
    lagfx_diag_final(p);
    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, 2);
    assert(t && t->root_page_pfn == 0x2000 && t->lists_set && t->objects_addr == 0x4000);
    FILE *f = fopen(state_path, "w");
    fprintf(f, "root=%llx lists=%d obj=%llx pl=%llx act=%u seq=%llu cmds=%llu irq=%llu done=%llu pend=%x disp=%x held=%x\n", (unsigned long long)t->root_page_pfn, (int)t->lists_set,
            (unsigned long long)t->objects_addr, (unsigned long long)t->placement_addr, (unsigned)t->active_objects.count, (unsigned long long)p->diag2.seq,
            (unsigned long long)p->diag2.src_cmds[LAGFX_DIAG_COMPUTE], (unsigned long long)p->diag2.irq_raised, (unsigned long long)p->total_cmds_completed,
            (unsigned)p->pending_stamps_bitmask, (unsigned)p->pending_displays_bitmask, (unsigned)p->a64_held_chan_mask);
    fclose(f);
}

static int run_child(bool off, const char *log, const char *err, const char *state) {
    pid_t pid = fork(); assert(pid >= 0);
    if (pid == 0) {
        if (off) { setenv("LAGFX_CMD_FULL_AFTER_REDEFINE", "0", 1); setenv("LAGFX_TASK_CENSUS", "0", 1); } else { unsetenv("LAGFX_CMD_FULL_AFTER_REDEFINE"); unsetenv("LAGFX_TASK_CENSUS"); }
        setenv("LAGFX_LOG_FILE", log, 1); setenv("LAGFX_LOG_LEVEL", "info", 1);
        if (!freopen(err, "w", stderr)) _exit(98);
        scenario(state);
        _exit(0);
    }
    int st = 0; waitpid(pid, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : 99;
}
static bool is_new(const char *l) { return strstr(l, "g7-cmdfull") || strstr(l, "g7-cmdring") || strstr(l, "g7-task-census") || strstr(l, "g7-task-drop") || strstr(l, "g7-prestop-summary") || strstr(l, "g7-cleanup-burst"); }
/* every line except the new ones, with "t=+<digits>ms" blanked and the wall-clock banner pid dropped */
static void filtered(const char *path, char *out, size_t cap, int *newlines) {
    FILE *f = fopen(path, "r"); assert(f); size_t o = 0; char ln[8192]; *newlines = 0; out[0] = 0;
    while (fgets(ln, sizeof ln, f)) {
        if (is_new(ln)) { (*newlines)++; continue; }
        if (!strncmp(ln, "LAGFX [INIT ]", 13)) continue;
        char *t = strstr(ln, "t=+"); if (t) { char *e = t + 3; while (isdigit((unsigned char)*e)) e++; memmove(t + 3, e, strlen(e) + 1); }
        for (char *lb = ln; (lb = strstr(lb, "log_bytes=")) != NULL; ) { lb += 10; char *e = lb; while (isdigit((unsigned char)*e)) e++; memmove(lb, e, strlen(e) + 1); }   /* the running byte count of the log itself necessarily differs */
        size_t n = strlen(ln); assert(o + n < cap); memcpy(out + o, ln, n + 1); o += n;
    }
    fclose(f);
}
static void slurp(const char *p, char *b, size_t n) { FILE *f = fopen(p, "r"); b[0] = 0; if (f) { if (!fgets(b, (int)n, f)) b[0] = 0; fclose(f); } }
static long file_has(const char *path, const char *needle) { FILE *f = fopen(path, "r"); if (!f) return -1; char l[8192]; long n = 0; while (fgets(l, sizeof l, f)) n += strstr(l, needle) != NULL; fclose(f); return n; }

int main(void) {
    char off_log[] = "/tmp/lagfx-ro-off-XXXXXX", on_log[] = "/tmp/lagfx-ro-on-XXXXXX", off_err[] = "/tmp/lagfx-ro-offe-XXXXXX", on_err[] = "/tmp/lagfx-ro-one-XXXXXX", off_st[] = "/tmp/lagfx-ro-offs-XXXXXX", on_st[] = "/tmp/lagfx-ro-ons-XXXXXX";
    close(mkstemp(off_log)); close(mkstemp(on_log)); close(mkstemp(off_err)); close(mkstemp(on_err)); close(mkstemp(off_st)); close(mkstemp(on_st));
    assert(run_child(true, off_log, off_err, off_st) == 0);
    assert(run_child(false, on_log, on_err, on_st) == 0);
    char a[512], b[512]; slurp(off_st, a, sizeof a); slurp(on_st, b, sizeof b);
    assert(a[0] && strcmp(a, b) == 0);   /* identical host state */
    static char fa[1 << 20], fb[1 << 20]; int na, nb;
    filtered(off_log, fa, sizeof fa, &na); filtered(on_log, fb, sizeof fb, &nb);
    assert(na == 0 && nb > 0);
    assert(strcmp(fa, fb) == 0);   /* existing log output unchanged (new lines aside) */
    assert(file_has(on_log, "diag cmd #") >= 4 && file_has(on_log, "REDEFINED old_root_pfn=0x1000 new_root_pfn=0x2000") == 1);
    assert(file_has(on_log, "g7-cmdfull-start:") == 1 && file_has(on_log, "g7-cmdfull: #") == 7 && file_has(on_log, "g7-cmdfull-final:") == 1);   /* the 0x38, 5 x 0x25, the 0x20 */
    assert(file_has(on_log, "g7-cmdring: reason=final") == 1 && file_has(on_log, "g7-task-census: when=redefine task=2 old_root_pfn=0x1000 new_root_pfn=0x2000") == 1);
    assert(file_has(on_log, "g7-task-census: when=remove-train-end train=1 ended_by=next-command remove_0x25_requests=5") == 1);
    assert(file_has(off_log, "g7-cmd") == 0 && file_has(off_log, "g7-task-") == 0);
    assert(file_has(on_err, "g7-cmd") == 0 && file_has(on_err, "g7-task-") == 0 && file_has(off_err, "g7-cmd") == 0);   /* never on stderr */
    unlink(off_log); unlink(on_log); unlink(off_err); unlink(on_err); unlink(off_st); unlink(on_st);
    puts("PASS: observation wired in; OFF = no new line, ON = same host state and same existing log lines, nothing on stderr");
    return 0;
}
