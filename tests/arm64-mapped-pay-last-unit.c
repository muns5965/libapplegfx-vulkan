/* ARM64 mapped display surfaces, LAGFX_ARM64_MAPPED_WRITEBACK=swap: an owed frame (the GPU rendered into the surface with flag 2, the guest was not told) must reach the guest pages when the
 * LAST object over the surface is released (ms_pay_last, commit 1d9888a), and only then. Extends case 3d2 of arm64-mapped-unit.c (one object, task dropped):
 *   (a) a surface referenced by TWO objects (two refs naming one mapping id share one image): releasing the first must not pay (the second still shows the surface), releasing the last pays
 *       exactly once, whichever order the refs are released in, and when the whole task is dropped;
 *   (b) a task root change (0x38 on a live task) between the GPU render and the release: removed (0x25) or dropped with the task before any exec, the frame is paid once; when the next exec
 *       rebuilds the object under the new root, the frame is not lost (the rebuilt object shows it, the next display command writes it).
 * Expected pixels are the clear colour the test rendered, known from the test itself. Harness: arm64-mapped-unit.c (lavapipe + validation). SPDX-License-Identifier: MIT */
#define main mapped_unit_main
#include "arm64-mapped-unit.c"
#undef main

#define PFN_ROOT_B 19u
#define PFN_TOP_B  20u
#define PFN_LEAF_B 21u

static int g_fail;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, m); g_fail++; } } while (0)

static lagfx_protocol_t *start(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    setenv("LAGFX_ARM64_MAPPED_WRITEBACK", "swap", 1);
    lagfx_protocol_t *p = mk();
    def_task(p, 1);
    build_objects(); surf_lists();
    /* a second address space whose page tables map the same data pages: a root change leaves every object table / payload / command buffer readable, only the root differs */
    put32((uint64_t)PFN_ROOT_B << 14, PFN_TOP_B); put32(((uint64_t)PFN_ROOT_B << 14) + 4, 2);
    put32((uint64_t)PFN_TOP_B << 14, PFN_LEAF_B);
    for (uint32_t v = 0; v < NVPN; v++) put32(((uint64_t)PFN_LEAF_B << 14) + 4u * v, DATA_PFN0 + v);
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    return p;
}
static void stop(lagfx_protocol_t *p) {
    lagfx_arm64_cq_shutdown(p, 0);
    lagfx_a64_exec_free(p);
    free(p);
    unsetenv("LAGFX_ARM64_MAPPED_WRITEBACK");
}
static void root_change(lagfx_protocol_t *p, uint32_t stamp) {
    uint32_t w[4] = { 1u << 1, 0, 0, PFN_ROOT_B }; submit(p, 0x38, stamp, w, 4);
    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, 1);
    assert(t && t->root_page_pfn == PFN_ROOT_B);
}
static bool surf_is(uint32_t colour) { return *surf_px(32, 40) == colour && *surf_px(0, 0) == colour && *surf_px(63, 79) == colour && *surf_px(5, 70) == colour; }
static bool surf_untouched(void) { return surf_is(0xabababab); }

/* one render into REF_M1 (flag 2 only): owed, nothing written */
static void render_owed(lagfx_protocol_t *p, uint32_t stamp, const double colour[4]) {
    const uint32_t res[1][2] = { { REF_M1, 2 } };
    surf_fill(SENT);
    uint64_t wbx = CNT(p).mapped_written_back;
    run_exec(p, stamp, REF_M1, 2, colour, false, res, 1, true);
    assert(CNT(p).mapped_written_back == wbx && surf_untouched());
    assert(lagfx_a64_res_owed_or_parked(p));
}
/* the second ref over the same surface, created without rendering (resource flags only) */
static void add_second_ref(lagfx_protocol_t *p, uint32_t stamp) {
    const uint32_t res[1][2] = { { REF_M2, 0 } };
    run_exec(p, stamp, 0, 0, NULL, false, res, 1, false);
    lagfx_a64_obj_t *a = lagfx_a64_res_lookup(p, 1, REF_M1), *b = lagfx_a64_res_lookup(p, 1, REF_M2);
    assert(a && b && a != b && a->ms && a->ms == b->ms);   /* one surface, two objects */
}

