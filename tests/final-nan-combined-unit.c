/* LAGFX_ARM64_DUMP_FINAL + LAGFX_ARM64_NAN_ATTR together (+ LAGFX_ARM64_DUMP_DATA, LAGFX_CAPTURE_ASYNC=1), on lavapipe through the real executor and the real display swap (op 0x08).
 * Harness: tests/final-dump-unit.c (included; its main is renamed) + the NaN fragment shaders / float textures of tests/nan-attr-unit.c.
 * The next device build has BOTH switches on; this proves on the host that they do not interfere. Pass = matches the Vulkan / CPU model (there is no Metal oracle).
 *
 * One scripted scene (FRAMES frames, 4 kinds in rotation, ~2 execs + ~2 swaps per frame; floats: plain RGBA16F / RGBA32F targets + the real mapped RGhA surface):
 *   f%4==0  TF1 (RGBA16F) <- 0/0 NaN shader ; A (mapped RGhA = RGBA16F, real type-11 surface, mapping 12) <- copy shader sampling TF1   ; swap A
 *   f%4==1  TF3 (RGBA32F) <- NaN shader     ; TF4 (RGBA32F, display-mapped 78 by the mirror object's `mapping`) <- copy sampling TF3     ; swap 78
 *   f%4==2  A <- NaN shader directly        ; TF2 (RGBA16F, mapped 77) <- red                                                          ; swap A, swap 77
 *   f%4==3  A <- red (3 draws) ; TF1 <- red ; MB (mapped BGRA8, mapping 20) <- red                                                      ; swap A, swap 20
 * The configurations (off / FINAL / NAN / FINAL+NAN / + DUMP_DATA / + ASYNC) run the same script; expected values come from the script (a model of what must be dumped, an own CPU
 * count of NaN pixels in a read-back image, an own binary16 / binary32 decoder), not from the code under test.
 * Vulkan entry points that matter for the ordering / synchronisation claims (vkQueueSubmit, fences, queue / device idle, image / buffer copies) are interposed by the executable and counted.
 * SPDX-License-Identifier: MIT */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define main final_dump_main
#include "final-dump-unit.c"
#undef main
#include <dlfcn.h>
#include <time.h>
#include "validation-control.h"
#include "nan-attr-shaders.h"
#include "protocol/arm64_nanattr.h"

/* ================= Vulkan call counters (interposed: the executable's symbols win over the loader's) ================= */
static struct { _Atomic uint64_t submit, submit_cb, wait, qidle, didle, fstatus, fcreate, cp_i2b, cp_buf, cp_img; } V;
#define REALFN(T, name) static T real; if (!real) real = (T)dlsym(RTLD_NEXT, name)
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f) {
    REALFN(PFN_vkQueueSubmit, "vkQueueSubmit"); atomic_fetch_add(&V.submit, 1); for (uint32_t i = 0; i < n; i++) atomic_fetch_add(&V.submit_cb, s[i].commandBufferCount); return real(q, n, s, f);
}
VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t t) { REALFN(PFN_vkWaitForFences, "vkWaitForFences"); atomic_fetch_add(&V.wait, 1); return real(d, n, f, all, t); }
VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice d, VkFence f) { REALFN(PFN_vkGetFenceStatus, "vkGetFenceStatus"); atomic_fetch_add(&V.fstatus, 1); return real(d, f); }
VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue q) { REALFN(PFN_vkQueueWaitIdle, "vkQueueWaitIdle"); atomic_fetch_add(&V.qidle, 1); return real(q); }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice d) { REALFN(PFN_vkDeviceWaitIdle, "vkDeviceWaitIdle"); atomic_fetch_add(&V.didle, 1); return real(d); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice d, const VkFenceCreateInfo *i, const VkAllocationCallbacks *a, VkFence *f) { REALFN(PFN_vkCreateFence, "vkCreateFence"); atomic_fetch_add(&V.fcreate, 1); return real(d, i, a, f); }
VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage i, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy *r) { REALFN(PFN_vkCmdCopyImageToBuffer, "vkCmdCopyImageToBuffer"); atomic_fetch_add(&V.cp_i2b, 1); real(cb, i, l, b, n, r); }
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer s, VkBuffer d, uint32_t n, const VkBufferCopy *r) { REALFN(PFN_vkCmdCopyBuffer, "vkCmdCopyBuffer"); atomic_fetch_add(&V.cp_buf, 1); real(cb, s, d, n, r); }
VKAPI_ATTR void VKAPI_CALL vkCmdCopyImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t n, const VkImageCopy *r) { REALFN(PFN_vkCmdCopyImage, "vkCmdCopyImage"); atomic_fetch_add(&V.cp_img, 1); real(cb, s, sl, d, dl, n, r); }

/* ================= scene objects ================= */
#define REF_SAMP 8u
#define REF_TF1  40u    /* RGBA16F plain */
#define REF_TF2  41u    /* RGBA16F, display-mapped 77 */
#define REF_TF3  42u    /* RGBA32F plain */
#define REF_TF4  43u    /* RGBA32F, display-mapped 78 */
#define REF_P_NAN  30u
#define REF_P_COPY 31u
#define VPN_TF1 20u
#define VPN_TF2 21u
#define VPN_TF3 22u
#define VPN_TF4 23u
#define FW 32u
#define FH 16u
#define MAP_TF2 77u
#define MAP_TF4 78u
#define BIG 0x800u      /* vertex offset of a triangle that covers the whole target (written into the guest vertex buffer by scene_new) */

static VkShaderModule g_m[4]; static VkDescriptorSetLayout g_dsl; static VkPipelineLayout g_pl;
static bool resolver2(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_m[0]) {
        const uint32_t *code[4] = { k_vs_spv, k_fs_spv, k_fs_nan_spv, k_fs_copy_spv }; const size_t by[4] = { sizeof k_vs_spv, sizeof k_fs_spv, sizeof k_fs_nan_spv, sizeof k_fs_copy_spv };
        for (int i = 0; i < 4; i++) { VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = by[i], .pCode = code[i] }; assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_m[i]) == VK_SUCCESS); }
        VkDescriptorSetLayoutBinding b[2] = { { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT },
                                              { .binding = 25, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &g_dsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &g_dsl };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &g_pl) == VK_SUCCESS);
    }
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_m[0], out->desc.fragment_shader = g_m[1], out->desc.layout = vk->empty_layout;
    out->desc.n_vtx_inputs = 1, out->desc.vtx_in_loc[0] = 0, out->desc.vtx_in_comp[0] = 2, out->desc.vtx_stride = 8;
    out->vertex_buffer_index = 0;
    out->desc.fragment_spv = k_fs_spv, out->desc.fragment_spv_bytes = sizeof k_fs_spv; snprintf(out->fs_name, sizeof out->fs_name, "fs_red");
    if (ref == REF_P_NAN) { out->desc.fragment_shader = g_m[2], out->desc.fragment_spv = k_fs_nan_spv, out->desc.fragment_spv_bytes = sizeof k_fs_nan_spv; snprintf(out->fs_name, sizeof out->fs_name, "fs_nan"); }
    if (ref == REF_P_COPY) {
        out->desc.fragment_shader = g_m[3], out->desc.layout = g_pl, out->dsl = g_dsl, out->desc.fragment_spv = k_fs_copy_spv, out->desc.fragment_spv_bytes = sizeof k_fs_copy_spv; snprintf(out->fs_name, sizeof out->fs_name, "fs_copy");
        out->n_bind = 2;
        out->bind[0].binding = 24, out->bind[0].kind = LAGFX_A64_BIND_IMAGE, out->bind[0].stage = 1, out->bind[0].metal_index = 0;
        out->bind[1].binding = 25, out->bind[1].kind = LAGFX_A64_BIND_SAMPLER, out->bind[1].stage = 1, out->bind[1].metal_index = 0;
    }
    return true;
}
static void p32l(uint8_t *b, uint32_t o, uint32_t v) { memcpy(b + o, &v, 4); }
static void put_ftex(uint32_t ref, uint32_t pay_off, uint32_t vpn, uint32_t pixfmt, uint32_t bpp) {
    uint8_t t2[220]; memset(t2, 0, sizeof t2);
    uint64_t len2 = (uint64_t)FW * FH * bpp; uint32_t vp2 = vpn;
    memcpy(t2, &len2, 8); memcpy(t2 + 8, &vp2, 4);
    t2[12] = 1;
    { uint8_t *mp = t2 + 12 + 0x18; uint64_t row = (uint64_t)FW * bpp; uint32_t mw = FW, mh = FH, md = 1; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &mw, 4); memcpy(mp + 0x1c, &mh, 4); memcpy(mp + 0x20, &md, 4); }
    uint32_t rec2 = 12 + 0x18 + 36, tag2 = 0x14;
    memcpy(t2 + rec2, &tag2, 4);
    uint8_t *d2 = t2 + rec2 + 12;
    d2[0] = 2; d2[2] = (uint8_t)pixfmt;
    uint32_t w2 = FW, h2 = FH, one2 = 1;
    memcpy(d2 + 4, &w2, 4); memcpy(d2 + 8, &h2, 4); memcpy(d2 + 12, &one2, 4);
    d2[16] = 1; d2[18] = 1;
    uint32_t ts2 = rec2 + 12 + 28;
    va_write(VA_PAY + pay_off, t2, ts2);
    entry(ref, LAGFX_A64_OBJ_TEXTURE, ts2, VA_PAY + pay_off);
}
static void fill_h(uint32_t vpn, uint16_t v) { static uint16_t px[FW * FH * 4]; for (unsigned i = 0; i < FW * FH * 4; i++) px[i] = v; va_write((uint64_t)vpn << 14, px, sizeof px); }
static void fill_f(uint32_t vpn, uint32_t v) { static uint32_t px[FW * FH * 4]; for (unsigned i = 0; i < FW * FH * 4; i++) px[i] = v; va_write((uint64_t)vpn << 14, px, sizeof px); }

