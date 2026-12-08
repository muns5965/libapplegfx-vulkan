/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan — A2Xghfc fragment-shader variant COMPILE probe (isolated; diagnostic only)
 * src/vulkan/a2x_variant_probe.c
 *
 * What it does: for every bundle directory under a variants folder (each holds `state`, `vs.spv`, `fs.spv`: the original module and its prepared variants,
 * tests/fixtures/a2xghfc-variants) it builds ONE graphics pipeline through lagfx_pipeline_build() (the production builder: same VkGraphicsPipelineCreateInfo, dynamic
 * rendering / local read / rasterization-order / independentBlend as production) from the descriptor in THAT bundle's `state` file, and records per row: the VkResult of
 * vkCreateModule / vkCreateGraphicsPipelines, the wall time of vkCreateGraphicsPipelines alone, the peak-RSS growth during the build (sampled every ~1 ms), whether a
 * VkPipelineCache was passed, and the driver identity. Then it destroys the pipeline: it keeps nothing.
 *
 * rss_peak_delta_kb = highest resident set sampled during the build minus the resident set just before it. Memory a driver keeps from an earlier row hides growth in a later one: for a
 * clean per-row figure run one row per process (LAGFX_A2X_VARIANT_PROBE_PREFIX=<exact folder name>).
 *
 * What it does NOT do: no draw, no readback, no comparison of output. A row that says BUILT means "the driver accepted and compiled the pipeline", NOT "the shader computes
 * the same values as the original". Variants are value-preserving only by construction (see the fixture README); that is not verified here.
 *
 * Isolation: it creates its OWN VkInstance / VkDevice through lagfx_vk_init() (like lagfx_pipeline_repro_run), its own layouts and modules, and releases them all.
 * It never touches a lagfx_device_t, never applies a variant to a draw, never writes a disk image. Only entry points: lagfx_a2x_variant_probe() (explicit call, used by
 * examples/a2x-variant-compile.c) and lagfx_a2x_probe_hook() (called once at the end of lagfx_vk_init; returns at once unless LAGFX_A2X_VARIANT_PROBE is set).
 *
 * Environment (all default unset = the library behaves as before):
 *   LAGFX_A2X_VARIANT_PROBE=1|only   run the probe once per process at the first device init; "only" also ends the process (exit status 0) right after the probe
 *                                    has logged, so a run started for the probe never goes on to boot anything. Any other value: off.
 *   LAGFX_A2X_VARIANT_PROBE_DIR=<d>  the variants folder (required; unset = the probe logs why it did not run)
 *   LAGFX_A2X_VARIANT_PROBE_PREFIX=<p>  only sub-folders whose name starts with <p> (e.g. "S26a_" of the APK asset)
 *   LAGFX_A2X_VARIANT_PROBE_NOCTRL=1 skip the negative control (a copy of the first module cut before its OpEntryPoint must FAIL; a run that skips it says so)
 *   LAGFX_A2X_VARIANT_PROBE_JOURNAL=<file> / _KEY=<id>   progress journal (START before the driver call, END after; a rerun resumes after the rows already done); _KEY names the driver / run it belongs to
 *   LAGFX_A2X_VARIANT_PROBE_TIMEOUT_MS=<n> per-row limit (default 120000);  LAGFX_A2X_VARIANT_PROBE_ISOLATE=1 one forked child per row (not in a LAGFX_NO_PROCESS build)
 * PSO conditions: folders named COND_* in the variants folder are real failure bundles (state + vs.spv + fs.spv); every module is then built once under EACH of them with that bundle's own
 * state (row id <module>@RT<fmt>_<fmt>); without them the module folder's own state is the only condition.
 * Log lines (always at warn level so they are in every log): "a2x-probe: ...", one `a2x-probe-row:` tab-separated line per row, one `a2x-probe: summary` line.
 */
#include "libapplegfx-vulkan.h"
#include "a2x_variant_probe.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

void (*lagfx_a2x_probe_test_before_build)(const char *row_id);   /* test seam (NULL in production) */
static _Atomic int g_probe_once;

#ifndef LAGFX_HAVE_VULKAN
lagfx_status_t lagfx_a2x_variant_probe(const char *variants_dir, const lagfx_a2x_probe_opts_t *opts, lagfx_a2x_probe_result_t *result, char **report) {
    (void)variants_dir; (void)opts;
    if (result) memset(result, 0, sizeof *result);
    if (report) *report = strdup("lagfx_a2x_variant_probe: this build has no Vulkan\n");
    return LAGFX_ERR_NOT_FOUND;
}
void lagfx_a2x_variant_probe_free_report(char *report) { free(report); }
void lagfx_a2x_probe_hook(void) {}
#else

#include "caps.h"
#include "common/log.h"
#include "instance.h"
#include "pipeline_build.h"
#include "pipeline_bundle.h"
#include "pipeline_cache.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#ifndef LAGFX_NO_PROCESS
#include <sys/wait.h>
#endif
#ifdef __GLIBC__
#include <malloc.h>
#endif

