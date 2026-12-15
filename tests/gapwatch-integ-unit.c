/*
 * Gap watch wired into the protocol (diag.c collector, CmdDefineHostTask hooks): the same command sequence run with LAGFX_GAPWATCH unset and =1 leaves identical host
 * state (task entry, command / completion / interrupt counters, pending masks); only the ON run prints g7-gapwatch lines. Child processes keep the environment switch honest.
 * SPDX-License-Identifier: MIT
 */
#include "dispatchers/channel_0_dispatcher.h"
#include "protocol/diag.h"
#include "protocol/state.h"
#include "protocol/gapwatch.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_ns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }
static long file_lines(const char *path, const char *needle) {
    FILE *f = fopen(path, "r"); if (!f) return -1;
    char line[4096]; long n = 0;
    while (fgets(line, sizeof line, f)) if (strstr(line, needle)) n++;
    fclose(f); return n;
}

/* The scenario; writes the observable host state to `state_path` (one line) */
static void scenario(const char *state_path) {
    lagfx_protocol_t *p = calloc(1, sizeof *p);
    p->magic = LAGFX_PROTOCOL_MAGIC;
    uint8_t c20[16] = {0x20, 0, 0, 0, 16, 0, 0, 0, 0x00, 0x87, 3, 0};
    uint8_t c38[28] = {0x38, 0, 0, 0, 28, 0, 0, 0, 0x00, 0x88, 3, 0};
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
    p->diag2.last_cmd_ns = now_ns() - 12ull * 1000000000ull;   /* the gap is open: the last command is 12 s old */
    for (int i = 0; i < 3; i++) { lagfx_diag_tick(p); usleep(1500); }
    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, 2);
    assert(t && t->root_page_pfn == 0x2000 && t->lists_set && t->objects_addr == 0x4000);
    FILE *f = fopen(state_path, "w");
    fprintf(f, "root=%llx lists=%d obj=%llx pl=%llx act=%u seq=%llu cmds=%llu irq=%llu done=%llu pend=%x disp=%x held=%x ring=%llx\n", (unsigned long long)t->root_page_pfn, (int)t->lists_set,
            (unsigned long long)t->objects_addr, (unsigned long long)t->placement_addr, (unsigned)t->active_objects.count, (unsigned long long)p->diag2.seq,
            (unsigned long long)p->diag2.src_cmds[LAGFX_DIAG_COMPUTE], (unsigned long long)p->diag2.irq_raised, (unsigned long long)p->total_cmds_completed,
            (unsigned)p->pending_stamps_bitmask, (unsigned)p->pending_displays_bitmask, (unsigned)p->a64_held_chan_mask, (unsigned long long)p->ring_base_pfn);
    fclose(f);
}

static int run_child(const char *on, const char *log, const char *state) {
    pid_t pid = fork(); assert(pid >= 0);
    if (pid == 0) {
        if (on) setenv("LAGFX_GAPWATCH", on, 1); else unsetenv("LAGFX_GAPWATCH");
        setenv("LAGFX_LOG_FILE", log, 1); setenv("LAGFX_LOG_LEVEL", "info", 1);
        setenv("LAGFX_GAPWATCH_PERIOD_MS", "1", 1);
        scenario(state);
        _exit(0);
    }
    int st = 0; waitpid(pid, &st, 0); return WIFEXITED(st) ? WEXITSTATUS(st) : 99;
}
static void slurp(const char *p, char *b, size_t n) { FILE *f = fopen(p, "r"); b[0] = 0; if (f) { if (!fgets(b, (int)n, f)) b[0] = 0; fclose(f); } }

int main(void) {
    char off_log[] = "/tmp/lagfx-gw-off-XXXXXX", on_log[] = "/tmp/lagfx-gw-on-XXXXXX", off_st[] = "/tmp/lagfx-gw-offs-XXXXXX", on_st[] = "/tmp/lagfx-gw-ons-XXXXXX";
    close(mkstemp(off_log)); close(mkstemp(on_log)); close(mkstemp(off_st)); close(mkstemp(on_st));
    assert(run_child(NULL, off_log, off_st) == 0);
    assert(run_child("1", on_log, on_st) == 0);
    char a[512], b[512]; slurp(off_st, a, sizeof a); slurp(on_st, b, sizeof b);
    assert(a[0] && strcmp(a, b) == 0);   /* OFF-invariance: identical host state, no interrupt, no completion, nothing pending or held */
    assert(file_lines(off_log, "g7-gapwatch") == 0);
    assert(file_lines(off_log, "REDEFINED old_root_pfn=0x1000 new_root_pfn=0x2000") == 1 && file_lines(on_log, "REDEFINED old_root_pfn=0x1000 new_root_pfn=0x2000") == 1);   /* the existing line is unchanged */
    assert(file_lines(on_log, "g7-gapwatch: sample=") >= 2);
    assert(file_lines(on_log, "g7-gapwatch-redef: before task=2 root_pfn=0x1000") == 1);
    assert(file_lines(on_log, "g7-gapwatch-redef: after task=2 root_pfn=0x2000") == 1 && file_lines(on_log, "changed=[root_pfn(0x1000->0x2000)]") == 1);
    assert(file_lines(on_log, "since_last_ms[0x20=") == 1);
    unlink(off_log); unlink(on_log); unlink(off_st); unlink(on_st);
    printf("gapwatch-integ-unit OK\n");
    return 0;
}
