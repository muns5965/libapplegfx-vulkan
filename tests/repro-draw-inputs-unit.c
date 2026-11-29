/* Regression test of the REAL / SYNTHETIC provenance of `pipeline-repro --draw` inputs (lagfx_repro_inputs / lagfx_repro_target). No GPU. SPDX-License-Identifier: MIT */
#include "vulkan/repro_draw.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, msg) do { if (!(c)) { fprintf(stderr, "FAIL: %s\n", msg); fails++; } } while (0)

static lagfx_ri_kind_t kind_of(const lagfx_repro_input_t *in, uint32_t n, const char *item, int *found) {
    for (uint32_t i = 0; i < n; i++) if (!strcmp(in[i].item, item)) { *found = 1; return in[i].kind; }
    *found = 0;
    return LAGFX_RI_NONE;
}

int main(void) {
    static lagfx_bundle_t b;
    lagfx_repro_input_t in[LAGFX_REPRO_MAX_INPUTS];
    uint32_t ns = 0, w, h;
    int f;
    b.desc.n_color = 2, b.desc.color_formats[0] = 44, b.desc.color_formats[1] = 97, b.desc.raster_samples = 1, b.desc.dyn_state = 1;
    b.n_sets = 1, b.n_dsl = 3;
    b.dsl[0] = (VkDescriptorSetLayoutBinding){ .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1 };
    b.dsl[1] = (VkDescriptorSetLayoutBinding){ .binding = 23, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 16 };
    b.dsl[2] = (VkDescriptorSetLayoutBinding){ .binding = 36, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 16 };

    /* a build-failure bundle: no target recorded */
    CHECK(!lagfx_repro_target(&b, &w, &h) && w == 64 && h == 64, "no exec.target: the 64x64 fallback, reported as not real");
    uint32_t n = lagfx_repro_inputs(&b, in, &ns);
    CHECK(n > 8 && ns > 0 && ns <= n, "some inputs are SYNTHETIC");
    CHECK(kind_of(in, n, "render-target size", &f) == LAGFX_RI_SYNTHETIC && f, "target size SYNTHETIC without exec.target");
    CHECK(kind_of(in, n, "attachment formats", &f) == LAGFX_RI_REAL && f, "formats REAL");
    CHECK(kind_of(in, n, "descriptor layout", &f) == LAGFX_RI_REAL && f, "layout REAL");
    CHECK(kind_of(in, n, "uniform/storage buffer contents", &f) == LAGFX_RI_SYNTHETIC && f, "buffer contents SYNTHETIC");
    CHECK(kind_of(in, n, "texture contents", &f) == LAGFX_RI_SYNTHETIC && f, "texture contents SYNTHETIC");
    CHECK(kind_of(in, n, "vertex buffer", &f) == LAGFX_RI_NONE && f, "no vertex inputs -> NONE");
    CHECK(kind_of(in, n, "push constants", &f) == LAGFX_RI_REAL && f, "no push range declared -> REAL (none)");
    CHECK(kind_of(in, n, "draw arguments", &f) == LAGFX_RI_SYNTHETIC && f, "draw arguments are never in a bundle: SYNTHETIC");
    CHECK(kind_of(in, n, "viewport", &f) == LAGFX_RI_SYNTHETIC && kind_of(in, n, "scissor", &f) == LAGFX_RI_SYNTHETIC, "viewport / scissor SYNTHETIC");

    /* an exec-failure bundle with a target */
    b.have_exec = true, b.exec.w = 1920, b.exec.h = 1080, b.exec.samples = 1;
    CHECK(lagfx_repro_target(&b, &w, &h) && w == 1920 && h == 1080, "exec.target is used (REAL)");
    uint32_t ns2 = 0;
    n = lagfx_repro_inputs(&b, in, &ns2);
    CHECK(kind_of(in, n, "render-target size", &f) == LAGFX_RI_REAL && f && ns2 == ns - 1, "exactly the target size turned REAL");
    b.exec.w = 100000;
    CHECK(!lagfx_repro_target(&b, &w, &h) && w == 64, "an absurd target falls back to SYNTHETIC");
    b.exec.w = 1920, b.desc.n_vtx_inputs = 2, b.n_push = 1;
    n = lagfx_repro_inputs(&b, in, &ns2);
    CHECK(kind_of(in, n, "vertex buffer", &f) == LAGFX_RI_SYNTHETIC && kind_of(in, n, "push constants", &f) == LAGFX_RI_SYNTHETIC, "vertex data and declared push ranges are SYNTHETIC");
    b.desc.color_format = VK_FORMAT_UNDEFINED, b.desc.n_color = 0;
    n = lagfx_repro_inputs(&b, in, &ns2);
    CHECK(kind_of(in, n, "attachment formats", &f) == LAGFX_RI_SYNTHETIC, "an UNDEFINED colour format is substituted: SYNTHETIC");
    if (fails) { fprintf(stderr, "%d check(s) failed\n", fails); return 1; }
    puts("repro-draw inputs unit: all checks passed");
    return 0;
}
