/*
 * libapplegfx-vulkan — A2Xghfc -13: which constructs does the failing fragment shader use, and is the pipeline STATE alone valid? (host: lavapipe + spirv-val; no Adreno)
 * tests/pipe-a2x-state-lavapipe.c
 *
 * SPDX-License-Identifier: MIT
 *
 * Input: tests/fixtures/a2xghfc-variants (variants.tar.xz, V00_original = the captured module; probe-state-system-failure.txt = the state of the system-driver failure
 * bundle 4b95 with result -13 on Adreno 840: RT0 = 44 (B8G8R8A8_UNORM), RT1 = 97 (R16G16B16A16_SFLOAT), independentBlend, rasterization-order access, dynamic rendering + local read).
 * The probe fixture is a folder of its own, so this test reads the SPIR-V itself; nothing below depends on the code under test for its expected values:
 *   1. CONSTRUCT REPORT: an independent SPIR-V walker (not lagfx code) lists capabilities, extensions, execution modes, outputs, input attachments, loops, switches, derivatives,
 *      OpUndef, pointer-chain / function-call counts, int64 / half types. Printed as `a2x-constructs:` lines. Asserted: facts that must hold of the fixture (2 colour outputs at
 *      Location 0/1, 2 SubpassData images with InputAttachmentIndex, no atomics / barriers / OpKill) so that a different module cannot silently take its place.
 *   2. spirv-val (`--target-env vulkan1.2`, vulkan1.3) on the vs and fs: SKIPPED (not failed) when spirv-val is not installed.
 *   3. STATE COMBINATIONS on lavapipe, one vkCreateGraphicsPipelines each through lagfx_pipeline_build: colour formats {44/97 (the -13 state), 97/97, 44/44, 97/44} x independentBlend {1,0}
 *      x rasterization-order flag {1,0}. The -13 state itself must build on a conforming driver.
 *   4. The -13 matrix (M0..M23, pipeline_matrix.c) on the REAL module with the real bundle layout, no test override: every applicable row must BUILD on lavapipe (so each row is a valid pipeline;
 *      a device-only difference is then driver behaviour, not an invalid variant).
 * CONSEQUENCE: lavapipe accepting all of it says the -13 is not "invalid usage" of the create-info; it cannot say what Adreno's compiler dislikes. Device logs needed: see the report.
 */
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include "vulkan/pipeline_bundle.h"
#include "vulkan/pipeline_matrix.h"
#include "vulkan/caps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef SRCDIR
#define SRCDIR "."
#endif
static int g_total, g_fail;
#define CHECK(cond, ...) do { g_total++; if (!(cond)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)sz + 4);
    if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); b = NULL; }
    fclose(f);
    if (b) { *n = (size_t)sz; }
    return b;
}

