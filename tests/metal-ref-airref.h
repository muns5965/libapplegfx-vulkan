/* Tier R of tests/metal-ref-airpath-lavapipe.c: the Apple-COMPILED metallibs of the Henge macOS CI job (workflow air-compile-compare.yml), taken through lagfx's REAL translation path.
 * Include from metal-ref-airpath-lavapipe.c after make_metallib() / air_tier_t (it uses them) and before main(). Not a stand-alone unit.
 *
 * Input: LAGFX_AIRREF_DIR = the artifact directory of the macOS job: <variant>.<macos|ios>.metallib for the variants s3_fill s3_cover s3_blend s3_sample s3_fbf s3_fbf_primid (s3_fbf_primid = s3_fbf
 * compiled with S3F_PRIMID=1, as the Apple harness does), plus status.tsv / tool-versions.txt / air-fastmath.txt (printed when present). NOT set: every R row is "not run" and the part that needs
 * no artifact (a loader self-check on the Apple-produced metallibs that are already in tests/fixtures) still runs. No compiled artifact is stored in the repository.
 *
 * Parts (every result is a row of ONE table, printed at the end and written to LAGFX_AIRPATH_TABLE_FILE when set; columns are never merged: S = SPIR-V stand-in, H = hand-written AIR, HA = hand VS +
 * Apple-compiled FS (captured fixture), R = Apple-compiled AIR of the real s3_* sources):
 *   1. inventory   every function of every metallib: container extract -> bitcode module open -> REAL translator (fragment functions with the vertex keys of their partner) -> spirv-val -> feature scan.
 *   2. pixels      only for functions that translated AND validated: t4loadstore (s3_fill), t1blend (s3_blend), t5fbfetch (s3_fbf), through the REAL lagfx_a64_pipeline_resolve + executor, compared with the
 *                  Apple A17 Pro fixture under the manifest's tolerance (mr_case; undefined cases never compared). sampling / texture view/read (s3_sample compute kernel, s3r_fragment): inventory only,
 *                  no pixel run (the render executor path of this test has no compute-kernel dispatch).
 * KNOWN GAP = the translator / validator / resolver refuses a real Apple function: printed with the FIRST error, exit 0, unless LAGFX_AIRPATH_REQUIRE=1. A pixel DIFFERENCE of an R row is a finding
 * (class documented: would fail S/H/HA); it fails the run only with LAGFX_AIRPATH_REQUIRE=1 or under LAGFX_TEST_MUTATION. SPDX-License-Identifier: MIT */
#ifndef LAGFX_METALREF_AIRREF_H
#define LAGFX_METALREF_AIRREF_H
#include <stdarg.h>
#include <sys/stat.h>
#include <unistd.h>

static bool g_require;               /* LAGFX_AIRPATH_REQUIRE=1: KNOWN GAP rows and R differences fail the run */
static int g_gaps, g_rfind;          /* KNOWN GAP rows; R pixel differences */
static const char *g_refdir;

/* ---- the table ---- */
typedef struct { char col[6], cat[16], id[120], verdict[24], detail[360]; } tab_row_t;
static tab_row_t *g_tab; static size_t g_ntab, g_captab;
static void tab_add(const char *col, const char *cat, const char *id, const char *verdict, const char *fmt, ...) {
    if (g_ntab == g_captab) { g_captab = g_captab ? g_captab * 2 : 256; g_tab = realloc(g_tab, g_captab * sizeof *g_tab); assert(g_tab); }
    tab_row_t *r = &g_tab[g_ntab++]; memset(r, 0, sizeof *r);
    snprintf(r->col, sizeof r->col, "%s", col); snprintf(r->cat, sizeof r->cat, "%s", cat); snprintf(r->id, sizeof r->id, "%s", id); snprintf(r->verdict, sizeof r->verdict, "%s", verdict);
    va_list ap; va_start(ap, fmt); vsnprintf(r->detail, sizeof r->detail, fmt, ap); va_end(ap);
    for (char *c = r->detail; *c; c++) if (*c == '|' || *c == '\n' || *c == '\r') *c = ' ';
    if (!strcmp(verdict, "KNOWN-GAP")) g_gaps++;
}
static void tab_print(void) {
    const char *tf = getenv("LAGFX_AIRPATH_TABLE_FILE"); FILE *fp = tf && *tf ? fopen(tf, "w") : NULL;
    puts("\n==== FULL PER-CASE TABLE (col|category|case|verdict|detail); columns S / H / HA / R are separate measurements, never merged ====");
    puts("TABLE|col|category|case|verdict|detail"); if (fp) fputs("col|category|case|verdict|detail\n", fp);
    int cnt[8] = { 0 }; static const char *VN[8] = { "SAME", "DIFFERS", "OK", "KNOWN-GAP", "NOT-RUN", "NOT-COMPARED", "FAIL", "other" };
    for (size_t i = 0; i < g_ntab; i++) { const tab_row_t *r = &g_tab[i];
        printf("TABLE|%s|%s|%s|%s|%s\n", r->col, r->cat, r->id, r->verdict, r->detail); if (fp) fprintf(fp, "%s|%s|%s|%s|%s\n", r->col, r->cat, r->id, r->verdict, r->detail);
        int k = 7; for (int j = 0; j < 7; j++) if (!strncmp(r->verdict, VN[j], strlen(VN[j]))) { k = j; break; } cnt[k]++; }
    printf("TABLE-SUMMARY rows=%zu", g_ntab); for (int j = 0; j < 8; j++) printf(" %s=%d", VN[j], cnt[j]); printf("\n");
    if (fp) fclose(fp);
}

/* mr_case with a table row. R rows: a pixel difference is a finding, not a failure, unless LAGFX_AIRPATH_REQUIRE=1 or a mutation run (where every column must differ) */
static void tab_case(const char *col, mr_stats_t *st, const char *dir, const char *id, const uint8_t *model, const uint8_t *got, size_t nb, const char *note) {
    int s0 = st->same, d0 = st->differs_doc, o0 = st->differs_obs, n0 = st->not_compared, f0 = g_fail;
    mr_case(st, dir, id, model, got, nb, note);
    const char *v = "FAIL";
    if (st->same > s0) v = "SAME"; else if (st->differs_doc > d0) v = "DIFFERS-documented"; else if (st->differs_obs > o0) v = "DIFFERS-observed"; else if (st->not_compared > n0) v = "NOT-COMPARED-undefined";
    if (col[0] == 'R' && (st->differs_doc > d0 || st->differs_obs > o0)) { g_rfind++; if (!g_require && !g_mut) { g_fail = f0; printf("  [R finding: Apple-compiled AIR through the real path differs from the Apple fixture; not a failure without LAGFX_AIRPATH_REQUIRE=1]\n"); } }
    tab_add(col, dir, id, v, "%s", note ? note : "");
}