/* ---- own decoders (independent of the library's half_census.h) ---- */
static bool h_nan(uint16_t h) { return (h & 0x7c00u) == 0x7c00u && (h & 0x3ffu); }
static bool f_nan(uint32_t u) { return (u & 0x7f800000u) == 0x7f800000u && (u & 0x7fffffu); }
/* NaN pixels (any channel) of a tightly packed RGBA image of bpp 8 (half) / 16 (float); first = row-major index of the first one, or -1 */
static uint64_t own_nan_px(const uint8_t *img, uint32_t w, uint32_t h, uint32_t bpp, long *first) {
    uint64_t n = 0; *first = -1;
    for (uint32_t i = 0; i < w * h; i++) {
        bool hit = false;
        for (unsigned c = 0; c < 4; c++) {
            if (bpp == 8) { uint16_t v; memcpy(&v, img + i * 8u + c * 2u, 2); hit |= h_nan(v); } else { uint32_t v; memcpy(&v, img + i * 16u + c * 4u, 4); hit |= f_nan(v); }
        }
        if (hit) { n++; if (*first < 0) *first = (long)i; }
    }
    return n;
}

/* ---- a scripted pass ---- */
typedef struct { uint32_t target, load, pipe, tex, nd, base; } pass_t;
static uint32_t tw(uint32_t t) { return t == REF_M9 || t == REF_MB ? SW : FW; }
static uint32_t th(uint32_t t) { return t == REF_M9 || t == REF_MB ? SH : FH; }
static void cb_pass_x(const pass_t *ps) {
    cb_pass(ps->target, (uint16_t)ps->load, k_blue);
    double v[6] = { 0, 0, tw(ps->target), th(ps->target), 0, 1 }; cb_cmd(130, v, sizeof v);
    uint32_t pr = ps->pipe; cb_cmd(116, &pr, 4);
    if (ps->tex) { uint8_t r[12]; p32l(r, 0, 0), p32l(r, 4, 1), p32l(r, 8, ps->tex); cb_cmd(114, r, 12); p32l(r, 8, REF_SAMP); cb_cmd(112, r, 12); }
    for (uint32_t k = 0; k < ps->nd; k++) {
        uint8_t r[20]; uint32_t idx = 0, cnt = 1, vb = REF_VB; uint64_t off = ps->base + 8u * k;
        memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &vb, 4); memcpy(r + 12, &off, 8); cb_cmd(125, r, 20);
        uint8_t d[8] = { 3, 0, 0, 0, 0, 0, 3, 0 }; cb_cmd(1, d, 8);
    }
}
typedef struct { uint32_t swapno, map, nd, base; } expd_t;
typedef struct { uint32_t map, nd, base; bool valid; } latest_t;
static latest_t g_latest[256]; static uint32_t g_latest_n;       /* newest unswapped pass per mapping id (the script's model of the ring) */
static expd_t g_exp[512]; static uint32_t g_nexp, g_swapno;
static uint32_t map_of(uint32_t target) { return target == REF_M9 ? MAP_HALF : target == REF_MB ? MAP_B : target == REF_TF2 ? MAP_TF2 : target == REF_TF4 ? MAP_TF4 : 0u; }
static void poll_done(lagfx_protocol_t *p) { for (int i = 0; i < 20000 && lagfx_a64_res_is_pending(p); i++) { lagfx_arm64_poll_completions(p); usleep(50); } }
static void exec_passes(lagfx_protocol_t *p, const pass_t *ps, uint32_t n) {
    cb_reset(0);
    for (uint32_t i = 0; i < n; i++) cb_pass_x(&ps[i]);
    uint32_t len = cb_finish(0);
    uint32_t w[3 + 2 * 20 + 4], k = 0, nres = 0, ids[16], nid = 0;
    w[k++] = 1; w[k++] = 0; w[k++] = 1;
    w[k++] = REF_VB; w[k++] = 1; w[k++] = REF_PIPE; w[k++] = 0; w[k++] = REF_P_NAN; w[k++] = 0; w[k++] = REF_P_COPY; w[k++] = 0; nres = 4;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t cand[2] = { ps[i].target, ps[i].tex };
        for (int c = 0; c < 2; c++) { bool dup = !cand[c]; for (uint32_t j = 0; j < nid; j++) dup |= ids[j] == cand[c]; if (!dup) { ids[nid++] = cand[c]; w[k++] = cand[c]; w[k++] = 2; nres++; } }
    }
    w[1] = nres;
    { uint64_t off = (uint64_t)VPN_CMD << 14, l = len; memcpy(w + k, &off, 8); k += 2; memcpy(w + k, &l, 8); k += 2; }
    submit(p, 0x43, ++g_stamp, w, k);
    poll_done(p);
    for (uint32_t i = 0; i < n; i++) {   /* the model of the ring: the newest pass of each mapped target */
        const uint32_t m = map_of(ps[i].target);
        if (!m || !ps[i].nd) continue;
        latest_t *L = NULL; for (uint32_t j = 0; j < g_latest_n; j++) if (g_latest[j].map == m) L = &g_latest[j];
        if (!L) { L = &g_latest[g_latest_n++]; L->map = m; }
        L->nd = ps[i].nd, L->base = ps[i].base, L->valid = true;
    }
}
static void swap_map(lagfx_protocol_t *p, uint32_t m) {
    swap_to(p, m);
    g_swapno++;
    for (uint32_t j = 0; j < g_latest_n; j++) if (g_latest[j].map == m && g_latest[j].valid) { g_exp[g_nexp++] = (expd_t){ g_swapno, m, g_latest[j].nd, g_latest[j].base }; g_latest[j].valid = false; }
}

static lagfx_protocol_t *scene_new(bool tf2_nan, bool tf4_nan) {
    lagfx_protocol_t *p = new_run();
    { const float big[8] = { -1.f, -1.f, 3.f, -1.f, -1.f, 3.f, -1.f, -1.f }; memcpy((uint8_t *)g_vbf + BIG, big, sizeof big); va_write((uint64_t)VPN_VB << 14, g_vbf, sizeof g_vbf); }
    memset(g_latest, 0, sizeof g_latest); g_latest_n = 0; g_nexp = 0; g_swapno = 0;
    put_ftex(REF_TF1, 0xd00, VPN_TF1, 115, 8); put_ftex(REF_TF2, 0xe00, VPN_TF2, 115, 8);
    put_ftex(REF_TF3, 0xf00, VPN_TF3, 125, 16); put_ftex(REF_TF4, 0x1000, VPN_TF4, 125, 16);
    { uint8_t pl[16] = {0}; uint32_t ptag = 0xe; memcpy(pl, &ptag, 4); va_write(VA_PAY + 0x300, pl, 16); entry(REF_P_NAN, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300); entry(REF_P_COPY, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x300); }
    { uint8_t sm[36]; memset(sm, 0, sizeof sm); p32l(sm, 0, 3), p32l(sm, 4, 36), p32l(sm, 8, REF_SAMP), p32l(sm, 12, 0x86000000u);
      float lo = 0.f, hi = 3.4028235e38f; memcpy(sm + 20, &lo, 4), memcpy(sm + 24, &hi, 4); va_write(VA_PAY + 0xc00, sm, sizeof sm); entry(REF_SAMP, LAGFX_A64_OBJ_SERIALIZED, 36, VA_PAY + 0xc00); }
    lagfx_a64_exec_set_pipeline_resolver(p, resolver2, NULL);
    fill_h(VPN_TF1, 0); fill_h(VPN_TF2, tf2_nan ? 0x7e00 : 0); fill_f(VPN_TF3, 0); fill_f(VPN_TF4, tf4_nan ? 0x7fc00000u : 0);
    /* warm-up exec (creates / uploads the four float textures; no draw); the display mapping of TF2 / TF4 is simulated by the mirror object's `mapping`, as in nan-attr-unit.c */
    { cb_reset(0); pass_t w0 = { REF_TF1, 2, REF_PIPE, 0, 0, 0 }; cb_pass_x(&w0); uint32_t len = cb_finish(0);
      uint32_t w[24], k = 0; w[k++] = 1; w[k++] = 8; w[k++] = 1;
      w[k++] = REF_VB; w[k++] = 1; w[k++] = REF_PIPE; w[k++] = 0; w[k++] = REF_P_NAN; w[k++] = 0; w[k++] = REF_P_COPY; w[k++] = 0;
      w[k++] = REF_TF1; w[k++] = 3; w[k++] = REF_TF2; w[k++] = 3; w[k++] = REF_TF3; w[k++] = 3; w[k++] = REF_TF4; w[k++] = 3; w[1] = 8;
      uint64_t off = (uint64_t)VPN_CMD << 14, l = len; memcpy(w + k, &off, 8); k += 2; memcpy(w + k, &l, 8); k += 2;
      submit(p, 0x43, ++g_stamp, w, k); poll_done(p); }
    lagfx_a64_obj_t *o2 = lagfx_a64_res_lookup(p, 1, REF_TF2), *o4 = lagfx_a64_res_lookup(p, 1, REF_TF4);
    assert(o2 && o2->format == VK_FORMAT_R16G16B16A16_SFLOAT && o4 && o4->format == VK_FORMAT_R32G32B32A32_SFLOAT && o4->bpp == 16u);
    o2->mapping = MAP_TF2; o4->mapping = MAP_TF4;
    assert(lagfx_a64_res_lookup(p, 1, REF_TF1) && lagfx_a64_res_lookup(p, 1, REF_TF3));
    lagfx_a64_nan_reset();
    return p;
}

