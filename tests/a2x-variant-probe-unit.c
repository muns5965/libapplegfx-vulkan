/*
 * libapplegfx-vulkan — A2Xghfc variant COMPILE probe (lagfx_a2x_variant_probe, examples/a2x-variant-compile) on lavapipe
 * tests/a2x-variant-probe-unit.c
 *
 * SPDX-License-Identifier: MIT
 *
 * SCOPE: host (Mesa lavapipe / whatever Vulkan device the host has), compile-only. This is NOT a device result and says nothing about Adreno: the point is that the
 * probe path itself works and can fail. Expected values come from outside the code under test: the fixture (15 module folders, the original's FNV hash from the capturing
 * bundle's state, the PSO conditions from the failure bundle's `state`), and the Vulkan rule that a pipeline whose module has no entry point cannot be built.
 *
 * Cases (all counted, see the final line):
 *   1  fixture: variants.tar.xz extracted (15 module folders) + two COND_ bundles = the two real failing PSO conditions (RT 44/97 of bundle 4b95, RT 97/97 of bundle 0ef5), each with its own state
 *   2  isolated probe (child per row) over all modules x both conditions: 30 BUILT rows + the control = 31; row ids carry the condition; every row line has that condition's colour formats; per-row
 *      VkResult / times / RSS; the original (c2ebe44761ab1eb9) is one row per condition; device identity incl. supported-vs-enabled narrow-type features; SPIR-V validation recorded separately
 *   3  negative control row present, FAILED at the driver call (stage 2), reported as the control
 *   4  broken module folder reported FAILED (stage 2); the control is then not derived from it
 *   5  prefix / NO_CONTROL options, duplicate folder SKIPPED, missing folder status
 *   6  isolation: a fake builder that HANGS in one row -> TIMEOUT, one that CRASHES -> CRASH(11); the other rows still BUILT, the probe finishes
 *   7  in-process mode: START marker is on disk before the driver call; a crash in a child process is journaled (END stage=6), a rerun resumes (rows done earlier are not repeated); a hang is ended by
 *      the watchdog (END stage=5, process ends); START without END -> INTERRUPTED and not repeated; a journal of another key is discarded
 *   8  validator verdict INVALID is recorded on the row separately from the build result (BUILT stays BUILT)
 *   9  the example binary: exit 0, TSV; unknown prefix -> exit 2
 *   10 environment hook in child processes: unset / 0 / yes = inert; 1 = probe runs, init continues; only = probe runs, process ends; lagfx_device_new with LAGFX_ARM64_EXEC unset reaches the probe
 */
#include "libapplegfx-vulkan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LAGFX_HAVE_VULKAN
int main(void) { return 77; }
#else
#include <dirent.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "vulkan/instance.h"
#include "vulkan/a2x_variant_probe.h"

static int g_total = 0, g_fail = 0;
#define CHECK(cond, ...) do { g_total++; if (!(cond)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)sz + 1);
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[sz] = 0; if (n) *n = (size_t)sz; }
    return b;
}
static int spit(const char *path, const void *d, size_t n) { FILE *f = fopen(path, "wb"); if (!f) return -1; size_t w = fwrite(d, 1, n, f); fclose(f); return w == n ? 0 : -1; }
static int count_sub(const char *hay, const char *needle) { int c = 0; if (!hay) return 0; for (const char *p = hay; (p = strstr(p, needle)); p += strlen(needle)) c++; return c; }
static const lagfx_a2x_probe_row_t *find_row(const lagfx_a2x_probe_result_t *r, const char *id) { for (uint32_t i = 0; i < r->n_rows; i++) if (!strcmp(r->rows[i].id, id)) return &r->rows[i]; return NULL; }

/* the module cut before its OpEntryPoint (independent re-implementation of "no entry point": a valid prefix of whole instructions) */
static size_t cut_before_entry(const uint32_t *w, size_t bytes) {
    size_t n = bytes / 4, i = 5;
    while (i < n) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff; if (!wc) return 0; if (op == 15) return i * 4; i += wc; }
    return 0;
}

