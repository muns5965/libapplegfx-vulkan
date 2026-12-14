/* PROTOTYPE of the "real AIR translation" comparison path for the Apple A17 Pro stage-3 fixtures (docs/air-translation-path-comparison-plan-2026-12.md).
 * The existing metal-ref-*-lavapipe.c tests drive lagfx's executor with hand-written SPIR-V stand-ins (tests/metal-ref-shaders/*.spvasm) and a test pipeline-resolver table. This test keeps the same
 * executor, the same Apple fixture cases and the same comparison code, but takes the shaders through lagfx's REAL translation path instead:
 *     AIR bitcode (in an MTLB container made like a guest metallib) -> guest memory function objects + forged PSO -> lagfx_a64_pipeline_resolve (REAL: metallib extract, lagfx_air2spv_translate_module_ex for
 *     the vertex stage, then the fragment stage with the vertex keys, binding map, descriptor layout, vertex input reflection, device-capability gate) -> executor -> read-back.
 * Three result columns are kept apart, never merged (every row shows all that ran):
 *   S  = direct SPIR-V stand-in (tests/metal-ref-shaders/col_vs/col_fs), the existing method. Not an AIR result.
 *   H  = HAND-WRITTEN AIR (tests/fixtures/metalref-air/*.ll, written for this project with llvm-as, NOT Apple compiler output) through the real translation path. Proves the harness and the translator +
 *        resolver + executor chain; says nothing about what Apple's compiler emits for s3_fill.metal.txt.
 *   HA = hand-written vertex AIR + the Apple-COMPILED fragment AIR tests/fixtures/login_colorfill_frag.air.bc (captured from a real macOS 15.7 build; same shape as s3fill_fragment: returns a constant float4
 *        buffer; compiled with fast-math ON, a different function and options than the Apple test used), through the real path. A partial real-AIR data point.
 *   R  = Apple-compiled AIR of the REAL s3_*.metal.txt (macOS CI artifact of the Henge workflow air-compile-compare.yml, `LAGFX_AIRREF_DIR=<artifact dir>`; tests/metal-ref-airref.h). NOT AVAILABLE without the artifact
 *        (no macOS toolchain here): rows are "not run" and exit stays 0. With it: inventory of every function (extract, translate, spirv-val), pixel runs of t4loadstore / t1blend / t5fbfetch through the real path,
 *        a complete per-case table (also LAGFX_AIRPATH_TABLE_FILE). LAGFX_AIRPATH_REQUIRE=1 turns KNOWN GAP rows and R pixel differences into failures.
 * Apple column A (the .bin of the iPad16,1 run) and the CPU model M are those of tests/metal-ref-common.h. Cases: the t4loadstore load=clear/load, store=store cases that draw a block with the s3fill shaders
 * (the other t4loadstore cases are controls or undefined and are not repeated here).
 * Second part (translator only, no pixels): the hand-written AIR analogue of the s3_fbf `uint4 [[color(0)]]` fetch step is translated; the known gap (SubpassData sampled type is hard-coded float32,
 * src/air2spv/translate_function.c) is detected and reported. LAGFX_AIRPATH_REQUIRE_INT_FBF=1 turns the gap into a failure (default: reported, exit 0).
 * Mutation LAGFX_TEST_MUTATION=1: the block colour is changed, every column must then differ from Apple (registered as a test that must fail).
 * Lavapipe only; no Android / Adreno run. Exit 77 without a device or without the fixture directory. SPDX-License-Identifier: MIT */
#undef NDEBUG
#define NVPN 48u
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main
#include "metal-ref-common.h"
#include "metal-ref-exec.h"
#include "metal-ref-shaders.h"
#include "air/bitcode_reader.h"
#include "air2spv/translate.h"
#include "air2spirv/metallib_extract.h"
#include <time.h>

#ifndef LAGFX_TEST_FIXTURE_DIR
#define LAGFX_TEST_FIXTURE_DIR "fixtures"
#endif

#define TT 1u
#define VBB 2u
#define FCB 3u
#define PBL 10u
#define REF_FNV 11u
#define REF_FNF 12u
#define VPN_TT 20u
#define VPN_VB 24u
#define VPN_FC 25u
#define VPN_LIB 30u