typedef struct { char *p; size_t n, cap; } rep_t;
static void rp(rep_t *r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void rp(rep_t *r, const char *fmt, ...) {
    va_list ap;
    for (int pass = 0; pass < 2; pass++) {
        va_start(ap, fmt);
        int w = vsnprintf(r->p ? r->p + r->n : NULL, r->p ? r->cap - r->n : 0, fmt, ap);
        va_end(ap);
        if (w < 0) return;
        if (r->p && (size_t)w < r->cap - r->n) { r->n += (size_t)w; return; }
        size_t need = r->n + (size_t)w + 1u, c = r->cap ? r->cap : 4096;
        while (c < need) c *= 2;
        char *q = realloc(r->p, c);
        if (!q) return;
        r->p = q, r->cap = c;
    }
}
/* every report line also goes to the library log (warn level: always on, flushed per line) the moment it exists, so a later crash / kill keeps the earlier rows */
static void rl(rep_t *r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void rl(rep_t *r, const char *fmt, ...) {
    char line[1800];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    rp(r, "%s\n", line);
    LAGFX_WARN("%s", line);
}

/* ---- RSS sampling ---- */
static int64_t rss_kb_now(void) {
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return -1;
    long a = 0, b = 0;
    int n = fscanf(f, "%ld %ld", &a, &b);
    fclose(f);
    if (n != 2) return -1;
    return (int64_t)b * (int64_t)(sysconf(_SC_PAGESIZE) / 1024);
}
typedef struct { _Atomic int64_t peak; _Atomic int stop; } sampler_t;
static void *sampler_main(void *arg) {
    sampler_t *s = arg;
    while (!atomic_load(&s->stop)) {
        int64_t v = rss_kb_now();
        if (v > atomic_load(&s->peak)) atomic_store(&s->peak, v);
        struct timespec ts = { 0, 1000000L };
        nanosleep(&ts, NULL);
    }
    return NULL;
}
static int64_t mono_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * 1000000ll + t.tv_nsec / 1000; }
static bool is_file(const char *dir, const char *name) { char p[1200]; snprintf(p, sizeof p, "%s/%s", dir, name); return access(p, R_OK) == 0; }
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* The negative control: the module cut just before its first OpEntryPoint (a valid header + declarations prefix, whole instructions, no entry point). Every driver must refuse to
 * build a pipeline from it. (A module with a destroyed magic number was tried first and SEGFAULTED Mesa lavapipe inside vkCreateGraphicsPipelines: invalid SPIR-V is undefined behaviour
 * in the API, so it is not a safe control.) Returns the byte length to use, 0 = no OpEntryPoint found. */
static size_t control_cut_bytes(const uint32_t *w, size_t bytes) {
    size_t n = bytes / 4u, i = 5u;
    if (n < 6u || w[0] != 0x07230203u) return 0;
    while (i < n) {
        uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu;
        if (!wc || i + wc > n) return 0;
        if (op == 15u) return i * 4u;   /* OpEntryPoint */
        i += wc;
    }
    return 0;
}

/* ---- one row's measurement (runs in the probe process, or in the isolated child) ---- */
typedef struct {
    lagfx_a2x_probe_row_t row;
    int have_dev, no_device;
    char dev_name[256], drv_name[256], drv_info[256], exts[512], feats[1024], supp[400], enab[400], gap[300];
    uint32_t vendor, devid, drvver, apiver, caps_enabled;
    int32_t drv_id;
} msg_t;

static void fill_identity(msg_t *m, struct lagfx_vk_state *vk) {
    VkPhysicalDeviceDriverProperties drv = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
    VkPhysicalDeviceProperties2 p2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &drv };
    vkGetPhysicalDeviceProperties2(vk->phys_device, &p2);
    m->have_dev = 1;
    m->drv_id = (int32_t)drv.driverID;
    m->vendor = vk->phys_props.vendorID, m->devid = vk->phys_props.deviceID, m->drvver = vk->phys_props.driverVersion, m->apiver = vk->phys_props.apiVersion, m->caps_enabled = vk->caps_enabled;
    snprintf(m->dev_name, sizeof m->dev_name, "%s", vk->phys_props.deviceName);
    snprintf(m->drv_name, sizeof m->drv_name, "%s", vk->driver_name);
    snprintf(m->drv_info, sizeof m->drv_info, "%s", vk->driver_info);
    for (char *q = m->drv_info; *q; q++) if (*q == '\n' || *q == '\t') *q = ' ';
    snprintf(m->exts, sizeof m->exts, "%s", vk->dev_exts);
    snprintf(m->feats, sizeof m->feats, "%s", vk->dev_features);
    {   /* SUPPORTED by the physical device (vkGetPhysicalDeviceFeatures2) next to ENABLED in vkCreateDevice (vk->dev_features is what the create-info carried): the translator's Int8 / Int16 / 8- and 16-bit storage / Float16 / Int64 need the ENABLED bit */
        static const char *const nm[9] = { "shaderInt8", "shaderInt16", "storageBuffer8BitAccess", "uniformAndStorageBuffer8BitAccess", "storagePushConstant8", "storageBuffer16BitAccess", "uniformAndStorageBuffer16BitAccess", "storagePushConstant16", "shaderFloat16" };
        int sup[10] = { 0 }, en[10] = { 0 };
        const bool api12 = vk->phys_props.apiVersion >= VK_MAKE_API_VERSION(0, 1, 2, 0);
        if (api12) {
            VkPhysicalDeviceVulkan12Features f12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
            VkPhysicalDeviceVulkan11Features f11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &f12 };
            VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f11 };
            vkGetPhysicalDeviceFeatures2(vk->phys_device, &f2);
            sup[0] = f12.shaderInt8, sup[1] = f2.features.shaderInt16, sup[2] = f12.storageBuffer8BitAccess, sup[3] = f12.uniformAndStorageBuffer8BitAccess, sup[4] = f12.storagePushConstant8;
            sup[5] = f11.storageBuffer16BitAccess, sup[6] = f11.uniformAndStorageBuffer16BitAccess, sup[7] = f11.storagePushConstant16, sup[8] = f12.shaderFloat16, sup[9] = f2.features.shaderInt64;
        }
        char key[64];
        for (int i = 0; i < 9; i++) { snprintf(key, sizeof key, "%s=1", nm[i]); en[i] = strstr(vk->dev_features, key) != NULL; }
        en[9] = strstr(vk->dev_features, "shaderInt64=1") != NULL;
        size_t so = 0, eo = 0, go = 0;
        m->supp[0] = m->enab[0] = m->gap[0] = 0;
        for (int i = 0; i < 10; i++) {
            const char *n = i < 9 ? nm[i] : "shaderInt64";
            so += (size_t)snprintf(m->supp + so, sizeof m->supp - so, "%s%s=%s", i ? " " : "", n, api12 ? (sup[i] ? "1" : "0") : "n/a");
            eo += (size_t)snprintf(m->enab + eo, sizeof m->enab - eo, "%s%s=%d", i ? " " : "", n, en[i]);
            if (api12 && sup[i] && !en[i] && go < sizeof m->gap - 40) go += (size_t)snprintf(m->gap + go, sizeof m->gap - go, "%s ", n);
        }
    }
}

/* `m->row` is preset by the caller (id, hashes, condition). vk NULL = create (and destroy) a device of our own (the isolated child). */
static void do_build(msg_t *m, const lagfx_bundle_t *b, const uint32_t *fs, size_t fsn, struct lagfx_vk_state *vk_in) {
    lagfx_a2x_probe_row_t *row = &m->row;
    struct lagfx_vk_state *vk = vk_in;
    lagfx_pipeline_desc_t d = b->desc;
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pl = VK_NULL_HANDLE;
    VkResult r = VK_SUCCESS;
    VkDevice dev;
    if (!vk) {
        lagfx_device_descriptor_t dd;
        memset(&dd, 0, sizeof dd);
        if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { if (vk) lagfx_vk_shutdown(vk); m->no_device = 1; row->stage = 3; return; }
    }
    fill_identity(m, vk);
    dev = vk->device;
    uint32_t nf = 0;
    bool okc = lagfx_spv_required_caps_ex(fs, fsn, &nf);
    row->caps_needed = okc ? nf : 0xffffffffu;
    row->caps_missing = okc ? (nf & ~vk->caps_enabled) : 0xffffffffu;
    if (b->n_sets && b->n_dsl) {
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = b->n_dsl, .pBindings = b->dsl };
        r = vkCreateDescriptorSetLayout(dev, &dl, NULL, &dsl);
        if (r == VK_SUCCESS) {
            VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl, .pushConstantRangeCount = b->n_push, .pPushConstantRanges = b->push };
            r = vkCreatePipelineLayout(dev, &pli, NULL, &layout);
        }
    } else layout = vk->empty_layout;
    if (r != VK_SUCCESS) { row->stage = 1; row->module_result = (int32_t)r; goto done; }
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = b->vs_bytes, .pCode = (const uint32_t *)b->vs_spv };
    r = vkCreateShaderModule(dev, &ci, NULL, &vm);
    if (r == VK_SUCCESS) { ci.codeSize = fsn, ci.pCode = fs; r = vkCreateShaderModule(dev, &ci, NULL, &fm); }
    row->module_result = (int32_t)r;
    if (r != VK_SUCCESS) { row->stage = 1; goto done; }
    d.vertex_shader = vm, d.fragment_shader = fm, d.layout = layout, d.vertex_entry_point = b->vs_entry, d.fragment_entry_point = b->fs_entry;
    d.vertex_spv = (const uint32_t *)b->vs_spv, d.vertex_spv_bytes = b->vs_bytes, d.fragment_spv = fs, d.fragment_spv_bytes = fsn, d.diag = NULL;
    lagfx_vk_adopt_vtxcaps(vk, &d);
    row->cache_used = lagfx_pcache_for(dev) != VK_NULL_HANDLE;
    sampler_t smp;
    atomic_init(&smp.peak, 0);
    atomic_init(&smp.stop, 0);
    pthread_t th;
    bool have_th = pthread_create(&th, NULL, sampler_main, &smp) == 0;
