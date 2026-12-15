/* SPDX-License-Identifier: MIT */
/* The VX rows (src/vulkan/pipeline_vsx.c, pipeline-repro --vsx): controlled-variable rewrites of a class S vertex module (Adreno 730, -13).
 *
 *   Fixture: tests/vsx-class-s-vs.spvasm - a vertex stage with the input interface of the failing class S shaders (Location inputs 0 v4float read, 1 v2float unread, 2 v2float unread, 3 v4float read),
 *            written from the interface (no device data is copied); state attributes Float4@0 Float2@16 Float2@24 Half4@32, stride 48; the bundle is written by this test.
 *   Certain (checked here, deterministic): the reflection of the input interface; every row's rewritten module has exactly the inputs the row says (Locations, types, read flags), is valid SPIR-V
 *            (spirv-val, when the CLI is installed); dropping / retyping a READ input is refused; the rows are absent without --vsx; the output is bounded.
 *   On lavapipe every row BUILDS. That is the host's answer only: the rows are written for the Adreno, where the interesting outcome is a different set of FAIL rows. */
#include "libapplegfx-vulkan.h"
#include "vulkan/descriptor_layout.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include "vulkan/pipeline_bundle.h"
#include "vulkan/spv_variants.h"
#include "vulkan/spv_vsx.h"
#include "pipeline-vsx-shaders.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static const char *row_line(const char *rep, const char *id, char *out, size_t cap) {
    char key[64]; snprintf(key, sizeof key, "pipeline-vsx: row=%s ", id);
    const char *p = strstr(rep, key); if (!p) return NULL;
    const char *e = strchr(p, '\n'); size_t l = e ? (size_t)(e - p) : strlen(p); if (l >= cap) l = cap - 1;
    memcpy(out, p, l); out[l] = 0; return out;
}

