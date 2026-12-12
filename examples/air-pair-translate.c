/*
 * libapplegfx-vulkan — offline vertex + fragment AIR -> SPIR-V pair translation, as the resolver does it
 * examples/air-pair-translate.c
 *
 * SPDX-License-Identifier: MIT
 *
 * Translates <vs.air.bc> (stage keys out) and <fs.air.bc> (translated with the vertex keys), moves the fragment bindings to their own range exactly like
 * lagfx_a64_pipeline_resolve(), writes <prefix>.vs.spv / <prefix>.fs.spv and prints the descriptor binding table of each stage and of the merged set-0 layout
 * (kind, stages, input-attachment index) plus every set+binding that carries two incompatible descriptor types. Used to produce before/after tables of a translator
 * change on a captured pair (the bundle directories of the pipeline-failure dumps hold vs.bc / fs.bc).
 *
 *   usage: air-pair-translate <vs.air.bc> <fs.air.bc> <out-prefix> [--spec <52-byte config hex>]
 *   --spec: the fragment function is first specialized for that Buffer0 config (air_spec.h; the runtime pass) and the result printed; with the specialization the module
 *           is translated with no stub fallback.
 *   exit:  0 = translated, no collision; 1 = translate / I/O failure; 3 = translated but the table has a collision (the SPIR-V is still written)
 */
#include "air/bitcode_reader.h"
#include "air2spv/air_spec.h"
#include "air2spv/binding_alloc.h"
#include "air2spv/spv_reflect.h"
#include "air2spv/translate.h"
#include "air2spv/translate_function.h"
#include "libapplegfx-vulkan.h"
#include "protocol/arm64_pipeline.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *slurp(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return NULL; }
    uint8_t *buf = malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(buf); return NULL; }
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

static const char *kind_name(lagfx_spv_binding_kind_t k) {
    switch (k) {
    case LAGFX_SPV_BINDING_SAMPLED_IMAGE: return "SAMPLED_IMAGE";
    case LAGFX_SPV_BINDING_SAMPLER: return "SAMPLER";
    case LAGFX_SPV_BINDING_STORAGE_BUFFER: return "STORAGE_BUFFER";
    case LAGFX_SPV_BINDING_INPUT_ATTACHMENT: return "INPUT_ATTACHMENT";
    case LAGFX_SPV_BINDING_STORAGE_IMAGE: return "STORAGE_IMAGE";
    default: return "?";
    }
}

static int write_file(const char *path, const uint8_t *d, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(d, 1, n, f) != n) { if (f) fclose(f); return 1; }
    return fclose(f) != 0;
}

#define MAXB 256u
static int table(const char *label, const uint8_t *spv, size_t n, lagfx_spv_binding_t *out, size_t *nout) {
    size_t t = lagfx_spv_reflect_bindings(spv, n, out, MAXB);
    if (t > MAXB) { printf("%s: %zu bindings (more than the %u this tool prints)\n", label, t, MAXB); t = MAXB; }
    *nout = t;
    printf("== %s: %zu variable(s) with set+binding\n", label, t);
    for (size_t i = 0; i < t; i++) printf("  set %u binding %-3u %-16s%s\n", out[i].set, out[i].binding, kind_name(out[i].kind), "");
    return 0;
}