#ifdef __GLIBC__
    malloc_trim(0);   /* give freed heap of earlier rows back, so the resident set at the start of this row is not inflated by them (best effort) */
#endif
    row->rss_before_kb = rss_kb_now();
    atomic_store(&smp.peak, row->rss_before_kb);
    lagfx_pipeline_bundle_suppress(1);
    lagfx_pipeline_build_quiet(1);   /* a failure here is the measurement: no bundle, no matrix / reduce diagnostics (they would build other pipelines inside this call) */
    if (lagfx_a2x_probe_test_before_build) lagfx_a2x_probe_test_before_build(row->id);   /* test seam: a fake builder that hangs / crashes right where the driver call is */
    int64_t t0 = mono_us();
    lagfx_status_t st = lagfx_pipeline_build(dev, &d, &pl);
    int64_t t1 = mono_us();
    lagfx_pipeline_build_quiet(0);
    lagfx_pipeline_bundle_suppress(0);
    int64_t vk_us = lagfx_pipeline_build_last_vk_us();
    row->rss_after_kb = rss_kb_now();
    if (have_th) { atomic_store(&smp.stop, 1); pthread_join(th, NULL); }
    int64_t pk = atomic_load(&smp.peak);
    if (row->rss_after_kb > pk) pk = row->rss_after_kb;
    row->rss_peak_delta_kb = row->rss_before_kb >= 0 && pk >= row->rss_before_kb ? pk - row->rss_before_kb : -1;
    row->total_us = t1 - t0;
    row->vk_us = vk_us;
    if (st == LAGFX_OK) { row->stage = 0; row->vk_result = 0; }
    else {
        int32_t lv = lagfx_pipeline_build_last_result();
        if (vk_us >= 0) { row->stage = 2; row->vk_result = lv; }   /* the driver call was made and returned lv */
        else { row->stage = 3; row->vk_result = INT32_MIN; }       /* failed before vkCreateGraphicsPipelines (descriptor / vertex input): NOT a driver result */
    }
done:
    if (pl) vkDestroyPipeline(dev, pl, NULL);
    if (fm) vkDestroyShaderModule(dev, fm, NULL);
    if (vm) vkDestroyShaderModule(dev, vm, NULL);
    if (layout && layout != vk->empty_layout) vkDestroyPipelineLayout(dev, layout, NULL);
    if (dsl) vkDestroyDescriptorSetLayout(dev, dsl, NULL);
    if (!vk_in) lagfx_vk_shutdown(vk);
}

/* ---- journal ---- */
#define JMAX 160
typedef struct { char id[96]; int ended; lagfx_a2x_probe_row_t row; } jent_t;
typedef struct { jent_t e[JMAX]; int n; } jstate_t;
static int g_jfd = -1;
static char g_crash_buf[600], g_to_buf[600];
static size_t g_crash_len, g_to_len;

static void j_write(const char *s, size_t n) {
    if (g_jfd < 0) return;
    while (n) { ssize_t w = write(g_jfd, s, n); if (w <= 0) break; s += w, n -= (size_t)w; }
    fsync(g_jfd);
}
static void j_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void j_line(const char *fmt, ...) {
    char b[1200];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) j_write(b, (size_t)(n < (int)sizeof b ? n : (int)sizeof b - 1));
}
static void j_end(const lagfx_a2x_probe_row_t *r) {
    j_line("END\t%s\tstage=%d\tsig=%d\tchild_exit=%d\tval=%d\tmodres=%d\tvk=%d\tvk_us=%lld\ttotal_us=%lld\trss_b=%lld\trss_a=%lld\trss_d=%lld\tcache=%u\tfs_hash=%016llx\tfs_bytes=%u\tcaps_n=%u\tcaps_m=%u\tskipped=%u\tcf=%d,%d,%d,%d\tnc=%u\tro=%u\ts=%u\n",
           r->id, r->stage, r->signal_no, r->child_exit, r->val_status, r->module_result, r->vk_result, (long long)r->vk_us, (long long)r->total_us, (long long)r->rss_before_kb, (long long)r->rss_after_kb,
           (long long)r->rss_peak_delta_kb, r->cache_used, (unsigned long long)r->fs_hash, r->fs_bytes, r->caps_needed, r->caps_missing, r->skipped, r->color_formats[0], r->color_formats[1], r->color_formats[2],
           r->color_formats[3], r->n_color, r->raster_order, r->samples);
}
static void j_parse_end(jent_t *e, char *line) {
    char *save = NULL;
    lagfx_a2x_probe_row_t *r = &e->row;
    for (char *t = strtok_r(line, "\t", &save); t; t = strtok_r(NULL, "\t", &save)) {
        char *eq = strchr(t, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = t, *v = eq + 1;
        long long x = strtoll(v, NULL, 10);
        if (!strcmp(k, "stage")) r->stage = (int32_t)x; else if (!strcmp(k, "sig")) r->signal_no = (int32_t)x; else if (!strcmp(k, "child_exit")) r->child_exit = (int32_t)x;
        else if (!strcmp(k, "val")) r->val_status = (int32_t)x; else if (!strcmp(k, "modres")) r->module_result = (int32_t)x; else if (!strcmp(k, "vk")) r->vk_result = (int32_t)x;
        else if (!strcmp(k, "vk_us")) r->vk_us = x; else if (!strcmp(k, "total_us")) r->total_us = x; else if (!strcmp(k, "rss_b")) r->rss_before_kb = x; else if (!strcmp(k, "rss_a")) r->rss_after_kb = x;
        else if (!strcmp(k, "rss_d")) r->rss_peak_delta_kb = x; else if (!strcmp(k, "cache")) r->cache_used = (uint32_t)x; else if (!strcmp(k, "fs_hash")) r->fs_hash = strtoull(v, NULL, 16);
        else if (!strcmp(k, "fs_bytes")) r->fs_bytes = (uint32_t)x; else if (!strcmp(k, "caps_n")) r->caps_needed = (uint32_t)x; else if (!strcmp(k, "caps_m")) r->caps_missing = (uint32_t)x;
        else if (!strcmp(k, "skipped")) r->skipped = (uint32_t)x; else if (!strcmp(k, "nc")) r->n_color = (uint32_t)x; else if (!strcmp(k, "ro")) r->raster_order = (uint32_t)x; else if (!strcmp(k, "s")) r->samples = (uint32_t)x;
        else if (!strcmp(k, "cf")) sscanf(v, "%d,%d,%d,%d", &r->color_formats[0], &r->color_formats[1], &r->color_formats[2], &r->color_formats[3]);
    }
}
/* Opens (creating) the journal; returns the earlier progress. A journal of another key (or without one) is emptied. */
static void j_open(const char *path, const char *key, jstate_t *js) {
    js->n = 0;
    if (!path || !path[0]) return;
    FILE *f = fopen(path, "r");
    bool keep = false;
    if (f) {
        char line[1400];
        if (fgets(line, sizeof line, f) && !strncmp(line, "KEY\t", 4)) {
            line[strcspn(line, "\r\n")] = 0;
            keep = !strcmp(line + 4, key ? key : "");
        }
        while (keep && fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!strcmp(line, "DONE")) { keep = false; break; }   /* the earlier run finished (summary written): this is a NEW run, not a resume */
            if (!strncmp(line, "START\t", 6)) {
                int i; for (i = 0; i < js->n; i++) if (!strcmp(js->e[i].id, line + 6)) break;
                if (i == js->n && js->n < JMAX) { memset(&js->e[i], 0, sizeof js->e[i]); snprintf(js->e[i].id, sizeof js->e[i].id, "%s", line + 6); js->n++; }
            } else if (!strncmp(line, "END\t", 4)) {
                char *idp = line + 4, *tab = strchr(idp, '\t');
                if (!tab) continue;
                *tab = 0;
                int i; for (i = 0; i < js->n; i++) if (!strcmp(js->e[i].id, idp)) break;
                if (i == js->n) { if (js->n >= JMAX) continue; memset(&js->e[i], 0, sizeof js->e[i]); snprintf(js->e[i].id, sizeof js->e[i].id, "%s", idp); js->n++; }
                js->e[i].ended = 1;
                js->e[i].row.module_result = INT32_MIN, js->e[i].row.vk_result = INT32_MIN;
                j_parse_end(&js->e[i], tab + 1);
            }
        }
        fclose(f);
    }
    g_jfd = open(path, O_WRONLY | O_CREAT | O_APPEND | (keep ? 0 : O_TRUNC), 0600);
    if (!keep) js->n = 0;
    if (g_jfd >= 0 && !keep) { j_line("KEY\t%s\n", key ? key : ""); }
}
static jent_t *j_find(jstate_t *js, const char *id) { for (int i = 0; i < js->n; i++) if (!strcmp(js->e[i].id, id)) return &js->e[i]; return NULL; }

