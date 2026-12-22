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
