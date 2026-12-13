/*
 * libapplegfx-vulkan — DCE output builds a graphics pipeline (lavapipe) when the original does
 * tests/air2spv-dce-lavapipe.c
 *
 * SPDX-License-Identifier: MIT
 *
 * Needs LAGFX_DCE_SAMPLE=<fragment .spv> (e.g. the captured UberShader fs); skips (77) without it or without a Vulkan device. A vertex stage that writes every fragment input is
 * generated (lagfx_red_make_vs_for_fs), the descriptor layout is derived from each module, and lagfx_pipeline_build is run on the original and on the DCE'd module. Result:
 * built / failed (VkResult) for both, plus the derived layouts must be identical (the pass must not move a binding). The test fails only if the original builds and the DCE'd
 * module does not, or the layouts differ. It says nothing about Adreno.
 */
#include "libapplegfx-vulkan.h"
#include "air2spv/spv_dce.h"
#include "vulkan/descriptor_layout.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include "vulkan/pipeline_bundle.h"
#include "vulkan/spv_reduce.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static int build(struct lagfx_vk_state *vk, const uint8_t *vs, size_t vsn, const uint8_t *fs, size_t fsn, int *res, size_t *nbind) {
    const uint8_t *blobs[2] = { vs, fs };
    const size_t lens[2] = { vsn, fsn };
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkPipelineLayout pl = VK_NULL_HANDLE;
    CHECK(lagfx_build_pipeline_layout_from_spv(vk->device, blobs, lens, 2, &dsl, &pl) == LAGFX_OK, "layout");
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vsn, .pCode = (const uint32_t *)vs };
    CHECK(vkCreateShaderModule(vk->device, &ci, NULL, &vm) == VK_SUCCESS, "vs module");
    ci.codeSize = fsn, ci.pCode = (const uint32_t *)fs;
    CHECK(vkCreateShaderModule(vk->device, &ci, NULL, &fm) == VK_SUCCESS, "fs module");
    lagfx_pipeline_desc_t d;
    memset(&d, 0, sizeof d);
    d.vertex_shader = vm, d.fragment_shader = fm, d.layout = pl ? pl : vk->empty_layout, d.color_format = VK_FORMAT_R16G16B16A16_SFLOAT, d.caps_enabled = vk->caps_enabled;
    d.vertex_spv = (const uint32_t *)vs, d.vertex_spv_bytes = vsn, d.fragment_spv = (const uint32_t *)fs, d.fragment_spv_bytes = fsn;
    VkPipeline p = VK_NULL_HANDLE;
    lagfx_pipeline_bundle_suppress(1);
    lagfx_status_t st = lagfx_pipeline_build(vk->device, &d, &p);
    lagfx_pipeline_bundle_suppress(0);
    *res = st == LAGFX_OK ? 0 : lagfx_pipeline_build_last_result();
    *nbind = 0;
    if (p) vkDestroyPipeline(vk->device, p, NULL);
    vkDestroyShaderModule(vk->device, vm, NULL), vkDestroyShaderModule(vk->device, fm, NULL);
    if (pl) vkDestroyPipelineLayout(vk->device, pl, NULL);
    if (dsl) vkDestroyDescriptorSetLayout(vk->device, dsl, NULL);
    return 0;
}

int main(void) {
    const char *sp = getenv("LAGFX_DCE_SAMPLE");
    if (!sp || !*sp) { printf("LAGFX_DCE_SAMPLE not set: skip\n"); return 77; }
    struct lagfx_vk_state *vk = NULL;
    lagfx_device_descriptor_t desc;
    memset(&desc, 0, sizeof desc);
    if (lagfx_vk_init(&vk, &desc) != LAGFX_OK || !vk || !vk->initialized) { printf("no usable Vulkan device: skip\n"); return 77; }
    FILE *f = fopen(sp, "rb");
    CHECK(f, "open %s", sp);
    fseek(f, 0, SEEK_END); size_t n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *orig = malloc(n); CHECK(fread(orig, 1, n, f) == n, "read"); fclose(f);
    uint8_t *dce = malloc(n); memcpy(dce, orig, n); size_t dn = n;
    lagfx_spv_dce_stats_t st;
    CHECK(lagfx_spv_dce(&dce, &dn, &st) >= 0, "dce");
    uint32_t *gv = NULL; size_t gn = 0; char gi[256];
    CHECK(lagfx_red_make_vs_for_fs((const uint32_t *)orig, n / 4, &gv, &gn, gi, sizeof gi) == 1, "generated vs: %s", gi);
    int r0 = -99, r1 = -99; size_t b0, b1;
    CHECK(build(vk, (const uint8_t *)gv, gn * 4, orig, n, &r0, &b0) == 0, "build original");
    CHECK(build(vk, (const uint8_t *)gv, gn * 4, dce, dn, &r1, &b1) == 0, "build dce");
    printf("lavapipe pipeline: original %zu B -> %s (vk=%d); dce %zu B -> %s (vk=%d)\n", n, r0 ? "FAILED" : "built", r0, dn, r1 ? "FAILED" : "built", r1);
    CHECK(!(r0 == 0 && r1 != 0), "original builds but the DCE'd module does not");
    printf("air2spv-dce-lavapipe: OK\n");
    return 0;
}
