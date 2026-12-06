/* AIR -> SPIR-V translation matrix (docs/air-translation-matrix.md): the per-family fixtures written by fixtures/gen-matrix-probes.py --family
 * are translated as compute kernels. Each fixture chains one probe per LLVM opcode / llvm.* / air.* intrinsic (types included) of its family, so a single
 * unlowered or refused probe fails the whole module.
 *   1. every fixture listed as covered must translate (LAGFX_OK) and add NOTHING to the unlowered-call ledger (no silent typed OpUndef);
 *   2. its SPIR-V must pass spirv-val --target-env vulkan1.2 (skipped, exit 77, when spirv-val is not installed - after the translations were checked);
 *   3. the fixtures that still contain a refused / blocked probe (matrix_llvm_atomic_float: float fmin / fmax / load / store atomics need device features caps.c does not track,
 *      matrix_air_simd: ballot / vote / broadcast_first, blocked on never-captured AIR) must FAIL by name rather than produce SPIR-V - pins the "blocked" rows of the
 *      matrix so closing one forces the table and this list to be updated. (Round 2 closed matrix_llvm_atomic, _misc, _float, air_math2, air_convert, air_int.) */
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "air/bitcode_reader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef SRCDIR
#define SRCDIR "."
#endif

static int translate(const char *stem, uint8_t **spv, size_t *n) {
    char path[600]; snprintf(path, sizeof path, "%s/fixtures/%s.air.bc", SRCDIR, stem);
    FILE *f = fopen(path, "rb"); if (!f) return -1;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)sz); if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return -1; } fclose(f);
    lagfx_air_module_t *m = NULL;
    if (lagfx_air_module_open(b, (size_t)sz, &m) != LAGFX_OK) { free(b); return -2; }
    lagfx_status_t st = lagfx_air2spv_translate_module(m, spv, n);
    return (int)st;
}

int main(void) {
    static const char *const covered[] = {
        "matrix_air_math", "matrix_inst_aggr", "matrix_inst_cast", "matrix_inst_cmp", "matrix_inst_fp", "matrix_inst_gep", "matrix_inst_gep__4_x_float_",
        "matrix_inst_gep_half", "matrix_inst_gep_i16", "matrix_inst_gep_i64", "matrix_inst_gep_i8", "matrix_inst_int", "matrix_inst_misc", "matrix_inst_select", "matrix_inst_vector",
        "matrix_inst_cf_loop_counted", "matrix_inst_cf_phi_const_incoming", "matrix_inst_cf_phi_i1_diamond", "matrix_inst_cf_phi_i64_diamond", "matrix_inst_cf_phi_vec_diamond",
        "matrix_inst_cf_switch_i32", "matrix_inst_cf_switch_i64", "matrix_inst_cf_switch_i8", "matrix_inst_cf_switch_shared_target", "matrix_inst_cf_unreachable_branch",
        "matrix_llvm_atomic_fn", "matrix_llvm_atomic_i64", "matrix_llvm_overflow", "matrix_llvm_sat",
        /* closed in round 2 */ "matrix_llvm_atomic", "matrix_llvm_misc", "matrix_llvm_float", "matrix_air_math2", "matrix_air_convert", "matrix_air_int" };
    static const char *const refused[] = { "matrix_llvm_atomic_float", "matrix_air_simd" };
    int rc = 0, have_val = system("spirv-val --version >/dev/null 2>&1") == 0;
    unsigned ok = 0, val = 0;
    for (size_t i = 0; i < sizeof covered / sizeof covered[0]; i++) {
        uint8_t *spv = NULL; size_t n = 0;
        lagfx_air2spv_unlowered_reset();
        int st = translate(covered[i], &spv, &n);
        if (st != 0 || !spv) { printf("FAIL: %s: translation status %d\n", covered[i], st); rc = 1; continue; }
        lagfx_unlowered_call_t row[8]; size_t nr = lagfx_air2spv_unlowered_calls(row, 8);
        if (nr) { printf("FAIL: %s: %zu unlowered call(s) in the ledger, first '%s'\n", covered[i], nr, row[0].name); rc = 1; continue; }
        ok++;
        if (have_val) {
            char tmp[] = "/tmp/lagfx-matrix-XXXXXX"; int fd = mkstemp(tmp);
            if (fd < 0 || write(fd, spv, n) != (ssize_t)n) { printf("FAIL: %s: cannot write temp file\n", covered[i]); rc = 1; if (fd >= 0) close(fd); continue; }
            close(fd);
            char cmd[300]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.2 %s >/dev/null 2>&1", tmp);
            if (system(cmd) != 0) { printf("FAIL: %s: spirv-val rejected the SPIR-V\n", covered[i]); rc = 1; } else val++;
            unlink(tmp);
        }
        free(spv);
    }
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        uint8_t *spv = NULL; size_t n = 0;
        lagfx_air2spv_unlowered_reset();
        int st = translate(refused[i], &spv, &n);
        if (st == -1) { printf("FAIL: %s: fixture missing\n", refused[i]); rc = 1; continue; }
        lagfx_unlowered_call_t row[8]; size_t nr = lagfx_air2spv_unlowered_calls(row, 8);
        if (st == 0 && spv && nr == 0) { printf("FAIL: %s: expected a refusal / ledger entry (a missing row of docs/air-translation-matrix.md) but it translated cleanly - update the matrix\n", refused[i]); rc = 1; }
    }
    if (rc) return 1;
    printf("PASS: %u matrix fixtures translate with an empty unlowered-call ledger%s; %zu known-missing families still refuse\n", ok, have_val ? "" : " (spirv-val not found)", sizeof refused / sizeof refused[0]);
    if (!have_val) { printf("SKIP: spirv-val not installed\n"); return 77; }
    printf("PASS: %u of %u fixtures pass spirv-val vulkan1.2\n", val, ok);
    return 0;
}
