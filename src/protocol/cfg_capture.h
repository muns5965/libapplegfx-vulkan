/* src/protocol/cfg_capture.h — budget / dedup policy of the fragment-config capture (g7-draw-cfg). Pure: no I/O, no Vulkan; the caller reads the bytes and logs.
 * Target draws (fragment function name matches the target, default A2Xghfc) and other draws have separate budgets; draws whose config bytes could not be
 * read (miss) never consume the valid budget; the dedup key covers task, fs hash, pso, rt0 ref, ok/bad and every buffer's state and bytes. */
#ifndef LAGFX_PROTOCOL_CFG_CAPTURE_H
#define LAGFX_PROTOCOL_CFG_CAPTURE_H
#include <stdbool.h>
#include <stdint.h>
#define LAGFX_CFGCAP_VALID_TARGET 16u   /* per ok / bad */
#define LAGFX_CFGCAP_VALID_OTHER  2u    /* per ok / bad */
#define LAGFX_CFGCAP_MISS_MAX     8u    /* miss lines per ok / bad */
#define LAGFX_CFGCAP_ATTEMPTS     4000u /* draws that may try to read at all */
#define LAGFX_CFGCAP_SEEN         96u
typedef struct { unsigned valid[2][2], miss[2], attempts, nseen; uint64_t seen[LAGFX_CFGCAP_SEEN]; } lagfx_cfgcap_t;   /* valid[target][bad], miss[bad] */
enum { LAGFX_CFGCAP_SKIP = 0, LAGFX_CFGCAP_EMIT_VALID = 1, LAGFX_CFGCAP_EMIT_MISS = 2 };
bool lagfx_cfgcap_want(lagfx_cfgcap_t *c, bool target, bool bad);   /* false: nothing left to take for this class (no read needed) */
uint64_t lagfx_cfgcap_key(uint64_t k, const void *p, unsigned n);   /* FNV-1a continue */
/* complete: buffer 0 and buffer 1 both read. Returns what the caller should log. */
int lagfx_cfgcap_decide(lagfx_cfgcap_t *c, bool target, bool bad, bool complete, uint64_t key);
const char *lagfx_cfg_target(void);   /* LAGFX_CFG_FS or "A2Xghfc" */
#endif
