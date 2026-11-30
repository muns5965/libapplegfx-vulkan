/*
 * libapplegfx-vulkan — cause-isolation SPIR-V rewrites (src/vulkan/spv_cause.c) and their ladder rows (groups v / w of src/vulkan/pipeline_reduce.c) on the uber_a2xghfc fixture
 * tests/spv-cause-unit.c
 *
 * SPDX-License-Identifier: MIT
 *
 * 1. control-flow reduction on the translated UberShader fragment function A2Xghfc (14 switches, 14 header-test loops): structure after each transform + spirv-val (vulkan1.2) before
 *    and after the meaning-preserving prune passes.
 * 2. framebuffer-fetch removal on the REAL pair translation (fixture AIR fs + fixture AIR vs, the production translator path: 2 SubpassData OpImageRead): structure + spirv-val.
 *    Negative cases: a module without SubpassData reads is "not applicable", CONST_DROP refuses a partial read mask.
 * 3. the ladder rows on lavapipe: every v / w row of the fetch pair builds (lavapipe BUILT says nothing about Adreno / Turnip).
 * Host only. spirv-val missing = those checks are skipped (reported), never silently passed.
 */
#include "air/bitcode_reader.h"
#include "air2spv/binding_alloc.h"
#include "air2spv/spv_reflect.h"
#include "air2spv/translate.h"
#include "libapplegfx-vulkan.h"
#include "protocol/arm64_pipeline.h"
#include "vulkan/descriptor_layout.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_reduce.h"
#include "vulkan/spv_cause.h"
#include "vulkan/spv_reduce.h"
#include "vulkan/spv_variants.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static uint8_t *slurp(const char *name, size_t *n) {
    const char *dirs[] = { SRCDIR "/fixtures/", "tests/fixtures/", "fixtures/", NULL };
    for (int i = 0; dirs[i]; i++) {
        char path[600];
        snprintf(path, sizeof path, "%s%s", dirs[i], name);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)sz);
        if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return NULL; }
        fclose(f);
        *n = (size_t)sz;
        return b;
    }
    return NULL;
}
/* the fragment function of `fsname` translated alone (vs == NULL) or as the production resolver does it: with the stage keys of a vertex fixture and the set-0 offset */
static uint32_t *translate_fs(const char *vsname, const char *fsname, size_t *words) {
    size_t fn = 0, vn = 0;
    uint8_t *fbc = slurp(fsname, &fn), *vbc = vsname ? slurp(vsname, &vn) : NULL;
    if (!fbc || (vsname && !vbc)) return NULL;
    lagfx_air_module_t *fm = NULL, *vm = NULL;
    lagfx_stage_keys_t k;
    memset(&k, 0, sizeof k);
    uint8_t *fs = NULL, *vs = NULL;
    size_t fsn = 0, vsn = 0;
    if (lagfx_air_module_open(fbc, fn, &fm) != LAGFX_OK) return NULL;
    if (vsname) {
        if (lagfx_air_module_open(vbc, vn, &vm) != LAGFX_OK) return NULL;
        if (!lagfx_air_stage_keys(vm, true, &k)) memset(&k, 0, sizeof k);
        if (lagfx_air2spv_translate_module_ex(vm, NULL, &vs, &vsn) != LAGFX_OK) return NULL;
        if (lagfx_air2spv_translate_module_ex(fm, &k, &fs, &fsn) != LAGFX_OK) return NULL;
        lagfx_spv_offset_bindings(fs, fsn, lagfx_a64_frag_base(vs, vsn));
    } else if (lagfx_air2spv_translate_module(fm, &fs, &fsn) != LAGFX_OK) return NULL;
    uint32_t *w = malloc(fsn);
    memcpy(w, fs, fsn);
    *words = fsn / 4;
    free(fbc), free(vbc);
    return w;
}

