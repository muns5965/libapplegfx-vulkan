/* Render -> Compute -> Render -> guest write-back inside ONE 0x43 exec, and the order of that write-back against the stamp (agent E; host / lavapipe only, CPU references).
 *
 *   segment 1 (render, REF_PIPE2 = fragment shader writing a storage buffer): draws a full-cover triangle from REF_VB; the fragment shader writes word i = i*5 + 0x1000 into S_SSBO.
 *   segment 2 (compute, two dispatches): (a) S_SSBO -> S_COUT, o = a*3 + 7   [Render -> Compute: needs segment 1's fragment writes]
 *                                        (b) S_CIN  -> REF_VB, o = a*3 + 7   [Compute -> Render: overwrites the vertex buffer segment 1 READ (write-after-read) with a small triangle]
 *   segment 3 (render, REF_PIPE = constant red): draws REF_VB onto the same colour target with LOAD, so a red triangle appears only if (b) finished and segment 1's colour survived.
 *   write-back: S_COUT carries resource flag 4 (guest wants the bytes). At the moment the stamp cell is written (hook inside the shell's write_memory, BEFORE the store) the guest
 *   memory of S_COUT must already hold the final values: stamp after write-back.
 * Expected values: independent constants (i*5+0x1000)*3+7 for COUT, red centre pixel, and a control exec without the producers (negative control). The control must differ from the
 * full run in exactly the intended places, so a pass cannot be zero-filled memory.
 * SCOPE: lavapipe is a CPU rasteriser executing in recorded order: this pins data flow and stamp / write-back order of the library, NOT GPU visibility on Adreno / Turnip.
 * SPDX-License-Identifier: MIT */
#define wr unit_wr
#define main run_unit_main
#include "arm64-exec-run-unit.c"
#undef main
#undef wr

