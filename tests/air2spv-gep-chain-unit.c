/* GEP-of-GEP chains (`%b = gep float, %buf, n ; %q = gep float, %b, k`), checked on the SPIR-V the translator emits for hand-written fixtures (tests/fixtures/gep_chain_*.air.bc, NOT Apple output;
 * gen-gep-chain-fixtures.py). Bug: the first index of a GEP whose base is another GEP result was dropped, so every %q aliased %b (one OpAccessChain, N accesses to one address).
 * Per fixture the number of DISTINCT pointer ids used by OpLoad / OpStore is compared with the number of distinct addresses the kernel touches (written here from the fixture, not taken from the
 * translator), and spirv-val (vulkan1.3) is run when installed. Real module: `air2spv-gep-chain-unit real` (env LAGFX_UBER_AIR = the captured A2Xghfc fragment AIR, else SKIP 77): the
 * helper's 12 loads at offsets 0..11 must not all read one address. Scope: host, SPIR-V text level; no device. Mutation: only LAGFX_TEST_MUTATION=1 (folding off) is registered for this unit test (it must fail with the `FAIL: gep_chain_*.air.bc translate` message, enforced by tests/mutation-expect.sh); 2 / 3 (corrupted folded offset) change values, not the SPIR-V shape this test counts, and are covered by air2spv-gep-chain-lavapipe.c; mode 4 (offset unresolved) is driven from inside this test.
 * SPDX-License-Identifier: MIT */
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "air/bitcode_reader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int lagfx_air2spv_test_gep_chain_mode;
static uint8_t *slurp(const char *name, size_t *n) {
    char path[512]; const char *dirs[] = { SRCDIR "/fixtures/", "tests/fixtures/", "" };
    for (int d = 0; d < 3; d++) {
        snprintf(path, sizeof path, "%s%s", dirs[d], name);
        FILE *f = fopen(path, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)sz);
        if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
        fclose(f); *n = (size_t)sz; return b;
    }
    return NULL;
}
static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_fail = 1; } } while (0)

/* distinct pointer ids of OpLoad (61) / OpStore (62) whose pointer is produced by an access chain (65..67, 70) */
static void scan(const uint32_t *w, size_t n, uint32_t *ids, size_t *nid, uint32_t op, size_t *nchains, size_t *nptrchains, uint32_t half_ty, size_t *max_same) {
    size_t cap = 4096; uint32_t chain_res[4096]; size_t nc = 0; *nid = 0; *nchains = 0; *nptrchains = 0;
    uint32_t cnt_id[4096]; size_t cnt[4096]; size_t ncnt = 0; *max_same = 0;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        uint32_t o = w[i] & 0xffffu;
        if ((o == 65 || o == 66 || o == 67 || o == 70) && nc < cap) { chain_res[nc++] = w[i + 2]; (*(o == 67 || o == 70 ? nptrchains : nchains))++; }
        if (o == op) {
            uint32_t p = (op == 61) ? w[i + 3] : w[i + 1];
            if (op == 61 && half_ty && w[i + 1] != half_ty) continue;
            int isc = 0; for (size_t k = 0; k < nc; k++) if (chain_res[k] == p) { isc = 1; break; }
            if (!isc) continue;
            size_t k; for (k = 0; k < *nid; k++) if (ids[k] == p) break;
            if (k == *nid && *nid < cap) ids[(*nid)++] = p;
            for (k = 0; k < ncnt; k++) if (cnt_id[k] == p) break;
            if (k == ncnt && ncnt < cap) { cnt_id[ncnt] = p; cnt[ncnt++] = 0; }
            if (k < ncnt && ++cnt[k] > *max_same) *max_same = cnt[k];
        }
    }
}
static uint32_t find_half(const uint32_t *w, size_t n) { for (size_t i = 5; i < n; i += w[i] >> 16) if ((w[i] & 0xffffu) == 22 && w[i + 2] == 16) return w[i + 1]; return 0; }   /* OpTypeFloat 16 */

static int validate(const char *name, const uint32_t *w, size_t n) {
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) { printf("  %s: spirv-val not installed -- NOT validated\n", name); return 0; }
    char path[] = "/tmp/gepchain-XXXXXX"; int fd = mkstemp(path); if (fd < 0) return 1;
    FILE *f = fdopen(fd, "wb"); fwrite(w, 4, n, f); fclose(f);
    char cmd[300]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.3 %s >/dev/null 2>&1", path);
    int rc = system(cmd); unlink(path); return rc;
}
static int translate(const char *fx, uint8_t **spv, size_t *sn, lagfx_air_module_t **m) {
    size_t an = 0; uint8_t *air = slurp(fx, &an);
    if (!air) { printf("FAIL: fixture %s not found\n", fx); return 1; }
    if (lagfx_air_module_open(air, an, m) != LAGFX_OK || !*m) { printf("FAIL: %s open\n", fx); return 1; }
    if (lagfx_air2spv_translate_module(*m, spv, sn) != LAGFX_OK || !*spv) { printf("FAIL: %s translate\n", fx); return 1; }
    return 0;
}
/* want_loads / want_stores: distinct addresses the kernel touches (loads, stores) through access chains. validate_it = 0 for the threadgroup fixture: the translator's Workgroup-variable layout
 * is rejected by spirv-val already for the pre-existing reference fixture threadgroup_arg_f32.air.bc ("EntryPoint is in an invalid layout section"), unrelated to GEPs. */
