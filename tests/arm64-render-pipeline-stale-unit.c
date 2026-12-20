/* UT-B of docs/research/redefine-render-cache-audit.md section 5: does the RENDER pipeline object (arm64_exec_run.c pipeline_current) follow a change of what its payload POINTS AT?
 * pipeline_current compares only the hash of the serialized pipeline payload (blob_hash). The compute kernel cache already validates a dependency stamp (function ref entries, function payloads,
 * library bytes, root page, object table address; tests/arm64-compute-kcache-refreuse-unit.c). Here the pipeline payload bytes and its 12-byte table entry stay IDENTICAL while
 *   B2  the library bytes under a function object change in place (same address, same length, one bit),
 *   B3  the function ref's table entry is re-pointed to another function payload (another library),
 * and the next setRenderPipelineState (a draw through the real exec path) must resolve the pipeline anew (arm64_exec_run.c pipeline_current: dependency stamp, default on, switch
 * LAGFX_RENDER_PIPE_VERIFY_DEP=0 restores the payload-hash-only check; the row "render re-define UT-B MUTATION" runs this with the switch off and must reproduce the defect). Control B1: the
 * pipeline payload itself changes -> replaced (as before). Judged per case, besides "resolved anew": (1) the shader hashes the guest's CURRENT function objects resolve to equal the hashes of the pipeline the
 * draw selected (the last one the resolver built), (2) the centre pixel after the change equals the pixel of an INDEPENDENT reference: a fresh protocol that never saw the old objects, built with the
 * same change applied before its first draw, (3) an object that no longer resolves is refused (nothing drawn, the old pipeline is not used). Further cases: B4 function entry made unresolvable, B5 library
 * unreadable in another address space then back (A -> B -> A through the task's root), B6 the old pipeline is not destroyed while GPU work is pending. Switch independence: this program never sets or needs
 * LAGFX_RES_LOOKUP_VERIFY_ROOT.
 * The resolver is the product's (lagfx_a64_pipeline_resolve, triangle.metallib, lavapipe) wrapped in a call counter; "what is stale" is shown by asking the product resolver afterwards what the
 * guest's CURRENT objects resolve to (vs / fs bitcode hashes) and comparing with what the cached pipeline was built from.
 * Usage: arm64-render-pipeline-stale-unit. Exit 1 + "FAIL UT-B..." = a defect reproduced; exit 2 = a control failed (the test itself is broken). Host test on lavapipe; not device-verified. SPDX-License-Identifier: MIT */
#define main pipe_harness_main
#include "arm64-pipe-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
typedef struct { unsigned calls, ok; uint64_t vs[8], fs[8], blob[8]; uint64_t last_vs, last_fs; bool last_ok; } rcount_t;
static rcount_t g_rc;
static bool counting_resolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, const uint32_t entry[3], lagfx_a64_pipeline_src_t *out) {
    bool ok = lagfx_a64_pipeline_resolve(ctx, p, task, ref, entry, out);
    if (g_rc.calls < 8) { g_rc.vs[g_rc.calls] = ok ? out->vs_hash : 0; g_rc.fs[g_rc.calls] = ok ? out->fs_hash : 0; g_rc.blob[g_rc.calls] = ok ? out->blob_hash : 0; }
    g_rc.last_ok = ok; if (ok) g_rc.last_vs = out->vs_hash, g_rc.last_fs = out->fs_hash;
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
#define GREEN_PX 0xff00ff00u
/* the centre pixel of the render target after one draw of REF_PIPE_TRI (GREEN = nothing drawn over the clear colour) */
static uint32_t centre_px(lagfx_protocol_t *p, lagfx_task_entry_t *t) {
    uint8_t img[RT_W * RT_H * 4];
    if (!lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL)) { printf("CONTROL-FAIL: readback failed\n"); g_ctl++; return 0; }
    return px(img, 8, 8);
}
/* INDEPENDENT reference: a protocol that never saw the old objects (mk wipes guest memory): objects built, the change applied BEFORE the first draw, one draw. drawn = the draw produced an exec draw. */
static uint32_t reference_px(void (*mod)(void), bool *drawn) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = new_task(&t);
    if (mod) mod();
    tri_exec(p, REF_PIPE_TRI, 3, 3, false);
    uint32_t v = centre_px(p, t);
    if (drawn) *drawn = PIPE(p).pipes_built != 0;
    lagfx_a64_exec_free(p); pfree(p);
    return v;
}
static size_t g_flip_off;
static void mod_flip(void) { g_mem[((uint64_t)(DATA_PFN0 + VPN_LIB_TRI) << 14) + g_flip_off] ^= 0x01; }   /* the library bytes change in place */
static void mod_repoint(void) { put_function(REF_FN_FRAG, 0x460, VPN_LIB_FRAG, g_flib, g_flib_n); entry(REF_FN_TRI_B, LAGFX_A64_OBJ_FUNCTION, 20, VA_PAY + 0x460); }   /* function ref entry -> another library */
static void mod_zero_fn(void) { entry(REF_FN_TRI_A, 0, 0, 0); }   /* the vertex function object disappears (entry type 0) */