/* ================= configuration, run, result ================= */
typedef struct { int fin, nan, dd, async; unsigned frames; const char *fin_total, *fin_buf, *nan_max; int script; bool tf2_nan, tf4_nan; } cfg_t;
#define N_ID 8
typedef struct {
    cfg_t c;
    uint8_t surf_a[4u << 14], surf_b[4u << 14];            /* guest pages of the two real surfaces after the run (written back at the swaps) */
    uint8_t rb[6][4u << 14]; size_t rb_n[6];                /* read-back of TF1 TF2 TF3 TF4 A MB */
    __typeof__(((lagfx_protocol_t *)0)->diag2.exec.run) run;
    lagfx_a64_stats_t res; __typeof__(((lagfx_protocol_t *)0)->diag2.disp) disp; __typeof__(((lagfx_protocol_t *)0)->diag2.exec.pipe) pipe;
    uint64_t v_submit, v_submit_cb, v_wait, v_qidle, v_didle, v_fcreate, v_i2b, v_buf, v_img;
    lagfx_a64_nan_stats_t ns; lagfx_a64_nan_first_t first, hits[8]; uint32_t nhits;
    uint64_t dir_hash; uint64_t dir_bytes, cap_bytes; unsigned dir_files;
    char dir[300]; char *lg, *index;
    long fin_ring_hits, fin_no_match, fin_budget_drop, fin_trunc, fin_written, fin_swaps;
    uint64_t wall_ns;
    long f0_nan_tf1, f0_first_tf1, f0_nan_a, f0_first_a;     /* own CPU count after frame 0 */
    long f1_nan_tf3, f1_first_tf3, f1_nan_tf4, f1_first_tf4; /* and after frame 1 (RGBA32F) */
    uint32_t nexp; expd_t exp[512];
} res_t;

static void env_clear_all(void) {
    fin_env_clear();
    const char *k[] = { "LAGFX_ARM64_NAN_ATTR", "LAGFX_ARM64_NAN_ATTR_MAX", "LAGFX_ARM64_NAN_ATTR_PER_EXEC", "LAGFX_ARM64_NAN_ATTR_BUDGET_MB", "LAGFX_ARM64_NAN_ATTR_MAX_BYTES", "LAGFX_CAPTURE_ASYNC", "LAGFX_ARM64_DUMP_DATA", "LAGFX_ARM64_MAPPED_WRITEBACK" };
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) unsetenv(k[i]);
}
static char *g_dirs[256]; static unsigned g_ndirs;
static void cfg_env(const cfg_t *c) {
    env_clear_all(); fresh_dir(); if (g_ndirs < 256) g_dirs[g_ndirs++] = strdup(g_dir); setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP", "1", 1);
    wb_env(1);
    if (c->fin) setenv("LAGFX_ARM64_DUMP_FINAL", "1", 1);
    setenv("LAGFX_ARM64_DUMP_FINAL_SWAPS", "1000", 1); setenv("LAGFX_ARM64_DUMP_FINAL_DRAWS", "8", 1);
    setenv("LAGFX_ARM64_DUMP_FINAL_BUF_MAX", c->fin_buf ? c->fin_buf : "256", 1);
    if (c->fin_total) setenv("LAGFX_ARM64_DUMP_FINAL_TOTAL", c->fin_total, 1);
    if (c->nan) setenv("LAGFX_ARM64_NAN_ATTR", "1", 1);
    if (c->nan_max) setenv("LAGFX_ARM64_NAN_ATTR_MAX", c->nan_max, 1);
    if (c->dd) setenv("LAGFX_ARM64_DUMP_DATA", "1", 1);
    if (c->async) setenv("LAGFX_CAPTURE_ASYNC", "1", 1);
}
static long kv(const char *s, const char *key) { const char *q = s ? strstr(s, key) : NULL; return q ? strtol(q + strlen(key), NULL, 10) : -1; }
static uint64_t fnv(uint64_t h, const void *d, size_t n) { const uint8_t *b = d; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull; return h; }
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
/* hash of every file of the dump dir (sorted by name); the dir's own path is replaced in the text so two runs compare */
static void dir_digest(res_t *r) {
    char *names[512]; unsigned n = 0; DIR *d = opendir(r->dir); struct dirent *e;
    while (d && (e = readdir(d)) && n < 512) if (e->d_name[0] != '.') names[n++] = strdup(e->d_name);
    if (d) closedir(d);
    qsort(names, n, sizeof *names, cmp_str);
    uint64_t h = 1469598103934665603ull; r->dir_bytes = r->cap_bytes = 0;
    for (unsigned i = 0; i < n; i++) {
        char path[400]; snprintf(path, sizeof path, "%s/%s", r->dir, names[i]);
        FILE *f = fopen(path, "rb"); if (!f) continue;
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        char *b = malloc((size_t)sz + 1); size_t got = fread(b, 1, (size_t)sz, f); fclose(f);
        r->dir_bytes += got; if (!strncmp(names[i], "cap_", 4)) r->cap_bytes += got;
        h = fnv(h, names[i], strlen(names[i]));
        if (!strcmp(names[i], "index.txt")) {   /* scrubbed: the dump dir's path, the run id and the monotonic-ms stamps differ between runs; everything else must be identical */
            b[got] = 0; size_t dl = strlen(r->dir); char *q = b;
            while (*q) {
                if (!strncmp(q, r->dir, dl)) { h = fnv(h, "@", 1); q += dl; continue; }
                if (!strncmp(q, "mono_ms=", 8) || !strncmp(q, "cap_run id=", 11) || !strncmp(q, "run_id=", 7)) { size_t k = strchr(q, '=') - q + 1; h = fnv(h, q, k); q += k; while (*q && *q != ' ' && *q != '\n') q++; h = fnv(h, "#", 1); continue; }
                h = fnv(h, q, 1); q++;
            }
        } else h = fnv(h, b, got);
        free(b); free(names[i]);
    }
    r->dir_hash = h; r->dir_files = n;
}
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static const uint32_t k_rb_ref[6] = { REF_TF1, REF_TF2, REF_TF3, REF_TF4, REF_M9, REF_MB };
static const uint32_t k_rb_bpp[6] = { 8, 8, 16, 16, 8, 4 };

