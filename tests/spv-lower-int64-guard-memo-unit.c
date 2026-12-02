/* SPDX-License-Identifier: MIT */
/*
 * Int64 lowering: the 64-bit dynamic-index guard. A constant index folds at lowering time (no instructions); a loaded one is guarded once per (source, basic block).
 * A real Y700-shape UberShader got +61% words from re-emitting the same 9-instruction guard at every OpVectorExtractDynamic/InsertDynamic (782 guards, 25 distinct sources).
 * Synthetic module (spirv-as): block 1 uses one i64 index 3 times, block 2 uses it 2 more times -> exactly 2 guards (OpSelect count 2), not 5; output spirv-val clean.
 */
#include "air2spv/spv_lower_int64.h"
#include <stdint.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* common header; each case defines its own 64-bit index(es) and five uses (3 in block 1, 2 in block 2) of kind EXT (OpVectorExtractDynamic), INS (OpVectorInsertDynamic) or ACC (OpAccessChain) */
#define HDR "OpCapability Shader\nOpCapability Int64\nOpMemoryModel Logical GLSL450\nOpEntryPoint Fragment %main \"main\" %out\nOpExecutionMode %main OriginUpperLeft\nOpDecorate %out Location 0\n" \
    "%void = OpTypeVoid\n%fn = OpTypeFunction %void\n%float = OpTypeFloat 32\n%v4 = OpTypeVector %float 4\n%ulong = OpTypeInt 64 0\n%uint = OpTypeInt 32 0\n" \
    "%pout = OpTypePointer Output %v4\n%out = OpVariable %pout Output\n%pul = OpTypePointer Private %ulong\n%pa = OpVariable %pul Private\n%pb = OpVariable %pul Private\n" \
    "%uint_4 = OpConstant %uint 4\n%arrt = OpTypeArray %float %uint_4\n%parr = OpTypePointer Private %arrt\n%arr = OpVariable %parr Private\n%pf = OpTypePointer Private %float\n" \
    "%one = OpConstant %float 1\n%vc = OpConstantComposite %v4 %one %one %one %one\n"
#define TAIL "%s1 = OpFAdd %float %e0 %e1\n%s2 = OpFAdd %float %s1 %e2\n%s3 = OpFAdd %float %s2 %e3\n%s4 = OpFAdd %float %s3 %e4\n%r = OpCompositeConstruct %v4 %s4 %s4 %s4 %s4\nOpStore %out %r\nOpReturn\nOpFunctionEnd\n"
#define EXT(n, i) "%e" #n " = OpVectorExtractDynamic %float %vc " i "\n"
#define INS(n, i) "%e" #n "v = OpVectorInsertDynamic %v4 %vc %one " i "\n%e" #n " = OpCompositeExtract %float %e" #n "v 0\n"
#define ACC(n, i) "%p" #n " = OpAccessChain %pf %arr " i "\n%e" #n " = OpLoad %float %p" #n "\n"
#define BODY(K, i) "%main = OpFunction %void None %fn\n%l1 = OpLabel\n" K(0, i) K(1, i) K(2, i) "OpBranch %l2\n%l2 = OpLabel\n" K(3, i) K(4, i) TAIL
#define BODY_LOADED(K) "%main = OpFunction %void None %fn\n%l1 = OpLabel\n%i = OpLoad %ulong %pa\n" K(0, "%i") K(1, "%i") K(2, "%i") "OpBranch %l2\n%l2 = OpLabel\n" K(3, "%i") K(4, "%i") TAIL
typedef struct { const char *name, *text; unsigned want_guards; int no_fold; long long want_lo; } case_t;   /* want_lo: the folded index must be this 32-bit constant (-1: not checked) */
static const case_t CASES[] = {
    /* a constant index is decided at lowering time: no guard instruction at all (every constant form of "fits in 32 bits" or "negative 32-bit sign extension") */
    { "const 2 (hi=0)", HDR "%idx = OpConstant %ulong 2\n" BODY(EXT, "%idx"), 0, 0, 2LL },
    { "OpConstantNull (the UberShader's %108)", HDR "%idx = OpConstantNull %ulong\n" BODY(EXT, "%idx"), 0, 0, 0LL },
    { "const 0x00000000FFFFFFFF", HDR "%idx = OpConstant %ulong 4294967295\n" BODY(EXT, "%idx"), 0, 0, 4294967295LL },
    { "const 0xFFFFFFFFFFFFFFFF (-1)", HDR "%idx = OpConstant %ulong 18446744073709551615\n" BODY(EXT, "%idx"), 0, 0, 4294967295LL },
    { "const 0xFFFFFFFF80000000 (sign ext)", HDR "%idx = OpConstant %ulong 18446744071562067968\n" BODY(EXT, "%idx"), 0, 0, 2147483648LL },
    /* constants that are NOT a 32-bit value keep the general (out-of-range) guard, once per block */
    { "const 0x100000002 (hi!=0)", HDR "%idx = OpConstant %ulong 4294967298\n" BODY(EXT, "%idx"), 2, 0, -1LL },
    { "const 0xFFFFFFFF00000001 (hi=-1, lo>0)", HDR "%idx = OpConstant %ulong 18446744069414584321\n" BODY(EXT, "%idx"), 2, 0, -1LL },
    /* every index-taking instruction: insert and access chain fold and guard like extract */
    { "OpVectorInsertDynamic const", HDR "%idx = OpConstant %ulong 3\n" BODY(INS, "%idx"), 0, 0, 3LL },
    { "OpAccessChain const", HDR "%idx = OpConstant %ulong 3\n" BODY(ACC, "%idx"), 0, 0, 3LL },
    { "OpVectorInsertDynamic loaded", HDR BODY_LOADED(INS), 2, 0, -1LL },
    { "OpAccessChain loaded", HDR BODY_LOADED(ACC), 2, 0, -1LL },
    /* a loaded index: one guard per block (3 uses, then 2 uses in the next block) */
    { "loaded index, one source", HDR BODY_LOADED(EXT), 2, 0, -1LL },
    /* two different sources in one block are NOT merged: two guards */
    { "two loaded indices, one block", HDR "%main = OpFunction %void None %fn\n%l1 = OpLabel\n%i = OpLoad %ulong %pa\n%j = OpLoad %ulong %pb\n" EXT(0, "%i") EXT(1, "%j") EXT(2, "%i") EXT(3, "%j") EXT(4, "%i") TAIL, 2, 0, -1LL },
    /* the folding tables could not be allocated (forced by LAGFX_TEST_NO_CONST_FOLD): folding is off, guards come out as before, the module is still valid */
    { "tables unavailable: folding off", HDR "%idx = OpConstant %ulong 2\n" BODY(EXT, "%idx"), 2, 1, -1LL },
};