static void one(const char *fx, size_t want_loads, size_t want_stores, size_t want_ac_min, int validate_it, int half) {
    uint8_t *spv; size_t sn; lagfx_air_module_t *m;
    if (translate(fx, &spv, &sn, &m)) { g_fail = 1; return; }
    const uint32_t *w = (const uint32_t *)(const void *)spv; size_t n = sn / 4;
    uint32_t ids[4096]; size_t nl, ns, nac, npac, mx;
    scan(w, n, ids, &nl, 61, &nac, &npac, half ? find_half(w, n) : 0, &mx);
    size_t nac_all = nac + npac;
    scan(w, n, ids, &ns, 62, &nac, &npac, 0, &mx);
    int bad = (nl != want_loads) || (ns != want_stores) || nac_all < want_ac_min;
    CHECK(!bad, "%s: distinct load addresses %zu (want %zu), distinct store addresses %zu (want %zu), access chains %zu (want >= %zu)", fx, nl, want_loads, ns, want_stores, nac_all, want_ac_min);
    if (validate_it) CHECK(validate(fx, w, n) == 0, "%s: spirv-val rejects the translation", fx);
    else printf("  %s: spirv-val NOT run (pre-existing layout rejection of every threadgroup-argument module)\n", fx);
    if (!bad) printf("PASS %s: %zu load / %zu store addresses distinct, %zu access chains\n", fx, nl, ns, nac_all);
    free(spv); lagfx_air_module_free(m);
}
static int real(void) {
    const char *p = getenv("LAGFX_UBER_AIR");
    if (!p || !p[0]) { printf("SKIP: LAGFX_UBER_AIR (captured A2Xghfc fragment AIR, module 35024e60e414abf4) not set\n"); return 77; }
    FILE *f = fopen(p, "rb"); if (!f) { printf("FAIL: cannot open %s\n", p); return 1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f); uint8_t *bc = malloc((size_t)sz);
    if (fread(bc, 1, (size_t)sz, f) != (size_t)sz) { printf("FAIL: read\n"); return 1; }
    fclose(f);
    lagfx_air_module_t *m = NULL; if (lagfx_air_module_open(bc, (size_t)sz, &m) != LAGFX_OK || !m) { printf("FAIL: not an AIR module\n"); return 1; }
    uint8_t *spv = NULL; size_t sn = 0;
    if (lagfx_air2spv_translate_module(m, &spv, &sn) != LAGFX_OK || !spv) { printf("FAIL: translate\n"); return 1; }
    const uint32_t *w = (const uint32_t *)(const void *)spv; size_t n = sn / 4;
    uint32_t ids[4096]; size_t nl, nac, npac, mx;
    scan(w, n, ids, &nl, 61, &nac, &npac, find_half(w, n), &mx);
    printf("A2Xghfc: distinct half-load addresses %zu, most loads through one pointer %zu, OpAccessChain %zu, OpPtrAccessChain %zu\n", nl, mx, nac, npac);
    CHECK(mx < 12, "one pointer is loaded %zu times (the 12 offset-0..11 loads of the helper collapsed onto one address)", mx);
    CHECK(validate("A2Xghfc", w, n) == 0, "spirv-val rejects the translation");
    if (g_fail) return 1;
    printf("PASS real A2Xghfc\n"); return 0;
}
int main(int argc, char **argv) {
    const char *mu = getenv("LAGFX_TEST_MUTATION"); if (mu) lagfx_air2spv_test_gep_chain_mode = atoi(mu);
    if (argc > 1 && !strcmp(argv[1], "real")) return real();
    {   /* an address that cannot be expressed must REFUSE the module (default) and only translate (wrong address, loud) under LAGFX_ALLOW_GEP_ADDR_LOSS=1 */
        int save = lagfx_air2spv_test_gep_chain_mode; lagfx_air2spv_test_gep_chain_mode = 4;
        size_t an = 0; uint8_t *air = slurp("gep_chain_gg.air.bc", &an); lagfx_air_module_t *m = NULL; uint8_t *spv = NULL; size_t sn = 0;
        CHECK(air && lagfx_air_module_open(air, an, &m) == LAGFX_OK && m, "refusal fixture open");
        unsetenv("LAGFX_ALLOW_GEP_ADDR_LOSS");
        int rc = lagfx_air2spv_translate_module(m, &spv, &sn); free(spv); spv = NULL;
        CHECK(rc != LAGFX_OK, "a GEP whose address cannot be expressed did not refuse the module (rc=%d)", rc);
        setenv("LAGFX_ALLOW_GEP_ADDR_LOSS", "1", 1);
        rc = lagfx_air2spv_translate_module(m, &spv, &sn); free(spv);
        CHECK(rc == LAGFX_OK, "LAGFX_ALLOW_GEP_ADDR_LOSS=1 must translate anyway (rc=%d)", rc);
        unsetenv("LAGFX_ALLOW_GEP_ADDR_LOSS");
        if (m) lagfx_air_module_free(m); free(air); lagfx_air2spv_test_gep_chain_mode = save;
        /* a REAL inexpressible shape (no seam): first index != 0 on a select-of-pointers base (no address-chain record) */
        air = slurp("gep_chain_lost.air.bc", &an); m = NULL; spv = NULL;
        CHECK(air && lagfx_air_module_open(air, an, &m) == LAGFX_OK && m, "lost fixture open");
        unsetenv("LAGFX_ALLOW_GEP_ADDR_LOSS");
        rc = lagfx_air2spv_translate_module(m, &spv, &sn); free(spv); spv = NULL;
        CHECK(rc != LAGFX_OK, "gep_chain_lost: a GEP with a non-zero first index on an unrecorded base was translated (rc=%d)", rc);
        setenv("LAGFX_ALLOW_GEP_ADDR_LOSS", "true", 1);   /* only exactly "1" overrides */
        rc = lagfx_air2spv_translate_module(m, &spv, &sn); free(spv); spv = NULL;
        CHECK(rc != LAGFX_OK, "LAGFX_ALLOW_GEP_ADDR_LOSS=true must NOT override (rc=%d)", rc);
        setenv("LAGFX_ALLOW_GEP_ADDR_LOSS", "1", 1);
        rc = lagfx_air2spv_translate_module(m, &spv, &sn); free(spv);
        CHECK(rc == LAGFX_OK, "gep_chain_lost with LAGFX_ALLOW_GEP_ADDR_LOSS=1 must translate (rc=%d)", rc);
        unsetenv("LAGFX_ALLOW_GEP_ADDR_LOSS");
        if (m) lagfx_air_module_free(m); free(air);
        if (!g_fail) printf("PASS refusal of an inexpressible GEP address (default) / allow override\n");
    }
    one("gep_chain_gg.air.bc", 0, 4, 4, 1, 0);
    {   /* i32 + i64 dynamic indices: the sum must be a 64-bit OpIAdd (the wider operand is the type donor), never a truncation to 32 bits */
        uint8_t *spv; size_t sn; lagfx_air_module_t *m;
        if (translate("gep_chain_mixw.air.bc", &spv, &sn, &m)) g_fail = 1;
        else {
            const uint32_t *w = (const uint32_t *)(const void *)spv; size_t n = sn / 4; uint32_t u64 = 0; size_t add64 = 0;
            for (size_t i = 5; i < n; i += w[i] >> 16) if ((w[i] & 0xffffu) == 21 && w[i + 2] == 64u) u64 = w[i + 1];
            for (size_t i = 5; i < n; i += w[i] >> 16) if ((w[i] & 0xffffu) == 128 && u64 && w[i + 1] == u64) add64++;
            CHECK(add64 >= 4, "gep_chain_mixw: %zu 64-bit OpIAdd (want >= 4: the i32 + i64 folds)", add64);
            CHECK(validate("gep_chain_mixw.air.bc", w, n) == 0, "gep_chain_mixw: spirv-val rejects");
            if (add64 >= 4) printf("PASS gep_chain_mixw: %zu 64-bit index sums\n", add64);
            free(spv); lagfx_air_module_free(m);
        }
    }        /* out[4t+k], k=0..3: 4 stores */
    one("gep_chain_rw.air.bc", 8, 8, 16, 1, 0);       /* 8 loads off in, 8 stores off out */
    one("gep_chain_half.air.bc", 8, 8, 16, 1, 1);
    one("gep_chain_u8.air.bc", 8, 8, 16, 1, 0);
    one("gep_chain_vec.air.bc", 5, 5, 10, 1, 0);      /* 4 float4 + 1 lane loads; 4 float4 + 1 lane stores */
    one("gep_chain_tg.air.bc", 1, 2, 3, 0, 0);        /* workgroup: 1 read address; stores: workgroup + out */
    one("gep_chain_helper.air.bc", 4, 1, 4, 1, 0);    /* helper walks p[i], p[i+1], p[i+2], p[i+5] */
    if (!g_fail) printf("PASS air2spv-gep-chain-unit\n");
    return g_fail;
}
