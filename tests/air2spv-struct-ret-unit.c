/* Helper functions that return / take a STRUCT by value (struct-return support) and the visibility of every helper that degrades to a translator-generated undef.
 * Fixtures (HAND-WRITTEN AIR, NOT Apple output; tests/fixtures/gen-struct-ret-fixtures.sh): struct_ret_{named,anon,chain,vertex} must translate with a real OpFunction whose result type is an
 * OpTypeStruct, no replacement undef, no helper-degradation event, an OpFunctionCall whose result type is that struct; struct_ret_unsup_{ptr,nested} (pointer member / nested struct) must
 * NOT be accepted: the callee stays unregistered, the call site becomes ONE translator-generated undef (cause ret_unsup) that reaches the buffer store, the event is logged once per
 * (module, callee, reason) on stderr and counted; LAGFX_STRICT_REPL_UNDEF=1 / =2 refuse it (default off: the same module translates). Source-level `undef` (the insertvalue chain base) must
 * NOT be counted. Mutation checks: LAGFX_TEST_MUTATION=1 (struct support off) / 2 (wrong helper return type) / 3 (insertvalue of the helper's own return type on the entry-only path) / 4 (struct-array detection of a helper buffer parameter off) set the
 * test seam lagfx_air2spv_test_helper_struct_mode and the test MUST FAIL (meson: should_fail tests). Scope: host translator only (SPIR-V structure + accounting; values: air2spv-struct-ret-lavapipe).
 * Real-capture check (`air2spv-struct-ret-unit real`, separate meson test): runs only with LAGFX_REAL_PATH_CUBIC_AIR=<file> (the Apple-derived device capture is NOT in the repo); otherwise SKIP (exit 77).
 * SPDX-License-Identifier: MIT */
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "air/bitcode_reader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

extern int lagfx_air2spv_test_helper_struct_mode;

static uint8_t *slurp(const char *name, size_t *n) {
    char p[512]; const char *d[] = { SRCDIR "/fixtures/", "tests/fixtures/" };
    for (int i = 0; i < 2; i++) { snprintf(p, sizeof p, "%s%s", d[i], name); FILE *f = fopen(p, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET); uint8_t *b = malloc((size_t)l);
        if (!b || fread(b, 1, (size_t)l, f) != (size_t)l) { fclose(f); free(b); return NULL; } fclose(f); *n = (size_t)l; return b; }
    return NULL;
}
/* translate fixture; the stderr of the translation is captured into cap (NUL-terminated, may be truncated) */
static lagfx_status_t tr_path(const char *fix, uint8_t **spv, size_t *sz, char *cap, size_t capn);
static lagfx_status_t tr(const char *fix, uint8_t **spv, size_t *sz, char *cap, size_t capn) { return tr_path(fix, spv, sz, cap, capn); }
static uint8_t *slurp_any(const char *name, size_t *n) {
    if (name[0] == '/') { FILE *f = fopen(name, "rb"); if (!f) return NULL; fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET); uint8_t *b = malloc((size_t)l);
        if (!b || fread(b, 1, (size_t)l, f) != (size_t)l) { fclose(f); free(b); return NULL; } fclose(f); *n = (size_t)l; return b; }
    return slurp(name, n);
}
static lagfx_status_t tr_path(const char *fix, uint8_t **spv, size_t *sz, char *cap, size_t capn) {
    size_t bn = 0; uint8_t *bc = slurp_any(fix, &bn); if (!bc) return LAGFX_ERR_INVALID_ARG;
    lagfx_air_module_t *m = NULL; if (lagfx_air_module_open(bc, bn, &m) != LAGFX_OK) { free(bc); return LAGFX_ERR_INVALID_ARG; }
    *spv = NULL; *sz = 0;
    char tmpl[] = "/tmp/agentB4-sr-XXXXXX"; int fd = cap ? mkstemp(tmpl) : -1; int saved = -1;
    if (fd >= 0) { fflush(stderr); saved = dup(2); dup2(fd, 2); }
    lagfx_status_t s = lagfx_air2spv_translate_module(m, spv, sz);
    if (fd >= 0) { fflush(stderr); dup2(saved, 2); close(saved); ssize_t r = pread(fd, cap, capn - 1u, 0); cap[r < 0 ? 0 : r] = 0; close(fd); unlink(tmpl); }
    lagfx_air_module_free(m); free(bc); return s;
}
/* SPIR-V helpers */
typedef struct { const uint32_t *w; size_t n; } spv_t;
static unsigned count_op(spv_t s, unsigned op) { unsigned c = 0; for (size_t i = 5; i < s.n;) { unsigned wc = s.w[i] >> 16; if (!wc) break; if ((s.w[i] & 0xffffu) == op) c++; i += wc; } return c; }
static const uint32_t *find_def(spv_t s, unsigned op, uint32_t result_word, uint32_t id) {   /* instruction `op` whose word[result_word] == id */
    for (size_t i = 5; i < s.n;) { unsigned wc = s.w[i] >> 16; if (!wc) break; if ((s.w[i] & 0xffffu) == op && result_word < wc && s.w[i + result_word] == id) return s.w + i; i += wc; }
    return NULL;
}
/* result type of the first OpFunctionCall; returns its OpTypeStruct member count, 0 when it is not a struct */
static unsigned call_result_struct_members(spv_t s) {
    for (size_t i = 5; i < s.n;) { unsigned wc = s.w[i] >> 16; if (!wc) break;
        if ((s.w[i] & 0xffffu) == 57u) { const uint32_t *t = find_def(s, 30u, 1u, s.w[i + 1]); return t ? (unsigned)((t[0] >> 16) - 2u) : 0u; }
        i += wc; }
    return 0;
}
static int has_text(const char *hay, const char *needle) { return hay && strstr(hay, needle) != NULL; }

