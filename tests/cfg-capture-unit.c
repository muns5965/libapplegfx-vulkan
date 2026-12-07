#include "protocol/cfg_capture.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static uint64_t K(uint32_t task, uint32_t fs, uint32_t pso, int bad, uint8_t b) { uint32_t id[3] = { task, fs, pso }; uint64_t k = lagfx_cfgcap_key(1469598103934665603ull, id, sizeof id); k = lagfx_cfgcap_key(k, &bad, sizeof bad); return lagfx_cfgcap_key(k, &b, 1); }
int main(void) {
    lagfx_cfgcap_t c; memset(&c, 0, sizeof c);
    /* unrelated draws do not consume the target budget */
    for (unsigned i = 0; i < 50; i++) if (lagfx_cfgcap_want(&c, false, true)) lagfx_cfgcap_decide(&c, false, true, true, K(1, 9, 100 + i, 1, (uint8_t)i));
    assert(c.valid[0][1] == LAGFX_CFGCAP_VALID_OTHER && c.valid[1][1] == 0);
    assert(lagfx_cfgcap_want(&c, true, true));
    /* repeated misses never consume the valid budget; misses are capped separately */
    unsigned miss = 0; for (unsigned i = 0; i < 40; i++) miss += lagfx_cfgcap_decide(&c, true, true, false, K(1, 5, 42, 1, (uint8_t)i)) == LAGFX_CFGCAP_EMIT_MISS;
    assert(miss == LAGFX_CFGCAP_MISS_MAX && c.valid[1][1] == 0);
    assert(lagfx_cfgcap_decide(&c, true, true, true, K(1, 5, 42, 1, 200)) == LAGFX_CFGCAP_EMIT_VALID);
    /* same config: not-drawn and drawn are both recorded, a repeat is not */
    assert(lagfx_cfgcap_decide(&c, true, false, true, K(1, 5, 42, 0, 7)) == LAGFX_CFGCAP_EMIT_VALID);
    assert(lagfx_cfgcap_decide(&c, true, false, true, K(1, 5, 42, 0, 7)) == LAGFX_CFGCAP_SKIP);
    /* same pso number in another task is distinct */
    assert(lagfx_cfgcap_decide(&c, true, false, true, K(2, 5, 42, 0, 7)) == LAGFX_CFGCAP_EMIT_VALID);
    /* log cap holds */
    for (unsigned i = 0; i < 500; i++) lagfx_cfgcap_decide(&c, true, true, true, K(3, 5, i, 1, (uint8_t)i)), lagfx_cfgcap_decide(&c, true, false, true, K(3, 5, i, 0, (uint8_t)i));
    assert(c.valid[1][1] == LAGFX_CFGCAP_VALID_TARGET && c.valid[1][0] == LAGFX_CFGCAP_VALID_TARGET && !lagfx_cfgcap_want(&c, true, true));
    assert(c.nseen <= LAGFX_CFGCAP_SEEN);
    puts("cfg-capture-unit ok"); return 0;
}
