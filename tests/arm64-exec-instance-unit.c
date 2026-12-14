/* ARM64 render exec: instance count and base instance of every draw record form, observed through the vertex shader's InstanceIndex. The vertex shader (arm64-exec-instance-vs.spvasm)
 * draws one full-target triangle and passes InstanceIndex flat to the fragment shader, which writes red = 16 * tag. Each instance repaints the whole target, so the last instance wins and
 * the red value read back is 16 * (base_instance + instances - 1). Earlier tests only check that an instanced / base-instance draw happens (a red or green pixel), never which instance
 * index the shader saw. Metal conventions are NOT asserted here: this pins what the executor does (Vulkan InstanceIndex = firstInstance + n). Lavapipe, validation when LAGFX_VK_VALIDATION=1.
 * SPDX-License-Identifier: MIT */
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main

#ifdef LAGFX_HAVE_VULKAN
#include "arm64-exec-instance-shaders.h"
#define REF_IND  6u
#define VPN_IND  14u
static void p16(uint8_t *b, uint32_t o, uint16_t v) { memcpy(b + o, &v, 2); }
static void p32(uint8_t *b, uint32_t o, uint32_t v) { memcpy(b + o, &v, 4); }
static void p64(uint8_t *b, uint32_t o, uint64_t v) { memcpy(b + o, &v, 8); }
static VkShaderModule g_ivs, g_ifs;
static bool inst_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    (void)c; (void)t; (void)ref; (void)e;
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    if (!g_ivs) {
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_inst_spv, .pCode = k_vs_inst_spv };
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_ivs) == VK_SUCCESS);
        ci.codeSize = sizeof k_fs_inst_spv, ci.pCode = k_fs_inst_spv;
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &g_ifs) == VK_SUCCESS);
    }
    memset(out, 0, sizeof *out);
    out->desc.vertex_shader = g_ivs, out->desc.fragment_shader = g_ifs, out->desc.layout = vk->empty_layout;
    return true;
}
static uint32_t g_args[5];
static void c_cmp(uint16_t inst, uint16_t base) { uint8_t r[12] = {0}; p16(r, 0, 0), p16(r, 2, 3), p16(r, 4, inst), p16(r, 6, base), p16(r, 8, 3); cb_cmd(5, r, 12); }                 /* 0x05 */
static void c_wide(uint64_t inst, uint64_t base) { uint8_t r[36] = {0}; p64(r, 0, 0), p64(r, 8, 3), p64(r, 16, inst), p64(r, 24, base), p16(r, 32, 3); cb_cmd(4, r, 36); }         /* 0x04 */
static void c_idx_full(uint16_t inst, uint16_t base) { uint8_t r[20] = {0}; p16(r, 0, 3), p16(r, 2, 0), p32(r, 4, REF_IB), p16(r, 8, 0), p16(r, 10, 3), p16(r, 12, inst), p16(r, 16, base); cb_cmd(11, r, 20); }   /* 0x0b */
static void c_idx_wide(uint64_t inst, uint64_t base) { uint8_t r[48] = {0}; p16(r, 0, 3), p16(r, 2, 0), p32(r, 4, REF_IB), p64(r, 8, 0), p64(r, 16, 3), p64(r, 24, inst), p64(r, 40, base); cb_cmd(10, r, 48); }  /* 0x0a */
static void c_idx_inst(uint16_t inst) { uint8_t r[16] = {0}; p16(r, 0, 3), p16(r, 2, 0), p32(r, 4, REF_IB), p16(r, 8, 3), p16(r, 10, 0), p16(r, 12, inst); cb_cmd(9, r, 16); }          /* 0x09: no base instance field */
static void c_ind(void) { uint8_t r[16] = {0}; p64(r, 0, 0), p32(r, 8, REF_IND), p16(r, 12, 3); cb_cmd(16, r, 16); }                                                              /* 0x10 */
static void c_ind_idx(void) { uint8_t r[28]; p16(r, 0, 3), p16(r, 2, 0), p32(r, 4, REF_IB), p32(r, 8, REF_IND), p64(r, 12, 0), p64(r, 20, 0); cb_cmd(17, r, 28); }                   /* 0x11 */

