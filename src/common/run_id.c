/* LAGFX_RUN_ID sanitizing (kept out of device.c so tests that stub the log functions can still link the bundle writer). SPDX-License-Identifier: MIT */
#include "protocol/diag.h"
#include <stdio.h>
#include <stdlib.h>

/* LAGFX_RUN_ID (set by the Henge app) reduced to [A-Za-z0-9._-], at most 64 chars; "none" when unset/empty/nothing left. */
void lagfx_run_id_sanitized(char *out, size_t cap) {
    if (!out || cap == 0) return;
    const char *v = getenv("LAGFX_RUN_ID");
    size_t n = 0, lim = cap - 1 < 64 ? cap - 1 : 64;
    for (; v && *v && n < lim; v++) {
        char c = *v;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-') out[n++] = c;
    }
    out[n] = 0;
    if (n == 0) snprintf(out, cap, "%s", "none");
}