#ifdef LAGFX_HAVE_VULKAN
#include "protocol/arm64_compute.h"
#include "arm64-compute-kernel.h"      /* k_cmp_spv: o[g] = a[g]*3 + 7 */
#include "arm64-compute-sync-shaders.h" /* k_sy_fs_ssbo_spv: b.d[y*16+x] = (y*16+x)*5 + 0x1000 */
#define S_CIN    30u
#define S_COUT   31u
#define S_CPIPE  32u
#define S_SSBO   35u
#define VPN_CIN   8u
#define VPN_COUT  9u
#define VPN_SSBO  20u
#define NELEM 256u
#define SEG_STRIDE 0x2000u
#define STAMP_PAGE_PFN 8u
/* ---- helpers copied from arm64-compute-sync-lavapipe.c (that file's main cannot be renamed from outside) ---- */
static uint8_t sy_seg[1024]; static uint32_t sy_n;
static void sw32(uint8_t *b, uint32_t v) { memcpy(b, &v, 4); }
static void sw64(uint8_t *b, uint64_t v) { memcpy(b, &v, 8); }
static void srec(uint32_t tag, const void *pay, uint32_t n) { sw32(sy_seg + sy_n, tag); sw32(sy_seg + sy_n + 4, 8 + n); if (n) memcpy(sy_seg + sy_n + 8, pay, n); sy_n += 8 + n; }
static void c_begin(void) { memset(sy_seg, 0, sizeof sy_seg); sy_n = 8; }
static void c_pipe(uint32_t ref) { srec(208, &ref, 4); }
static void c_buf(uint32_t first, uint32_t ref, uint64_t off) { uint8_t r[20]; sw32(r, first); sw32(r + 4, 1); sw32(r + 8, ref); sw64(r + 12, off); srec(203, r, 20); }
static void c_disp(uint64_t gx, uint64_t gy, uint64_t tgx, uint64_t tgy) { uint8_t r[48] = {0}; sw64(r, gx); sw64(r + 8, gy); sw64(r + 16, 1); sw64(r + 24, tgx); sw64(r + 32, tgy); sw64(r + 40, 1); srec(200, r, 48); }
static void c_end(uint64_t va) { sw32(sy_seg, sy_n); sw32(sy_seg + 4, 1u); va_write(va, sy_seg, sy_n); }
static void r_end(uint64_t va) { uint32_t seglen = g_cbn, info = 0; memcpy(g_cb, &seglen, 4); memcpy(g_cb + 4, &info, 4); va_write(va, g_cb, g_cbn); }
typedef struct { uint32_t ref, flags; } sy_res_t;
typedef struct { uint64_t va; uint32_t len; } sy_segd_t;
static void sy_exec(lagfx_protocol_t *p, const sy_res_t *res, uint32_t nres, const sy_segd_t *seg, uint32_t nseg) {
    uint32_t w[3 + 2 * 16 + 4 * 4], n = 0;
    w[n++] = 1; w[n++] = nres; w[n++] = nseg;
    for (uint32_t i = 0; i < nres; i++) { w[n++] = res[i].ref; w[n++] = res[i].flags; }
    for (uint32_t i = 0; i < nseg; i++) { uint64_t off = seg[i].va, l = seg[i].len; memcpy(w + n, &off, 8); n += 2; memcpy(w + n, &l, 8); n += 2; }
    submit(p, 0x43, 0, w, n);
}
static void put_ser_compute_pipe(void) { uint8_t pl[16] = {0}; sw32(pl, 0x33); sw32(pl + 4, 16); sw32(pl + 8, S_CPIPE); va_write(VA_PAY + 0xa00, pl, 16); entry(S_CPIPE, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0xa00); }
static bool sy_cresolver(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx; (void)p; (void)task;
    if (ref != S_CPIPE) return false;
    memset(out, 0, sizeof *out);
    out->spv = malloc(sizeof k_cmp_spv); memcpy(out->spv, k_cmp_spv, sizeof k_cmp_spv); out->spv_len = sizeof k_cmp_spv; strcpy(out->entry, "main");
    out->n_bind = 2;
    out->bind[0] = (lagfx_a64_bind_t){ .binding = 0, .kind = LAGFX_A64_BIND_BUFFER, .metal_index = 0, .writable = 0 };
    out->bind[1] = (lagfx_a64_bind_t){ .binding = 1, .kind = LAGFX_A64_BIND_BUFFER, .metal_index = 1, .writable = 1 };
    return true;
}
static VkShaderModule sy_vs, sy_fs; static VkDescriptorSetLayout sy_dsl; static VkPipelineLayout sy_pl;
static bool ssbo_pipeline(lagfx_protocol_t *p, lagfx_a64_pipeline_src_t *out) {
    struct lagfx_vk_state *vk = ((lagfx_device_t *)p->dev)->vk;
    memset(out, 0, sizeof *out);
    if (!sy_vs) { VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_spv, .pCode = k_vs_spv }; assert(vkCreateShaderModule(vk->device, &ci, NULL, &sy_vs) == VK_SUCCESS); }
    if (!sy_fs) {
        VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_sy_fs_ssbo_spv, .pCode = k_sy_fs_ssbo_spv };
        assert(vkCreateShaderModule(vk->device, &ci, NULL, &sy_fs) == VK_SUCCESS);
        VkDescriptorSetLayoutBinding b = { .binding = 24, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT };
        VkDescriptorSetLayoutCreateInfo dl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b };
        assert(vkCreateDescriptorSetLayout(vk->device, &dl, NULL, &sy_dsl) == VK_SUCCESS);
        VkPipelineLayoutCreateInfo pl = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &sy_dsl };
        assert(vkCreatePipelineLayout(vk->device, &pl, NULL, &sy_pl) == VK_SUCCESS);
    }
    out->desc.vertex_shader = sy_vs, out->desc.fragment_shader = sy_fs;
    out->desc.layout = sy_pl, out->dsl = sy_dsl;
    out->desc.n_vtx_inputs = 1, out->desc.vtx_in_loc[0] = 0, out->desc.vtx_in_comp[0] = 2, out->desc.vtx_stride = 8;
    out->vertex_buffer_index = 0;
    out->desc.blend_set = 1, out->desc.blend_enable = 0, out->desc.blend_src_rgb = out->desc.blend_src_a = VK_BLEND_FACTOR_ONE, out->desc.blend_dst_rgb = out->desc.blend_dst_a = VK_BLEND_FACTOR_ZERO;
    out->desc.color_write_mask = 0xf, out->desc.masks_valid = 1;
    for (int i = 0; i < 4; i++) out->desc.color_write_masks[i] = 0xf;
    out->n_bind = 1;
    out->bind[0].binding = 24, out->bind[0].stage = 1, out->bind[0].metal_index = 0, out->bind[0].kind = LAGFX_A64_BIND_BUFFER, out->bind[0].writable = 1;
    return true;
}
static lagfx_protocol_t *sy_new(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_COMPUTE", "1", 1);
    lagfx_protocol_t *p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    def_task(p, 1);
    build_objects();
    return p;
}
static void sy_done(lagfx_protocol_t *p) { lagfx_a64_exec_drop_task(p, 1); unmk(p); }
static void put_floats_vb(const float *v, uint32_t nfloat) { uint8_t z[0x100] = {0}; va_write((uint64_t)VPN_VB << 14, z, sizeof z); va_write((uint64_t)VPN_VB << 14, v, nfloat * 4u); }
static void rd_guest(uint32_t vpn, void *dst, uint32_t n) { memcpy(dst, g_mem + ((uint64_t)(DATA_PFN0 + vpn) << 14), n); }
static uint32_t inv3_in(uint32_t want) { return (want - 7u) * 0xAAAAAAABu; }

