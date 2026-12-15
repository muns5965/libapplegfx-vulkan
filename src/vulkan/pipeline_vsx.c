/* SPDX-License-Identifier: MIT */
/* libapplegfx-vulkan - pipeline_vsx.h: the VX rows (vertex-interface controlled variables). DIAGNOSTIC only. */
#include "pipeline_vsx.h"

#ifdef LAGFX_HAVE_VULKAN

#include "pipeline_bundle.h"
#include "spv_variants.h"
#include "spv_vsx.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAXI 16u
enum { DE_LOC = 1, DE_RETYPE, DE_DROP, DE_ADD, DE_ATTRFMT };
typedef struct { int kind; uint32_t a, b, c, d, e; } dedit_t;   /* a = desc input index (ADD: Location) ; see apply_dedit */

typedef struct {
    VkDevice dev;
    const lagfx_vsx_env_t *env;
    lagfx_pipeline_desc_t d0;
    const uint32_t *vs, *fs;
    size_t vsn, fsn;
    lagfx_vsx_in_t in[MAXI]; int nin;
    int u[2]; uint32_t nu;                 /* indices into in[] of the unread inputs (declaration order) */
    uint32_t built, failed, na, rows;
    char ids_ok[400], ids_fail[400], ids_na[400];
    const char *only; uint32_t repeat;
    FILE *manifest; const char *dump;
    uint32_t cap_lines, lines;
} vctx_t;

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static void line(vctx_t *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void line(vctx_t *c, const char *fmt, ...) {
    char buf[900]; va_list ap;
    if (c->lines >= c->cap_lines) return;
    c->lines++;
    va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    if (c->env->emit) c->env->emit(c->env->user, buf);
}
static void add_id(char *list, size_t cap, const char *id) { size_t n = strlen(list); if (n + strlen(id) + 2 >= cap) return; if (n) list[n++] = ','; strcpy(list + n, id); }
static const char *res_name(VkResult r) {
    switch (r) { case VK_SUCCESS: return "OK"; case VK_ERROR_UNKNOWN: return "VK_ERROR_UNKNOWN"; case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY"; case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
                 case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT"; case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST"; default: return "VK_ERROR_(other)"; }
}

/* ---- descriptor edits ---- */
static int attr_of(const lagfx_pipeline_desc_t *d, uint32_t a) {   /* the decoded attribute that input a reads; -1 = not known */
    const uint32_t npa = d->n_pso_attrs > 8u ? 8u : d->n_pso_attrs;
    if (d->vtx_in_src_unfed[a]) return a < npa ? (int)a : -1;
    if (!d->vtx_in_src_known[a]) return -1;
    for (uint32_t k = 0; k < npa; k++) if (d->pso_attr_off[k] == d->vtx_in_src_off[a]) return (int)k;
    return -1;
}
static int dinput_at(const lagfx_pipeline_desc_t *d, uint32_t loc) { for (uint32_t a = 0; a < d->n_vtx_inputs && a < 8u; a++) if (d->vtx_in_loc[a] == loc) return (int)a; return -1; }

static bool apply_dedit(lagfx_pipeline_desc_t *d, const dedit_t *e, char *why, size_t wc) {
    switch (e->kind) {
    case DE_LOC: d->vtx_in_loc[e->a] = (uint8_t)e->b; return true;
    case DE_ATTRFMT: { int k = attr_of(d, e->a); if (k < 0) { snprintf(why, wc, "input %u has no known decoded attribute", e->a); return false; } d->pso_attr_fmt[k] = e->b; return true; }
    case DE_RETYPE: { int k = attr_of(d, e->a); if (k < 0) { snprintf(why, wc, "input %u has no known decoded attribute", e->a); return false; }
        d->vtx_in_comp[e->a] = (uint8_t)e->c, d->vtx_in_class[e->a] = (uint8_t)e->b, d->pso_attr_fmt[k] = e->d; return true; }
    case DE_DROP: {   /* input a and, for an unfed input with positional pairing, the attribute of the same index; later entries shift down */
        const uint32_t a = e->a, n = d->n_vtx_inputs, npa = d->n_pso_attrs;
        if (!d->vtx_in_src_unfed[a] || a >= npa) { snprintf(why, wc, "input %u is not an unfed input with a positional attribute (removing its state would re-pair the others)", a); return false; }
        for (uint32_t i = a; i + 1u < 8u; i++) {
            d->vtx_in_loc[i] = d->vtx_in_loc[i + 1], d->vtx_in_comp[i] = d->vtx_in_comp[i + 1], d->vtx_in_class[i] = d->vtx_in_class[i + 1], d->vtx_in_src_known[i] = d->vtx_in_src_known[i + 1],
            d->vtx_in_src_unfed[i] = d->vtx_in_src_unfed[i + 1], d->vtx_in_src_off[i] = d->vtx_in_src_off[i + 1], d->vtx_in_buf_known[i] = d->vtx_in_buf_known[i + 1], d->vtx_in_buf[i] = d->vtx_in_buf[i + 1];
            d->pso_attr_fmt[i] = d->pso_attr_fmt[i + 1], d->pso_attr_off[i] = d->pso_attr_off[i + 1], d->pso_attr_buf[i] = d->pso_attr_buf[i + 1];
        }
        d->vtx_in_loc[7] = d->vtx_in_comp[7] = d->vtx_in_class[7] = d->vtx_in_src_known[7] = d->vtx_in_src_unfed[7] = d->vtx_in_buf_known[7] = 0, d->vtx_in_src_off[7] = 0, d->vtx_in_buf[7] = 0, d->pso_attr_fmt[7] = d->pso_attr_off[7] = d->pso_attr_buf[7] = 0;
        d->n_vtx_inputs = (uint8_t)(n - 1u), d->n_pso_attrs = (uint8_t)(npa - 1u);
        return true; }
    case DE_ADD: {   /* a = Location, b = components, c = Metal vertex format, d = byte offset in the stream; an unread (unfed) input with the positional attribute at the END of both lists */
        const uint32_t n = d->n_vtx_inputs, npa = d->n_pso_attrs;
        if (n >= 8u || npa >= 8u || n != npa) { snprintf(why, wc, "no room for another input / attribute (or inputs != attributes)"); return false; }
        d->vtx_in_loc[n] = (uint8_t)e->a, d->vtx_in_comp[n] = (uint8_t)e->b, d->vtx_in_class[n] = (uint8_t)e->e, d->vtx_in_src_known[n] = 0, d->vtx_in_src_unfed[n] = 1, d->vtx_in_src_off[n] = 0, d->vtx_in_buf_known[n] = 0, d->vtx_in_buf[n] = 0;
        d->pso_attr_fmt[n] = e->c, d->pso_attr_off[n] = e->d, d->pso_attr_buf[n] = npa ? d->pso_attr_buf[0] : 0;
        d->n_vtx_inputs = (uint8_t)(n + 1u), d->n_pso_attrs = (uint8_t)(npa + 1u);
        return true; }
    }
    return false;
}

/* ---- description strings of a row ---- */
static void describe(const lagfx_pipeline_desc_t *d, const uint32_t *vs, size_t vsn, char *in, size_t ic, char *st, size_t sc) {
    lagfx_vsx_in_t v[MAXI]; int n = lagfx_vsx_inputs(vs, vsn / 4u, v, MAXI);
    size_t o = 0; in[0] = 0;
    for (int i = 0; i < n && i < (int)MAXI; i++) o += (size_t)snprintf(in + o, o < ic ? ic - o : 0, "%s%u:%c%u%c", i ? " " : "", v[i].loc, v[i].kind == 1 ? 'f' : v[i].kind == 2 ? 'u' : v[i].kind == 3 ? 'i' : '?', v[i].ncomp, v[i].read ? 'r' : 'u');
    o = 0; st[0] = 0;
    for (uint32_t a = 0; a < d->n_vtx_inputs && a < 8u; a++) {
        const int k = attr_of(d, a);
        if (k >= 0) o += (size_t)snprintf(st + o, o < sc ? sc - o : 0, "%sL%u=%u@%u", a ? " " : "", (unsigned)d->vtx_in_loc[a], (unsigned)d->pso_attr_fmt[k], (unsigned)d->pso_attr_off[k]);
        else o += (size_t)snprintf(st + o, o < sc ? sc - o : 0, "%sL%u=?", a ? " " : "", (unsigned)d->vtx_in_loc[a]);
    }
}

static VkResult build_one(vctx_t *c, const lagfx_pipeline_desc_t *dsrc, const uint32_t *vs, size_t vsn, const uint32_t *fs, size_t fsn, bool *refused) {
    lagfx_pipeline_desc_t d = *dsrc;
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vsn, .pCode = vs };
    VkResult r = vkCreateShaderModule(c->dev, &ci, NULL, &vm);
    *refused = false;
    if (r == VK_SUCCESS) { ci.codeSize = fsn, ci.pCode = fs; r = vkCreateShaderModule(c->dev, &ci, NULL, &fm); }
    if (r == VK_SUCCESS) {
        d.vertex_shader = vm, d.fragment_shader = fm;
        d.vertex_spv = vs, d.vertex_spv_bytes = vsn, d.fragment_spv = fs, d.fragment_spv_bytes = fsn, d.diag = NULL;
        VkPipeline pl = VK_NULL_HANDLE;
        lagfx_pipeline_bundle_suppress(1);
        lagfx_pipeline_build_quiet(1);
        lagfx_status_t st = lagfx_pipeline_build(c->dev, &d, &pl);
        lagfx_pipeline_build_quiet(0);
        lagfx_pipeline_bundle_suppress(0);
        r = st == LAGFX_OK ? VK_SUCCESS : (VkResult)lagfx_pipeline_build_last_result();
        if (st != LAGFX_OK && r == VK_SUCCESS) *refused = true, r = VK_ERROR_UNKNOWN;   /* refused by lagfx before vkCreateGraphicsPipelines: NOT a driver result */
        if (pl) vkDestroyPipeline(c->dev, pl, NULL);
    }
    if (vm) vkDestroyShaderModule(c->dev, vm, NULL);
    if (fm) vkDestroyShaderModule(c->dev, fm, NULL);
    return r;
}