static int g_mut;

/* ---- same load/store model as metal-ref-clearls-lavapipe.c (public definitions; must reproduce the manifest hash) ---- */
static void ls_pattern(int which, uint8_t *o) {
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { uint8_t *p = o + (y * 8 + x) * 4;
        if (which == 0) { p[0] = (uint8_t)(x * 30 + 10); p[1] = (uint8_t)(y * 30 + 10); p[2] = 100; p[3] = 255; } else { p[0] = (uint8_t)(250 - x * 30); p[1] = 200; p[2] = (uint8_t)(y * 30 + 5); p[3] = 255; } }
}
static void ls_model(int load_clear, int pat, uint8_t *out) {
    uint8_t p[256]; ls_pattern(pat, p);
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { uint8_t *o = out + (y * 8 + x) * 4;
        if (x >= 2 && x < 6 && y >= 2 && y < 6) { o[0] = 0; o[1] = 255; o[2] = 0; o[3] = 255; }
        else if (load_clear) { o[0] = 255; o[1] = 0; o[2] = 255; o[3] = 255; }
        else memcpy(o, p + (y * 8 + x) * 4, 4); }
}

/* ---- files ---- */
static uint8_t *slurp_u8(const char *path, size_t *n) { size_t k = 0; char *b = mr_slurp(path, &k); if (b) *n = k; return (uint8_t *)b; }
static uint8_t *fx(const char *rel, size_t *n) { char p[700]; snprintf(p, sizeof p, "%s/%s", LAGFX_TEST_FIXTURE_DIR, rel); return slurp_u8(p, n); }

/* a minimal MTLB container (absolute OFFT) holding one vertex and one fragment function; same layout as tests/spec-rt-e2e-lavapipe.c make_metallib */
static void air_w16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void air_w32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void air_w64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static uint8_t *make_metallib(const uint8_t *vs, size_t vn, const uint8_t *fs, size_t fn, const char *vname, const char *fname, size_t *out_n) {
    const size_t hdr = 0x60, fet = hdr; uint8_t ent[2][160]; size_t el[2];
    const char *nm[2] = { vname, fname }; const size_t bl[2] = { vn, fn }; size_t total_ent = 0;
    for (int i = 0; i < 2; i++) {
        uint8_t *e = ent[i] + 4; size_t o = 0;
        memcpy(e + o, "NAME", 4); air_w16(e + o + 4, (uint16_t)(strlen(nm[i]) + 1)); memcpy(e + o + 6, nm[i], strlen(nm[i]) + 1); o += 6 + strlen(nm[i]) + 1;
        memcpy(e + o, "TYPE", 4); air_w16(e + o + 4, 1); e[o + 6] = (uint8_t)i; o += 7;   /* on-disk stage byte: 0 = vertex, 1 = fragment, 2 = kernel (metallib_extract.c) */
        memcpy(e + o, "OFFT", 4); air_w16(e + o + 4, 8); o += 6; o += 8;
        memcpy(e + o, "MDSZ", 4); air_w16(e + o + 4, 8); air_w64(e + o + 6, bl[i]); o += 14;
        memcpy(e + o, "ENDT", 4); o += 4;
        el[i] = 4 + o; air_w32(ent[i], (uint32_t)el[i]); total_ent += el[i];
    }
    const size_t bc0 = (fet + 4 + total_ent + 15u) & ~(size_t)15u, bc1 = (bc0 + vn + 15u) & ~(size_t)15u, total = bc1 + fn;
    uint8_t *b = calloc(1, total);
    memcpy(b, "MTLB", 4); air_w64(b + 0x18, fet); air_w64(b + 0x48, 0); air_w32(b + fet, 2);
    size_t pos = fet + 4; const size_t off[2] = { bc0, bc1 };
    for (int i = 0; i < 2; i++) {
        memcpy(b + pos, ent[i], el[i]);
        for (size_t k = 4; k + 14 < el[i]; k++) if (!memcmp(ent[i] + k, "OFFT", 4)) { air_w64(b + pos + k + 6, off[i]); break; }
        pos += el[i];
    }
    memcpy(b + bc0, vs, vn); memcpy(b + bc1, fs, fn);
    *out_n = total; return b;
}