/* ---- 1. independent SPIR-V walker ---- */
typedef struct {
    unsigned version, bound, ninstr;
    unsigned caps[64], ncaps; char exts[8][48]; unsigned next;
    unsigned n_loop, n_switch, n_undef, n_ptrchain, n_call, n_dpdx, n_fwidth, n_sample_implicit, n_imageread, n_imagewrite, n_kill, n_atomic, n_barrier, n_phi, n_fconvert, n_selmerge;
    unsigned n_int64_t, n_int16_t, n_int8_t, n_half_t, n_runtimearray, n_variable_sb, n_variable_img, n_entry;
    unsigned n_out_loc, out_loc[8], n_ia, ia_idx[8], n_subpass_img;
    char exec_modes[256];
    unsigned entry_ifaces;
} sc_t;
static void sc_walk(const uint32_t *w, size_t n, sc_t *s) {
    memset(s, 0, sizeof *s);
    if (n < 5 || w[0] != 0x07230203u) return;
    s->version = w[1], s->bound = w[3];
    /* pass 1: ids that are SubpassData image types, then the variables of those, StorageBuffer pointers, Output variables */
    enum { MAXID = 1u << 20 };
    uint8_t *kind = calloc(s->bound < MAXID ? s->bound : MAXID, 1);   /* 1 = SubpassData image type, 2 = pointer to image (UniformConstant), 3 = pointer StorageBuffer, 4 = pointer Output, 5 = var output, 6 = var input attachment */
    uint32_t *ptr_pointee = calloc(s->bound < MAXID ? s->bound : MAXID, 4);
    if (!kind || !ptr_pointee || s->bound >= MAXID) { free(kind); free(ptr_pointee); return; }
    for (size_t i = 5; i < n; ) {
        const uint32_t op = w[i] & 0xffffu, len = w[i] >> 16; if (!len || i + len > n) break;
        if (op == 25 && len >= 9 && w[i + 3] == 6) kind[w[i + 1]] = 1;   /* OpTypeImage ... Dim=SubpassData(6) */
        if (op == 32 && len >= 4) { ptr_pointee[w[i + 1]] = w[i + 3]; if (kind[w[i + 3]] == 1) kind[w[i + 1]] = 2; if (w[i + 2] == 12) kind[w[i + 1]] = 3; if (w[i + 2] == 3) kind[w[i + 1]] = 4; }   /* storage class 12 = StorageBuffer, 3 = Output */
        i += len;
    }
    uint32_t outvar[16]; unsigned nov = 0;
    for (size_t i = 5; i < n; ) {
        const uint32_t op = w[i] & 0xffffu, len = w[i] >> 16; if (!len || i + len > n) break;
        s->ninstr++;
        switch (op) {
        case 17: if (s->ncaps < 64) s->caps[s->ncaps++] = w[i + 1]; break;
        case 10: if (s->next < 8) { memcpy(s->exts[s->next], &w[i + 1], 47); s->exts[s->next][47] = 0; s->next++; } break;
        case 15: s->n_entry++; s->entry_ifaces = len - 3u; break;   /* rough: name words included, informational */
        case 16: { char t[24]; snprintf(t, sizeof t, "%u ", w[i + 2]); if (strlen(s->exec_modes) + strlen(t) < sizeof s->exec_modes) strcat(s->exec_modes, t); break; }
        case 246: s->n_loop++; break;
        case 251: s->n_switch++; break;
        case 1: s->n_undef++; break;
        case 67: s->n_ptrchain++; break;
        case 57: s->n_call++; break;
        case 207: s->n_dpdx++; break;
        case 209: s->n_fwidth++; break;
        case 87: s->n_sample_implicit++; break;
        case 98: s->n_imageread++; break;
        case 99: s->n_imagewrite++; break;
        case 252: s->n_kill++; break;
        case 245: s->n_phi++; break;
        case 115: s->n_fconvert++; break;
        case 247: s->n_selmerge++; break;
        case 224: case 225: s->n_barrier++; break;
        case 21: if (w[i + 2] == 64) s->n_int64_t++; else if (w[i + 2] == 16) s->n_int16_t++; else if (w[i + 2] == 8) s->n_int8_t++; break;
        case 22: if (w[i + 2] == 16) s->n_half_t++; break;
        case 29: s->n_runtimearray++; break;
        case 59: {
            const uint32_t ty = w[i + 1], id = w[i + 2], sc = w[i + 3];
            if (sc == 3 && nov < 16) outvar[nov++] = id;
            if (kind[ty] == 3 || (kind[ty] == 0 && sc == 12)) s->n_variable_sb++;
            if (kind[ty] == 2) { s->n_subpass_img++; kind[id] = 6; }
            if (sc == 0 && kind[ty] != 2) s->n_variable_img++;   /* UniformConstant but not SubpassData: sampled images / samplers */
            break; }
        case 71: {   /* OpDecorate target decoration [operand] */
            if (len >= 4 && w[i + 2] == 43) { if (s->n_ia < 8) s->ia_idx[s->n_ia] = w[i + 3]; s->n_ia++; }   /* InputAttachmentIndex */
            if (len >= 4 && w[i + 2] == 30) { for (unsigned k = 0; k < nov; k++) {} }   /* Location: resolved below */
            break; }
        default: if (op >= 227 && op <= 242) s->n_atomic++; break;   /* OpAtomicLoad .. OpAtomicXor */
        }
        i += len;
    }
    /* output locations: second pass over decorations of the Output variables */
    for (size_t i = 5; i < n; ) {
        const uint32_t op = w[i] & 0xffffu, len = w[i] >> 16; if (!len || i + len > n) break;
        if (op == 71 && len >= 4 && w[i + 2] == 30) for (unsigned k = 0; k < nov; k++) if (outvar[k] == w[i + 1] && s->n_out_loc < 8) s->out_loc[s->n_out_loc++] = w[i + 3];
        i += len;
    }
    free(kind); free(ptr_pointee);
}
static const char *cap_name(unsigned c) {
    switch (c) { case 0: return "Matrix"; case 1: return "Shader"; case 50: return "ImageQuery"; case 9: return "Float16"; case 10: return "Float64"; case 11: return "Int64"; case 22: return "Int16"; case 39: return "Int8"; case 40: return "InputAttachment"; case 49: return "Sampled1D";
    case 4433: return "StorageBuffer16BitAccess"; case 4448: return "StorageBuffer8BitAccess"; case 4441: return "VariablePointersStorageBuffer"; case 4442: return "VariablePointers"; case 4437: return "DrawParameters"; case 4445: return "StorageInputOutput16";
    case 4478: return "RuntimeDescriptorArray"; case 5301: return "UniformAndStorageBuffer8BitAccess"; default: return "?"; }
}
static void sc_print(const char *name, const sc_t *s) {
    char cp[512] = ""; for (unsigned i = 0; i < s->ncaps; i++) { char t[64]; snprintf(t, sizeof t, "%s%s(%u)", i ? "," : "", cap_name(s->caps[i]), s->caps[i]); if (strlen(cp) + strlen(t) < sizeof cp) strcat(cp, t); }
    char ex[256] = ""; for (unsigned i = 0; i < s->next; i++) { if (strlen(ex) + strlen(s->exts[i]) + 2 < sizeof ex) strcat(ex, s->exts[i]), strcat(ex, ","); }
    char ol[64] = ""; for (unsigned i = 0; i < s->n_out_loc; i++) { char t[8]; snprintf(t, sizeof t, "%u ", s->out_loc[i]); strcat(ol, t); }
    char ia[64] = ""; for (unsigned i = 0; i < s->n_ia && i < 8; i++) { char t[8]; snprintf(t, sizeof t, "%u ", s->ia_idx[i]); strcat(ia, t); }
    printf("a2x-constructs: %s: spv=%u.%u bound=%u instr=%u caps=[%s] ext=[%s] exec_modes=[%s]\n", name, s->version >> 16 & 0xff, s->version >> 8 & 0xff, s->bound, s->ninstr, cp, ex, s->exec_modes);
    printf("a2x-constructs: %s: outputs(Location)=[%s] input_attachments{SubpassData images=%u InputAttachmentIndex=[%s] reads(OpImageRead)=%u} loops=%u switches=%u selmerge=%u phi=%u undef=%u kill=%u atomics=%u barriers=%u\n",
           name, ol, s->n_subpass_img, ia, s->n_imageread, s->n_loop, s->n_switch, s->n_selmerge, s->n_phi, s->n_undef, s->n_kill, s->n_atomic, s->n_barrier);
    printf("a2x-constructs: %s: sampleImplicitLod=%u dPdx=%u fwidth=%u ptrAccessChain=%u functionCall=%u fconvert=%u types{int64=%u int16=%u int8=%u half=%u runtimeArray=%u} storageBufferVars=%u sampled/sampler vars=%u imageWrite=%u\n",
           name, s->n_sample_implicit, s->n_dpdx, s->n_fwidth, s->n_ptrchain, s->n_call, s->n_fconvert, s->n_int64_t, s->n_int16_t, s->n_int8_t, s->n_half_t, s->n_runtimearray, s->n_variable_sb, s->n_variable_img, s->n_imagewrite);
}

