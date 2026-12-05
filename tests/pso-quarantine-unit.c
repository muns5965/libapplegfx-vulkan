/* In-run pipeline suspect bookkeeping (arm64_pipeline.h lagfx_psus_*): pure logic, no Vulkan. Proves the set semantics and the PENDING-only decision.
 * It does NOT prove the exec hooks nor any device behaviour. SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include "protocol/arm64_pipeline.h"
static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
int main(void) {
    lagfx_psus_set_t s; lagfx_psus_clear(&s);
    CHECK(s.n == 0 && !lagfx_psus_has(&s, 1, 2));
    CHECK(lagfx_psus_add(&s, 1, 2, 7) && s.n == 1 && lagfx_psus_has(&s, 1, 2));
    CHECK(lagfx_psus_add(&s, 1, 2, 9) && s.n == 1);            /* a repeat is not a second entry */
    CHECK(!lagfx_psus_has(&s, 2, 1) && !lagfx_psus_has(&s, 1, 3));   /* the pair is ordered and exact */
    for (uint32_t i = 0; i < LAGFX_PSUS_MAX; i++) (void)lagfx_psus_add(&s, 100 + i, 5, i);
    CHECK(s.n == LAGFX_PSUS_MAX && s.dropped == 1);            /* full: counted, never overflows */
    CHECK(!lagfx_psus_add(&s, 999, 999, 0) && s.dropped == 2 && !lagfx_psus_has(&s, 999, 999));
    CHECK(lagfx_psus_add(&s, 1, 2, 0));                        /* a known key is still true when full */
    lagfx_psus_clear(&s);
    CHECK(s.n == 0 && s.dropped == 0 && !lagfx_psus_has(&s, 1, 2));
    CHECK(lagfx_psus_decide(1, true, false) == 1);             /* PENDING only */
    CHECK(lagfx_psus_decide(0, true, false) == 0);             /* DONE */
    CHECK(lagfx_psus_decide(2, true, false) == 0);             /* FAILED: the file quarantine's business */
    CHECK(lagfx_psus_decide(1, false, false) == 0);            /* LAGFX_PSO_QUARANTINE=0 */
    CHECK(lagfx_psus_decide(1, true, true) == 0);              /* device already lost before this exec */
    if (!fails) puts("pso-quarantine-unit: OK");
    return fails ? 1 : 0;
}
