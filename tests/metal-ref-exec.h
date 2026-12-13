/* Executor scaffolding of the Apple fixture comparison tests that run THROUGH lagfx's ARM64 render executor (src/protocol/arm64_exec_run.c) on the host Vulkan device (lavapipe).
 * Include AFTER arm64-exec-run-unit.c (with main renamed) and metal-ref-common.h; reuses that unit's guest-memory model (mk / def_task / va_write / entry / cb_* / submit).
 *
 * What is REAL lagfx code on this path (the same functions a guest command stream reaches): the pass-begin record (tag 26: load action, clear colour, store action), viewport (130) / scissor
 * (117) / blend colour (101) / pipeline (116) / draw (1, 3, 7) / texture + sampler bind (114, 112) records of the executor; the mirror texture creation and upload from guest pages
 * (arm64_resources.c: pixel format table, A8 view swizzle), the Vulkan pipeline builder (lagfx_pipeline_build), colour clear conversion (lagfx_fmtcap_clear_color), load-op mapping
 * (lagfx_color_load_op), blend-state decode (lagfx_a64_decode_color_att) and mapping (lagfx_a64_blend_to_desc_ex), framebuffer-fetch binding and split (fbf_split_plan / fbf_draw_split),
 * the sampler decoder (lagfx_a64_sampler_decode_ex) and the read-back (lagfx_a64_exec_readback_texture).
 * What is NOT real here: the SHADERS. There is no Metal/AIR compiler in this environment, so each Metal function of the Apple test is replaced by a hand-written SPIR-V stand-in
 * (tests/metal-ref-shaders/*.spvasm) with the same arithmetic, and the pipeline "resolver" (which in production turns a guest PSO + AIR library into modules) is a test table. The colour
 * attachment state (pixel format, blend, write mask) of every pipeline IS decoded from a forged descriptor in the real serialized grammar by the real decoder. SPDX-License-Identifier: MIT */
#ifndef LAGFX_METALREF_EXEC_H
#define LAGFX_METALREF_EXEC_H
#include "protocol/arm64_pipeline.h"

/* mirror texture object: 2D, 1 mip, 1 sample, guest pages from vpn (one contiguous guest range, rows tightly packed), optional initial content */
static void mr_put_tex(uint32_t ref, uint32_t vpn, uint32_t fmt, uint32_t w, uint32_t h, uint32_t bpp, const void *init) {
    uint8_t t[220]; memset(t, 0, sizeof t);
    uint64_t tlen = (uint64_t)w * h * bpp, row = (uint64_t)w * bpp; uint32_t one = 1;
    assert(tlen <= 0x4000u * 2u);
    memcpy(t, &tlen, 8); memcpy(t + 8, &vpn, 4);
    t[12] = 1;
    { uint8_t *mp = t + 12 + 0x18; memcpy(mp + 0x10, &row, 8); memcpy(mp + 0x18, &w, 4); memcpy(mp + 0x1c, &h, 4); memcpy(mp + 0x20, &one, 4); }
    uint32_t rec = 12 + 0x18 + 36, tag = 0x14;
    memcpy(t + rec, &tag, 4);
    uint8_t *d = t + rec + 12;
    d[0] = 2; d[2] = (uint8_t)(fmt & 255u); d[3] = (uint8_t)(fmt >> 8);
    memcpy(d + 4, &w, 4); memcpy(d + 8, &h, 4); memcpy(d + 12, &one, 4);
    d[16] = 1; d[18] = 1;
    uint32_t tsize = rec + 12 + 28;
    va_write(VA_PAY + ref * 0x100u, t, tsize);
    entry(ref, LAGFX_A64_OBJ_TEXTURE, tsize, VA_PAY + ref * 0x100u);
    if (init) va_write((uint64_t)vpn << 14, init, tlen);
}
/* vertex / index style buffer object */
static void mr_put_buf(uint32_t ref, uint32_t vpn, const void *data, uint32_t n) {
    va_write((uint64_t)vpn << 14, data, n);
    uint8_t h[16] = {0}; uint64_t len = n > 0x4000u ? n : 0x4000u; memcpy(h, &len, 8); memcpy(h + 8, &vpn, 4);
    va_write(VA_PAY + ref * 0x100u, h, 16);
    entry(ref, LAGFX_A64_OBJ_BUFFER, 16, VA_PAY + ref * 0x100u);
}
static void mr_put_pipe(uint32_t ref) {
    uint8_t pl[16] = {0}; uint32_t ptag = 0xe; memcpy(pl, &ptag, 4);
    va_write(VA_PAY + ref * 0x100u, pl, 16);
    entry(ref, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + ref * 0x100u);
}
static void mr_put_sampler(uint32_t ref, uint32_t state) {
    uint8_t sm[36]; memset(sm, 0, sizeof sm); uint32_t tg = 3, sz = 36; float lo = 0.f, hi = 3.4028235e38f;
    memcpy(sm, &tg, 4); memcpy(sm + 4, &sz, 4); memcpy(sm + 8, &ref, 4); memcpy(sm + 12, &state, 4); memcpy(sm + 20, &lo, 4); memcpy(sm + 24, &hi, 4);
    va_write(VA_PAY + ref * 0x100u, sm, sizeof sm);
    entry(ref, LAGFX_A64_OBJ_SERIALIZED, 36, VA_PAY + ref * 0x100u);
}
static void mr_exec(lagfx_protocol_t *p, uint32_t task, uint32_t len, const uint32_t *refs, const uint32_t *flags, uint32_t n) {
    uint32_t w[3 + 2 * 24 + 4], k = 0;
    assert(n <= 24);
    w[k++] = task; w[k++] = n; w[k++] = 1;
    for (uint32_t i = 0; i < n; i++) { w[k++] = refs[i]; w[k++] = flags[i]; }
    uint64_t off = VA_CMD, l = len; memcpy(w + k, &off, 8); k += 2; memcpy(w + k, &l, 8); k += 2;
    submit(p, 0x43, 0, w, k);
}