/* ---- capture of the translator's log lines (the first error of a refused translation) ---- */
static char g_logpath[300];
static void air_log_setup(void) {
    const char *e = getenv("LAGFX_LOG_FILE");
    if (!e || !*e) { snprintf(g_logpath, sizeof g_logpath, "/tmp/lagfx-airref-%d.log", (int)getpid()); setenv("LAGFX_LOG_FILE", g_logpath, 1); } else snprintf(g_logpath, sizeof g_logpath, "%s", e);
    setenv("LAGFX_LOG", "1", 0);
}
static void air_log_first(long off, char *out, size_t cap);
static long air_log_size(void) { struct stat s; return stat(g_logpath, &s) == 0 ? (long)s.st_size : 0; }
static void air_log_first2(long off, char *out, size_t cap, bool warn_only) {
    out[0] = 0; FILE *f = fopen(g_logpath, "r"); if (!f) return;
    fseek(f, off, SEEK_SET); char line[600], first[600] = "";
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line); while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        char *p = line; bool wl = !strncmp(p, "LAGFX [WARN", 11) || !strncmp(p, "LAGFX [ERR", 10);
        if (warn_only && !wl) continue;
        if (!strncmp(p, "LAGFX [", 7)) { char *q = strstr(p, "] "); if (q) p = q + 2; }
        if (warn_only && !strncmp(p, "g7-", 3)) continue;
        if (!first[0]) snprintf(first, sizeof first, "%s", p);
        if (strstr(p, "air2spv") || strstr(p, "unsupported") || strstr(p, "refus") || strstr(p, "fail") || strstr(p, "cannot") || strstr(p, "not supported")) { snprintf(out, cap, "%s", p); fclose(f); return; }
    }
    snprintf(out, cap, "%s", first); fclose(f);
}
static void air_log_first(long off, char *out, size_t cap) { air_log_first2(off, out, cap, false); }

/* ---- spirv-val (host tool; LAGFX_SPIRV_VAL overrides the name) ---- */
static int g_have_val = -1; static char g_valbin[200] = "spirv-val";
static int val_available(void) {
    if (g_have_val < 0) { const char *e = getenv("LAGFX_SPIRV_VAL"); if (e && *e) snprintf(g_valbin, sizeof g_valbin, "%s", e);
        char cmd[320]; snprintf(cmd, sizeof cmd, "%s --version >/dev/null 2>&1", g_valbin); g_have_val = system(cmd) == 0; }
    return g_have_val;
}
/* 0 valid, 1 invalid (msg = first output line), -1 validator not available */
static int spv_validate(const void *spv, size_t n, char *msg, size_t cap) {
    msg[0] = 0; if (!val_available()) return -1;
    char path[300]; snprintf(path, sizeof path, "/tmp/lagfx-airref-%d.spv", (int)getpid());
    FILE *f = fopen(path, "wb"); if (!f) return -1; fwrite(spv, 1, n, f); fclose(f);
    char cmd[640]; snprintf(cmd, sizeof cmd, "%s --target-env vulkan1.3 %s 2>&1", g_valbin, path);
    FILE *p = popen(cmd, "r"); if (!p) { unlink(path); return -1; }
    char line[600]; bool got = false; while (fgets(line, sizeof line, p)) if (!got) { size_t k = strlen(line); while (k && (line[k - 1] == '\n' || line[k - 1] == '\r')) line[--k] = 0; snprintf(msg, cap, "%s", line); got = true; }
    int rc = pclose(p); unlink(path);
    return rc == 0 ? 0 : 1;
}
/* SPIR-V feature scan: input attachments (SubpassData) with a float / integer sampled type, PrimitiveId decoration, Flat decorations */
typedef struct { int subpass, subpass_float, pid, flat; } spv_feat_t;
static void spv_scan(const uint32_t *w, size_t nw, spv_feat_t *o) {
    memset(o, 0, sizeof *o); static uint32_t cls[1 << 15]; memset(cls, 0, sizeof cls);
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc || i + wc > nw) break;
        if ((op == 22u || op == 21u) && wc >= 2u && w[i + 1] < (1u << 15)) cls[w[i + 1]] = op;
        if (op == 25u && wc >= 9u && w[i + 3] == 6u) { o->subpass++; if (w[i + 2] < (1u << 15) && cls[w[i + 2]] == 22u) o->subpass_float++; }
        if (op == 71u && wc >= 4u && w[i + 2] == 11u && w[i + 3] == 7u) o->pid++;
        if (op == 71u && wc >= 3u && w[i + 2] == 14u) o->flat++;
        i += wc; }
}

/* ---- Apple metallibs ---- */
typedef struct { uint8_t *data; size_t n; lagfx_metallib_function_t fn[64]; size_t nfn; char variant[40], tag[8], path[400]; lagfx_status_t xst; } airlib_t;
static bool airlib_load(airlib_t *L, const char *dir, const char *variant, const char *tag) {
    memset(L, 0, sizeof *L); snprintf(L->variant, sizeof L->variant, "%s", variant); snprintf(L->tag, sizeof L->tag, "%s", tag);
    snprintf(L->path, sizeof L->path, "%s/%s.%s.metallib", dir, variant, tag); L->data = slurp_u8(L->path, &L->n);
    if (!L->data && !strcmp(tag, "macos")) { snprintf(L->path, sizeof L->path, "%s/%s.metallib", dir, variant); L->data = slurp_u8(L->path, &L->n); }
    if (!L->data) return false;
    size_t nf = 0; L->xst = lagfx_metallib_extract_functions(L->data, L->n, L->fn, 64, &L->nfn); (void)nf;
    if (L->xst != LAGFX_OK) L->nfn = 0; else if (L->nfn > 64) L->nfn = 64;
    return true;
}
static void airlib_free(airlib_t *L) { free(L->data); memset(L, 0, sizeof *L); }
static const lagfx_metallib_function_t *airlib_fn(const airlib_t *L, const char *name) { for (size_t k = 0; k < L->nfn; k++) if (!strcmp(L->fn[k].name, name)) return &L->fn[k]; return NULL; }
static const char *stage_name(const lagfx_metallib_function_t *f) { return f->stage == LAGFX_METALLIB_STAGE_VERTEX ? "vertex" : f->stage == LAGFX_METALLIB_STAGE_FRAGMENT ? "fragment" : f->stage == LAGFX_METALLIB_STAGE_KERNEL ? "kernel" : "unknown"; }

/* partner vertex function (supplies the stage-in keys) of a fragment function of the s3_* sources */
static const char *vs_partner(const char *frag) {
    if (!strcmp(frag, "s3fill_fragment")) return "s3fill_vertex";
    if (!strcmp(frag, "s3c_fragment")) return "s3c_vertex";
    if (!strcmp(frag, "s3b_fragment")) return "s3b_vertex";
    if (!strcmp(frag, "s3r_fragment")) return "s3r_vertex";
    if (!strncmp(frag, "s3f_", 4)) return "s3f_vtx_prims";
    return NULL;
}

/* registry of inventory results, for gating the pixel runs */
typedef struct { char key[160]; bool ok; char why[300]; } inv_t;
static inv_t g_inv[256]; static size_t g_ninv;
static void inv_set(const char *variant, const char *fn, bool ok, const char *why) { if (g_ninv < 256) { snprintf(g_inv[g_ninv].key, sizeof g_inv[0].key, "%s:%s", variant, fn); g_inv[g_ninv].ok = ok; snprintf(g_inv[g_ninv].why, sizeof g_inv[0].why, "%s", why); g_ninv++; } }
/* NULL when every named function is present and translated + validated; else the first reason */
static const char *inv_need(const char *variant, const char *const *fns, size_t n) {
    static char why[400];
    for (size_t i = 0; i < n; i++) { char key[160]; snprintf(key, sizeof key, "%s:%s", variant, fns[i]); const inv_t *f = NULL; for (size_t k = 0; k < g_ninv; k++) if (!strcmp(g_inv[k].key, key)) f = &g_inv[k];
        if (!f) { snprintf(why, sizeof why, "%s:%s not in the artifact (macOS compile failed or the artifact is missing; see status.tsv)", variant, fns[i]); return why; }
        if (!f->ok) { snprintf(why, sizeof why, "%s:%s %s", variant, fns[i], f->why); return why; } }
    return NULL;
}