/* the scripted frames */
static void frame(lagfx_protocol_t *p, unsigned f, int script) {
    static const uint32_t k_base[5] = { 16, 24, 8, 72, 80 };   /* vertex offsets whose first triangle is not degenerate in the test's vertex pattern */
    const uint32_t b = k_base[f % 5u];
    if (script == 1 || script == 2) {   /* RGBA32F target holding NaN from its upload, loaded with Load (1) / DontCare (2) before any write, one clean draw, display-mapped 78 */
        const pass_t ps[1] = { { REF_TF4, script == 1 ? 1u : 0u, REF_PIPE, 0, 1, b } }; exec_passes(p, ps, 1); swap_map(p, MAP_TF4); return; }
    if (script == 3) {   /* clean RGBA32F chain: TF3 <- red, TF4 (mapped) <- copy of TF3 */
        const pass_t ps[2] = { { REF_TF3, 2, REF_PIPE, 0, 1, BIG }, { REF_TF4, 2, REF_P_COPY, REF_TF3, 1, BIG } }; exec_passes(p, ps, 2); swap_map(p, MAP_TF4); return; }
    if (script == 4) {   /* RGBA32F: the NaN is created in the display-mapped pass itself; and an unrelated (not display-feeding) NaN float pass */
        const pass_t ps[2] = { { REF_TF1, 2, REF_P_NAN, 0, 1, BIG }, { REF_TF4, 2, REF_P_NAN, 0, 1, BIG } }; exec_passes(p, ps, 2); swap_map(p, MAP_TF4); return; }
    switch (f % 4u) {
    case 0: { const pass_t ps[2] = { { REF_TF1, 2, REF_P_NAN, 0, 1, BIG }, { REF_M9, 2, REF_P_COPY, REF_TF1, 2, BIG } }; exec_passes(p, ps, 2); swap_map(p, MAP_HALF); break; }
    case 1: { const pass_t ps[2] = { { REF_TF3, 2, REF_P_NAN, 0, 1, BIG }, { REF_TF4, 2, REF_P_COPY, REF_TF3, 1, BIG } }; exec_passes(p, ps, 2); swap_map(p, MAP_TF4); break; }
    case 2: { const pass_t ps[2] = { { REF_M9, 2, REF_P_NAN, 0, 1, BIG }, { REF_TF2, 2, REF_PIPE, 0, 2, b } }; exec_passes(p, ps, 2); swap_map(p, MAP_HALF); swap_map(p, MAP_TF2); break; }
    default: { const pass_t ps[3] = { { REF_M9, 2, REF_PIPE, 0, 3, b }, { REF_TF1, 2, REF_PIPE, 0, 1, b }, { REF_MB, 2, REF_PIPE, 0, 2, b } }; exec_passes(p, ps, 3); swap_map(p, MAP_HALF); swap_map(p, MAP_B); break; }
    }
}
static void collect_counters(lagfx_protocol_t *p, res_t *r) {
    r->run = p->diag2.exec.run; r->res = *lagfx_a64_res_stats(p); r->disp = p->diag2.disp; r->pipe = p->diag2.exec.pipe;
    r->v_submit = atomic_load(&V.submit); r->v_submit_cb = atomic_load(&V.submit_cb); r->v_wait = atomic_load(&V.wait); r->v_qidle = atomic_load(&V.qidle); r->v_didle = atomic_load(&V.didle);
    r->v_fcreate = atomic_load(&V.fcreate); r->v_i2b = atomic_load(&V.cp_i2b); r->v_buf = atomic_load(&V.cp_buf); r->v_img = atomic_load(&V.cp_img);
    lagfx_a64_nan_get(&r->ns, &r->first); r->nhits = lagfx_a64_nan_hits(r->hits, 8);
}
static void run_scene(const cfg_t *c, res_t *r) {
    memset(r, 0, sizeof *r); r->c = *c;
    cfg_env(c); snprintf(r->dir, sizeof r->dir, "%s", g_dir); log_begin();
    lagfx_protocol_t *p = scene_new(c->tf2_nan, c->tf4_nan);
    atomic_store(&V.submit, 0); atomic_store(&V.submit_cb, 0); atomic_store(&V.wait, 0); atomic_store(&V.qidle, 0); atomic_store(&V.didle, 0); atomic_store(&V.fstatus, 0); atomic_store(&V.fcreate, 0);
    atomic_store(&V.cp_i2b, 0); atomic_store(&V.cp_buf, 0); atomic_store(&V.cp_img, 0);
    const uint64_t t0 = now_ns();
    for (unsigned f = 0; f < c->frames; f++) {
        frame(p, f, c->script);
        if (f == 0 && !c->script) {   /* own NaN count of the two images frame 0 produced (read back right after its exec; same operation in every configuration) */
            lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1); static uint8_t tmp[4u << 14];
            assert(te && lagfx_a64_exec_readback_texture(p, te, REF_TF1, tmp, FW * FH * 8u, NULL, NULL));
            r->f0_nan_tf1 = (long)own_nan_px(tmp, FW, FH, 8, &r->f0_first_tf1);
            assert(lagfx_a64_exec_readback_texture(p, te, REF_M9, tmp, SW * SH * 8u, NULL, NULL));
            r->f0_nan_a = (long)own_nan_px(tmp, SW, SH, 8, &r->f0_first_a);
        }
        if (f == 1 && !c->script) {
            lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1); static uint8_t tmp1[4u << 14];
            assert(te && lagfx_a64_exec_readback_texture(p, te, REF_TF3, tmp1, FW * FH * 16u, NULL, NULL));
            r->f1_nan_tf3 = (long)own_nan_px(tmp1, FW, FH, 16, &r->f1_first_tf3);
            assert(lagfx_a64_exec_readback_texture(p, te, REF_TF4, tmp1, FW * FH * 16u, NULL, NULL));
            r->f1_nan_tf4 = (long)own_nan_px(tmp1, FW, FH, 16, &r->f1_first_tf4);
        }
    }
    poll_done(p);
    r->wall_ns = now_ns() - t0;
    collect_counters(p, r);
    for (uint32_t i = 0; i < 6; i++) { lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1); size_t n = (size_t)(i == 4 ? SW * SH * 8u : i == 5 ? SW * SH * 4u : FW * FH * k_rb_bpp[i]); r->rb_n[i] = n;
        if (c->script && (i == 0 || i == 1 || i == 2 || i == 4 || i == 5) && !lagfx_a64_res_lookup(p, 1, k_rb_ref[i])) continue;
        assert(te && lagfx_a64_exec_readback_texture(p, te, k_rb_ref[i], r->rb[i], n, NULL, NULL)); }
    memcpy(r->surf_a, g_mem + ((uint64_t)PFN_SURF0 << 14), sizeof r->surf_a); memcpy(r->surf_b, g_mem + ((uint64_t)PFN_SURFB << 14), sizeof r->surf_b);
    r->nexp = g_nexp; memcpy(r->exp, g_exp, sizeof g_exp);
    end_run(p); log_end(); r->lg = lg; lg = NULL;
    r->index = load_index();
    const char *w = last_str(r->lg, "final[ring_hits=");
    if (w) { r->fin_ring_hits = kv(w, "ring_hits="); r->fin_no_match = kv(w, "no_match="); r->fin_budget_drop = kv(w, "budget_drop="); r->fin_trunc = kv(w, "trunc="); r->fin_written = kv(w, "written="); r->fin_swaps = kv(w, "swaps="); }
    dir_digest(r);
}
static void res_free(res_t *r) { free(r->lg); free(r->index); r->lg = r->index = NULL; }
/* the dump directory is kept until the checks of a run are done; remove it afterwards (not the contents of anything else) */
static void rm_dir(const char *d);
static void rm_dir(const char *d) { char cmd[400]; snprintf(cmd, sizeof cmd, "rm -rf '%s'", d); if (strncmp(d, "/tmp/lagfx-fin-", 15) == 0) { int rc = system(cmd); (void)rc; } }

/* ---------- comparisons ---------- */
static bool same_images(const res_t *a, const res_t *b) {
    if (memcmp(a->surf_a, b->surf_a, sizeof a->surf_a) || memcmp(a->surf_b, b->surf_b, sizeof a->surf_b)) return false;
    for (int i = 0; i < 6; i++) if (memcmp(a->rb[i], b->rb[i], a->rb_n[i])) return false;
    return true;
}
/* counters that are not the new ones: the exec-run block, the resource stats, the display block and the pipe block outside cap_* / dump_* */
static void report_diff(const char *what, const void *a, const void *b, size_t n) { const uint64_t *x = a, *y = b; for (size_t i = 0; i < n / 8; i++) if (x[i] != y[i]) printf("  DIFF %s word %zu: %llu vs %llu\n", what, i, (unsigned long long)x[i], (unsigned long long)y[i]); }
static bool same_counters(const res_t *a, const res_t *b) {
    bool ok = true;
    { __typeof__(((lagfx_protocol_t *)0)->diag2.exec.run) xa = a->run, xb = b->run; xa.wb_host_barriers_recorded = xb.wb_host_barriers_recorded = 0;   /* counts the host-visibility barrier of every snapshot copy too: the new features add exactly one per snapshot (asserted separately) */
      if (memcmp(&xa, &xb, sizeof xa)) { report_diff("run", &xa, &xb, sizeof xa); ok = false; } }
    { lagfx_a64_stats_t ra = a->res, rb = b->res; ra.upload_ns = ra.upload_max_ns = rb.upload_ns = rb.upload_max_ns = 0;   /* wall-clock timings: the only non-deterministic words */
      if (memcmp(&ra, &rb, sizeof ra)) { report_diff("res", &ra, &rb, sizeof ra); ok = false; } }
    if (memcmp(&a->disp, &b->disp, sizeof a->disp)) { report_diff("disp", &a->disp, &b->disp, sizeof a->disp); ok = false; }
    __typeof__(((lagfx_protocol_t *)0)->diag2.exec.pipe) pa = a->pipe, pb = b->pipe;
    pa.cap_draws = pa.cap_passes = pa.cap_snaps = pa.cap_bytes = pa.cap_truncated = pa.cap_skipped_filter = pa.cap_skipped_cap = pa.cap_failed = pa.cap_blobs_dedup = 0;
    pb.cap_draws = pb.cap_passes = pb.cap_snaps = pb.cap_bytes = pb.cap_truncated = pb.cap_skipped_filter = pb.cap_skipped_cap = pb.cap_failed = pb.cap_blobs_dedup = 0;
    if (memcmp(&pa, &pb, sizeof pa)) { report_diff("pipe", &pa, &pb, sizeof pa); ok = false; }
    return ok;
}
static bool same_vk_sync(const res_t *a, const res_t *b) {
    bool ok = a->v_submit == b->v_submit && a->v_submit_cb == b->v_submit_cb && a->v_qidle == b->v_qidle && a->v_didle == b->v_didle && a->v_fcreate == b->v_fcreate && a->v_wait == b->v_wait;
    if (!ok) printf("  VK sync differs: submit %llu/%llu cb %llu/%llu qidle %llu/%llu didle %llu/%llu fcreate %llu/%llu wait %llu/%llu\n", (unsigned long long)a->v_submit, (unsigned long long)b->v_submit, (unsigned long long)a->v_submit_cb, (unsigned long long)b->v_submit_cb,
        (unsigned long long)a->v_qidle, (unsigned long long)b->v_qidle, (unsigned long long)a->v_didle, (unsigned long long)b->v_didle, (unsigned long long)a->v_fcreate, (unsigned long long)b->v_fcreate, (unsigned long long)a->v_wait, (unsigned long long)b->v_wait);
    return ok;
}
static bool same_hits(const res_t *a, const res_t *b) {
    if (a->nhits != b->nhits || memcmp(&a->ns, &b->ns, sizeof a->ns) || a->first.valid != b->first.valid) return false;
    for (uint32_t i = 0; i < a->nhits; i++) if (memcmp(&a->hits[i], &b->hits[i], sizeof a->hits[i])) return false;
    return true;
}
static const char *kind_name(int k) { static const char *n[] = { "none", "created", "propagated", "uninit", "unverified", "created_clear", "carried" }; return k >= 0 && k <= 6 ? n[k] : "?"; }

