/* Coverage of the specialized-module table against the 57 distinct configs the Y700 logged (Dec 8): every config must match EXACTLY on the masked bytes except the ones whose generated
 * module was rejected on purpose (n03, n14: their pixels differed from the original uber shader). The comparison itself is not relaxed: a config one masked byte off must NOT match. */
#include "protocol/spec_fs.h"
#include "spec-fs-y700-cfgs.h"
#include <stdio.h>
#include <string.h>

static void hex52(const char *h, uint8_t *o) { for (unsigned i = 0; i < LAGFX_SPECFS_CFG_BYTES; i++) { unsigned v; sscanf(h + 2 * i, "%2x", &v); o[i] = (uint8_t)v; } }
int main(void) {
    int bad = 0; unsigned n = (unsigned)(sizeof k_y700_cfgs / sizeof *k_y700_cfgs), nrej = (unsigned)(sizeof k_y700_rejected / sizeof *k_y700_rejected), matched = 0;
    for (unsigned i = 0; i < n; i++) {
        uint8_t c[LAGFX_SPECFS_CFG_BYTES]; hex52(k_y700_cfgs[i], c);
        bool rejected = false; for (unsigned k = 0; k < nrej; k++) rejected |= !strcmp(k_y700_cfgs[i], k_y700_rejected[k]);
        const unsigned m = lagfx_specfs_match(c);
        if (!rejected && !m) { printf("FAIL config %s has no module\n", k_y700_cfgs[i]); bad++; }
        if (rejected && m) { printf("FAIL rejected config %s matches module %s\n", k_y700_cfgs[i], lagfx_specfs_entry(m)->name); bad++; }
        matched += m != 0;
    }
    /* exactness: flip one masked byte of a matching config -> must not match (unless another entry has that exact value) */
    unsigned flips = 0, flipped_match = 0;
    for (unsigned i = 0; i < n; i++) {
        uint8_t c[LAGFX_SPECFS_CFG_BYTES]; hex52(k_y700_cfgs[i], c);
        const unsigned m = lagfx_specfs_match(c); if (!m) continue;
        const lagfx_specfs_t *e = lagfx_specfs_entry(m);
        for (unsigned b = 0; b < LAGFX_SPECFS_CFG_BYTES; b++) if (e->mask[b]) { uint8_t d[LAGFX_SPECFS_CFG_BYTES]; memcpy(d, c, sizeof d); d[b] ^= 0x40; flips++; flipped_match += lagfx_specfs_match(d) == m; }
    }
    if (flipped_match) { printf("FAIL %u single-byte flips still matched the same entry\n", flipped_match); bad++; }
    printf("INFO %u configs, %u matched, %u rejected-by-design, %u single-byte flips checked\n", n, matched, nrej, flips);
    puts(bad ? "FAIL spec-fs-coverage" : "PASS spec-fs-coverage");
    return bad != 0;
}