int main(void) {
    /* ---- 1. reflection of the base ---- */
    const uint32_t *vs = k_vsx_class_s_vs_spv; const size_t vn = sizeof k_vsx_class_s_vs_spv;
    lagfx_vsx_in_t in[8];
    int n = lagfx_vsx_inputs(vs, vn / 4, in, 8);
    CHECK(n == 4, "four Location inputs, got %d", n);
    static const unsigned nc[4] = { 4, 2, 2, 4 }, rdf[4] = { 1, 0, 0, 1 };
    for (int i = 0; i < 4; i++) CHECK(in[i].loc == (unsigned)i && in[i].kind == 1 && in[i].ncomp == nc[i] && (unsigned)in[i].read == rdf[i], "input %d: loc %u kind %d ncomp %u read %d", i, in[i].loc, (int)in[i].kind, in[i].ncomp, in[i].read);

    /* ---- 2. module rewrites on their own (no device) ---- */
    {
        lagfx_vsx_op_t drop = { LAGFX_VSX_DROP, 1, 0, 0, 0 };
        uint32_t *o = NULL; size_t on = 0; char info[200];
        CHECK(lagfx_vsx_apply(vs, vn / 4, &drop, 1, &o, &on, info, sizeof info) >= 0, "drop one: %s", info);
        lagfx_vsx_in_t r[8]; int m = lagfx_vsx_inputs(o, on, r, 8);
        CHECK(m == 3 && r[0].loc == 0 && r[1].loc == 2 && r[2].loc == 3 && r[1].read == 0 && r[0].read == 1 && r[2].read == 1, "drop 1: %d inputs", m);
        free(o); o = NULL;
        lagfx_vsx_op_t rd0 = { LAGFX_VSX_DROP, 0, 0, 0, 0 };   /* a READ input must be refused: dropping it would change what the shader computes */
        CHECK(lagfx_vsx_apply(vs, vn / 4, &rd0, 1, &o, &on, info, sizeof info) < 0 && !o, "dropping a read input is refused: %s", info);
        lagfx_vsx_op_t ret = { LAGFX_VSX_RETYPE, 0, 0, 1, 1 };
        CHECK(lagfx_vsx_apply(vs, vn / 4, &ret, 1, &o, &on, info, sizeof info) < 0 && !o, "retyping a read input is refused: %s", info);
        lagfx_vsx_op_t swap[2] = { { LAGFX_VSX_RELOC, 0, 3, 0, 0 }, { LAGFX_VSX_RELOC, 3, 0, 0, 0 } };
        CHECK(lagfx_vsx_apply(vs, vn / 4, swap, 2, &o, &on, info, sizeof info) >= 0, "swap two read inputs (simultaneous): %s", info);
        m = lagfx_vsx_inputs(o, on, r, 8);
        CHECK(m == 4, "swap keeps four inputs");
        free(o);
    }

    /* ---- 3. the rows on lavapipe via the repro ---- */
    struct lagfx_vk_state *vk = NULL; lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { printf("no usable Vulkan device: skip\n"); return 77; }
    char dump[] = "/tmp/vsx-unit-XXXXXX", bdir[] = "/tmp/vsx-bundle-XXXXXX";
    CHECK(mkdtemp(dump) && mkdtemp(bdir), "tmpdir");
    char bundle[1400] = "";
    {   /* the bundle of this pair: the class S state (decoded attributes of the Y700 pipeline, stride 48) with the stub fragment stage */
        lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
        static const uint8_t comp[4] = { 4, 2, 2, 4 }, unfed[4] = { 0, 1, 1, 0 }, known[4] = { 1, 0, 0, 1 };
        static const uint32_t soff[4] = { 0, 0, 0, 32 }, af[4] = { 31, 29, 29, 27 }, ao[4] = { 0, 16, 24, 32 };
        for (int i = 0; i < 4; i++) d.vtx_in_loc[i] = (uint8_t)i, d.vtx_in_comp[i] = comp[i], d.vtx_in_class[i] = 1, d.vtx_in_src_unfed[i] = unfed[i], d.vtx_in_src_known[i] = known[i], d.vtx_in_src_off[i] = (uint8_t)soff[i],
                                         d.vtx_in_buf_known[i] = known[i], d.vtx_in_buf[i] = known[i], d.pso_attr_fmt[i] = af[i], d.pso_attr_off[i] = ao[i], d.pso_attr_buf[i] = 1;
        d.n_vtx_inputs = 4, d.n_pso_attrs = 4, d.vtx_stride = 48, d.pso_attrs_serialized = 1;
        VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vn, .pCode = vs };
        CHECK(vkCreateShaderModule(vk->device, &ci, NULL, &vm) == VK_SUCCESS, "vs module");
        ci.codeSize = sizeof lagfx_stub_fs_spv, ci.pCode = lagfx_stub_fs_spv;
        CHECK(vkCreateShaderModule(vk->device, &ci, NULL, &fm) == VK_SUCCESS, "fs module");
        lagfx_pipeline_diag_t dg = { .vk = vk, .origin = "unit: class S shaped pair" };
        d.vertex_shader = vm, d.fragment_shader = fm, d.layout = vk->empty_layout, d.color_format = VK_FORMAT_R16G16B16A16_SFLOAT, d.caps_enabled = vk->caps_enabled, d.diag = &dg;
        d.vertex_spv = vs, d.vertex_spv_bytes = vn, d.fragment_spv = lagfx_stub_fs_spv, d.fragment_spv_bytes = sizeof lagfx_stub_fs_spv;
        setenv("LAGFX_PIPEFAIL_BUNDLE_DIR", bdir, 1);
        lagfx_pipeline_bundle_reset();
        CHECK(lagfx_pipeline_bundle_write(&d, VK_ERROR_UNKNOWN, "# test bundle", bundle, sizeof bundle), "bundle written");
        unsetenv("LAGFX_PIPEFAIL_BUNDLE_DIR");
        vkDestroyShaderModule(vk->device, vm, NULL), vkDestroyShaderModule(vk->device, fm, NULL);
    }
    setenv("LAGFX_PIPELINE_VSX_DUMP", dump, 1);
    lagfx_pipeline_repro_opts_t o = { .struct_size = sizeof o, .flags = 0 };
    lagfx_pipeline_repro_result_t r; char *rep = NULL;
    CHECK(lagfx_pipeline_repro_run(bundle, &o, &r, &rep) == LAGFX_OK && rep, "repro (no flags) ran");
    CHECK(!strstr(rep, "pipeline-vsx"), "without --vsx there is no VX output");
    lagfx_pipeline_repro_free_report(rep); rep = NULL;
    o.flags = LAGFX_PIPELINE_REPRO_VSX;
    CHECK(lagfx_pipeline_repro_run(bundle, &o, &r, &rep) == LAGFX_OK && rep, "repro --vsx ran");
    static const char *const ids[] = { "VX0", "VXC1", "VXN0", "VXN1a", "VXN1b", "VXN3", "VXN3s", "VXPUURR", "VXPRRUU", "VXPURRU", "VXPRURU", "VXPURUR", "VXL4", "VXL2", "VXLg13", "VXLg7",
                                       "VXTf1", "VXTmix", "VXTu2", "VXTi2", "VXS2", "VXS3", "VXS4" };
    char ln[900];
    for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        CHECK(row_line(rep, ids[i], ln, sizeof ln), "row %s present:\n%s", ids[i], rep);
        CHECK(strstr(ln, "result=BUILT"), "row %s builds on lavapipe: %s", ids[i], ln);
    }
    CHECK(strstr(rep, "pipeline-vsx: summary") && strstr(rep, "built=23 failed=0 na=0"), "summary:\n%s", rep);
    /* each row states exactly what it varies */
    CHECK(row_line(rep, "VXN0", ln, sizeof ln) && strstr(ln, "in=[0:f4r 3:f4r]") && strstr(ln, "state=[L0=31@0 L1=29@16 L2=29@24 L3=27@32]"), "VXN0: %s", ln);
    CHECK(row_line(rep, "VXN1a", ln, sizeof ln) && strstr(ln, "in=[0:f4r 1:f2u 3:f4r]"), "VXN1a: %s", ln);
    CHECK(row_line(rep, "VXN1b", ln, sizeof ln) && strstr(ln, "in=[0:f4r 2:f2u 3:f4r]"), "VXN1b: %s", ln);
    CHECK(row_line(rep, "VXN3", ln, sizeof ln) && strstr(ln, "4:f2u]") && strstr(ln, "L4=29@40"), "VXN3: %s", ln);
    CHECK(row_line(rep, "VXN3s", ln, sizeof ln) && strstr(ln, "4:f2u]") && !strstr(ln, "L4="), "VXN3s (declaration only): %s", ln);
    CHECK(row_line(rep, "VXPUURR", ln, sizeof ln) && strstr(ln, "in=[2:f4r 0:f2u 1:f2u 3:f4r]") && strstr(ln, "L2=31@0 L0=29@16 L1=29@24 L3=27@32"), "VXPUURR: %s", ln);
    CHECK(row_line(rep, "VXPURUR", ln, sizeof ln) && strstr(ln, "in=[1:f4r 0:f2u 2:f2u 3:f4r]"), "VXPURUR: %s", ln);
    CHECK(row_line(rep, "VXL4", ln, sizeof ln) && strstr(ln, "in=[4:f4r 5:f2u 6:f2u 7:f4r]") && strstr(ln, "L4=31@0 L5=29@16 L6=29@24 L7=27@32"), "VXL4: %s", ln);
    CHECK(row_line(rep, "VXTu2", ln, sizeof ln) && strstr(ln, "1:u2u 2:u2u") && strstr(ln, "L1=37@16 L2=37@24"), "VXTu2: %s", ln);
    CHECK(row_line(rep, "VXTi2", ln, sizeof ln) && strstr(ln, "1:i2u 2:i2u") && strstr(ln, "L1=33@16 L2=33@24"), "VXTi2: %s", ln);
    CHECK(row_line(rep, "VXS2", ln, sizeof ln) && strstr(ln, "in=[0:f4r 1:f2u 2:f2u 3:f4r]") && strstr(ln, "state=[L0=31@0 L3=27@32]"), "VXS2: %s", ln);
    CHECK(row_line(rep, "VXS3", ln, sizeof ln) && strstr(ln, "in=[0:f4r 3:f4r]") && strstr(ln, "state=[L0=31@0 L3=27@32]"), "VXS3: %s", ln);
    CHECK(row_line(rep, "VXS4", ln, sizeof ln) && strstr(ln, "L1=28@16 L2=28@24"), "VXS4: %s", ln);
    { int lines = 0; for (const char *p = rep; (p = strstr(p, "pipeline-vsx:")); p++) lines++; CHECK(lines <= 30, "output bounded: %d lines", lines); }
    lagfx_pipeline_repro_free_report(rep); rep = NULL;

    /* ---- 4. the dumped modules are valid SPIR-V ---- */
    {
        char cmd[400];
        const int have = system("command -v spirv-val >/dev/null 2>&1") == 0;
        int checked = 0;
        for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; i++) {
            char p[400]; snprintf(p, sizeof p, "%s/%s.vs.spv", dump, ids[i]);
            if (access(p, R_OK)) continue;
            checked++;
            if (have) { snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.1 %s >/dev/null 2>&1", p); CHECK(system(cmd) == 0, "spirv-val accepts %s", p); }
            unlink(p);
        }
        printf("dumped %d rewritten modules; spirv-val %s\n", checked, have ? "ran on each" : "not installed (skipped)");
        CHECK(checked >= 15, "rewritten modules dumped: %d", checked);
        char p[400]; snprintf(p, sizeof p, "%s/manifest.tsv", dump); unlink(p); rmdir(dump);
    }
    /* ---- 5. only= selects ---- */
    setenv("LAGFX_PIPELINE_VSX_ONLY", "VXN0,VXS3", 1);
    CHECK(lagfx_pipeline_repro_run(bundle, &o, &r, &rep) == LAGFX_OK && rep && row_line(rep, "VXN0", ln, sizeof ln) && row_line(rep, "VXS3", ln, sizeof ln) && !row_line(rep, "VXN1a", ln, sizeof ln), "only= selects rows");
    CHECK(strstr(rep, "built=2 failed=0 na=0"), "only= summary");
    lagfx_pipeline_repro_free_report(rep);
    printf("pipeline-vsx-unit: OK\n");
    return 0;
}