/* ---- the three shader sources ---- */
typedef struct { const char *label; uint8_t *vs, *fs; size_t vn, fn; uint8_t *lib; size_t ln; bool avail; } air_tier_t;
static air_tier_t g_h, g_ha, g_r;
static void tier_make(air_tier_t *t) { t->lib = make_metallib(t->vs, t->vn, t->fs, t->fn, "s3fill_vertex", "s3fill_fragment", &t->ln); t->avail = true; }
#include "metal-ref-airref.h"   /* tier R: Apple-compiled metallibs of the macOS CI job (table, inventory, t1blend / t5fbfetch pixel runs) */

/* S: the stand-in resolver of metal-ref-clearls-lavapipe.c */
static struct { VkShaderModule vs, fs; } g_c;
static bool s_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)ref; (void)e;
    if (!g_c.vs) { g_c.vs = mr_mod(k_mr_col_vs, sizeof k_mr_col_vs); g_c.fs = mr_mod(k_mr_col_fs, sizeof k_mr_col_fs); }
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_c.vs; out->desc.fragment_shader = g_c.fs; out->desc.layout = vk->empty_layout;
    out->desc.n_vtx_inputs = 2; out->desc.vtx_in_loc[0] = 0; out->desc.vtx_in_comp[0] = 2; out->desc.vtx_in_loc[1] = 1; out->desc.vtx_in_comp[1] = 4; out->desc.vtx_stride = 24;
    mr_att_t a = MR_ATT(70); bool ok = mr_desc_from_pso(&out->desc, 1, &a, NULL); assert(ok);
    return true;
}

/* what: 1 = load clear, 2 = load load. tier NULL = S (stand-in, vertex attributes in col_vs layout); else the AIR tier through the REAL lagfx_a64_pipeline_resolve with buffer-fetch shaders like the Apple test:
 * vertex buffer 0 = float2 NDC positions (6 vertices), fragment buffer 0 = float4 colour. */