static bool g_inv_info;   /* self-check of the repository fixtures: refusals are information, not KNOWN GAP rows of the s3_* comparison */
static void tab_add_inv(const char *id, const char *verdict, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void tab_add_inv(const char *id, const char *verdict, const char *fmt, ...) {
    char d[360]; va_list ap; va_start(ap, fmt); vsnprintf(d, sizeof d, fmt, ap); va_end(ap);
    if (g_inv_info && !strcmp(verdict, "KNOWN-GAP")) verdict = "INFO-REFUSED";
    tab_add("R", g_inv_info ? "selfcheck-xlate" : "xlate", id, verdict, "%s", d);
}
/* spirv-dis of a translated module into the log (diagnostic only; silently skipped without the tool). LAGFX_SPIRV_DIS overrides the name, LAGFX_AIRPATH_DISASM=0 turns it off. First run of tier R with real Apple AIR
 * (run 49082906960) printed no module text, so a refused / suspicious translation could not be read from the log. */
static void spv_dis_print(const char *id, const void *spv, size_t n, int max_lines) {
    const char *off = getenv("LAGFX_AIRPATH_DISASM"); if (off && *off == '0') return;
    const char *bin = getenv("LAGFX_SPIRV_DIS"); if (!bin || !*bin) bin = "spirv-dis";
    char path[300], cmd[700]; snprintf(path, sizeof path, "/tmp/lagfx-airref-dis-%d.spv", (int)getpid());
    FILE *f = fopen(path, "wb"); if (!f) return; fwrite(spv, 1, n, f); fclose(f);
    snprintf(cmd, sizeof cmd, "%s --no-header %s 2>&1", bin, path); FILE *p = popen(cmd, "r"); if (!p) { unlink(path); return; }
    char line[400]; int k = 0; bool any = false;
    while (fgets(line, sizeof line, p)) { if (!any) { printf("---- spirv-dis %s (%zu B) ----\n", id, n); any = true; } if (k++ < max_lines) fputs(line, stdout); }
    if (any && k > max_lines) printf("  ... (%d more lines)\n", k - max_lines);
    if (any) puts("---- end spirv-dis ----");
    pclose(p); unlink(path);
}
static bool spv_dis_wanted(const char *fname, bool refused) {
    return refused || !strncmp(fname, "s3b_", 4) || !strcmp(fname, "s3s_kernel") || !strncmp(fname, "s3f_vtx_", 8);
}
static void inventory_function(const airlib_t *L, const lagfx_metallib_function_t *f, bool record) {
    char id[160]; snprintf(id, sizeof id, "%s.%s:%s", L->variant, L->tag, f->name);
    char detail[340], err[300] = "", vmsg[300] = ""; const char *verdict = "OK"; bool ok = false;
    lagfx_air_module_t *m = NULL, *mv = NULL; uint8_t *spv = NULL; size_t spvn = 0; lagfx_stage_keys_t vk; bool have_keys = false;
    lagfx_status_t st = lagfx_air_module_open(f->bitcode, f->bitcode_len, &m);
    if (st != LAGFX_OK) { snprintf(detail, sizeof detail, "stage=%s air=%zuB: bitcode reader refused the function (status %d)", stage_name(f), f->bitcode_len, (int)st); tab_add_inv(id, "KNOWN-GAP", "%s", detail); if (record) inv_set(L->variant, f->name, false, "bitcode reader refused it"); return; }
    uint8_t *vb = NULL; const char *pn = f->stage == LAGFX_METALLIB_STAGE_FRAGMENT ? vs_partner(f->name) : NULL; const lagfx_metallib_function_t *pf = pn ? airlib_fn(L, pn) : NULL;
    if (f->stage == LAGFX_METALLIB_STAGE_FRAGMENT) {
        if (!pf) for (size_t k = 0; k < L->nfn; k++) if (L->fn[k].stage == LAGFX_METALLIB_STAGE_VERTEX) { pf = &L->fn[k]; break; }
        if (pf && lagfx_air_module_open(pf->bitcode, pf->bitcode_len, &mv) == LAGFX_OK && lagfx_air_stage_keys(mv, true, &vk)) have_keys = true;
    }
    (void)vb;
    long off = air_log_size();
    st = lagfx_air2spv_translate_module_ex(m, have_keys ? &vk : NULL, &spv, &spvn);
    if (st != LAGFX_OK || !spv) { air_log_first(off, err, sizeof err); verdict = "KNOWN-GAP"; snprintf(detail, sizeof detail, "stage=%s air=%zuB partner=%s: TRANSLATE refused (status %d): %s", stage_name(f), f->bitcode_len, pf ? pf->name : "-", (int)st, err[0] ? err : "(no log line)"); }
    else {
        spv_feat_t ft; spv_scan((const uint32_t *)(const void *)spv, spvn / 4u, &ft); lagfx_spv_undef_report_t ur; memset(&ur, 0, sizeof ur); lagfx_spv_undef_analyze(spv, spvn, &ur);
        int vr = spv_validate(spv, spvn, vmsg, sizeof vmsg);
        char feat[200]; snprintf(feat, sizeof feat, "subpass=%d(float %d) primitive_id=%d flat=%d undef_used=%u reach_ctl=%u reach_store=%u undef_defs=%u", ft.subpass, ft.subpass_float, ft.pid, ft.flat, ur.undef_used, ur.reach_branch + ur.reach_switch + ur.reach_select_cond, ur.reach_store, ur.undef_defs);
        if (vr == 1) { verdict = "KNOWN-GAP"; snprintf(detail, sizeof detail, "stage=%s air=%zuB spv=%zuB %s: spirv-val REJECTS: %s%s", stage_name(f), f->bitcode_len, spvn, feat, vmsg,
                                                       ft.subpass_float && !strncmp(f->name, "s3f_", 4) ? " [integer attachment read through a float32 SubpassData image]" : ""); }
        else { ok = true; snprintf(detail, sizeof detail, "stage=%s air=%zuB spv=%zuB %s spirv-val=%s", stage_name(f), f->bitcode_len, spvn, feat, vr == 0 ? "valid" : "n/a (no spirv-val)"); }
        if (f->stage == LAGFX_METALLIB_STAGE_FRAGMENT && !strcmp(f->name, "s3f_step_pid") && !ft.pid) { snprintf(detail + strlen(detail), sizeof detail - strlen(detail), " | [[primitive_id]] NOT mapped to a PrimitiveId built-in"); verdict = "KNOWN-GAP"; ok = false; }
    }
    tab_add_inv(id, verdict, "%s", detail);
    if (spv && spvn && !g_inv_info && record && spv_dis_wanted(f->name, !strcmp(verdict, "KNOWN-GAP"))) spv_dis_print(id, spv, spvn, 400);
    if (record) inv_set(L->variant, f->name, ok, strstr(detail, ": ") ? strstr(detail, ": ") + 2 : detail);
    free(spv); lagfx_air_module_free(m); if (mv) lagfx_air_module_free(mv);
}

static const char *const AIRREF_VARIANTS[] = { "s3_fill", "s3_cover", "s3_blend", "s3_sample", "s3_fbf", "s3_fbf_primid", "probe_s3_fbf" };
static void dump_text_file(const char *dir, const char *name, int max_lines) {
    char p[500]; snprintf(p, sizeof p, "%s/%s", dir, name); FILE *f = fopen(p, "r"); if (!f) { printf("  (%s not present)\n", name); return; }
    printf("---- %s ----\n", name); char line[700]; int n = 0; while (fgets(line, sizeof line, f) && n++ < max_lines) fputs(line, stdout); fclose(f);
}
static void airref_inventory(const char *dir) {
    printf("\n==== tier R inventory: Apple-compiled metallibs in %s ====\n", dir);
    dump_text_file(dir, "tool-versions.txt", 80); dump_text_file(dir, "status.tsv", 80); dump_text_file(dir, "air-fastmath.txt", 80);
    {   /* text AIR (llvm-dis output of the macOS job, <dir>/ll/): the functions whose translation is suspicious. LAGFX_AIRPATH_TEXT_AIR=0 turns it off. */
        const char *off = getenv("LAGFX_AIRPATH_TEXT_AIR");
        if (!off || *off != '0') { static const char *const LL[] = { "ll/s3_blend.macos.ll", "ll/s3_sample.macos.ll", "ll/s3_sample.ios.ll", "ll/s3_fbf.macos.ll" };
            for (size_t i = 0; i < sizeof LL / sizeof *LL; i++) dump_text_file(dir, LL[i], 1200); } }
    static const char *const TAGS[2] = { "macos", "ios" };
    for (size_t v = 0; v < sizeof AIRREF_VARIANTS / sizeof *AIRREF_VARIANTS; v++) for (int t = 0; t < 2; t++) {
        airlib_t L; if (!airlib_load(&L, dir, AIRREF_VARIANTS[v], TAGS[t])) { char id[100]; snprintf(id, sizeof id, "%s.%s", AIRREF_VARIANTS[v], TAGS[t]); tab_add("R", "xlate", id, "NOT-RUN", "no metallib in the artifact (compile or link failed for this SDK, or the SDK is not installed; see status.tsv)"); continue; }
        char h[65]; mr_sha256_hex(L.data, L.n, h);
        printf("%s.%s: %zu bytes sha256 %.16s, MTLB magic %s, %zu functions (extract status %d)\n", L.variant, L.tag, L.n, h, lagfx_metallib_has_magic(L.data, L.n) ? "yes" : "NO", L.nfn, (int)L.xst);
        if (L.xst != LAGFX_OK || !L.nfn) { char id[100]; snprintf(id, sizeof id, "%s.%s", L.variant, L.tag); tab_add("R", "xlate", id, "KNOWN-GAP", "metallib container parser refused the real Apple metallib (status %d)", (int)L.xst); }
        for (size_t k = 0; k < L.nfn; k++) inventory_function(&L, &L.fn[k], !strcmp(L.tag, "macos"));
        airlib_free(&L);
    }
}

/* loader self-check on genuinely Apple-produced metallibs that are in the repository (no artifact needed): extract + bitcode open must work; translation is only reported */
static void airref_selfcheck(void) {
    static const char *const F[3] = { "default.metallib", "triangle.metallib", "real_vtmts_compute_s23.metallib" };
    printf("\n==== loader self-check on Apple-produced metallibs of tests/fixtures (no artifact needed) ====\n");
    for (int i = 0; i < 3; i++) {
        size_t n = 0; uint8_t *d = fx(F[i], &n); if (!d) { printf("  %s: not present, skipped\n", F[i]); continue; }
        lagfx_metallib_function_t fn[64]; size_t nf = 0; lagfx_status_t st = lagfx_metallib_extract_functions(d, n, fn, 64, &nf); int opened = 0;
        if (st == LAGFX_OK) for (size_t k = 0; k < nf && k < 64; k++) { lagfx_air_module_t *m = NULL; if (lagfx_air_module_open(fn[k].bitcode, fn[k].bitcode_len, &m) == LAGFX_OK) { opened++; lagfx_air_module_free(m); } }
        bool good = st == LAGFX_OK && nf > 0 && opened == (int)(nf < 64 ? nf : 64) && lagfx_metallib_has_magic(d, n);
        printf("  %-34s %7zu B: extract status %d, %zu functions, %d bitcode modules opened -> %s\n", F[i], n, (int)st, nf, opened, good ? "OK" : "FAIL");
        if (!good) MR_FAIL("loader self-check: %s did not load (extract %d, %zu functions, %d opened)", F[i], (int)st, nf, opened);
        if (good) { airlib_t L; memset(&L, 0, sizeof L); snprintf(L.variant, sizeof L.variant, "fixture-%s", F[i]); snprintf(L.tag, sizeof L.tag, "apple"); L.nfn = nf < 64 ? nf : 64; memcpy(L.fn, fn, L.nfn * sizeof fn[0]);
            g_inv_info = true; for (size_t k = 0; k < L.nfn; k++) inventory_function(&L, &L.fn[k], false); g_inv_info = false; }
        tab_add("R", "selfcheck", F[i], good ? "OK" : "FAIL", "extract %d, %zu functions, %d opened", (int)st, nf, opened);
        if (good && !strcmp(F[i], "default.metallib")) {   /* the real Apple Blit*_A8 kernels use the macOS air.read_texture_2d layout (tex, sampler, coord, ...): translation + spirv-val MUST pass (was INFO-REFUSED before the operand-layout fix). Pixels are NOT compared. */
            for (size_t k = 0; k < nf && k < 64; k++) {
                if (strncmp(fn[k].name, "Blit", 4) || !strstr(fn[k].name, "_A8")) continue;
                lagfx_air_module_t *m = NULL; uint8_t *spv = NULL; size_t spvn = 0; char vmsg[300] = ""; int vr = -1; lagfx_status_t xs = LAGFX_ERR_INVALID_ARG;
                if (lagfx_air_module_open(fn[k].bitcode, fn[k].bitcode_len, &m) == LAGFX_OK) { xs = lagfx_air2spv_translate_module(m, &spv, &spvn); if (xs == LAGFX_OK && spv) vr = spv_validate(spv, spvn, vmsg, sizeof vmsg); lagfx_air_module_free(m); }
                bool ok = xs == LAGFX_OK && spv && vr != 1;
                tab_add("R", "selfcheck-xlate", fn[k].name, ok ? "OK" : "FAIL", "default.metallib (real Apple AIR, macOS layout of air.read_texture_2d): translate %d, spirv-val %s%s%s; translation + validity only, pixels NOT compared", (int)xs, vr == 0 ? "valid" : vr == 1 ? "REJECTS" : "n/a", vr == 1 ? ": " : "", vr == 1 ? vmsg : "");
                if (!ok) MR_FAIL("selfcheck: real Apple %s must translate and validate (translate %d, spirv-val %d: %s)", fn[k].name, (int)xs, vr, vmsg);
                free(spv);
            }
        }
        free(d);
    }
}

/* ---- guest-memory installation of a pipeline made of two real Apple functions ---- */
static uint32_t g_next_vpn, g_next_fn, g_next_pay;
static void air_guest_reset(void) { g_next_vpn = 32; g_next_fn = 40; g_next_pay = 0x1400; }
static void air_install_pipe(uint32_t pref, const lagfx_metallib_function_t *v, const lagfx_metallib_function_t *f, uint32_t natt, const mr_att_t *a) {
    size_t ln = 0; uint8_t *lib = make_metallib(v->bitcode, v->bitcode_len, f->bitcode, f->bitcode_len, v->name, f->name, &ln);   /* the resolver takes the FIRST function of each stage of a library: a two-function MTLB made of the real bitcode */
    uint32_t pages = (uint32_t)((ln + 0x3fffu) / 0x4000u), vpn = g_next_vpn; g_next_vpn += pages; assert(g_next_vpn <= NVPN);
    va_write((uint64_t)vpn << 14, lib, (uint32_t)ln); free(lib);
    uint32_t fnv = g_next_fn++, fnf = g_next_fn++; uint8_t h[20] = { 0 }; air_w64(h, (uint64_t)vpn << 14); air_w32(h + 8, (uint32_t)ln);
    uint64_t pay = VA_PAY + g_next_pay; g_next_pay += 0x300u; assert(g_next_pay <= 0x3f00u);
    va_write(pay, h, 20); entry(fnv, LAGFX_A64_OBJ_FUNCTION, 20, pay); entry(fnf, LAGFX_A64_OBJ_FUNCTION, 20, pay);
    uint8_t blob[512]; uint32_t bl = mr_pso_blob(blob, natt, a); air_w32(blob + 19, fnv); air_w32(blob + 25, fnf);
    va_write(pay + 0x20, blob, bl); entry(pref, LAGFX_A64_OBJ_SERIALIZED, bl, pay + 0x20);
}
static void air_cb_buf(uint32_t tag, uint32_t idx, uint32_t ref, uint64_t off) { uint8_t r[20]; uint32_t cnt = 1; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &ref, 4); memcpy(r + 12, &off, 8); cb_cmd(tag, r, 20); }
static long g_run_log_off;   /* log size at the start of the run: the first WARN/ERR line after it explains a refused pipeline / skipped draw */
static void air_resolver_note(lagfx_protocol_t *p, char *note, size_t cap) {
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run; __typeof__(p->diag2.exec.pipe) *Q = &p->diag2.exec.pipe;
    snprintf(note, cap, "exec: passes=%llu draws=%llu skipped=%llu submit_failed=%llu; REAL resolver: resolved=%llu resolve_failed=%llu air2spv=%llu [rf: no_blob %llu bad_tag %llu no_refs %llu no_lib %llu no_stage %llu module %llu translate %llu layout %llu vertex_res %llu bindings %llu missing_cap %llu]",
             (unsigned long long)R->passes, (unsigned long long)R->draws, (unsigned long long)R->draws_skipped, (unsigned long long)R->submit_failed, (unsigned long long)Q->resolved, (unsigned long long)Q->resolve_failed, (unsigned long long)Q->xlate_air2spv,
             (unsigned long long)Q->rf_no_blob, (unsigned long long)Q->rf_bad_tag, (unsigned long long)Q->rf_no_refs, (unsigned long long)Q->rf_no_lib, (unsigned long long)Q->rf_no_stage, (unsigned long long)Q->rf_module, (unsigned long long)Q->rf_translate,
             (unsigned long long)Q->rf_layout, (unsigned long long)Q->rf_vertex_res, (unsigned long long)Q->rf_bindings, (unsigned long long)Q->rf_missing_cap);
    char first[300]; air_log_first2(g_run_log_off, first, sizeof first, true);
    if (first[0] && (R->draws_skipped || R->submit_failed || !Q->resolved)) { size_t k = strlen(note); snprintf(note + k, cap - k, " first log line: %.250s", first); }
}

