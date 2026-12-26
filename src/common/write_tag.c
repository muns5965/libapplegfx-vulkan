/* libapplegfx-vulkan - write tag (see write_tag.h). Diagnostics only. SPDX-License-Identifier: MIT */
#include "common/write_tag.h"
#include <string.h>

int lagfx_wtag_on;   /* plain int, written by lagfx_arm64_write_tag_enable, read relaxed everywhere: a stale read only delays the first tags */
static __thread lagfx_wtag_t g_tag;

void lagfx_wtag_push(lagfx_wtag_t *old, uint32_t writer, uint32_t task, uint32_t ref, uint32_t kind, uint64_t obj, uint64_t length) {
    *old = g_tag;
    g_tag.writer = writer, g_tag.task = task, g_tag.ref = ref, g_tag.kind = kind, g_tag.obj = obj, g_tag.length = length, g_tag.off = 0;
}
void lagfx_wtag_pop(const lagfx_wtag_t *old) { g_tag = *old; }
void lagfx_wtag_set_off(uint64_t off) { g_tag.off = off; }
int lagfx_wtag_get(lagfx_wtag_t *out) {
    if (!out || !g_tag.writer) return 0;
    *out = g_tag;
    return 1;
}

int lagfx_worig_on;   /* plain int like lagfx_wtag_on */
static __thread lagfx_worig_t g_orig;
static __thread int g_orig_set;
void lagfx_worig_set(const lagfx_worig_t *w) { if (w) g_orig = *w, g_orig_set = 1; else g_orig_set = 0; }
int lagfx_worig_get(lagfx_worig_t *out) { if (!out || !g_orig_set) return 0; *out = g_orig; return 1; }
/* four independent 64-bit lanes (multiply + rotate): one page costs a few microseconds, a byte-wise FNV about ten times that */
uint64_t lagfx_worig_hash(const void *p, uint64_t n) {
    const uint8_t *b = p; uint64_t h[4] = { 0x9e3779b97f4a7c15ull, 0xc2b2ae3d27d4eb4full, 0x165667b19e3779f9ull, 0x27d4eb2f165667c5ull };
    for (uint64_t i = 0; i + 32u <= n; i += 32u)
        for (int k = 0; k < 4; k++) { uint64_t w; memcpy(&w, b + i + 8 * k, 8); h[k] = (h[k] ^ w) * 0x9fb21c651e98df25ull; h[k] ^= h[k] >> 29; }
    uint64_t r = n;
    for (int k = 0; k < 4; k++) { r = (r ^ h[k]) * 0x9fb21c651e98df25ull; r ^= r >> 32; }
    return r;
}
