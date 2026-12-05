/* Regression for f99f0aa: when the PSO resolver fails (tag 116 asked for a ref, r->pipe stays NULL) the per-draw diagnostics must still name the REQUESTED ref (pso=3), not pso=0;
 * a resolvable PSO still reports its ref plus the vs/fs hashes. Harness: arm64-exec-run-unit.c (lavapipe). SPDX-License-Identifier: MIT */
#include <unistd.h>
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

static long lines_with(const char *path, const char *a, const char *b) {
    FILE *f = fopen(path, "r"); if (!f) return -1;
    char l[2048]; long n = 0;
    while (fgets(l, sizeof l, f)) if (strstr(l, "g7-draw") && strstr(l, a) && (!b || strstr(l, b))) n++;
    fclose(f); return n;
}

int main(void) {
    char path[] = "/tmp/lagfx-pso-ref-XXXXXX";
    int fd = mkstemp(path); assert(fd >= 0); close(fd);
    setenv("LAGFX_LOG_FILE", path, 1); setenv("LAGFX_LOG_LEVEL", "info", 1); unsetenv("G7_DRAW_DIAG");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
#ifdef LAGFX_HAVE_VULKAN
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    static const double g[4] = { 0, 1, 0, 1 };
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    /* (1) unresolvable: no resolver installed, tag 116 asks for REF_PIPE (3) -> diagnostics must say pso=3 reason no_pipeline (none_set: the resolver never produced a pipeline), never pso=0 */
    {
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        def_task(p, 1); build_objects();
        cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
        exec(p, 1, cb_finish(), true);
        assert(p->diag2.exec.run.pipeline_unresolved >= 1 && p->diag2.exec.run.draws == 0);
        assert(lagfx_draw_diag_flush(p, true) > 0);
        assert(lines_with(path, "pso=3 ", "reason=no_pipeline") >= 1);        /* the requested ref survived the failed resolution */
        assert(lines_with(path, "pso=0 ", "reason=no_pipeline") == 0);        /* pre-fix this was pso=0 (r->pipe NULL -> ev.pso 0) */
        assert(lines_with(path, "pso=3 ", "reason=no_pipeline(unresolved)") >= 1);   /* tag 116 named a pipeline the resolver could not make: "unresolved", not "none_set" (that is a draw with no tag 116 at all) */
        assert(lines_with(path, "pso=3 ", "reason=no_pipeline(none_set)") == 0);
        lagfx_a64_exec_free(p); unmk(p);
    }
    /* (2) resolvable: a normal draw still reports its ref (the harness resolver has no source hashes, so vs/fs are 0 here) */
    {
        lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
        def_task(p, 1); build_objects();
        lagfx_a64_exec_set_pipeline_resolver(p, resolver, NULL);
        cb_reset(); cb_pass(REF_TEX, 2, g); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3);
        exec(p, 1, cb_finish(), true);
        assert(p->diag2.exec.run.draws == 1);
        lagfx_draw_diag_flush(p, true);
        assert(lines_with(path, "pso=3 ", "reason=ok") >= 1 );
        lagfx_a64_exec_free(p); unmk(p);
    }
    puts("PASS: failed PSO resolution keeps the requested ref in the draw diagnostics (pso=3, not pso=0); resolved PSOs unchanged");
    return 0;
#else
    puts("SKIP: built without Vulkan"); return 77;
#endif
}