static int spirv_val(const char *path, const char *env) {
    if (system("command -v spirv-val >/dev/null 2>&1") != 0) return -1;
    char cmd[1024]; snprintf(cmd, sizeof cmd, "spirv-val --target-env %s '%s' >/dev/null 2>&1", env, path);
    return system(cmd) == 0 ? 1 : 0;
}

int main(void) {
    char tmpl[] = "/tmp/pipe-a2x-XXXXXX";
    if (!mkdtemp(tmpl)) { printf("mkdtemp failed\n"); return 1; }
    const char *fx = SRCDIR "/tests/fixtures/a2xghfc-variants";
    char cmd[2048];
    snprintf(cmd, sizeof cmd, "tar -xJf '%s/variants.tar.xz' -C '%s' variants/V00_original && cp '%s/probe-state-system-failure.txt' '%s/variants/V00_original/state'", fx, tmpl, fx, tmpl);
    if (system(cmd) != 0) { printf("fixture not extractable: skip\n"); return 77; }
    char dir[1100]; snprintf(dir, sizeof dir, "%s/variants/V00_original", tmpl);
    lagfx_bundle_t *b = calloc(1, sizeof *b); char err[256] = "";
    CHECK(b && lagfx_bundle_load(dir, b, err, sizeof err), "bundle load: %s", err);
    if (!b || !b->fs_spv) return 1;
    CHECK(b->result == -13 && b->desc.n_color == 2 && b->desc.color_formats[0] == 44 && b->desc.color_formats[1] == 97 && b->desc.independent_blend == 1 && b->desc.raster_order_access == 1,
          "the failure-bundle state: result %d n_color %u fmt %u/%u indep %u roaa %u", b->result, b->desc.n_color, b->desc.color_formats[0], b->desc.color_formats[1], b->desc.independent_blend, b->desc.raster_order_access);

    /* ---- 1. constructs ---- */
    sc_t fs, vs;
    sc_walk((const uint32_t *)b->fs_spv, b->fs_bytes / 4, &fs);
    sc_walk((const uint32_t *)b->vs_spv, b->vs_bytes / 4, &vs);
    sc_print("fs", &fs); sc_print("vs", &vs);
    CHECK(fs.n_out_loc == 2 && fs.out_loc[0] + fs.out_loc[1] == 1, "fs: two colour outputs at Location 0 and 1 (got %u)", fs.n_out_loc);
    CHECK(fs.n_subpass_img == 2 && fs.n_ia == 2 && fs.n_imageread == 2, "fs: two SubpassData input attachments with InputAttachmentIndex, two reads (images %u idx %u reads %u)", fs.n_subpass_img, fs.n_ia, fs.n_imageread);
    CHECK(fs.n_atomic == 0 && fs.n_barrier == 0 && fs.n_kill == 0 && fs.n_phi == 0 && fs.n_imagewrite == 0, "fs: no atomics, barriers, OpKill, OpPhi, image writes");
    CHECK(fs.n_loop == 14 && fs.n_ptrchain > 0 && fs.n_call > 0 && fs.n_dpdx + fs.n_fwidth > 0 && fs.n_sample_implicit > 0, "fs: 14 dispatch loops (this fixture has 0 OpSwitch), pointer chains through functions, derivatives and implicit-LOD sampling");
    CHECK(fs.version == 0x00010400u, "fs is SPIR-V 1.4");

    /* ---- 2. spirv-val ---- */
    char p[1200];
    snprintf(p, sizeof p, "%s/fs.spv", dir); int v12 = spirv_val(p, "vulkan1.2"), v13 = spirv_val(p, "vulkan1.3");
    snprintf(p, sizeof p, "%s/vs.spv", dir); int vv12 = spirv_val(p, "vulkan1.2");
    printf("a2x-constructs: spirv-val fs vulkan1.2=%s vulkan1.3=%s vs vulkan1.2=%s (-1 = spirv-val not installed)\n", v12 < 0 ? "n/a" : v12 ? "OK" : "INVALID", v13 < 0 ? "n/a" : v13 ? "OK" : "INVALID", vv12 < 0 ? "n/a" : vv12 ? "OK" : "INVALID");
    if (v12 >= 0) CHECK(v12 == 1 && v13 == 1 && vv12 == 1, "the failing modules are valid SPIR-V for Vulkan 1.2 / 1.3");

    /* ---- 3. + 4. lavapipe ---- */
    struct lagfx_vk_state *vk = NULL; lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { printf("no usable Vulkan device: construct report done, GPU part skipped\n"); printf("pipe-a2x-state: %d checks, %d failed\n", g_total, g_fail); return g_fail ? 1 : 77; }
    VkDevice dev = vk->device;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = b->n_dsl, .pBindings = b->dsl };
    CHECK(vkCreateDescriptorSetLayout(dev, &dl, NULL, &dsl) == VK_SUCCESS, "descriptor set layout of the bundle (%u bindings)", b->n_dsl);
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    CHECK(vkCreatePipelineLayout(dev, &pli, NULL, &layout) == VK_SUCCESS, "pipeline layout");
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = b->vs_bytes, .pCode = (const uint32_t *)b->vs_spv };
    VkResult r = vkCreateShaderModule(dev, &ci, NULL, &vm);
    ci.codeSize = b->fs_bytes, ci.pCode = (const uint32_t *)b->fs_spv;
    VkResult r2 = vkCreateShaderModule(dev, &ci, NULL, &fm);
    CHECK(r == VK_SUCCESS && r2 == VK_SUCCESS, "shader modules on the host device: vs %d fs %d (needs the capabilities the module declares)", (int)r, (int)r2);
    uint32_t need = 0; const bool okc = lagfx_spv_required_caps_ex(b->fs_spv, b->fs_bytes, &need);
    printf("a2x-constructs: host device caps_enabled=0x%x module needs=0x%x (%s) missing=0x%x  localRead=%d rasterOrder=%d independentBlend=%d\n", vk->caps_enabled, need, okc ? "scanned" : "scan failed", okc ? need & ~vk->caps_enabled : 0xffffffffu,
           vk->have_local_read, vk->have_raster_order, vk->have_independent_blend);
    if (r == VK_SUCCESS && r2 == VK_SUCCESS && !(need & ~vk->caps_enabled)) {
        lagfx_pipeline_desc_t base = b->desc;
        base.vertex_shader = vm, base.fragment_shader = fm, base.layout = layout, base.vertex_entry_point = b->vs_entry, base.fragment_entry_point = b->fs_entry;
        base.vertex_spv = (const uint32_t *)b->vs_spv, base.vertex_spv_bytes = b->vs_bytes, base.fragment_spv = (const uint32_t *)b->fs_spv, base.fragment_spv_bytes = b->fs_bytes, base.diag = NULL, base.caps_enabled = vk->caps_enabled;
        lagfx_vk_adopt_vtxcaps(vk, &base);
        static const uint32_t fm_pairs[4][2] = { { 44, 97 }, { 97, 97 }, { 44, 44 }, { 97, 44 } };
        unsigned built = 0, tried = 0, orig_built = 0;
        lagfx_pipeline_bundle_suppress(1);
        for (unsigned f = 0; f < 4; f++) for (unsigned ib = 0; ib < 2; ib++) for (unsigned ro = 0; ro < 2; ro++) {
            const unsigned indep = 1u - ib, roaa = 1u - ro;   /* 1 first */
            if (indep && !vk->have_independent_blend) continue;
            if (roaa && !vk->have_raster_order) continue;
            lagfx_pipeline_desc_t d = base;
            d.color_formats[0] = fm_pairs[f][0], d.color_formats[1] = fm_pairs[f][1], d.color_format = fm_pairs[f][0], d.independent_blend = (uint8_t)indep, d.raster_order_access = (uint8_t)roaa;
            VkPipeline pl = VK_NULL_HANDLE;
            lagfx_pipeline_build_quiet(1);
            lagfx_status_t st = lagfx_pipeline_build(dev, &d, &pl);
            lagfx_pipeline_build_quiet(0);
            const int vr = lagfx_pipeline_build_last_result();
            tried++;
            printf("a2x-state: rt=%u/%u independentBlend=%u rasterOrderFlag=%u -> %s vk=%d\n", fm_pairs[f][0], fm_pairs[f][1], indep, roaa, st == LAGFX_OK && pl ? "BUILT" : "FAILED", vr);
            if (st == LAGFX_OK && pl) { built++; if (f == 0 && indep && roaa) orig_built = 1; vkDestroyPipeline(dev, pl, NULL); }
        }
        lagfx_pipeline_bundle_suppress(0);
        CHECK(tried >= 1 && built == tried, "every state combination builds on the host (%u of %u)", built, tried);
        if (vk->have_independent_blend && vk->have_raster_order) CHECK(orig_built, "the exact -13 state (RT 44/97, independentBlend, rasterization-order flag) builds on the host");

        /* the -13 matrix on the real module, no override */
        static char mbuf[60000]; static size_t mn; static unsigned mlines;
        void emit(void *u, const char *l) { (void)u; mlines++; mn += (size_t)snprintf(mbuf + mn, sizeof mbuf - mn, "%s\n", l); }
        lagfx_matrix_env_t env = { .have_local_read = vk->have_local_read, .have_raster_order = vk->have_raster_order, .max_color_att = vk->phys_props.limits.maxColorAttachments,
                                   .max_per_stage_input_att = vk->phys_props.limits.maxPerStageDescriptorInputAttachments, .emit = emit };
        lagfx_matrix_result_t mr; lagfx_pipeline_matrix_run(dev, &base, b->dsl, b->n_dsl, &env, &mr);
        printf("a2x-matrix: M0 vk=%d built=%u failed=%u n/a=%u combos=%u built_ids=%s\n", mr.m0_result, mr.built, mr.failed, mr.na, mr.combos, mr.built_ids);
        { const char *q = mbuf; unsigned shown = 0; while (*q && shown < 64) { const char *e = strchr(q, '\n'); if (!e) break; if (!strncmp(q, "pipeline-matrix: row=", 21)) { printf("a2x-matrix: %.*s\n", (int)(e - q), q); shown++; } q = e + 1; } }
        CHECK(mr.m0_result == 0, "M0 (the unmodified module and state) builds on lavapipe");
        CHECK(mr.failed == 0, "no applicable matrix row fails on lavapipe (failed=%u): each row is a valid pipeline", mr.failed);
    }
    if (fm) vkDestroyShaderModule(dev, fm, NULL);
    if (vm) vkDestroyShaderModule(dev, vm, NULL);
    if (layout) vkDestroyPipelineLayout(dev, layout, NULL);
    if (dsl) vkDestroyDescriptorSetLayout(dev, dsl, NULL);
    lagfx_vk_shutdown(vk);
    lagfx_bundle_free(b); free(b);
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", tmpl); if (system(cmd)) {}
    printf("pipe-a2x-state: %d checks, %d failed\n", g_total, g_fail);
    return g_fail ? 1 : 0;
}
