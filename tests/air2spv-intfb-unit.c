/* Integer stage interface + integer framebuffer fetch of REAL Apple AIR (Henge RefTest s3_fbf: s3f_vtx_prims / s3f_vtx_inst / s3f_step / s3f_step_mrt / s3f_step_pid). Each translation fix of
 * docs/air-real-apple-first-run-triage-2026-12.md finding 2 adds its own checks below; every check validates the translated module with spirv-val AND inspects the SPIR-V structure, so a
 * float32 substitution of integer data or an OpUndef stand-in cannot pass. Fixtures: tests/fixtures/metalref-air/*_apple.ll (hand-transcribed from the Apple text AIR in the CI log
 * run 49087856189, NOT Apple bitcode). spirv-val missing -> structural checks only, exit 77 at the end. SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include "air/bitcode_reader.h"
#include "air2spv/translate.h"

#ifndef SRCDIR
#define SRCDIR "."
#endif
#define MAXID 4096u
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); g_fail++; } else { printf("ok:   " __VA_ARGS__); printf("\n"); } } while (0)
static int g_fail, g_skip_val;

static uint8_t *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb"); if (!f) return NULL; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *b = malloc((size_t)sz); if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; } fclose(f); *n = (size_t)sz; return b;
}
typedef struct { uint8_t *spv; size_t bytes; lagfx_stage_keys_t keys; bool ok; } xl_t;
static xl_t xlate(const char *name, const lagfx_stage_keys_t *vso, bool want_keys) {
    xl_t r; memset(&r, 0, sizeof r);
    char path[512]; snprintf(path, sizeof path, SRCDIR "/fixtures/metalref-air/%s", name);
    size_t n = 0; uint8_t *air = slurp(path, &n); if (!air) { printf("missing fixture %s\n", path); exit(1); }
    lagfx_air_module_t *m = NULL; if (lagfx_air_module_open(air, n, &m) != LAGFX_OK || !m) { printf("fixture %s does not parse\n", name); exit(1); }
    if (want_keys) lagfx_air_stage_keys(m, true, &r.keys);
    r.ok = lagfx_air2spv_translate_module_ex(m, vso, &r.spv, &r.bytes) == LAGFX_OK && r.spv && r.bytes >= 20u;
    lagfx_air_module_free(m); free(air); return r;
}
/* 0 valid, 1 rejected (msg = first line), -1 spirv-val missing */
static int run_val(const void *spv, size_t bytes, char *msg, size_t msgn) {
    char tmpl[] = "/tmp/intfb-unit-XXXXXX"; int fd = mkstemp(tmpl); if (fd < 0) return -1;
    if (write(fd, spv, bytes) != (ssize_t)bytes) { close(fd); unlink(tmpl); return -1; } close(fd);
    char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.2 %s 2>&1", tmpl);
    FILE *p = popen(cmd, "r"); int rc = -1; msg[0] = 0;
    if (p) { char line[512] = ""; if (fgets(line, sizeof line, p)) { snprintf(msg, msgn, "%s", line); size_t l = strlen(msg); if (l && msg[l - 1] == '\n') msg[l - 1] = 0; }
             int st = pclose(p); rc = (st == -1 || !WIFEXITED(st) || WEXITSTATUS(st) == 127) ? -1 : WEXITSTATUS(st) == 0 ? 0 : 1; }
    unlink(tmpl); return rc;
}
static void check_valid(const char *what, const xl_t *x) {
    char msg[512]; int v = run_val(x->spv, x->bytes, msg, sizeof msg);
    if (v < 0) { g_skip_val = 1; printf("skip: spirv-val not available (%s)\n", what); return; }
    CHECK(v == 0, "%s: spirv-val vulkan1.2 %s%s%s", what, v ? "REJECTS: " : "valid", v ? msg : "", "");
}
/* ---- SPIR-V index ---- */
enum { OP_TYPE_INT = 21, OP_TYPE_FLOAT = 22, OP_TYPE_VECTOR = 23, OP_TYPE_POINTER = 32, OP_VARIABLE = 59, OP_DECORATE = 71, SC_INPUT = 1, SC_OUTPUT = 3, DEC_BUILTIN = 11, DEC_FLAT = 14, DEC_LOCATION = 30 };
typedef struct { uint32_t op[MAXID], w1[MAXID], w2[MAXID], sc[MAXID], ptee[MAXID], loc[MAXID], flat[MAXID], builtin[MAXID]; } idx_t;
static void build_idx(const uint32_t *w, size_t nw, idx_t *x) {
    memset(x, 0, sizeof *x); for (uint32_t i = 0; i < MAXID; i++) { x->loc[i] = x->builtin[i] = 0xffffffffu; }
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break;
        if (op == OP_TYPE_INT && w[i + 1] < MAXID) { x->op[w[i + 1]] = op; x->w1[w[i + 1]] = w[i + 2]; x->w2[w[i + 1]] = w[i + 3]; }
        else if (op == OP_TYPE_FLOAT && w[i + 1] < MAXID) { x->op[w[i + 1]] = op; x->w1[w[i + 1]] = w[i + 2]; }
        else if (op == OP_TYPE_VECTOR && w[i + 1] < MAXID) { x->op[w[i + 1]] = op; x->w1[w[i + 1]] = w[i + 2]; x->w2[w[i + 1]] = w[i + 3]; }
        else if (op == OP_TYPE_POINTER && w[i + 1] < MAXID) { x->op[w[i + 1]] = op; x->sc[w[i + 1]] = w[i + 2]; x->ptee[w[i + 1]] = w[i + 3]; }
        else if (op == OP_VARIABLE && w[i + 2] < MAXID) { x->op[w[i + 2]] = op; x->w1[w[i + 2]] = w[i + 1]; x->sc[w[i + 2]] = w[i + 3]; }
        else if (op == OP_DECORATE && w[i + 1] < MAXID) { uint32_t id = w[i + 1];
            if (w[i + 2] == DEC_LOCATION) x->loc[id] = w[i + 3]; else if (w[i + 2] == DEC_BUILTIN) x->builtin[id] = w[i + 3]; else if (w[i + 2] == DEC_FLAT) x->flat[id] = 1; }
        i += wc; }
}
/* variable id of the `sc` (SC_INPUT / SC_OUTPUT) variable at Location `loc`; 0 = none */
static uint32_t var_at(const idx_t *x, uint32_t sc, uint32_t loc) {
    for (uint32_t i = 1; i < MAXID; i++) if (x->op[i] == OP_VARIABLE && x->sc[i] == sc && x->loc[i] == loc) return i; return 0;
}
/* pointee type id of variable v */
static uint32_t var_ty(const idx_t *x, uint32_t v) { uint32_t p = x->w1[v]; return p < MAXID && x->op[p] == OP_TYPE_POINTER ? x->ptee[p] : 0; }
static bool is_uint32(const idx_t *x, uint32_t t) { return t && x->op[t] == OP_TYPE_INT && x->w1[t] == 32u; }