/* found = the first library byte whose flip still resolves to a different bitcode hash (offset chosen on a scratch protocol) */
static bool find_flip(void) {
    lagfx_task_entry_t *t; lagfx_protocol_t *p = fresh(&t); uint64_t vs = 0, fs = 0; bool found = false;
    uint8_t *lib = g_mem + ((uint64_t)(DATA_PFN0 + VPN_LIB_TRI) << 14);
    for (size_t off = 0x80; off < g_tri_n; off += 5) {
        lib[off] ^= 0x01;
        if (resolve_now(p, t, &vs, &fs) && (vs != g_rc.vs[0] || fs != g_rc.fs[0])) { found = true; g_flip_off = off; break; }
        lib[off] ^= 0x01;
    }
    lagfx_a64_exec_free(p); pfree(p);
    return found;
}

/* One case: protocol with the old objects drawn once (pixel p0), the change `mod` applied, the next draw judged. ref_px = the independent reference pixel for the changed objects. */
static void judge(const char *tag, lagfx_protocol_t *p, lagfx_task_entry_t *t, const char *what, uint32_t p0, uint32_t ref_px) {
    const unsigned c0 = g_rc.calls; const uint64_t r0 = PIPE(p).pipe_replaced, b0 = PIPE(p).pipes_built, d0 = PIPE(p).pipe_dep_replaced + PIPE(p).pipe_dep_unverifiable;
    uint64_t nvs = 0, nfs = 0; const bool now_ok = resolve_now(p, t, &nvs, &nfs);
    tri_exec(p, REF_PIPE_TRI, 3, 3, false);   /* the guest's next draw: setRenderPipelineState(REF_PIPE_TRI) */
    const uint32_t v = centre_px(p, t);
    const bool stale = g_rc.calls == c0 && PIPE(p).pipe_replaced == r0 && PIPE(p).pipes_built == b0;
    const bool hash_ok = !now_ok || (g_rc.last_ok && g_rc.last_vs == nvs && g_rc.last_fs == nfs);   /* the selected pipeline is the one built from the guest's current function objects */
    const bool pix_ok = v == ref_px;
    const bool refused_ok = now_ok || (v == GREEN_PX && v != p0);                                   /* an unresolvable object: nothing drawn, the old triangle is gone */
    if (!stale && hash_ok && pix_ok && refused_ok) {
        printf("PASS UT-B %s: %s -> the pipeline was resolved anew (resolver calls +%u, pipe_replaced +%llu, pipes_built +%llu, dep replaced/unverifiable +%llu); selected shaders vs %016llx fs %016llx %s the current objects'; centre pixel %08x == independent reference %08x (before the change %08x)\n",
               tag, what, g_rc.calls - c0, U(PIPE(p).pipe_replaced - r0), U(PIPE(p).pipes_built - b0), U(PIPE(p).pipe_dep_replaced + PIPE(p).pipe_dep_unverifiable - d0), U(g_rc.last_vs), U(g_rc.last_fs), now_ok ? "==" : "(object unresolvable, refused; vs/fs of the last build)", v, ref_px, p0);
        return;
    }
    g_def++;
    printf("FAIL UT-B %s: %s, the pipeline payload and its table entry are unchanged -> %s (resolver calls +%u, pipe_replaced +%llu, pipes_built +%llu); it was built from vs_hash %016llx fs_hash %016llx, "
           "the guest's current function objects resolve to %s (vs_hash %016llx fs_hash %016llx)%s; centre pixel %08x vs independent reference %08x (before the change %08x)\n", tag, what,
           stale ? "pipeline_current kept the OLD render pipeline" : "re-resolved but the judged output differs", g_rc.calls - c0, U(PIPE(p).pipe_replaced - r0), U(PIPE(p).pipes_built - b0), U(g_rc.vs[0]), U(g_rc.fs[0]), now_ok ? "ok" : "NOTHING (unresolvable)", U(nvs), U(nfs),
           now_ok ? (nvs != g_rc.vs[0] || nfs != g_rc.fs[0] ? " = a DIFFERENT shader than the one drawn" : " (same shaders: only the resolver INPUT differs)") : " = the draw would be refused, the old shader is still drawn", v, ref_px, p0);
}
/* a case runner: scratch reference first (it wipes guest memory), then the case protocol */
static void run_case(const char *tag, void (*mod)(void), const char *what, bool want_changed_pixel) {
    bool dr = false; const uint32_t ref = reference_px(mod, &dr), base = reference_px(NULL, NULL);
    CONTROL(!want_changed_pixel || ref != base, "%s: the change does not alter the independent reference pixel (%08x == %08x): the case cannot tell a stale pipeline from a fresh one", tag, ref, base);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = fresh(&t);
    const uint32_t p0 = centre_px(p, t);
    CONTROL(p0 == base, "%s: the first draw (%08x) differs from the independent reference of the unchanged objects (%08x)", tag, p0, base);
    mod();
    judge(tag, p, t, what, p0, ref);
    lagfx_a64_exec_free(p); pfree(p);
}

