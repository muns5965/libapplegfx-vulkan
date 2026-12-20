/* UT-B of docs/research/redefine-render-cache-audit.md section 5: does the RENDER pipeline object (arm64_exec_run.c pipeline_current) follow a change of what its payload POINTS AT?
 * pipeline_current compares only the hash of the serialized pipeline payload (blob_hash). The compute kernel cache already validates a dependency stamp (function ref entries, function payloads,
 * library bytes, root page, object table address; tests/arm64-compute-kcache-refreuse-unit.c). Here the pipeline payload bytes and its 12-byte table entry stay IDENTICAL while
 *   B2  the library bytes under a function object change in place (same address, same length, one bit),
 *   B3  the function ref's table entry is re-pointed to another function payload (another library),
 * and the next setRenderPipelineState (a draw through the real exec path) must resolve the pipeline anew. Control B1: the pipeline payload itself changes -> replaced (current behaviour).
 * The resolver is the product's (lagfx_a64_pipeline_resolve, triangle.metallib, lavapipe) wrapped in a call counter; "what is stale" is shown by asking the product resolver afterwards what the
 * guest's CURRENT objects resolve to (vs / fs bitcode hashes) and comparing with what the cached pipeline was built from.
 * Usage: arm64-render-pipeline-stale-unit. Exit 1 + "FAIL UT-B..." = a defect reproduced; exit 2 = a control failed (the test itself is broken). Host test on lavapipe; not device-verified. SPDX-License-Identifier: MIT */
#define main pipe_harness_main
#include "arm64-pipe-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
typedef struct { unsigned calls, ok; uint64_t vs[8], fs[8], blob[8]; } rcount_t;
static rcount_t g_rc;
static bool counting_resolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, const uint32_t entry[3], lagfx_a64_pipeline_src_t *out) {
    bool ok = lagfx_a64_pipeline_resolve(ctx, p, task, ref, entry, out);
    if (g_rc.calls < 8) { g_rc.vs[g_rc.calls] = ok ? out->vs_hash : 0; g_rc.fs[g_rc.calls] = ok ? out->fs_hash : 0; g_rc.blob[g_rc.calls] = ok ? out->blob_hash : 0; }
    g_rc.calls++; g_rc.ok += ok;
    return ok;
}
static int g_ctl, g_def;
#define CONTROL(c, ...) do { if (!(c)) { g_ctl++; printf("CONTROL-FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
#define U(x) ((unsigned long long)(x))