/* ---- in-process protection: crash handler + watchdog (the runner cannot fork) ---- */
static struct sigaction g_old[5];
static const int g_sigs[5] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
static void crash_handler(int sig) {
    char tail[16];
    size_t n = 0;
    char dig[12]; int dn = 0; int v = sig; do { dig[dn++] = (char)('0' + v % 10); v /= 10; } while (v && dn < 10);
    while (dn) tail[n++] = dig[--dn];
    tail[n++] = '\n';
    if (g_jfd >= 0) { (void)!write(g_jfd, g_crash_buf, g_crash_len); (void)!write(g_jfd, tail, n); fsync(g_jfd); }
    static const char m[] = "a2x-probe: CRASH inside a row (journal updated); the previous handler now ends the process\n";
    (void)!write(2, m, sizeof m - 1);
    for (int i = 0; i < 5; i++) if (g_sigs[i] == sig) sigaction(sig, &g_old[i], NULL);
    kill(getpid(), sig);
}
static void handlers_on(void) { struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = crash_handler; sigemptyset(&sa.sa_mask); for (int i = 0; i < 5; i++) sigaction(g_sigs[i], &sa, &g_old[i]); }
static void handlers_off(void) { for (int i = 0; i < 5; i++) sigaction(g_sigs[i], &g_old[i], NULL); }

static struct { pthread_mutex_t mu; pthread_cond_t cv; int64_t deadline_us; int stop; pthread_t th; int started; } g_wd = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0, 0, 0 };
static void *wd_main(void *a) {
    (void)a;
    pthread_mutex_lock(&g_wd.mu);
    while (!g_wd.stop) {
        if (g_wd.deadline_us && mono_us() > g_wd.deadline_us) {
            if (g_jfd >= 0) { (void)!write(g_jfd, g_to_buf, g_to_len); fsync(g_jfd); }
            static const char m[] = "a2x-probe: TIMEOUT inside a row (journal updated): the process ends now; a rerun resumes after this row\n";
            (void)!write(2, m, sizeof m - 1);
            _exit(0);
        }
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 20000000L; if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++, ts.tv_nsec -= 1000000000L; }
        pthread_cond_timedwait(&g_wd.cv, &g_wd.mu, &ts);
    }
    pthread_mutex_unlock(&g_wd.mu);
    return NULL;
}
static void wd_start(void) { if (!g_wd.started) { g_wd.stop = 0; g_wd.started = pthread_create(&g_wd.th, NULL, wd_main, NULL) == 0; } }
static void wd_stop(void) { if (g_wd.started) { pthread_mutex_lock(&g_wd.mu); g_wd.stop = 1; pthread_cond_signal(&g_wd.cv); pthread_mutex_unlock(&g_wd.mu); pthread_join(g_wd.th, NULL); g_wd.started = 0; } }
static void wd_arm(int64_t us) { pthread_mutex_lock(&g_wd.mu); g_wd.deadline_us = us ? mono_us() + us : 0; pthread_mutex_unlock(&g_wd.mu); }
static void prep_end_bufs(const lagfx_a2x_probe_row_t *r, uint32_t timeout_ms) {
    g_crash_len = (size_t)snprintf(g_crash_buf, sizeof g_crash_buf, "END\t%s\tstage=6\tfs_hash=%016llx\tfs_bytes=%u\tcaps_n=%u\tcaps_m=%u\tmodres=%d\tvk=%d\tnc=%u\tcf=%d,%d,%d,%d\tro=%u\ts=%u\tsig=", r->id, (unsigned long long)r->fs_hash, r->fs_bytes,
                                   r->caps_needed, r->caps_missing, INT32_MIN, INT32_MIN, r->n_color, r->color_formats[0], r->color_formats[1], r->color_formats[2], r->color_formats[3], r->raster_order, r->samples);
    g_to_len = (size_t)snprintf(g_to_buf, sizeof g_to_buf, "END\t%s\tstage=5\tfs_hash=%016llx\tfs_bytes=%u\tcaps_n=%u\tcaps_m=%u\tmodres=%d\tvk=%d\ttotal_us=%lld\tnc=%u\tcf=%d,%d,%d,%d\tro=%u\ts=%u\n", r->id, (unsigned long long)r->fs_hash, r->fs_bytes,
                                r->caps_needed, r->caps_missing, INT32_MIN, INT32_MIN, (long long)timeout_ms * 1000ll, r->n_color, r->color_formats[0], r->color_formats[1], r->color_formats[2], r->color_formats[3], r->raster_order, r->samples);
}