static bool wanted(const vctx_t *c, const char *id) {
    if (!c->only || !c->only[0]) return true;
    const size_t n = strlen(id);
    for (const char *p = c->only; *p;) { const char *q = strchr(p, ','); size_t l = q ? (size_t)(q - p) : strlen(p); if (l == n && !strncmp(p, id, n)) return true; if (!q) break; p = q + 1; }
    return false;
}

/* one row: ops on the vertex module, edits on the descriptor, optional stub vertex. na_why != NULL = not applicable. */
static void vrow(vctx_t *c, const char *id, const char *factor, const char *what, const char *na_why, const lagfx_vsx_op_t *ops, uint32_t nops, const dedit_t *eds, uint32_t neds, bool stub_vs) {
    if (!wanted(c, id)) return;
    c->rows++;
    char why[300] = "";
    if (na_why) { snprintf(why, sizeof why, "%s", na_why); goto na; }
    lagfx_pipeline_desc_t d = c->d0;
    for (uint32_t i = 0; i < neds; i++) if (!apply_dedit(&d, &eds[i], why, sizeof why)) goto na;
    const uint32_t *vs = c->vs; size_t vsn = c->vsn; uint32_t *own = NULL; size_t ownn = 0;
    if (stub_vs) vs = lagfx_stub_vs_spv, vsn = sizeof lagfx_stub_vs_spv;
    else if (nops) {
        char info[200] = "";
        if (lagfx_vsx_apply(c->vs, c->vsn / 4u, ops, nops, &own, &ownn, info, sizeof info) < 0) { snprintf(why, sizeof why, "SPIR-V rewrite refused: %s", info); goto na; }
        vs = own, vsn = ownn * 4u;
    }
    {
        char in[160], st[200];
        describe(&d, vs, vsn, in, sizeof in, st, sizeof st);
        const uint32_t *fs = c->fs; size_t fsn = c->fsn;
        double t0 = now_ms();
        VkResult r = VK_SUCCESS; bool refused = false; char all[64] = "";
        for (uint32_t k = 0; k < c->repeat; k++) {
            VkResult rk = build_one(c, &d, vs, vsn, fs, fsn, &refused);
            if (c->env->test_override) rk = c->env->test_override(c->env->user, id, rk);
            if (k == 0 || rk != VK_SUCCESS) r = rk;
            if (c->repeat > 1u) { size_t l = strlen(all); snprintf(all + l, sizeof all - l, "%s%d", k ? "," : " x", (int)rk); }
        }
        char sha[17]; snprintf(sha, sizeof sha, "%016llx", (unsigned long long)lagfx_pipeline_spv_hash(vs, vsn));
        double ms = now_ms() - t0;
        if (r == VK_SUCCESS) { c->built++; add_id(c->ids_ok, sizeof c->ids_ok, id); }
        else { c->failed++; add_id(c->ids_fail, sizeof c->ids_fail, id); }
        line(c, "pipeline-vsx: row=%s factor=%s result=%s vk=%d(%s)%s ms=%.1f vs=%s bytes=%zu in=[%s] state=[%s] %s", id, factor, r == VK_SUCCESS ? "BUILT" : refused ? "REFUSED" : "FAIL", (int)r, res_name(r), all, ms, sha, vsn, in, st, what);
        if (c->dump && own) {
            char p[600]; snprintf(p, sizeof p, "%s/%s.vs.spv", c->dump, id);
            FILE *f = fopen(p, "wb"); if (f) { fwrite(own, 1, ownn * 4u, f); fclose(f); }
        }
        if (c->manifest) fprintf(c->manifest, "%s\t%s\t%zu\t%s\t%s\t%s\t%s\n", id, factor, vsn, sha, in, st, what);
    }
    free(own);
    return;
na:
    c->na++; add_id(c->ids_na, sizeof c->ids_na, id);
    line(c, "pipeline-vsx: row=%s factor=%s result=n/a ms=0 %s [%s]", id, factor, what, why);
}

