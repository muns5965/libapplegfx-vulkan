/* libapplegfx-vulkan — pre-built AIR-specialized fragment modules: lookup. See spec_fs.h. SPDX-License-Identifier: MIT */
#include "spec_fs.h"
#include <stdlib.h>
#include <string.h>

bool lagfx_specfs_enabled(void) {
    const char *e = getenv("LAGFX_SPEC_FS");
    return !(e && e[0] == '0');
}
static const lagfx_specfs_t *g_t; static unsigned g_n; static uint64_t g_vs, g_fs; static int g_ovr;
int lagfx_specfs_test_fail_original;
void lagfx_specfs_test_override(const lagfx_specfs_t *t, unsigned n, uint64_t vs_hash, uint64_t fs_hash) { g_ovr = t != NULL; g_t = t, g_n = n, g_vs = vs_hash, g_fs = fs_hash; }
unsigned lagfx_specfs_n(void) { return g_ovr ? g_n : lagfx_specfs_count; }
const lagfx_specfs_t *lagfx_specfs_entry(unsigned m) { return m >= 1u && m <= lagfx_specfs_n() ? (g_ovr ? g_t : lagfx_specfs_table) + (m - 1u) : NULL; }
bool lagfx_specfs_pair_known(uint64_t vs_hash, uint64_t fs_hash) {
    return lagfx_specfs_n() && vs_hash == (g_ovr ? g_vs : lagfx_specfs_vs_hash) && fs_hash == (g_ovr ? g_fs : lagfx_specfs_fs_hash);
}
unsigned lagfx_specfs_match(const uint8_t cfg[LAGFX_SPECFS_CFG_BYTES]) {
    for (unsigned i = 1; i <= lagfx_specfs_n(); i++)
    {
        const lagfx_specfs_t *e = lagfx_specfs_entry(i); bool any = false, same = true;
        for (unsigned b = 0; b < LAGFX_SPECFS_CFG_BYTES; b++) { if (e->mask[b]) any = true; if ((uint8_t)((e->cfg[b] ^ cfg[b]) & e->mask[b])) { same = false; break; } }
        if (any && same) return i;
    }
    return 0u;
}
