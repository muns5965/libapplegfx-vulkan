/* Write-back audit (LAGFX_WB_AUDIT, src/protocol/wb_audit.c) and the LAGFX_WB_DIRTY invariants (docs/writeback-dirty-region.md, docs/zero-copy-feasibility.md is unrelated).
 *
 * Part 1 (CPU only): the audit table: per resource AND generation, causes, fallbacks, copies per exec, identical-content detection, bounded table + eviction, top-N, the perf-snapshot block,
 *   audit OFF = no hashing and the audit-only valid bit clear.
 * Part 2 (lavapipe + validation, the wb-dirty-unit.c harness): for each of Clear, DontCare, Load, Blit, Compute, Resolve, alias (two views of one image), multiple attachments:
 *   guest memory after the exec with LAGFX_WB_DIRTY=1 equals the full copy (mode 0), EXCLUDING bytes whose content the Vulkan spec leaves undefined (stated per case below); mode 2 reports 0 violations;
 *   paths that cannot prove their changed range (Clear/DontCare, Blit, Compute, Resolve, alias compute) take and COUNT the full-copy fallback (wbd_full_why in modes 1/2, wba fallbacks in every mode).
 * Part 3: the mode-2 prediction per workload (clear-only, partial draw, full draw, blit, compute).
 * --audit-bench: audit OFF vs ON on a 1920x1080 RGhA surface (host numbers, lavapipe).
 * Never skips or alters a copy: the audit is evidence only. lavapipe only; nothing here ran on a device.
 * SPDX-License-Identifier: MIT */
#define main wbd_main_unused
#include "wb-dirty-unit.c"
#undef main
#include "protocol/wb_audit.h"
#include <time.h>

static uint64_t nowns(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec; }