static int have_val(void) { static int v = -1; if (v < 0) v = system("command -v spirv-val >/dev/null 2>&1") == 0; return v; }
static unsigned nval, nskip;
/* 1 = valid, 0 = invalid, -1 = no spirv-val */
static int val(const uint32_t *w, size_t n, const char *tag) {
    if (!have_val()) { nskip++; return -1; }
    char path[300], cmd[700];
    snprintf(path, sizeof path, "/tmp/spv-cause-%d-%s.spv", (int)getpid(), tag);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(w, 4, n, f);
    fclose(f);
    snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.2 %s >/dev/null 2>&1", path);
    int r = system(cmd);
    if (r != 0) { snprintf(cmd, sizeof cmd, "spirv-val --target-env vulkan1.2 %s 2>&1 | head -3", path); (void)!system(cmd); }
    remove(path);
    nval++;
    return r == 0;
}
static uint32_t count_op(const uint32_t *w, size_t n, uint32_t op) { uint32_t c = 0; for (size_t p = 5; p < n; p += w[p] >> 16) { if ((w[p] & 0xffffu) == op) c++; if (!(w[p] >> 16)) break; } return c; }
static uint32_t count_subpass(const uint32_t *w, size_t n) { uint32_t c = 0; for (size_t p = 5; p < n; p += w[p] >> 16) { if ((w[p] & 0xffffu) == 25 && (w[p] >> 16) >= 9 && w[p + 3] == 6) c++; } return c; }

static int prune(const uint32_t *w, size_t n, uint32_t **o, size_t *on) {
    lagfx_red_recipe_t r;
    memset(&r, 0, sizeof r);
    r.bits = LRD_PRUNE_BLK | LRD_PRUNE_VAR | LRD_PRUNE_WOVAR | LRD_MEM_STORE | LRD_MEM_LOAD;
    char info[200];
    return lagfx_red_apply(w, n, &r, o, on, info, sizeof info);
}