/* ================= t1blend, tier R (s3_blend.metal.txt through the real path) =================
 * Public definitions of the Apple harness, copied from tests/metal-ref-blend-lavapipe.c (the model must reproduce the manifest hash: model==manifest is checked by mr_case). */
static const uint8_t BL_S8[16][4] = { {0,0,0,0},{255,255,255,255},{255,0,0,128},{0,255,0,221},{0,0,255,1},{128,128,128,128},{200,100,50,254},{10,20,30,40},
    {255,128,0,255},{1,2,3,0},{64,191,32,96},{250,250,250,250},{17,34,51,68},{221,221,221,221},{127,129,255,127},{255,255,0,200} };
static const uint8_t BL_D8[16][4] = { {0,0,0,0},{255,255,255,255},{0,0,255,255},{21,21,21,255},{255,128,0,128},{100,150,200,50},{0,0,0,255},{255,0,0,1},
    {64,64,64,64},{200,200,200,200},{3,6,9,12},{250,5,128,254},{128,128,128,255},{90,60,30,255},{1,1,1,1},{240,200,160,120} };
static const float BL_SH[8][4] = { {0,0,0,0},{1,1,1,1},{0.5f,0.25f,0.125f,0.5f},{2,-0.5f,1.5f,0.75f},{0.875f,0.875f,0.875f,0.875f},{-1,0.5f,3,0.25f},{0.25f,0.5f,1,1},{4,4,4,0.5f} };
static const float BL_DH[8][4] = { {0,0,0,0},{1,1,1,1},{0.5f,0.5f,0.5f,0.5f},{-0.5f,2,1.5f,1},{0.125f,0.25f,0.375f,0.5f},{8,0.5f,-2,0.75f},{1,0,0,1},{0.0625f,0.9375f,0.5f,0.25f} };
static const float BL_BC[4] = { 0.25f, 0.5f, 0.75f, 0.125f };
static void bl_config(int i, int *sf, int *df, int *op) {
    static const int dsw[14] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14 };
    if (i < 15) { *sf = i; *df = 0; *op = 0; } else if (i < 29) { *sf = 0; *df = dsw[i - 15]; *op = 0; } else if (i < 34) { *sf = 1; *df = 1; *op = i - 29; }
    else if (i == 34) { *sf = 1; *df = 5; *op = 0; } else { *sf = 4; *df = 5; *op = 0; }
}
static double bl_fac(int f, int c, const double s[4], const double d[4], const double bc[4]) {
    switch (f) { case 0: return 0; case 1: return 1; case 2: return s[c]; case 3: return 1 - s[c]; case 4: return s[3]; case 5: return 1 - s[3]; case 6: return d[c]; case 7: return 1 - d[c];
        case 8: return d[3]; case 9: return 1 - d[3]; case 10: return c == 3 ? 1 : fmin(s[3], 1 - d[3]); case 11: return bc[c]; case 12: return 1 - bc[c]; case 13: return bc[3]; case 14: return 1 - bc[3]; }
    return 0;
}
static double bl_op(int op, double a, double b, double sf, double df) { switch (op) { case 0: return a * sf + b * df; case 1: return a * sf - b * df; case 2: return b * df - a * sf; case 3: return fmin(a, b); default: return fmax(a, b); } }
static void bl_tables(int half, float *S, float *D) { int n = half ? 8 : 16; for (int i = 0; i < n; i++) for (int c = 0; c < 4; c++) { S[i * 4 + c] = half ? BL_SH[i][c] : BL_S8[i][c] / 255.0f; D[i * 4 + c] = half ? BL_DH[i][c] : BL_D8[i][c] / 255.0f; } }
static size_t bl_model(int idx, int half, int bgra, uint8_t *out) {
    int sf, df, op, n = half ? 8 : 16; bl_config(idx, &sf, &df, &op);
    float S[64], D[64]; bl_tables(half, S, D); double bc[4] = { BL_BC[0], BL_BC[1], BL_BC[2], BL_BC[3] };
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
        double s[4], d[4], r[4];
        for (int c = 0; c < 4; c++) { s[c] = S[y * 4 + c]; d[c] = D[x * 4 + c]; }
        for (int c = 0; c < 4; c++) r[c] = bl_op(op, s[c], d[c], bl_fac(sf, c, s, d, bc), bl_fac(df, c, s, d, bc));
        if (half) { uint8_t *o = out + (size_t)(y * n + x) * 8; for (int c = 0; c < 4; c++) { uint16_t hh = mr_f16_from_double(r[c]); o[c * 2] = (uint8_t)hh; o[c * 2 + 1] = (uint8_t)(hh >> 8); } }
        else { uint8_t *o = out + (size_t)(y * n + x) * 4, v[4]; for (int c = 0; c < 4; c++) { double t = fmin(fmax(r[c], 0.0), 1.0) * 255.0; v[c] = (uint8_t)floor(t + 0.5); }
               if (bgra) { o[0] = v[2]; o[1] = v[1]; o[2] = v[0]; o[3] = v[3]; } else memcpy(o, v, 4); }
    }
    return (size_t)n * n * (half ? 8 : 4);
}
#define BL_TT 1u
#define BL_VBD 2u
#define BL_VBS 3u
#define BL_VBN 4u
#define BL_PRE 10u
#define BL_PBL 11u
static bool blend_R_run(const lagfx_metallib_function_t *vf, const lagfx_metallib_function_t *ff, uint32_t fmt, int idx, uint8_t *out, size_t nbytes, char *note, size_t notecap) {
    int half = fmt == 115, n = half ? 8 : 16, sf, df, op; bl_config(idx, &sf, &df, &op);
    if (g_mut == 1 && idx == 4) sf = 5;   /* mutation: the source factor of configuration 4 changes (the R rows must then differ) */
    g_run_log_off = air_log_size();
    lagfx_protocol_t *p = mr_proto(lagfx_a64_pipeline_resolve);
    air_guest_reset();
    float S[64], D[64]; bl_tables(half, S, D);
    static float vd[16 * 16 * 4], vs[16 * 16 * 4];   /* quad q = y*n + x: colour of the destination draw = D[x], of the source draw = S[y] (float4 per quad; the AIR vertex stage reads colors[vid / 6]) */
    for (int q = 0; q < n * n; q++) { memcpy(vd + q * 4, D + (q % n) * 4, 16); memcpy(vs + q * 4, S + (q / n) * 4, 16); }
    uint32_t nn = (uint32_t)n;
    mr_put_tex(BL_TT, VPN_TT, fmt, (uint32_t)n, (uint32_t)n, half ? 8u : 4u, NULL);
    mr_put_buf(BL_VBD, 24u, vd, (uint32_t)n * n * 16u); mr_put_buf(BL_VBS, 26u, vs, (uint32_t)n * n * 16u); mr_put_buf(BL_VBN, 28u, &nn, 4);
    mr_att_t a0 = MR_ATT(fmt), a1 = MR_ATT(fmt); a1.blend = 1; a1.sf = a1.saf = (uint32_t)sf; a1.df = a1.daf = (uint32_t)df; a1.op = a1.aop = (uint32_t)op;
    air_install_pipe(BL_PRE, vf, ff, 1, &a0); air_install_pipe(BL_PBL, vf, ff, 1, &a1);
    static const double z[4] = { 0, 0, 0, 0 };
    cb_reset(); cb_pass(BL_TT, 2, z); cb_viewport(n, n);
    cb_pipeline(BL_PRE); air_cb_buf(125, 0, BL_VBD, 0); air_cb_buf(125, 1, BL_VBN, 0); cb_draw(0, (uint32_t)n * n * 6);
    cb_pipeline(BL_PBL); cb_cmd(101, BL_BC, 16); air_cb_buf(125, 0, BL_VBS, 0); cb_draw(0, (uint32_t)n * n * 6);
    const uint32_t refs[6] = { BL_TT, BL_VBD, BL_VBS, BL_VBN, BL_PRE, BL_PBL }, fl[6] = { 2, 1, 1, 1, 0, 0 };
    mr_exec(p, 1, cb_finish(), refs, fl, 6);
    { struct timespec ts = { 0, 5 * 1000000 }; for (int i = 0; i < 4000 && lagfx_a64_exec_poll(p); i++) nanosleep(&ts, NULL); }
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    air_resolver_note(p, note, notecap);
    bool ok = R->draws == 2 && R->submit_failed == 0 && mr_readback(p, BL_TT, out, nbytes);
    mr_done(p);
    return ok;
}
/* Pixel grids of one channel (Apple data's model value | lagfx result), rows top to bottom: shows WHICH rows / columns of a differing t1blend case are wrong (run 49082906960 reported only the first differing element). */
static void blend_grid(const char *id, const uint8_t *model, const uint8_t *got, int n, int half, int bgra, int ch) {
    int bpp = half ? 8 : 4, cb = half ? 2 : 1, c = ch; (void)bgra;
    printf("  grid %s memory channel %d (%s): row | Apple(model) | lagfx\n", id, ch, half ? "f16 bits" : "u8");
    for (int y = 0; y < n; y++) {
        char a[300] = "", b[300] = ""; size_t la = 0, lb = 0;
        for (int x = 0; x < n; x++) { const uint8_t *m = model + (size_t)(y * n + x) * bpp + c * cb, *g = got + (size_t)(y * n + x) * bpp + c * cb;
            if (half) { la += (size_t)snprintf(a + la, sizeof a - la, "%04x ", m[0] | (m[1] << 8)); lb += (size_t)snprintf(b + lb, sizeof b - lb, "%04x ", g[0] | (g[1] << 8)); }
            else { la += (size_t)snprintf(a + la, sizeof a - la, "%02x ", m[0]); lb += (size_t)snprintf(b + lb, sizeof b - lb, "%02x ", g[0]); } }
        printf("   %2d | %s| %s\n", y, a, b);
    }
}
/* Single-quad probe of s3b_vertex / s3b_fragment (rgba8, 16 x 16, blend off): draws ONLY quad q (vertices 6q .. 6q+5) with colours[q] = (q/255, 1, 0, 1) and reports which pixels light up and with which q. If the
 * result of t1blend is "Apple's picture moved one row down" this separates a geometry offset (quad q lands at row q/16 + 1, colour q) from a colour-index offset (quad q lands at row q/16, colour q - 16). */
