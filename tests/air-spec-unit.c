/* Runtime config-driven specialization of the A2Xghfc uber fragment function (src/air2spv/air_spec.c), pure CPU, no Vulkan.
 *
 * Checks, on the captured A2Xghfc AIR (fixtures/uber_a2xghfc_231501.air.bc, 2534 instruction records in the entry function):
 *   - every config of the Y700 / S26 captures (configs the pre-built table covers AND the ones it does not: K-B, K-C ...) specializes, the translated module is valid-looking SPIR-V,
 *     needs no Int64 and is a small fraction of the original 286 KB;
 *   - the config bytes outside info.mask are NOT folded: a config that differs only there gives byte-identical SPIR-V (one cached module serves them all), a config that differs on a
 *     masked byte does not;
 *   - the specialization fails closed: bad arguments / a module without that buffer leave the module untouched; the translation of a specialized module never falls back to the
 *     reference stub (lagfx_air2spv_set_no_stub_fallback).
 * The pixel equivalence against the original module is spec-rt-pixel-equiv (lavapipe). SPDX-License-Identifier: MIT */
#include "air/bitcode_reader.h"
#include "air2spv/air_spec.h"
#include "air2spv/translate.h"
#include "vulkan/caps.h"
#include "spec-fs-y700-cfgs.h"
#include "spec-fs-s26-cfgs.h"
#include "spec-fs-y700b-cfgs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LAGFX_TEST_FIXTURE_DIR
#define LAGFX_TEST_FIXTURE_DIR "fixtures"
#endif
static int g_bad;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_bad++; } } while (0)

static uint8_t *slurp(const char *name, size_t *n) {
    char p[512]; snprintf(p, sizeof p, "%s/%s", LAGFX_TEST_FIXTURE_DIR, name);
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long s = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)s); if (b && fread(b, 1, (size_t)s, f) != (size_t)s) { free(b); b = NULL; }
    fclose(f); *n = (size_t)s; return b;
}
static void hex52(const char *h, uint8_t *o) { for (unsigned i = 0; i < 52; i++) { unsigned v; sscanf(h + 2 * i, "%2x", &v); o[i] = (uint8_t)v; } }

/* specialize + translate cfg; returns status of both: 0 ok */
static int build(const uint8_t *bc, size_t bn, const uint8_t cfg[52], lagfx_air_spec_info_t *info, uint8_t **spv, size_t *sz) {
    lagfx_air_module_t *m = NULL;
    *spv = NULL; *sz = 0;
    if (lagfx_air_module_open(bc, bn, &m) != LAGFX_OK) return 1;
    memset(info, 0, sizeof *info);
    lagfx_status_t st = lagfx_air_specialize_buffer(m, 0, cfg, 52, info);
    int rc = 0;
    if (st != LAGFX_OK || !info->changed) rc = 2;
    else {
        lagfx_air2spv_set_narrow_int64(1); lagfx_air2spv_set_no_stub_fallback(1);
        rc = lagfx_air2spv_translate_module_ex(m, NULL, spv, sz) == LAGFX_OK && *spv ? 0 : 3;
        lagfx_air2spv_set_no_stub_fallback(0);
    }
    lagfx_air_module_free(m);
    return rc;
}