static lagfx_protocol_t *fresh(lagfx_task_entry_t **t) {
    lagfx_protocol_t *p = new_task(t);
    memset(&g_rc, 0, sizeof g_rc);
    lagfx_a64_exec_set_pipeline_resolver(p, counting_resolver, NULL);
    tri_exec(p, REF_PIPE_TRI, 3, 3, false);   /* resolves + builds the pipeline from the guest's objects */
    return p;
}
/* what the guest's CURRENT objects resolve to (the product resolver, bypassing the cache): ok, vs, fs */
static bool resolve_now(lagfx_protocol_t *p, lagfx_task_entry_t *t, uint64_t *vs, uint64_t *fs) {
    uint32_t e[3]; lagfx_a64_pipeline_src_t src; memset(&src, 0, sizeof src);
    if (!lagfx_a64_objects_read_entry(p, t, REF_PIPE_TRI, e)) return false;
    bool ok = lagfx_a64_pipeline_resolve(NULL, p, t, REF_PIPE_TRI, e, &src);
    if (ok) { *vs = src.vs_hash; *fs = src.fs_hash; if (src.release) src.release(src.user); }
    return ok;
}
static void judge(const char *tag, lagfx_protocol_t *p, lagfx_task_entry_t *t, const char *what) {
    const unsigned c0 = g_rc.calls; const uint64_t r0 = PIPE(p).pipe_replaced, b0 = PIPE(p).pipes_built;
    uint64_t nvs = 0, nfs = 0; const bool now_ok = resolve_now(p, t, &nvs, &nfs);
    tri_exec(p, REF_PIPE_TRI, 3, 3, false);   /* the guest's next draw: setRenderPipelineState(REF_PIPE_TRI) */
    const bool stale = g_rc.calls == c0 && PIPE(p).pipe_replaced == r0 && PIPE(p).pipes_built == b0;
    if (!stale) { printf("PASS UT-B %s: %s -> the pipeline was resolved anew (resolver calls +%u, pipe_replaced +%llu, pipes_built +%llu)\n", tag, what, g_rc.calls - c0, U(PIPE(p).pipe_replaced - r0), U(PIPE(p).pipes_built - b0)); return; }
    g_def++;
    printf("FAIL UT-B %s: %s, the pipeline payload and its table entry are unchanged -> pipeline_current kept the OLD render pipeline (resolver calls +0, pipe_replaced +0, pipes_built +0); it was built from vs_hash %016llx fs_hash %016llx, "
           "the guest's current function objects resolve to %s (vs_hash %016llx fs_hash %016llx)%s\n", tag, what, U(g_rc.vs[0]), U(g_rc.fs[0]), now_ok ? "ok" : "NOTHING (unresolvable)", U(nvs), U(nfs),
           now_ok ? (nvs != g_rc.vs[0] || nfs != g_rc.fs[0] ? " = a DIFFERENT shader than the one drawn" : " (same shaders: only the resolver INPUT differs)") : " = the draw would be refused, the old shader is still drawn");
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!load_fixtures()) { puts("SKIP: fixtures missing"); return 77; }
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p;
    /* B0 control: nothing changes -> not re-resolved */
    p = fresh(&t);
    CONTROL(g_rc.calls == 1 && g_rc.ok == 1 && PIPE(p).pipes_built == 1, "B0: first draw resolver calls %u ok %u pipes_built %llu (want 1 1 1)", g_rc.calls, g_rc.ok, U(PIPE(p).pipes_built));
    tri_exec(p, REF_PIPE_TRI, 3, 3, false);
    CONTROL(g_rc.calls == 1 && PIPE(p).pipe_replaced == 0 && PIPE(p).pipes_built == 1, "B0: an unchanged pipeline was re-resolved (calls %u replaced %llu built %llu)", g_rc.calls, U(PIPE(p).pipe_replaced), U(PIPE(p).pipes_built));
    /* B1 control: the pipeline payload changes -> replaced */
    { uint32_t tri[2] = { REF_FN_TRI_A, REF_FN_TRI_B }; put_pipeline(REF_PIPE_TRI, 0x500, tri, 2, 77); tri_exec(p, REF_PIPE_TRI, 3, 3, false);
      CONTROL(g_rc.calls == 2 && PIPE(p).pipe_replaced == 1 && PIPE(p).pipes_built == 2, "B1: a changed pipeline payload was not replaced (calls %u replaced %llu built %llu)", g_rc.calls, U(PIPE(p).pipe_replaced), U(PIPE(p).pipes_built)); }
    /* B2: library bytes change in place (same address and length, ONE bit). Offset chosen by the test: the first bit of the triangle library whose flip still resolves to a different bitcode hash. */
    p = fresh(&t);
    { const uint32_t pg = VPN_LIB_TRI; uint8_t *lib = g_mem + ((uint64_t)(DATA_PFN0 + pg) << 14); size_t off = 0; bool found = false; uint64_t vs = 0, fs = 0;
      for (off = 0x80; off < g_tri_n; off += 5) {
          lib[off] ^= 0x01;
          if (resolve_now(p, t, &vs, &fs) && (vs != g_rc.vs[0] || fs != g_rc.fs[0])) { found = true; break; }
          lib[off] ^= 0x01;
      }
      CONTROL(found, "B2: no single-bit flip of the library resolves to a different shader (cannot build the case)");
      if (found) { char w[160]; snprintf(w, sizeof w, "library byte at +0x%zx flipped in place (same address, same length)", off); judge("B2", p, t, w); } }
    /* B3: the function ref's TABLE ENTRY (12 bytes) is re-pointed to another function payload: the fragment function B now names the synthetic texture_copy library */
    p = fresh(&t);
    { put_function(REF_FN_FRAG, 0x460, VPN_LIB_FRAG, g_flib, g_flib_n);   /* a function payload for the other library (same as build_objects) */
      entry(REF_FN_TRI_B, LAGFX_A64_OBJ_FUNCTION, 20, VA_PAY + 0x460);
      judge("B3", p, t, "function ref entry of REF_FN_TRI_B re-pointed from the triangle library to the texture_copy library"); }
    if (g_ctl) return 2;
    printf("UT-B: %s\n", g_def ? "stale render pipeline REPRODUCED" : "not reproduced");
    lagfx_device_free(g_dev); free(g_mem);
    return g_def ? 1 : 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
