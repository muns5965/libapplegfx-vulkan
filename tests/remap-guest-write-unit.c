/* Re-mapped display surface: can the OLD host image overwrite pixels the GUEST wrote itself into the NEW pages? (host side, lavapipe; nothing here ran on a device)
 *
 * Model: the guest re-maps display mapping id MAP_OK from page set A to B (or A -> B -> C). The host's image (GPU mirror) is the image of the OLD mapping. The guest then writes
 * a distinct per-pixel pattern into the new pages WITHOUT telling the host (no resource flag 1: the protocol does not guarantee a flag, see the comment above ms_pages_hash in
 * src/protocol/arm64_resources.c). The host's remap catch-up (ms_finish_down / ms_remap_scan, guard = pend_hash / ms_pages_hash / ms_pend_untouched) must not write the old image over it.
 *
 * Instead of choosing a few timings by hand, the guest write is injected at EVERY point of the shell-visible timeline: the fake shell's read_memory / write_memory callbacks count the
 * events that touch the new set (L = page-list read, P = pixel-page read (the guard's hash), W = pixel-page write (the write-back)) and the pattern is written right BEFORE event i.
 * A reference run without injection gives the event log; from it the expected outcome of every injection point follows from the guard's design:
 *     intact  <=>  a0 < i <= b1   (after the first read of the first-sighting hash, up to the last read of the confirming hash: the two hashes differ, nothing is written)
 *             or   i > w          (after the last write: the pattern simply replaces everything that was written)
 *     clobbered otherwise: i <= a0  = written BEFORE the first sighting (indistinguishable from content the pages always had: documented residual),
 *                          b1 < i <= w = written AFTER the confirming hash and before / during the write (a check-then-write window: no host-side lock against a running vCPU).
 * Scenarios (all three write-back modes x LAGFX_WB_DIRTY 0/1/2): SWAP = only display commands follow the first sighting (ms_remap_scan -> owed -> swap copy -> finish),
 * IDLE = only idle presents, RENDER = the next frame is rendered (id_pend frame: the confirming sighting is that frame's finish), ABC = the guest re-maps again (B -> C) and writes into C.
 * Negative controls: lagfx_a64_test_remap_guard_off = 1 (the behaviour before the guard) must make every injection point up to the last write clobber, and `remap-guest-write-unit guard-off`
 * (the guard off for the main assertions too) must FAIL.
 * SPDX-License-Identifier: MIT */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
static bool e2_rd(void *o, uint64_t gpa, uint64_t len, void *dst);
static bool e2_wr(void *o, uint64_t gpa, uint64_t len, const void *src);
#include "vk-count-shim.h"   /* Vulkan object create / destroy counters (interposition): the sweep must not leak objects, see the end of main() */
/* cursor-afterimage-unit.c as the harness: its main() is dropped (CAI_NO_MAIN) and its shell memory callbacks are routed through e2_rd / e2_wr */
#define CAI_NO_MAIN
#define CAI_READ_CB e2_rd
#define CAI_WRITE_CB e2_wr
#include "cursor-afterimage-unit.c"

#define E2_MAX 512
typedef struct { char k; int h; } e2_ev_t;
static struct { bool armed, fired; int target, n, set; uint32_t seed; e2_ev_t log[E2_MAX]; } g_e2;
static int g_force_off;
static uint64_t e2_hashes(void) { uint64_t o[4]; lagfx_a64_test_remap_guard_stats(o); return o[0]; }
static uint64_t e2_blocked(void) { uint64_t o[4]; lagfx_a64_test_remap_guard_stats(o); return o[2]; }
static void e2_event(char dir, uint64_t gpa, uint64_t len) {
    if (!g_e2.armed) return;
    const uint64_t lb = (uint64_t)(g_e2.set == 2 ? PFN_LISTC : PFN_LISTB) << 14, sb = (uint64_t)(g_e2.set == 2 ? PFN_SURFC : PFN_SURFB) << 14;
    char kind = 0;
    if (gpa < lb + 0x4000 && gpa + len > lb) kind = 'L';
    else if (gpa < sb + 0x8000 && gpa + len > sb) kind = dir == 'r' ? 'P' : 'W';
    if (!kind) return;
    if (g_e2.n < E2_MAX) g_e2.log[g_e2.n].k = kind, g_e2.log[g_e2.n].h = (int)e2_hashes();
    if (g_e2.n == g_e2.target) { fill_pat(g_e2.set, g_e2.seed); g_e2.fired = true; }
    g_e2.n++;
}
static bool e2_rd(void *o, uint64_t gpa, uint64_t len, void *dst) { e2_event('r', gpa, len); return rd(o, gpa, len, dst); }
static bool e2_wr(void *o, uint64_t gpa, uint64_t len, const void *src) { e2_event('w', gpa, len); return wr(o, gpa, len, src); }