int main(int argc, char **argv) {
    { const char *k = getenv("LAGFX_KEEP_UNUSED_BUFFER_ARGS"); if (k && k[0] == '1') lagfx_air2spv_set_keep_unused_buffer_args(1); }
    { const char *k = getenv("LAGFX_NARROW_INT64"); if (k && k[0] == '1') lagfx_air2spv_set_narrow_int64(1); }   /* the product's Int64 narrowing (arm64_pipeline.c) for a device without shaderInt64: used by tools/spec-config */
    const char *spec_hex = NULL;
    if (argc == 6 && !strcmp(argv[4], "--spec")) { spec_hex = argv[5]; argc = 4; }
    if (argc != 4) { fprintf(stderr, "usage: %s <vs.air.bc> <fs.air.bc> <out-prefix> [--spec <52-byte config hex>]\n", argv[0]); return 2; }
    size_t vn = 0, fn = 0;
    uint8_t *vbc = slurp(argv[1], &vn), *fbc = slurp(argv[2], &fn);
    if (!vbc || !fbc) { fprintf(stderr, "error: cannot read the inputs\n"); return 1; }
    lagfx_air_module_t *vm = NULL, *fm = NULL;
    lagfx_stage_keys_t k;
    memset(&k, 0, sizeof k);
    if (lagfx_air_module_open(vbc, vn, &vm) != LAGFX_OK || lagfx_air_module_open(fbc, fn, &fm) != LAGFX_OK) { fprintf(stderr, "error: module open\n"); return 1; }
    if (!lagfx_air_stage_keys(vm, true, &k)) memset(&k, 0, sizeof k);
    if (spec_hex) {
        uint8_t cfg[LAGFX_AIR_SPEC_MAX_CFG]; size_t cl = strlen(spec_hex) / 2u;
        if (cl == 0 || cl > sizeof cfg) { fprintf(stderr, "error: bad config hex\n"); return 2; }
        for (size_t i = 0; i < cl; i++) { unsigned v; if (sscanf(spec_hex + 2 * i, "%2x", &v) != 1) { fprintf(stderr, "error: bad config hex\n"); return 2; } cfg[i] = (uint8_t)v; }
        lagfx_air_spec_info_t si;
        lagfx_status_t ss = lagfx_air_specialize_buffer(fm, 0, cfg, (uint32_t)cl, &si);
        char mh[2 * LAGFX_AIR_SPEC_MAX_CFG + 1]; for (size_t i = 0; i < cl; i++) snprintf(mh + 2 * i, 3, "%02x", si.mask[i]);
        printf("spec: status %d changed %d insts %u -> %u blocks %u -> %u br %u switch %u phi %u cfg_loads %u mask %s%s%s\n", (int)ss, (int)si.changed, si.insts_in, si.insts_out, si.blocks_in, si.blocks_out,
               si.br_decided, si.switch_decided, si.phis_replaced, si.cfg_loads, mh, ss != LAGFX_OK ? " why " : "", ss != LAGFX_OK ? si.why : "");
        if (ss != LAGFX_OK) return 1;
        lagfx_air2spv_set_no_stub_fallback(1);
    }
    uint8_t *vs = NULL, *fs = NULL;
    size_t vsn = 0, fsn = 0;
    if (lagfx_air2spv_translate_module_ex(vm, NULL, &vs, &vsn) != LAGFX_OK || lagfx_air2spv_translate_module_ex(fm, &k, &fs, &fsn) != LAGFX_OK) { fprintf(stderr, "error: translate\n"); return 1; }
    lagfx_spv_offset_bindings(fs, fsn, lagfx_a64_frag_base(vs, vsn));
    char path[1024];
    snprintf(path, sizeof path, "%s.vs.spv", argv[3]);
    int rc = write_file(path, vs, vsn);
    snprintf(path, sizeof path, "%s.fs.spv", argv[3]);
    rc |= write_file(path, fs, fsn);
    if (rc) { fprintf(stderr, "error: cannot write the outputs\n"); return 1; }
    printf("vs %zu B, fs %zu B\n", vsn, fsn);
    lagfx_spv_binding_t vt[MAXB], ft[MAXB];
    size_t nv = 0, nf = 0;
    table("vertex", vs, vsn, vt, &nv);
    table("fragment", fs, fsn, ft, &nf);
    /* merged table through the SAME code the layout builder uses: stages, input-attachment indices and every set+binding holding two incompatible descriptors */
    int ncol = 0;
    {
        lagfx_ba_t *ba = malloc(sizeof *ba);
        const uint8_t *bl[2] = { vs, fs };
        const size_t ln[2] = { vsn, fsn };
        char txt[8192];
        if (!ba) return 1;
        lagfx_ba_init(ba);
        lagfx_ba_merge_modules(ba, bl, ln, 2);
        lagfx_ba_describe(ba, txt, sizeof txt);
        printf("== merged set-0 table (layout key %016llx)\n%s", (unsigned long long)lagfx_ba_key(ba), txt);
        ncol = (int)(ba->nconflict + ba->noverflow);
        free(ba);
    }
    {   /* the resolver's resource contract for the fragment stage: binding -> Metal argument index (the rank-by-kind rule of lagfx_a64_map_stage_bindings) */
        lagfx_air_arg_binding_t ab[LAGFX_A64_MAX_ARGS];
        size_t nab = lagfx_air_arg_bindings(fm, ab, LAGFX_A64_MAX_ARGS);
        if (nab > LAGFX_A64_MAX_ARGS) nab = LAGFX_A64_MAX_ARGS;
        lagfx_a64_bind_t *bm = calloc(LAGFX_A64_MAX_BINDINGS, sizeof *bm);
        uint32_t nb = 0; int why = 0;
        int mr = bm ? lagfx_a64_map_stage_bindings(fs, fsn, 1, ab, nab, true, true, bm, &nb, &why) : -1;
        printf("== fragment resource contract (map result %d, %zu Metal args)\n", mr, nab);
        for (uint32_t i = 0; bm && i < nb; i++) printf("contract binding %u kind %u metal_index %d%s\n", (unsigned)bm[i].binding, (unsigned)bm[i].kind, (int)bm[i].metal_index, bm[i].cxs ? " constexpr-sampler" : "");
        free(bm);
        if (mr != 0) { printf("contract: map FAILED (%d)\n", mr); ncol += 100; }
    }
    printf("collisions: %d\n", ncol);
    free(vs); free(fs);
    lagfx_air_module_free(vm); lagfx_air_module_free(fm);
    free(vbc); free(fbc);
    return ncol ? 3 : 0;
}