static bool blend_probe_run(const lagfx_metallib_function_t *vf, const lagfx_metallib_function_t *ff, unsigned q, uint8_t *out, char *note, size_t notecap) {
    g_run_log_off = air_log_size();
    lagfx_protocol_t *p = mr_proto(lagfx_a64_pipeline_resolve); air_guest_reset();
    static float vd[256 * 4]; for (int i = 0; i < 256; i++) { vd[i * 4] = (float)i / 255.0f; vd[i * 4 + 1] = 1.0f; vd[i * 4 + 2] = 0.0f; vd[i * 4 + 3] = 1.0f; }
    uint32_t nn = 16;
    mr_put_tex(BL_TT, VPN_TT, 70, 16, 16, 4, NULL); mr_put_buf(BL_VBD, 24u, vd, sizeof vd); mr_put_buf(BL_VBN, 28u, &nn, 4);
    mr_att_t a0 = MR_ATT(70); air_install_pipe(BL_PRE, vf, ff, 1, &a0);
    static const double z[4] = { 0, 0, 0, 0 };
    cb_reset(); cb_pass(BL_TT, 2, z); cb_viewport(16, 16); cb_pipeline(BL_PRE); air_cb_buf(125, 0, BL_VBD, 0); air_cb_buf(125, 1, BL_VBN, 0); cb_draw(6u * q, 6);
    const uint32_t refs[4] = { BL_TT, BL_VBD, BL_VBN, BL_PRE }, fl[4] = { 2, 1, 1, 0 };
    mr_exec(p, 1, cb_finish(), refs, fl, 4);
    { struct timespec ts = { 0, 5 * 1000000 }; for (int i = 0; i < 4000 && lagfx_a64_exec_poll(p); i++) nanosleep(&ts, NULL); }
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run; air_resolver_note(p, note, notecap);
    bool ok = R->draws == 1 && R->submit_failed == 0 && mr_readback(p, BL_TT, out, 1024);
    mr_done(p); return ok;
}
static void blend_probe(const lagfx_metallib_function_t *vf, const lagfx_metallib_function_t *ff) {
    static const unsigned QS[] = { 0, 5, 16, 17, 100, 255 };
    puts("\n---- t1blend single-quad probe (rgba8 16x16, blend off, one quad per run; quad q expected at pixel (q%16, q/16) with red = q) ----");
    for (size_t i = 0; i < sizeof QS / sizeof *QS; i++) {
        unsigned q = QS[i]; uint8_t got[1024]; char note[700], id[64], det[330]; memset(got, 0xee, sizeof got); snprintf(id, sizeof id, "probe-quad-%u", q);
        if (!blend_probe_run(vf, ff, q, got, note, sizeof note)) { printf("  %s: executor/resolver did not complete [%s]\n", id, note); tab_add("R", "t1blend-probe", id, "INFO", "did not complete: %s", note); continue; }
        int lit = 0; size_t k = 0; det[0] = 0; int fx = -1, fy = -1, fr = -1;
        for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) { const uint8_t *px = got + (size_t)(y * 16 + x) * 4; if (px[3] == 0) continue;
            if (!lit) { fx = x; fy = y; fr = px[0]; }
            lit++;
            if (k < sizeof det - 24) k += (size_t)snprintf(det + k, sizeof det - k, "(%d,%d):r=%u ", x, y, px[0]); }
        if (lit == 0) snprintf(det, sizeof det, "nothing drawn");
        char verdict[200] = ""; if (lit >= 1) snprintf(verdict, sizeof verdict, "first lit pixel offset from expected: dx=%d dy=%d, colour index read = %d (expected %u, i.e. colour offset %d)", fx - (int)(q % 16), fy - (int)(q / 16), fr, q, fr - (int)q);
        printf("  %s: %d pixel(s) lit: %s | %s\n", id, lit, det, verdict);
        tab_add("R", "t1blend-probe", id, "INFO", "%d lit: %s | %s", lit, det, verdict);
    }
}
static void airref_blend(const char *dir) {
    static const struct { const char *name; uint32_t fmt; int bgra, half; } F[3] = { { "rgba8", 70, 0, 0 }, { "bgra8", 80, 1, 0 }, { "rgba16f", 115, 0, 1 } };
    static mr_stats_t st[3] = { { .name = "t1blend rgba8unorm   R Apple AIR" }, { .name = "t1blend bgra8unorm   R Apple AIR" }, { .name = "t1blend rgba16float R Apple AIR" } };
    static const char *const need[2] = { "s3b_vertex", "s3b_fragment" };
    const char *why = dir ? inv_need("s3_blend", need, 2) : "LAGFX_AIRREF_DIR not set (needs the macOS CI artifact)";
    airlib_t L; bool have = false; const lagfx_metallib_function_t *vf = NULL, *ff = NULL;
    if (!why) { have = airlib_load(&L, dir, "s3_blend", "macos"); if (have) { vf = airlib_fn(&L, "s3b_vertex"); ff = airlib_fn(&L, "s3b_fragment"); } if (!vf || !ff) why = "s3b_vertex / s3b_fragment not found in s3_blend.macos.metallib"; }
    bool gap = why && dir && (strstr(why, "REJECTS") || strstr(why, "refused") || strstr(why, "TRANSLATE") || strstr(why, "NOT mapped"));
    bool stop = false;
    for (int f = 0; f < 3; f++) for (int idx = 0; idx < 36; idx++) {
        if (F[f].bgra && idx < 29) continue;
        int sf, df, op; bl_config(idx, &sf, &df, &op); char id[96]; snprintf(id, sizeof id, "blend-%s-c%02d-s%d-d%d-o%d", F[f].name, idx, sf, df, op);
        if (why || stop) { tab_add("R", "t1blend", id, gap ? "KNOWN-GAP" : "NOT-RUN", "%s", why ? why : "an earlier t1blend R case could not run through the real resolver (same cause)"); continue; }
        uint8_t mdl[1024], got[1024]; memset(got, 0xee, sizeof got); char note[700]; size_t nb = bl_model(idx, F[f].half, F[f].bgra, mdl);
        printf("-- %s  R\n", id);
        if (!blend_R_run(vf, ff, F[f].fmt, idx, got, nb, note, sizeof note)) { printf("  R  executor/resolver did not complete [%s]\n", note); tab_add("R", "t1blend", id, "KNOWN-GAP", "real resolver / executor did not produce a result: %s", note); stop = true; continue; }
        printf("  R  Apple-compiled AIR  [%s]\n", note); tab_case("R", &st[f], "t1blend", id, mdl, got, nb, note);
        if (idx == 1 || idx == 16 || idx == 29) { blend_grid(id, mdl, got, F[f].half ? 8 : 16, F[f].half, F[f].bgra, 0); blend_grid(id, mdl, got, F[f].half ? 8 : 16, F[f].half, F[f].bgra, 3); }
    }
    for (int f = 0; f < 3; f++) mr_summary(&st[f]);
    if (have && !why && vf && ff && !stop) blend_probe(vf, ff);
    if (have) airlib_free(&L);
}