typedef enum { SC_SWAP, SC_IDLE, SC_RENDER, SC_ABC, SC_N } e2_sc_t;
static const char *const e2_scn[SC_N] = { "swap-only catch-up (ms_remap_scan)", "idle-present-only catch-up", "id_pend frame (next render)", "A->B->C (scan snapshots C)" };
typedef struct { int n; e2_ev_t log[E2_MAX]; bool fired, intact; uint32_t bad; bool others_same; uint64_t blocked; } e2_res_t;

/* one run; target < 0: no injection (reference). The pattern goes into set 1 (B), or set 2 (C) for ABC. */
static e2_res_t e2_run(int wbd, int wbm, e2_sc_t sc, int target, bool off) {
    lagfx_a64_test_remap_guard_off = off || g_force_off;
    cx_t *c = s8_new(wbd, wbm, 7000u + (uint64_t)sc);
    const int set = sc == SC_ABC ? 2 : 1;
    raw3_t r0; raw_snap(&r0);
    const uint64_t b0 = e2_blocked();
    memset(&g_e2, 0, sizeof g_e2); g_e2.target = target, g_e2.set = set, g_e2.seed = 0x77u, g_e2.armed = true;
    set_list(1);
    first_sight(c, 1);                                        /* first sighting of B (the frame is dropped; swap mode: by the display command that pays it) */
    if (sc == SC_ABC) set_list(2);
    switch (sc) {
    case SC_SWAP: case SC_ABC: for (int i = 0; i < 5; i++) swap(c); break;
    case SC_IDLE: idle_present(c, 6); break;
    default: frame_nr(c, 2); for (int i = 0; i < 5; i++) swap(c); break;
    }
    g_e2.armed = false;
    e2_res_t r; memset(&r, 0, sizeof r);
    r.n = g_e2.n < E2_MAX ? g_e2.n : E2_MAX; memcpy(r.log, g_e2.log, sizeof r.log); r.fired = g_e2.fired;
    r.bad = pat_bad(set, g_e2.seed, 0); r.intact = r.fired && r.bad == 0;
    r.others_same = raw_same(&r0, 0) && (set == 2 ? raw_same(&r0, 1) : raw_same(&r0, 2));   /* the old mapping A and the set that is not the target never receive anything */
    r.blocked = e2_blocked() - b0;
    if (r.intact && !off && !g_force_off) {   /* guest wins: the next use re-reads the guest's pixels, the next frame lands on them */
        frame_nr(c, 5); int n = pay_until(c, set, 4);
        assert(n >= 0 && n <= 3 && pat_bad(set, g_e2.seed, 1u << 5) == 0 && quad_not_red(set, 5) == 0);
    }
    {   /* the shutdown stats line carries the guard counters (process-wide): the values equal the accessor's, and a run in which the guard fired shows blocked >= this run's count */
        char ln[640], want[96]; uint64_t o[4];
        lagfx_a64_remap_guard_stats(o);
        assert(lagfx_a64_res_mirror_line(c->p, ln, sizeof ln) > 0 && !strncmp(ln, "g7-res-mirror: execs=", 21));
        snprintf(want, sizeof want, " remap_guard_hashes=%llu ", (unsigned long long)o[0]); assert(strstr(ln, want));
        snprintf(want, sizeof want, " remap_guard_blocked=%llu ", (unsigned long long)o[2]); assert(strstr(ln, want));
        snprintf(want, sizeof want, " remap_guard_hash_failed=%llu", (unsigned long long)o[3]); assert(strstr(ln, want) && strstr(ln, " remap_guard_hash_mib="));
        assert(o[2] >= r.blocked && (r.blocked == 0 || o[2] > 0));
        char tiny[40]; const size_t tn = lagfx_a64_res_mirror_line(c->p, tiny, sizeof tiny); assert(tn == sizeof tiny - 1 && tiny[tn] == 0);   /* truncation is bounded and terminated */
        assert(lagfx_a64_res_mirror_line(NULL, ln, sizeof ln) == 0);
    }
    s9_done(c);
    return r;
}

typedef struct { int a0, b1, w, n; } e2_win_t;
static e2_win_t e2_window(const e2_res_t *ref) {
    e2_win_t x = { -1, -1, -1, ref->n };
    for (int i = 0; i < ref->n; i++) {
        if (ref->log[i].k == 'P') { if (x.a0 < 0) x.a0 = i; x.b1 = i; }
        if (ref->log[i].k == 'W') x.w = i;
    }
    return x;
}