/* ---- isolated child (not in the Henge runner build: no process creation there) ---- */
#ifndef LAGFX_NO_PROCESS
static void run_isolated(msg_t *m, const lagfx_bundle_t *b, const uint32_t *fs, size_t fsn, uint32_t timeout_ms) {
    lagfx_a2x_probe_row_t pre = m->row;
    int pf[2];
    if (pipe(pf) != 0) { m->row.stage = 3; return; }
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) { close(pf[0]); close(pf[1]); m->row.stage = 3; return; }
    if (pid == 0) {
        close(pf[0]);
        msg_t *c = calloc(1, sizeof *c);
        c->row = pre;
        do_build(c, b, fs, fsn, NULL);
        const char *p = (const char *)c;
        size_t left = sizeof *c;
        while (left) { ssize_t w = write(pf[1], p, left); if (w <= 0) break; p += w, left -= (size_t)w; }
        _exit(0);
    }
    close(pf[1]);
    int st = 0, timed_out = 0;
    const int64_t t0 = mono_us();
    for (;;) {
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid) break;
        if (mono_us() - t0 > (int64_t)timeout_ms * 1000ll) { kill(pid, SIGKILL); waitpid(pid, &st, 0); timed_out = 1; break; }
        struct timespec ts = { 0, 5000000L };
        nanosleep(&ts, NULL);
    }
    msg_t *c = calloc(1, sizeof *c);
    size_t got = 0;
    for (;;) { ssize_t r = read(pf[0], (char *)c + got, sizeof *c - got); if (r <= 0) break; got += (size_t)r; if (got == sizeof *c) break; }
    close(pf[0]);
    if (timed_out) { *m = (msg_t){ .row = pre }; m->row.stage = 5, m->row.total_us = (int64_t)timeout_ms * 1000ll; m->row.vk_us = -1; }
    else if (WIFSIGNALED(st)) { *m = (msg_t){ .row = pre }; m->row.stage = 6, m->row.signal_no = WTERMSIG(st); m->row.vk_us = -1; }
    else if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && got == sizeof *c) *m = *c;
    else { *m = (msg_t){ .row = pre }; m->row.stage = 8, m->row.child_exit = WIFEXITED(st) ? WEXITSTATUS(st) : -1; m->row.vk_us = -1; }
    free(c);
}
#endif

/* ---- the probe ---- */
typedef struct {
    rep_t *rep;
    lagfx_a2x_probe_result_t *res;
    const lagfx_a2x_probe_opts_t *o;
    struct lagfx_vk_state *vk;   /* in-process mode only */
    jstate_t *js;
    bool isolate, ident_done;
    uint32_t timeout_ms;
} ctx_t;

static void note_identity(ctx_t *c, const msg_t *m) {
    if (c->ident_done || !m->have_dev) return;
    c->ident_done = true;
    lagfx_a2x_probe_result_t *res = c->res;
    res->driver_id = m->drv_id, res->vendor_id = m->vendor, res->device_id = m->devid, res->driver_version = m->drvver, res->api_version = m->apiver;
    snprintf(res->device_name, sizeof res->device_name, "%s", m->dev_name);
    snprintf(res->driver_name, sizeof res->driver_name, "%s", m->drv_name);
    snprintf(res->driver_info, sizeof res->driver_info, "%s", m->drv_info);
    rl(c->rep, "a2x-probe: device=\"%s\" vendor=0x%x device_id=0x%x driver_id=%d driver_name=\"%s\" driver_info=\"%s\" driver_version=0x%x api=%u.%u.%u caps_enabled=0x%x pipeline_cache_option=%s isolation=%s", res->device_name,
       res->vendor_id, res->device_id, res->driver_id, res->driver_name, res->driver_info, res->driver_version, VK_VERSION_MAJOR(res->api_version), VK_VERSION_MINOR(res->api_version), VK_VERSION_PATCH(res->api_version),
       m->caps_enabled, getenv("LAGFX_PIPELINE_CACHE") ? "SET(a persisted cache may answer a repeat build)" : "unset", c->isolate ? "child-per-row" : "in-process(journal+watchdog+crash handler)");
    rl(c->rep, "a2x-probe: extensions=%s", m->exts);
    rl(c->rep, "a2x-probe: features(enabled in vkCreateDevice)=%s", m->feats);
    rl(c->rep, "a2x-probe: narrow-type features SUPPORTED by the physical device: %s", m->supp);
    rl(c->rep, "a2x-probe: narrow-type features ENABLED in vkCreateDevice:      %s", m->enab);
    rl(c->rep, "a2x-probe: SUPPORTED-BUT-NOT-ENABLED: %s", m->gap[0] ? m->gap : "(none)");
}

static const char *status_text(const lagfx_a2x_probe_row_t *r, char *buf, size_t n) {
    switch (r->stage) {
    case 0: return "BUILT";
    case 5: return "TIMEOUT";
    case 6: snprintf(buf, n, "CRASH(signal=%d)", r->signal_no); return buf;
    case 7: return "INTERRUPTED";
    case 8: snprintf(buf, n, "CHILD-EXIT(%d)", r->child_exit); return buf;
    default: return "FAILED";
    }
}

static void account(ctx_t *c, const lagfx_a2x_probe_row_t *row) {
    lagfx_a2x_probe_result_t *res = c->res;
    if (row->val_status == 2) res->n_val_invalid++;
    if (row->resumed) res->n_resumed++;
    if (row->stage == 5) res->n_timeout++;
    if (row->stage == 6) res->n_crash++;
    if (row->stage == 7) res->n_interrupted++;
    if (row->skipped) { res->n_skipped++; return; }
    if (row->is_control) { res->control_ran = 1; res->control_failed = row->stage != 0; return; }
    if (row->stage == 0) res->n_built++; else res->n_failed++;
}

