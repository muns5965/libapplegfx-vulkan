/*
 * Post-REDEFINE observation on the REAL executor (harness: arm64-exec-run-unit.c, lavapipe): the census reads the live mirror / render objects of a task, the 0x20 drop-task-cache line
 * splits what the drop released by class, 0x25 remove-object counts requests apart from the ref found in the legacy active set and from the mirror objects really released, the
 * REDEFINE arms the command record through the real drain, and the whole thing leaves the executor's own numbers unchanged (ON vs both switches OFF).
 * SPDX-License-Identifier: MIT
 */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main
#include "protocol/redef_obs.h"
#include "dispatchers/channel_0_dispatcher.h"

static char g_l[400][3000];
static int g_n;
static void sink(const char *l) { if (g_n < 400) snprintf(g_l[g_n++], sizeof g_l[0], "%s", l); }
static int find(const char *needle) { for (int i = 0; i < g_n; i++) if (strstr(g_l[i], needle)) return i; return -1; }
static int count(const char *needle) { int c = 0; for (int i = 0; i < g_n; i++) c += strstr(g_l[i], needle) != NULL; return c; }

typedef struct { uint32_t live; uint64_t created, destroyed; lagfx_a64_task_census_t c; uint32_t pending; } snap_t;

static void scenario(bool on, snap_t *out, bool check) {
    static const double g[4] = { 0, 1, 0, 1 };
    if (on) { unsetenv("LAGFX_CMD_FULL_AFTER_REDEFINE"); unsetenv("LAGFX_TASK_CENSUS"); } else { setenv("LAGFX_CMD_FULL_AFTER_REDEFINE", "0", 1); setenv("LAGFX_TASK_CENSUS", "0", 1); }
    lagfx_robs_reset(); lagfx_robs_set_sink(sink); g_n = 0;
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1); build_objects();
    lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
    cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
    exec(p, 1, cb_finish(), true);
    lagfx_a64_task_census_t c1; assert(lagfx_a64_exec_task_census(p, 1, &c1));
    lagfx_a64_task_census_t c9; assert(lagfx_a64_exec_task_census(p, 9, &c9) && !c9.mirror && !c9.render && !c9.compute);   /* another task: nothing */
    if (check && on) {
        assert(c1.mirror >= 2 && c1.render >= 1);   /* the render target, the vertex buffer; the pipeline */
        assert(lagfx_robs_counter(1, LAGFX_ROBS_MIRROR_CREATED) == c1.mirror && lagfx_robs_counter(1, LAGFX_ROBS_RENDER_CREATED) == c1.render);
        assert(count("g7-cmdfull") == 0);   /* no REDEFINE yet: the exec's own commands are not in the full record */
    }
    /* the REDEFINE through the real handler: same task, other root */
    uint32_t w4[4] = { 1u << 1, 0, 0, ROOT_PFN };
    lagfx_cmd_header_t h; memset(&h, 0, sizeof h); h.opcode = 0x38; h.payload = (const uint8_t *)w4; h.payload_size = 16;
    submit(p, 0x38, 0, w4, 4);   /* through the drain: diag_cmd records it, the handler redefines */
    if (check && on) {
        assert(count("g7-cmdfull-start:") == 1 && count("g7-task-census: when=redefine") == 1);
        int s = find("g7-cmdfull-start:"); assert(strstr(g_l[s + 1], "g7-cmdfull: #") && strstr(g_l[s + 1], "define[slot=2 task=1 root_pfn=0x"));   /* the REDEFINE's own command is the first line */
        char *l = g_l[find("g7-task-census: when=redefine")];
        char exp[200]; snprintf(exp, sizeof exp, "live_mirror=%u live_render=%u", c1.mirror, c1.render);
        assert(strstr(l, "task=1[entry=1") && strstr(l, exp) && strstr(l, "locked=1"));   /* the objects built under the OLD root are still held at that instant */
    }
    /* 0x25 remove-object of the vertex buffer (ref REF_VB): one request, the ref is not in the legacy active set, one mirror object really released */
    { uint32_t r[2] = { 1, REF_VB }; submit(p, 0x25, 0, r, 2); }
    if (check && on) {
        assert(lagfx_robs_counter(1, LAGFX_ROBS_REQ_REMOVE_0X25) == 1 && lagfx_robs_counter(1, LAGFX_ROBS_REQ_REMOVE_ACTIVE_HIT) == 0 && lagfx_robs_counter(1, LAGFX_ROBS_MIRROR_FORGOT_0X25) == 1);
        assert(find("remove_object[task=1 ref=0x2]") >= 0);
    }
    /* the next command ends the train: a summary that says "requests=1 ref_in_active_set=0 released=1" (the old line would read live=1 removed=0) */
    { uint32_t slot = 6; submit(p, 0x20, 0, &slot, 1); }   /* 0x20 for ANOTHER task: no drop of task 1 */
    if (check && on) {
        char *l = g_l[find("g7-task-census: when=remove-train-end")];
        assert(strstr(l, "remove_0x25_requests=1 ref_in_active_set(old 'removed=1')=0 mirror_objects_released_by_0x25=1"));
        char exp[200]; snprintf(exp, sizeof exp, "live_mirror=%u", c1.mirror - 1u); assert(strstr(l, exp));
        assert(find("g7-task-drop: slot=6 task=3 entry_live=0 released_by_this_0x20[mirror=0 render=0 render_nodes_without_object=0 compute_kernels=0]") >= 0);
    }
    /* 0x20 {task 1}: the drop. Released = what left the tables in THIS call, by class */
    { uint32_t slot = 1u << 1; submit(p, 0x20, 0, &slot, 1); }
    snap_t *s = out;
    lagfx_a64_exec_object_counts(p, &s->live, &s->created, &s->destroyed);
    lagfx_a64_exec_task_census(p, 1, &s->c);
    s->pending = lagfx_a64_exec_deferred_count(p);
    if (check && on) {
        assert(s->c.mirror == 0 && s->c.render == 0 && s->c.compute == 0);
        char *l = g_l[find("g7-task-drop: slot=2 task=1 entry_live=1 ")];
        char exp[200]; snprintf(exp, sizeof exp, "released_by_this_0x20[mirror=%u render=%u ", c1.mirror - 1u, c1.render); assert(strstr(l, exp));
        snprintf(exp, sizeof exp, "live_before[mirror=%u render=%u compute=0] live_after[mirror=0 render=0 compute=0", c1.mirror - 1u, c1.render); assert(strstr(l, exp));
        assert(find("g7-task-census: when=drop-task-cache slot=2 task=1") >= 0 && lagfx_robs_counter(1, LAGFX_ROBS_REQ_DROP_0X20) == 1);
        assert(lagfx_robs_counter(1, LAGFX_ROBS_MIRROR_DROPPED_0X20) == c1.mirror - 1u && lagfx_robs_counter(1, LAGFX_ROBS_RENDER_DROPPED_0X20) == c1.render);
        /* a later exec for the REDEFINED task builds objects again: the creation counters rise */
        uint32_t m0 = lagfx_robs_counter(1, LAGFX_ROBS_MIRROR_CREATED);
        cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
        exec(p, 1, cb_finish(), true);
        assert(lagfx_robs_counter(1, LAGFX_ROBS_MIRROR_CREATED) > m0);
        lagfx_robs_final(p, 0);
        assert(count("g7-cmdring: reason=final") == 1 && count("g7-cmdfull-final:") == 1 && count("g7-task-census: when=final") == 1);
        for (int i = 0; i < g_n; i++) if (!strncmp(g_l[i], "g7-cmdfull: #", 13)) assert(strlen(g_l[i]) < 400);
    }
    if (on && getenv("ROBS_DUMP")) for (int i = 0; i < g_n; i++) fprintf(stderr, "%s\n", g_l[i]);   /* look at the real lines */
    if (!on) assert(g_n == 0);   /* both switches off: not one line, not one counter */
    lagfx_a64_exec_free(p); unmk(p);
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
#ifdef LAGFX_HAVE_VULKAN
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    snap_t on, off;
    scenario(true, &on, true);
    scenario(false, &off, true);
    /* the executor's own numbers are identical with the observation on and off */
    assert(on.live == off.live && on.created == off.created && on.destroyed == off.destroyed && on.pending == off.pending);
    assert(on.c.mirror == off.c.mirror && on.c.render == off.c.render && on.c.compute == off.c.compute);
    puts("PASS: census / drop split / remove-object train / REDEFINE arming on the real executor; ON and OFF leave the same objects");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