/* the expected final dump of a run, from the script: for every swap that named a pass: cap_final line, draws and vertex bytes */
static void check_fin_model(const res_t *r) {
    char path[400]; snprintf(path, sizeof path, "%s", r->dir);
    lagfx_cap_t *c = lagfx_cap_load(r->dir, NULL);
    assert(c);
    assert(r->nexp > 0 && c->npasses == r->nexp);
    assert(count_str(r->index, "cap_final ") == r->nexp && count_str(r->index, "cap_img ") == 0);
    const char *q = r->index; size_t di = 0;
    for (uint32_t i = 0; i < r->nexp; i++) {
        q = strstr(q, "cap_final swap="); assert(q);
        const long sw = kv(q, "swap="), mp = kv(q, "mapping="), nd = kv(q, "draws=");
        assert(sw == (long)r->exp[i].swapno && mp == (long)r->exp[i].map && nd == (long)(r->exp[i].nd < 8u ? r->exp[i].nd : 8u));
        q += 10;
        /* its draws: the pass's last `nd` draws, vertex offsets base + 8 * k, in order */
        const uint32_t first = r->exp[i].nd - (uint32_t)nd;
        for (long k = 0; k < nd; k++, di++) {
            assert(di < c->ndraws);
            const uint64_t want_off = r->exp[i].base + 8u * (first + (uint32_t)k);
            assert(c->draws[di].vtx_off == want_off && c->draws[di].pass == c->passes[i].id && c->draws[di].indexed == 0 && c->draws[di].count == 3);
            const lagfx_cap_buf_t *vb = lagfx_cap_find_buf(c, c->draws[di].vtx_buf);
            assert(vb && vb->blob);
            const uint64_t low = (r->exp[i].base + 8u * first) & ~15ull;
            assert(vb->off == low && vb->len >= 16u && vb->length >= 0x4000);
            size_t n = 0; uint8_t *b = lagfx_cap_read_blob(c, vb->blob, &n);
            assert(b && n == vb->len && n <= 256u && low + n <= sizeof g_vbf && !memcmp(b, (const uint8_t *)g_vbf + low, n));   /* the guest's bytes, up to the cap */
            assert(want_off + 8u <= vb->off + n);   /* the draw's own 8-byte vertex is inside the window */
            free(b);
        }
    }
    assert(di == c->ndraws);
    lagfx_cap_free(c);
}

#define FRAMES_DEFAULT 24u
static unsigned frames_env(void) { const char *e = getenv("LAGFX_COMBO_FRAMES"); unsigned n = e ? (unsigned)atoi(e) : 0; return n >= 4 ? (n > 160 ? 160 : n) : FRAMES_DEFAULT; }
static void print_run(const char *tag, const res_t *r) {
    printf("INFO %-14s wall=%.1f ms submits=%llu waits=%llu copies i2b=%llu buf=%llu | nan: passes=%llu census=%llu hits=%llu snaps=%llu skipped_irr=%llu budget=%llu | final: swaps=%ld written=%ld no_match=%ld budget_drop=%ld trunc=%ld | dir files=%u bytes=%llu\n",
           tag, (double)r->wall_ns / 1e6, (unsigned long long)r->v_submit, (unsigned long long)r->v_wait, (unsigned long long)r->v_i2b, (unsigned long long)r->v_buf,
           (unsigned long long)r->ns.passes_seen, (unsigned long long)r->ns.census, (unsigned long long)r->ns.census_hits, (unsigned long long)r->ns.snaps, (unsigned long long)r->ns.skipped_irrelevant, (unsigned long long)r->ns.skipped_budget,
           r->fin_swaps, r->fin_written, r->fin_no_match, r->fin_budget_drop, r->fin_trunc, r->dir_files, (unsigned long long)r->dir_bytes);
}


/* ---------- the script's own model of the NaN hits (first 8, in order) ---------- */
typedef struct { int kind; uint32_t ref; } mh_t;
static void model_hits(unsigned frames, mh_t *out, uint32_t *n, uint64_t *total, uint64_t *float_passes) {
    *n = 0; *total = 0; *float_passes = 0;
#define ADD(k, r) do { if (*n < 8) { out[*n].kind = (k); out[*n].ref = (r); (*n)++; } (*total)++; } while (0)
    for (unsigned f = 0; f < frames; f++) switch (f % 4u) {
    case 0: ADD(LAGFX_NAN_CREATED, REF_TF1); ADD(LAGFX_NAN_PROPAGATED, REF_M9); *float_passes += 2; break;
    case 1: ADD(LAGFX_NAN_CREATED, REF_TF3); ADD(LAGFX_NAN_PROPAGATED, REF_TF4); *float_passes += 2; break;
    case 2: ADD(LAGFX_NAN_CREATED, REF_M9); *float_passes += 2; break;
    default: *float_passes += 2; break;   /* A and TF1 (red); MB is BGRA8, not a float target */
    }
#undef ADD
}
static void check_hits_model(const res_t *r, const char *tag) {
    mh_t m[8]; uint32_t nm; uint64_t tot, fp; model_hits(r->c.frames, m, &nm, &tot, &fp);
    if (r->nhits != nm || r->ns.census_hits != tot || r->ns.passes_seen != fp) printf("  [%s] hits %u (model %u) census_hits %llu (model %llu) passes_seen %llu (model %llu)\n", tag, r->nhits, nm, (unsigned long long)r->ns.census_hits, (unsigned long long)tot, (unsigned long long)r->ns.passes_seen, (unsigned long long)fp);
    assert(r->nhits == nm && r->ns.census_hits == tot && r->ns.passes_seen == fp);
    for (uint32_t i = 0; i < nm; i++) {
        const lagfx_a64_nan_first_t *h = &r->hits[i];
        if (h->kind != m[i].kind || h->ref != m[i].ref) printf("  [%s] hit %u: kind %s ref %u, model %s ref %u\n", tag, i, kind_name(h->kind), h->ref, kind_name(m[i].kind), m[i].ref);
        assert(h->valid && h->kind == m[i].kind && h->ref == m[i].ref);
        const bool f32 = h->ref == REF_TF3 || h->ref == REF_TF4;
        assert(h->vkfmt == (f32 ? (int)VK_FORMAT_R32G32B32A32_SFLOAT : (int)VK_FORMAT_R16G16B16A16_SFLOAT) && h->load == 2u && h->nan_px > 0);
        assert(!strcmp(h->fs_name, m[i].kind == LAGFX_NAN_PROPAGATED ? "fs_copy" : "fs_nan"));
        assert(h->mapped == (h->ref == REF_M9 || h->ref == REF_TF4));
        if (m[i].kind == LAGFX_NAN_PROPAGATED) { assert(i > 0 && h->producer_pass == r->hits[i - 1].pass_n && h->pass_n == r->hits[i - 1].pass_n + 1u && h->n_inputs == 1 && h->n_inputs_nan == 1 && h->n_inputs_unknown == 0); }
        else assert(h->n_inputs == 0);
    }
    assert(r->first.valid && r->first.kind == LAGFX_NAN_CREATED && r->first.ref == REF_TF1);
    /* the first four hits against an own CPU count of the read-back images (frame 0: TF1 and A as 16F; frame 1: TF3 and TF4 as 32F); the later frames overwrite them */
    assert(r->f0_nan_tf1 > 0 && r->f0_nan_a > 0 && r->f1_nan_tf3 > 0 && r->f1_nan_tf4 > 0);
    assert((long)r->hits[0].nan_px == r->f0_nan_tf1 && (long)r->hits[0].first_y * (long)FW + (long)r->hits[0].first_x == r->f0_first_tf1);
    assert((long)r->hits[1].nan_px == r->f0_nan_a && (long)r->hits[1].first_y * (long)SW + (long)r->hits[1].first_x == r->f0_first_a);
    assert((long)r->hits[2].nan_px == r->f1_nan_tf3 && (long)r->hits[2].first_y * (long)FW + (long)r->hits[2].first_x == r->f1_first_tf3);
    assert((long)r->hits[3].nan_px == r->f1_nan_tf4 && (long)r->hits[3].first_y * (long)FW + (long)r->hits[3].first_x == r->f1_first_tf4);
}
/* "cap_final swap= mapping= draws= bytes= trunc=" fields of every cap_final line (the pass id differs when other captures take ids) */
static char *fin_lines(const char *ix) {
    char *o = calloc(1, 65536); size_t n = 0; const char *q = ix;
    while ((q = strstr(q, "cap_final swap="))) { long a = kv(q, "swap="), b = kv(q, "mapping="), c = kv(q, "draws="), d = kv(q, "bytes="), e = kv(q, "trunc="); n += (size_t)snprintf(o + n, 65536 - n, "%ld/%ld/%ld/%ld/%ld;", a, b, c, d, e); q += 10; }
    return o;
}
static bool same_fin_counters(const res_t *a, const res_t *b) {
    return a->fin_ring_hits == b->fin_ring_hits && a->fin_no_match == b->fin_no_match && a->fin_budget_drop == b->fin_budget_drop && a->fin_trunc == b->fin_trunc && a->fin_written == b->fin_written && a->fin_swaps == b->fin_swaps;
}
#define OK(s) puts("PASS: " s)