static void emit_row(ctx_t *c, const lagfx_a2x_probe_row_t *row, const char *dup_of, const char *dir) {
    char sb[64], vrs[96];
    const char *vt = row->val_status == 1 ? "VALID" : row->val_status == 2 ? "INVALID" : "NOT-RUN";
    if (row->skipped) { rl(c->rep, "a2x-probe-row:\t%s\tSKIPPED\tdup_of=%s\tfs_hash=%016llx\tfs_bytes=%u\tcondition=%s", row->id, dup_of ? dup_of : "-", (unsigned long long)row->fs_hash, row->fs_bytes, row->condition); return; }
    if (row->vk_result == INT32_MIN) snprintf(vrs, sizeof vrs, "n/a(stage=%d)", row->stage);
    else snprintf(vrs, sizeof vrs, "%d(%s)", (int)row->vk_result, lagfx_vk_result_name((VkResult)row->vk_result));
    const char *st = status_text(row, sb, sizeof sb);
    rl(c->rep, "a2x-probe-row:\t%s\t%s\tCOMPILE-ONLY\tcondition=%s\tspirv_validation=%s\tvk_result=%s\tmodule_result=%d\tvk_create_ms=%.1f\tbuild_total_ms=%.1f\trss_before_kb=%lld\trss_peak_delta_kb=%lld\tpipeline_cache=%s\tfs_hash=%016llx\tfs_bytes=%u\tcaps_needed=0x%x\tcaps_missing=0x%x\tcolor_formats=%d,%d,%d,%d\tn_color=%u\traster_order=%u\tsamples=%u\tcontrol=%d\tresumed=%u\tdir=%s",
       row->id, st, row->condition, vt, vrs, (int)row->module_result, row->vk_us >= 0 ? (double)row->vk_us / 1000.0 : -1.0, (double)row->total_us / 1000.0, (long long)row->rss_before_kb, (long long)row->rss_peak_delta_kb,
       row->cache_used ? "yes" : "no", (unsigned long long)row->fs_hash, row->fs_bytes, row->caps_needed, row->caps_missing, (int)row->color_formats[0], (int)row->color_formats[1], (int)row->color_formats[2], (int)row->color_formats[3],
       row->n_color, row->raster_order, row->samples, row->is_control ? 1 : 0, row->resumed, dir ? dir : "-");
}

/* One row of the probe: journal resume, validation, START, build (isolated or in-process), END. `b` = the effective bundle (module's modules + the condition's state). */
static void run_job(ctx_t *c, const char *id, const char *module, const lagfx_bundle_t *b, const uint32_t *fs, size_t fsn, bool control, const char *dup_of, const char *dir, const char *fs_path) {
    lagfx_a2x_probe_result_t *res = c->res;
    if (res->n_rows >= LAGFX_A2X_PROBE_ROWS) return;
    msg_t *m = calloc(1, sizeof *m);
    lagfx_a2x_probe_row_t *row = &m->row;
    snprintf(row->id, sizeof row->id, "%s", id);
    snprintf(row->module, sizeof row->module, "%s", module);
    row->is_control = control;
    row->vk_result = INT32_MIN, row->module_result = INT32_MIN, row->vk_us = -1;
    row->fs_bytes = (uint32_t)fsn;
    row->fs_hash = lagfx_pipeline_spv_hash(fs, fsn);
    row->n_color = b->desc.n_color, row->raster_order = b->desc.raster_order_access, row->samples = b->desc.raster_samples;
    for (int i = 0; i < 4; i++) row->color_formats[i] = (int32_t)b->desc.color_formats[i];
    {   /* condition label from the state: RT<fmt>_<fmt> of the colour attachments */
        char *q = row->condition; size_t cap = sizeof row->condition, o = 0;
        o += (size_t)snprintf(q + o, cap - o, "RT");
        for (uint32_t i = 0; i < (b->desc.n_color ? b->desc.n_color : 1u) && i < 4u && o < cap; i++) o += (size_t)snprintf(q + o, cap - o, "%s%d", i ? "_" : "", (int)b->desc.color_formats[i]);
    }
    uint32_t nf = 0;
    bool okc = lagfx_spv_required_caps_ex(fs, fsn, &nf);
    row->caps_needed = okc ? nf : 0xffffffffu;
    jent_t *je = c->js ? j_find(c->js, id) : NULL;
    if (je && je->ended) {   /* done in an earlier process: take its result, do not repeat it */
        *row = je->row;
        snprintf(row->id, sizeof row->id, "%s", id), snprintf(row->module, sizeof row->module, "%s", module);
        if (!row->condition[0]) { snprintf(row->condition, sizeof row->condition, "%s", m->row.condition); }
        row->is_control = control, row->resumed = 1;
        goto finish_no_journal;
    }
    if (je && !je->ended) {   /* an earlier process died inside this row without writing an END (killed from outside): never repeat it */
        row->stage = 7; row->resumed = 1;
        goto finish_journal;
    }
    if (dup_of) { row->skipped = 1; goto finish_journal; }
    if (c->o && c->o->validate && fs_path) {   /* SPIR-V validation: separate from pipeline creation, before the driver sees the module */
        char vm[200] = "";
        int v = c->o->validate(fs_path, vm, sizeof vm, c->o->validate_user);
        row->val_status = v == 1 ? 1 : v == 2 ? 2 : 0;
        if (v == 2) rl(c->rep, "a2x-probe: spirv-validation INVALID for %s: %s", id, vm);
    }
    j_line("START\t%s\n", id);   /* flushed BEFORE the driver call: a hang / kill leaves this marker without an END */
    rl(c->rep, "a2x-probe-start: %s fs_hash=%016llx condition=%s timeout_ms=%u", id, (unsigned long long)row->fs_hash, row->condition, c->timeout_ms);
    if (c->isolate) {
#ifndef LAGFX_NO_PROCESS
        run_isolated(m, b, fs, fsn, c->timeout_ms);
#endif
    } else {
        prep_end_bufs(row, c->timeout_ms);
        wd_arm((int64_t)c->timeout_ms * 1000ll);
        do_build(m, b, fs, fsn, c->vk);
        wd_arm(0);
    }
    note_identity(c, m);
finish_journal:
    j_end(row);
finish_no_journal:
    {
        const lagfx_a2x_probe_row_t done = *row;
        res->rows[res->n_rows++] = done;
        account(c, &done);
        emit_row(c, &done, dup_of, dir);
    }
    free(m);
}