int main(void) {
    size_t bn = 0; uint8_t *bc = slurp("uber_a2xghfc_231501.air.bc", &bn);
    if (!bc) { printf("SKIP: fixture missing\n"); return 77; }
    const char *kc_hex = "1500000000000000000000000101ff000000000000000000000000000000ff000001030001010100000000010000000000000000";   /* K-C: not in the pre-built table */
    const char *kb_hex = "0000000000000000000000000000ff000000000000000000000000000000ff0000003b0000010000010000010000000000bf4100";   /* K-B: the s03 key (the table rejected it) */
    uint8_t kc[52], kb[52]; hex52(kc_hex, kc); hex52(kb_hex, kb);

    /* 1. K-C: size and shape */
    {
        lagfx_air_spec_info_t in; uint8_t *spv; size_t sz;
        CHECK(build(bc, bn, kc, &in, &spv, &sz) == 0, "K-C did not specialize / translate (%s)", in.why);
        CHECK(in.insts_in > 2000u && in.insts_out < in.insts_in / 10u, "K-C instruction records %u -> %u", in.insts_in, in.insts_out);
        CHECK(in.blocks_out < in.blocks_in / 4u, "K-C blocks %u -> %u", in.blocks_in, in.blocks_out);
        CHECK(sz && sz < 16u * 1024u, "K-C module %zu bytes (the original is 286428)", sz);
        CHECK(spv && sz >= 20u && ((const uint32_t *)(const void *)spv)[0] == 0x07230203u, "K-C: not a SPIR-V module");
        uint32_t caps = 0; CHECK(spv && lagfx_spv_required_caps_ex(spv, sz, &caps) && !(caps & LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_INT64)), "K-C needs Int64 (caps 0x%x)", caps);
        CHECK(in.mask[0] == 0xff && in.mask[49] == 0 && in.mask[50] == 0 && in.mask[51] == 0, "K-C mask: byte0 %02x bytes49..51 %02x %02x %02x", in.mask[0], in.mask[49], in.mask[50], in.mask[51]);
        printf("INFO K-C: insts %u -> %u, blocks %u -> %u, br %u switch %u phi %u, module %zu bytes\n", in.insts_in, in.insts_out, in.blocks_in, in.blocks_out, in.br_decided, in.switch_decided, in.phis_replaced, sz);
        /* 2. the unmasked bytes are not folded: same SPIR-V; a masked byte is */
        uint8_t kc2[52]; memcpy(kc2, kc, 52); kc2[49] ^= 0x5a; kc2[51] ^= 0x33;
        lagfx_air_spec_info_t in2; uint8_t *spv2; size_t sz2;
        CHECK(build(bc, bn, kc2, &in2, &spv2, &sz2) == 0 && sz2 == sz && !memcmp(spv, spv2, sz), "a config that differs only outside the mask gives another module");
        free(spv2);
        uint8_t kc3[52]; memcpy(kc3, kc, 52); kc3[0] ^= 0x0a;
        lagfx_air_spec_info_t in3; uint8_t *spv3; size_t sz3;
        const int r3 = build(bc, bn, kc3, &in3, &spv3, &sz3);
        CHECK(r3 != 0 || sz3 != sz || memcmp(spv, spv3, sz), "a config that differs on a masked byte gives the same module");
        free(spv3); free(spv);
    }
    /* 3. K-B (rejected by the table): specializes at run time */
    {
        lagfx_air_spec_info_t in; uint8_t *spv; size_t sz;
        CHECK(build(bc, bn, kb, &in, &spv, &sz) == 0 && sz < 16u * 1024u, "K-B did not specialize (%s) / size %zu", in.why, sz);
        printf("INFO K-B: insts %u -> %u, module %zu bytes\n", in.insts_in, in.insts_out, sz);
        free(spv);
    }
    /* 4. every captured config */
    {
        const char *const *sets[3] = { k_y700_cfgs, k_s26_cfgs, k_y700b_cfgs };
        const unsigned ns[3] = { (unsigned)(sizeof k_y700_cfgs / sizeof *k_y700_cfgs), (unsigned)(sizeof k_s26_cfgs / sizeof *k_s26_cfgs), (unsigned)(sizeof k_y700b_cfgs / sizeof *k_y700b_cfgs) };
        unsigned total = 0, maxsz = 0, minsz = ~0u, flips = 0;
        for (unsigned s = 0; s < 3; s++) for (unsigned i = 0; i < ns[s]; i++) {
            uint8_t c[52]; hex52(sets[s][i], c);
            lagfx_air_spec_info_t in; uint8_t *spv; size_t sz;
            const int rc = build(bc, bn, c, &in, &spv, &sz);
            CHECK(rc == 0 && sz < 16u * 1024u, "set %u config %u: rc %d (%s) size %zu", s, i, rc, in.why, sz);
            if (rc == 0) { total++; if (sz > maxsz) maxsz = (unsigned)sz; if (sz < minsz) minsz = (unsigned)sz; }
            /* soundness of the mask: flipping ANY single byte outside it must give the byte-identical module (the byte is read at run time, never folded). If a decision depended on a
             * byte the mask misses, the cache (spec_rt.h) would serve a wrong module for a config that agrees only on the mask. */
            for (unsigned b = 0; rc == 0 && b < 52u; b++) {
                if (in.mask[b]) continue;
                uint8_t d[52]; memcpy(d, c, 52); d[b] ^= 0xa5u;
                lagfx_air_spec_info_t in2; uint8_t *spv2; size_t sz2;
                const int r2 = build(bc, bn, d, &in2, &spv2, &sz2);
                CHECK(r2 == 0 && sz2 == sz && !memcmp(spv, spv2, sz), "set %u config %u: flipping the unmasked byte %u changed the module", s, i, b);
                flips++; free(spv2);
            }
            free(spv);
        }
        printf("INFO %u captured configs specialized, module sizes %u .. %u bytes, %u unmasked-byte flips gave identical modules\n", total, minsz, maxsz, flips);
    }
    /* 5. fails closed */
    {
        lagfx_air_module_t *m = NULL; lagfx_air_spec_info_t in; uint8_t c[52]; memset(c, 0, sizeof c);
        CHECK(lagfx_air_module_open(bc, bn, &m) == LAGFX_OK, "open");
        CHECK(lagfx_air_specialize_buffer(m, 0, c, 0, &in) != LAGFX_OK, "cfg_len 0 accepted");
        CHECK(lagfx_air_specialize_buffer(m, 0, c, 65, &in) != LAGFX_OK, "cfg_len 65 accepted");
        CHECK(lagfx_air_specialize_buffer(m, 31, c, 52, &in) != LAGFX_OK, "a buffer index the function does not have was accepted");
        CHECK(!lagfx_air_module_has_body_override(m, lagfx_air_entry_function(m)), "a failed specialization left a body override");
        lagfx_air_module_free(m);
    }
    free(bc);
    puts(g_bad ? "FAIL air-spec" : "PASS air-spec");
    return g_bad != 0;
}