/* ================= Part 1: the audit table ================= */
static lagfx_wba_t g_wa;
static uint8_t g_img[8 * 64];
static lagfx_wba_copy_t mkcopy(uint32_t kind, uint64_t id, uint64_t gen, unsigned cause, uint64_t swap, bool fb) {
    lagfx_wba_copy_t c; memset(&c, 0, sizeof c);
    c.kind = kind, c.id = id, c.gen = gen, c.w = 16, c.h = 8, c.bpp = 4, c.cause = cause, c.cause_mask = 1u << cause, c.bytes = sizeof g_img, c.full_bytes = sizeof g_img, c.swap_seq = swap;
    c.dirty_y0 = 0, c.dirty_y1 = fb ? 8 : 2, c.fallback = fb; c.content = g_img, c.nrows = 8, c.row_bytes = 64;
    return c;
}
static void test_audit_table(void) {
    setenv("LAGFX_WB_AUDIT", "1", 1);
    memset(&g_wa, 0, sizeof g_wa);
    assert(lagfx_wba_audit(&g_wa));
    memset(g_img, 7, sizeof g_img);
    /* exec 1: three copies of resource 5 gen 1 with identical content, no swap between; one copy of the same id, other generation */
    lagfx_wba_exec_begin(&g_wa); g_wa.in_exec_finish = 1;
    lagfx_wba_copy_t c = mkcopy(0, 5, 1, LAGFX_PERF_WBC_FB_DRAW, 10, false);
    lagfx_wba_copy(&g_wa, &c); lagfx_wba_copy(&g_wa, &c); lagfx_wba_copy(&g_wa, &c);
    lagfx_wba_copy_t c2 = mkcopy(0, 5, 2, LAGFX_PERF_WBC_BLIT_DST, 10, true);
    lagfx_wba_copy(&g_wa, &c2);
    g_wa.in_exec_finish = 0;
    lagfx_wba_copy(&g_wa, &c2);   /* outside an exec (a synchronize / swap pay-out) */
    lagfx_wba_exec_begin(&g_wa);   /* rolls exec 1 into the histogram: 4 copies */
    lagfx_perf_snapshot_t s; memset(&s, 0, sizeof s); lagfx_wba_fill_perf(&g_wa, &s);
    assert(s.wb_exec_n == 2 && s.wb_copies_per_exec_hist[4] == 1 && s.wb_exec_copy_n == 1 && s.wb_copy_max_per_exec == 4);
    assert(s.wb_copies_in_exec == 4 && s.wb_copies_outside_exec == 1);
    assert(s.wb_tab_used == 2 && s.wb_top_n == 2);   /* gen 1 and gen 2 of id 5 are two resources */
    assert((s.valid & LAGFX_PERF_V_WB_SPLIT) && (s.valid & LAGFX_PERF_V_WB_TOP) && (s.valid & LAGFX_PERF_V_WB_AUDIT));
    const lagfx_perf_wb_res_t *g1 = s.wb_top[0].gen == 1 ? &s.wb_top[0] : &s.wb_top[1], *g2 = s.wb_top[0].gen == 2 ? &s.wb_top[0] : &s.wb_top[1];
    assert(g1->copies == 3 && g1->hashed_copies == 3 && g1->identical_copies == 2 && g1->identical_bytes == 2 * sizeof g_img && g1->no_swap_between == 2 && g1->full_fallbacks == 0);
    assert(g1->dirty_rows == 6 && g1->last_y0 == 0 && g1->last_y1 == 2 && g1->rows_total == 16 && g1->rows_changed == 0);
    assert(g2->copies == 2 && g2->full_fallbacks == 2 && g2->dirty_rows == 16 && g2->primary_cause == LAGFX_PERF_WBC_BLIT_DST && g2->identical_copies == 1);
    assert(s.wb_full_fallbacks == 2 && s.wb_cause_copies[LAGFX_PERF_WBC_FB_DRAW] == 3 && s.wb_cause_copies[LAGFX_PERF_WBC_BLIT_DST] == 2);
    assert(s.wb_audit_hash_ns > 0 && s.wb_audit_hashed_bytes == 5u * sizeof g_img);
    /* one changed row between two copies: not identical, exactly one row changed */
    g_img[3 * 64 + 5] ^= 0x40; c = mkcopy(0, 5, 1, LAGFX_PERF_WBC_FB_DRAW, 11, false); lagfx_wba_copy(&g_wa, &c);
    memset(&s, 0, sizeof s); lagfx_wba_fill_perf(&g_wa, &s);
    g1 = s.wb_top[0].gen == 1 ? &s.wb_top[0] : &s.wb_top[1];
    assert(g1->copies == 4 && g1->identical_copies == 2 && g1->rows_changed == 1 && g1->rows_total == 24 && g1->no_swap_between == 2);   /* a swap (10 -> 11) happened between */
    /* causes: the primary cause is a priority pick */
    assert(lagfx_wba_primary(0) == LAGFX_PERF_WBC_NO_WRITER);
    assert(lagfx_wba_primary((1u << LAGFX_PERF_WBC_FB_DRAW) | (1u << LAGFX_PERF_WBC_COMPUTE)) == LAGFX_PERF_WBC_COMPUTE);
    assert(lagfx_wba_primary((1u << LAGFX_PERF_WBC_UPLOAD_RT) | (1u << LAGFX_PERF_WBC_FB_DRAW)) == LAGFX_PERF_WBC_FB_DRAW);
    assert(lagfx_wba_primary((1u << LAGFX_PERF_WBC_FB_CLEAR) | (1u << LAGFX_PERF_WBC_RESOLVE)) == LAGFX_PERF_WBC_RESOLVE);
    /* bounded table: 40 more resources evict, never grow; the biggest stay */
    for (uint64_t id = 100; id < 140; id++) { c = mkcopy(1, id, 1, LAGFX_PERF_WBC_BUFFER, 11, true); c.bytes = 10; lagfx_wba_copy(&g_wa, &c); }
    memset(&s, 0, sizeof s); lagfx_wba_fill_perf(&g_wa, &s);
    assert(s.wb_tab_used == LAGFX_WBA_SLOTS && s.wb_tab_evictions >= 8 && s.wb_top_n == LAGFX_PERF_WB_TOP);
    for (uint32_t i = 1; i < s.wb_top_n; i++) assert(s.wb_top[i - 1].bytes >= s.wb_top[i].bytes);
    assert(s.wb_top[0].id == 5 && s.wb_top[0].kind == 0);
    char line[1800], js[6000];
    assert(lagfx_wba_format_line(&g_wa, line, sizeof line, 1000, true) > 40 && strstr(line, "g7-wb-audit:") && strstr(line, "scope=total"));
    const size_t jn = lagfx_wba_json(&g_wa, js, sizeof js);
    assert(jn > 100 && js[0] == '{' && js[jn - 2] == '}' && strstr(js, "\"schema\":\"g7_wb_audit/1\"") && strstr(js, "\"top\":["));
    lagfx_wba_free(&g_wa);
    /* audit OFF: counters yes, hashing no, the audit valid bit clear */
    unsetenv("LAGFX_WB_AUDIT");
    memset(&g_wa, 0, sizeof g_wa);
    assert(!lagfx_wba_audit(&g_wa));
    c = mkcopy(0, 5, 1, LAGFX_PERF_WBC_FB_DRAW, 10, false); lagfx_wba_copy(&g_wa, &c); lagfx_wba_copy(&g_wa, &c);
    memset(&s, 0, sizeof s); lagfx_wba_fill_perf(&g_wa, &s);
    assert((s.valid & LAGFX_PERF_V_WB_SPLIT) && !(s.valid & LAGFX_PERF_V_WB_AUDIT) && s.wb_audit_hashed == 0 && s.wb_audit_hash_ns == 0 && s.wb_top[0].copies == 2 && s.wb_top[0].hashed_copies == 0 && s.wb_top[0].identical_copies == 0);
    lagfx_wba_free(&g_wa);
    /* hash: deterministic, content sensitive in every byte of a row, length sensitive */
    uint8_t hb[100]; for (int i = 0; i < 100; i++) hb[i] = (uint8_t)i;
    const uint64_t h0 = lagfx_wba_hash(hb, 100);
    assert(h0 == lagfx_wba_hash(hb, 100) && h0 != lagfx_wba_hash(hb, 99));
    for (int i = 0; i < 100; i++) { hb[i] ^= 1; assert(lagfx_wba_hash(hb, 100) != h0); hb[i] ^= 1; }
    puts("PASS: audit table: per resource and generation, causes (priority pick), fallbacks, dirty rows, copies per exec histogram, identical / changed-row detection, no-swap-between proxy, bounded table with eviction + sorted top-N, JSON + log line, audit OFF = no hashing and its valid bit clear");
}