static int run_case(const case_t *c) {
    char tx[] = "/tmp/i64memo-XXXXXX", bin[64], cmd[300];
    int fd = mkstemp(tx);
    if (fd < 0) return 1;
    if (write(fd, c->text, strlen(c->text)) < 0) return 1;
    close(fd);
    snprintf(bin, sizeof bin, "%s.spv", tx);
    snprintf(cmd, sizeof cmd, "spirv-as --target-env vulkan1.1 %s -o %s", tx, bin);
    if (system(cmd) != 0) { printf("FAIL[%s]: spirv-as\n", c->name); return 1; }
    FILE *f = fopen(bin, "rb"); fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
    uint8_t *in = malloc(sz);
    if (fread(in, 1, sz, f) != (size_t)sz) return 1;
    fclose(f);
    char why[200]; uint8_t *out = NULL; size_t on = 0;
    if (c->no_fold) setenv("LAGFX_TEST_NO_CONST_FOLD", "1", 1); else unsetenv("LAGFX_TEST_NO_CONST_FOLD");
    int rc = lagfx_spv_lower_int64(in, sz, &out, &on, why, sizeof why);
    if (rc != 1) { printf("FAIL[%s]: lowering rc=%d (%s)\n", c->name, rc, why); return 1; }
    const uint32_t *w = (const uint32_t *)(const void *)out;
    unsigned sel = 0, ext = 0;
    for (size_t i = 5; i < on / 4;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu; if (!wc) break; sel += op == 169u; ext += op == 77u || op == 78u || op == 65u; i += wc; }
    printf("%-34s guards (OpSelect) = %u (want %u), dynamic extracts = %u\n", c->name, sel, c->want_guards, ext);
    if (c->want_lo >= 0) {   /* the first index-taking instruction must now take a 32-bit OpConstant holding exactly the low word */
        uint32_t idx = 0;
        for (size_t i = 5; i < on / 4 && !idx;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu; if (!wc) break; if ((op == 77u || op == 65u) && wc >= 5u) idx = w[i + 4]; else if (op == 78u && wc >= 6u) idx = w[i + 5]; i += wc; }
        int ok = 0;
        for (size_t i = 5; i < on / 4 && idx;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu; if (!wc) break; if (op == 43u && wc == 4u && w[i + 2] == idx) ok = w[i + 3] == (uint32_t)c->want_lo; i += wc; }
        if (!ok) { printf("FAIL[%s]: folded index is not the 32-bit constant %lld\n", c->name, c->want_lo); return 1; }
    }
    if (ext != 5u || sel != c->want_guards) { printf("FAIL[%s]\n", c->name); return 1; }
    FILE *g = fopen(bin, "wb"); fwrite(out, 1, on, g); fclose(g);
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.1 %s", bin);
    if (system(cmd) != 0) { printf("FAIL[%s]: lowered module invalid\n", c->name); return 1; }
    unlink(bin); unlink(tx);
    free(out); free(in);
    return 0;
}

int main(void) {
    if (system("command -v spirv-as >/dev/null 2>&1 && command -v spirv-val >/dev/null 2>&1") != 0) {
        if (getenv("LAGFX_REQUIRE_SPIRV_VAL")) { printf("FAIL: spirv-as/spirv-val missing and LAGFX_REQUIRE_SPIRV_VAL set\n"); return 1; }
        printf("note: spirv-as/spirv-val not installed, skipped\n"); return 77;
    }
    for (size_t k = 0; k < sizeof CASES / sizeof CASES[0]; k++) if (run_case(&CASES[k])) return 1;
    printf("PASS: constant 64-bit indices fold away, a loaded index is guarded once per source and block, different sources are never merged\n");
    return 0;
}
