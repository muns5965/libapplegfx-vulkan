/* The pre-built AIR-specialized fragment modules (spec_fs_data.c) must not need Int64: the Y700 (Adreno 730, shaderInt64 = 0) refused every one of them at the capability gate
 * ("g7-spec-fs: module X needs a device capability that is not enabled (caps 0x200b ...)"), so the fallback for the failing PSO 40 never ran. Also: every module passes the
 * fail-closed capability scan and declares a valid SPIR-V header. */
#include "protocol/spec_fs.h"
#include "vulkan/caps.h"
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    int fails = 0;
    if (lagfx_specfs_n() != 41) { printf("FAIL table has %u entries, expected 41\n", lagfx_specfs_n()); return 1; }
    for (unsigned i = 1; i <= lagfx_specfs_n(); i++) {
        const lagfx_specfs_t *e = lagfx_specfs_entry(i);
        uint32_t caps = 0;
        const bool ok = lagfx_spv_required_caps_ex(e->spv, e->spv_bytes, &caps);
        const bool hdr = e->spv_bytes >= 20 && e->spv[0] == 0x07230203u;
        const bool no64 = !(caps & LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_INT64));
        printf("%s %s: caps 0x%x%s%s\n", ok && hdr && no64 ? "PASS" : "FAIL", e->name, caps, no64 ? "" : "  <- needs Int64", ok ? "" : "  <- scan failed");
        if (!(ok && hdr && no64)) fails++;
    }
    puts(fails ? "FAIL spec-fs-caps" : "PASS spec-fs-caps: no specialized module needs Int64");
    return fails != 0;
}