static uint32_t g_cout_at_stamp[NELEM]; static int g_stamp_writes, g_cout_snap_valid;
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) {
    if (len == 4 && gpa >= ((uint64_t)STAMP_PAGE_PFN << 14) && gpa < ((uint64_t)STAMP_PAGE_PFN << 14) + 64) {
        g_stamp_writes++;
        memcpy(g_cout_at_stamp, g_mem + ((uint64_t)(DATA_PFN0 + VPN_COUT) << 14), sizeof g_cout_at_stamp);   /* what the guest would read the instant the cell is visible */
        g_cout_snap_valid = 1;
    }
    return unit_wr(o, gpa, len, src);
}

#define REF_PIPE2_ID 7u
static bool rcr_resolver(void *c, lagfx_protocol_t *p, const lagfx_task_entry_t *t, uint32_t ref, const uint32_t e[3], lagfx_a64_pipeline_src_t *out) {
    if (ref == REF_PIPE2_ID) return ssbo_pipeline(p, out);
    return resolver(c, p, t, ref, e, out);
}

static int g_fail, g_checks;
#define RK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: %s -- ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { uint8_t img[RT_W * RT_H * 4]; uint32_t cout[NELEM]; uint32_t cout_at_stamp[NELEM]; int stamp_writes; uint32_t stamp; bool ok; } rcr_out_t;