static bool run_ls(const air_tier_t *tier, int what, int pat, uint8_t *out, char *note, size_t notecap) {
    lagfx_protocol_t *p = mr_proto(tier ? lagfx_a64_pipeline_resolve : s_resolver);
    uint8_t init[256]; ls_pattern(pat, init);
    mr_put_tex(TT, VPN_TT, 70, 8, 8, 4, init);
    const float gcol = g_mut ? 0.5f : 1.0f;   /* mutation: the block colour changes */
    if (!tier) {
        const float quad[6 * 6] = { -0.5f, 0.5f, 0, gcol, 0, 1,   0.5f, 0.5f, 0, gcol, 0, 1,   -0.5f, -0.5f, 0, gcol, 0, 1,   0.5f, 0.5f, 0, gcol, 0, 1,   0.5f, -0.5f, 0, gcol, 0, 1,   -0.5f, -0.5f, 0, gcol, 0, 1 };
        mr_put_buf(VBB, VPN_VB, quad, sizeof quad); mr_put_pipe(PBL);
    } else {
        static const float quad[12] = { -0.5f, 0.5f, 0.5f, 0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f, -0.5f, -0.5f, -0.5f };   /* the same block as 2 floats per vertex */
        const float col[4] = { 0.f, gcol, 0.f, 1.f };
        mr_put_buf(VBB, VPN_VB, quad, sizeof quad); mr_put_buf(FCB, VPN_FC, col, sizeof col);
        va_write((uint64_t)VPN_LIB << 14, tier->lib, (uint32_t)tier->ln);
        uint8_t h[20] = {0}; air_w64(h, (uint64_t)VPN_LIB << 14); air_w32(h + 8, (uint32_t)tier->ln);
        va_write(VA_PAY + 0x1000, h, 20);
        entry(REF_FNV, LAGFX_A64_OBJ_FUNCTION, 20, VA_PAY + 0x1000); entry(REF_FNF, LAGFX_A64_OBJ_FUNCTION, 20, VA_PAY + 0x1000);
        uint8_t blob[512]; mr_att_t a = MR_ATT(70); uint32_t bl = mr_pso_blob(blob, 1, &a);
        air_w32(blob + 19, REF_FNV); air_w32(blob + 25, REF_FNF);   /* root entries 1 / 2 (arm64_pipeline.c lagfx_a64_pdesc_decode): vertex / fragment function object */
        va_write(VA_PAY + 0x1100, blob, bl); entry(PBL, LAGFX_A64_OBJ_SERIALIZED, bl, VA_PAY + 0x1100);
    }
    cb_reset();
    static const double clr[4] = { 1, 0, 1, 1 };
    cb_pass(TT, (uint16_t)(what == 1 ? 2 : 1), clr); cb_viewport(8, 8); cb_pipeline(PBL); cb_vbuf(VBB, 0); if (tier) cb_fbuf(FCB, 0); cb_draw(0, 6);
    const uint32_t refs[4] = { TT, VBB, tier ? FCB : PBL, PBL }, fl[4] = { 3, 1, tier ? 1u : 0u, 0 };
    mr_exec(p, 1, cb_finish(), refs, fl, tier ? 4 : 3);
    { struct timespec ts = { 0, 5 * 1000000 }; for (int i = 0; i < 4000 && lagfx_a64_exec_poll(p); i++) nanosleep(&ts, NULL); }
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    snprintf(note, notecap, "exec: passes=%llu draws=%llu submit_failed=%llu%s", (unsigned long long)R->passes, (unsigned long long)R->draws, (unsigned long long)R->submit_failed,
             tier ? "" : ", resolver: test table (stand-in SPIR-V)");
    if (tier) { size_t k = strlen(note); snprintf(note + k, notecap - k, ", resolver: REAL lagfx_a64_pipeline_resolve: resolved=%llu resolve_failed=%llu air2spv_translations=%llu", (unsigned long long)p->diag2.exec.pipe.resolved,
                                              (unsigned long long)p->diag2.exec.pipe.resolve_failed, (unsigned long long)p->diag2.exec.pipe.xlate_air2spv); }
    if (tier && !p->diag2.exec.pipe.resolved) {   /* why the real resolver refused (counters of arm64_pipeline.c) */
        __typeof__(p->diag2.exec.pipe) *Q = &p->diag2.exec.pipe; size_t k = strlen(note);
        snprintf(note + k, notecap - k, " [rf: no_blob %llu bad_tag %llu no_refs %llu no_lib %llu no_stage %llu module %llu translate %llu layout %llu multi_stream %llu vertex_res %llu bindings %llu root_stage %llu root[1..5] %llu %llu %llu %llu %llu]",
                 (unsigned long long)Q->rf_no_blob, (unsigned long long)Q->rf_bad_tag, (unsigned long long)Q->rf_no_refs, (unsigned long long)Q->rf_no_lib, (unsigned long long)Q->rf_no_stage, (unsigned long long)Q->rf_module,
                 (unsigned long long)Q->rf_translate, (unsigned long long)Q->rf_layout, (unsigned long long)Q->rf_multi_stream, (unsigned long long)Q->rf_vertex_res, (unsigned long long)Q->rf_bindings, (unsigned long long)Q->rf_root_stage,
                 (unsigned long long)Q->rf_root[1], (unsigned long long)Q->rf_root[2], (unsigned long long)Q->rf_root[3], (unsigned long long)Q->rf_root[4], (unsigned long long)Q->rf_root[5]);
    }
    bool ok = R->submit_failed == 0 && R->passes == 1 && R->draws == 1 && mr_readback(p, TT, out, 256);
    mr_done(p);
    return ok;
}