lagfx_status_t lagfx_a2x_variant_probe(const char *variants_dir, const lagfx_a2x_probe_opts_t *opts, lagfx_a2x_probe_result_t *result, char **report) {
    lagfx_a2x_probe_result_t *res = calloc(1, sizeof *res);
    rep_t rep = { 0 };
    lagfx_status_t status = LAGFX_OK;
    const bool have_o = opts && opts->struct_size >= sizeof(lagfx_a2x_probe_opts_t);
    const char *prefix = have_o ? opts->prefix : NULL;
    const bool noctrl = have_o && (opts->flags & LAGFX_A2X_PROBE_NO_CONTROL);
    bool isolate = have_o && (opts->flags & LAGFX_A2X_PROBE_ISOLATE);
    char **names = NULL, **conds = NULL;
    size_t nn = 0, cap = 0, nc = 0, ccap = 0;
    jstate_t *js = NULL;
    ctx_t c = { .rep = &rep, .res = res, .o = have_o ? opts : NULL };
    if (report) *report = NULL;
    if (!res) return LAGFX_ERR_OUT_OF_MEMORY;
    if (!variants_dir) { free(res); return LAGFX_ERR_INVALID_ARG; }
    atomic_store(&g_probe_once, 1);   /* the probe's own lagfx_vk_init must never start another probe */
#ifdef LAGFX_NO_PROCESS
    const bool want_isolate = isolate;
    isolate = false;
#else
    const bool want_isolate = isolate;
#endif
    c.isolate = isolate;
    c.timeout_ms = have_o && opts->timeout_ms ? opts->timeout_ms : 120000u;
    const char *rid = getenv("LAGFX_RUN_ID");
    rl(&rep, "a2x-probe: begin run_id=%s dir=%s prefix=%s build=%s scope=COMPILE-ONLY(no draw, no output comparison; a built pipeline is never applied to rendering) isolation=%s%s timeout_ms=%u", rid && rid[0] ? rid : "-", variants_dir,
       prefix && prefix[0] ? prefix : "-", lagfx_build_info(), isolate ? "child-per-row" : "in-process", want_isolate && !isolate ? "(requested, not available in this build: no process creation)" : "", c.timeout_ms);
    DIR *dp = opendir(variants_dir);
    if (!dp) { rl(&rep, "a2x-probe: cannot open %s", variants_dir); status = LAGFX_ERR_NOT_FOUND; goto out; }
    for (struct dirent *e; (e = readdir(dp)) != NULL;) {
        if (e->d_name[0] == '.') continue;
        char sub[1200];
        snprintf(sub, sizeof sub, "%s/%s", variants_dir, e->d_name);
        if (!is_file(sub, "state") || !is_file(sub, "vs.spv") || !is_file(sub, "fs.spv")) continue;
        const bool is_cond = !strncmp(e->d_name, "COND_", 5);
        if (!is_cond && prefix && prefix[0] && strncmp(e->d_name, prefix, strlen(prefix))) continue;
        char ***lst = is_cond ? &conds : &names;
        size_t *ln = is_cond ? &nc : &nn, *lc = is_cond ? &ccap : &cap;
        if (*ln == *lc) { *lc = *lc ? *lc * 2 : 32; char **q = realloc(*lst, *lc * sizeof **lst); if (!q) break; *lst = q; }
        (*lst)[(*ln)++] = strdup(e->d_name);
    }
    closedir(dp);
    if (nn) qsort(names, nn, sizeof *names, cmp_str);
    if (nc) qsort(conds, nc, sizeof *conds, cmp_str);
    if (nn == 0) { rl(&rep, "a2x-probe: no module folder (state + vs.spv + fs.spv) under %s: nothing to build", variants_dir); status = LAGFX_ERR_NOT_FOUND; goto out; }
    if (nn * (nc ? nc : 1) + 1u > LAGFX_A2X_PROBE_ROWS) { size_t keep = (LAGFX_A2X_PROBE_ROWS - 1u) / (nc ? nc : 1); rl(&rep, "a2x-probe: %zu modules x %zu conditions exceed %u rows: only the first %zu modules are built", nn, nc ? nc : 1, (unsigned)LAGFX_A2X_PROBE_ROWS - 1u, keep); nn = keep; }
    rl(&rep, "a2x-probe: %zu module folder(s), %zu PSO condition bundle(s)%s", nn, nc, nc ? "" : " (none: each module's own state is its condition)");
    js = calloc(1, sizeof *js);
    c.js = js;
    j_open(have_o ? opts->journal : NULL, have_o ? opts->journal_key : NULL, js);
    if (have_o && opts->journal && g_jfd < 0) rl(&rep, "a2x-probe: journal %s cannot be opened: no resume in this run", opts->journal);
    if (g_jfd >= 0) { int ended = 0; for (int i = 0; i < js->n; i++) ended += js->e[i].ended; rl(&rep, "a2x-probe: journal %s key=%s: %d row(s) done earlier, %d started without an end", opts->journal, opts->journal_key ? opts->journal_key : "-", ended, js->n - ended); }
    if (!isolate) {
        lagfx_device_descriptor_t dd;
        memset(&dd, 0, sizeof dd);
        if (lagfx_vk_init(&c.vk, &dd) != LAGFX_OK || !c.vk || !c.vk->initialized) {
            rl(&rep, "a2x-probe: no usable Vulkan device: nothing built");
            if (c.vk) lagfx_vk_shutdown(c.vk);
            c.vk = NULL;
            status = LAGFX_ERR_VULKAN_INIT;
            goto out;
        }
        msg_t *im = calloc(1, sizeof *im);
        fill_identity(im, c.vk);
        note_identity(&c, im);
        free(im);
        handlers_on();
        wd_start();
    }
    {
        uint64_t *khash = calloc(nn * (nc ? nc : 1) + 1, sizeof *khash), *kst = calloc(nn * (nc ? nc : 1) + 1, sizeof *kst);
        char (*kid)[96] = calloc(nn * (nc ? nc : 1) + 1, sizeof *kid);
        size_t nk = 0;
        size_t first_mod = (size_t)-1, first_cond = (size_t)-1;
        const size_t ncj = nc ? nc : 1;
        for (size_t i = 0; i < nn; i++) {
            char msub[1200], err[200] = "";
            snprintf(msub, sizeof msub, "%s/%s", variants_dir, names[i]);
            for (size_t k = 0; k < ncj; k++) {
                lagfx_bundle_t mb, cb;
                char csub[1200];
                bool ok = lagfx_bundle_load(msub, &mb, err, sizeof err);
                bool cok = true;
                if (ok && nc) { snprintf(csub, sizeof csub, "%s/%s", variants_dir, conds[k]); cok = lagfx_bundle_load(csub, &cb, err, sizeof err); if (!cok) lagfx_bundle_free(&mb); }
                if (!ok || !cok) {
                    lagfx_a2x_probe_row_t *row = &res->rows[res->n_rows];
                    memset(row, 0, sizeof *row);
                    snprintf(row->id, sizeof row->id, "%s@%s", names[i], nc ? conds[k] : "own-state");
                    snprintf(row->module, sizeof row->module, "%s", names[i]);
                    row->stage = 4, row->vk_result = INT32_MIN, row->module_result = INT32_MIN, row->vk_us = -1;
                    res->n_rows++, res->n_failed++;
                    rl(&rep, "a2x-probe-row:\t%s\tFAILED\tNOT-A-DRIVER-RESULT\tbundle load: %s", row->id, err);
                    continue;
                }
                lagfx_bundle_t eff = nc ? cb : mb;   /* the condition's state, layout and entry points ... */
                if (nc) { eff.vs_spv = mb.vs_spv, eff.vs_bytes = mb.vs_bytes, eff.fs_spv = mb.fs_spv, eff.fs_bytes = mb.fs_bytes; }   /* ... with this module's modules */
                const uint64_t fh = lagfx_pipeline_spv_hash(eff.fs_spv, eff.fs_bytes), sh = lagfx_pipeline_desc_hash(&eff.desc);
                const char *dupid = NULL;
                for (size_t q = 0; q < nk; q++) if (khash[q] == fh && kst[q] == sh) { dupid = kid[q]; break; }
                char id[96], fsp[1300], condlabel[40];
                {   /* the row id carries the condition label derived from the state */
                    size_t o = 0; o += (size_t)snprintf(condlabel + o, sizeof condlabel - o, "RT");
                    for (uint32_t q = 0; q < (eff.desc.n_color ? eff.desc.n_color : 1u) && q < 4u; q++) o += (size_t)snprintf(condlabel + o, sizeof condlabel - o, "%s%d", q ? "_" : "", (int)eff.desc.color_formats[q]);
                }
                snprintf(id, sizeof id, "%s@%s", names[i], condlabel);
                if (!dupid) { khash[nk] = fh, kst[nk] = sh; snprintf(kid[nk], sizeof kid[nk], "%s", id); nk++; }
                snprintf(fsp, sizeof fsp, "%s/fs.spv", msub);
                rl(&rep, "a2x-probe: module %s under condition %s (state of %s): result_recorded=%d fs_hash_in_state=%016llx fs_hash_actual=%016llx%s", names[i], condlabel, nc ? conds[k] : names[i], eff.result,
                   (unsigned long long)eff.fs_hash, (unsigned long long)fh, eff.fs_hash == fh ? "(original module)" : "(variant module)");
                run_job(&c, id, names[i], &eff, (const uint32_t *)eff.fs_spv, eff.fs_bytes, false, dupid, msub, fsp);
                if (first_mod == (size_t)-1) first_mod = i, first_cond = k;
                lagfx_bundle_free(&mb);
                if (nc) lagfx_bundle_free(&cb);
            }
        }
        free(khash), free(kst), free(kid);
        if (!noctrl && first_mod != (size_t)-1) {   /* NEGATIVE CONTROL (its own row, once): the first loadable module cut before its OpEntryPoint */
            char msub[1200], csub[1200], err[200] = "";
            snprintf(msub, sizeof msub, "%s/%s", variants_dir, names[first_mod]);
            lagfx_bundle_t mb, cb;
            if (lagfx_bundle_load(msub, &mb, err, sizeof err)) {
                bool cok = true;
                if (nc) { snprintf(csub, sizeof csub, "%s/%s", variants_dir, conds[first_cond]); cok = lagfx_bundle_load(csub, &cb, err, sizeof err); }
                if (cok) {
                    lagfx_bundle_t eff = nc ? cb : mb;
                    if (nc) { eff.vs_spv = mb.vs_spv, eff.vs_bytes = mb.vs_bytes, eff.fs_spv = mb.fs_spv, eff.fs_bytes = mb.fs_bytes; }
                    size_t cut = control_cut_bytes((const uint32_t *)eff.fs_spv, eff.fs_bytes);
                    if (cut) run_job(&c, "NEGCTRL_truncated_no_entrypoint", names[first_mod], &eff, (const uint32_t *)eff.fs_spv, cut, true, NULL, msub, NULL);
                    else rl(&rep, "a2x-probe: negative control NOT run (the first module has no OpEntryPoint to cut before): this run has no proof the harness can report a failure");
                    if (nc) lagfx_bundle_free(&cb);
                }
                lagfx_bundle_free(&mb);
            }
        } else if (noctrl) rl(&rep, "a2x-probe: negative control NOT run (disabled by option): this run has no proof the harness can report a failure");
    }
    rl(&rep, "a2x-probe: summary COMPILE-ONLY rows=%u built=%u failed=%u (timeout=%u crash=%u interrupted=%u) skipped_dup=%u resumed=%u spirv_invalid=%u control_ran=%u control_failed_as_expected=%u (BUILT is not arithmetic correctness: no draw / output was compared)",
       res->n_rows, res->n_built, res->n_failed, res->n_timeout, res->n_crash, res->n_interrupted, res->n_skipped, res->n_resumed, res->n_val_invalid, res->control_ran, res->control_failed);
    j_line("DONE\n");   /* every row has its END: a later run with this journal starts fresh */
    if (isolate && res->n_rows && !res->device_name[0]) { rl(&rep, "a2x-probe: no row reached a Vulkan device"); status = LAGFX_ERR_VULKAN_INIT; }
out:
    if (c.vk) { wd_stop(); handlers_off(); lagfx_vk_shutdown(c.vk); }
    if (g_jfd >= 0) { close(g_jfd); g_jfd = -1; }
    for (size_t i = 0; i < nn; i++) free(names[i]);
    for (size_t i = 0; i < nc; i++) free(conds[i]);
    free(names), free(conds), free(js);
    if (result) *result = *res;
    free(res);
    if (report) *report = rep.p; else free(rep.p);
    return status;
}