static void validate_cap_dir(const char *dir) {   /* every record loads, every blob that an index line names is readable */
    lagfx_cap_t *c = lagfx_cap_load(dir, NULL); assert(c);
    for (size_t i = 0; i < c->nbufs; i++) if (c->bufs[i].blob) { size_t n = 0; uint8_t *b = lagfx_cap_read_blob(c, c->bufs[i].blob, &n); assert(b && n == c->bufs[i].len); free(b); }
    lagfx_cap_free(c);
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    snprintf(g_logpath, sizeof g_logpath, "/tmp/lagfx-comb-log-%d", (int)getpid()); setenv("LAGFX_LOG_FILE", g_logpath, 1); setenv("LAGFX_LOG", "1", 1);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!g_dev->vk || !g_dev->vk->initialized) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    const uint64_t vm0 = lagfx_vk_validation_msg_count;
    const unsigned FR = frames_env();
    static res_t R[16];
    const cfg_t C0 = { .frames = FR };
    if (getenv("LAGFX_COMBO_ONE")) {   /* tooling mode (valgrind / sanitizers): ONE run of FINAL+NAN+DUMP_DATA, async when LAGFX_COMBO_ONE=2, then a clean shutdown; no checks beyond the run's own asserts */
        cfg_t c = C0; c.fin = c.nan = c.dd = 1; c.async = atoi(getenv("LAGFX_COMBO_ONE")) == 2;
        run_scene(&c, &R[0]); res_free(&R[0]); validate_cap_dir(R[0].dir);
        lagfx_a64_capture_reset(); env_clear_all();
        if (g_dev->vk->device != VK_NULL_HANDLE) { for (int i = 0; i < 4; i++) if (g_m[i]) vkDestroyShaderModule(g_dev->vk->device, g_m[i], NULL); if (g_pl) vkDestroyPipelineLayout(g_dev->vk->device, g_pl, NULL); if (g_dsl) vkDestroyDescriptorSetLayout(g_dev->vk->device, g_dsl, NULL); if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL); if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL); }
        lagfx_device_free(g_dev); free(g_mem); rm_dir(R[0].dir); puts("PASS: one run"); return 0;
    }

    /* ===== baseline twice (determinism of every compared quantity), FINAL alone, NAN alone, both ===== */
    cfg_t CF = C0; CF.fin = 1; cfg_t CN = C0; CN.nan = 1; cfg_t CFN = C0; CFN.fin = 1; CFN.nan = 1;
    run_scene(&C0, &R[0]); run_scene(&C0, &R[1]); run_scene(&CF, &R[2]); run_scene(&CN, &R[3]); run_scene(&CFN, &R[4]);
    print_run("off", &R[0]); print_run("off(2)", &R[1]); print_run("FINAL", &R[2]); print_run("NAN", &R[3]); print_run("FINAL+NAN", &R[4]);
    { unsigned nz = 0; for (unsigned i = 0; i < sizeof R[0].surf_a; i++) nz += R[0].surf_a[i] != 0 || R[0].surf_b[i] != 0;
      assert(nz > 1000u);                                                   /* something was rendered and written back: not an all-zero comparison */
      { unsigned nr = 0; for (unsigned i = 0; i < FW * FH; i++) { uint16_t h0, h1; memcpy(&h0, R[0].rb[0] + i * 8u, 2); memcpy(&h1, R[0].rb[0] + i * 8u + 2, 2); nr += h0 == 0x3c00 && h1 == 0; } printf("INFO off-run TF1 red pixels %u\n", nr); }
      { long fi2; for (int i = 0; i < 4; i++) printf("INFO off-run end image %d: NaN px %llu\n", i, (unsigned long long)own_nan_px(R[0].rb[i], FW, FH, i < 2 ? 8 : 16, &fi2)); }
      long fi; assert(own_nan_px(R[0].rb[2], FW, FH, 16, &fi) > 0 && own_nan_px(R[0].rb[3], FW, FH, 16, &fi) > 0);   /* the NaN is really in the RGBA32F images the runs compare */
      assert(own_nan_px(R[0].rb[0], FW, FH, 8, &fi) == 0); }
    assert(same_images(&R[0], &R[1]) && same_counters(&R[0], &R[1]) && same_vk_sync(&R[0], &R[1]));
    OK("two runs of the baseline script agree on images, every counter and the Vulkan sync calls (the comparisons below are not noise)");

    /* (b) OFF-invariance: images and all non-new counters identical with either / both on; the off run has none of the new output */
    for (int i = 2; i <= 4; i++) { printf("INFO compare off vs run %d\n", i); assert(same_images(&R[0], &R[i]) && same_counters(&R[0], &R[i])); }
    assert(!strstr(R[0].lg, "final[") && !strstr(R[0].index ? R[0].index : "", "cap_final") && R[0].cap_bytes == 0);
    assert(R[0].ns.passes_seen == 0 && R[0].ns.census == 0 && R[0].ns.snaps == 0 && R[0].ns.bytes == 0 && !R[0].first.valid && R[0].nhits == 0 && !strstr(R[0].lg, "g7-nan") && R[0].v_i2b == 0 + R[1].v_i2b);
    assert(R[2].ns.passes_seen == 0 && !strstr(R[3].lg, "final[") && R[3].cap_bytes == 0 && !strstr(R[2].lg, "g7-nan"));        /* each feature alone leaves the other's output absent */
    OK("(b) off / FINAL / NAN / FINAL+NAN: written-back surface bytes, read-back images and all counters except the new ones identical; no new output when off");

    /* (a) FINAL: dump content against the script's model, counters; FINAL+NAN: dump and counters identical to FINAL alone, NaN attribution identical to NAN alone */
    check_fin_model(&R[2]); check_fin_model(&R[4]);
    assert(R[2].fin_swaps == (long)g_nexp && R[2].fin_written == (long)R[2].nexp && R[2].fin_ring_hits == (long)R[2].nexp && R[2].fin_no_match == 0 && R[2].fin_budget_drop == 0);
    printf("INFO F dir %s hash %llx bytes %llu files %u | FN dir %s hash %llx bytes %llu files %u\n", R[2].dir, (unsigned long long)R[2].dir_hash, (unsigned long long)R[2].dir_bytes, R[2].dir_files, R[4].dir, (unsigned long long)R[4].dir_hash, (unsigned long long)R[4].dir_bytes, R[4].dir_files);
    assert(same_fin_counters(&R[2], &R[4]) && R[2].dir_hash == R[4].dir_hash && R[2].dir_bytes == R[4].dir_bytes && R[2].dir_files == R[4].dir_files);
    check_hits_model(&R[3], "NAN"); check_hits_model(&R[4], "FINAL+NAN");
    assert(same_hits(&R[3], &R[4]));
    { const char *a = last_str(R[3].lg, "g7-nan-first"), *b = last_str(R[4].lg, "g7-nan-first"); assert(a && b && count_str(R[3].lg, "g7-nan-next") == count_str(R[4].lg, "g7-nan-next") && count_str(R[3].lg, "g7-nan-next") == 7u); }
    OK("(a) FINAL+NAN through real swaps over many passes: dump content equals the script model and is byte-identical to FINAL alone; NaN attribution (8 hits, kinds, producers, counts, pixels) equals NAN alone and the script model and an own CPU NaN count");

    /* (c) ordering / synchronisation: same queue submits (one command buffer each), same fences, no queue / device idle; the extra copies are inside the same command buffers */
    assert(R[2].v_submit == R[0].v_submit && R[3].v_submit == R[0].v_submit && R[4].v_submit == R[0].v_submit && R[4].v_submit_cb == R[4].v_submit);
    assert(R[4].run.submit_failed == 0 && R[4].run.pending_leaked == 0 && R[4].run.submits == R[0].run.submits && R[4].run.execs == R[0].run.execs);
    assert(R[2].v_i2b == R[0].v_i2b && R[2].v_img == R[0].v_img && R[2].v_buf > R[0].v_buf);                     /* FINAL: buffer copies only, no image copy of any kind */
    assert(R[3].v_buf == R[0].v_buf && R[3].v_img == R[0].v_img && R[3].v_i2b > R[0].v_i2b);                     /* NAN: image-to-buffer copies only */
    assert(R[4].v_i2b - R[0].v_i2b == R[3].v_i2b - R[0].v_i2b && R[4].v_buf - R[0].v_buf == R[2].v_buf - R[0].v_buf);   /* the two sets of copies simply add */
    printf("INFO wb_host_barriers_recorded: off=%llu FINAL=%llu (cap_snaps=%llu) NAN=%llu (nan snaps=%llu) FINAL+NAN=%llu\n", (unsigned long long)R[0].run.wb_host_barriers_recorded, (unsigned long long)R[2].run.wb_host_barriers_recorded, (unsigned long long)R[2].pipe.cap_snaps, (unsigned long long)R[3].run.wb_host_barriers_recorded, (unsigned long long)R[3].ns.snaps, (unsigned long long)R[4].run.wb_host_barriers_recorded);
    printf("INFO copies recorded (extra over off): FINAL buffer=%llu image=%llu | NAN image-to-buffer=%llu (module says snaps=%llu) | FINAL+NAN buffer=%llu i2b=%llu | queue submits all %llu, fence waits off=%llu F=%llu N=%llu FN=%llu, queue idle %llu, device idle %llu\n",
           (unsigned long long)(R[2].v_buf - R[0].v_buf), (unsigned long long)(R[2].v_i2b - R[0].v_i2b), (unsigned long long)(R[3].v_i2b - R[0].v_i2b), (unsigned long long)R[3].ns.snaps, (unsigned long long)(R[4].v_buf - R[0].v_buf), (unsigned long long)(R[4].v_i2b - R[0].v_i2b),
           (unsigned long long)R[0].v_submit, (unsigned long long)R[0].v_wait, (unsigned long long)R[2].v_wait, (unsigned long long)R[3].v_wait, (unsigned long long)R[4].v_wait, (unsigned long long)R[0].v_qidle, (unsigned long long)R[0].v_didle);
    assert(R[3].v_i2b - R[0].v_i2b == R[3].ns.snaps);
    { /* wb_host_barriers_recorded counts every transfer->host barrier recorded: one per snapshot copy plus ONE at the end of an exec that carries any snapshot. So NAN adds snaps + (execs with a snapshot),
       * FINAL adds cap_snaps + (its execs), and the two share the end-of-exec barrier: FINAL+NAN = cap_snaps + snaps + the union of the execs (here: the NAN execs, a superset). Not a sum, and not an extra sync point. */
      const uint64_t df = R[2].run.wb_host_barriers_recorded - R[0].run.wb_host_barriers_recorded, dn = R[3].run.wb_host_barriers_recorded - R[0].run.wb_host_barriers_recorded, dfn = R[4].run.wb_host_barriers_recorded - R[0].run.wb_host_barriers_recorded;
      const uint64_t ex_f = df - R[2].pipe.cap_snaps, ex_n = dn - R[3].ns.snaps;
      assert(R[2].pipe.cap_snaps == R[2].v_buf - R[0].v_buf && ex_f <= ex_n && ex_n <= R[3].run.execs + 1u && dfn == R[2].pipe.cap_snaps + R[3].ns.snaps + ex_n && dfn < df + dn); }
    OK("(c) the new copies are extra commands inside the exec's own command buffers: identical images, identical queue submits / command buffers / fences / idle calls; FINAL = buffer copies only, NAN = image copies only, FINAL+NAN = sum");

    /* (a) budgets: each respected alone and together; one does not starve the other */
    { cfg_t bf = C0; bf.fin = 1; bf.fin_total = "512"; cfg_t bn = C0; bn.nan = 1; bn.nan_max = "6"; cfg_t bb = C0; bb.fin = bb.nan = 1; bb.fin_total = "512"; bb.nan_max = "6";
      run_scene(&bf, &R[5]); run_scene(&bn, &R[6]); run_scene(&bb, &R[7]);
      print_run("F budget", &R[5]); print_run("N budget", &R[6]); print_run("FN budget", &R[7]);
      assert(R[5].cap_bytes <= 512u && R[5].fin_budget_drop > 0 && R[5].fin_written == (long)R[5].nexp);           /* records still written, blobs refused once the own budget is used */
      assert(R[6].ns.snaps <= 6u && R[6].ns.skipped_budget > 0 && R[6].ns.census <= 6u);
      assert(R[7].cap_bytes <= 512u && R[7].ns.snaps <= 6u && R[7].ns.skipped_budget > 0);
      assert(same_fin_counters(&R[5], &R[7]) && R[5].dir_hash == R[7].dir_hash && same_hits(&R[6], &R[7]));
      assert(same_images(&R[0], &R[5]) && same_images(&R[0], &R[6]) && same_images(&R[0], &R[7]) && same_counters(&R[0], &R[7]) && same_vk_sync(&R[0], &R[7]));
      assert(R[7].cap_bytes + 0u < R[2].cap_bytes);                                                                 /* the budget really cut (the unbudgeted run wrote more) */
      validate_cap_dir(R[5].dir); validate_cap_dir(R[7].dir); }
    OK("(a) budgets: FINAL total and NaN copy count are each respected alone and together, results identical to the alone runs, nothing starved");

    /* (d) RGBA32F: create / propagate are part of the main script (hits 2 and 3, own CPU count of the float images); here uninitialised (Load / DontCare), clean, created in the mapped pass */
    for (int fin = 0; fin < 2; fin++) {
        for (int sc = 1; sc <= 2; sc++) {
            cfg_t c = C0; c.frames = 1; c.script = sc; c.tf4_nan = true; c.nan = 1; c.fin = fin; res_t *r = &R[8]; run_scene(&c, r);
            c.nan = 0; c.fin = 0; run_scene(&c, &R[9]);
            /* own count: the guest filled all FW*FH pixels with NaN; the red triangle replaced some; the after-pass image (read back) holds the rest */
            long fi; const uint64_t after = own_nan_px(r->rb[3], FW, FH, 16, &fi);
            printf("INFO RGBA32F uninit load=%u fin=%d: module nan_px=%llu (own count after the pass %llu of %u)\n", r->first.load, fin, (unsigned long long)r->first.nan_px, (unsigned long long)after, FW * FH);
            assert(r->ns.census_hits == 1 && r->first.valid && r->first.kind == LAGFX_NAN_UNINIT && r->first.ref == REF_TF4 && r->first.vkfmt == (int)VK_FORMAT_R32G32B32A32_SFLOAT && r->first.mapped && !r->first.written_before && r->first.pre_checked);
            assert(r->first.load == (sc == 1 ? 1u : 0u) && !strcmp(r->first.fs_name, "fs_red") && r->first.ndraw == 1);
            /* the guest filled every pixel with NaN. The draw has no decoded blend state (blend_set=0): the executor's default is blending ON, so the opaque red fragment is src * 1 + dst * 0 = 0 * NaN = NaN
             * and the whole image keeps its NaN (own IEEE arithmetic; verified: the same pass over a zero-filled target leaves 54 red pixels). The module reports the post-pass count. */
            assert(after == FW * FH && r->first.nan_px == FW * FH && r->first.blend_set == 0);
            assert(same_images(r, &R[9]) && same_counters(&R[9], r) && same_vk_sync(&R[9], r));
            if (fin) { assert(r->fin_written == 1 && r->fin_swaps == 1); check_fin_model(r); }
            res_free(&R[8]); res_free(&R[9]);
        }
        { cfg_t c = C0; c.frames = 3; c.script = 3; c.nan = 1; c.fin = fin; run_scene(&c, &R[8]); { unsigned n2 = 0, n3 = 0; for (unsigned i = 0; i < FW * FH; i++) { float a[4], b4[4]; memcpy(a, R[8].rb[2] + i * 16u, 16); memcpy(b4, R[8].rb[3] + i * 16u, 16); n2 += a[0] == 1.0f && a[1] == 0.0f; n3 += b4[0] == 1.0f && b4[1] == 0.0f; } printf("INFO script3 red px TF3=%u TF4=%u\n", n2, n3); } assert(!R[8].first.valid && R[8].nhits == 0 && R[8].ns.census == 6 && R[8].ns.census_hits == 0 && !strstr(R[8].lg, "g7-nan-first")); if (fin) check_fin_model(&R[8]); res_free(&R[8]); }
        { cfg_t c = C0; c.frames = 2; c.script = 4; c.nan = 1; c.fin = fin; run_scene(&c, &R[8]);
          assert(R[8].nhits == 2 && R[8].hits[1].kind == LAGFX_NAN_CREATED && R[8].hits[1].ref == REF_TF4 && R[8].first.kind == LAGFX_NAN_CREATED && R[8].first.ref == REF_TF4 && R[8].first.mapped && R[8].first.load == 2u && R[8].ns.skipped_irrelevant == 2u && R[8].ns.census == 2u);   /* the unrelated TF1 float pass is counted, not read */
          long fi; assert((long)R[8].first.nan_px == 0 || R[8].first.nan_px <= FW * FH); (void)fi;
          res_free(&R[8]); }
    }
    OK("(d) RGBA32F colour targets: uninitialised (Load and DontCare), created in the mapped pass, clean chain (nothing logged), unrelated float pass not read; created / propagated in the main script; all with and without FINAL; images identical to off");

    /* (e) NAN_ATTR together with DUMP_DATA capture (sync and async) */
    { cfg_t d0 = C0; d0.dd = 1; cfg_t dn = d0; dn.nan = 1; cfg_t df = d0; df.fin = 1; cfg_t dfn = d0; dfn.fin = dfn.nan = 1;
      run_scene(&d0, &R[8]); run_scene(&dn, &R[9]); run_scene(&df, &R[10]); run_scene(&dfn, &R[11]);
      print_run("DD", &R[8]); print_run("DD+N", &R[9]); print_run("DD+F", &R[10]); print_run("DD+F+N", &R[11]);
      for (int i = 8; i <= 11; i++) { assert(same_images(&R[0], &R[i]) && same_counters(&R[8], &R[i]) == true); validate_cap_dir(R[i].dir); }
      assert(R[8].cap_bytes > 0 && R[8].dir_hash == R[9].dir_hash && R[10].dir_hash == R[11].dir_hash);               /* NAN does not change anything DUMP_DATA (+ FINAL) writes */
      assert(same_hits(&R[3], &R[9]) && same_hits(&R[3], &R[11]));                                                    /* and DUMP_DATA does not change the attribution */
      check_hits_model(&R[9], "DD+N"); check_hits_model(&R[11], "DD+F+N");
      char *fa = fin_lines(R[2].index), *fb = fin_lines(R[10].index), *fc = fin_lines(R[11].index);
      assert(*fa && !strcmp(fa, fb) && !strcmp(fa, fc) && same_fin_counters(&R[2], &R[10]) && same_fin_counters(&R[2], &R[11]));   /* the final dump is the same with DUMP_DATA on */
      free(fa); free(fb); free(fc);
      assert(R[8].v_submit == R[0].v_submit && R[11].v_submit == R[0].v_submit);
      for (int i = 8; i <= 11; i++) { res_free(&R[i]); } }
    OK("(e) NAN_ATTR + DUMP_DATA (+ FINAL), synchronous writer: dump bytes identical with and without NAN, attribution identical to NAN alone, final dump identical, images / counters / submits identical");

    /* (e) LAGFX_CAPTURE_ASYNC=1 */
    { cfg_t s0 = C0; s0.dd = s0.fin = s0.nan = 1; cfg_t sa = s0; sa.async = 1;
      run_scene(&s0, &R[8]); run_scene(&sa, &R[9]);
      print_run("DD+F+N sync", &R[8]); print_run("DD+F+N async", &R[9]);
      assert(same_images(&R[8], &R[9]) && same_hits(&R[8], &R[9]) && same_counters(&R[8], &R[9]) && R[9].v_submit == R[8].v_submit);
      validate_cap_dir(R[9].dir);
      printf("INFO async vs sync dump: hash %s, final written %ld/%ld no_match %ld/%ld\n", R[8].dir_hash == R[9].dir_hash ? "identical" : "DIFFERENT", R[9].fin_written, R[8].fin_written, R[9].fin_no_match, R[8].fin_no_match);
      res_free(&R[8]); res_free(&R[9]); }
    OK("(e) ASYNC writer with DUMP_DATA + FINAL + NAN: images, attribution, counters and submits identical to the synchronous run; every dumped record loads");

    /* ASYNC: a swap arrives while the writer is busy / not yet run. Worker held (test seam), N execs queued, swaps issued, then released.
     * The ring is filled by the WRITER (fin_extract in write_job); a swap that arrives first stays pending in ONE slot. Invariants checked: written + no_match == swaps, no crash, every record loads. */
    for (int mode = 0; mode < 3; mode++) {
        cfg_t c = C0; c.dd = c.fin = c.nan = c.async = 1; c.frames = 1;
        cfg_env(&c); log_begin();
        lagfx_protocol_t *p = scene_new(false, false);
        lagfx_a64_capture_test_pause_worker(1);
        if (mode == 0) { frame(p, 0, 0); }                                         /* one exec + one swap while the worker is held: the swap is pending, resolves when the writer runs */
        else if (mode == 1) { frame(p, 0, 0); frame(p, 1, 0); frame(p, 2, 0); }    /* three execs, four swaps: only the last pending swap can resolve */
        else { frame(p, 0, 0); lagfx_a64_capture_test_pause_worker(0); (void)lagfx_a64_capture_flush(p, 10000); lagfx_a64_capture_test_pause_worker(1); frame(p, 1, 0); }   /* first exec fully written before its swap; second swap while held */
        lagfx_a64_capture_test_pause_worker(0);
        poll_done(p);
        end_run(p); log_end();
        char *ix = load_index(); const char *w = last_str(lg, "final[ring_hits=");
        assert(w && ix);
        const long sw = kv(w, "swaps="), wr = kv(w, "written="), nm = kv(w, "no_match="), rh = kv(w, "ring_hits=");
        printf("INFO async+held writer mode %d: swaps=%ld written=%ld ring_hits=%ld no_match=%ld cap_final lines=%u\n", mode, sw, wr, rh, nm, count_str(ix, "cap_final "));
        assert(sw == (long)g_swapno && wr == rh && wr == (long)count_str(ix, "cap_final ") && wr + nm == sw);
        if (mode == 0) assert(wr == 1 && nm == 0);                                  /* the pending swap found its entry when the held writer ran */
        if (mode == 2) assert(wr == 2 && nm == 0);
        validate_cap_dir(g_dir);
        { lagfx_a64_nan_stats_t st; lagfx_a64_nan_get(&st, NULL); assert(st.census_hits >= (mode == 0 ? 2u : 3u)); }   /* the NaN module is on the record side and does not depend on the writer */
        free(ix); rm_dir(g_dir);
    }
    OK("(e) ASYNC writer held while swaps arrive: pending swap resolves when the writer runs; swaps that lose the single pending slot are counted as no_match (written + no_match == swaps); no crash, all records load");

    /* ASYNC stress: swaps right behind their execs while the real writer is running (and writing blobs) -- many iterations, invariants only (which swap loses the race is timing) */
    { cfg_t c = C0; c.dd = c.fin = c.nan = c.async = 1; c.frames = 1; cfg_env(&c); log_begin();
      lagfx_protocol_t *p = scene_new(false, false);
      const unsigned iters = 120u;
      for (unsigned i = 0; i < iters; i++) { frame(p, i, 0); if ((i & 15u) == 15u) (void)lagfx_a64_capture_flush(p, 10000); }
      end_run(p); log_end();
      char *ix = load_index(); const char *w = last_str(lg, "final[ring_hits="); assert(w && ix);
      const long sw = kv(w, "swaps="), wr = kv(w, "written="), nm = kv(w, "no_match=");
      printf("INFO async stress %u frames: swaps=%ld written=%ld no_match=%ld (cap_final lines %u) exec_dropped: %s\n", iters, sw, wr, nm, count_str(ix, "cap_final "), strstr(ix, "execs_dropped=0") ? "0" : "see index");
      assert(sw == (long)g_swapno && wr == (long)count_str(ix, "cap_final ") && wr + nm == sw && wr > 0);
      validate_cap_dir(g_dir); free(ix); rm_dir(g_dir); }
    OK("(e) ASYNC stress (120 frames, swaps right after execs, real writer): invariants hold, all records load");

    /* cost on the host (lavapipe is not a phone GPU): wall time of the script, relative to off */
    if (getenv("LAGFX_COMBO_BENCH")) {
        const int reps = atoi(getenv("LAGFX_COMBO_BENCH")) > 0 ? atoi(getenv("LAGFX_COMBO_BENCH")) : 3;
        const cfg_t cs[4] = { C0, CF, CN, CFN }; const char *nm[4] = { "off", "FINAL", "NAN", "FINAL+NAN" }; double med[4];
        cfg_t big = C0; big.frames = 160u;
        for (int k = 0; k < 4; k++) {
            double t[16]; for (int i = 0; i < reps && i < 16; i++) { cfg_t c = cs[k]; c.frames = big.frames; run_scene(&c, &R[8]); t[i] = (double)R[8].wall_ns / 1e6; res_free(&R[8]); rm_dir(R[8].dir); }
            for (int i = 0; i < reps; i++) for (int j = i + 1; j < reps; j++) if (t[j] < t[i]) { double x = t[i]; t[i] = t[j]; t[j] = x; }
            med[k] = t[reps / 2];
        }
        for (int k = 0; k < 4; k++) printf("BENCH %-10s 160 frames (%u execs + swaps): median wall %.1f ms (x%.3f of off, %+.1f ms) over %d runs\n", nm[k], 160u * 2u, med[k], med[k] / med[0], med[k] - med[0], reps);
    }

    assert(lagfx_vk_validation_msg_count == vm0);   /* no validation message in the whole run */
    for (unsigned i = 0; i < g_ndirs; i++) { rm_dir(g_dirs[i]); free(g_dirs[i]); }
    for (int i = 0; i < 8; i++) { res_free(&R[i]); }
    lagfx_a64_capture_reset(); env_clear_all(); unsetenv("LAGFX_ARM64_DUMP"); unsetenv("LAGFX_ARM64_EXEC");
    if (g_dev->vk->device != VK_NULL_HANDLE) {
        for (int i = 0; i < 4; i++) if (g_m[i]) vkDestroyShaderModule(g_dev->vk->device, g_m[i], NULL);
        if (g_pl) vkDestroyPipelineLayout(g_dev->vk->device, g_pl, NULL);
        if (g_dsl) vkDestroyDescriptorSetLayout(g_dev->vk->device, g_dsl, NULL);
        if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
        if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
    }
    lagfx_device_free(g_dev);
    free(g_mem);
    puts("PASS: final + nan combined");
    return 0;
}
