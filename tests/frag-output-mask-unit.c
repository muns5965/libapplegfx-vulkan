/* Fragment output scan: which colour Locations the shader writes. SPDX-License-Identifier: MIT */
#include "vulkan/pipeline_build.h"
#include "fs-one-output-spv.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    uint32_t m = 0;
    assert(lagfx_spv_fragment_output_mask(k_fs_one_output_spv, sizeof k_fs_one_output_spv / 4, "main", &m) && m == 1u);   /* the captured pass 28 FS: Location 0 only (Location 1 is an Input) */
    assert(!lagfx_spv_fragment_output_mask(NULL, 0, "main", &m) && m == 0xffffffffu);                                      /* not SPIR-V: assume everything written */
    uint32_t bad[8] = { 0x07230203u, 0x10000u, 0, 1, 0, 0, 0, 0 };
    assert(!lagfx_spv_fragment_output_mask(bad, 6, "main", &m) && m == 0xffffffffu);                                       /* header only, zero-length instruction guard */
    assert(!lagfx_spv_fragment_output_mask(k_fs_one_output_spv, sizeof k_fs_one_output_spv / 4, "nonexistent", &m) && m == 0xffffffffu);   /* wrong entry point: assume everything written */
    puts("PASS: fragment output mask"); return 0;
}