static void rcr_run(bool full, rcr_out_t *o) {
    memset(o, 0, sizeof *o);
    lagfx_protocol_t *p = sy_new();
    p->ring_base_pfn = STAMP_PAGE_PFN;                       /* publish the stamp page: the shell then sees every stamp write */
    g_dev->desc.shell.write_memory = wr;                     /* the hooked shell */
    lagfx_a64_exec_set_pipeline_resolver(p, rcr_resolver, NULL);
    lagfx_a64_exec_set_compute_resolver(p, sy_cresolver, NULL);
    put_buffer_object(S_SSBO, 0x800, 0x4000, VPN_SSBO); put_buffer_object(S_COUT, 0x820, 0x4000, VPN_COUT); put_buffer_object(S_CIN, 0x840, 0x4000, VPN_CIN);
    put_ser_compute_pipe();
    { uint8_t pl[16] = {0}; uint32_t ptag = 0xe; memcpy(pl, &ptag, 4); va_write(VA_PAY + 0x520, pl, 16); entry(REF_PIPE2_ID, LAGFX_A64_OBJ_SERIALIZED, 16, VA_PAY + 0x520); }
    const float full_tri[6] = { -1.f, -1.f, 3.f, -1.f, -1.f, 3.f };   /* covers every pixel: the fragment shader writes all 256 words */
    if (full) put_floats_vb(full_tri, 6);
    else { const float zero[6] = {0}; put_floats_vb(zero, 6); }   /* control: nothing produces the vertices, the guest's data is degenerate */
    uint32_t sent[NELEM]; memset(sent, 0xEE, sizeof sent); va_write((uint64_t)VPN_COUT << 14, sent, sizeof sent);
    const float small_tri[6] = { -0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f };
    uint32_t in[NELEM] = {0}; for (uint32_t i = 0; i < 6; i++) { uint32_t bits; memcpy(&bits, &small_tri[i], 4); in[i] = inv3_in(bits); }
    va_write((uint64_t)VPN_CIN << 14, in, sizeof in);
    static const double green[4] = { 0, 1, 0, 1 };
    /* segment 1: render (fragment shader writes S_SSBO) */
    cb_reset(); cb_pass(REF_TEX, 2, green); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE2_ID); cb_vbuf(REF_VB, 0);
    { uint8_t r[24]; uint32_t idx = 0, cnt = 1, ref = S_SSBO; uint64_t off = 0; memcpy(r, &idx, 4); memcpy(r + 4, &cnt, 4); memcpy(r + 8, &ref, 4); memcpy(r + 12, &off, 8); cb_cmd(110, r, 20); }
    cb_draw(0, 3); r_end(VA_CMD);
    uint32_t n1 = g_cbn;
    /* segment 2: compute, two dispatches */
    c_begin();
    c_pipe(S_CPIPE); c_buf(0, S_SSBO, 0); c_buf(1, S_COUT, 0); c_disp(4, 1, 64, 1);
    c_buf(0, S_CIN, 0); c_buf(1, REF_VB, 0); c_disp(4, 1, 64, 1);
    c_end(VA_CMD + SEG_STRIDE);
    uint32_t n2 = sy_n;
    /* segment 3: clear the target (segment 1's own red output, from the fragment shader's colour, is wiped) and draw the compute-written vertex buffer in constant red */
    cb_reset(); cb_pass(REF_TEX, 2, green); cb_viewport(RT_W, RT_H); cb_pipeline(REF_PIPE); cb_vbuf(REF_VB, 0); cb_draw(0, 3); r_end(VA_CMD + 2 * SEG_STRIDE);
    uint32_t n3 = g_cbn;
    sy_segd_t sg[3] = { { VA_CMD, n1 }, { VA_CMD + SEG_STRIDE, n2 }, { VA_CMD + 2 * SEG_STRIDE, n3 } };
    const sy_res_t res[] = { { REF_TEX, 2 }, { REF_VB, 1 }, { REF_PIPE, 0 }, { REF_PIPE2_ID, 0 }, { S_SSBO, 1 }, { S_CIN, 1 }, { S_COUT, 1 | 4 } };
    g_stamp_writes = 0; g_cout_snap_valid = 0;
    if (full) sy_exec(p, res, 7, sg, 3);
    else { sy_segd_t only[1] = { sg[2] }; sy_exec(p, res, 7, only, 1); }   /* control: only the last render segment: no fragment write, no compute */
    lagfx_task_entry_t *te = lagfx_protocol_find_task(p, 1);
    o->ok = te && lagfx_a64_exec_readback_texture(p, te, REF_TEX, o->img, sizeof o->img, NULL, NULL);
    rd_guest(VPN_COUT, o->cout, sizeof o->cout);
    memcpy(o->cout_at_stamp, g_cout_at_stamp, sizeof o->cout_at_stamp);
    o->stamp_writes = g_stamp_writes;
    memcpy(&o->stamp, g_mem + ((uint64_t)STAMP_PAGE_PFN << 14) + 4, 4);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    RK(R->execs == 1 && R->submit_failed == 0, "exec ran once, no submit failure (execs=%llu failed=%llu)", (unsigned long long)R->execs, (unsigned long long)R->submit_failed);
    sy_done(p);
}