static int test_cf(const uint32_t *uw, size_t un) {
    uint32_t nsw = 0, nlp = 0, nrd = 0;
    CHECK(lagfx_cause_count(uw, un, &nsw, &nlp, &nrd) == 1, "count");
    printf("uber_a2xghfc raw translation: %zu B, %u switches, %u header-test loops, %u fetch reads\n", un * 4, nsw, nlp, nrd);
    CHECK(nsw == 14 && nlp == 14 && nrd == 0, "fixture shape changed: %u / %u / %u", nsw, nlp, nrd);
    CHECK(count_op(uw, un, 251) == 14 && count_op(uw, un, 246) == 14, "op counts");
    CHECK(val(uw, un, "orig") != 0, "the original fixture module must be valid");
    struct { const char *id; lagfx_cause_cf_t o; uint32_t sw_after, loops_after, min_cases_after; } t[] = {
        { "SWK0", { .sw_collapse_mask = 1u }, 13, 14, 0 },
        { "SWK13", { .sw_collapse_mask = 1u << 13 }, 13, 14, 0 },
        { "SWH1", { .sw_collapse_mask = 0x7fu }, 7, 14, 0 },
        { "SWH2", { .sw_collapse_mask = 0x3f80u }, 7, 14, 0 },
        { "SWALL", { .sw_collapse_mask = 0x3fffu }, 0, 14, 0 },
        { "SWN1", { .sw_max_cases = 1 }, 14, 14, 1 },
        { "SWN2", { .sw_max_cases = 2 }, 14, 14, 2 },
        { "SWN3", { .sw_max_cases = 3 }, 14, 14, 3 },
        { "LK0", { .loop_skip_mask = 1u }, 14, 13, 0 },
        { "LKH1", { .loop_skip_mask = 0x7fu }, 14, 7, 0 },
        { "LKALL", { .loop_skip_mask = 0xffffffffu }, 14, 0, 0 },
    };
    size_t prev_all = 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        uint32_t *o = NULL, *o2 = NULL;
        size_t on = 0, o2n = 0;
        lagfx_cause_cf_stats_t st;
        char info[300];
        int rc = lagfx_cause_cf(uw, un, &t[i].o, &o, &on, &st, info, sizeof info);
        CHECK(rc == 1, "%s: rc %d (%s)", t[i].id, rc, info);
        CHECK(count_op(o, on, 251) == t[i].sw_after, "%s: %u switches left, want %u", t[i].id, count_op(o, on, 251), t[i].sw_after);
        uint32_t loops_hdr = 0;   /* header-test loops: OpLoopMerge directly followed by OpBranchConditional */
        for (size_t p = 5; p < on;) { uint32_t op = o[p] & 0xffffu, wc = o[p] >> 16; if (op == 246 && p + wc < on && (o[p + wc] & 0xffffu) == 250) loops_hdr++; p += wc; }
        CHECK(loops_hdr == t[i].loops_after, "%s: %u header-test loops left, want %u", t[i].id, loops_hdr, t[i].loops_after);
        if (t[i].min_cases_after) for (size_t p = 5; p < on;) { uint32_t op = o[p] & 0xffffu, wc = o[p] >> 16; if (op == 251) CHECK(wc <= 3u + t[i].min_cases_after * 2u + 1u, "%s: a switch kept %u words", t[i].id, wc); p += wc; }
        char tag[64];
        snprintf(tag, sizeof tag, "%s", t[i].id);
        CHECK(val(o, on, tag) != 0, "%s: spirv-val rejects the rewritten module", t[i].id);
        int pr = prune(o, on, &o2, &o2n);
        CHECK(pr == 1, "%s: prune rc %d", t[i].id, pr);
        CHECK(o2n < on, "%s: the prune did not shrink the module (%zu -> %zu words)", t[i].id, on, o2n);
        snprintf(tag, sizeof tag, "%s-pr", t[i].id);
        CHECK(val(o2, o2n, tag) != 0, "%s: spirv-val rejects the pruned module", t[i].id);
        printf("  %-6s %s | %zu B -> pruned %zu B\n", t[i].id, info, on * 4, o2n * 4);
        if (!strcmp(t[i].id, "LKALL")) prev_all = o2n;
        free(o), free(o2);
    }
    CHECK(prev_all * 4 < un * 4 * 3 / 4, "LKALL + prune must remove a real part of the module (%zu of %zu bytes left)", prev_all * 4, un * 4);
    /* nothing selected = not applicable */
    {
        lagfx_cause_cf_t none = { 0 };
        uint32_t *o = NULL;
        size_t on = 0;
        char info[200];
        CHECK(lagfx_cause_cf(uw, un, &none, &o, &on, NULL, info, sizeof info) == 0 && o == NULL, "an empty selection is not applicable");
        lagfx_cause_cf_t oob = { .sw_collapse_mask = 1u << 30 };
        CHECK(lagfx_cause_cf(uw, un, &oob, &o, &on, NULL, info, sizeof info) == 0, "an out-of-range switch ordinal changes nothing");
    }
    /* the fetch rewrites do not apply to a module with no SubpassData read */
    for (int mode = 1; mode <= 3; mode++) {
        uint32_t *o = NULL;
        size_t on = 0;
        char info[200];
        CHECK(lagfx_cause_fetch(uw, un, mode, 0, &o, &on, NULL, info, sizeof info) == 0 && o == NULL, "mode %d on a module without fetch reads: not applicable (%s)", mode, info);
    }
    return 0;
}

