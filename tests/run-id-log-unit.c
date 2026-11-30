/* g7-run-id is the FIRST line of the lagfx log: sanitized LAGFX_RUN_ID, length-capped, 'none' when unset. SPDX-License-Identifier: MIT */
#include "protocol/diag.h"
#include "common/log.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    char rid[72];
    unsetenv("LAGFX_RUN_ID");
    lagfx_run_id_sanitized(rid, sizeof rid); assert(!strcmp(rid, "none"));
    setenv("LAGFX_RUN_ID", "", 1);
    lagfx_run_id_sanitized(rid, sizeof rid); assert(!strcmp(rid, "none"));
    setenv("LAGFX_RUN_ID", "run 1;$(x)/..\n", 1);
    lagfx_run_id_sanitized(rid, sizeof rid); assert(!strcmp(rid, "run1x..") );
    setenv("LAGFX_RUN_ID", "; /", 1);
    lagfx_run_id_sanitized(rid, sizeof rid); assert(!strcmp(rid, "none"));
    char longv[300]; memset(longv, 'a', sizeof longv - 1); longv[sizeof longv - 1] = 0;
    setenv("LAGFX_RUN_ID", longv, 1);
    lagfx_run_id_sanitized(rid, sizeof rid); assert(strlen(rid) == 64);

    /* the log file: first line, before the INIT banner */
    char path[] = "/tmp/lagfx-runid-unit-XXXXXX";
    int fd = mkstemp(path); assert(fd >= 0); close(fd);
    setenv("LAGFX_LOG_FILE", path, 1); setenv("LAGFX_LOG_LEVEL", "info", 1);
    setenv("LAGFX_RUN_ID", "g7-20261130_a.b-1/../x", 1);
    LAGFX_WARN("hello");
    FILE *f = fopen(path, "r"); assert(f);
    char l1[256] = "", l2[256] = "";
    assert(fgets(l1, sizeof l1, f) && fgets(l2, sizeof l2, f));
    fclose(f); unlink(path);
    assert(!strcmp(l1, "g7-run-id: g7-20261130_a.b-1..x\n"));
    assert(!strncmp(l2, "LAGFX [INIT ]", 13));
    printf("run-id-log-unit OK\n");
    return 0;
}