void lagfx_a2x_variant_probe_free_report(char *report) { free(report); }

/* ---- the one-shot hook at device init (inert unless LAGFX_A2X_VARIANT_PROBE is set) ---- */
void lagfx_a2x_probe_hook(void) {
    const char *e = getenv("LAGFX_A2X_VARIANT_PROBE");
    if (!e || !e[0]) return;   /* the production path: one getenv, nothing else */
    const bool only = !strcmp(e, "only");
    if (strcmp(e, "1") && !only) return;
    int exp = 0;
    if (!atomic_compare_exchange_strong(&g_probe_once, &exp, 1)) return;   /* once per process; also stops the probe's own lagfx_vk_init from recursing */
    const char *dir = getenv("LAGFX_A2X_VARIANT_PROBE_DIR");
    if (!dir || !dir[0]) { LAGFX_WARN("a2x-probe: LAGFX_A2X_VARIANT_PROBE is set but LAGFX_A2X_VARIANT_PROBE_DIR is not: nothing run"); if (only) _exit(0); return; }
    lagfx_a2x_probe_opts_t o = { .struct_size = sizeof o, .prefix = getenv("LAGFX_A2X_VARIANT_PROBE_PREFIX"), .journal = getenv("LAGFX_A2X_VARIANT_PROBE_JOURNAL"), .journal_key = getenv("LAGFX_A2X_VARIANT_PROBE_KEY") };
    const char *nc = getenv("LAGFX_A2X_VARIANT_PROBE_NOCTRL");
    if (nc && !strcmp(nc, "1")) o.flags |= LAGFX_A2X_PROBE_NO_CONTROL;
    const char *is = getenv("LAGFX_A2X_VARIANT_PROBE_ISOLATE");
    if (is && !strcmp(is, "1")) o.flags |= LAGFX_A2X_PROBE_ISOLATE;
    const char *to = getenv("LAGFX_A2X_VARIANT_PROBE_TIMEOUT_MS");
    if (to) { long v = strtol(to, NULL, 10); if (v >= 1000 && v <= 3600000) o.timeout_ms = (uint32_t)v; }
    lagfx_a2x_probe_result_t *r = calloc(1, sizeof *r);
    char *rep = NULL;
    lagfx_status_t st = lagfx_a2x_variant_probe(dir, &o, r, &rep);
    LAGFX_WARN("a2x-probe: finished status=%d mode=%s", (int)st, only ? "only (process ends now)" : "1 (initialisation continues; rendering untouched)");
    lagfx_a2x_variant_probe_free_report(rep);
    free(r);
    if (only) _exit(0);
}

#endif /* LAGFX_HAVE_VULKAN */