/* byte size of the Metal vertex formats this tool meets (Float=28 Float2=29 Float4=31 Half4=27 Int2=33 UInt2=37); anything else counted as 16 so spare-space checks stay conservative */
static uint32_t vfmt_bytes(uint32_t f) { switch (f) { case 28: return 4; case 29: case 27: case 33: case 37: return 8; default: return 16; } }

static const char *pat_ok(const vctx_t *c) {
    if (c->nin != 4) return "the vertex module does not declare exactly four Location inputs";
    if (c->nu != 2u) return "the vertex module does not have exactly two unread inputs";
    return NULL;
}

void lagfx_pipeline_vsx_run(VkDevice dev, const lagfx_pipeline_desc_t *d0, const lagfx_vsx_env_t *env, lagfx_vsx_result_t *res) {
    lagfx_vsx_result_t rs; memset(&rs, 0, sizeof rs);
    if (res) *res = rs;
    if (!dev || !d0 || !env || !d0->vertex_spv || !d0->fragment_spv || !d0->layout || (d0->vertex_spv_bytes & 3u) || (d0->fragment_spv_bytes & 3u)) return;
    vctx_t *c = calloc(1, sizeof *c);
    if (!c) return;
    c->dev = dev, c->env = env, c->d0 = *d0, c->vs = d0->vertex_spv, c->vsn = d0->vertex_spv_bytes, c->cap_lines = 120;
    c->d0.diag_gpci_pnext = NULL, c->d0.diag_render_pass = 0;
    if (env->fs_real) c->fs = d0->fragment_spv, c->fsn = d0->fragment_spv_bytes; else c->fs = lagfx_stub_fs_spv, c->fsn = sizeof lagfx_stub_fs_spv;
    c->only = env->only ? env->only : getenv("LAGFX_PIPELINE_VSX_ONLY");
    c->repeat = env->repeat ? env->repeat : (uint32_t)(getenv("LAGFX_PIPELINE_VSX_REPEAT") ? atoi(getenv("LAGFX_PIPELINE_VSX_REPEAT")) : 1);
    if (c->repeat < 1u) c->repeat = 1u;
    if (c->repeat > 5u) c->repeat = 5u;
    c->dump = env->dump_dir ? env->dump_dir : getenv("LAGFX_PIPELINE_VSX_DUMP");
    if (c->dump && !c->dump[0]) c->dump = NULL;
    if (c->dump) { char p[600]; snprintf(p, sizeof p, "%s/manifest.tsv", c->dump); c->manifest = fopen(p, "w"); if (c->manifest) fprintf(c->manifest, "row\tfactor\tbytes\tsha\tinputs(loc:type,r=read,u=unread)\tstate(L<loc>=<MTLVertexFormat>@<offset>)\twhat\n"); else c->dump = NULL; }
    c->nin = lagfx_vsx_inputs(c->vs, c->vsn / 4u, c->in, MAXI);
    if (c->nin < 0) { line(c, "pipeline-vsx: n/a: the vertex module is malformed"); goto out; }
    for (int i = 0; i < c->nin && i < (int)MAXI; i++) if (!c->in[i].read && c->nu < 2u) c->u[c->nu++] = i; else if (!c->in[i].read) c->nu++;
    { uint32_t nread_unread = 0; for (int i = 0; i < c->nin && i < (int)MAXI; i++) nread_unread += c->in[i].read ? 0u : 1u; c->nu = nread_unread; }
    {
        char in[160], st[200]; describe(&c->d0, c->vs, c->vsn, in, sizeof in, st, sizeof st);
        line(c, "pipeline-vsx: begin vs=%016llx fs=%s inputs=[%s] state=[%s] stride=%u repeat=%u (every row builds a COPY on this device and destroys it; BUILT / FAIL are creation results only)",
             (unsigned long long)lagfx_pipeline_spv_hash(c->vs, c->vsn), env->fs_real ? "bundle" : "stub", in, st, (unsigned)c->d0.vtx_stride, c->repeat);
    }
    const char *bad = pat_ok(c);
    const lagfx_vsx_in_t *U1 = c->nu >= 1u ? &c->in[c->u[0]] : NULL, *U2 = c->nu >= 2u ? &c->in[c->u[1]] : NULL;
    int du1 = U1 ? dinput_at(&c->d0, U1->loc) : -1, du2 = U2 ? dinput_at(&c->d0, U2->loc) : -1;
    const char *no_u = c->nu >= 2u ? NULL : "the vertex module has fewer than two unread Location inputs";
    const char *no_d = (du1 >= 0 && du2 >= 0) ? NULL : "an unread input is not in the descriptor's input list";
    lagfx_vsx_op_t o[8]; dedit_t e[8];

    /* C: controls */
    vrow(c, "VX0", "C", "the vertex module as is (the failing base)", NULL, NULL, 0, NULL, 0, false);
    vrow(c, "VXC1", "C", "stub vertex module, the same fragment stage and state (the pipeline state alone)", NULL, NULL, 0, NULL, 0, true);
    /* N: how many unread inputs are declared */
    if (U1 && U2) {
        o[0] = (lagfx_vsx_op_t){ LAGFX_VSX_DROP, U1->loc, 0, 0, 0 }; o[1] = (lagfx_vsx_op_t){ LAGFX_VSX_DROP, U2->loc, 0, 0, 0 };
        vrow(c, "VXN0", "N", "both unread declarations removed from the shader, state keeps every attribute (= M22)", no_u, o, 2, NULL, 0, false);
        vrow(c, "VXN1a", "N", "only the SECOND unread declaration removed (one unread left: the first)", no_u, &o[1], 1, NULL, 0, false);
        vrow(c, "VXN1b", "N", "only the FIRST unread declaration removed (one unread left: the second)", no_u, &o[0], 1, NULL, 0, false);
    } else { vrow(c, "VXN0", "N", "both unread declarations removed", no_u, NULL, 0, NULL, 0, false); vrow(c, "VXN1a", "N", "second unread removed", no_u, NULL, 0, NULL, 0, false); vrow(c, "VXN1b", "N", "first unread removed", no_u, NULL, 0, NULL, 0, false); }
    {
        uint32_t maxloc = 0, endoff = 0; for (int i = 0; i < c->nin && i < (int)MAXI; i++) if (c->in[i].loc > maxloc) maxloc = c->in[i].loc;
        for (uint32_t k = 0; k < c->d0.n_pso_attrs && k < 8u; k++) { uint32_t b = vfmt_bytes(c->d0.pso_attr_fmt[k]); if (c->d0.pso_attr_off[k] + b > endoff) endoff = c->d0.pso_attr_off[k] + b; }
        const char *na3 = no_u ? no_u : (maxloc + 1u > 15u || endoff + 8u > c->d0.vtx_stride) ? "no free Location or no 8 spare bytes before the stride" : NULL;
        o[0] = (lagfx_vsx_op_t){ LAGFX_VSX_ADD, maxloc + 1u, 0, 1, 2 };
        e[0] = (dedit_t){ DE_ADD, maxloc + 1u, 2, 29, endoff, 1 };
        vrow(c, "VXN3", "N", "a THIRD unread v2float input declared (Location max+1) with its own state attribute (Float2 in the spare bytes)", na3, o, 1, e, 1, false);
        vrow(c, "VXN3s", "N", "a third unread v2float input declared in the shader WITHOUT a state attribute (declaration only)", na3, o, 1, NULL, 0, false);
    }
    /* P: which Locations the unread inputs occupy (types / offsets / formats / read values unchanged) */
    {
        static const char *const pats[] = { "UURR", "RRUU", "URRU", "RURU", "URUR" };
        int rd[2], nr = 0; int sorted[4]; int ns = 0;
        if (!bad) { for (int i = 0; i < 4; i++) sorted[ns++] = i; for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) if (c->in[sorted[j]].loc < c->in[sorted[i]].loc) { int t = sorted[i]; sorted[i] = sorted[j]; sorted[j] = t; }
            for (int k = 0; k < 4; k++) if (c->in[sorted[k]].read && nr < 2) rd[nr++] = sorted[k]; }
        for (unsigned pi = 0; pi < sizeof pats / sizeof pats[0]; pi++) {
            char id[24]; snprintf(id, sizeof id, "VXP%s", pats[pi]);
            char wh[160]; snprintf(wh, sizeof wh, "Locations by slot R=read U=unread: base RUUR -> %s (the four inputs keep their types, offsets and formats)", pats[pi]);
            if (bad) { vrow(c, id, "P", wh, bad, NULL, 0, NULL, 0, false); continue; }
            uint32_t slotloc[4]; for (int k = 0; k < 4; k++) slotloc[k] = c->in[sorted[k]].loc;
            int ri = 0, ui = 0; uint32_t nop = 0, ned = 0; const char *na = NULL;
            for (int k = 0; k < 4 && !na; k++) {
                const lagfx_vsx_in_t *v = pats[pi][k] == 'R' ? &c->in[rd[ri++]] : &c->in[c->u[ui++]];
                int da = dinput_at(&c->d0, v->loc);
                if (da < 0) { na = "an input is not in the descriptor's input list"; break; }
                o[nop++] = (lagfx_vsx_op_t){ LAGFX_VSX_RELOC, v->loc, slotloc[k], 0, 0 };
                e[ned++] = (dedit_t){ DE_LOC, (uint32_t)da, slotloc[k], 0, 0, 0 };
            }
            /* base ordering of the slots must be RUUR for the pattern names to mean what they say */
            if (!na && !(c->in[sorted[0]].read && !c->in[sorted[1]].read && !c->in[sorted[2]].read && c->in[sorted[3]].read)) na = "the base is not R U U R in Location order";
            vrow(c, id, "P", wh, na, o, nop, e, ned, false);
        }
    }
    /* L: the Location NUMBERS (order of the four inputs preserved) */
    {
        static const struct { const char *id; uint32_t loc[4]; const char *what; } L[] = {
            { "VXL4", { 4, 5, 6, 7 }, "Locations 4..7 (contiguous, shifted)" }, { "VXL2", { 0, 2, 4, 6 }, "Locations 0,2,4,6 (every other number)" },
            { "VXLg13", { 0, 1, 3, 4 }, "Locations 0,1,3,4 (a gap between the two unread)" }, { "VXLg7", { 0, 1, 2, 7 }, "Locations 0,1,2,7 (a gap before the last read input)" } };
        int sorted[4], ns = 0;
        if (!bad) { for (int i = 0; i < 4; i++) sorted[ns++] = i; for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) if (c->in[sorted[j]].loc < c->in[sorted[i]].loc) { int t = sorted[i]; sorted[i] = sorted[j]; sorted[j] = t; } }
        for (unsigned li = 0; li < sizeof L / sizeof L[0]; li++) {
            uint32_t nop = 0, ned = 0; const char *na = bad;
            for (int k = 0; !na && k < 4; k++) {
                int da = dinput_at(&c->d0, c->in[sorted[k]].loc);
                if (da < 0) { na = "an input is not in the descriptor's input list"; break; }
                o[nop++] = (lagfx_vsx_op_t){ LAGFX_VSX_RELOC, c->in[sorted[k]].loc, L[li].loc[k], 0, 0 };
                e[ned++] = (dedit_t){ DE_LOC, (uint32_t)da, L[li].loc[k], 0, 0, 0 };
            }
            vrow(c, L[li].id, "L", L[li].what, na, o, nop, e, ned, false);
        }
    }
    /* T: the TYPE of the unread inputs (state formats follow: Float=28, Float2=29, Int2=33, UInt2=37) */
    {
        const char *na = no_u ? no_u : no_d;
        if (!na) {
            o[0] = (lagfx_vsx_op_t){ LAGFX_VSX_RETYPE, U1->loc, 0, 1, 1 }; o[1] = (lagfx_vsx_op_t){ LAGFX_VSX_RETYPE, U2->loc, 0, 1, 1 };
            e[0] = (dedit_t){ DE_RETYPE, (uint32_t)du1, 1, 1, 28, 0 }; e[1] = (dedit_t){ DE_RETYPE, (uint32_t)du2, 1, 1, 28, 0 };
            vrow(c, "VXTf1", "T", "both unread inputs are float scalars (state Float)", na, o, 2, e, 2, false);
            vrow(c, "VXTmix", "T", "first unread stays vec2, second becomes a float scalar (state Float)", na, &o[1], 1, &e[1], 1, false);
            o[0] = (lagfx_vsx_op_t){ LAGFX_VSX_RETYPE, U1->loc, 0, 2, 2 }; o[1] = (lagfx_vsx_op_t){ LAGFX_VSX_RETYPE, U2->loc, 0, 2, 2 };
            e[0] = (dedit_t){ DE_RETYPE, (uint32_t)du1, 2, 2, 37, 0 }; e[1] = (dedit_t){ DE_RETYPE, (uint32_t)du2, 2, 2, 37, 0 };
            vrow(c, "VXTu2", "T", "both unread inputs are uvec2 (state UInt2)", na, o, 2, e, 2, false);
            o[0] = (lagfx_vsx_op_t){ LAGFX_VSX_RETYPE, U1->loc, 0, 3, 2 }; o[1] = (lagfx_vsx_op_t){ LAGFX_VSX_RETYPE, U2->loc, 0, 3, 2 };
            e[0] = (dedit_t){ DE_RETYPE, (uint32_t)du1, 3, 2, 33, 0 }; e[1] = (dedit_t){ DE_RETYPE, (uint32_t)du2, 3, 2, 33, 0 };
            vrow(c, "VXTi2", "T", "both unread inputs are ivec2 (state Int2)", na, o, 2, e, 2, false);
        } else { vrow(c, "VXTf1", "T", "both unread inputs float scalars", na, NULL, 0, NULL, 0, false); vrow(c, "VXTmix", "T", "vec2 + float", na, NULL, 0, NULL, 0, false); vrow(c, "VXTu2", "T", "both uvec2", na, NULL, 0, NULL, 0, false); vrow(c, "VXTi2", "T", "both ivec2", na, NULL, 0, NULL, 0, false); }
    }
    /* S: vertex-input STATE vs SHADER declaration */
    {
        const char *na = no_u ? no_u : no_d;
        if (!na) {
            const uint32_t hi = (uint32_t)(du1 > du2 ? du1 : du2), lo = (uint32_t)(du1 > du2 ? du2 : du1);
            e[0] = (dedit_t){ DE_DROP, hi, 0, 0, 0, 0 }; e[1] = (dedit_t){ DE_DROP, lo, 0, 0, 0, 0 };
            vrow(c, "VXS2", "S", "state attributes of both unread inputs REMOVED, shader declarations kept (declared inputs without an attribute)", na, NULL, 0, e, 2, false);
            o[0] = (lagfx_vsx_op_t){ LAGFX_VSX_DROP, U1->loc, 0, 0, 0 }; o[1] = (lagfx_vsx_op_t){ LAGFX_VSX_DROP, U2->loc, 0, 0, 0 };
            vrow(c, "VXS3", "S", "declarations AND state attributes of both unread inputs removed (only the read inputs remain on both sides)", na, o, 2, e, 2, false);
            e[0] = (dedit_t){ DE_ATTRFMT, (uint32_t)du1, 28, 0, 0, 0 }; e[1] = (dedit_t){ DE_ATTRFMT, (uint32_t)du2, 28, 0, 0, 0 };
            vrow(c, "VXS4", "S", "state attributes of the unread inputs narrower than their vec2 declaration (Float instead of Float2)", na, NULL, 0, e, 2, false);
        } else { vrow(c, "VXS2", "S", "state attributes removed", na, NULL, 0, NULL, 0, false); vrow(c, "VXS3", "S", "declarations and attributes removed", na, NULL, 0, NULL, 0, false); vrow(c, "VXS4", "S", "state narrower", na, NULL, 0, NULL, 0, false); }
    }
    line(c, "pipeline-vsx: summary vs=%016llx fs=%s BUILT=[%s] FAIL=[%s] N/A=[%s] built=%u failed=%u na=%u", (unsigned long long)lagfx_pipeline_spv_hash(c->vs, c->vsn), env->fs_real ? "bundle" : "stub", c->ids_ok, c->ids_fail, c->ids_na, c->built, c->failed, c->na);
    rs.rows = c->rows, rs.built = c->built, rs.failed = c->failed, rs.na = c->na;
    if (res) *res = rs;
out:
    if (c->manifest) fclose(c->manifest);
    free(c);
}
#endif
