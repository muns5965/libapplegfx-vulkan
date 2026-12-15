/*
 * libapplegfx-vulkan - the instance / base push-constant SPIR-V rewrite of the framebuffer-fetch split path (pure, no device)
 * tests/spv-instbase-unit.c
 *
 * SPDX-License-Identifier: MIT
 *
 * lagfx_spv_variant_instbase (src/vulkan/spv_variants.c; docs/field-audit-fetch-split.md section 7): every OpLoad of the InstanceIndex / BaseInstance / BaseVertex built-ins reads a PushConstant block
 * { uint inst_add, base_instance, base_vertex } instead (InstanceIndex: the load plus inst_add). Modules are the hand-written vertex shaders of arm64-fetch-split-unit (spirv-as, not Apple output).
 * Expected counts come from reading the .spvasm sources (not from the rewrite), the structure is checked by walking the output, every output is run through spirv-val when installed, and the cases the
 * rewrite must NOT touch / must refuse are checked: no built-in read (no output), a module that already has a PushConstant variable (refused), a truncated module (refused).
 */
#include "vulkan/spv_variants.h"
#include "arm64-fetch-split-shaders.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static int validate(const uint32_t *w, size_t n, const char *env, const char *what) {
    static int have = -1;
    if (have < 0) have = system("command -v spirv-val >/dev/null 2>&1") == 0;
    if (!have) { printf("note: spirv-val not installed, %s not validated\n", what); return 0; }
    char path[] = "/tmp/spv-instbase-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return 0;
    const ssize_t wr = write(fd, w, n * 4); close(fd);
    char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env %s %s", env, path);
    const int rc = wr == (ssize_t)(n * 4) ? system(cmd) : 1;
    unlink(path);
    if (rc != 0) printf("FAIL: spirv-val rejected %s\n", what);
    return rc != 0;
}

/* counts over a module: OpLoad of a variable decorated with one of the three built-ins; the push variable (storage class 9); OpDecorate Block; OpAccessChain into the push variable */
typedef struct { unsigned loads_of_builtin, push_vars, block_decor, chains_into_push, entry_wc; uint32_t entry_last; } cnt_t;
static cnt_t count(const uint32_t *w, size_t n) {
    cnt_t c; memset(&c, 0, sizeof c);
    uint32_t bound = w[3]; uint8_t *tgt = calloc(bound, 1); uint32_t pushv = 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        const uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        if (op == 71u && wc >= 4u && w[i + 2] == 11u && (w[i + 3] == 43u || w[i + 3] == 4425u || w[i + 3] == 4424u)) tgt[w[i + 1]] = 1;
        if (op == 71u && wc == 3u && w[i + 2] == 2u) c.block_decor++;
        if (op == 59u && w[i + 3] == 9u) c.push_vars++, pushv = w[i + 2];
        if (op == 15u) c.entry_wc = wc, c.entry_last = w[i + wc - 1u];
        if (op == 61u && tgt[w[i + 3]]) c.loads_of_builtin++;
        if (op == 65u && wc >= 5u && pushv && w[i + 3] == pushv) c.chains_into_push++;
    }
    free(tgt);
    return c;
}

typedef struct { const char *name; const uint32_t *w; size_t bytes; int loads; int in_loads_remaining; } sh_t;

