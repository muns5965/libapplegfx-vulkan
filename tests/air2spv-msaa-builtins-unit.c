/* Fragment built-in inputs named by the MSAA / face / point AIR tags: air.point_coord, air.front_facing, air.sample_id, air.sample_mask (input).
 *   air.point_coord  : seen in a REAL guest module (A2Xghfc, docs/opundef-audit.md section 4) -> must become BuiltIn PointCoord (CHECKed).
 *   air.front_facing / air.sample_id : implemented (BuiltIn FrontFacing 17 / SampleId 18 + Capability SampleRateShading, gated by LAGFX_VK_CAP_SAMPLE_RATE). The spellings are documented only by
 *     air2ir3 (MIT, translator_args.cpp:263-267), no guest module in the repos uses them (0 of 68 modules of the Y700 / S26 exports); the fixtures are hand-written AIR (llvm-as), NOT Apple output.
 *     CHECKed here: the SPIR-V shape. The rendered behaviour is tests/air2spv-face-sample-lavapipe.c.
 *   air.sample_mask (input) : implemented: BuiltIn SampleMask (20), an Input array uint[1], Flat, element 0 loaded as the argument; NO capability beyond Shader and no device feature (in particular
 *     no SampleRateShading, no LAGFX_VK_CAP_SAMPLE_RATE: CHECKed). The INPUT spelling "air.sample_mask" is INFERRED (air2ir3 only uses it for the output). Rendered behaviour: tests/air2spv-face-sample-lavapipe.c.
 * The vertex module only supplies the paired output keys (the fragment built-in handling is keyed). SPDX-License-Identifier: MIT */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include "air/bitcode_reader.h"
#include "air2spv/translate.h"
#include "vulkan/caps.h"
#ifndef SRCDIR
#define SRCDIR "."
#endif
static int g_fail, g_skip;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); g_fail++; } else { printf("ok:   " __VA_ARGS__); printf("\n"); } } while (0)