/* ---- fake builders (installed in lagfx_a2x_probe_test_before_build: run right before the driver call, in the process that makes it) ---- */
static const char *g_hang_id, *g_crash_id, *g_journal_check;
static int g_start_seen;
static void fake_builder(const char *id) {
    if (g_journal_check) {   /* the START marker of THIS row must already be on disk, with no END for it */
        char *j = slurp(g_journal_check, NULL);
        char start[160], end[160];
        snprintf(start, sizeof start, "START\t%s\n", id), snprintf(end, sizeof end, "END\t%s\t", id);
        if (j && strstr(j, start) && !strstr(j, end)) g_start_seen++;
        free(j);
    }
    if (g_hang_id && !strcmp(id, g_hang_id)) for (;;) sleep(1);
    if (g_crash_id && !strcmp(id, g_crash_id)) raise(SIGSEGV);
}
static int validator_stub(const char *path, char *msg, size_t cap, void *user) {
    (void)user;
    if (strstr(path, "V03_ssa4")) { snprintf(msg, cap, "stub verdict"); return 2; }
    return 1;
}

/* ---- child modes ---- */
static int child_init(void) {
    lagfx_device_descriptor_t dd;
    memset(&dd, 0, sizeof dd);
    struct lagfx_vk_state *vk = NULL;
    lagfx_status_t st = lagfx_vk_init(&vk, &dd);
    printf("AFTER_INIT status=%d\n", (int)st);
    fflush(stdout);
    if (vk) lagfx_vk_shutdown(vk);
    return 0;
}
static bool dn_rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; (void)g; (void)l; (void)d; return false; }
static bool dn_wr(void *o, uint64_t g, uint64_t l, const void *s) { (void)o; (void)g; (void)l; (void)s; return false; }
static void dn_irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *dn_ct(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void dn_dt(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool dn_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool dn_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static int child_devnew(void) {   /* the way a runner creates the device, with LAGFX_ARM64_EXEC (GPU execution) unset */
    lagfx_device_descriptor_t d;
    memset(&d, 0, sizeof d);
    d.shell.opaque = (void *)0xfeedu;
    d.shell.create_task = dn_ct; d.shell.destroy_task = dn_dt; d.shell.map_memory = dn_map; d.shell.unmap_memory = dn_unmap;
    d.shell.read_memory = dn_rd; d.shell.write_memory = dn_wr; d.shell.raise_interrupt = dn_irq;
    d.thread_count = 2;
    char *err = NULL;
    lagfx_device_t *dev = lagfx_device_new(&d, &err);
    printf("AFTER_DEVICE_NEW dev=%d\n", dev != NULL);
    fflush(stdout);
    return 0;
}
/* --child-probe <dir> <journal> <key> <prefix> <crash_id|-> <hang_id|-> <timeout_ms> : in-process probe (no isolation) with a journal, as the Henge runner would run it */
static int child_probe(char **a) {
    lagfx_a2x_probe_opts_t o = { .struct_size = sizeof o, .prefix = a[3], .journal = a[1], .journal_key = a[2], .timeout_ms = (uint32_t)strtoul(a[6], NULL, 10), .flags = LAGFX_A2X_PROBE_NO_CONTROL };
    if (strcmp(a[4], "-")) g_crash_id = a[4];
    if (strcmp(a[5], "-")) g_hang_id = a[5];
    lagfx_a2x_probe_test_before_build = fake_builder;
    lagfx_a2x_probe_result_t *r = calloc(1, sizeof *r);
    char *rep = NULL;
    lagfx_status_t st = lagfx_a2x_variant_probe(a[0], &o, r, &rep);
    printf("CHILD_DONE st=%d rows=%u built=%u failed=%u resumed=%u crash=%u timeout=%u interrupted=%u\n", (int)st, r->n_rows, r->n_built, r->n_failed, r->n_resumed, r->n_crash, r->n_timeout, r->n_interrupted);
    for (uint32_t i = 0; i < r->n_rows; i++) printf("ROW %s stage=%d sig=%d resumed=%u\n", r->rows[i].id, r->rows[i].stage, r->rows[i].signal_no, r->rows[i].resumed);
    fflush(stdout);
    return 0;
}

static int run_child(const char *self, const char *envs, const char *args, const char *logf, const char *outf) {
    char cmd[3600];
    snprintf(cmd, sizeof cmd, "env -u LAGFX_A2X_VARIANT_PROBE -u LAGFX_A2X_VARIANT_PROBE_DIR -u LAGFX_A2X_VARIANT_PROBE_PREFIX -u LAGFX_ARM64_EXEC LAGFX_LOG_FILE=%s %s %s %s > %s 2>&1", logf, envs, self, args, outf);
    int rc = system(cmd);
    return rc == -1 ? -1 : (WIFEXITED(rc) ? WEXITSTATUS(rc) : 128 + (WIFSIGNALED(rc) ? WTERMSIG(rc) : 0));
}

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "--child-init")) return child_init();
    if (argc >= 2 && !strcmp(argv[1], "--child-devnew")) return child_devnew();
    if (argc >= 9 && !strcmp(argv[1], "--child-probe")) return child_probe(argv + 2);
    const char *fixture = argc >= 2 ? argv[1] : SRCDIR "/tests/fixtures/a2xghfc-variants";
    const char *cli = argc >= 3 ? argv[2] : NULL;
    char tmpl[] = "/tmp/a2x-probe-unit-XXXXXX";
    char *tmp = mkdtemp(tmpl);
    if (!tmp) { printf("FAIL mkdtemp\n"); return 1; }
    char cmd[3600], path[1500], vdir[1200], logf[1200], outf[1300];
    snprintf(logf, sizeof logf, "%s/lagfx.log", tmp);
    snprintf(outf, sizeof outf, "%s/child.out", tmp);
    setenv("LAGFX_LOG_FILE", logf, 1);
    unsetenv("LAGFX_A2X_VARIANT_PROBE");
    unsetenv("LAGFX_PIPELINE_CACHE");
    const bool have_val = system("command -v spirv-val >/dev/null 2>&1") == 0;

    /* ---- 1 fixture: modules + two COND_ bundles (real failing PSO conditions, each with its own state) ---- */
    snprintf(cmd, sizeof cmd, "tar -xJf %s/variants.tar.xz -C %s", fixture, tmp);
    CHECK(system(cmd) == 0, "tar extraction of the fixture failed");
    snprintf(vdir, sizeof vdir, "%s/variants", tmp);
    static const char *const cname[2] = { "COND_RT44_97", "COND_RT97_97" }, *const cfile[2] = { "probe-state-system-failure.txt", "probe-state-system-failure-rt97.txt" };
    static const char *const cfmt[2] = { "desc.color_formats 44 97 0 0", "desc.color_formats 97 97 0 0" };
    for (int i = 0; i < 2; i++) {
        size_t sn = 0;
        snprintf(path, sizeof path, "%s/%s", fixture, cfile[i]);
        char *st = slurp(path, &sn);
        CHECK(st && strstr(st, cfmt[i]) && strstr(st, "\nresult -13\n") && strstr(st, "\ndesc.raster_order_access 1\n") && strstr(st, "\ndesc.blend_enable 0\n") && strstr(st, "\ndesc.raster_samples 1\n"), "%s is not the expected -13 failure state", cfile[i]);
        snprintf(path, sizeof path, "%s/%s", vdir, cname[i]);
        mkdir(path, 0700);
        snprintf(path, sizeof path, "%s/%s/state", vdir, cname[i]);
        CHECK(st && spit(path, st, sn) == 0, "write cond state");
        snprintf(cmd, sizeof cmd, "cp %s/V00_original/vs.spv %s/V00_original/fs.spv %s/%s/", vdir, vdir, vdir, cname[i]);
        CHECK(system(cmd) == 0, "cond bundle files");
        free(st);
    }
    int nfold = 0;
    DIR *dp = opendir(vdir);
    for (struct dirent *e; dp && (e = readdir(dp));) if (e->d_name[0] == 'V') nfold++;
    if (dp) closedir(dp);
    CHECK(nfold == 15, "expected 15 module folders in the fixture, found %d", nfold);

    /* ---- 2 + 3 isolated probe over modules x conditions ---- */
    lagfx_a2x_probe_opts_t o = { .struct_size = sizeof o, .flags = LAGFX_A2X_PROBE_ISOLATE, .validate = validator_stub };
    lagfx_a2x_probe_result_t *r = calloc(1, sizeof *r);
    char *rep = NULL;
    o.validate = NULL;
    lagfx_status_t st = lagfx_a2x_variant_probe(vdir, &o, r, &rep);
    if (st == LAGFX_ERR_VULKAN_INIT) { printf("SKIP: no Vulkan device on this host\n"); return 77; }
    CHECK(st == LAGFX_OK, "probe status %d", (int)st);
    CHECK(r->n_rows == 31 && r->n_built == 30 && r->n_failed == 0 && r->n_skipped == 0 && r->n_timeout == 0 && r->n_crash == 0, "rows=%u built=%u failed=%u skipped=%u (want 31/30/0/0)", r->n_rows, r->n_built, r->n_failed, r->n_skipped);
    CHECK(r->device_name[0] && r->driver_name[0] && r->vendor_id, "device identity not filled");
    int saw_orig[2] = { 0, 0 }, ctl_rows = 0, n44 = 0, n97 = 0;
    for (uint32_t i = 0; i < r->n_rows; i++) {
        const lagfx_a2x_probe_row_t *w = &r->rows[i];
        if (w->is_control) {
            ctl_rows++;
            CHECK(!strcmp(w->id, "NEGCTRL_truncated_no_entrypoint") && w->stage == 2 && w->vk_result != 0 && w->vk_result != INT32_MIN && w->module_result == 0, "control row: id=%s stage=%d vk=%d module=%d", w->id, w->stage, w->vk_result, w->module_result);
            continue;
        }
        const bool c44 = strstr(w->id, "@RT44_97") != NULL, c97 = strstr(w->id, "@RT97_97") != NULL;
        CHECK(c44 != c97, "%s: the row id must carry exactly one PSO condition", w->id);
        n44 += c44, n97 += c97;
        CHECK(w->color_formats[0] == (c44 ? 44 : 97) && w->color_formats[1] == 97 && w->n_color == 2 && w->raster_order == 1 && w->samples == 1, "%s: condition fields %d,%d n=%u ro=%u s=%u", w->id, w->color_formats[0], w->color_formats[1], w->n_color, w->raster_order, w->samples);
        CHECK(w->stage == 0 && w->vk_result == 0 && w->module_result == 0, "%s: stage=%d vk=%d module=%d", w->id, w->stage, w->vk_result, w->module_result);
        CHECK(w->vk_us > 0 && w->total_us >= w->vk_us, "%s: vk_us=%lld total_us=%lld", w->id, (long long)w->vk_us, (long long)w->total_us);
        CHECK(w->rss_before_kb > 0 && w->rss_peak_delta_kb >= 0, "%s: rss before=%lld delta=%lld", w->id, (long long)w->rss_before_kb, (long long)w->rss_peak_delta_kb);
        CHECK(w->caps_missing == 0 && w->fs_bytes > 0 && w->cache_used == 0 && w->val_status == 0, "%s: caps_missing=0x%x bytes=%u cache=%u val=%d", w->id, w->caps_missing, w->fs_bytes, w->cache_used, w->val_status);
        if (w->fs_hash == 0xc2ebe44761ab1eb9ull && w->fs_bytes == 276936u) saw_orig[c97]++;
    }
    CHECK(n44 == 15 && n97 == 15, "rows per condition: %d / %d (want 15 / 15)", n44, n97);
    CHECK(ctl_rows == 1 && r->control_ran == 1 && r->control_failed == 1, "control rows=%d ran=%u failed=%u", ctl_rows, r->control_ran, r->control_failed);
    CHECK(saw_orig[0] == 1 && saw_orig[1] == 1, "the original module (c2ebe44761ab1eb9) must be one row per condition, got %d / %d", saw_orig[0], saw_orig[1]);
    CHECK(rep && count_sub(rep, "a2x-probe-row:\t") == 31 && count_sub(rep, "color_formats=44,97,0,0") == 15 + 1 && count_sub(rep, "color_formats=97,97,0,0") == 15 && count_sub(rep, "a2x-probe-start: ") == 31, "report rows / conditions / start markers");
    CHECK(rep && strstr(rep, "control_failed_as_expected=1") && strstr(rep, "BUILT is not arithmetic correctness") && strstr(rep, "never applied to rendering") && count_sub(rep, "\tBUILT\t") == 30 && count_sub(rep, "\tFAILED\t") == 1, "summary / labels");
    CHECK(rep && strstr(rep, "narrow-type features SUPPORTED by the physical device: shaderInt8=") && strstr(rep, "narrow-type features ENABLED in vkCreateDevice:") && strstr(rep, "SUPPORTED-BUT-NOT-ENABLED: (none)"), "identity row: supported vs enabled bits (lavapipe enables everything it supports)");
    lagfx_a2x_variant_probe_free_report(rep);
    free(r);

    /* ---- 4 broken module folder (own state as the condition) ---- */
    char bad[1300], good[1300];
    snprintf(bad, sizeof bad, "%s/probe2", tmp);
    snprintf(path, sizeof path, "mkdir -p %s/BAD_nomain && cp %s/V00_original/state %s/V00_original/vs.spv %s/BAD_nomain/", bad, vdir, vdir, bad);
    CHECK(system(path) == 0, "mkdir BAD");
    size_t fn = 0;
    snprintf(good, sizeof good, "%s/V00_original/fs.spv", vdir);
    char *fs = slurp(good, &fn);
    size_t cut = fs ? cut_before_entry((const uint32_t *)fs, fn) : 0;
    CHECK(cut > 20 && cut < fn, "cannot find OpEntryPoint in the original (cut=%zu)", cut);
    snprintf(path, sizeof path, "%s/BAD_nomain/fs.spv", bad);
    CHECK(spit(path, fs, cut) == 0, "write bad fs");
    r = calloc(1, sizeof *r);
    memset(&o, 0, sizeof o); o.struct_size = sizeof o;
    st = lagfx_a2x_variant_probe(bad, &o, r, &rep);
    CHECK(st == LAGFX_OK && r->n_rows == 1 && r->n_built == 0 && r->n_failed == 1 && r->control_ran == 0 && r->rows[0].stage == 2 && r->rows[0].vk_result != 0 && r->rows[0].vk_result != INT32_MIN && !r->rows[0].is_control && !strcmp(r->rows[0].id, "BAD_nomain@RT97_97"),
          "broken folder: st=%d rows=%u built=%u failed=%u stage=%d vk=%d id=%s", (int)st, r->n_rows, r->n_built, r->n_failed, r->rows[0].stage, r->rows[0].vk_result, r->rows[0].id);
    CHECK(rep && count_sub(rep, "\tFAILED\t") == 1 && strstr(rep, "negative control NOT run (the first module has no OpEntryPoint"), "a failed row must be labelled FAILED; the control is not derived from a module without entry point");
    lagfx_a2x_variant_probe_free_report(rep);
    free(r);

    /* ---- 5 options + duplicate ---- */
    o.prefix = "V06_";
    r = calloc(1, sizeof *r);
    st = lagfx_a2x_variant_probe(vdir, &o, r, &rep);
    CHECK(st == LAGFX_OK && r->n_rows == 3 && r->n_built == 2 && !strcmp(r->rows[0].id, "V06_compactids@RT44_97") && !strcmp(r->rows[1].id, "V06_compactids@RT97_97") && r->control_failed == 1, "prefix run: rows=%u built=%u", r->n_rows, r->n_built);
    lagfx_a2x_variant_probe_free_report(rep);
    o.flags = LAGFX_A2X_PROBE_NO_CONTROL;
    st = lagfx_a2x_variant_probe(vdir, &o, r, &rep);
    CHECK(st == LAGFX_OK && r->n_rows == 2 && r->control_ran == 0 && rep && strstr(rep, "negative control NOT run"), "no-control run: rows=%u ran=%u", r->n_rows, r->control_ran);
    lagfx_a2x_variant_probe_free_report(rep);
    snprintf(path, sizeof path, "mkdir -p %s/dup && cp -r %s/V00_original %s/dup/A_orig && cp -r %s/V00_original %s/dup/B_orig", tmp, vdir, tmp, vdir, tmp);
    CHECK(system(path) == 0, "mkdir dup");
    snprintf(path, sizeof path, "%s/dup", tmp);
    o.prefix = NULL;
    st = lagfx_a2x_variant_probe(path, &o, r, &rep);
    CHECK(st == LAGFX_OK && r->n_rows == 2 && r->n_built == 1 && r->n_skipped == 1 && r->rows[1].skipped && rep && strstr(rep, "SKIPPED\tdup_of=A_orig@"), "duplicate: rows=%u built=%u skipped=%u", r->n_rows, r->n_built, r->n_skipped);
    lagfx_a2x_variant_probe_free_report(rep);
    st = lagfx_a2x_variant_probe("/nonexistent-a2x-dir", NULL, r, &rep);
    CHECK(st == LAGFX_ERR_NOT_FOUND, "missing folder status %d", (int)st);
    lagfx_a2x_variant_probe_free_report(rep);
    free(r);
    free(fs);

    /* ---- 6 isolation: a fake builder hangs / crashes, the probe goes on ---- */
    lagfx_a2x_probe_test_before_build = fake_builder;
    memset(&o, 0, sizeof o); o.struct_size = sizeof o; o.flags = LAGFX_A2X_PROBE_ISOLATE; o.prefix = "V03_"; o.timeout_ms = 8000;
    g_hang_id = "V03_ssa4@RT97_97";
    r = calloc(1, sizeof *r);
    st = lagfx_a2x_variant_probe(vdir, &o, r, &rep);
    const lagfx_a2x_probe_row_t *h = find_row(r, "V03_ssa4@RT97_97"), *hb = find_row(r, "V03_ssa4@RT44_97");
    CHECK(st == LAGFX_OK && r->n_rows == 3 && h && h->stage == 5 && hb && hb->stage == 0 && r->n_timeout == 1 && r->n_built == 1 && r->n_failed == 1 && r->control_ran == 1 && r->control_failed == 1, "hang: rows=%u timeout=%u built=%u h=%d", r->n_rows, r->n_timeout, r->n_built, h ? h->stage : -1);
    CHECK(rep && strstr(rep, "V03_ssa4@RT97_97\tTIMEOUT\t") && strstr(rep, "a2x-probe-start: V03_ssa4@RT97_97"), "hang: report says TIMEOUT and has the start marker");
    lagfx_a2x_variant_probe_free_report(rep);
    g_hang_id = NULL;
    g_crash_id = "V03_ssa4@RT44_97";
    st = lagfx_a2x_variant_probe(vdir, &o, r, &rep);
    h = find_row(r, "V03_ssa4@RT44_97"); hb = find_row(r, "V03_ssa4@RT97_97");
    CHECK(st == LAGFX_OK && r->n_rows == 3 && h && h->stage == 6 && h->signal_no == SIGSEGV && hb && hb->stage == 0 && r->n_crash == 1 && r->n_built == 1 && r->control_failed == 1, "crash: rows=%u crash=%u h=%d sig=%d", r->n_rows, r->n_crash, h ? h->stage : -1, h ? h->signal_no : -1);
    CHECK(rep && strstr(rep, "V03_ssa4@RT44_97\tCRASH(signal=11)\t"), "crash: report says CRASH(signal=11)");
    lagfx_a2x_variant_probe_free_report(rep);
    g_crash_id = NULL;

    /* ---- 8 validator verdict is separate from the build result ---- */
    o.timeout_ms = 0; o.validate = validator_stub; o.flags = LAGFX_A2X_PROBE_NO_CONTROL;
    st = lagfx_a2x_variant_probe(vdir, &o, r, &rep);
    h = find_row(r, "V03_ssa4@RT44_97"); hb = find_row(r, "V03_ssa4@RT97_97");
    CHECK(st == LAGFX_OK && h && hb && h->val_status == 2 && hb->val_status == 2 && h->stage == 0 && hb->stage == 0 && r->n_val_invalid == 2 && r->n_built == 2 && rep && strstr(rep, "spirv_validation=INVALID") && strstr(rep, "spirv-validation INVALID for V03_ssa4@RT44_97: stub verdict"),
          "validator: INVALID recorded, rows still BUILT");
    lagfx_a2x_variant_probe_free_report(rep);
    if (have_val) {   /* the real validator on the real modules: recorded per row, all valid (host spirv-val, vulkan1.2) */
        snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.2 %s/V03_ssa4/fs.spv >/dev/null 2>&1", vdir);
        CHECK(system(cmd) == 0, "spirv-val on V03_ssa4 (manifest says vulkan1.2=OK)");
    } else printf("note: spirv-val not installed: the real-validator check was not executed\n");

    /* ---- 7 in-process: START before the call, journal, crash / hang / interrupted / key ---- */
    char jf[1300];
    snprintf(jf, sizeof jf, "%s/journal.txt", tmp);
    memset(&o, 0, sizeof o); o.struct_size = sizeof o; o.prefix = "V03_"; o.flags = LAGFX_A2X_PROBE_NO_CONTROL; o.journal = jf; o.journal_key = "k1";
    g_journal_check = jf; g_start_seen = 0;
    st = lagfx_a2x_variant_probe(vdir, &o, r, &rep);
    CHECK(st == LAGFX_OK && r->n_built == 2 && g_start_seen == 2, "in-process: rows built=%u, START seen before the driver call in %d of 2 rows", r->n_built, g_start_seen);
    lagfx_a2x_variant_probe_free_report(rep);
    g_journal_check = NULL;
    { char *j = slurp(jf, NULL);
      CHECK(j && !strncmp(j, "KEY\tk1\n", 7) && count_sub(j, "START\t") == 2 && count_sub(j, "END\t") == 2 && strstr(j, "\nDONE\n"), "journal content (ends with DONE)");
      free(j); }
    st = lagfx_a2x_variant_probe(vdir, &o, r, &rep);   /* same key, but the journal ends with DONE: a finished run is not resumed, the new run measures again */
    CHECK(st == LAGFX_OK && r->n_rows == 2 && r->n_resumed == 0 && r->n_built == 2 && rep && count_sub(rep, "a2x-probe-start: ") == 2, "a finished journal starts a new run: rows=%u resumed=%u starts=%d", r->n_rows, r->n_resumed, count_sub(rep, "a2x-probe-start: "));
    lagfx_a2x_variant_probe_free_report(rep);
    o.journal_key = "k2";   /* another driver / run: the journal is discarded */
    st = lagfx_a2x_variant_probe(vdir, &o, r, &rep);
    CHECK(st == LAGFX_OK && r->n_resumed == 0 && r->n_built == 2, "another key discards the journal: resumed=%u built=%u", r->n_resumed, r->n_built);
    lagfx_a2x_variant_probe_free_report(rep);
    unlink(jf);
    /* a process that crashes inside the driver call (SIGSEGV), then the rerun */
    char args[2000];
    snprintf(args, sizeof args, "--child-probe %s %s kc V03_ V03_ssa4@RT97_97 - 120000", vdir, jf);
    int rc = run_child(argv[0], "", args, logf, outf);
    char *j = slurp(jf, NULL);
    CHECK(rc == 128 + SIGSEGV && j && strstr(j, "START\tV03_ssa4@RT97_97\n") && strstr(j, "END\tV03_ssa4@RT97_97\tstage=6") && strstr(j, "sig=11\n") && strstr(j, "END\tV03_ssa4@RT44_97\tstage=0"), "crash in a child process: rc=%d journal=%s", rc, j ? j : "(none)");
    free(j);
    snprintf(args, sizeof args, "--child-probe %s %s kc V03_ - - 120000", vdir, jf);
    rc = run_child(argv[0], "", args, logf, outf);
    char *o1 = slurp(outf, NULL);
    CHECK(rc == 0 && o1 && strstr(o1, "CHILD_DONE st=0 rows=2 built=1 failed=1 resumed=2 crash=1") && strstr(o1, "ROW V03_ssa4@RT97_97 stage=6 sig=11 resumed=1"), "rerun resumes after the crash: rc=%d out=%s", rc, o1 ? o1 : "(none)");
    free(o1);
    /* a hang in-process: the watchdog journals TIMEOUT and ends the process */
    unlink(jf);
    snprintf(args, sizeof args, "--child-probe %s %s kh V03_ - V03_ssa4@RT44_97 6000", vdir, jf);
    rc = run_child(argv[0], "", args, logf, outf);
    j = slurp(jf, NULL); o1 = slurp(outf, NULL);
    CHECK(rc == 0 && j && strstr(j, "END\tV03_ssa4@RT44_97\tstage=5") && o1 && !strstr(o1, "CHILD_DONE") && strstr(o1, "TIMEOUT inside a row"), "in-process hang: watchdog journals TIMEOUT and ends the process: rc=%d", rc);
    free(j); free(o1);
    snprintf(args, sizeof args, "--child-probe %s %s kh V03_ - - 120000", vdir, jf);
    rc = run_child(argv[0], "", args, logf, outf);
    o1 = slurp(outf, NULL);
    CHECK(rc == 0 && o1 && strstr(o1, "CHILD_DONE st=0 rows=2 built=1 failed=1 resumed=1 crash=0 timeout=1") && strstr(o1, "ROW V03_ssa4@RT44_97 stage=5"), "rerun after a hang continues with the next row: %s", o1 ? o1 : "(none)");
    free(o1);
    /* START without END (the process was killed from outside): INTERRUPTED, not repeated */
    { FILE *jfp = fopen(jf, "w"); fprintf(jfp, "KEY\tki\nSTART\tV03_ssa4@RT44_97\n"); fclose(jfp); }
    snprintf(args, sizeof args, "--child-probe %s %s ki V03_ - - 120000", vdir, jf);
    rc = run_child(argv[0], "", args, logf, outf);
    o1 = slurp(outf, NULL);
    CHECK(rc == 0 && o1 && strstr(o1, "ROW V03_ssa4@RT44_97 stage=7") && strstr(o1, "interrupted=1") && strstr(o1, "ROW V03_ssa4@RT97_97 stage=0"), "START without END -> INTERRUPTED, the next row is built: %s", o1 ? o1 : "(none)");
    free(o1);
    lagfx_a2x_probe_test_before_build = NULL;
    free(r);

    /* ---- 9 example binary ---- */
    if (cli) {
        char tsv[1300];
        snprintf(tsv, sizeof tsv, "%s/out.tsv", tmp);
        snprintf(cmd, sizeof cmd, "%s %s --prefix V0 --isolate --tsv %s > %s/cli.txt 2>&1", cli, vdir, tsv, tmp);
        rc = system(cmd);
        CHECK(rc == 0, "example exit %d", rc);
        size_t tn = 0;
        char *t = slurp(tsv, &tn);
        CHECK(t && count_sub(t, "\tCOMPILE-ONLY\t") == count_sub(t, "\n") && count_sub(t, "NEGCTRL_truncated_no_entrypoint\tFAILED") == 1 && count_sub(t, "\tBUILT\t") == 2 * 8 && (!have_val || count_sub(t, "spirv_validation=VALID") == 16), "TSV rows");
        free(t);
        snprintf(cmd, sizeof cmd, "%s %s --prefix NOPE_ > %s/cli2.txt 2>&1", cli, vdir, tmp);
        rc = system(cmd);
        CHECK(WIFEXITED(rc) && WEXITSTATUS(rc) == 2, "unknown prefix must exit 2, got %d", rc);
    } else printf("note: no example binary given, case 9 not executed\n");

    /* ---- 10 environment hook ---- */
    static const char *inert[] = { "", "LAGFX_A2X_VARIANT_PROBE=0", "LAGFX_A2X_VARIANT_PROBE=yes", "LAGFX_A2X_VARIANT_PROBE_DIR=/x" };
    char envs[1900];
    for (unsigned i = 0; i < 4; i++) {
        unlink(logf);
        rc = run_child(argv[0], inert[i], "--child-init", logf, outf);
        o1 = slurp(outf, NULL); char *l1 = slurp(logf, NULL);
        CHECK(rc == 0 && o1 && strstr(o1, "AFTER_INIT status=0") && (!l1 || !strstr(l1, "a2x-probe:")), "inert case '%s': rc=%d", inert[i], rc);
        free(o1), free(l1);
    }
    snprintf(envs, sizeof envs, "LAGFX_A2X_VARIANT_PROBE=1 LAGFX_A2X_VARIANT_PROBE_DIR=%s LAGFX_A2X_VARIANT_PROBE_PREFIX=V06_", vdir);
    unlink(logf);
    rc = run_child(argv[0], envs, "--child-init", logf, outf);
    o1 = slurp(outf, NULL); char *l1 = slurp(logf, NULL);
    CHECK(rc == 0 && o1 && strstr(o1, "AFTER_INIT status=0") && l1 && strstr(l1, "a2x-probe: summary COMPILE-ONLY rows=3 built=2 failed=0") && strstr(l1, "a2x-probe: finished status=0 mode=1") && strstr(l1, "g7-run-id:"), "mode 1: rc=%d", rc);
    free(o1), free(l1);
    snprintf(envs, sizeof envs, "LAGFX_A2X_VARIANT_PROBE=only LAGFX_A2X_VARIANT_PROBE_DIR=%s LAGFX_A2X_VARIANT_PROBE_PREFIX=V06_", vdir);
    unlink(logf);
    rc = run_child(argv[0], envs, "--child-init", logf, outf);
    o1 = slurp(outf, NULL), l1 = slurp(logf, NULL);
    CHECK(rc == 0 && o1 && !strstr(o1, "AFTER_INIT") && l1 && strstr(l1, "a2x-probe: summary COMPILE-ONLY rows=3 built=2") && strstr(l1, "mode=only"), "mode only: rc=%d out=%s", rc, o1 ? o1 : "(none)");
    free(o1), free(l1);
    unlink(logf);   /* the runner's way in: lagfx_device_new with GPU execution (LAGFX_ARM64_EXEC) unset still initialises Vulkan, so the probe runs */
    rc = run_child(argv[0], envs, "--child-devnew", logf, outf);
    o1 = slurp(outf, NULL), l1 = slurp(logf, NULL);
    CHECK(rc == 0 && o1 && !strstr(o1, "AFTER_DEVICE_NEW") && l1 && strstr(l1, "a2x-probe: summary COMPILE-ONLY rows=3 built=2"), "lagfx_device_new without LAGFX_ARM64_EXEC reaches the probe: rc=%d out=%s", rc, o1 ? o1 : "(none)");
    free(o1), free(l1);
    unlink(logf);
    rc = run_child(argv[0], "LAGFX_A2X_VARIANT_PROBE=1", "--child-init", logf, outf);
    o1 = slurp(outf, NULL), l1 = slurp(logf, NULL);
    CHECK(rc == 0 && o1 && strstr(o1, "AFTER_INIT") && l1 && strstr(l1, "LAGFX_A2X_VARIANT_PROBE_DIR is not") && !strstr(l1, "a2x-probe: summary"), "mode 1 without folder: rc=%d", rc);
    free(o1), free(l1);

    snprintf(cmd, sizeof cmd, "rm -rf %s", tmp);
    if (!g_fail && system(cmd)) printf("note: could not remove %s\n", tmp);
    printf("a2x-variant-probe-unit: %d checks executed, %d failed (host Vulkan device, COMPILE-ONLY; not a device result)\n", g_total, g_fail);
    if (g_fail) printf("scratch kept: %s\n", tmp);
    return g_fail ? 1 : 0;
}
#endif
