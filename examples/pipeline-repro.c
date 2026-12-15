/* Rebuilds a failed pipeline from a failure bundle (pipefail_<hash>/, written when LAGFX_PIPEFAIL_BUNDLE_DIR / the arm64 dump dir is set) on this machine's Vulkan device and
 * prints the report. usage: pipeline-repro <bundle dir> [--matrix] [--m13] [--list-capture-draws [--capture <dir>]] [--draw [--capture <replay capture dir> [--capture-draw n]] [--draw-timeout ms]] [--reduce [--no-isolate] [--only id,id] [--from id] [--list-rows] [--timeout ms] [--resume <journal file>]]. --matrix adds the DIAGNOSTIC variant matrix; --m13 the -13 matrix (rows M0..M10, LAGFX_PIPELINE_MATRIX_DIR=<dir> for M8). Exit: 0 = the recorded failure reproduced, 1 = it did not
 * (builds, or fails differently), 2 = usage / bundle / Vulkan error. --expect <file> (see examples/repro-judge.h) replaces that with an automatic verdict: prints `REPRO-VERDICT: PASS|FAIL|ERROR: <reason>`, exit 0 PASS, 1 FAIL, 2 ERROR (a draw is run when the file asks for one); --save-image <k> <file.ppm> writes the draw's colour attachment k as a golden PPM. SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "common/lagfx_progress.h"
#include "repro-judge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <bundle dir> [--matrix] [--m13]\n", argv[0]); return 2; }
    lagfx_pipeline_repro_opts_t o = { .struct_size = sizeof o, .flags = 0 };
    int noiso = 0, list = 0;
    const char *expect_file = NULL, *save_ppm = NULL; unsigned save_k = 0;
    for (int i = 2; i < argc; i++) if (!strcmp(argv[i], "--no-isolate")) noiso = 1;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--expect") && i + 1 < argc) expect_file = argv[++i];
        else if (!strcmp(argv[i], "--save-image") && i + 2 < argc) { save_k = (unsigned)atoi(argv[i + 1]); save_ppm = argv[i + 2]; i += 2; o.flags |= LAGFX_PIPELINE_REPRO_DRAW; }
        else if (!strcmp(argv[i], "--matrix")) o.flags |= LAGFX_PIPELINE_REPRO_MATRIX;
        else if (!strcmp(argv[i], "--m13")) o.flags |= LAGFX_PIPELINE_REPRO_M13;
        else if (!strcmp(argv[i], "--vsx")) o.flags |= LAGFX_PIPELINE_REPRO_VSX;   /* the VX vertex-interface rows (env LAGFX_PIPELINE_VSX_FS / _DUMP / _ONLY / _REPEAT) */
        else if (!strcmp(argv[i], "--draw")) o.flags |= LAGFX_PIPELINE_REPRO_DRAW;
        else if (!strcmp(argv[i], "--list-capture-draws")) o.flags |= LAGFX_PIPELINE_REPRO_LIST_CAPTURE, list = 1;
        else if (!strcmp(argv[i], "--draw-timeout") && i + 1 < argc) o.draw_timeout_ms = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--capture") && i + 1 < argc) o.capture_dir = argv[++i];
        else if (!strcmp(argv[i], "--capture-draw") && i + 1 < argc) o.capture_draw_set = 1, o.capture_draw = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--reduce")) o.flags |= LAGFX_PIPELINE_REPRO_REDUCE | (noiso ? 0u : LAGFX_PIPELINE_REPRO_ISOLATE);
        else if (!strcmp(argv[i], "--no-isolate")) noiso = 1, o.flags &= ~LAGFX_PIPELINE_REPRO_ISOLATE;
        else if (!strcmp(argv[i], "--only") && i + 1 < argc) o.reduce_only = argv[++i];
        else if (!strcmp(argv[i], "--from") && i + 1 < argc) o.reduce_from = argv[++i];
        else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) o.reduce_timeout_ms = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--list-rows")) o.reduce_list_only = 1;
        else if (!strcmp(argv[i], "--resume") && i + 1 < argc) setenv("LAGFX_PIPELINE_REDUCE_RESUME", argv[++i], 1);   /* row journal: a killed --reduce run continues where it stopped (rows already evaluated are not evaluated again) */
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    char *expect_text = NULL, dumpdir[] = "/tmp/pipeline-repro-dump-XXXXXX";
    int have_dump = 0;
    if (expect_file) {
        FILE *ef = fopen(expect_file, "rb");
        if (!ef) { fprintf(stderr, "REPRO-VERDICT: ERROR: cannot read the expectation file %s\n", expect_file); return 2; }
        expect_text = calloc(1, 1u << 16);
        size_t en = expect_text ? fread(expect_text, 1, (1u << 16) - 1, ef) : 0; fclose(ef);
        if (!expect_text) return 2;
        expect_text[en] = 0;
        if (strstr(expect_text, "draw=") || strstr(expect_text, "output_changed") || strstr(expect_text, "changed_px") || strstr(expect_text, "image")) o.flags |= LAGFX_PIPELINE_REPRO_DRAW;
    }
    if ((expect_file || save_ppm) && (o.flags & LAGFX_PIPELINE_REPRO_DRAW) && mkdtemp(dumpdir)) { setenv("LAGFX_REPRO_DRAW_DUMP", dumpdir, 1); have_dump = 1; }
    lagfx_pipeline_repro_result_t r;
    char *rep = NULL;
    lprog_t pr; lprog_init(&pr, "pipeline-repro", "", -1);   /* timing and heartbeat only: the row journal of --reduce is the library's own (--resume) */
    lprog_begin(&pr, "repro of %s (flags 0x%x)", argv[1], (unsigned)o.flags);
    lagfx_status_t st = lagfx_pipeline_repro_run(argv[1], &o, &r, &rep);
    lprog_end(&pr); lprog_close(&pr);
    if (rep) fputs(rep, stdout);
    int vrc = -2;
    if (expect_file && st == LAGFX_OK) {
        char why[2000];
        int j = lagfx_repro_judge(rep ? rep : "", expect_text, have_dump ? dumpdir : NULL, why, sizeof why);
        printf("REPRO-VERDICT: %s: %s\n", j == 1 ? "PASS" : j == 0 ? "FAIL" : "ERROR", why);
        vrc = j == 1 ? 0 : j == 0 ? 1 : 2;
    }
    if (save_ppm && st == LAGFX_OK) {
        if (lagfx_repro_judge_write_ppm(have_dump ? dumpdir : NULL, save_k, save_ppm) == 0) printf("saved colour attachment %u as %s\n", save_k, save_ppm);
        else { fprintf(stderr, "could not save attachment %u (no completed draw, or a format that is not 8-bit RGBA/BGRA)\n", save_k); if (vrc == -2) vrc = 2; }
    }
    if (have_dump) { char cmd[128]; for (unsigned k = 0; k < 4; k++) { snprintf(cmd, sizeof cmd, "%s/colour%u.raw", dumpdir, k); remove(cmd); snprintf(cmd, sizeof cmd, "%s/colour%u.txt", dumpdir, k); remove(cmd); } rmdir(dumpdir); }
    free(expect_text);
    lagfx_pipeline_repro_free_report(rep);
    if (st != LAGFX_OK) { fprintf(stderr, "repro could not run: status %d\n", (int)st); return 2; }
    if (vrc != -2) return vrc;
    return list ? 0 : r.reproduced ? 0 : 1;
}