/* ---- step 1: an integer vertex output member keeps its integer type ---- */
static void step1(void) {
    static const char *const fx[] = { "s3f_vtx_prims_apple.air.bc", "s3f_vtx_inst_apple.air.bc" };
    for (int k = 0; k < 2; k++) {
        xl_t v = xlate(fx[k], NULL, false);
        CHECK(v.ok, "step1 %s translates", fx[k]);
        if (!v.ok) continue;
        static idx_t x; build_idx((const uint32_t *)(const void *)v.spv, v.bytes / 4u, &x);
        uint32_t o1 = var_at(&x, SC_OUTPUT, 1), o0 = var_at(&x, SC_OUTPUT, 0);
        CHECK(o1 && is_uint32(&x, var_ty(&x, o1)), "step1 %s: Output Location 1 (uint tag) is a 32-bit integer variable, not v4float", fx[k]);
        CHECK(o0 && x.op[var_ty(&x, o0)] == OP_TYPE_VECTOR, "step1 %s: Output Location 0 (position copy) stays a float vector", fx[k]);
        check_valid(fx[k], &v); free(v.spv);
    }
}
/* ---- step 2: an integer fragment stage-in is a Flat Location Input (not OpUndef) ---- */
static void step2(void) {
    xl_t v = xlate("s3f_vtx_prims_apple.air.bc", NULL, true);
    xl_t f = xlate("s3f_tagout.air.bc", &v.keys, false);
    CHECK(v.ok && f.ok, "step2 vertex + s3f_tagout fragment translate");
    if (!v.ok || !f.ok) return;
    static idx_t x; build_idx((const uint32_t *)(const void *)f.spv, f.bytes / 4u, &x);
    uint32_t i1 = var_at(&x, SC_INPUT, 1);
    CHECK(i1 && is_uint32(&x, var_ty(&x, i1)), "step2 fragment Input Location 1 (uint tag, the vertex output's Location) is a 32-bit integer variable");
    CHECK(i1 && x.flat[i1], "step2 that Input is decorated Flat");
    /* the tag must come from the Input: an OpLoad of that variable exists (the lane-1..3 / poison OpUndef of the insertelement constant is unrelated) */
    { const uint32_t *w = (const uint32_t *)(const void *)f.spv; size_t nw = f.bytes / 4u; unsigned nl = 0;
      for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break; if (op == 61u && wc >= 4u && i1 && w[i + 3] == i1) nl++; i += wc; }
      CHECK(nl >= 1u, "step2 the Location-1 Input is loaded (%u OpLoad)", nl); }
    check_valid("s3f_tagout", &f);
    free(v.spv); free(f.spv);
}
/* ---- step 3: Metal's air.flat becomes the Flat decoration (also for a float varying) ---- */
static void step3(void) {
    xl_t v = xlate("flatf_vtx.air.bc", NULL, true);
    xl_t ff = xlate("flatf_fs.air.bc", &v.keys, false), sf = xlate("smoothf_fs.air.bc", &v.keys, false);
    CHECK(v.ok && ff.ok && sf.ok, "step3 flatf_vtx / flatf_fs / smoothf_fs translate");
    if (!v.ok || !ff.ok || !sf.ok) return;
    static idx_t x;
    build_idx((const uint32_t *)(const void *)ff.spv, ff.bytes / 4u, &x);
    uint32_t a = var_at(&x, SC_INPUT, 1);
    CHECK(a && x.op[var_ty(&x, a)] == OP_TYPE_FLOAT && x.flat[a], "step3 `flat float` stage-in (air.flat) is a float Input at Location 1 decorated Flat");
    check_valid("flatf_fs", &ff);
    build_idx((const uint32_t *)(const void *)sf.spv, sf.bytes / 4u, &x);
    a = var_at(&x, SC_INPUT, 1);
    CHECK(a && x.op[var_ty(&x, a)] == OP_TYPE_FLOAT && !x.flat[a], "step3 control: the same float stage-in WITHOUT air.flat is not decorated Flat");
    check_valid("smoothf_fs", &sf);
    free(v.spv); free(ff.spv); free(sf.spv);
}
/* ---- step 4: integer framebuffer fetch reads an integer-typed SubpassData input attachment ---- */
enum { OP_TYPE_IMAGE = 25 };
/* sampled-type opcode / signedness of the (first) SubpassData OpTypeImage; 0 = none */
static uint32_t subpass_sampled(const uint32_t *w, size_t nw, const idx_t *x, uint32_t *sign, unsigned *n_img) {
    uint32_t r = 0; *sign = 0; *n_img = 0;
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break;
        if (op == OP_TYPE_IMAGE && wc >= 9u && w[i + 3] == 6u && w[i + 2] < MAXID) { (*n_img)++; if (!r) { r = x->op[w[i + 2]]; *sign = x->w2[w[i + 2]]; } }
        i += wc; }
    return r;
}
static unsigned count_op(const uint32_t *w, size_t nw, uint32_t opc) { unsigned n = 0; for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break; if (op == opc) n++; i += wc; } return n; }
static void step4(void) {
    static const struct { const char *fs; uint32_t sign; unsigned nsub; const char *what; } C[] = {
        { "s3f_step_apple.air.bc", 0, 1, "s3f_step (uint4 [[color(0)]])" }, { "s3f_step_mrt_apple.air.bc", 0, 1, "s3f_step_mrt (two uint4 fetches)" }, { "s3f_step_sint.air.bc", 1, 1, "s3f_step_sint (int4 [[color(0)]])" } };
    xl_t v = xlate("s3f_vtx_prims_apple.air.bc", NULL, true);
    for (unsigned k = 0; k < 3; k++) {
        xl_t f = xlate(C[k].fs, &v.keys, false);
        CHECK(f.ok, "step4 %s translates", C[k].what); if (!f.ok) continue;
        const uint32_t *w = (const uint32_t *)(const void *)f.spv; size_t nw = f.bytes / 4u;
        static idx_t x; build_idx(w, nw, &x);
        uint32_t sg, ni; uint32_t sop = subpass_sampled(w, nw, &x, &sg, &ni);
        CHECK(sop == OP_TYPE_INT && sg == C[k].sign && ni == C[k].nsub, "step4 %s: SubpassData sampled type is %s integer (%u image type(s))", C[k].what, C[k].sign ? "SIGNED" : "unsigned", ni);
        CHECK(count_op(w, nw, 124u) == (C[k].sign ? 1u : 0u), "step4 %s: OpBitcast count %u (signed read -> signless uint vector only for int4)", C[k].what, count_op(w, nw, 124u));
        check_valid(C[k].what, &f); free(f.spv);
    }
    free(v.spv);
}
/* ---- step 5: [[primitive_id]] -> BuiltIn PrimitiveId (Flat, Capability Geometry) ---- */
static void step5(void) {
    xl_t v = xlate("s3f_vtx_prims_apple.air.bc", NULL, true);
    xl_t f = xlate("s3f_step_pid_apple.air.bc", &v.keys, false);
    CHECK(v.ok && f.ok, "step5 s3f_step_pid translates"); if (!v.ok || !f.ok) return;
    const uint32_t *w = (const uint32_t *)(const void *)f.spv; size_t nw = f.bytes / 4u;
    static idx_t x; build_idx(w, nw, &x);
    uint32_t pid = 0; for (uint32_t i = 1; i < MAXID; i++) if (x.op[i] == OP_VARIABLE && x.sc[i] == SC_INPUT && x.builtin[i] == 7u) pid = i;
    CHECK(pid && is_uint32(&x, var_ty(&x, pid)) && x.flat[pid], "step5 an Input uint variable decorated BuiltIn PrimitiveId + Flat exists");
    unsigned geo = 0, nl = 0;
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break; if (op == 17u && w[i + 1] == 2u) geo++; if (op == 61u && pid && w[i + 3] == pid) nl++; i += wc; }
    CHECK(geo == 1u, "step5 OpCapability Geometry declared once (%u)", geo);
    CHECK(nl >= 1u, "step5 the PrimitiveId input is loaded (%u OpLoad)", nl);
    check_valid("s3f_step_pid", &f);
    free(v.spv); free(f.spv);
}
static void step1_refuse(void) {
    xl_t v = xlate("iface_vtx_i16.air.bc", NULL, false);
    CHECK(!v.ok, "step1 a 16-bit integer vertex output member is REFUSED (not retyped float4, not undefined)");
    free(v.spv);
}
int main(void) {
    step1(); step1_refuse(); step2(); step3(); step4(); step5();
    printf("%s (%d failure(s))\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : g_skip_val ? 77 : 0;
}