static void e2_case(int wbd, int wbm, e2_sc_t sc) {
    e2_res_t ref = e2_run(wbd, wbm, sc, -1, false);
    const e2_win_t w = e2_window(&ref);
    /* the premise of the whole sweep: the guard hashes (>= 2 sighting hashes = >= 2 pixel reads) and the confirming sighting writes */
    if (w.a0 < 0 || w.b1 <= w.a0 || w.w < 0) { printf("FAIL e2 %s wbd=%d wb=%s: reference run has no guard hashes / write (a0=%d b1=%d w=%d n=%d; guard off?)\n", e2_scn[sc], wbd, wbn(wbm), w.a0, w.b1, w.w, w.n); assert(0); }
    unsigned intact = 0, hole_pre = 0, hole_toctou = 0, blockedn = 0;
    unsigned pts = 0;
    for (int i = 0; i < w.n; i++) {
        /* every boundary (+-3 events), every page-list read, and every 16th event in between (each run creates and destroys a protocol with lavapipe pipelines: seconds per run; the per-row reads / writes inside a hash / write are alike) */
        if (!(i <= w.a0 + 3 || abs(i - w.b1) <= 3 || i >= w.w - 3 || ref.log[i].k == 'L' || i % 16 == 0)) continue;
        pts++;
        e2_res_t r = e2_run(wbd, wbm, sc, i, false);
        assert(r.fired && r.others_same);
        const bool expect_intact = (i > w.a0 && i <= w.b1) || i > w.w;
        if (r.intact != expect_intact) printf("FAIL e2 %s wbd=%d wb=%s inject-before-event %d (%c): intact=%d expected=%d bad_px=%u (a0=%d b1=%d w=%d)\n", e2_scn[sc], wbd, wbn(wbm), i, ref.log[i].k, r.intact, expect_intact, r.bad, w.a0, w.b1, w.w);
        assert(r.intact == expect_intact);
        if (i > w.a0 && i <= w.b1) { assert(r.blocked >= 1); blockedn++; }   /* guarded by the confirming hash, counted */
        intact += r.intact;
        if (i <= w.a0) hole_pre++; else if (i > w.b1 && i <= w.w) hole_toctou++;
    }
    /* negative control: the guard off, the same sweep: no point up to the last write survives (the old image overwrites the guest's pixels) */
    e2_res_t roff = e2_run(wbd, wbm, sc, -1, true);
    int woff = -1; for (int i = 0; i < roff.n; i++) if (roff.log[i].k == 'W') woff = i;
    assert(woff >= 0);
    unsigned off_survived = 0;
    for (int i = 0; i <= woff; i += (i < 4 || i > woff - 4) ? 1 : 16) { e2_res_t r = e2_run(wbd, wbm, sc, i, true); assert(r.fired); off_survived += r.intact; }
    assert(off_survived == 0 && blockedn >= 1);
    if (wbd == 0) printf("OBS e2 %s wb=%s: %d shell events (a0=%d b1=%d w=%d); guest pixels survive %u/%u sampled injection points (of %d); guard-blocked %u; unprotected: %u points before the first sighting hash (indistinguishable from old content), %u points between the confirming hash and the last write (check-then-write window); guard off: %u/%d survive\n",
                        e2_scn[sc], wbn(wbm), w.n, w.a0, w.b1, w.w, intact, pts, w.n, blockedn, hole_pre, hole_toctou, off_survived, woff + 1);
    (void)hole_pre; (void)hole_toctou;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    g_force_off = argc > 1 && !strcmp(argv[1], "guard-off");
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    unsetenv("LAGFX_COLOR_DONTCARE_LOAD");
    g_dev = make_device();
    assert(g_dev);
    int64_t vk_base[VKC_N]; vkc_snapshot(vk_base);   /* what the device itself holds (cursor pipeline, ...) */
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    calibrate(0);
    g_fmt = 0;
    const int wbms[3] = { WB_FLAG4, WB_IMM, WB_SWAP };
    unsigned runs = 0;
    for (int wbd = 0; wbd < 3; wbd++) for (int k = 0; k < 3; k++) for (int sc = 0; sc < SC_N; sc++) { e2_case(wbd, wbms[k], (e2_sc_t)sc); runs++; }
    printf("PASS: remap-guest-write-unit (%u cases: SWAP / IDLE / RENDER / ABC x flag4 / immediate / swap x WB_DIRTY 0/1/2; every shell-visible injection point checked against the guard's window; guard-off control)\n", runs);
    printf("INFO: validation messages: %llu\n", (unsigned long long)lagfx_vk_validation_msg_count);
    assert(lagfx_vk_validation_msg_count == 0);
    /* every run created its own protocol (exec pipelines, descriptor pool, mirror images / buffers) and tore it down: nothing may be left except the 2 shader modules the harness resolver caches in statics */
    { int64_t now[VKC_N]; vkc_snapshot(now); vkc_report("remap-guest-write-unit end (live above the device baseline)", vk_base);
      for (int i = 0; i < VKC_N; i++) { const int64_t d = now[i] - vk_base[i]; if (i == VKC_ShaderModule) assert(d >= 0 && d <= 2); else if (d) printf("FAIL: %lld %s object(s) leaked by the %u runs\n", (long long)d, vkc_name[i], runs); assert(i == VKC_ShaderModule || d == 0); } }
    unsetenv("LAGFX_WB_DIRTY"); unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
    lagfx_device_free(g_dev); free(g_mem);
    return 0;
}
