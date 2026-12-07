#include "cfg_capture.h"
#include <stdlib.h>
bool lagfx_cfgcap_want(lagfx_cfgcap_t *c, bool target, bool bad) {
    if (c->attempts >= LAGFX_CFGCAP_ATTEMPTS) return false;
    unsigned lim = target ? LAGFX_CFGCAP_VALID_TARGET : LAGFX_CFGCAP_VALID_OTHER;
    if (c->valid[target][bad] >= lim && c->miss[bad] >= LAGFX_CFGCAP_MISS_MAX) return false;
    if (c->valid[target][bad] >= lim && !target) return false;
    return true;
}
uint64_t lagfx_cfgcap_key(uint64_t k, const void *p, unsigned n) { const uint8_t *b = p; for (unsigned i = 0; i < n; i++) k = (k ^ b[i]) * 1099511628211ull; return k; }
int lagfx_cfgcap_decide(lagfx_cfgcap_t *c, bool target, bool bad, bool complete, uint64_t key) {
    c->attempts++;
    for (unsigned i = 0; i < c->nseen; i++) if (c->seen[i] == key) return LAGFX_CFGCAP_SKIP;
    unsigned lim = target ? LAGFX_CFGCAP_VALID_TARGET : LAGFX_CFGCAP_VALID_OTHER;
    if (complete) { if (c->valid[target][bad] >= lim) return LAGFX_CFGCAP_SKIP; c->valid[target][bad]++; }
    else { if (!target || c->miss[bad] >= LAGFX_CFGCAP_MISS_MAX) return LAGFX_CFGCAP_SKIP; c->miss[bad]++; }
    if (c->nseen < LAGFX_CFGCAP_SEEN) c->seen[c->nseen++] = key;
    return complete ? LAGFX_CFGCAP_EMIT_VALID : LAGFX_CFGCAP_EMIT_MISS;
}
const char *lagfx_cfg_target(void) { const char *e = getenv("LAGFX_CFG_FS"); return e && *e ? e : "A2Xghfc"; }