static int test_fetch(const uint32_t *fw, size_t fn) {
    uint32_t nsw, nlp, nrd = 0;
    CHECK(lagfx_cause_count(fw, fn, &nsw, &nlp, &nrd) == 1 && nrd == 2, "the pair translation must have 2 SubpassData reads, has %u", nrd);
    CHECK(count_subpass(fw, fn) == 1 && val(fw, fn, "pair") != 0, "pair translation: 1 SubpassData type, valid");
    uint32_t reads_before = count_op(fw, fn, 98);
    struct { const char *id; int mode; uint32_t mask; uint32_t reads_after, fetch_after, subpass_after; } t[] = {
        { "FBK", LAGFX_CAUSE_FETCH_CONST, 0, reads_before - 2, 0, 1 },
        { "FBK0", LAGFX_CAUSE_FETCH_CONST, 1, reads_before - 1, 0, 1 },
        { "FBK1", LAGFX_CAUSE_FETCH_CONST, 2, reads_before - 1, 0, 1 },
        { "FBKD", LAGFX_CAUSE_FETCH_CONST_DROP, 0, reads_before - 2, 0, 0 },
        { "FBS", LAGFX_CAUSE_FETCH_SAMPLED, 0, reads_before - 2, 2, 0 },
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        uint32_t *o = NULL;
        size_t on = 0;
        uint32_t nr = 0;
        char info[300];
        int rc = lagfx_cause_fetch(fw, fn, t[i].mode, t[i].mask, &o, &on, &nr, info, sizeof info);
        CHECK(rc == 1, "%s: rc %d (%s)", t[i].id, rc, info);
        CHECK(count_op(o, on, 98) == t[i].reads_after, "%s: %u OpImageRead left, want %u", t[i].id, count_op(o, on, 98), t[i].reads_after);
        CHECK(count_op(o, on, 95) == t[i].fetch_after, "%s: %u OpImageFetch, want %u", t[i].id, count_op(o, on, 95), t[i].fetch_after);
        CHECK(count_subpass(o, on) == t[i].subpass_after, "%s: SubpassData types %u, want %u", t[i].id, count_subpass(o, on), t[i].subpass_after);
        if (t[i].mode != LAGFX_CAUSE_FETCH_CONST) {   /* no InputAttachment capability, no InputAttachmentIndex decoration */
            uint32_t ia = 0, idx = 0;
            for (size_t p = 5; p < on; p += o[p] >> 16) { uint32_t op = o[p] & 0xffffu; if (op == 17 && o[p + 1] == 40) ia++; if (op == 71 && o[p + 2] == 43) idx++; }
            CHECK(ia == 0, "%s: OpCapability InputAttachment still present", t[i].id);
            if (t[i].mode == LAGFX_CAUSE_FETCH_CONST_DROP) CHECK(idx == 0, "%s: InputAttachmentIndex decoration of a removed variable still present", t[i].id);
        }
        CHECK(val(o, on, t[i].id) != 0, "%s: spirv-val rejects the rewritten module", t[i].id);
        CHECK(on < fn + 64 && on + 300 > fn, "%s: size changed by an implausible amount (%zu -> %zu words)", t[i].id, fn, on);
        printf("  %-5s %s | %zu B -> %zu B\n", t[i].id, info, fn * 4, on * 4);
        free(o);
    }
    uint32_t *o = NULL;
    size_t on = 0;
    char info[300];
    CHECK(lagfx_cause_fetch(fw, fn, LAGFX_CAUSE_FETCH_CONST_DROP, 1u, &o, &on, NULL, info, sizeof info) == 0 && o == NULL, "CONST_DROP with a partial read mask is refused");
    return 0;
}

typedef struct { char *buf; size_t n, cap; } cap_t;
static void emit(void *u, const char *l) { cap_t *c = u; size_t k = strlen(l) + 2; if (c->n + k >= c->cap) { c->cap = (c->n + k) * 2; c->buf = realloc(c->buf, c->cap); } c->n += (size_t)snprintf(c->buf + c->n, c->cap - c->n, "%s\n", l); }

