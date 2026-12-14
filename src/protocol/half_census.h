/* NaN / Inf / >1 census of an RGBA half-float image (diagnostics only: counts, never clamps or replaces anything). */
#ifndef LAGFX_HALF_CENSUS_H
#define LAGFX_HALF_CENSUS_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint64_t nan_px, negnan_px, inf_ch, gt1_ch;   /* pixels with a NaN colour channel; of those, with the sign bit set; Inf channels; channels strictly > 1.0 (positive, finite) */
    uint32_t x0, y0, x1, y1, fx, fy;              /* bbox of NaN pixels; first NaN pixel (row-major) */
    bool have; uint8_t fpx[8];
} lagfx_half_census_t;

static inline void lagfx_half_census_init(lagfx_half_census_t *c, uint32_t w, uint32_t h) { memset(c, 0, sizeof *c); c->x0 = w; c->y0 = h; }

/* one RGBA16F pixel (8 bytes, little-endian R,G,B,A) at (x, y) */
static inline void lagfx_half_census_px(lagfx_half_census_t *c, const uint8_t *q, uint32_t x, uint32_t y) {
    bool pn = false, pneg = false;
    for (uint32_t k = 0; k < 3u; k++) {
        uint16_t hv; memcpy(&hv, q + 2u * k, 2);
        uint32_t e = (hv >> 10) & 0x1fu, f = hv & 0x3ffu;
        if (e == 31u) { if (f) { pn = true; if (hv & 0x8000u) pneg = true; } else c->inf_ch++; }
        else if (!(hv & 0x8000u) && (e > 15u || (e == 15u && f))) c->gt1_ch++;
    }
    if (!pn) return;
    c->nan_px++; if (pneg) c->negnan_px++;
    if (!c->have) { c->have = true; c->fx = x; c->fy = y; memcpy(c->fpx, q, 8); }
    if (x < c->x0) c->x0 = x;
    if (x > c->x1) c->x1 = x;
    if (y < c->y0) c->y0 = y;
    if (y > c->y1) c->y1 = y;
}
#endif