static int supported(const char *fix, unsigned min_members, int is_vertex, int *expect_fail_ok) {
    uint8_t *spv; size_t sz; char log[8192];
    lagfx_air2spv_helper_degrade_reset(); lagfx_air2spv_repl_undef_reset();
    lagfx_status_t st = tr(fix, &spv, &sz, log, sizeof log);
    if (st != LAGFX_OK || !spv) { printf("FAIL %s: translate = %d\n", fix, (int)st); return 1; }
    spv_t s = { (const uint32_t *)(const void *)spv, sz / 4u };
    lagfx_repl_undef_report_t rr; lagfx_air2spv_last_repl_undef(&rr);
    lagfx_helper_degrade_totals_t dt; lagfx_air2spv_helper_degrade_totals(&dt);
    CHECK(rr.total == 0, "%s: %u translator-generated undef(s) (ret_unsup %u param_unsup %u arg %u body %u call %u retval %u)", fix, rr.total, rr.cause[0], rr.cause[1], rr.cause[2], rr.cause[3], rr.cause[4], rr.cause[5]);
    CHECK(dt.events == 0 && lagfx_air2spv_last_helper_degraded() == 0, "%s: %llu helper degradation event(s): %s", fix, (unsigned long long)dt.events, log);
    CHECK(!has_text(log, "g7-xlate-helper-degraded") && !has_text(log, "g7-xlate-repl-undef"), "%s: unexpected degrade log: %s", fix, log);
    CHECK(count_op(s, 54u) >= 2u && count_op(s, 57u) >= 1u, "%s: expected a real helper OpFunction + OpFunctionCall (OpFunction %u, OpFunctionCall %u)", fix, count_op(s, 54u), count_op(s, 57u));
    unsigned nm = call_result_struct_members(s);
    CHECK(nm >= min_members, "%s: the OpFunctionCall result type is not an OpTypeStruct with >= %u members (got %u)", fix, min_members, nm);
    /* no OpFunctionCall result may be typed float / vector (the injected wrong return type) and every OpReturnValue sits in a function returning that struct: spirv-val covers it, see run below */
    lagfx_spv_undef_report_t ur; lagfx_spv_undef_analyze(spv, sz, &ur);
    CHECK(ur.reach_store == 0 && ur.reach_branch + ur.reach_switch + ur.reach_select_cond == 0, "%s: an OpUndef reaches a store / control flow (store %u branch %u switch %u select %u)", fix, ur.reach_store, ur.reach_branch, ur.reach_switch, ur.reach_select_cond);
    if (is_vertex) CHECK(count_op(s, 113u) >= 1u, "%s: the ushort vertex_id / instance_id arguments must be converted (OpUConvert) for the helper call", fix);
    /* the insertvalue chain base is a SOURCE-level undef: it must exist (the chain starts from `undef`) yet must not be counted as a replacement */
    CHECK(count_op(s, 1u) >= 1u, "%s: expected the source-level undef base", fix);
    /* strict mode does not refuse a module without replacement undefs */
    setenv("LAGFX_STRICT_REPL_UNDEF", "1", 1); uint8_t *spv2; size_t sz2;
    CHECK(tr(fix, &spv2, &sz2, NULL, 0) == LAGFX_OK && spv2, "%s: strict=1 refused a module without replacement undefs", fix);
    unsetenv("LAGFX_STRICT_REPL_UNDEF"); free(spv2);
    /* spirv-val when installed */
    if (system("command -v spirv-val >/dev/null 2>&1") == 0) {
        char p[128]; snprintf(p, sizeof p, "/tmp/agentB4-sr-%d.spv", (int)getpid()); FILE *f = fopen(p, "wb"); fwrite(spv, 1, sz, f); fclose(f);
        char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s >/dev/null 2>&1", p);
        int rc = system(cmd); unlink(p);
        CHECK(rc == 0, "%s: spirv-val rejected the module", fix);
    }
    (void)expect_fail_ok;
    free(spv);
    printf("PASS %s: helper struct return wired (OpFunctionCall -> struct with %u members), 0 replacement undefs\n", fix, nm);
    return 0;
}