/* ---- translator-only part: the integer framebuffer-fetch gap ---- */
static bool spv_subpass_sampled_float(const uint32_t *w, size_t nw, int *found_subpass) {
    /* OpTypeImage = 25: [id, sampled type, dim, depth, arrayed, ms, sampled, format]; dim 6 = SubpassData; OpTypeFloat = 22, OpTypeInt = 21 */
    uint32_t cls[4096]; memset(cls, 0, sizeof cls); *found_subpass = 0; bool is_float = false;
    for (size_t i = 5; i < nw;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break;
        if ((op == 22u || op == 21u) && wc >= 2u && w[i + 1] < 4096u) cls[w[i + 1]] = op;
        if (op == 25u && wc >= 9u && w[i + 3] == 6u) { *found_subpass = 1; if (w[i + 2] < 4096u && cls[w[i + 2]] == 22u) is_float = true; }
        i += wc; }
    return is_float;
}
static int fbf_gap_check(void) {
    size_t vn = 0, fn = 0; uint8_t *vb = fx("metalref-air/s3f_vtx_prims.air.bc", &vn), *fb = fx("metalref-air/s3f_step.air.bc", &fn);
    if (!vb || !fb) { MR_FAIL("hand-written s3f fixtures missing under %s/metalref-air", LAGFX_TEST_FIXTURE_DIR); return 1; }
    lagfx_air_module_t *mv = NULL, *mf = NULL; uint8_t *vs = NULL, *fs = NULL; size_t vsz = 0, fsz = 0; lagfx_stage_keys_t vk;
    if (lagfx_air_module_open(vb, vn, &mv) != LAGFX_OK || lagfx_air_module_open(fb, fn, &mf) != LAGFX_OK) { MR_FAIL("s3f fixtures do not parse"); return 1; }
    if (!lagfx_air_stage_keys(mv, true, &vk)) { MR_FAIL("s3f vertex keys"); return 1; }
    if (lagfx_air2spv_translate_module_ex(mv, NULL, &vs, &vsz) != LAGFX_OK || lagfx_air2spv_translate_module_ex(mf, &vk, &fs, &fsz) != LAGFX_OK) { MR_FAIL("s3f pair does not translate at all"); return 1; }
    int sub = 0; bool flt = spv_subpass_sampled_float((const uint32_t *)(const void *)fs, fsz / 4u, &sub);
    printf("\nfbfetch translator-only check (hand-written AIR analogue of s3f_step; node shapes inferred [I]): vs %zu B, fs %zu B\n", vsz, fsz);
    printf("  [uint4 [[color(0)]] input] input attachment emitted: %s; SubpassData sampled type: %s  -> %s\n", sub ? "yes" : "NO", flt ? "float32" : "not float",
           !sub ? "input NOT recognised (harness fixture problem)" : flt ? "KNOWN GAP: an integer attachment is read through a float image (translate_function.c ~3418); spirv-val rejects the module (docs section 5)" : "gap closed");
    int rc = 0;
    tab_add("H", "xlate", "s3f_step (hand-written analogue)", !sub ? "FAIL" : flt ? "KNOWN-GAP" : "OK", "integer [[color(0)]] input: SubpassData sampled type %s", !sub ? "(input not recognised)" : flt ? "float32 (spirv-val rejects an integer attachment read through it)" : "not float");
    if (!sub) { MR_FAIL("fb-fetch input not recognised in the translated s3f_step"); rc = 1; }
    else if (flt) { const char *rq = getenv("LAGFX_AIRPATH_REQUIRE_INT_FBF"); if (rq && *rq == '1') { MR_FAIL("integer fb-fetch gap present (LAGFX_AIRPATH_REQUIRE_INT_FBF=1)"); rc = 1; } }
    lagfx_air_module_free(mf); free(fs); free(fb);
    {   /* [[primitive_id]] fragment input: the translator maps it to BuiltIn PrimitiveId (Flat, Capability Geometry; tests/air2spv-intfb-unit.c step 5), so the hand-written analogue is expected to be decorated; a missing decoration is reported as KNOWN-GAP */
        size_t pn = 0; uint8_t *pb = fx("metalref-air/s3f_step_pid.air.bc", &pn); lagfx_air_module_t *mp = NULL; uint8_t *ps = NULL; size_t psz = 0;
        if (!pb || lagfx_air_module_open(pb, pn, &mp) != LAGFX_OK || lagfx_air2spv_translate_module_ex(mp, &vk, &ps, &psz) != LAGFX_OK) { MR_FAIL("s3f_step_pid does not translate at all"); rc = 1; }
        else {
            const uint32_t *w = (const uint32_t *)(const void *)ps; int has_pid = 0;
            for (size_t i = 5; i < psz / 4u;) { uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16; if (!wc) break; if (op == 71u && wc >= 4u && w[i + 2] == 11u && w[i + 3] == 7u) has_pid = 1; i += wc; }   /* OpDecorate x BuiltIn(11) PrimitiveId(7) */
            tab_add("H", "xlate", "s3f_step_pid (hand-written analogue)", has_pid ? "OK" : "KNOWN-GAP", "[[primitive_id]] fragment input: PrimitiveId built-in %s", has_pid ? "decorated" : "NOT emitted (argument unwired, OpUndef)");
            printf("  [[primitive_id]] input: PrimitiveId built-in decorated in the translated fragment module: %s  -> %s\n", has_pid ? "yes" : "NO", has_pid ? "supported" : "KNOWN GAP: the argument is not wired (OpUndef); fbfetch-prims-primitive-id cannot come from a real AIR [[primitive_id]] yet");
            const char *rq = getenv("LAGFX_AIRPATH_REQUIRE_INT_FBF"); if (!has_pid && rq && *rq == '1') { MR_FAIL("PrimitiveId gap present (LAGFX_AIRPATH_REQUIRE_INT_FBF=1)"); rc = 1; }
        }
        if (mp) lagfx_air_module_free(mp); free(ps); free(pb);
    }
    lagfx_air_module_free(mv); free(vs); free(vb);
    return rc;
}


