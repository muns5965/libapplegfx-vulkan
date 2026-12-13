/* Compute op 0x20 with a single u32 (the task slot) is the task-cache drop: Apple's host (Henge pvg_metal.m: [r->tasks removeObjectForKey:@(args[0] >> 1)]) discards EVERY
 * object it built for that task, so a task the guest re-creates (0x20 -> 0x38 -> 0x44) is rebuilt from the guest's memory. lagfx kept the objects (it only cleared the legacy
 * active_objects list): objects are matched by {task, ref} and the 12-byte table entry only, so a re-created task with the same layout was handed the OLD task's objects.
 * Harness: arm64-exec-run-unit.c (lavapipe). SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
#ifdef LAGFX_HAVE_VULKAN
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    static const double g[4] = { 0, 1, 0, 1 };
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    uint32_t live = 0; uint64_t created = 0, destroyed = 0;
    lagfx_a64_exec_object_counts(p, &live, &created, &destroyed);
    assert(live > 0 && created > 0);                                     /* the exec built the task's objects */
    uint64_t created0 = created;

    { /* a 0x20 for ANOTHER task (slot 6 = task 3) leaves task 1's objects alone */
        uint32_t slot = 6;
        submit(p, 0x20, 0, &slot, 1);
        uint32_t l2; lagfx_a64_exec_object_counts(p, &l2, NULL, NULL);
        assert(l2 == live);
    }
    { /* 0x20 {task 1 << 1}: the task's objects are dropped */
        uint32_t slot = 1u << 1;
        submit(p, 0x20, 0, &slot, 1);
        uint32_t l2; lagfx_a64_exec_object_counts(p, &l2, NULL, &destroyed);
        printf("after 0x20: live %u (was %u)\n", l2, live);
        assert(l2 == 0);
    }
    { /* the same task layout again (0x38 / 0x44 re-create, same root, same table): the next exec builds its objects anew */
        cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
        exec(p, 1, cb_finish(), true);
        uint64_t c2; uint32_t l2; lagfx_a64_exec_object_counts(p, &l2, &c2, NULL);
        assert(c2 > created0 && l2 > 0);
    }
    lagfx_a64_exec_free(p); unmk(p);
    puts("PASS: compute 0x20 {task slot} drops the task's objects (other tasks untouched); a re-created task rebuilds them");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