static uint8_t *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb"); if (!f) return NULL; fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET); if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *b = malloc((size_t)sz); if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; } fclose(f); *n = (size_t)sz; return b;
}
static lagfx_air_module_t *open_fix(const char *rel) {
    char path[600]; snprintf(path, sizeof path, SRCDIR "/fixtures/%s", rel);
    size_t n = 0; uint8_t *air = slurp(path, &n); if (!air) { printf("missing fixture %s\n", path); exit(1); }
    lagfx_air_module_t *m = NULL; if (lagfx_air_module_open(air, n, &m) != LAGFX_OK || !m) { printf("fixture %s does not parse\n", rel); exit(1); }
    return m;   /* `air` stays allocated on purpose (the module may point into it); this is a one-shot test */
}
static int run_val(const void *spv, size_t bytes) {
    char tmpl[] = "/tmp/msaa-bi-XXXXXX"; int fd = mkstemp(tmpl); if (fd < 0) return -1;
    if (write(fd, spv, bytes) != (ssize_t)bytes) { close(fd); unlink(tmpl); return -1; } close(fd);
    char cmd[256]; snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.2 %s >/dev/null 2>&1", tmpl);
    int st = system(cmd); unlink(tmpl);
    return (st == -1 || !WIFEXITED(st) || WEXITSTATUS(st) == 127) ? -1 : WEXITSTATUS(st) == 0 ? 0 : 1;
}
/* number of OpDecorate BuiltIn <b> and of OpDecorate Location on an Input-class variable */
static unsigned count_builtin(const uint32_t *w, size_t nw, uint32_t b) {
    unsigned n = 0; for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break; if (op == 71u && wc >= 4u && w[i + 2] == 11u && w[i + 3] == b) n++; i += wc; } return n;
}
/* OpDecorate <any> <decoration> (no operand) and OpCapability <cap> counts */
static unsigned count_decoration(const uint32_t *w, size_t nw, uint32_t d) {
    unsigned n = 0; for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break; if (op == 71u && wc >= 3u && w[i + 2] == d) n++; i += wc; } return n;
}
static unsigned count_capability(const uint32_t *w, size_t nw, uint32_t cap) {
    unsigned n = 0; for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break; if (op == 17u && wc >= 2u && w[i + 1] == cap) n++; i += wc; } return n;
}
/* value of the OpConstant <id> (32-bit scalar), or ~0u when it is not one */
static uint32_t const_value(const uint32_t *w, size_t nw, uint32_t id) {
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break; if (op == 43u && wc == 4u && w[i + 2] == id) return w[i + 3]; i += wc; } return ~0u;
}
/* the constant index of every OpAccessChain (one-index chains): a SampleMask[1] read of a one-element array is undefined, spirv-val and lavapipe accept it silently */
static int access_chain_index(const uint32_t *w, size_t nw, unsigned *count) {
    int bad = 0; *count = 0;
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break;
        if (op == 65u && wc == 5u) { (*count)++; if (const_value(w, nw, w[i + 4]) != 0u) bad++; } i += wc; }
    return bad;
}
/* Input variables decorated Location (user varyings) */
static unsigned count_input_locations(const uint32_t *w, size_t nw) {
    unsigned n = 0;
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break;
        if (op == 71u && wc >= 4u && w[i + 2] == 30u) { uint32_t id = w[i + 1];
            for (size_t j = 5; j < nw;) { uint32_t o2 = w[j] & 0xffffu, c2 = w[j] >> 16; if (!c2) break; if (o2 == 59u && w[j + 2] == id && w[j + 3] == 1u) n++; j += c2; } }
        i += wc; }
    return n;
}
typedef struct { uint8_t *spv; size_t bytes; bool ok; } xl_t;
static xl_t xlate(const char *frag, const lagfx_stage_keys_t *vso) {
    xl_t r = { 0 }; lagfx_air_module_t *m = open_fix(frag);
    r.ok = lagfx_air2spv_translate_module_ex(m, vso, &r.spv, &r.bytes) == LAGFX_OK && r.spv && r.bytes >= 20u;
    return r;
}
int main(void) {
    lagfx_stage_keys_t vk; memset(&vk, 0, sizeof vk);
    lagfx_air_module_t *vm = open_fix("metalref-air/s3f_vtx_prims_apple.air.bc");
    CHECK(lagfx_air_stage_keys(vm, true, &vk), "the vertex fixture supplies output keys");

    /* air.point_coord: BuiltIn PointCoord (16), no Location input for it */
    xl_t pc = xlate("msaa_point_coord_fragment.air.bc", &vk);
    CHECK(pc.ok, "point_coord fragment translates");
    if (pc.ok) {
        const uint32_t *w = (const uint32_t *)(const void *)pc.spv; size_t nw = pc.bytes / 4u;
        CHECK(count_builtin(w, nw, 16u) == 1u, "point_coord -> exactly one BuiltIn PointCoord variable");
        CHECK(count_input_locations(w, nw) == 0u, "point_coord is not a Location varying (%u Location input(s))", count_input_locations(w, nw));
        int v = run_val(pc.spv, pc.bytes); if (v < 0) { g_skip = 1; printf("skip: spirv-val not available\n"); } else CHECK(v == 0, "point_coord module passes spirv-val vulkan1.2");
    }
    /* air.front_facing: BuiltIn FrontFacing (17), a bool Input, no Flat, no Location. Implemented (spelling from air2ir3 / the MSL attribute name only: no guest module uses it). */
    xl_t ff = xlate("msaa_front_facing_fragment.air.bc", &vk);
    CHECK(ff.ok, "front_facing fragment translates");
    if (ff.ok) {
        const uint32_t *w = (const uint32_t *)(const void *)ff.spv; size_t nw = ff.bytes / 4u;
        CHECK(count_builtin(w, nw, 17u) == 1u, "front_facing -> exactly one BuiltIn FrontFacing variable (%u)", count_builtin(w, nw, 17u));
        CHECK(count_input_locations(w, nw) == 0u, "front_facing is not a Location varying");
        CHECK(count_decoration(w, nw, 14u /* Flat */) == 0u, "front_facing (a bool) is not decorated Flat");
        int v = run_val(ff.spv, ff.bytes); if (v < 0) g_skip = 1; else CHECK(v == 0, "front_facing module passes spirv-val vulkan1.2");
    }
    /* air.sample_id: BuiltIn SampleId (18), uint Input, Flat, Capability SampleRateShading (35); the capability is visible to the device-capability gate. */
    xl_t sid = xlate("msaa_sample_id_fragment.air.bc", &vk);
    CHECK(sid.ok, "sample_id fragment translates");
    if (sid.ok) {
        const uint32_t *w = (const uint32_t *)(const void *)sid.spv; size_t nw = sid.bytes / 4u;
        CHECK(count_builtin(w, nw, 18u) == 1u, "sample_id -> exactly one BuiltIn SampleId variable (%u)", count_builtin(w, nw, 18u));
        CHECK(count_input_locations(w, nw) == 0u, "sample_id is not a Location varying");
        CHECK(count_decoration(w, nw, 14u /* Flat */) == 1u, "sample_id (an integer Input) is decorated Flat (%u)", count_decoration(w, nw, 14u));
        CHECK(count_capability(w, nw, 35u) == 1u, "Capability SampleRateShading declared once (%u)", count_capability(w, nw, 35u));
        uint32_t req = 0; CHECK(lagfx_spv_required_caps_ex(sid.spv, sid.bytes, &req) && (req & LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_SAMPLE_RATE)), "the capability gate sees SampleRateShading (mask 0x%x)", req);
        int v = run_val(sid.spv, sid.bytes); if (v < 0) g_skip = 1; else CHECK(v == 0, "sample_id module passes spirv-val vulkan1.2");
    }
    /* air.sample_mask (input): BuiltIn SampleMask (20), Input array uint[1], Flat; no SampleRateShading capability; never a varying */
    {
        xl_t s = xlate("msaa_sample_mask_in_fragment.air.bc", &vk);
        CHECK(s.ok, "msaa_sample_mask_in_fragment.air.bc translates");
        if (s.ok) {
            const uint32_t *w = (const uint32_t *)(const void *)s.spv; size_t nw = s.bytes / 4u;
            CHECK(count_builtin(w, nw, 20u) == 1u, "sample_mask -> exactly one BuiltIn SampleMask variable (%u)", count_builtin(w, nw, 20u));
            CHECK(count_input_locations(w, nw) == 0u, "sample_mask never becomes a Location varying (%u)", count_input_locations(w, nw));
            CHECK(count_decoration(w, nw, 14u /* Flat */) == 1u, "sample_mask (integer Input) is decorated Flat (%u)", count_decoration(w, nw, 14u));
            CHECK(count_capability(w, nw, 35u) == 0u, "sample_mask needs no SampleRateShading capability (%u)", count_capability(w, nw, 35u));
            unsigned nac = 0; int badidx = access_chain_index(w, nw, &nac);
            CHECK(nac == 1u && badidx == 0, "sample_mask is read through exactly one OpAccessChain with constant index 0 (%u chain(s), %d with another index)", nac, badidx);
            uint32_t req = 0; CHECK(lagfx_spv_required_caps_ex(s.spv, s.bytes, &req) && !(req & LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_SAMPLE_RATE)), "the capability gate does not require sample_rate for sample_mask (mask 0x%x)", req);
            int v = run_val(s.spv, s.bytes); if (v < 0) g_skip = 1; else CHECK(v == 0, "sample_mask module passes spirv-val vulkan1.2");
        }
    }
    printf("%s (%d failure(s))\n", g_fail ? "FAILED" : "PASSED", g_fail);
    return g_fail ? 1 : g_skip ? 77 : 0;
}
