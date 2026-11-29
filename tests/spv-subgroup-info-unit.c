/* lagfx_spv_subgroup_info: operations AND built-ins, legacy / KHR ops, capability truncation shown, malformed input not "valid". Real glslang modules from tools/gpu-compat (fragment shader with ballot /
 * shuffle / arithmetic / gl_SubgroupSize / gl_SubgroupInvocationID, and one without any subgroup use) plus synthetic words. SPDX-License-Identifier: MIT */
#include "vulkan/caps.h"
#include "../tools/gpu-compat/spv.h"
#include <stdio.h>
#include <string.h>
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
static int has_cap(const struct lagfx_spv_sg_info *i, uint32_t c) { for (uint32_t k = 0; k < i->ncap; k++) if (i->caps[k] == c) return 1; return 0; }
int main(void) {
    struct lagfx_spv_sg_info i;
    lagfx_spv_subgroup_info(spv_sg_frag, sizeof spv_sg_frag, &i);
    CHECK(i.valid);
    CHECK(has_cap(&i, 61) && has_cap(&i, 63) && has_cap(&i, 64) && has_cap(&i, 65));   /* GroupNonUniform, Arithmetic, Ballot, Shuffle */
    CHECK(i.group_non_uniform_ops >= 4);                                               /* ballot, bitcount, shuffle, add */
    CHECK(i.builtin_subgroup_size >= 1 && i.builtin_local_invocation_id >= 1);
    CHECK(i.cap_total == i.ncap);
    lagfx_spv_subgroup_info(spv_basic_frag, sizeof spv_basic_frag, &i);
    CHECK(i.valid && i.group_non_uniform_ops == 0 && i.builtin_subgroup_size == 0 && i.builtin_local_invocation_id == 0 && !has_cap(&i, 61));
    /* a built-in with NO operation at all still counts (the old op-only count said 0 here) */
    uint32_t b[] = { 0x07230203, 0x10300, 0, 10, 0,  (2u << 16) | 17u, 1,  (4u << 16) | 71u, 5, 11, 36,  (4u << 16) | 71u, 6, 11, 41,  (4u << 16) | 71u, 7, 11, 4418 };
    lagfx_spv_subgroup_info(b, sizeof b, &i);
    CHECK(i.valid && i.group_non_uniform_ops == 0 && i.builtin_subgroup_size == 1 && i.builtin_local_invocation_id == 1 && i.builtin_masks == 1 && i.ncap == 1);
    /* more capabilities than the list holds: truncation is reported, the total stays exact */
    uint32_t c[5 + 2 * 70];
    c[0] = 0x07230203; c[1] = 0x10300; c[2] = 0; c[3] = 10; c[4] = 0;
    for (int k = 0; k < 70; k++) { c[5 + 2 * k] = (2u << 16) | 17u; c[6 + 2 * k] = (uint32_t)k; }
    lagfx_spv_subgroup_info(c, sizeof c, &i);
    CHECK(i.valid && i.ncap == 64 && i.cap_total == 70);
    /* legacy and KHR ballot opcodes, quad ops are a subset of the non-uniform count */
    uint32_t o[] = { 0x07230203, 0x10300, 0, 10, 0,  (5u << 16) | 262u, 1, 2, 3, 4,  (4u << 16) | 4421u, 1, 2, 3,  (6u << 16) | 365u, 1, 2, 3, 4, 5,  (6u << 16) | 366u, 1, 2, 3, 4, 5 };
    lagfx_spv_subgroup_info(o, sizeof o, &i);
    CHECK(i.valid && i.legacy_group_ops == 1 && i.khr_ballot_ops == 1 && i.group_non_uniform_ops == 2 && i.quad_ops == 2);
    /* malformed: zero word count, truncated instruction, bad magic, odd size -> not valid */
    uint32_t m1[] = { 0x07230203, 0x10300, 0, 10, 0, 0 };
    lagfx_spv_subgroup_info(m1, sizeof m1, &i); CHECK(!i.valid);
    uint32_t m2[] = { 0x07230203, 0x10300, 0, 10, 0, (9u << 16) | 17u, 1 };
    lagfx_spv_subgroup_info(m2, sizeof m2, &i); CHECK(!i.valid);
    uint32_t m3[] = { 0xdeadbeef, 0x10300, 0, 10, 0, (2u << 16) | 17u, 1 };
    lagfx_spv_subgroup_info(m3, sizeof m3, &i); CHECK(!i.valid);
    lagfx_spv_subgroup_info(b, sizeof b - 1, &i); CHECK(!i.valid);
    lagfx_spv_subgroup_info(NULL, 0, &i); CHECK(!i.valid);
    puts("spv-subgroup-info-unit: OK");
    return 0;
}