/* ================= t5fbfetch, tier R (s3_fbf.metal.txt; integer [[color(n)]] inputs) ================= */
#define FB_T0 1u
#define FB_T1 2u
#define FB_B0 3u
#define FB_B32 4u
enum { FP_INIT = 10, FP_STEP, FP_STEP_INST, FP_STEP_PID, FP_INIT2, FP_STEP_MRT };
static uint32_t fb_model_v(int c1) { uint32_t v = 1; for (int i = 0; i < 64; i++) v = v * 3u + (uint32_t)(i + 1) + (c1 ? 7u : 0u); return v; }
typedef struct { const lagfx_metallib_function_t *vprims, *vinst, *init, *step, *pid, *init2, *mrt; } fb_fns_t;
static bool fb_R_run(const fb_fns_t *F, int kind, uint8_t *t0, uint8_t *t1, char *note, size_t notecap) {   /* kind 0 prims, 1 instances, 2 two draws, 3 primitive id, 4 two targets */
    g_run_log_off = air_log_size();
    lagfx_protocol_t *p = mr_proto(lagfx_a64_pipeline_resolve); air_guest_reset();
    const bool mrt = kind == 4;
    mr_put_tex(FB_T0, 20u, 53, 8, 8, 4, NULL); if (mrt) mr_put_tex(FB_T1, 21u, 103, 8, 8, 8, NULL);
    uint32_t b0 = 0, b32 = 32; mr_put_buf(FB_B0, 24u, &b0, 4); mr_put_buf(FB_B32, 26u, &b32, 4);
    mr_att_t a1[1] = { MR_ATT(53) }, a2[2] = { MR_ATT(53), MR_ATT(103) }, am[2] = { MR_ATT(53), MR_ATT(103) }; am[1].mask = 0;
    if (kind == 0 || kind == 1 || kind == 2) { air_install_pipe(FP_INIT, F->vprims, F->init, 1, a1); air_install_pipe(FP_STEP, F->vprims, F->step, 1, a1); if (kind == 1) air_install_pipe(FP_STEP_INST, F->vinst, F->step, 1, a1); }
    if (kind == 3) { air_install_pipe(FP_INIT, F->vprims, F->init, 1, a1); air_install_pipe(FP_STEP_PID, F->vprims, F->pid, 1, a1); }
    if (mrt) { air_install_pipe(FP_INIT2, F->vprims, F->init2, 2, a2); air_install_pipe(FP_STEP_MRT, F->vprims, F->mrt, 2, am); }
    static const double z[4] = { 0, 0, 0, 0 };
    cb_reset();
    if (mrt) { const uint32_t rf[2] = { FB_T0, FB_T1 }; const uint16_t ld[2] = { 2, 2 }; const double cl[2][4] = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } }; cb_pass_n(rf, ld, cl); } else cb_pass(FB_T0, 2, z);
    cb_viewport(8, 8); air_cb_buf(125, 0, FB_B0, 0);
    cb_pipeline(mrt ? FP_INIT2 : FP_INIT); cb_draw(0, 3);
    switch (kind) {
    case 0: cb_pipeline(FP_STEP); cb_draw(0, g_mut == 1 ? 189 : 192); break;
    case 1: cb_pipeline(FP_STEP_INST); cb_draw_inst(0, 3, 64, 3); break;
    case 2: cb_pipeline(FP_STEP); cb_draw(0, 96); air_cb_buf(125, 0, FB_B32, 0); cb_draw(0, 96); break;   /* the Apple harness passes base 0 then 32 through setVertexBytes, vertexStart 0 both times */
    case 3: cb_pipeline(FP_STEP_PID); cb_draw(0, 192); break;
    default: cb_pipeline(FP_STEP_MRT); cb_draw(0, 192); break;
    }
    uint32_t rl[10], fll[10], nr = 0;
    rl[nr] = FB_T0; fll[nr++] = 2; if (mrt) { rl[nr] = FB_T1; fll[nr++] = 2; } rl[nr] = FB_B0; fll[nr++] = 1; rl[nr] = FB_B32; fll[nr++] = 1;
    for (uint32_t r = FP_INIT; r <= FP_STEP_MRT; r++) { rl[nr] = r; fll[nr++] = 0; }   /* refs that were not installed are empty entries: the executor ignores them */
    mr_exec(p, 1, cb_finish(), rl, fll, nr);
    { struct timespec ts = { 0, 5 * 1000000 }; for (int i = 0; i < 4000 && lagfx_a64_exec_poll(p); i++) nanosleep(&ts, NULL); }
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run; air_resolver_note(p, note, notecap);
    memset(t0, 0xee, 256); if (mrt) memset(t1, 0xee, 512);
    bool ok = R->submit_failed == 0 && R->draws_skipped == 0 && R->draws >= 2 && mr_readback(p, FB_T0, t0, 256) && (!mrt || mr_readback(p, FB_T1, t1, 512));
    mr_done(p); return ok;
}
static void airref_fbfetch(const char *dir) {
    static const char *const N_STEP[] = { "s3f_vtx_prims", "s3f_init", "s3f_step" }, *const N_INST[] = { "s3f_vtx_prims", "s3f_vtx_inst", "s3f_init", "s3f_step" },
        *const N_PID[] = { "s3f_vtx_prims", "s3f_init", "s3f_step_pid" }, *const N_MRT[] = { "s3f_vtx_prims", "s3f_init2", "s3f_step_mrt" };
    static const struct { const char *id; int kind; const char *const *need; size_t nn; const char *variant2; } C[] = {
        { "fbfetch-prims", 0, N_STEP, 3, NULL }, { "fbfetch-instances", 1, N_INST, 4, NULL }, { "fbfetch-two-draws", 2, N_STEP, 3, NULL },
        { "fbfetch-prims-primitive-id", 3, N_PID, 3, "s3_fbf_primid" }, { "fbfetch-mrt-c0", 4, N_MRT, 3, NULL }, { "fbfetch-mrt-c1", 4, N_MRT, 3, NULL } };
    static mr_stats_t st = { .name = "t5fbfetch R Apple AIR" };
    airlib_t L, L2; bool h1 = dir && airlib_load(&L, dir, "s3_fbf", "macos"), h2 = dir && airlib_load(&L2, dir, "s3_fbf_primid", "macos");
    uint32_t m0[64], m1[64], mm[128]; for (int i = 0; i < 64; i++) m0[i] = fb_model_v(0), m1[i] = fb_model_v(1), mm[2 * i] = 7, mm[2 * i + 1] = 9;
    bool fetch_ok = g_dev->vk && lagfx_vk_fetch_capable(g_dev->vk);
    uint8_t t0[256], t1[512]; char note[700]; bool ran_mrt = false, mrt_ok = false; bool stop = false;
    for (unsigned i = 0; i < sizeof C / sizeof *C; i++) {
        const char *why = dir ? inv_need(C[i].variant2 ? C[i].variant2 : "s3_fbf", C[i].need, C[i].nn) : "LAGFX_AIRREF_DIR not set (needs the macOS CI artifact)";
        if (!why && C[i].variant2) why = inv_need("s3_fbf", N_STEP, 3);
        if (!why && !fetch_ok) why = "device has no local read / fetch capability";
        bool gap = why && dir && !strstr(why, "not in the artifact") && !strstr(why, "no local read") && !strstr(why, "not set");
        if (why || stop) { tab_add("R", "t5fbfetch", C[i].id, gap ? "KNOWN-GAP" : "NOT-RUN", "%s", why ? why : "an earlier t5fbfetch R case could not run through the real resolver"); continue; }
        const airlib_t *A = &L, *B = C[i].variant2 ? &L2 : &L; fb_fns_t F = { airlib_fn(A, "s3f_vtx_prims"), airlib_fn(A, "s3f_vtx_inst"), airlib_fn(A, "s3f_init"), airlib_fn(A, "s3f_step"), airlib_fn(B, "s3f_step_pid"), airlib_fn(A, "s3f_init2"), airlib_fn(A, "s3f_step_mrt") };
        printf("-- %s  R\n", C[i].id);
        if (C[i].kind == 4) { if (!ran_mrt) { ran_mrt = true; mrt_ok = fb_R_run(&F, 4, t0, t1, note, sizeof note); }
            if (!mrt_ok) { printf("  R  executor/resolver did not complete [%s]\n", note); tab_add("R", "t5fbfetch", C[i].id, "KNOWN-GAP", "real resolver / executor did not produce a result: %s", note); continue; }
            printf("  R  Apple-compiled AIR  [%s]\n", note);
            if (!strcmp(C[i].id, "fbfetch-mrt-c0")) tab_case("R", &st, "t5fbfetch", C[i].id, (const uint8_t *)m1, t0, 256, note); else tab_case("R", &st, "t5fbfetch", C[i].id, (const uint8_t *)mm, t1, 512, note);
            continue; }
        if (!fb_R_run(&F, C[i].kind, t0, t1, note, sizeof note)) { printf("  R  executor/resolver did not complete [%s]\n", note); tab_add("R", "t5fbfetch", C[i].id, "KNOWN-GAP", "real resolver / executor did not produce a result: %s", note); continue; }
        printf("  R  Apple-compiled AIR  [%s]\n", note); tab_case("R", &st, "t5fbfetch", C[i].id, (const uint8_t *)m0, t0, 256, note);
    }
    (void)stop; mr_summary(&st);
    if (h1) airlib_free(&L);
    if (h2) airlib_free(&L2);
}

/* sampling / texture view/read: inventory only (see the header comment) */
static void airref_sampling_rows(const char *dir) {
    static const char *const cases[] = { "s3_sample:s3s_kernel (t3sample sample() and read(): compute kernel)", "s3_blend:s3r_fragment (t2bring ring replica: fragment texture sample)" };
    for (size_t i = 0; i < 2; i++) {
        const char *sep = strchr(cases[i], ':'); char variant[40]; snprintf(variant, sizeof variant, "%.*s", (int)(sep - cases[i]), cases[i]);
        char fn[40]; snprintf(fn, sizeof fn, "%s", sep + 1); char *sp = strchr(fn, ' '); if (sp) *sp = 0;
        const char *one[1] = { fn }; const char *why = dir ? inv_need(variant, one, 1) : "LAGFX_AIRREF_DIR not set (needs the macOS CI artifact)";
        tab_add("R", "sampling", cases[i], why ? (dir && strstr(why, "not in the artifact") ? "NOT-RUN" : (dir ? "KNOWN-GAP" : "NOT-RUN")) : "OK",
                "%s", why ? why : "translated + spirv-val valid (translation level only: no pixel / buffer comparison in this harness, the Apple t3sample data is produced by a compute dispatch)");
    }
}
#endif