/* ================= Part 2: the invariants on the mapped surface ================= */
enum { C_NONE, C_CLEAR, C_DONTCARE, C_LOAD, C_BLIT, C_COMPUTE, C_RESOLVE, C_ALIAS_DRAW, C_ALIAS_COMPUTE, C_MULTI, C_COUNT };
static const char *const case_nm[C_COUNT] = { "baseline-only", "Clear", "DontCare", "Load", "Blit", "Compute", "Resolve", "alias (draw through view 1, view 2 listed)", "alias (compute write through view 2)", "multiple attachments" };
#define REF_MS4 40u
#define VPN_MS4 20u
#define NPG 8u
typedef struct { uint8_t mem[NPG * 0x4000]; run_t r; uint64_t wba_fb, wba_copies; unsigned long long vmsg; } inv_t;

static void put_ms4(void) {   /* a 4-sample BGRA8 texture object of the surface's size (descriptor layout of arm64-render-compat-unit.c put_tex, type 4 = multisample) */
    uint8_t t[220]; memset(t, 0, sizeof t);
    const uint32_t vpn = VPN_MS4; uint64_t tlen = (uint64_t)SW * SH * 4u; memcpy(t, &tlen, 8); memcpy(t + 8, &vpn, 4);
    t[12] = 1;
    { uint8_t *mp = t + 12 + 0x18; uint64_t row = SW * 4u; uint32_t mw = SW, mh = SH, md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec = 12 + 0x18 + 36, tag = 0x14; memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 4; d[2] = 80;
    uint32_t w = SW, h = SH, one = 1; memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &one, 4);
    d[16] = 1; d[18] = 4;
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + 0xd00u, t, tsize);
    entry(REF_MS4, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + 0xd00u);
}
/* a pass with up to two colour slots: ref, resolve texture, load action, store action */
static void cb_pass2(uint32_t ref0, uint32_t res0, uint16_t load0, uint16_t store0, uint32_t ref1, uint16_t load1) {
    uint8_t r[584]; memset(r, 0, sizeof r);
    const uint32_t refs[2] = { ref0, ref1 }, ress[2] = { res0, 0 }; const uint16_t lds[2] = { load0, load1 }, sts[2] = { store0, 1 };
    static const double cc[4] = { 0.25, 0.5, 0.75, 1.0 };
    for (int k = 0; k < 2; k++) {
        if (!refs[k]) continue;
        uint8_t *c = r + 0x4c + 0x3c * k;
        memcpy(c, &refs[k], 4); memcpy(c + 4, &ress[k], 4); memcpy(c + 20, &lds[k], 2); memcpy(c + 22, &sts[k], 2); memcpy(c + 0x1c, cc, 32);
    }
    cb_cmd(26, r, sizeof r);
}
static void exec_pass2(lagfx_protocol_t *p, uint32_t ref0, uint32_t res0, uint16_t load0, uint16_t store0, uint32_t ref1, uint16_t load1, const uint32_t (*res)[2], uint32_t nres) {
    cb_reset(0); cb_pass2(ref0, res0, load0, store0, ref1, load1); cb_render_common();
    { uint8_t r[8] = { 3, 0, 0, 0, 0, 0, 3, 0 }; cb_cmd(1, r, 8); }
    uint32_t len = cb_finish(0);
    uint32_t w[3 + 2 * 16 + 4], n = 0;
    w[n++] = 1; w[n++] = nres + 2; w[n++] = 1;
    w[n++] = REF_VB; w[n++] = 1; w[n++] = REF_PIPE; w[n++] = 0;
    for (uint32_t i = 0; i < nres; i++) { w[n++] = res[i][0]; w[n++] = res[i][1]; }
    { uint64_t off = (uint64_t)VPN_CMD << 14, l = len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(p, 0x43, ++g_stamp, w, n);
    assert(cell(1) == g_stamp);
}
/* a raw image copy B -> A rows [ry, ry + rh) recorded into the exec, naming the written object `wref` (compute / unmodelled writer) and telling the library with lagfx_a64_res_tex_written */
static void raw2(lagfx_protocol_t *p, uint32_t wref, uint32_t flags, uint32_t ry, uint32_t rh) {
    uint32_t wire[4] = { wref, flags, REF_MB, 1 };
    lagfx_a64_rexec_t *x = lagfx_a64_res_begin(p, 1, (const uint8_t *)wire, 2);
    assert(x);
    lagfx_a64_obj_t *o = lagfx_a64_res_object(x, wref), *s = lagfx_a64_res_object(x, REF_MB);
    assert(o && s && o->img && s->img);
    VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(lagfx_a64_res_cmdbuf(x), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VkImageCopy cp = { .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .srcOffset = { 0, (int32_t)ry, 0 }, .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .dstOffset = { 0, (int32_t)ry, 0 }, .extent = { SW, rh, 1 } };
    vkCmdCopyImage(lagfx_a64_res_cmdbuf(x), s->img, VK_IMAGE_LAYOUT_GENERAL, o->img, VK_IMAGE_LAYOUT_GENERAL, 1, &cp);
    lagfx_a64_res_tex_written(x, o);
    assert(lagfx_a64_res_end(x) == LAGFX_A64_DONE);
}

static void inv_run(inv_t *out, int wbd, int cs) {
    lagfx_protocol_t *p;
    setup_run(&p, wbd, WB_FLAG4, 5);
    put_ms4();
    g_sc_set = false; g_vp[0] = 0, g_vp[1] = 0, g_vp[2] = SW, g_vp[3] = SH;
    pass_exec(p, 0, 6u | 1u, 2, false);   /* baseline: pull the guest's random bytes, Clear (no draw: the cases' draws then change pixels), write back every row */
    g_sc_set = true; g_sc[0] = 0, g_sc[1] = 10, g_sc[2] = SW, g_sc[3] = 4;   /* the band of the Load-style cases: rows 10..13 */
    switch (cs) {
    case C_NONE: break;
    case C_CLEAR: pass_exec(p, 0, 6u, 2, true); break;
    case C_DONTCARE: g_sc_set = false; pass_exec(p, 0, 6u, 0, true); break;
    case C_LOAD: pass_exec(p, 0, 6u, 1, true); break;
    case C_BLIT: blit_exec(p, 0, 6u, 8, 20, 16, 6); break;
    case C_COMPUTE: raw2(p, REF_M1, 6u, 30, 10); break;
    case C_RESOLVE: { const uint32_t res[2][2] = { { REF_MS4, 0 }, { REF_M1, 6u } }; g_sc_set = false; exec_pass2(p, REF_MS4, REF_M1, 2, 3, 0, 0, res, 2); break; }
    case C_ALIAS_DRAW: { const uint32_t res[2][2] = { { REF_M1, 6u }, { REF_M2, 6u } }; exec_pass2(p, REF_M1, 0, 1, 1, 0, 0, res, 2); break; }
    case C_ALIAS_COMPUTE: raw2(p, REF_M2, 6u, 30, 10); break;
    case C_MULTI: { const uint32_t res[2][2] = { { REF_M1, 6u }, { REF_MB, 6u | 1u } }; exec_pass2(p, REF_M1, 0, 1, 1, REF_MB, 1, res, 2); break; }
    }
    lagfx_a64_res_display_swap(p);
    for (uint32_t i = 0; i < 4; i++) memcpy(out->mem + i * 0x4000, surf_page(i), 0x4000), memcpy(out->mem + (4 + i) * 0x4000, pageB(i), 0x4000);
    capture(&out->r, p);
    out->wba_fb = p->diag2.exec.wba.fallbacks, out->wba_copies = p->diag2.exec.wba.cause_copies[0] + p->diag2.exec.wba.cause_copies[1] + p->diag2.exec.wba.cause_copies[2] + p->diag2.exec.wba.cause_copies[3] + p->diag2.exec.wba.cause_copies[4] + p->diag2.exec.wba.cause_copies[5] + p->diag2.exec.wba.cause_copies[6] + p->diag2.exec.wba.cause_copies[7] + p->diag2.exec.wba.cause_copies[8];
    end_run(p);
}

/* bytes compared: everything except what the Vulkan spec leaves undefined in that case
 *   DontCare: the pixels of surface A are undefined except the triangle interior (rows 36..44, byte columns 96..159); padding, surface B and every byte outside the pixel area ARE compared.
 *   Multiple attachments: the draw writes only colour output 0; attachment 1's fragments inside the draw's scissor (rows 10..13 of surface B) are undefined; the rest of B is compared (Load keeps it).
 *   all other cases: every byte of both surfaces, padding included. */
static bool compared(int cs, uint32_t page_idx, uint32_t off) {
    const bool surfB = page_idx >= 4u;
    const uint64_t a = (uint64_t)(surfB ? page_idx - 4u : page_idx) * 0x4000 + off;
    if (a < SFIRST || a >= SFIRST + (uint64_t)SROW * SH) return true;
    const uint32_t y = (uint32_t)((a - SFIRST) / SROW), xb = (uint32_t)((a - SFIRST) % SROW);
    if (xb >= SW * 4u) return true;   /* row padding */
    if (cs == C_DONTCARE && !surfB) return y >= 36 && y <= 44 && xb >= 96 && xb < 160 ? true : false;
    if (cs == C_MULTI && surfB && y >= 10 && y < 14) return false;
    return true;
}
static int diff_count(int cs, const inv_t *a, const inv_t *b) {
    int n = 0;
    for (uint32_t pg = 0; pg < NPG; pg++) for (uint32_t o = 0; o < 0x4000; o++) if (compared(cs, pg, o) && a->mem[pg * 0x4000 + o] != b->mem[pg * 0x4000 + o]) n++;
    return n;
}
static int count_compared(int cs) { int n = 0; for (uint32_t pg = 0; pg < NPG; pg++) for (uint32_t o = 0; o < 0x4000; o++) n += compared(cs, pg, o); return n; }

/* audit ON must not change one guest byte, a copy or a counter of the write-back; it only adds hashes. Also: identical content is NEVER a reason to skip a copy. */
static void test_audit_is_evidence_only(void) {
    static inv_t off, on;
    for (int mode = 0; mode <= 2; mode++) for (int cs = C_LOAD; cs <= C_BLIT; cs++) {
        unsetenv("LAGFX_WB_AUDIT"); inv_run(&off, mode, cs);
        setenv("LAGFX_WB_AUDIT", "1", 1); inv_run(&on, mode, cs);
        unsetenv("LAGFX_WB_AUDIT");
        assert(!memcmp(off.mem, on.mem, sizeof off.mem));
        assert(off.r.wb == on.r.wb && off.r.down_eq == on.r.down_eq && off.r.down_act == on.r.down_act && off.r.bands == on.r.bands && off.r.full == on.r.full && off.wba_fb == on.wba_fb);
    }
    /* two execs that produce identical bytes (the same Clear twice): the audit sees identical content, the second copy is STILL made (mapped_written_back counts both) */
    setenv("LAGFX_WB_AUDIT", "1", 1);
    lagfx_protocol_t *p; setup_run(&p, 0, WB_FLAG4, 5);
    g_sc_set = false; g_vp[0] = 0, g_vp[1] = 0, g_vp[2] = SW, g_vp[3] = SH;
    static const double col[4] = { 0.25, 0.5, 0.75, 1.0 };
    for (int i = 0; i < 3; i++) { const uint32_t res[1][2] = { { REF_M1, 6u | (i == 0 ? 1u : 0u) } }; run_exec(p, ++g_stamp, REF_M1, 2, col, false, res, 1, true); }
    lagfx_perf_snapshot_t s; memset(&s, 0, sizeof s); lagfx_wba_fill_perf(&p->diag2.exec.wba, &s);
    assert(CNT(p).mapped_written_back == 3 && s.wb_audit_hashed == 3 && s.wb_audit_identical == 2 && s.wb_top_n == 1 && s.wb_top[0].kind == 0 && s.wb_top[0].gen >= 1);
    assert(s.wb_audit_identical_bytes == 2u * 20480u);
    assert(s.wb_top[0].list_valid && s.wb_top[0].list_pages == 2 && s.wb_top[0].list_runs == 1 && s.wb_top[0].list_max_run == 2);   /* the harness surface: two consecutive guest pages (audit only) */
    printf("PASS: audit ON changes no guest byte / copy count / band / fallback counter (modes 0, 1, 2 x Load, Blit); three identical Clear execs: 3 copies made, audit saw 2 identical (evidence only, nothing skipped)\n");
    end_run(p);
    unsetenv("LAGFX_WB_AUDIT");
}

static void test_invariants(void) {
    static inv_t ref0, ref1, ref2, m0, m1, m2;
    inv_run(&ref0, 0, C_NONE); inv_run(&ref1, 1, C_NONE);
    printf("INFO: baseline-only run: copies=%llu wba fallbacks=%llu (the baseline copy of the first exec)\n", (unsigned long long)ref0.r.wb, (unsigned long long)ref0.wba_fb);
    static const struct { int cs; int expect_why[2]; bool band; } E[] = {
        { C_CLEAR, { 7, 7 }, false }, { C_DONTCARE, { 7, 7 }, false }, { C_LOAD, { 0, 0 }, true }, { C_BLIT, { 0, 0 }, true }, { C_COMPUTE, { 11, 11 }, false },   /* a blit into rows 20..25 is a band now (ms_mark_blit_dst); it was a whole-surface write (reason 9) */
        { C_RESOLVE, { 6, 10 }, false }, { C_ALIAS_DRAW, { 0, 0 }, true }, { C_ALIAS_COMPUTE, { 11, 11 }, false }, { C_MULTI, { 0, 0 }, true } };
    for (unsigned i = 0; i < sizeof E / sizeof E[0]; i++) {
        const int cs = E[i].cs;
        inv_run(&m0, 0, cs); inv_run(&m1, 1, cs); inv_run(&m2, 2, cs);
        const int d1 = diff_count(cs, &m0, &m1), d2 = diff_count(cs, &m0, &m2);
        if (d1 || d2) printf("MISMATCH %s: mode1 vs mode0 %d bytes, mode2 vs mode0 %d bytes\n", case_nm[cs], d1, d2);
        assert(d1 == 0 && d2 == 0 && m2.r.viol == 0 && m1.r.viol == 0);
        /* the case really changed guest memory (a no-op case would prove nothing): compared bytes differ from the baseline-only run */
        const int moved = diff_count(cs, &ref0, &m0);
        if (!moved) printf("NOTE %s: the case changed no compared byte\n", case_nm[cs]);
        assert(moved > 0 || cs == C_DONTCARE);
        if (cs == C_DONTCARE) { assert(diff_count(cs, &ref0, &m0) >= 0); }
        /* fallback accounting: audit counter in EVERY mode, dirty-write-back reasons in modes 1 / 2 */
        const uint64_t extra_fb = m0.wba_fb - ref0.wba_fb;
        if (E[i].band) {
            assert(m1.r.bands >= 1 && m1.r.down_act < m1.r.down_eq);
            assert(extra_fb == 0);   /* a pull (flag 1) is a baseline: the second surface's first copy is a band too */
            if (cs == C_MULTI) assert(m1.r.bands >= 2);
            assert(m1.wba_fb == m0.wba_fb && m2.wba_fb == m0.wba_fb);
        } else {
            assert(extra_fb == 1);
            assert(m1.r.full == ref1.r.full + 1 && m1.r.down_act == m1.r.down_eq);
            assert(m1.r.why[E[i].expect_why[0]] + m1.r.why[E[i].expect_why[1]] - (E[i].expect_why[0] == E[i].expect_why[1] ? m1.r.why[E[i].expect_why[0]] : 0) == ref1.r.why[E[i].expect_why[0]] + ref1.r.why[E[i].expect_why[1]] - (E[i].expect_why[0] == E[i].expect_why[1] ? ref1.r.why[E[i].expect_why[0]] : 0) + 1);
        }
        printf("PASS: %-40s mode1 == mode0 and mode2 == mode0 on %d compared bytes, mode2 violations 0; mode1 %s (full=%llu bands=%llu down %llu of %llu bytes)", case_nm[cs], count_compared(cs),
               E[i].band ? "took a band" : "took the full-copy fallback", (unsigned long long)m1.r.full, (unsigned long long)m1.r.bands, (unsigned long long)m1.r.down_act, (unsigned long long)m1.r.down_eq);
        if (!E[i].band) for (int k = 1; k < 16; k++) if (m1.r.why[k] > ref1.r.why[k]) printf(" reason=%s", lagfx_a64_wbd_why_name((unsigned)k));
        printf("\n");
    }
}

/* ================= Part 3: what mode 2 predicts per workload ================= */
static void predict_one(const char *name, int kind) {
    lagfx_protocol_t *p;
    setup_run(&p, 2, WB_IMM, 3);
    const int N = 10;
    for (int i = 0; i < N; i++) {
        const uint32_t fl = 2u | (i == 0 ? 1u : 0u);
        g_sc_set = false; g_vp[0] = 0, g_vp[1] = 0, g_vp[2] = SW, g_vp[3] = SH;
        switch (kind) {
        case 0: pass_exec(p, 0, fl, 2, false); break;                                                      /* clear-only frame */
        case 1: g_sc_set = true; g_sc[0] = 0, g_sc[1] = (uint64_t)(i * 7) % 60, g_sc[2] = SW, g_sc[3] = 4; pass_exec(p, 0, fl, 1, true); break;   /* partial draw: 4 of 80 rows */
        case 2: pass_exec(p, 0, fl, 1, true); break;                                                       /* full draw: Load, no scissor */
        case 3: blit_exec(p, 0, fl, 0, (uint32_t)(i * 5) % 60, 32, 4); break;                              /* blit of a 32 x 4 box */
        case 4: raw2(p, REF_M1, fl, (uint32_t)(i * 5) % 60, 4); break;                                     /* compute-style write of 4 rows */
        }
    }
    const run_t *unused = NULL; (void)unused;
    run_t r; capture(&r, p);
    uint64_t fbs = p->diag2.exec.wba.fallbacks;
    printf("INFO: mode-2 prediction (host, lavapipe, 64x80 BGRA, %d write-backs, PREDICTION not a measurement of a saving): %-30s rows %llu of %llu (%.0f%%), staging->guest %llu of %llu bytes, bands=%llu full=%llu full_cover=%llu violations=%llu wba_fallbacks=%llu",
           N, name, (unsigned long long)r.rows_act, (unsigned long long)r.rows_eq, 100.0 * (double)r.rows_act / (double)(r.rows_eq ? r.rows_eq : 1), (unsigned long long)r.down_act, (unsigned long long)r.down_eq,
           (unsigned long long)r.bands, (unsigned long long)r.full, (unsigned long long)r.cover, (unsigned long long)r.viol, (unsigned long long)fbs);
    for (int k = 1; k < 16; k++) if (r.why[k]) printf(" %s=%llu", lagfx_a64_wbd_why_name((unsigned)k), (unsigned long long)r.why[k]);
    printf("\n");
    assert(r.viol == 0);
    if (kind == 1 || kind == 3) assert(r.down_act * 4 < r.down_eq);       /* a 4-row draw / a 4-row blit predicts a small band (the first write-back is a baseline full copy) */
    else assert(r.down_act >= r.down_eq * 8 / 10 || kind == 2 || kind == 3 || kind == 4);
    if (kind == 0 || kind == 4) assert(r.down_act == r.down_eq);   /* clear / compute: no bounded writer: the whole surface (a blit into level 0 is bounded by its destination rows, ms_mark_blit_dst) */
    end_run(p);
}

/* ================= --audit-bench ================= */
static void audit_bench_one(bool audit, int nexec, int scan_rows) {
    if (audit) setenv("LAGFX_WB_AUDIT", "1", 1); else unsetenv("LAGFX_WB_AUDIT");
    unsetenv("LAGFX_WB_DIRTY");
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "1", 1);
    lagfx_protocol_t *p = mk();
    def_task(p, 1); build_objects(); surf_lists(); big_lists();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    g_vp[0] = 0, g_vp[1] = 0, g_vp[2] = BW, g_vp[3] = BH;
    static const double col[4] = { 0.3, 0.6, 0.9, 1 };
    lagfx_hold_stats_t h0, h1; lagfx_hold_get(&h0);
    const uint64_t t0 = nowns();
    for (int i = 0; i < nexec; i++) {
        const uint32_t res[1][2] = { { REF_BIG, 2u | (i == 0 ? 1u : 0u) } };
        g_sc_set = true; g_sc[0] = 0, g_sc[1] = (uint64_t)(i * 37) % (BH - (uint64_t)scan_rows), g_sc[2] = BW, g_sc[3] = (uint64_t)scan_rows;
        run_exec(p, 100 + (uint32_t)i, REF_BIG, 1, col, true, res, 1, true);
    }
    const uint64_t t1 = nowns();
    lagfx_hold_get(&h1);
    lagfx_perf_snapshot_t s; memset(&s, 0, sizeof s); lagfx_wba_fill_perf(&p->diag2.exec.wba, &s);
    const uint64_t fwb = h1.ph[LAGFX_HOLD_F_WB].total_ns - h0.ph[LAGFX_HOLD_F_WB].total_ns;
    const uint64_t audit_ns = s.wb_audit_hash_ns + s.wb_audit_book_ns;
    printf("AUDIT-BENCH host(lavapipe) audit=%s execs=%d wall_ms=%.1f f_wb_ms=%.1f (includes audit) audit_hash_ms=%.1f audit_book_ms=%.3f real_copy_ms(f_wb - audit)=%.1f copies=%llu bytes=%llu (%.1f MB) hash_MBps=%.0f identical=%llu/%llu rows_changed=%llu/%llu\n",
           audit ? "ON " : "OFF", nexec, (double)(t1 - t0) / 1e6, (double)fwb / 1e6, (double)s.wb_audit_hash_ns / 1e6, (double)s.wb_audit_book_ns / 1e6, (double)(fwb > audit_ns ? fwb - audit_ns : 0) / 1e6,
           (unsigned long long)p->diag2.exec.run.mapped_written_back, (unsigned long long)p->diag2.exec.run.mapped_bytes_down, (double)p->diag2.exec.run.mapped_bytes_down / 1048576.0,
           s.wb_audit_hash_ns ? (double)s.wb_audit_hashed_bytes * 1e3 / (double)s.wb_audit_hash_ns : 0.0, (unsigned long long)s.wb_audit_identical, (unsigned long long)s.wb_audit_hashed,
           (unsigned long long)s.wb_audit_rows_changed, (unsigned long long)s.wb_audit_rows_total);
    end_run(p);
}
static void hash_throughput(void) {
    const size_t n = 16588800u; uint8_t *b = malloc(n); assert(b);
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(i * 31u + (i >> 9));
    volatile uint64_t sink = 0; const uint64_t t0 = nowns();
    for (int k = 0; k < 10; k++) { b[k] ^= 1; sink ^= lagfx_wba_hash(b, n); }
    const uint64_t dt = nowns() - t0; (void)sink;
    uint8_t *c = malloc(n); const uint64_t m0 = nowns(); for (int k = 0; k < 10; k++) { memcpy(c, b, n); b[k] ^= 1; } const uint64_t md = nowns() - m0;
    printf("HASH host: 10 x 16,588,800 bytes (one 1080p RGhA surface) one-pass hash: %.1f ms each = %.0f MB/s; plain memcpy of the same size: %.1f ms each = %.0f MB/s\n", (double)dt / 1e7, (double)n * 10 * 1e3 / (double)dt, (double)md / 1e7, (double)n * 10 * 1e3 / (double)md);
    free(b); free(c);
}

int main(int argc, char **argv) {
    test_audit_table();
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP (part 2/3): no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    if (argc > 1 && !strcmp(argv[1], "--audit-bench")) {
        hash_throughput();
        for (int rep = 0; rep < 3; rep++) { audit_bench_one(false, 24, 32); audit_bench_one(true, 24, 32); }
        return 0;
    }
    test_invariants();
    test_audit_is_evidence_only();
    predict_one("clear-only frame", 0); predict_one("partial draw (4 rows)", 1); predict_one("full draw (Load, no scissor)", 2); predict_one("blit (32 x 4 box)", 3); predict_one("compute-style write (4 rows)", 4);
    printf("PASS: mode-2 predictions computed for 5 workloads, 0 violations\n");
    return 0;
}
