/* ARM64 exec Blit / Copy records 300 / 301 / 302 / 303 with NON-DEFAULT values of the fields the earlier tests leave at zero: level, slice, destination level / slice of 303, depth and
 * z origin on a 3D texture with a padded image pitch, and the trailing `options` word of 300 / 302. Every case writes DIFFERENT bytes to the subresources it names and reads each back
 * through 302 (an ignored level / slice would make two writes land in the same subresource and the read-backs differ from the expected bytes, which are computed here, not by the
 * executor). Guest layouts: payload offsets of src/protocol/arm64_resources.c blit_300_302 / blit_303 (docs/field-audit-blit-copy.md). Lavapipe + validation layer.
 * SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-blit-unit.c"
#undef main

enum { R_ARR = 40, R_MIP2, R_VOL };

static void build_field_objects(void) {
    build_objects();
    const uint64_t ma[1][5] = {{0, 64, 16, 16, 1}};
    mk_texture(R_ARR, 4 * PG, 26, 3, 70, 16, 16, 1, 1, 4, 0, 1024, ma);                                  /* 16x16 RGBA8, 2D array of 4 slices */
    const uint64_t mm[3][5] = {{0, 256, 64, 64, 1}, {16384, 128, 32, 32, 1}, {20480, 64, 16, 16, 1}};      /* 64x64 with 3 levels: slot R_MIP2 is a second one (R_MIP is used by other tests) */
    mk_texture(R_MIP2, 2 * PG, 28, 2, 70, 64, 64, 1, 3, 1, 0, 0, mm);
    const uint64_t mv[1][5] = {{0, 64, 16, 16, 4}};
    mk_texture(R_VOL, 2 * PG, 30, 7, 70, 16, 16, 4, 1, 1, 0, 0, mv);                                      /* 16x16x4 RGBA8 3D */
}
static void c300o(cmds_t *c, uint32_t buf, uint32_t tex, uint64_t off, uint64_t row, uint64_t img, uint64_t w, uint64_t h, uint64_t d, uint64_t ox, uint64_t oy, uint64_t oz, uint16_t slice, uint16_t level, uint32_t options) {
    c300(c, buf, tex, off, row, img, w, h, d, ox, oy, oz, slice, level);
    w32(c->b + c->n - 0x58 + 0x54, options);   /* word after level (the record is 0x58 long) */
}
static void c303s(cmds_t *c, uint32_t a, uint32_t b, uint64_t sx, uint64_t sy, uint64_t w, uint64_t h, uint64_t dx, uint64_t dy, uint16_t ss, uint16_t sl, uint16_t ds, uint16_t dl) { c303(c, a, b, sx, sy, 0, w, h, 1, dx, dy, 0, ss, sl, ds, dl); }

static void clear_b(void) { va_fill((uint64_t)VPN_B << 14, 0xee, 2 * PG); }
static bool run_eq(const char *what, const uint32_t *rf, uint32_t nres, cmds_t *c, uint32_t nok) {
    lagfx_a64_stats_t s0 = *S();
    run(rf, nres, c);
    const bool ok = S()->blit_done == s0.blit_done + nok && S()->blit_rejected == s0.blit_rejected;
    if (!ok) fprintf(stderr, "%s: blit_done +%llu (want %u), rejected +%llu\n", what, (unsigned long long)(S()->blit_done - s0.blit_done), nok, (unsigned long long)(S()->blit_rejected - s0.blit_rejected));
    if (!ok) { fprintf(stderr, "  rej_why:"); for (int i = 0; i < 14; i++) fprintf(stderr, " %llu", (unsigned long long)S()->blit_rej_why[i]); fprintf(stderr, " (other short objA objB kind box pitch fit lin overlap format ms scratch range)\n"); }
    CHECK(ok, what);
    return ok;
}
static bool same(const uint8_t *got, const uint8_t *want, uint32_t n) { return !memcmp(got, want, n); }

