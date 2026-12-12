/* A runtime-specialized fragment module must present the original module's resource contract (lagfx_a64_conform_spec_bindings, arm64_pipeline.c): same binding numbers and kinds,
 * input attachments renumbered by InputAttachmentIndex. Checked on the real A2Xghfc AIR: the original module's binding table is what the pipeline layout was made from; the module
 * specialized for K-C must conform to it, and a table that lacks one of the module's resources must make it fail closed. Pure CPU. SPDX-License-Identifier: MIT */
#include "air/bitcode_reader.h"
#include "air2spv/air_spec.h"
#include "air2spv/spv_reflect.h"
#include "air2spv/translate.h"
#include "protocol/arm64_pipeline.h"
#include "protocol/spec_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LAGFX_TEST_FIXTURE_DIR
#define LAGFX_TEST_FIXTURE_DIR "fixtures"
#endif
static int g_bad;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_bad++; } } while (0)

int main(void) {
    char path[512]; snprintf(path, sizeof path, "%s/uber_a2xghfc_231501.air.bc", LAGFX_TEST_FIXTURE_DIR);
    FILE *f = fopen(path, "rb"); if (!f) { puts("SKIP: fixture missing"); return 77; }
    fseek(f, 0, SEEK_END); const long bn = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *bc = malloc((size_t)bn); if (fread(bc, 1, (size_t)bn, f) != (size_t)bn) return 1; fclose(f);
    lagfx_air2spv_set_narrow_int64(1);
    /* the captured vertex stage supplies the stage-in keys, as the resolver does (the fragment's input attachments appear with them) */
    lagfx_stage_keys_t vk; memset(&vk, 0, sizeof vk);
    {   snprintf(path, sizeof path, "%s/a2xghfc-spec-rt/vs.bc", LAGFX_TEST_FIXTURE_DIR);
        FILE *vf = fopen(path, "rb"); if (!vf) { puts("SKIP: vertex fixture missing"); return 77; }
        fseek(vf, 0, SEEK_END); const long vn = ftell(vf); fseek(vf, 0, SEEK_SET);
        uint8_t *vb = malloc((size_t)vn); if (fread(vb, 1, (size_t)vn, vf) != (size_t)vn) return 1; fclose(vf);
        lagfx_air_module_t *vm = NULL; uint8_t *vspv = NULL; size_t vsz = 0;
        CHECK(lagfx_air_module_open(vb, (size_t)vn, &vm) == LAGFX_OK && lagfx_air_stage_keys(vm, true, &vk), "vertex keys");
        (void)vspv; (void)vsz; lagfx_air_module_free(vm); free(vb); }
    /* the original module and its binding table (what a pipeline resolved from it carries) */
    lagfx_air_module_t *m = NULL; uint8_t *osp = NULL; size_t osz = 0;
    CHECK(lagfx_air_module_open(bc, (size_t)bn, &m) == LAGFX_OK && lagfx_air2spv_translate_module_ex(m, &vk, &osp, &osz) == LAGFX_OK && osp, "original did not translate");
    lagfx_air_arg_binding_t ab[LAGFX_A64_MAX_ARGS]; const size_t nab = lagfx_air_arg_bindings(m, ab, LAGFX_A64_MAX_ARGS);
    lagfx_air_module_free(m);
    lagfx_spv_offset_bindings(osp, osz, 16);
    lagfx_a64_bind_t bind[LAGFX_A64_MAX_BINDINGS]; uint32_t nb = 0; int why = 0;
    memset(bind, 0, sizeof bind);
    CHECK(lagfx_a64_map_stage_bindings(osp, osz, 1, ab, nab, true, true, bind, &nb, &why) == LAGFX_A64_MAP_OK && nb > 8, "binding map of the original: %u entries", nb);
    /* the specialized module */
    uint8_t cfg[52]; const char *hx = "1500000000000000000000000101ff000000000000000000000000000000ff000001030001010100000000010000000000000000";
    for (unsigned i = 0; i < 52; i++) { unsigned v; sscanf(hx + 2 * i, "%2x", &v); cfg[i] = (uint8_t)v; }
    uint8_t *ssp = NULL; size_t ssz = 0; lagfx_air_spec_info_t info;
    CHECK(lagfx_air_module_open(bc, (size_t)bn, &m) == LAGFX_OK, "open");
    CHECK(lagfx_air_specialize_buffer(m, 0, cfg, 52, &info) == LAGFX_OK && info.changed, "specialize");
    lagfx_air2spv_set_no_stub_fallback(1);
    CHECK(lagfx_air2spv_translate_module_ex(m, &vk, &ssp, &ssz) == LAGFX_OK && ssp, "specialized module did not translate");
    lagfx_air2spv_set_no_stub_fallback(0);
    lagfx_air_module_free(m);
    lagfx_spv_offset_bindings(ssp, ssz, 16);
    uint8_t *copy = malloc(ssz); memcpy(copy, ssp, ssz);
    CHECK(lagfx_a64_conform_spec_bindings(ssp, ssz, bind, nb), "the specialized module does not conform to the original's table");
    lagfx_spv_binding_t rb[LAGFX_A64_MAX_REFLECT]; const size_t nr = lagfx_spv_reflect_bindings(ssp, ssz, rb, LAGFX_A64_MAX_REFLECT);
    unsigned nia = 0;
    for (size_t i = 0; i < nr && nr <= LAGFX_A64_MAX_REFLECT; i++) if (rb[i].kind == LAGFX_SPV_BINDING_INPUT_ATTACHMENT) {
        nia++;
        unsigned j = 0; while (j < nb && !(bind[j].kind == LAGFX_A64_BIND_INPUT && bind[j].metal_index == (int16_t)rb[i].role_index)) j++;
        CHECK(j < nb && bind[j].binding == rb[i].binding, "input attachment %u not renumbered to the original's binding", rb[i].role_index);
    }
    CHECK(nia == 2u, "expected the 2 input attachments of the captured pair, got %u", nia);
    printf("INFO %zu bindings (%u input attachments) of the %zu byte specialized module conform to the original's %u\n", nr, nia, ssz, nb);
    /* fail closed: a table without buffer 0 / without any one resource the module uses */
    for (uint32_t drop = 0; drop < nb; drop++) {
        lagfx_a64_bind_t t2[LAGFX_A64_MAX_BINDINGS]; uint32_t n2 = 0;
        for (uint32_t i = 0; i < nb; i++) if (i != drop) t2[n2++] = bind[i];
        uint8_t *c2 = malloc(ssz); memcpy(c2, copy, ssz);
        const bool ok = lagfx_a64_conform_spec_bindings(c2, ssz, t2, n2);
        lagfx_spv_binding_t r2[LAGFX_A64_MAX_REFLECT]; const size_t nr2 = lagfx_spv_reflect_bindings(copy, ssz, r2, LAGFX_A64_MAX_REFLECT);
        bool used = false; for (size_t i = 0; i < nr2; i++) if (r2[i].binding == bind[drop].binding && r2[i].kind == bind[drop].kind) used = true;
        if (bind[drop].kind == LAGFX_A64_BIND_INPUT) { used = false; for (size_t i = 0; i < nr2; i++) if (r2[i].kind == LAGFX_SPV_BINDING_INPUT_ATTACHMENT && r2[i].role_index == (uint32_t)bind[drop].metal_index) used = true; }
        CHECK(ok == !used, "dropping table entry %u (binding %u kind %u, used by the module: %d): conform returned %d", drop, bind[drop].binding, bind[drop].kind, used, ok);
        free(c2);
    }
    CHECK(!lagfx_a64_conform_spec_bindings(copy, ssz - 2u, bind, nb), "a truncated module conformed");
    /* the product entry point (lagfx_a64_spec_fs_build): a miss builds and caches, a config that differs outside the mask is answered from the cache with the same identity and bytes */
    {   lagfx_specrt_clear();
        uint64_t rid1 = 0, rid2 = 0, rid3 = 0; uint8_t *s1 = NULL, *s2 = NULL; size_t z1 = 0, z2 = 0; unsigned ne; uint8_t cfg2[52]; memcpy(cfg2, cfg, 52); cfg2[49] ^= 0x42; cfg2[51] ^= 0x07;
        CHECK(lagfx_a64_spec_fs_build(bc, (size_t)bn, &vk, 16, 0x1111, 0x2222, false, true, cfg, 52, &rid1, &s1, &z1) == 1 && s1 && z1 == ssz, "build: miss");
        lagfx_specrt_stats(&ne, NULL, NULL); CHECK(ne == 1, "cache entries after the miss: %u", ne);
        CHECK(lagfx_a64_spec_fs_build(bc, (size_t)bn, &vk, 16, 0x1111, 0x2222, false, true, cfg2, 52, &rid2, &s2, &z2) == 1 && z2 == z1 && rid2 == rid1 && !memcmp(s1, s2, z1), "build: a config differing outside the mask must give the same module");
        lagfx_specrt_stats(&ne, NULL, NULL); CHECK(ne == 1, "cache entries after the hit: %u", ne);
        CHECK(lagfx_a64_spec_fs_build(bc, (size_t)bn, &vk, 16, 0x1111, 0x2222, false, true, cfg, 52, &rid3, NULL, NULL) == 1 && rid3 == rid1, "build: identity without the bytes");
        uint64_t r4 = 0; CHECK(lagfx_a64_spec_fs_build(bc, (size_t)bn, &vk, 16, 0x1111, 0x3333, false, true, cfg, 52, &r4, NULL, NULL) == 1, "build: another shader hash");
        lagfx_specrt_stats(&ne, NULL, NULL); CHECK(ne == 2, "another shader pair shares an entry: %u", ne);
        const uint8_t junk[16] = { 'B', 'C', 0xc0, 0xde, 1, 2, 3 };
        CHECK(lagfx_a64_spec_fs_build(junk, sizeof junk, &vk, 16, 0x1111, 0x4444, false, true, cfg, 52, &r4, NULL, NULL) == -1, "build: junk bitcode must fail");
        lagfx_specrt_stats(&ne, NULL, NULL); CHECK(ne == 3, "the failure is cached: %u", ne);
        CHECK(lagfx_a64_spec_fs_build(junk, sizeof junk, &vk, 16, 0x1111, 0x4444, false, true, cfg, 52, &r4, NULL, NULL) == -1, "build: cached failure");
        free(s1); free(s2); lagfx_specrt_clear(); }
    free(copy); free(ssp); free(osp); free(bc);
    puts(g_bad ? "FAIL spec-rt-conform" : "PASS spec-rt-conform");
    return g_bad != 0;
}
