/*
 * libapplegfx-vulkan -- [[base_vertex]] / [[base_instance]] vertex arguments (docs/external-air2ir3-comparison.md, difference D5)
 * tests/air2spv-vertex-base-unit.c
 * SPDX-License-Identifier: MIT
 *
 * Fixture tests/fixtures/spec_base_vertex.ll is HAND-WRITTEN IR (llvm-as), not Apple output: a vertex function with four uint arguments tagged
 * air.vertex_id, air.instance_id, air.base_vertex, air.base_instance (the metadata kind names are the ones Metal's front end writes for the MSL attributes
 * [[vertex_id]], [[instance_id]], [[base_vertex]], [[base_instance]]).
 *
 * Independent expected values (Vulkan / SPIR-V specification, not any other compiler's output):
 *   - [[vertex_id]]     -> BuiltIn VertexIndex   (42)
 *   - [[instance_id]]   -> BuiltIn InstanceIndex (43)
 *   - [[base_vertex]]   -> BuiltIn BaseVertex    (4424), needs Capability DrawParameters (4427)
 *   - [[base_instance]] -> BuiltIn BaseInstance  (4425), needs Capability DrawParameters (4427)
 * A base_vertex / base_instance argument must NOT be a second VertexIndex: it would read the vertex index, not the draw's base value.
 */
#include "air2spv/translate.h"
#include "air/bitcode_reader.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

static int g_fail;
#define EXPECT(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); g_fail++; } } while (0)

static uint8_t *slurp(const char *name, size_t *n) {
    static const char *dirs[] = { SRCDIR "/fixtures/", "tests/fixtures/", "../tests/fixtures/" };
    char path[512];
    for (size_t d = 0; d < sizeof dirs / sizeof dirs[0]; d++) {
        snprintf(path, sizeof path, "%s%s", dirs[d], name);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)sz);
        if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
        fclose(f); *n = (size_t)sz; return b;
    }
    return NULL;
}

int main(void) {
    size_t bn = 0; uint8_t *bc = slurp("spec_base_vertex.air.bc", &bn);
    if (!bc) { printf("FAIL: fixture not found\n"); return 1; }
    lagfx_air_module_t *m = NULL; uint8_t *spv = NULL; size_t sz = 0;
    if (lagfx_air_module_open(bc, bn, &m) != LAGFX_OK || !m) { printf("FAIL: module_open\n"); return 1; }
    lagfx_status_t st = lagfx_air2spv_translate_module_ex(m, NULL, &spv, &sz);
    if (st != LAGFX_OK || !spv) { printf("FAIL: translate st=%d\n", (int)st); return 1; }
    if (getenv("SPEC_DUMP")) { char o[256]; snprintf(o, sizeof o, "%s/spec_base_vertex.spv", getenv("SPEC_DUMP")); FILE *f = fopen(o, "wb"); if (f) { fwrite(spv, 1, sz, f); fclose(f); } }
    const uint32_t *w = (const uint32_t *)spv; size_t nw = sz / 4u;
    int vid = 0, iid = 0, bv = 0, bi = 0, drawparams = 0;
    for (size_t i = 5; i < nw;) {
        uint32_t wc = w[i] >> 16, op = w[i] & 0xffffu; if (!wc) break;
        if (op == 71u && wc == 4u && w[i + 2] == 11u) { vid += w[i + 3] == 42u; iid += w[i + 3] == 43u; bv += w[i + 3] == 4424u; bi += w[i + 3] == 4425u; }   /* OpDecorate id BuiltIn x */
        if (op == 17u && wc == 2u && w[i + 1] == 4427u) drawparams++;                                                                                   /* OpCapability DrawParameters */
        i += wc;
    }
    EXPECT(vid == 1, "VertexIndex builtins %d, want 1", vid);
    EXPECT(iid == 1, "InstanceIndex builtins %d, want 1", iid);
    EXPECT(bv == 1, "BaseVertex builtins %d, want 1 ([[base_vertex]] must not be a VertexIndex)", bv);
    EXPECT(bi == 1, "BaseInstance builtins %d, want 1 ([[base_instance]] must not be an InstanceIndex / VertexIndex)", bi);
    EXPECT(bv + bi == 0 || drawparams >= 1, "BaseVertex / BaseInstance used without Capability DrawParameters");
    free(spv); free(bc);
    if (g_fail) { printf("FAIL air2spv-vertex-base-unit: %d\n", g_fail); return 1; }
    printf("PASS air2spv-vertex-base-unit\n");
    return 0;
}
