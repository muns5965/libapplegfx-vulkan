/* SPDX-License-Identifier: MIT */
/*
 * Int64 lowering: the 64-bit dynamic-index guard is emitted once per (source, basic block).
 * A real Y700-shape UberShader got +61% words from re-emitting the same 9-instruction guard at every OpVectorExtractDynamic/InsertDynamic (782 guards, 25 distinct sources).
 * Synthetic module (spirv-as): block 1 uses one i64 index 3 times, block 2 uses it 2 more times -> exactly 2 guards (OpSelect count 2), not 5; output spirv-val clean.
 */
#include "air2spv/spv_lower_int64.h"
#include <stdint.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *K =
    "OpCapability Shader\nOpCapability Int64\nOpMemoryModel Logical GLSL450\nOpEntryPoint Fragment %main \"main\" %out\nOpExecutionMode %main OriginUpperLeft\nOpDecorate %out Location 0\n"
    "%void = OpTypeVoid\n%fn = OpTypeFunction %void\n%float = OpTypeFloat 32\n%v4 = OpTypeVector %float 4\n%ulong = OpTypeInt 64 0\n%uint = OpTypeInt 32 0\n"
    "%pout = OpTypePointer Output %v4\n%out = OpVariable %pout Output\n%one = OpConstant %float 1\n%vc = OpConstantComposite %v4 %one %one %one %one\n%idx = OpConstant %ulong 2\n"
    "%main = OpFunction %void None %fn\n%l1 = OpLabel\n"
    "%a = OpVectorExtractDynamic %float %vc %idx\n%b = OpVectorExtractDynamic %float %vc %idx\n%c = OpVectorExtractDynamic %float %vc %idx\nOpBranch %l2\n"
    "%l2 = OpLabel\n%d = OpVectorExtractDynamic %float %vc %idx\n%e = OpVectorExtractDynamic %float %vc %idx\n"
    "%s1 = OpFAdd %float %a %b\n%s2 = OpFAdd %float %s1 %c\n%s3 = OpFAdd %float %s2 %d\n%s4 = OpFAdd %float %s3 %e\n%r = OpCompositeConstruct %v4 %s4 %s4 %s4 %s4\nOpStore %out %r\nOpReturn\nOpFunctionEnd\n";

int main(void) {
    if (system("command -v spirv-as >/dev/null 2>&1 && command -v spirv-val >/dev/null 2>&1") != 0) {
        if (getenv("LAGFX_REQUIRE_SPIRV_VAL")) { printf("FAIL: spirv-as/spirv-val missing and LAGFX_REQUIRE_SPIRV_VAL set\n"); return 1; }
        printf("note: spirv-as/spirv-val not installed, skipped\n"); return 77;
    }
    char tx[] = "/tmp/i64memo-XXXXXX", bin[64];
    int fd = mkstemp(tx);
    if (fd < 0) return 1;
    if (write(fd, K, strlen(K)) < 0) return 1;
    close(fd);
    snprintf(bin, sizeof bin, "%s.spv", tx);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "spirv-as --target-env vulkan1.1 %s -o %s", tx, bin);
    if (system(cmd) != 0) { printf("FAIL: spirv-as\n"); return 1; }
    FILE *f = fopen(bin, "rb"); fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f);
    uint8_t *in = malloc(sz);
    if (fread(in, 1, sz, f) != (size_t)sz) return 1;
    fclose(f);
    char why[200]; uint8_t *out = NULL; size_t on = 0;
    int rc = lagfx_spv_lower_int64(in, sz, &out, &on, why, sizeof why);
    if (rc != 1) { printf("FAIL: lowering rc=%d (%s)\n", rc, why); return 1; }
    const uint32_t *w = (const uint32_t *)(const void *)out;
    unsigned sel = 0, ext = 0;
    for (size_t i = 5; i < on / 4;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu; if (!wc) break; sel += op == 169u; ext += op == 77u; i += wc; }
    printf("guards (OpSelect) = %u, dynamic extracts = %u\n", sel, ext);
    if (ext != 5u) { printf("FAIL: expected 5 extracts\n"); return 1; }
    if (sel != 2u) { printf("FAIL: expected one guard per block (2), got %u\n", sel); return 1; }
    FILE *g = fopen(bin, "wb"); fwrite(out, 1, on, g); fclose(g);
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.1 %s", bin);
    if (system(cmd) != 0) { printf("FAIL: lowered module invalid\n"); return 1; }
    unlink(bin); unlink(tx);
    printf("PASS: 64-bit index guard emitted once per source and basic block\n");
    free(out); free(in);
    return 0;
}