/* B5: a second address space (root B) in which the triangle library page reads as zeros (not a library): A -> B -> A through the task's root, as 0x38 does. */
#define ROOT_B 24u
#define TOP_B  25u
#define LEAF_B 26u
#define ZERO_PFN 27u
static void make_space_b(void) {
    put32((uint64_t)ROOT_B << 14, TOP_B); put32(((uint64_t)ROOT_B << 14) + 4, 2); put32((uint64_t)TOP_B << 14, LEAF_B);
    for (uint32_t v = 0; v < NVPN; v++) put32(((uint64_t)LEAF_B << 14) + 4u * v, v == VPN_LIB_TRI ? ZERO_PFN : DATA_PFN0 + v);
    memset(g_mem + ((uint64_t)ZERO_PFN << 14), 0, 0x4000);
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
    CONTROL(g_rc.calls == 1 && PIPE(p).pipe_replaced == 0 && PIPE(p).pipes_built == 1 && PIPE(p).pipe_dep_replaced == 0 && PIPE(p).pipe_dep_unverifiable == 0, "B0: an unchanged pipeline was re-resolved (calls %u replaced %llu built %llu dep %llu/%llu)", g_rc.calls, U(PIPE(p).pipe_replaced), U(PIPE(p).pipes_built), U(PIPE(p).pipe_dep_replaced), U(PIPE(p).pipe_dep_unverifiable));
    /* B1 control: the pipeline payload changes -> replaced */
    { uint32_t tri[2] = { REF_FN_TRI_A, REF_FN_TRI_B }; put_pipeline(REF_PIPE_TRI, 0x500, tri, 2, 77); tri_exec(p, REF_PIPE_TRI, 3, 3, false);
      CONTROL(g_rc.calls == 2 && PIPE(p).pipe_replaced == 1 && PIPE(p).pipes_built == 2, "B1: a changed pipeline payload was not replaced (calls %u replaced %llu built %llu)", g_rc.calls, U(PIPE(p).pipe_replaced), U(PIPE(p).pipes_built)); }
    lagfx_a64_exec_free(p); pfree(p);
    /* B2: library bytes change in place (same address and length, ONE bit) */
    if (find_flip()) { char w[160]; snprintf(w, sizeof w, "library byte at +0x%zx flipped in place (same address, same length)", g_flip_off); run_case("B2", mod_flip, w, false); }
    else CONTROL(0, "B2: no single-bit flip of the library resolves to a different shader (cannot build the case)");
    /* B3: the function ref's TABLE ENTRY (12 bytes) is re-pointed to another function payload: fragment function B now names the synthetic texture_copy library */
    run_case("B3", mod_repoint, "function ref entry of REF_FN_TRI_B re-pointed from the triangle library to the texture_copy library", false);
    /* B4: the vertex function object disappears: the pipeline cannot be resolved any more, the draw must be refused (nothing drawn); the old triangle must not appear */
    run_case("B4", mod_zero_fn, "function object of REF_FN_TRI_A removed (entry type 0)", true);
    /* B5: A -> B -> A through the task's root (0x38 sets only root_page_pfn); in B the library page is zeros */
    {
        lagfx_task_entry_t *t5; lagfx_protocol_t *p5 = fresh(&t5);
        make_space_b();
        const uint32_t pa = centre_px(p5, t5), root_a = t5->root_page_pfn;
        CONTROL(pa != GREEN_PX, "B5: the triangle was not drawn in space A (%08x)", pa);
        t5->root_page_pfn = ROOT_B;
        const unsigned c0 = g_rc.calls; tri_exec(p5, REF_PIPE_TRI, 3, 3, false);
        const uint32_t pb = centre_px(p5, t5);
        const bool b_ok = g_rc.calls == c0 + 1u && !g_rc.last_ok && pb == GREEN_PX;
        printf("%s UT-B B5 space B (library page reads as zeros): resolver calls +%u (last ok %d), centre pixel %08x (nothing drawn expected %08x; space A drew %08x)\n", b_ok ? "PASS" : "FAIL", g_rc.calls - c0, g_rc.last_ok, pb, GREEN_PX, pa);
        if (!b_ok) g_def++;
        t5->root_page_pfn = root_a;
        const unsigned c1 = g_rc.calls; tri_exec(p5, REF_PIPE_TRI, 3, 3, false);
        const uint32_t pa2 = centre_px(p5, t5);
        uint64_t nvs = 0, nfs = 0; const bool nok = resolve_now(p5, t5, &nvs, &nfs);
        const bool a_ok = g_rc.calls > c1 && g_rc.last_ok && nok && g_rc.last_vs == nvs && g_rc.last_fs == nfs && pa2 == pa;
        printf("%s UT-B B5 back in space A: resolver calls +%u (last ok %d), selected shaders equal the current objects' %d, centre pixel %08x == first A draw %08x\n", a_ok ? "PASS" : "FAIL", g_rc.calls - c1, g_rc.last_ok, nok && g_rc.last_vs == nvs && g_rc.last_fs == nfs, pa2, pa);
        if (!a_ok) g_def++;
        lagfx_a64_exec_free(p5); pfree(p5);
    }
    /* B6: GPU work still pending (fence wait reports a timeout): the guest changes the library; nothing of the old pipeline is destroyed until the work finished, then the pipeline is replaced */
    if (g_flip_off) {
        lagfx_task_entry_t *t6; lagfx_protocol_t *p6 = fresh(&t6);
        uint32_t live; uint64_t cr, de0, de1;
        /* the injected timeout stays in force until the "while pending" observation is done: the fake GPU work must not be allowed to finish for real in between (lavapipe is fast, a real completion made this check race) */
        lagfx_vk_test_inject_fence_result(VK_TIMEOUT);
        tri_exec(p6, REF_PIPE_TRI, 3, 3, false);
        CONTROL(RUNC(p6).submit_pending == 1, "B6: the first exec is not pending (submit_pending %llu)", U(RUNC(p6).submit_pending));
        lagfx_a64_exec_object_counts(p6, &live, &cr, &de0);
        mod_flip();
        tri_exec(p6, REF_PIPE_TRI, 3, 3, false);   /* begin is refused while the previous exec is pending: pipeline_current is not reached */
        lagfx_a64_exec_object_counts(p6, &live, &cr, &de1);
        lagfx_vk_test_inject_fence_result(0x7fffffff);
        const bool early = de1 != de0 || PIPE(p6).pipe_dep_replaced != 0;
        struct timespec ts = { 0, 2 * 1000000 };
        for (int i = 0; i < 2000 && lagfx_a64_exec_poll(p6); i++) nanosleep(&ts, NULL);
        const unsigned c0 = g_rc.calls; tri_exec(p6, REF_PIPE_TRI, 3, 3, false);
        const bool late = g_rc.calls == c0 + 1u && PIPE(p6).pipe_dep_replaced == 1 && lagfx_a64_exec_deferred_count(p6) == 0;
        printf("%s UT-B B6 pending GPU work: old pipeline objects destroyed %llu -> %llu while pending (want unchanged), dep replaced %llu while pending (want 0), after completion resolver calls +%u dep replaced %llu deferred %u\n",
               !early && late ? "PASS" : "FAIL", U(de0), U(de1), U(early ? PIPE(p6).pipe_dep_replaced : 0), g_rc.calls - c0, U(PIPE(p6).pipe_dep_replaced), lagfx_a64_exec_deferred_count(p6));
        if (early || !late) g_def++;
        lagfx_a64_exec_free(p6); pfree(p6);
    }
    if (g_ctl) return 2;
    printf("UT-B: %s\n", g_def ? "stale render pipeline REPRODUCED" : "not reproduced");
    lagfx_device_free(g_dev); free(g_mem);
    return g_def ? 1 : 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