/* t1blend single-quad probe of the HAND-TRANSCRIBED Apple s3b_vertex (tests/fixtures/metalref-air/s3b_vertex_apple.ll: the instruction sequence of the macOS CI text AIR of s3_blend.metal.txt, including the
 * corner switch / phi / select of two integer constants) through the real translation path. Needs no artifact. Quad q (vertices 6q..6q+5) must light exactly pixel (q%16, q/16) with red = q: before the fix of
 * value_air_type_idx (module-level integer constants had no type, emit_inst_select dropped `select i1, i32 3, i32 2`, vertex ids 4 / 5 kept the switch value) quad q was drawn one row too low (dy = 1). */
static int airpath_apple_shape_probe(void) {
    size_t vn = 0, fn = 0; uint8_t *vb = fx("metalref-air/s3b_vertex_apple.air.bc", &vn), *fb = fx("metalref-air/s3b_fragment.air.bc", &fn);
    if (!vb || !fb) { MR_FAIL("s3b_vertex_apple / s3b_fragment fixtures missing under %s", LAGFX_TEST_FIXTURE_DIR); return 1; }
    lagfx_metallib_function_t vf, ff; memset(&vf, 0, sizeof vf); memset(&ff, 0, sizeof ff);
    snprintf(vf.name, sizeof vf.name, "s3b_vertex"); vf.stage = LAGFX_METALLIB_STAGE_VERTEX; vf.bitcode = vb; vf.bitcode_len = vn;
    snprintf(ff.name, sizeof ff.name, "s3b_fragment"); ff.stage = LAGFX_METALLIB_STAGE_FRAGMENT; ff.bitcode = fb; ff.bitcode_len = fn;
    static const unsigned QS[] = { 0, 5, 16, 17, 100, 255 };
    puts("\n---- single-quad probe of the Apple-shaped s3b_vertex (hand-transcribed; rgba8 16x16, blend off): quad q must light exactly pixel (q%16, q/16) with red = q ----");
    int bad = 0;
    for (size_t i = 0; i < sizeof QS / sizeof *QS; i++) {
        unsigned q = QS[i]; uint8_t got[1024]; char note[700]; memset(got, 0xee, sizeof got);
        if (!blend_probe_run(&vf, &ff, q, got, note, sizeof note)) { MR_FAIL("apple-shape probe quad %u: executor/resolver did not complete [%s]", q, note); bad++; continue; }
        int lit = 0, fx0 = -1, fy0 = -1, fr = -1;
        for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) { const uint8_t *px = got + (size_t)(y * 16 + x) * 4; if (px[3] == 0) continue; if (!lit) { fx0 = x; fy0 = y; fr = px[0]; } lit++; }
        bool ok = lit == 1 && fx0 == (int)(q % 16) && fy0 == (int)(q / 16) && fr == (int)q;
        printf("  quad %3u: %d pixel(s) lit, first at (%d,%d) red=%d (expected (%u,%u) red=%u) -> %s\n", q, lit, fx0, fy0, fr, q % 16, q / 16, q, ok ? "OK" : "WRONG");
        if (!ok) { MR_FAIL("apple-shape probe quad %u: %d lit, first (%d,%d) red=%d, expected exactly (%u,%u) red=%u (dy=%d)", q, lit, fx0, fy0, fr, q % 16, q / 16, q, fy0 - (int)(q / 16)); bad++; }
    }
    free(vb); free(fb);
    return bad;
}