/* (a) two objects over one surface */
static void test_two_objects(void) {
    static const double green[4] = { 0, 1, 0, 1 };
    int f0 = g_fail;
    for (int order = 0; order < 3; order++) {   /* 0: release REF_M1 then REF_M2 (0x25 each); 1: REF_M2 then REF_M1; 2: drop the whole task */
        lagfx_protocol_t *p = start();
        render_owed(p, 1, green);
        add_second_ref(p, 2);
        uint64_t wbx = CNT(p).mapped_written_back;
        if (order < 2) {
            uint32_t first = order == 0 ? REF_M1 : REF_M2, last = order == 0 ? REF_M2 : REF_M1;
            lagfx_a64_res_forget(p, 1, first); lagfx_a64_res_test_flush(p);
            CHECK(surf_untouched() && CNT(p).mapped_written_back == wbx, "releasing the first of two objects does not pay: the surface is still referenced");
            CHECK(lagfx_a64_res_lookup(p, 1, last) != NULL && lagfx_a64_res_owed_or_parked(p), "the second object lives and the frame is still owed");
            lagfx_a64_res_forget(p, 1, last); lagfx_a64_res_test_flush(p);
        } else {
            lagfx_a64_res_drop_task(p, 1); lagfx_a64_res_test_flush(p);
        }
        CHECK(surf_is(GREEN), "releasing the last object paid: the guest pages hold the rendered frame");
        CHECK(CNT(p).mapped_written_back == wbx + 1, "the frame was written exactly once");
        CHECK(lagfx_a64_res_display_note(p, MAP_OK) == 0, "no surface registry entry left");
        surf_fill(SENT);
        CHECK(lagfx_a64_res_display_swap(p) == 0 && surf_untouched() && !lagfx_a64_res_owed_or_parked(p), "nothing owed afterwards: a display command writes nothing more");
        stop(p);
    }
    if (g_fail == f0) puts("PASS: =swap, a surface referenced by two objects: releasing the first does not pay, releasing the last pays once (either order, and task drop)");
}

/* (b) a task root change between the GPU render and the release */
static void test_root_change(void) {
    static const double green[4] = { 0, 1, 0, 1 }, blue[4] = { 0, 0, 1, 1 };
    int f0 = g_fail;
    for (int how = 0; how < 3; how++) {   /* 0: the next exec rebuilds the object under the new root; 1: 0x25 removes it; 2: the task is dropped */
        lagfx_protocol_t *p = start();
        render_owed(p, 1, green);
        uint64_t wbx = CNT(p).mapped_written_back, up = CNT(p).mapped_uploaded;
        root_change(p, 0x85);
        if (how == 0) {
            const uint32_t res[1][2] = { { REF_M1, 0 } };
            run_exec(p, 2, REF_M1, 1, blue, false, res, 1, true);   /* Load pass (no draw): shows what the rebuilt object holds */
            CHECK(p->diag2.exec.run.submit_failed == 0, "the exec after the root change ran");
            /* The retire runs inside the exec (the manager is busy), so the old object is parked and the rebuilt one adopts the surface that is still registered: the image keeps the GPU's frame
             * and the surface stays owed. Either way the frame must not be lost: the rebuilt object shows it, and it reaches the guest pages by the next display command at the latest. */
            fprintf(stderr, "INFO rebuild: written_back +%llu uploaded +%llu created +%llu pages_green=%d\n", (unsigned long long)(CNT(p).mapped_written_back - wbx), (unsigned long long)(CNT(p).mapped_uploaded - up), (unsigned long long)CNT(p).mapped_created, (int)surf_is(GREEN));
            uint8_t *img = malloc(SW * SH * 4u); uint32_t w, h;
            CHECK(lagfx_a64_res_readback(p, 1, REF_M1, img, SW * SH * 4u, &w, &h), "readback of the rebuilt object");
            uint32_t c0, c1; memcpy(&c0, img + (40u * SW + 32u) * 4u, 4); memcpy(&c1, img + (79u * SW + 63u) * 4u, 4);
            CHECK(c0 == GREEN && c1 == GREEN, "the rebuilt object holds the GPU's frame (not the old pages, not an empty image)");
            free(img);
            lagfx_a64_res_display_swap(p);
            CHECK(surf_is(GREEN), "after the next display command the guest pages hold the frame");
            CHECK(CNT(p).mapped_written_back == wbx + 1, "the frame was written exactly once");
            surf_fill(SENT);
            CHECK(lagfx_a64_res_display_swap(p) == 0 && surf_untouched(), "nothing owed afterwards");
        } else {
            if (how == 1) lagfx_a64_res_forget(p, 1, REF_M1); else lagfx_a64_res_drop_task(p, 1);
            lagfx_a64_res_test_flush(p);
            CHECK(surf_is(GREEN) && CNT(p).mapped_written_back == wbx + 1, "root changed, then the last object released: the frame reached the guest pages once");
            CHECK(lagfx_a64_res_display_note(p, MAP_OK) == 0, "no surface registry entry left");
        }
        stop(p);
    }
    if (g_fail == f0) puts("PASS: =swap, a task root change between the GPU render and the release: the owed frame is paid by 0x25 / task drop and kept through a rebuild");
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);   /* no idle present: a frame is paid only by a display command or a release */
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    test_two_objects();
    test_root_change();
    CHECK(lagfx_vk_validation_msg_count == 0, "no validation-layer messages");
    if (g_dev->vk->device != VK_NULL_HANDLE) {
        if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
        if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
    }
    lagfx_device_free(g_dev);
    free(g_mem);
    puts(g_fail ? "FAILED" : "ALL PASS");
    return g_fail != 0;
}