static int test_ladder(const uint32_t *fw, size_t fn) {
    struct lagfx_vk_state *vk = NULL;
    lagfx_device_descriptor_t dd;
    memset(&dd, 0, sizeof dd);
    if (lagfx_vk_init(&vk, &dd) != LAGFX_OK || !vk || !vk->initialized) { printf("no usable Vulkan device: ladder part skipped\n"); return 0; }
    /* the layout and colour state the real pair needs: derived from the module itself */
    VkDescriptorSetLayoutBinding nb[LAGFX_LAYOUT_MAX_BINDINGS];
    const uint8_t *bl[1] = { (const uint8_t *)fw };
    const size_t ln[1] = { fn * 4 };
    uint32_t nn = 0;
    lagfx_layout_info_t li;
    CHECK(lagfx_layout_derive(bl, ln, 1, nb, LAGFX_LAYOUT_MAX_BINDINGS, &nn, &li) == LAGFX_OK && nn > 0, "layout derive");
    uint32_t nia = 0;
    for (uint32_t k = 0; k < nn; k++) nia += nb[k].descriptorType == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
    CHECK(nia == 2, "the pair has 2 input-attachment bindings, derived %u", nia);
    VkDescriptorSetLayout dsl;
    VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = nn, .pBindings = nb };
    CHECK(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &dsl) == VK_SUCCESS, "dsl");
    VkPipelineLayout pl;
    VkPipelineLayoutCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    CHECK(vkCreatePipelineLayout(vk->device, &pi, NULL, &pl) == VK_SUCCESS, "pl");
    lagfx_reduce_target_t tg;
    memset(&tg, 0, sizeof tg);
    tg.d0.color_format = VK_FORMAT_B8G8R8A8_UNORM, tg.d0.n_color = 1, tg.d0.masks_valid = 1, tg.d0.color_write_masks[0] = 0xf, tg.d0.color_write_mask = 0xf, tg.d0.blend_set = 1;
    tg.d0.vertex_entry_point = "main", tg.d0.fragment_entry_point = "main";
    tg.bind = nb, tg.nbind = nn, tg.fs_entry = "main";
    static cap_t c;
    lagfx_reduce_cfg_t cfg = { .fs = fw, .fs_bytes = fn * 4, .vs = NULL, .max_rows = 400, .dev = vk->device, .layout = pl, .emit = emit, .user = &c, .target = &tg, .groups = "vw", .timeout_ms = 0 };
    lagfx_reduce_result_t r;
    lagfx_pipeline_reduce_run(&cfg, &r);
    const char *must[] = { "row=R0 result=BUILT", "row=HF", "row=HT2 ", "row=HO", "row=SWK0 ", "row=SWK13 ", "row=SWH1 ", "row=SWH2 ", "row=SWN1 ", "row=SWN3 ", "row=LK0 ", "row=LK13 ", "row=LKH1 ", "row=LKALL ",
                           "row=FBK ", "row=FBK0 ", "row=FBK1 ", "row=FBKD ", "row=FBKDL ", "row=FBS ", "row=FBSR " };
    for (unsigned i = 0; i < sizeof must / sizeof must[0]; i++) CHECK(c.buf && strstr(c.buf, must[i]), "ladder log lacks '%s'\n%s", must[i], c.buf ? c.buf : "");
    CHECK(r.fail == 0 && r.crash == 0 && r.timeout == 0 && r.invalid == 0, "lavapipe: every v / w row builds (built %u fail %u crash %u invalid %u na %u)\n%s", r.built, r.fail, r.crash, r.invalid, r.na, c.buf);
    CHECK(r.built >= 60, "expected >= 60 built rows, got %u", r.built);
    for (const char *s = c.buf; (s = strstr(s, "row=")) != NULL; s++) {   /* the fetch rows with a layout flag must have run, not been n/a */
        if (!strncmp(s, "row=FBS ", 8) || !strncmp(s, "row=FBKDL ", 10) || !strncmp(s, "row=FBSR ", 9)) CHECK(!strncmp(strstr(s, "result=") + 7, "BUILT", 5), "row %.8s did not build:\n%.300s", s, s);
    }
    printf("ladder groups v + w on lavapipe: %u rows, %u built, %u n/a\n", r.rows, r.built, r.na);
    vkDestroyPipelineLayout(vk->device, pl, NULL);
    vkDestroyDescriptorSetLayout(vk->device, dsl, NULL);
    lagfx_vk_shutdown(vk);
    free(c.buf);
    return 0;
}

int main(void) {
    size_t un = 0, fn = 0;
    uint32_t *uw = translate_fs(NULL, "uber_a2xghfc_231501.air.bc", &un);
    CHECK(uw != NULL, "fixture uber_a2xghfc_231501 did not translate");
    uint32_t *fw = translate_fs("login_vfxxgb_vert.air.bc", "uber_a2xghfc_231501.air.bc", &fn);
    CHECK(fw != NULL, "fixture pair did not translate");
    if (test_cf(uw, un)) return 1;
    if (test_fetch(fw, fn)) return 1;
    if (test_ladder(fw, fn)) return 1;
    printf("spirv-val: %u module(s) checked%s\nspv cause OK\n", nval, have_val() ? "" : " (spirv-val not installed: structural checks only)");
    free(uw), free(fw);
    return 0;
}