int main(int argc, char **argv) {
    air_log_setup();
    int rc = mr_init(argc, argv); if (rc) return rc;
    mr_validation_allows();
    { const char *m = getenv("LAGFX_TEST_MUTATION"); g_mut = m ? atoi(m) : 0; if (g_mut) g_strict = true; }
    { const char *rq = getenv("LAGFX_AIRPATH_REQUIRE"); g_require = rq && *rq == '1'; }
    g_refdir = getenv("LAGFX_AIRREF_DIR"); if (g_refdir && !*g_refdir) g_refdir = NULL;
    g_mem = calloc(1, MEM_SIZE); g_dev = make_device(); assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); return 77; }
    printf("host Vulkan device: %s%s; tier R artifact dir: %s; LAGFX_AIRPATH_REQUIRE=%d\n", g_dev->vk->phys_props.deviceName, g_mut ? " [MUTATION]" : "", g_refdir ? g_refdir : "(LAGFX_AIRREF_DIR not set: tier R not run)", (int)g_require);

    g_h.label = "H  hand-written AIR (VS+FS)"; g_h.vs = fx("metalref-air/s3fill_vertex.air.bc", &g_h.vn); g_h.fs = fx("metalref-air/s3fill_fragment.air.bc", &g_h.fn);
    g_ha.label = "HA hand-written VS + Apple-compiled FS"; g_ha.vs = fx("metalref-air/s3fill_vertex.air.bc", &g_ha.vn); g_ha.fs = fx("login_colorfill_frag.air.bc", &g_ha.fn);
    if (!g_h.vs || !g_h.fs || !g_ha.fs) { MR_FAIL("AIR fixtures missing under %s", LAGFX_TEST_FIXTURE_DIR); return 1; }
    tier_make(&g_h); tier_make(&g_ha);

    /* tier R part 1: loader self-check on the Apple metallibs of tests/fixtures (always), inventory of the artifact (when given) */
    airref_selfcheck();
    if (g_refdir) airref_inventory(g_refdir);

    g_r.label = "R  Apple-compiled s3_fill.metallib";
    airlib_t Lfill; bool have_fill = false; const char *r_why = g_refdir ? NULL : "LAGFX_AIRREF_DIR not set (needs the macOS CI artifact)";
    if (g_refdir) { static const char *const need[2] = { "s3fill_vertex", "s3fill_fragment" }; r_why = inv_need("s3_fill", need, 2);
        if (!r_why) { have_fill = airlib_load(&Lfill, g_refdir, "s3_fill", "macos"); const lagfx_metallib_function_t *v = have_fill ? airlib_fn(&Lfill, "s3fill_vertex") : NULL, *f = have_fill ? airlib_fn(&Lfill, "s3fill_fragment") : NULL;
            if (v && f) { g_r.lib = make_metallib(v->bitcode, v->bitcode_len, f->bitcode, f->bitcode_len, "s3fill_vertex", "s3fill_fragment", &g_r.ln); g_r.avail = true; } else r_why = "s3fill_vertex / s3fill_fragment not found in s3_fill.macos.metallib"; } }
    bool r_gap = r_why && g_refdir && !strstr(r_why, "not in the artifact");

    mr_stats_t ss = { .name = "t4loadstore S  stand-in" }, sh = { .name = "t4loadstore H  hand AIR" }, sa = { .name = "t4loadstore HA hand VS+Apple FS" }, sr = { .name = "t4loadstore R  Apple AIR" };
    static const struct { const char *load; int what; } LM[2] = { { "clear", 1 }, { "load", 2 } };
    for (int pat = 0; pat < 2; pat++) for (int l = 0; l < 2; l++) {
        char id[96], note[700]; uint8_t mdl[256], got[256];
        snprintf(id, sizeof id, "loadstore-p%d-load-%s-store-store", pat, LM[l].load); ls_model(LM[l].what == 1, pat, mdl);
        printf("-- %s\n", id);
        memset(got, 0xee, sizeof got); if (!run_ls(NULL, LM[l].what, pat, got, note, sizeof note)) MR_FAIL("%s S: executor run failed (%s)", id, note); else { printf("  S  stand-in SPIR-V     [%s]\n", note); tab_case("S", &ss, "t4loadstore", id, mdl, got, 256, note); }
        memset(got, 0xee, sizeof got); if (!run_ls(&g_h, LM[l].what, pat, got, note, sizeof note)) MR_FAIL("%s H: executor run failed (%s)", id, note); else { printf("  H  hand-written AIR    [%s]\n", note); tab_case("H", &sh, "t4loadstore", id, mdl, got, 256, note); }
        memset(got, 0xee, sizeof got); if (!run_ls(&g_ha, LM[l].what, pat, got, note, sizeof note)) MR_FAIL("%s HA: executor run failed (%s)", id, note); else { printf("  HA hand VS + Apple FS  [%s]\n", note); tab_case("HA", &sa, "t4loadstore", id, mdl, got, 256, note); }
        if (g_r.avail) { memset(got, 0xee, sizeof got);
            if (!run_ls(&g_r, LM[l].what, pat, got, note, sizeof note)) { printf("  R  executor/resolver did not complete [%s]\n", note); tab_add("R", "t4loadstore", id, "KNOWN-GAP", "real resolver / executor did not produce a result: %s", note); }
            else { printf("  R  Apple-compiled AIR  [%s]\n", note); tab_case("R", &sr, "t4loadstore", id, mdl, got, 256, note); } }
        else { mr_note_not_compared(&sr, id, "documented", r_why ? r_why : "tier R not run"); tab_add("R", "t4loadstore", id, r_gap ? "KNOWN-GAP" : "NOT-RUN", "%s", r_why ? r_why : "tier R not run"); }
    }
    mr_summary(&ss); mr_summary(&sh); mr_summary(&sa); mr_summary(&sr);
    if (have_fill) airlib_free(&Lfill);

    airref_blend(g_refdir);
    airpath_apple_shape_probe();
    airref_fbfetch(g_refdir);
    airref_sampling_rows(g_refdir);

    rc = fbf_gap_check();
    tab_print();
    printf("note: lavapipe only, no Android / Adreno run. S = SPIR-V stand-in; H = hand-written AIR (NOT Apple output); HA = Apple-compiled fragment AIR (captured, other options); R = Apple-compiled AIR of the s3_* sources (%s)\n", g_refdir ? "artifact given" : "not run here");
    if (g_gaps || g_rfind) printf("tier R: %d KNOWN GAP row(s), %d R pixel difference(s)%s\n", g_gaps, g_rfind, g_require ? " -> FAIL (LAGFX_AIRPATH_REQUIRE=1)" : " (reported; exit 0 unless LAGFX_AIRPATH_REQUIRE=1)");
    if (g_require && (g_gaps || g_rfind)) { MR_FAIL("LAGFX_AIRPATH_REQUIRE=1 and %d KNOWN GAP row(s) / %d R difference(s)", g_gaps, g_rfind); }
    if (lagfx_test_validation_expect(g_dev->vk, "metal-ref-airpath") != 0) { puts("FAIL: validation"); g_fail++; }
    printf("%s metal-ref-airpath-lavapipe (%d failures)\n", (g_fail || rc) ? "FAIL" : "PASS", g_fail);
    return (g_fail || rc) ? 1 : 0;
}