/* 300 into level 1 and level 2 (different bytes), then 302 of each, plus level 0 untouched. */
static void test_level(void) {
    build_field_objects();
    uint8_t a[2 * PG], got[2 * PG], l1[32 * 32 * 4], l2[16 * 16 * 4];
    pat(a, sizeof a, 3);
    for (uint32_t y = 0; y < 32; y++) memcpy(l1 + y * 128, a + 0x1000 + y * 160, 128);   /* level 1 source rows: buffer offset 0x1000, row pitch 160 */
    for (uint32_t y = 0; y < 16; y++) memcpy(l2 + y * 64, a + 0x3000 + y * 96, 64);       /* level 2 source rows: offset 0x3000, row pitch 96 */
    va_write((uint64_t)VPN_A << 14, a, sizeof a); clear_b();
    cmds_t c = {0};
    c300(&c, R_A, R_MIP2, 0x1000, 160, 160 * 32, 32, 32, 1, 0, 0, 0, 0, 1);
    c300(&c, R_A, R_MIP2, 0x3000, 96, 96 * 16, 16, 16, 1, 0, 0, 0, 0, 2);
    c302(&c, R_MIP2, R_B, 0, 0, 0, 32, 32, 1, 0, 1, 0, 128, 4096);
    c302(&c, R_MIP2, R_B, 0, 0, 0, 16, 16, 1, 0, 2, 8192, 64, 1024);
    c302(&c, R_MIP2, R_B, 0, 0, 0, 16, 16, 1, 0, 0, 12288, 64, 1024);       /* level 0 corner: never written */
    uint32_t rf[6] = { R_A, 1, R_MIP2, 1, R_B, 1 | 4 };
    run_eq("300 level 1 / 300 level 2 / three 302 executed", rf, 3, &c, 5);
    va_read((uint64_t)VPN_B << 14, got, sizeof got);
    CHECK(same(got, l1, sizeof l1), "300 with level 1 writes level 1 (rows of the 160 byte pitch), 302 level 1 reads exactly that");
    CHECK(same(got + 8192, l2, sizeof l2), "300 with level 2 writes level 2, 302 level 2 reads exactly that (level 1 write did not alias it)");
    uint32_t l0_hits = 0; for (uint32_t i = 0; i < 1024; i++) l0_hits += got[12288 + i] == l1[i] && l1[i] != 0xee;
    CHECK(l0_hits < 64, "level 0 does not hold the level 1 bytes (the level field is honoured, not folded to 0)");
    /* 303 between levels: level 1 box (8,4) 16x8 -> level 2 at (0,8); read level 2 back */
    clear_b(); c.n = 0;
    c303s(&c, R_MIP2, R_MIP2, 8, 4, 16, 8, 0, 8, 0, 1, 0, 2);
    c302(&c, R_MIP2, R_B, 0, 0, 0, 16, 16, 1, 0, 2, 0, 64, 1024);
    uint32_t rf2[4] = { R_MIP2, 0, R_B, 1 | 4 };
    run_eq("303 level 1 -> level 2 and 302", rf2, 2, &c, 2);
    va_read((uint64_t)VPN_B << 14, got, 1024);
    uint8_t want[1024]; memcpy(want, l2, 1024);
    for (uint32_t y = 0; y < 8; y++) memcpy(want + (8 + y) * 64, l1 + (4 + y) * 128 + 8 * 4, 64);
    CHECK(same(got, want, 1024), "303 with source level 1 and destination level 2 copies the level 1 box into the level 2 rows 8..15, level 2 rows 0..7 keep their bytes");
}