int main(void) {
    g_mem = calloc(1, MEM_SIZE);
    setenv("LAGFX_PRESENT_IDLE", "0", 1);
    g_dev = make_device();
    if (!g_dev) return 2;
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    rcr_out_t *F = calloc(1, sizeof *F), *C = calloc(1, sizeof *C);
    rcr_run(true, F); rcr_run(false, C);
    RK(F->ok && C->ok, "readbacks");
    /* Render -> Compute: COUT = (i*5 + 0x1000)*3 + 7 only in the full run; the control runs no producer: COUT keeps the guest's sentinel 0xEEEEEEEE */
    unsigned badF = 0, badC = 0, badS = 0;
    for (uint32_t i = 0; i < NELEM; i++) {
        uint32_t wantF = (i * 5u + 0x1000u) * 3u + 7u, wantC = 0xEEEEEEEEu;
        if (F->cout[i] != wantF && badF++ < 3) printf("  full: COUT[%u]=%08x want %08x\n", i, F->cout[i], wantF);
        if (C->cout[i] != wantC && badC++ < 3) printf("  control: COUT[%u]=%08x want %08x\n", i, C->cout[i], wantC);
        if (F->cout_at_stamp[i] != wantF) badS++;
    }
    RK(badF == 0, "Render -> Compute -> guest write-back: all 256 words of COUT == (i*5+0x1000)*3+7 after the exec (%u bad)", badF);
    RK(badC == 0, "control (no producers): COUT keeps the sentinel everywhere, so the full run's values are not zero-fill or leftovers (%u bad)", badC);
    /* stamp after write-back */
    RK(F->stamp_writes == 1 && F->stamp != 0, "exactly one stamp write for the exec, non-zero (writes=%d stamp=%u)", F->stamp_writes, F->stamp);
    RK(badS == 0, "stamp AFTER write-back: at the instant of the stamp store the guest's COUT already holds the final values (%u words stale)", badS);
    /* Compute -> Render (WAR on the vertex buffer): red triangle in the centre, the segment-1 colour survives at the corner */
    uint32_t cF = px(F->img, 8, 8), cC = px(C->img, 8, 8), kF = px(F->img, 0, 0), kC = px(C->img, 0, 0);
    RK(cF == RED, "Compute -> Render: centre pixel red in the full run (%08x)", cF);
    RK(cC == GREEN, "control: centre is the clear colour (%08x)", cC);
    RK(kF == GREEN && kC == GREEN, "corner is the clear colour in both runs (full %08x control %08x): the triangle is the small one, not the full-cover vertex data segment 1 read", kF, kC);
    RK(px(F->img, 15, 15) == GREEN && px(C->img, 8, 8) == GREEN, "control is green everywhere that matters (nothing drawn)");
    printf("OBSERVED R->C->R: COUT[0]=%08x COUT[255]=%08x stamp=%u stamp_writes=%d centre(full)=%08x centre(control)=%08x corner(full)=%08x corner(control)=%08x\n",
           F->cout[0], F->cout[255], F->stamp, F->stamp_writes, cF, cC, kF, kC);
    /* mutation of the oracle: judge the control against the full run's expectation; it must fail */
    int f0 = g_fail; bool mut = (C->cout[1] == (1u * 5u + 0x1000u) * 3u + 7u) || (cC == RED); g_fail = f0;
    RK(!mut, "oracle mutant (control judged as the full run) is detected");
    lagfx_device_free(g_dev); free(g_mem); free(F); free(C);
    printf("sync-r2c2r-lavapipe: %d checks, %d failed (lavapipe / CPU reference only; NOT Adreno, NOT a device)\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
