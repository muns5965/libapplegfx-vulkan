/* ARM64 render exec: Metal argument-table slot numbers other than 0. Every existing resource test binds texture / sampler / buffer slot 0, so a slot index that was
 * ignored or truncated could not show. Here the shader's binding names a NON-ZERO Metal slot (lagfx_a64_bind_t.metal_index) and the guest binds exactly that slot
 * (tags 114 / 112 fragment texture / sampler, 129 / 127 vertex texture / sampler, 110 fragment buffer, with start index + count > 1). Negative controls bind the
 * neighbouring slot only: the draw must be skipped and counted (never drawn with the wrong object). Lavapipe, validation layer when LAGFX_VK_VALIDATION=1.
 * Reuses arm64-exec-res-unit.c (its resolver, shaders and helpers). SPDX-License-Identifier: MIT */
#define ARM64_EXEC_RES_NO_MAIN 1
#include "arm64-exec-res-unit.c"

#ifdef LAGFX_HAVE_VULKAN
static int g_mi_tex, g_mi_smp;
static bool slot_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    if (!res_resolver(c, p, t, ref, e, out)) return false;
    if (g_r.mode == M_UNORM || g_r.mode == M_VTEX) { out->bind[0].metal_index = (int16_t)g_mi_tex, out->bind[1].metal_index = (int16_t)g_mi_smp; }
    else if (g_r.mode == M_SBUF) out->bind[0].metal_index = (int16_t)g_mi_tex;
    return true;
}
static lagfx_protocol_t *slot_run(int mode, int mi_tex, int mi_smp) {
    g_mi_tex = mi_tex, g_mi_smp = mi_smp;
    lagfx_protocol_t *p = res_run(mode, 0x86000000u);
    lagfx_a64_exec_set_pipeline_resolver(p, slot_resolver, NULL);
    return p;
}
static uint32_t g_t_idx, g_s_idx, g_t_cnt;   /* start slot of the texture bind (count g_t_cnt: TEX3 then TEX2) and of the sampler bind */
static void k_slot_frag(void) {
    uint8_t r[16]; p32(r, 0, g_t_idx), p32(r, 4, g_t_cnt), p32(r, 8, REF_TEX3), p32(r, 12, REF_TEX2);
    if (g_t_cnt == 1) p32(r, 8, REF_TEX2);   /* a single bind: the real texture */
    cb_cmd(114, r, 8 + 4 * g_t_cnt);
    p32(r, 0, g_s_idx), p32(r, 4, 1), p32(r, 8, REF_SAMP); cb_cmd(112, r, 12);
    cb_draw(0, 3);
}
static void k_slot_vert(void) {
    uint8_t r[12]; p32(r, 0, g_t_idx), p32(r, 4, 1), p32(r, 8, REF_TEX2); cb_cmd(129, r, 12);
    p32(r, 0, g_s_idx), p32(r, 8, REF_SAMP); cb_cmd(127, r, 12);
    cb_draw(0, 3);
}
static uint32_t g_b_idx;
static void k_slot_buf(void) { uint8_t r[20]; uint64_t off = 0; p32(r, 0, g_b_idx), p32(r, 4, 1), p32(r, 8, REF_VB); memcpy(r + 12, &off, 8); cb_cmd(110, r, 20); cb_draw(0, 3); }

static void test_slots(void) {
    uint8_t img[RT_W * RT_H * 4];
    /* fragment texture at slot 5 (start 4, count 2: TEX3 lands on 4, TEX2 on 5), sampler at slot 3 */
    static const struct { uint32_t t_idx, t_cnt, s_idx; bool ok; } F[] = {
        { 4, 2, 3, true }, { 5, 1, 3, true }, { 5, 1, 15, false }, { 4, 1, 3, false }, { 0, 1, 3, false }, { 5, 1, 0, false },
    };
    for (unsigned i = 0; i < sizeof F / sizeof *F; i++) {
        lagfx_protocol_t *p = slot_run(M_UNORM, 5, 3);
        fill_tex2(H_RED, H_RED, 16);
        g_t_idx = F[i].t_idx, g_t_cnt = F[i].t_cnt, g_s_idx = F[i].s_idx;
        res_exec(p, k_slot_frag, img, NULL);
        __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
        if (F[i].ok) assert(R->draws == 1 && R->draws_skipped == 0 && px(img, 5, 8) == RED);
        else assert(R->draws == 0 && R->draws_skipped == 1 && p->diag2.exec.pipe.desc_unbound == 1 && px(img, 5, 8) == BLUE);
        done(p);
    }
    /* vertex texture at slot 3, vertex sampler at slot 2 (the vertex shader moves the triangle off screen unless it reads red) */
    static const struct { uint32_t t_idx, s_idx; bool ok; } V[] = { { 3, 2, true }, { 2, 2, false }, { 3, 1, false } };
    for (unsigned i = 0; i < sizeof V / sizeof *V; i++) {
        lagfx_protocol_t *p = slot_run(M_VTEX, 3, 2);
        fill_tex2(H_RED, H_RED, 16);
        g_t_idx = V[i].t_idx, g_s_idx = V[i].s_idx;
        res_exec(p, k_slot_vert, img, NULL);
        __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
        if (V[i].ok) assert(R->draws == 1 && R->draws_skipped == 0 && px(img, 5, 8) == RED);
        else assert(R->draws == 0 && R->draws_skipped == 1 && px(img, 5, 8) == BLUE);
        done(p);
    }
    /* fragment buffer at slot 7 (a storage buffer descriptor) */
    static const struct { uint32_t idx; bool ok; } B[] = { { 7, true }, { 6, false }, { 0, false } };
    for (unsigned i = 0; i < sizeof B / sizeof *B; i++) {
        lagfx_protocol_t *p = slot_run(M_SBUF, 7, 0);
        fill_tex2(H_ZERO, H_ZERO, 0);
        g_b_idx = B[i].idx;
        res_exec(p, k_slot_buf, img, NULL);
        __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
        if (B[i].ok) assert(R->draws == 1 && R->draws_skipped == 0 && px(img, 5, 8) == RED);
        else assert(R->draws == 0 && R->draws_skipped == 1 && p->diag2.exec.pipe.desc_unbound == 1 && px(img, 5, 8) == BLUE);
        done(p);
    }
    puts("PASS: non-zero Metal slots: fragment / vertex texture + sampler (tags 114 / 112 / 129 / 127, start index + count) and fragment buffer (110) feed exactly the slot the shader names; neighbouring slots are skipped + counted");
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    test_slots();
    lagfx_device_free(g_dev);
    free(g_mem);
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