static int unsupported(const char *fix) {
    uint8_t *spv; size_t sz; char log[8192], log2[8192];
    lagfx_air2spv_helper_degrade_reset(); lagfx_air2spv_repl_undef_reset();
    unsetenv("LAGFX_STRICT_REPL_UNDEF");
    lagfx_status_t st = tr(fix, &spv, &sz, log, sizeof log);
    CHECK(st == LAGFX_OK && spv, "%s: default behaviour must be unchanged (translate with undef), got %d", fix, (int)st);
    spv_t s = { (const uint32_t *)(const void *)spv, sz / 4u };
    CHECK(count_op(s, 57u) == 0, "%s: an unsupported helper must not be called", fix);
    lagfx_repl_undef_report_t rr; lagfx_air2spv_last_repl_undef(&rr);
    CHECK(rr.total == 1 && rr.cause[LAGFX_HRU_RET_UNSUP] == 1, "%s: expected exactly 1 replacement undef of cause ret_unsup (total %u, ret_unsup %u)", fix, rr.total, rr.cause[0]);
    CHECK(rr.reach & LAGFX_REPL_BUFSTORE, "%s: the replacement undef must be reported as reaching the buffer store (reach 0x%x)", fix, rr.reach);
    CHECK(!(rr.reach & (LAGFX_REPL_POSITION | LAGFX_REPL_CONTROL | LAGFX_REPL_ADDRESS)), "%s: reach over-reported (0x%x)", fix, rr.reach);
    lagfx_helper_degrade_totals_t dt; lagfx_air2spv_helper_degrade_totals(&dt);
    CHECK(dt.reason[LAGFX_HDEG_RET] == 1 && dt.events == 1 && lagfx_air2spv_last_helper_degraded() == 1, "%s: helper-degradation counters (ret %llu events %llu last %u)", fix, (unsigned long long)dt.reason[0], (unsigned long long)dt.events, lagfx_air2spv_last_helper_degraded());
    CHECK(has_text(log, "g7-xlate-helper-degraded:") && has_text(log, "callee=mk") && has_text(log, "reason=unsupported-return"), "%s: missing helper-degraded log line: [%s]", fix, log);
    CHECK(has_text(log, "g7-xlate-repl-undef:") && has_text(log, "ret_unsup=1") && has_text(log, "bufstore"), "%s: missing repl-undef log line: [%s]", fix, log);
    free(spv);
    /* once per (module, callee, reason): the second translation counts again but does not log the helper line again */
    CHECK(tr(fix, &spv, &sz, log2, sizeof log2) == LAGFX_OK, "second translate");
    CHECK(!has_text(log2, "g7-xlate-helper-degraded:"), "%s: the helper-degraded line was logged twice for the same (module, callee, reason)", fix);
    lagfx_air2spv_helper_degrade_totals(&dt);
    CHECK(dt.reason[LAGFX_HDEG_RET] == 2, "counter must still count the second event (got %llu)", (unsigned long long)dt.reason[0]);
    free(spv);
    /* strict, independent of every other switch: =1 any, =2 reach; both refuse; unset translates (above) */
    for (int mode = 1; mode <= 2; mode++) {
        char v[2] = { (char)('0' + mode), 0 }; setenv("LAGFX_STRICT_REPL_UNDEF", v, 1);
        lagfx_status_t ss = tr(fix, &spv, &sz, NULL, 0);
        CHECK(ss != LAGFX_OK && !spv, "%s: LAGFX_STRICT_REPL_UNDEF=%d must refuse (got %d)", fix, mode, (int)ss);
    }
    unsetenv("LAGFX_STRICT_REPL_UNDEF");
    lagfx_repl_undef_totals_t tt; lagfx_air2spv_repl_undef_totals(&tt);
    CHECK(tt.refused == 2 && tt.cause[LAGFX_HRU_RET_UNSUP] >= 3 && tt.modules_reach[5] >= 3, "%s: process totals (refused %llu)", fix, (unsigned long long)tt.refused);
    printf("PASS %s: unsupported struct return degrades safely: 1 replacement undef (ret_unsup) reaching the buffer store, logged once, counted, strict=1/2 refuse, default translates\n", fix);
    return 0;
}

