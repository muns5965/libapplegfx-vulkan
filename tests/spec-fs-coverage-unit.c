/* Coverage of the specialized-module table against the 57 distinct configs the Y700 logged (Dec 8) and the 9 the S26 logged (Dec 11): every config must match EXACTLY on the masked bytes except the ones whose generated
 * module was rejected on purpose (n03, n14: their pixels differed from the original uber shader). The comparison itself is not relaxed: a config one masked byte off must NOT match. */
#include "protocol/spec_fs.h"
#include "spec-fs-y700-cfgs.h"
#include "spec-fs-s26-cfgs.h"
#include "spec-fs-y700b-cfgs.h"
#include <stdio.h>
#include <string.h>

static void hex52(const char *h, uint8_t *o) { for (unsigned i = 0; i < LAGFX_SPECFS_CFG_BYTES; i++) { unsigned v; sscanf(h + 2 * i, "%2x", &v); o[i] = (uint8_t)v; } }
static int check_set(const char *tag, const char *const *cfgs, unsigned n, const char *const *rej, unsigned nrej) {
    int bad = 0; unsigned matched = 0, flips = 0, flipped_match = 0;
    for (unsigned i = 0; i < n; i++) {
        uint8_t c[LAGFX_SPECFS_CFG_BYTES]; hex52(cfgs[i], c);
        bool rejected = false; for (unsigned k = 0; k < nrej; k++) rejected |= !strcmp(cfgs[i], rej[k]);
        const unsigned m = lagfx_specfs_match(c);
        if (!rejected && !m) { printf("FAIL %s config %s has no module\n", tag, cfgs[i]); bad++; }
        if (rejected && m) { printf("FAIL %s rejected config %s matches module %s\n", tag, cfgs[i], lagfx_specfs_entry(m)->name); bad++; }
        matched += m != 0;
        if (!m) continue;
        /* exactness: flip one masked byte of a matching config -> must not match the same entry */
        const lagfx_specfs_t *e = lagfx_specfs_entry(m);
        for (unsigned b = 0; b < LAGFX_SPECFS_CFG_BYTES; b++) if (e->mask[b]) { uint8_t d[LAGFX_SPECFS_CFG_BYTES]; memcpy(d, c, sizeof d); d[b] ^= 0x40; flips++; flipped_match += lagfx_specfs_match(d) == m; }
    }
    if (flipped_match) { printf("FAIL %s: %u single-byte flips still matched the same entry\n", tag, flipped_match); bad++; }
    printf("INFO %s: %u configs, %u matched, %u rejected-by-design, %u single-byte flips checked\n", tag, n, matched, nrej, flips);
    return bad;
}
int main(void) {
    int bad = check_set("y700", k_y700_cfgs, (unsigned)(sizeof k_y700_cfgs / sizeof *k_y700_cfgs), k_y700_rejected, (unsigned)(sizeof k_y700_rejected / sizeof *k_y700_rejected));
    bad += check_set("y700b", k_y700b_cfgs, (unsigned)(sizeof k_y700b_cfgs / sizeof *k_y700b_cfgs), k_y700b_rejected, (unsigned)(sizeof k_y700b_rejected / sizeof *k_y700b_rejected));
    bad += check_set("s26", k_s26_cfgs, (unsigned)(sizeof k_s26_cfgs / sizeof *k_s26_cfgs), k_s26_rejected, (unsigned)(sizeof k_s26_rejected / sizeof *k_s26_rejected));
    puts(bad ? "FAIL spec-fs-coverage" : "PASS spec-fs-coverage");
    return bad != 0;
}
