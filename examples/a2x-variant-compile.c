/* SPDX-License-Identifier: MIT */
/*
 * a2x-variant-compile — compile-only probe of the A2Xghfc fragment shader and its prepared variants (lagfx_a2x_variant_probe, src/vulkan/a2x_variant_probe.c).
 *
 *   a2x-variant-compile <variants_dir> [--prefix <p>] [--no-control] [--tsv <file>] [--require-all-built] [--isolate] [--timeout-ms n] [--journal f --key k] [--no-validate]
 *
 * <variants_dir> holds one sub-folder per module (state, vs.spv, fs.spv), e.g. the extracted tests/fixtures/a2xghfc-variants/variants.tar.xz with the PSO `state` of the failure bundle
 * copied in (the conditions come from each folder's own `state`; nothing is invented here). It builds one graphics pipeline per folder on the Vulkan device of this process (set
 * VK_ICD_FILENAMES / the Turnip loader as for any Vulkan program to choose the driver), prints the report and writes the tab-separated `a2x-probe-row:` lines to --tsv.
 * --isolate: every row in a forked child with its own Vulkan instance and a wall-clock timeout (a hang -> TIMEOUT, a crash -> CRASH(signal); the probe goes on). --journal/--key: progress file, a rerun resumes.
 * COND_* folders in <variants_dir> are PSO conditions (real failure bundles); every module is built under each, with that bundle's own state.
 * SCOPE: compile only. No draw, no output comparison: BUILT is not arithmetic correctness.
 *
 * Exit status: 0 = the probe ran and the negative control failed as it must (or --no-control); 1 = harness invalid (the control BUILT, or it did not run without --no-control);
 *              2 = usage / folder unreadable; 3 = no Vulkan device; 4 = --require-all-built and at least one module did not build.
 * A variant that fails to build is DATA, not an error: exit 0.
 */
#include "libapplegfx-vulkan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SPIR-V validation per row (recorded separately from pipeline creation): `spirv-val --target-env vulkan1.2` when it is installed, else 0 = not run. */
static int g_val_avail = -1;
static int validate_spv(const char *path, char *msg, size_t cap, void *user) {
    (void)user;
    if (g_val_avail < 0) g_val_avail = system("command -v spirv-val >/dev/null 2>&1") == 0;
    if (!g_val_avail || strchr(path, '\'')) return 0;
    char cmd[1600];
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.2 '%s' >/dev/null 2>&1", path);
    int rc = system(cmd);
    if (rc == 0) return 1;
    snprintf(msg, cap, "spirv-val --target-env vulkan1.2 failed (status %d)", rc);
    return 2;
}

int main(int argc, char **argv) {
    const char *dir = NULL, *tsv = NULL;
    lagfx_a2x_probe_opts_t o = { .struct_size = sizeof o };
    int require_all = 0, no_val = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--prefix") && i + 1 < argc) o.prefix = argv[++i];
        else if (!strcmp(argv[i], "--no-control")) o.flags |= LAGFX_A2X_PROBE_NO_CONTROL;
        else if (!strcmp(argv[i], "--tsv") && i + 1 < argc) tsv = argv[++i];
        else if (!strcmp(argv[i], "--require-all-built")) require_all = 1;
        else if (!strcmp(argv[i], "--isolate")) o.flags |= LAGFX_A2X_PROBE_ISOLATE;
        else if (!strcmp(argv[i], "--timeout-ms") && i + 1 < argc) o.timeout_ms = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--journal") && i + 1 < argc) o.journal = argv[++i];
        else if (!strcmp(argv[i], "--key") && i + 1 < argc) o.journal_key = argv[++i];
        else if (!strcmp(argv[i], "--no-validate")) no_val = 1;
        else if (argv[i][0] != '-' && !dir) dir = argv[i];
        else { fprintf(stderr, "usage: %s <variants_dir> [--prefix <p>] [--no-control] [--tsv <file>] [--require-all-built] [--isolate] [--timeout-ms n] [--journal f --key k] [--no-validate]\n", argv[0]); return 2; }
    }
    if (!dir) { fprintf(stderr, "usage: %s <variants_dir> [--prefix <p>] [--no-control] [--tsv <file>] [--require-all-built] [--isolate] [--timeout-ms n] [--journal f --key k] [--no-validate]\n", argv[0]); return 2; }
    if (!no_val) o.validate = validate_spv;
    lagfx_a2x_probe_result_t *r = calloc(1, sizeof *r);
    char *rep = NULL;
    if (!r) return 2;
    lagfx_status_t st = lagfx_a2x_variant_probe(dir, &o, r, &rep);
    if (rep) {
        fputs(rep, stdout);
        if (tsv) {
            FILE *f = fopen(tsv, "w");
            if (!f) { fprintf(stderr, "cannot write %s\n", tsv); return 2; }
            for (const char *q = rep; *q;) {
                const char *e = strchr(q, '\n');
                size_t n = e ? (size_t)(e - q) : strlen(q);
                if (n > 15 && !strncmp(q, "a2x-probe-row:\t", 15)) fprintf(f, "%.*s\n", (int)(n - 15), q + 15);
                q += n + (e ? 1 : 0);
            }
            fclose(f);
        }
    }
    lagfx_a2x_variant_probe_free_report(rep);
    int rc = 0;
    if (st == LAGFX_ERR_VULKAN_INIT) rc = 3;
    else if (st != LAGFX_OK) rc = 2;
    else if (!(o.flags & LAGFX_A2X_PROBE_NO_CONTROL) && (!r->control_ran || !r->control_failed)) { fprintf(stderr, "HARNESS INVALID: the negative control %s\n", r->control_ran ? "BUILT (a corrupted module must fail)" : "did not run"); rc = 1; }
    else if (require_all && r->n_failed) rc = 4;
    free(r);
    return rc;
}