/* 2D array: write four slices with different bytes, read all four, then 303 slice 2 -> slice 0 and slice 3 level 0 -> slice 1. */
static void test_slice(void) {
    setup_guest(); def_task(1); build_field_objects();
    uint8_t a[2 * PG], got[2 * PG], sl[4][1024];
    pat(a, sizeof a, 5);
    for (uint32_t s = 0; s < 4; s++) memcpy(sl[s], a + s * 0x400, 1024);
    va_write((uint64_t)VPN_A << 14, a, sizeof a); clear_b();
    cmds_t c = {0};
    for (uint32_t s = 0; s < 4; s++) c300(&c, R_A, R_ARR, s * 0x400, 64, 1024, 16, 16, 1, 0, 0, 0, (uint16_t)s, 0);
    for (uint32_t s = 0; s < 4; s++) c302(&c, R_ARR, R_B, 0, 0, 0, 16, 16, 1, (uint16_t)s, 0, s * 0x400, 64, 1024);
    uint32_t rf[6] = { R_A, 1, R_ARR, 1, R_B, 1 | 4 };
    run_eq("300 x4 slices, 302 x4 slices", rf, 3, &c, 8);
    va_read((uint64_t)VPN_B << 14, got, 4096);
    for (uint32_t s = 0; s < 4; s++) { char m[96]; snprintf(m, sizeof m, "array slice %u reads back its own bytes", s); CHECK(same(got + s * 0x400, sl[s], 1024), m); }
    clear_b(); c.n = 0;
    c303s(&c, R_ARR, R_ARR, 0, 0, 16, 16, 0, 0, 2, 0, 0, 0);    /* slice 2 -> slice 0 */
    c303s(&c, R_ARR, R_ARR, 4, 4, 8, 8, 2, 2, 3, 0, 1, 0);       /* slice 3 box -> slice 1 */
    for (uint32_t s = 0; s < 4; s++) c302(&c, R_ARR, R_B, 0, 0, 0, 16, 16, 1, (uint16_t)s, 0, s * 0x400, 64, 1024);
    uint32_t rf2[4] = { R_ARR, 0, R_B, 1 | 4 };
    run_eq("303 slice -> slice, 302 x4", rf2, 2, &c, 6);
    va_read((uint64_t)VPN_B << 14, got, 4096);
    uint8_t w1[1024]; memcpy(w1, sl[1], 1024);
    for (uint32_t y = 0; y < 8; y++) memcpy(w1 + (2 + y) * 64 + 2 * 4, sl[3] + (4 + y) * 64 + 4 * 4, 32);
    CHECK(same(got, sl[2], 1024), "303 source slice 2 -> destination slice 0: slice 0 holds the slice 2 bytes");
    CHECK(same(got + 0x400, w1, 1024), "303 source slice 3 box -> destination slice 1 at (2,2): only the box changed");
    CHECK(same(got + 0x800, sl[2], 1024) && same(got + 0xc00, sl[3], 1024), "slices 2 and 3 unchanged by the copies");
}

/* 3D texture: 300 with depth 3 at z origin 1, row pitch 80 and image pitch 1440 (18 rows: padded), then 302 with other pitches (72 / 792). An image pitch that is NOT a multiple of the row
 * pitch has no Vulkan form (bufferImageHeight counts rows): refused and counted as a pitch refusal, nothing recorded (second half). */