/* ---- forged colour-attachment descriptor in the REAL serialized grammar (arm64_pipeline.c: root tag 0xe, entry tags 1/2/8, colour section = `u32 n`, offset table, records of `count`
 *      then `key 04 u32` tokens: 0 slot, 1 pixelFormat, 2 blendingEnabled, 3..8 factors / ops, 9 writeMask; properties at their Metal default are not serialized) ---- */
typedef struct { uint32_t fmt; int blend; uint32_t sf, df, op, saf, daf, aop; uint32_t mask; } mr_att_t;
static uint32_t mr_pso_blob(uint8_t *b, uint32_t n_att, const mr_att_t *a) {
    memset(b, 0, 512);
    uint32_t tg = 0xe; memcpy(b, &tg, 4);
    uint32_t rv8 = 24;
    b[16] = 3; { uint8_t *e = b + 17; uint32_t vals[3] = { 1, 1, rv8 }; uint8_t keys[3] = { 1, 2, 8 }; for (int i = 0; i < 3; i++) { e[i * 6] = keys[i]; e[i * 6 + 1] = 4; memcpy(e + i * 6 + 2, &vals[i], 4); } }
    uint32_t sec = 16 + rv8; memcpy(b + sec, &n_att, 4);
    uint32_t i0 = sec + 4, cb = i0 + 4 * n_att, pos = cb;
    for (uint32_t k = 0; k < n_att; k++) {
        uint32_t off = 4 * n_att + 4 + (pos - cb); memcpy(b + i0 + 4 * k, &off, 4);
        uint8_t *r = b + pos; uint32_t cnt = 0; uint8_t *t = r + 1;
#define TOK(key, val) do { t[0] = (key); t[1] = 4; uint32_t v_ = (val); memcpy(t + 2, &v_, 4); t += 6; cnt++; } while (0)
        TOK(0, k); TOK(1, a[k].fmt);
        if (a[k].blend >= 0) TOK(2, (uint32_t)a[k].blend);
        if (a[k].sf != 1) TOK(3, a[k].sf); if (a[k].df != 0) TOK(4, a[k].df); if (a[k].op != 0) TOK(5, a[k].op); if (a[k].saf != 1) TOK(6, a[k].saf); if (a[k].daf != 0) TOK(7, a[k].daf); if (a[k].aop != 0) TOK(8, a[k].aop);
        if (a[k].mask != 0xfu) TOK(9, a[k].mask);
#undef TOK
        r[0] = (uint8_t)cnt; pos += 1 + 6 * cnt;
    }
    return pos + 8;   /* a little tail so the decoder's bounds checks (limit >= record end + 13 for the next record) are satisfied */
}
#define MR_ATT(f) { (f), -1, 1, 0, 0, 1, 0, 0, 0xfu }   /* Metal defaults: blending off, source ONE, destination ZERO, ADD, all channels written */
/* decode + map exactly as arm64_pipeline.c does for a resolved pipeline (lagfx_a64_decode_color_att, lagfx_a64_blend_to_desc_ex); false when the decoder did not find the record */
static bool mr_desc_from_pso(lagfx_pipeline_desc_t *desc, uint32_t n_att, const mr_att_t *a, lagfx_a64_slot_status_t *st_out) {
    uint8_t blob[512]; uint32_t len = mr_pso_blob(blob, n_att, a);
    lagfx_a64_blend_t d; lagfx_a64_decode_color_att(blob, len, &d);
    if (!d.found || d.n_att != n_att) return false;
    lagfx_a64_slot_status_t st; bool ok = lagfx_a64_blend_to_desc_ex(&d, desc, &st);
    if (st_out) *st_out = st;
    return ok && st.s[0] == LAGFX_A64_SLOT_MAPPED;
}
static VkShaderModule mr_mod(const uint32_t *code, size_t bytes) {
    struct lagfx_vk_state *vk = g_dev->vk; VkShaderModule m;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code };
    assert(vkCreateShaderModule(vk->device, &ci, NULL, &m) == VK_SUCCESS); return m;
}
static void mr_validation_allows(void) {
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    lagfx_test_validation_allow("Undefined-Value-ShaderFragmentOutputMismatch");
    lagfx_test_validation_allow_old_layer_localread();
    if (lagfx_test_validation_layer_version() && lagfx_test_validation_layer_version() < VK_MAKE_API_VERSION(0, 1, 3, 287)) lagfx_test_validation_allow("VUID-VkGraphicsPipelineCreateInfo-flags-06482");
}
static lagfx_protocol_t *mr_proto(lagfx_a64_pipeline_resolver_t res) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    lagfx_a64_exec_set_pipeline_resolver(p, res, NULL);
    return p;
}
static void mr_done(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); unmk(p); }
static bool mr_readback(lagfx_protocol_t *p, uint32_t ref, void *dst, size_t n) {
    lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1);
    uint32_t w, h; return te && lagfx_a64_exec_readback_texture(p, te, ref, dst, n, &w, &h);
}
#endif