static uint32_t run1(void (*cmd)(void), uint32_t *draws) {
    setenv("LAGFX_ARM64_EXEC", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    lagfx_task_entry_t *t = def_task(p, 1);
    build_objects();
    va_write((uint64_t)VPN_IND << 14, g_args, sizeof g_args);
    put_buffer_object(REF_IND, 0x240, 0x4000, VPN_IND);
    lagfx_a64_exec_set_pipeline_resolver(p, inst_resolver, NULL);
    static const double green[4] = { 0, 1, 0, 1 };
    cb_reset(); cb_pass(REF_TEX, 2, green); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0);
    cmd();
    exec(p, 1, cb_finish(), true);
    assert(p->diag2.exec.run.submit_failed == 0);
    uint8_t img[RT_W * RT_H * 4];
    assert(lagfx_a64_exec_readback_texture(p, t, REF_TEX, img, sizeof img, NULL, NULL));
    uint32_t v = px(img, 5, 8);
    if (draws) *draws = (uint32_t)p->diag2.exec.run.draws;
    lagfx_a64_exec_drop_task(p, 1); lagfx_a64_exec_free(p); free(p);
    return v;
}
static void k_c1_3(void) { c_cmp(1, 3); }    static void k_c3_2(void) { c_cmp(3, 2); }    static void k_c2_0(void) { c_cmp(2, 0); }
static void k_w2_5(void) { c_wide(2, 5); }   static void k_w1_9(void) { c_wide(1, 9); }
static void k_i2_5(void) { c_idx_full(2, 5); } static void k_i1_7(void) { c_idx_full(1, 7); }
static void k_x3_4(void) { c_idx_wide(3, 4); } static void k_x1_6(void) { c_idx_wide(1, 6); }
static void k_n3(void) { c_idx_inst(3); }
static void k_ind(void) { c_ind(); }         static void k_indx(void) { c_ind_idx(); }

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    static const struct { void (*k)(void); uint32_t last; const char *name; } C[] = {
        { k_c1_3, 3, "0x05 compact: 1 instance, base 3" }, { k_c3_2, 4, "0x05: 3 instances, base 2" }, { k_c2_0, 1, "0x05: 2 instances, base 0" },
        { k_w2_5, 6, "0x04 wide: 2, base 5" }, { k_w1_9, 9, "0x04 wide: 1, base 9" },
        { k_i2_5, 6, "0x0b indexed full: 2, base 5" }, { k_i1_7, 7, "0x0b: 1, base 7" },
        { k_x3_4, 6, "0x0a indexed wide: 3, base 4" }, { k_x1_6, 6, "0x0a: 1, base 6" },
        { k_n3, 2, "0x09 indexed, 3 instances (no base field)" },
    };
    for (unsigned i = 0; i < sizeof C / sizeof *C; i++) {
        uint32_t d, v = run1(C[i].k, &d);
        uint32_t red = (v >> 16) & 0xffu;
        if (d != 1 || red != 16u * C[i].last) fprintf(stderr, "instance case %u (%s): draws %u red %u expected %u\n", i, C[i].name, d, red, 16u * C[i].last);
        assert(d == 1 && red == 16u * C[i].last);
    }
    /* indirect: {count, instances, start, base} (0x10) and {indexCount, instances, indexStart, baseVertex, baseInstance} (0x11) */
    static const uint32_t A[2][5] = { { 3, 2, 0, 4, 0 }, { 3, 3, 0, 0, 5 } };
    memcpy(g_args, A[0], sizeof g_args);
    { uint32_t d, v = run1(k_ind, &d); assert(d == 1 && ((v >> 16) & 0xffu) == 16u * 5u); }       /* base 4 + 2 instances -> last index 5 */
    memcpy(g_args, A[1], sizeof g_args);
    { uint32_t d, v = run1(k_indx, &d); assert(d == 1 && ((v >> 16) & 0xffu) == 16u * 7u); }      /* base 5 + 3 instances -> last index 7 */
    puts("PASS: instance count and base instance of the compact / wide / indexed / indirect draw records reach the shader as InstanceIndex = base + n (last instance 16 * (base + count - 1))");
    lagfx_device_free(g_dev);
    free(g_mem);
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