int main(void) {
    /* name, module, OpLoads of the three built-ins in the .spvasm source, OpLoads of the built-ins that remain after the rewrite (InstanceIndex stays: it is read, then the offset is added) */
    const sh_t S[] = {
        { "ii (InstanceIndex)", k_vs_fs_ii_spv, sizeof k_vs_fs_ii_spv, 1, 1 },
        { "ib (InstanceIndex, BaseInstance)", k_vs_fs_ib_spv, sizeof k_vs_fs_ib_spv, 2, 1 },
        { "bv (BaseVertex)", k_vs_fs_bv_spv, sizeof k_vs_fs_bv_spv, 1, 0 },
        { "bo (BaseInstance)", k_vs_fs_bo_spv, sizeof k_vs_fs_bo_spv, 1, 0 },
        { "mii (mixed + InstanceIndex)", k_vs_fs_mii_spv, sizeof k_vs_fs_mii_spv, 1, 1 },
        { "mbv (mixed + BaseVertex)", k_vs_fs_mbv_spv, sizeof k_vs_fs_mbv_spv, 1, 0 },
        { "mib (mixed + InstanceIndex, BaseInstance)", k_vs_fs_mib_spv, sizeof k_vs_fs_mib_spv, 2, 1 },
        { "mxi (mixed + InstanceIndex)", k_vs_fs_mxi_spv, sizeof k_vs_fs_mxi_spv, 1, 1 },
        { "m4ib (four streams + InstanceIndex, BaseInstance)", k_vs_fs_m4ib_spv, sizeof k_vs_fs_m4ib_spv, 2, 1 },
        { "bvx (BaseVertex, VertexIndex)", k_vs_fs_bvx_spv, sizeof k_vs_fs_bvx_spv, 1, 0 },
        { "sib (signed InstanceIndex, BaseInstance)", k_vs_fs_sib_spv, sizeof k_vs_fs_sib_spv, 2, 1 },
    };
    unsigned nok = 0;
    for (unsigned i = 0; i < sizeof S / sizeof *S; i++) {
        const size_t nw = S[i].bytes / 4u; uint32_t *o = NULL; size_t on = 0; char info[200];
        const cnt_t before = count(S[i].w, nw);
        CHECK(before.loads_of_builtin == (unsigned)S[i].loads && before.push_vars == 0, "%s: source module has %u built-in loads (expected %d)", S[i].name, before.loads_of_builtin, S[i].loads);
        const int rc = lagfx_spv_variant_instbase(S[i].w, nw, &o, &on, info, sizeof info);
        CHECK(rc == S[i].loads && o && on > nw, "%s: rewrite returned %d (expected %d): %s", S[i].name, rc, S[i].loads, info);
        const cnt_t after = count(o, on);
        CHECK(after.push_vars == 1 && after.block_decor == 1, "%s: push constant variable / Block decoration: %u / %u", S[i].name, after.push_vars, after.block_decor);
        CHECK(after.chains_into_push == (unsigned)S[i].loads, "%s: %u access chains into the block (expected %d)", S[i].name, after.chains_into_push, S[i].loads);
        CHECK(after.loads_of_builtin == (unsigned)S[i].in_loads_remaining, "%s: %u built-in loads remain (expected %d)", S[i].name, after.loads_of_builtin, S[i].in_loads_remaining);
        CHECK(o[3] > S[i].w[3], "%s: id bound did not grow", S[i].name);
        if (validate(o, on, "vulkan1.1", S[i].name)) return 1;
        /* the same module again: it now has a PushConstant variable, the rewrite must refuse (no output) */
        uint32_t *o2 = NULL; size_t on2 = 0;
        const int rc2 = lagfx_spv_variant_instbase(o, on, &o2, &on2, info, sizeof info);
        CHECK(rc2 == -1 && !o2, "%s: a second rewrite returned %d (expected a refusal)", S[i].name, rc2);
        free(o);
        nok++;
    }
    /* no built-in read: no output, 0 */
    {
        uint32_t *o = (uint32_t *)0x1; size_t on = 7; char info[200];
        const int rc = lagfx_spv_variant_instbase(lagfx_stub_vs_spv, sizeof lagfx_stub_vs_spv / 4u, &o, &on, info, sizeof info);
        CHECK(rc == 0 && !o, "a module without the built-ins: returned %d", rc);
    }
    /* truncated / malformed: refused */
    {
        uint32_t *o = NULL; size_t on = 0; char info[200];
        CHECK(lagfx_spv_variant_instbase(k_vs_fs_ib_spv, 3, &o, &on, info, sizeof info) == -1 && !o, "a 3-word module was not refused");
        uint32_t bad[64]; memcpy(bad, k_vs_fs_ib_spv, sizeof bad); bad[5] = (bad[5] & 0xffffu) | 0xfffu << 16;   /* an instruction longer than the module */
        CHECK(lagfx_spv_variant_instbase(bad, 64, &o, &on, info, sizeof info) == -1 && !o, "an instruction past the end was not refused");
    }
    /* SPIR-V 1.4: the new variable joins the entry point's interface (every global the entry point uses) */
    {
        uint32_t w14[sizeof k_vs_fs_mib_spv / 4u]; memcpy(w14, k_vs_fs_mib_spv, sizeof w14); w14[1] = 0x00010400u;
        uint32_t *o = NULL; size_t on = 0; char info[200];
        const cnt_t before = count(w14, sizeof w14 / 4u);
        CHECK(lagfx_spv_variant_instbase(w14, sizeof w14 / 4u, &o, &on, info, sizeof info) == 2 && o, "1.4 module: rewrite failed: %s", info);
        const cnt_t after = count(o, on);
        CHECK(after.entry_wc == before.entry_wc + 1u, "1.4 module: OpEntryPoint grew by %d words (expected 1)", (int)after.entry_wc - (int)before.entry_wc);
        uint32_t pushv = 0; for (size_t i = 5; i < on; i += o[i] >> 16) if ((o[i] & 0xffffu) == 59u && o[i + 3] == 9u) pushv = o[i + 2];
        CHECK(pushv && after.entry_last == pushv, "1.4 module: the interface does not end with the push constant variable");
        if (validate(o, on, "vulkan1.2", "mib as SPIR-V 1.4")) return 1;
        free(o);
    }
    printf("PASS: spv instbase rewrite: %u shaders (counts, structure, spirv-val, double rewrite refused), no-built-in module untouched, malformed refused, SPIR-V 1.4 interface\n", nok);
    return 0;
}
