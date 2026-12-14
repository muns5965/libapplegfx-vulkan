#include <stdio.h>
#include "../src/protocol/half_census.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)
static void px(uint8_t *b, uint16_t r, uint16_t g, uint16_t bl, uint16_t a) { memcpy(b, &r, 2); memcpy(b + 2, &g, 2); memcpy(b + 4, &bl, 2); memcpy(b + 6, &a, 2); }
int main(void) {
    lagfx_half_census_t c; lagfx_half_census_init(&c, 8, 8);
    uint8_t q[8];
    px(q, 0x3c00, 0x3c00, 0x3c00, 0x3c00); lagfx_half_census_px(&c, q, 0, 0);   /* 1.0 : not >1 */
    px(q, 0x3c01, 0, 0, 0x3c00); lagfx_half_census_px(&c, q, 1, 0);             /* just above 1 : counts */
    px(q, 0x5eb6, 0x5172, 0x2b56, 0x3c00); lagfx_half_census_px(&c, q, 2, 0);   /* 429.5, 43.2, 0.057 : two channels > 1 */
    px(q, 0xbc01, 0, 0, 0x3c00); lagfx_half_census_px(&c, q, 3, 0);             /* negative below -1 : not counted as >1 */
    CHECK(c.gt1_ch == 3 && c.nan_px == 0 && c.inf_ch == 0 && !c.have);
    px(q, 0x7e00, 0x7e00, 0x7e00, 0x3c00); lagfx_half_census_px(&c, q, 6, 2);   /* the NaN pixel of the report */
    px(q, 0xfe00, 0, 0, 0x3c00); lagfx_half_census_px(&c, q, 4, 5);             /* NaN with the sign bit set (hidden by a black test) */
    px(q, 0x7c00, 0xfc00, 0, 0x3c00); lagfx_half_census_px(&c, q, 7, 7);        /* +Inf and -Inf: counted as Inf, not NaN */
    px(q, 0x7e00, 0, 0, 0x7e00); lagfx_half_census_px(&c, q, 1, 1);             /* NaN in alpha only is not a colour NaN: here R is NaN too, counts once */
    CHECK(c.nan_px == 3 && c.negnan_px == 1 && c.inf_ch == 2);
    CHECK(c.have && c.fx == 6 && c.fy == 2 && c.fpx[0] == 0x00 && c.fpx[1] == 0x7e);
    CHECK(c.x0 == 1 && c.y0 == 1 && c.x1 == 6 && c.y1 == 5);
    lagfx_half_census_t d; lagfx_half_census_init(&d, 8, 8); px(q, 0, 0, 0, 0x7e00); lagfx_half_census_px(&d, q, 0, 0);
    CHECK(d.nan_px == 0);   /* alpha NaN alone is not counted */
    printf(fails ? "half-census: %d FAILED\n" : "half-census: all passed\n", fails);
    return fails != 0;
}