static void test_volume(void) {
    setup_guest(); def_task(1); build_field_objects();
    uint8_t a[2 * PG], got[2 * PG];
    pat(a, sizeof a, 9); va_write((uint64_t)VPN_A << 14, a, sizeof a); clear_b();
    cmds_t c = {0};
    c300(&c, R_A, R_VOL, 0x100, 80, 1440, 16, 10, 3, 0, 2, 1, 0, 0);          /* 16 x 10 x 3 texels at (0,2,1) */
    c302(&c, R_VOL, R_B, 0, 2, 1, 16, 10, 3, 0, 0, 0x40, 72, 792);            /* read back with row pitch 72, image pitch 792 */
    uint32_t rf[6] = { R_A, 1, R_VOL, 1, R_B, 1 | 4 };
    run_eq("300 / 302 on a 3D texture with padded pitches", rf, 3, &c, 2);
    va_read((uint64_t)VPN_B << 14, got, sizeof got);
    uint32_t bad = 0;
    for (uint32_t z = 0; z < 3; z++) for (uint32_t y = 0; y < 10; y++) bad += memcmp(got + 0x40 + z * 792 + y * 72, a + 0x100 + z * 1440 + y * 80, 64) != 0;
    CHECK(bad == 0, "3D: depth 3 from z 1, image pitch 1440 / row pitch 80 in, 792 / 72 out: every row of every depth slice equals its source row");
    uint32_t pad = 0; for (uint32_t z = 0; z < 3; z++) for (uint32_t y = 0; y < 10; y++) for (uint32_t k = 64; k < 72; k++) pad += got[0x40 + z * 792 + y * 72 + k] != 0xee;
    CHECK(pad == 0, "3D: the bytes between a row and the next row pitch are not written");
    c.n = 0; clear_b();
    c300(&c, R_A, R_VOL, 0x100, 80, 1400, 16, 10, 3, 0, 2, 1, 0, 0);          /* image pitch 1400 = 17.5 rows */
    c302(&c, R_VOL, R_B, 0, 2, 1, 16, 10, 3, 0, 0, 0x40, 72, 800);            /* 800 = 11.1 rows */
    lagfx_a64_stats_t s0 = *S();
    run(rf, 3, &c);
    CHECK(S()->blit_done == s0.blit_done && S()->blit_rejected == s0.blit_rejected + 2 && S()->blit_rej_why[6] >= s0.blit_rej_why[6] + 2, "3D: an image pitch that is not a multiple of the row pitch is refused (pitch), not mis-copied");
    va_read((uint64_t)VPN_B << 14, got, 0x200);
    uint32_t touched = 0; for (uint32_t i = 0; i < 0x200; i++) touched += got[i] != 0xee;
    CHECK(touched == 0, "3D: the refused read-back wrote nothing");
}

/* the `options` word (offset 0x54 of 300, 0x54 of 302) is not read. For a colour texture Metal requires 0, so a non-zero value cannot be valid there; recorded as: executed like options 0. */
static void test_options(void) {
    setup_guest(); def_task(1); build_field_objects();
    uint8_t a[2 * PG], got[2 * PG], want[256];
    pat(a, sizeof a, 11); va_write((uint64_t)VPN_A << 14, a, sizeof a); clear_b();
    cmds_t c = {0};
    c300o(&c, R_A, R_T, 0, 256, 0, 8, 1, 1, 0, 0, 0, 0, 0, 1);
    c302(&c, R_T, R_B, 0, 0, 0, 8, 1, 1, 0, 0, 0, 256, 0);
    uint32_t rf[6] = { R_A, 1, R_T, 1, R_B, 1 | 4 };
    run_eq("300 with options word 1 on a colour texture", rf, 3, &c, 2);
    va_read((uint64_t)VPN_B << 14, got, 256); memcpy(want, a, 32);
    CHECK(same(got, want, 32), "options word does not change a colour copy");
}

int main(void) {
    setenv("LAGFX_VK_VALIDATION", "1", 1);
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    g_mem = calloc(1, MEM_SIZE);
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 2;
    lagfx_device_ext_t dext = LAGFX_DEVICE_EXT_INIT; dext.protocol_mode = LAGFX_PROTO_ARM64_VMAPPLE; dext.ring_page_shift = 14;
    char *err = NULL;
    g_dev = lagfx_device_new_v2(&dd, &dext, &err);
    if (!g_dev || !g_dev->vk || !g_dev->vk->initialized) { printf("SKIP: no Vulkan device (%s)\n", err ? err : "?"); return 77; }
    g_p = g_dev->protocol_state;
    setup_guest(); def_task(1); test_level();
    test_slice();
    test_volume();
    test_options();
    CHECK(lagfx_vk_validation_msg_count == 0, "no validation-layer messages");
    lagfx_device_free(g_dev);
    free(g_mem);
    printf(g_fail ? "FAILED (%d)\n" : "ALL PASS\n", g_fail);
    return g_fail != 0;
}