/* The captured Apple vertex function path_cubic_vert_1_lph (REAL device output, S26 capture pass 39 draw 108, pipe 16; Apple-derived bytes, NOT in the repo: set LAGFX_REAL_PATH_CUBIC_AIR=<file>, e.g. /home/claude/local-fixtures/real_path_cubic_vert_1_lph.air.bc): helper with a named
 * struct return with a [8 x i8] tail, ushort vertex_id / instance_id, and a `device PathCubic*` parameter indexed as paths[instance >> 3]. Must translate with a real OpFunctionCall to a
 * struct, no replacement undef, the OpUConvert of the ushort arguments, and an array-of-struct Block ({ PathCubic[] }, ArrayStride 40) so the element index survives. */
static int real_capture(void) {
    const char *envp = getenv("LAGFX_REAL_PATH_CUBIC_AIR");
    if (!envp || !envp[0]) { printf("SKIP real_path_cubic_vert_1_lph: environment variable LAGFX_REAL_PATH_CUBIC_AIR is not set (path of the device-captured, non-redistributable AIR module real_path_cubic_vert_1_lph.air.bc)\n"); return 77; }
    const char *fix = envp; uint8_t *spv; size_t sz; char log[4096];
    lagfx_air2spv_helper_degrade_reset(); lagfx_air2spv_repl_undef_reset();
    { FILE *f = fopen(envp, "rb"); if (!f) { printf("FAIL LAGFX_REAL_PATH_CUBIC_AIR=%s cannot be opened\n", envp); return 1; } fclose(f); }
    CHECK(tr_path(fix, &spv, &sz, log, sizeof log) == LAGFX_OK && spv, "%s: translate", fix);
    spv_t s = { (const uint32_t *)(const void *)spv, sz / 4u };
    lagfx_repl_undef_report_t rr; lagfx_air2spv_last_repl_undef(&rr);
    CHECK(rr.total == 0 && lagfx_air2spv_last_helper_degraded() == 0, "%s: replacement undef %u / degrade events %u: %s", fix, rr.total, lagfx_air2spv_last_helper_degraded(), log);
    CHECK(count_op(s, 57u) >= 1u && call_result_struct_members(s) == 6u, "%s: OpFunctionCall must return a 6-member struct", fix);
    CHECK(count_op(s, 113u) >= 2u, "%s: ushort vertex_id / instance_id need OpUConvert for the call (%u)", fix, count_op(s, 113u));
    /* array of structs: an OpTypeRuntimeArray whose element is an OpTypeStruct (28 = OpTypeRuntimeArray is 29; find by scanning) */
    unsigned rta_struct = 0;
    for (size_t i = 5; i < s.n;) { unsigned wc = s.w[i] >> 16; if (!wc) break;
        if ((s.w[i] & 0xffffu) == 29u && wc == 3u && find_def(s, 30u, 1u, s.w[i + 2])) rta_struct++;
        i += wc; }
    CHECK(rta_struct >= 1u, "%s: the PathCubic buffer must be an array-of-struct Block (runtime array of struct), got %u", fix, rta_struct);
    CHECK(system("command -v spirv-val >/dev/null 2>&1") != 0 || ({ char p[128]; snprintf(p, sizeof p, "/tmp/agentB4-sr-r%d.spv", (int)getpid()); FILE *f = fopen(p, "wb"); fwrite(spv, 1, sz, f); fclose(f); char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s >/dev/null 2>&1", p); int rc = system(cmd); unlink(p); rc == 0; }), "%s: spirv-val", fix);
    free(spv);
    printf("PASS %s: real captured vertex shader: struct-returning helper wired, array-of-struct buffer parameter keeps its element index, 0 replacement undefs\n", fix);
    return 0;
}

/* Synthetic array-of-struct buffer parameter (no Apple bytes): the kernel only FORWARDS the struct-array buffer to helper @go, which indexes it with live GEP indices and calls the struct-returning @get. */
static int arrayidx(void) {
    const char *fix = "struct_ret_arrayidx.air.bc"; uint8_t *spv; size_t sz; char log[4096];
    lagfx_air2spv_helper_degrade_reset(); lagfx_air2spv_repl_undef_reset();
    CHECK(tr(fix, &spv, &sz, log, sizeof log) == LAGFX_OK && spv, "%s: translate", fix);
    spv_t s = { (const uint32_t *)(const void *)spv, sz / 4u };
    lagfx_repl_undef_report_t rr; lagfx_air2spv_last_repl_undef(&rr);
    CHECK(rr.total == 0 && lagfx_air2spv_last_helper_degraded() == 0, "%s: replacement undef %u / degrade events %u: %s", fix, rr.total, lagfx_air2spv_last_helper_degraded(), log);
    CHECK(count_op(s, 57u) >= 2u && count_op(s, 54u) >= 3u, "%s: expected helper OpFunctions + calls", fix);
    unsigned rta_struct = 0;
    for (size_t i = 5; i < s.n;) { unsigned wc = s.w[i] >> 16; if (!wc) break;
        if ((s.w[i] & 0xffffu) == 29u && wc == 3u && find_def(s, 30u, 1u, s.w[i + 2])) rta_struct++;
        i += wc; }
    CHECK(rta_struct >= 1u, "%s: the struct-array buffer must be a { E[] } Block (runtime array of struct), got %u", fix, rta_struct);
    free(spv);
    printf("PASS %s: struct-array buffer forwarded to a helper keeps its element index; struct-returning helper wired; 0 replacement undefs\n", fix);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "real")) return real_capture();   /* separate meson test: SKIP (77) unless LAGFX_REAL_PATH_CUBIC_AIR is set */
    const char *mu = getenv("LAGFX_TEST_MUTATION"); if (mu) lagfx_air2spv_test_helper_struct_mode = atoi(mu);
    unsetenv("LAGFX_STRICT_REPL_UNDEF"); unsetenv("LAGFX_LOG_HELPER_DEGRADE");
    int rc = 0;
    rc |= supported("struct_ret_named.air.bc", 6, 0, NULL);
    rc |= supported("struct_ret_anon.air.bc", 5, 0, NULL);
    rc |= supported("struct_ret_chain.air.bc", 6, 0, NULL);
    rc |= supported("struct_ret_vertex.air.bc", 6, 1, NULL);
    rc |= arrayidx();
    rc |= unsupported("struct_ret_unsup_ptr.air.bc");
    rc |= unsupported("struct_ret_unsup_nested.air.bc");
    if (!rc) printf("PASS air2spv-struct-ret-unit\n");
    return rc;
}
