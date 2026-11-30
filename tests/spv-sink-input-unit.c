/*
 * libapplegfx-vulkan — lagfx_spv_variant_sink_input_loads (pure, no device)
 * tests/spv-sink-input-unit.c
 *
 * SPDX-License-Identifier: MIT
 *
 * A fragment shader written in SPIR-V assembly (not Apple output) is assembled with spirv-as. Four Input loads in the entry block:
 *   a: used only in block B            -> moved to just before its use in B
 *   b: used only in the entry block    -> stays
 *   c: used in blocks B and C          -> stays
 *   d: used by an OpPhi in block C     -> stays
 * Also: the result must pass spirv-val; running it on its own output changes nothing; LAGFX_TEST_SINK_FS=<fs.spv> additionally runs a real module (info only).
 */
#include "vulkan/spv_variants.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static const char *k_asm =
    "OpCapability Shader\nOpMemoryModel Logical GLSL450\nOpEntryPoint Fragment %main \"main\" %ia %ib %ic %id %out\nOpExecutionMode %main OriginUpperLeft\n"
    "OpDecorate %ia Location 0\nOpDecorate %ib Location 1\nOpDecorate %ic Location 2\nOpDecorate %id Location 3\nOpDecorate %out Location 0\n"
    "%void = OpTypeVoid\n%fn = OpTypeFunction %void\n%bool = OpTypeBool\n%float = OpTypeFloat 32\n%v4 = OpTypeVector %float 4\n"
    "%pin = OpTypePointer Input %v4\n%pout = OpTypePointer Output %v4\n"
    "%ia = OpVariable %pin Input\n%ib = OpVariable %pin Input\n%ic = OpVariable %pin Input\n%id = OpVariable %pin Input\n%out = OpVariable %pout Output\n"
    "%f0 = OpConstant %float 0\n%t = OpConstantTrue %bool\n"
    "%main = OpFunction %void None %fn\n%A = OpLabel\n"
    "%a = OpLoad %v4 %ia\n%b = OpLoad %v4 %ib\n%c = OpLoad %v4 %ic\n%d = OpLoad %v4 %id\n"
    "%b2 = OpFAdd %v4 %b %b\nOpSelectionMerge %C None\nOpBranchConditional %t %B %C\n"
    "%B = OpLabel\n%x1 = OpFAdd %v4 %a %c\nOpBranch %C\n"
    "%C = OpLabel\n%ph = OpPhi %v4 %d %A %x1 %B\n%x2 = OpFAdd %v4 %ph %c\n%x3 = OpFAdd %v4 %x2 %b2\nOpStore %out %x3\nOpReturn\nOpFunctionEnd\n";

static int assemble(const char *txt, const char *path) {
    char src[] = "/tmp/sinkin-XXXXXX";
    int fd = mkstemp(src);
    if (fd < 0) return -1;
    if (write(fd, txt, strlen(txt)) < 0) { close(fd); return -1; }
    close(fd);
    char cmd[400];
    snprintf(cmd, sizeof cmd, "spirv-as --target-env vulkan1.3 -o %s %s", path, src);
    int rc = system(cmd);
    unlink(src);
    return rc;
}
static uint32_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint32_t *w = malloc((size_t)sz);
    if (!w || fread(w, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(w); return NULL; }
    fclose(f);
    *n = (size_t)sz / 4;
    return w;
}
static int validate(const uint32_t *w, size_t n) {
    char path[] = "/tmp/sinkval-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0, "mkstemp");
    FILE *f = fdopen(fd, "wb");
    fwrite(w, 4, n, f); fclose(f);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s", path);
    int rc = system(cmd);
    unlink(path);
    CHECK(rc == 0, "spirv-val rejects the rewritten module");
    return 0;
}
/* index (in OpLoad order) of the block the k-th OpLoad of an Input sits in = number of OpLabel before it */
static int block_of_load(const uint32_t *w, size_t n, unsigned k) {
    int blk = 0;
    unsigned seen = 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        if ((w[i] & 0xffffu) == 248u) blk++;
        if ((w[i] & 0xffffu) == 61u && seen++ == k) return blk;
    }
    return -1;
}

int main(void) {
    char path[] = "/tmp/sinkmod-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) { printf("FAIL mkstemp\n"); return 1; }
    close(fd);
    if (system("command -v spirv-as >/dev/null 2>&1") != 0) { printf("SKIP: spirv-as not installed (the rewrite is not tested)\n"); unlink(path); return 77; }
    CHECK(assemble(k_asm, path) == 0, "spirv-as failed");
    size_t n = 0;
    uint32_t *w = slurp(path, &n);
    CHECK(w, "read module");
    CHECK(validate(w, n) == 0, "input valid");
    CHECK(block_of_load(w, n, 0) == 1 && block_of_load(w, n, 3) == 1, "all four loads start in block 1 (A)");
    uint32_t *o = NULL;
    size_t on = 0;
    char info[200];
    int r = lagfx_spv_variant_sink_input_loads(w, n, &o, &on, info, sizeof info);
    CHECK(r == 1 && o && on == n, "exactly one load moves, size unchanged: r=%d on=%zu n=%zu (%s)", r, on, n, info);
    /* file order after the move: b, c, d (block 1 = A), then a (block 2 = B) */
    CHECK(block_of_load(o, on, 3) == 2, "the Location 0 load is now in B, got block %d", block_of_load(o, on, 3));
    CHECK(block_of_load(o, on, 0) == 1 && block_of_load(o, on, 1) == 1 && block_of_load(o, on, 2) == 1, "the other three stay in A");
    CHECK(validate(o, on) == 0, "rewritten module valid");
    uint32_t *o2 = NULL;
    size_t on2 = 0;
    CHECK(lagfx_spv_variant_sink_input_loads(o, on, &o2, &on2, info, sizeof info) == 0 && !o2, "second run: nothing left to do");
    CHECK(lagfx_spv_variant_sink_input_loads(lagfx_stub_fs_spv, 32, &o2, &on2, info, sizeof info) == 0 && !o2, "stub fragment: not applicable");
    free(o);
    free(w);
    const char *real = getenv("LAGFX_TEST_SINK_FS");
    if (real && real[0]) {
        size_t rn = 0;
        uint32_t *rw = slurp(real, &rn);
        CHECK(rw, "read %s", real);
        uint32_t *ro = NULL;
        size_t ron = 0;
        r = lagfx_spv_variant_sink_input_loads(rw, rn, &ro, &ron, info, sizeof info);
        printf("real module %s: r=%d (%s)\n", real, r, info);
        CHECK(r >= 0, "real module malformed");
        if (r > 0) { CHECK(ron == rn, "size unchanged"); CHECK(validate(ro, ron) == 0, "real module valid after the rewrite"); }
        free(ro); free(rw);
    }
    unlink(path);
    printf("spv-sink-input-unit OK\n");
    return 0;
}
