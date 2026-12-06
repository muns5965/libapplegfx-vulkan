/* LAGFX_SYNC_PLANNER: the same render -> compute -> blit -> host command stream recorded in the OLD conservative mode (ALL_COMMANDS barrier after every blit command) and in the planner
 * mode (hazard barriers between blit commands of a segment + one exit barrier), executed on lavapipe with the Khronos validation layer AND its synchronization validation (hazard
 * detection) when installed. Asserts: identical final bytes in both modes, equal to a CPU model, zero validation errors, the barrier counters; a negative control proves the layer would
 * flag a missing barrier; a seeded random sequence test (copies / fills with all hazard kinds, same-buffer ranges) compares both modes with the CPU model.
 * Host-verified only. The default (planner off) must not change before this has been run on a device.  SPDX-License-Identifier: MIT */
#include "protocol/arm64_blit_glue.h"
#include "blit-vk-harness.h"
#include "blit-sync-planner-shader.h"

#ifndef LAGFX_HAVE_VULKAN
int main(void) { printf("SKIP: built without Vulkan\n"); return 77; }
#else
static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void bobj(lagfx_a64_obj_t *o, const h_buf_t *b) { memset(o, 0, sizeof *o); o->kind = LAGFX_A64_BUFFER; o->buf = b->b; o->length = b->n; }

typedef struct {
    VkImage img; VkDeviceMemory img_mem; VkImageView view; VkRenderPass rp; VkFramebuffer fb;
    VkDescriptorSetLayout dsl; VkPipelineLayout pl; VkPipeline pipe; VkDescriptorPool dp; VkDescriptorSet ds;
    h_buf_t s1, d[6], stage;
} rig_t;
static rig_t R;

static void rig_make(void) {
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { 16, 16, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    assert(vkCreateImage(g_dev, &ci, NULL, &R.img) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, R.img, &mr);
    VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = h_memtype(mr.memoryTypeBits, 0) };
    assert(vkAllocateMemory(g_dev, &mai, NULL, &R.img_mem) == VK_SUCCESS); assert(vkBindImageMemory(g_dev, R.img, R.img_mem, 0) == VK_SUCCESS);
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = R.img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    assert(vkCreateImageView(g_dev, &vi, NULL, &R.view) == VK_SUCCESS);
    VkAttachmentDescription at = { .format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_GENERAL };
    VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ar };
    VkSubpassDependency dep[2] = {   /* the layout transition at the end of the pass is ordered by an explicit dependency; the cross-domain barriers under test come after it */
        { .srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
          .srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT },
        { .srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
          .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT } };
    VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &at, .subpassCount = 1, .pSubpasses = &sp, .dependencyCount = 2, .pDependencies = dep };
    assert(vkCreateRenderPass(g_dev, &rpi, NULL, &R.rp) == VK_SUCCESS);
    VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = R.rp, .attachmentCount = 1, .pAttachments = &R.view, .width = 16, .height = 16, .layers = 1 };
    assert(vkCreateFramebuffer(g_dev, &fi, NULL, &R.fb) == VK_SUCCESS);
    VkDescriptorSetLayoutBinding lb[2] = { { 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL }, { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = lb };
    assert(vkCreateDescriptorSetLayout(g_dev, &dli, NULL, &R.dsl) == VK_SUCCESS);
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &R.dsl };
    assert(vkCreatePipelineLayout(g_dev, &pli, NULL, &R.pl) == VK_SUCCESS);
    VkShaderModule sm; VkShaderModuleCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_bsp_comp_spv, .pCode = k_bsp_comp_spv };
    assert(vkCreateShaderModule(g_dev, &smi, NULL, &sm) == VK_SUCCESS);
    VkComputePipelineCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = sm, .pName = "main" }, .layout = R.pl };
    assert(vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpi, NULL, &R.pipe) == VK_SUCCESS);
    vkDestroyShaderModule(g_dev, sm, NULL);
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 } };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps };
    assert(vkCreateDescriptorPool(g_dev, &dpi, NULL, &R.dp) == VK_SUCCESS);
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = R.dp, .descriptorSetCount = 1, .pSetLayouts = &R.dsl };
    assert(vkAllocateDescriptorSets(g_dev, &dai, &R.ds) == VK_SUCCESS);
    R.s1 = h_buf_make(1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    for (int i = 0; i < 6; i++) R.d[i] = h_buf_make(1024, 0);
    R.stage = h_buf_make(64, 0);
    VkDescriptorImageInfo di = { .imageView = R.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorBufferInfo bi = { R.s1.b, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w[2] = { { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = R.ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &di },
                                  { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = R.ds, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi } };
    vkUpdateDescriptorSets(g_dev, 2, w, 0, NULL);
}

/* The stream's expected result (CPU model) */
static void expect(uint8_t d[6][1024]) {
    uint32_t s1[256]; for (uint32_t g = 0; g < 256; g++) s1[g] = 0xFF0000FFu + g;
    memset(d, 0, 6 * 1024);
    memcpy(d[0], s1, 1024);                                        /* D1 = S1 */
    for (int i = 0; i < 128; i++) memcpy(d[1] + 4 * i, (uint32_t[]){ 0xABCD0123u }, 4);   /* D2[0..512) = pattern */
    memcpy(d[1] + 256, d[0], 256);                                 /* D2[256..512) = D1[0..256) */
    for (int i = 0; i < 256; i++) { d[2][4 * i] = 0xFF; d[2][4 * i + 1] = 0; d[2][4 * i + 2] = 0; d[2][4 * i + 3] = 0xFF; }   /* D3 = the image */
    memcpy(d[3], d[2], 512);                                       /* D4 = D3[0..512) */
    memset(d[4], 0x11, 1024); memset(d[4] + 3, 0x5A, 38);          /* D5: initial 0x11, bytes 3..40 = 0x5A */
    memcpy(d[5], d[1], 512);                                       /* D6 = D2[0..512) */
}

static void dom(VkCommandBuffer cb, lagfx_sync_t *sy, bool planner, lagfx_dom_t d, bool will_write) {
    if (planner) lagfx_sync_enter(sy, cb, d, will_write);
    else if (d == LAGFX_DOM_HOST) {   /* what the executed path does for a host read: host_barrier + barrier */
        VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    } else if (sy->cur != LAGFX_DOM_NONE) h_all_barrier(cb);
    if (!planner) sy->cur = d;
}

/* one dispatched blit command, the way lagfx_a64_blit_op wraps the recorders */
#define BLIT_CMD(cb, stmt) do { lagfx_a64g_blit_before_op(); stmt; lagfx_a64g_blit_after_op(cb); } while (0)

static void record_stream(VkCommandBuffer cb, bool planner) {
    lagfx_sync_t sy; lagfx_sync_init(&sy);
    lagfx_a64_obj_t s1, d[6], im; bobj(&s1, &R.s1); for (int i = 0; i < 6; i++) bobj(&d[i], &R.d[i]);
    memset(&im, 0, sizeof im); im.kind = LAGFX_A64_TEXTURE; im.img = R.img; im.format = VK_FORMAT_R8G8B8A8_UNORM; im.img_type = VK_IMAGE_TYPE_2D; im.width = im.height = 16; im.depth = 1; im.mips = im.layers = 1; im.bpp = 4;
    /* RENDER: clear the image (colour attachment write) */
    dom(cb, &sy, planner, LAGFX_DOM_RENDER, true);
    VkClearValue cv = { .color = { .float32 = { 1.0f, 0.0f, 0.0f, 1.0f } } };
    VkRenderPassBeginInfo rb = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = R.rp, .framebuffer = R.fb, .renderArea = { { 0, 0 }, { 16, 16 } }, .clearValueCount = 1, .pClearValues = &cv };
    vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE); vkCmdEndRenderPass(cb);
    /* COMPUTE: S1[g] = pack(image(g)) + g */
    dom(cb, &sy, planner, LAGFX_DOM_COMPUTE, true);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, R.pl, 0, 1, &R.ds, 0, NULL);
    vkCmdDispatch(cb, 4, 1, 1);
    /* BLIT segment */
    dom(cb, &sy, planner, LAGFX_DOM_BLIT, true);
    lagfx_a64g_bsync_begin(cb);
    BLIT_CMD(cb, lagfx_a64g_buffer_copy(cb, &s1, 0, &d[0], 0, 1024));                                                     /* 1: S1 -> D1 */
    { lagfx_a64g_fillplan_t fp; lagfx_a64g_fill_plan_pattern(0, 512, &fp);
      BLIT_CMD(cb, lagfx_a64g_fill_record(cb, &d[1], &fp, 0xABCD0123u, VK_NULL_HANDLE, 0)); }                              /* 2: fill D2[0..512) */
    BLIT_CMD(cb, lagfx_a64g_buffer_copy(cb, &d[0], 0, &d[1], 256, 256));                                                  /* 3: D1[0..256) -> D2[256..512): RAW on D1, WAW on D2 */
    { lagfx_a64g_bufimg_t gp; const uint64_t org[3] = { 0, 0, 0 }, sz[3] = { 16, 16, 1 };
      lagfx_a64g_why_t w = lagfx_a64g_bufimg_plan(&d[2], &im, 0, 64, 0, org, sz, 0, 0, false, &gp); assert(w == LAGFX_A64G_OK);
      BLIT_CMD(cb, lagfx_a64g_bufimg_record(cb, &d[2], &im, &gp, false)); }                                               /* 4: image -> D3 */
    BLIT_CMD(cb, lagfx_a64g_buffer_copy(cb, &d[2], 0, &d[3], 0, 512));                                                    /* 5: D3 -> D4: RAW on D3 */
    { memset(R.stage.p, 0x5A, 8); lagfx_a64g_fillplan_t fp; lagfx_a64g_fill_plan_byte(3, 38, &fp);
      BLIT_CMD(cb, assert(lagfx_a64g_fill_record(cb, &d[4], &fp, 0x5A5A5A5Au, R.stage.b, 8) == LAGFX_A64G_OK)); }         /* 6: unaligned byte fill of D5, independent */
    BLIT_CMD(cb, lagfx_a64g_buffer_copy(cb, &d[1], 0, &d[5], 0, 512));                                                    /* 7: D2 -> D6 */
    lagfx_a64g_bsync_end(cb);
    /* HOST read-back */
    dom(cb, &sy, planner, LAGFX_DOM_HOST, false);
}
static void reset_buffers(void) { memset(R.d[4].p, 0x11, 1024); for (int i = 0; i < 6; i++) if (i != 4) memset(R.d[i].p, 0, 1024); memset(R.s1.p, 0, 1024); }

static void test_stream(void) {
    uint8_t want[6][1024]; expect(want);
    uint8_t got[2][6][1024];
    lagfx_a64g_sync_stats_t st[2];
    for (int mode = 0; mode < 2; mode++) {
        for (int rep = 0; rep < 3; rep++) {
            lagfx_a64g_sync_set_planner(mode); lagfx_a64g_sync_stats_reset(); reset_buffers();
            VkCommandBuffer cb = h_cb_begin(); record_stream(cb, mode == 1); h_cb_end(cb);
            for (int i = 0; i < 6; i++) memcpy(got[mode][i], R.d[i].p, 1024);
            lagfx_a64g_sync_stats_get(&st[mode]);
            for (int i = 0; i < 6; i++) CHECK(!memcmp(got[mode][i], want[i], 1024), "mode %d rep %d: buffer D%d differs from the CPU model", mode, rep, i + 1);
        }
    }
    for (int i = 0; i < 6; i++) CHECK(!memcmp(got[0][i], got[1][i], 1024), "D%d differs between the conservative and the planner mode", i + 1);
    printf("stream, conservative mode: barrier_all=%llu planned=%llu exit=%llu elided=%llu segments=%llu commands=%llu\n", (unsigned long long)st[0].barrier_all, (unsigned long long)st[0].barrier_planned, (unsigned long long)st[0].barrier_exit,
           (unsigned long long)st[0].elided, (unsigned long long)st[0].segments, (unsigned long long)st[0].commands);
    printf("stream, planner mode     : barrier_all=%llu planned=%llu exit=%llu elided=%llu segments=%llu commands=%llu\n", (unsigned long long)st[1].barrier_all, (unsigned long long)st[1].barrier_planned, (unsigned long long)st[1].barrier_exit,
           (unsigned long long)st[1].elided, (unsigned long long)st[1].segments, (unsigned long long)st[1].commands);
    CHECK(st[0].barrier_all == 7 && st[0].barrier_planned == 0 && st[0].barrier_exit == 0 && st[0].elided == 0 && st[0].segments == 0 && st[0].commands == 7, "conservative counters");
    CHECK(st[1].barrier_all == 0 && st[1].barrier_planned == 2 && st[1].barrier_exit == 1 && st[1].elided == 7 && st[1].segments == 1 && st[1].commands == 7, "planner counters (2 hazards: commands 3 and 5; 7 per-command barriers folded)");
}

/* the layer must flag a missing barrier, otherwise "zero validation errors" above would prove nothing */
static void test_negative_control(unsigned *expected_errs) {
    if (!g_syncval_on) { printf("SKIP negative control: synchronization validation is not available (layer %s)\n", g_val_on ? "present without VK_EXT_validation_features" : "absent"); return; }
    lagfx_a64g_sync_set_planner(0);
    const unsigned before = g_valerr;
    g_quiet = true;   /* the error is the point */
    VkCommandBuffer cb = h_cb_begin();
    vkCmdFillBuffer(cb, R.d[0].b, 0, 256, 0x01010101u);
    VkBufferCopy c = { 0, 0, 256 }; vkCmdCopyBuffer(cb, R.d[0].b, R.d[1].b, 1, &c);   /* RAW with no barrier */
    h_cb_end(cb);
    g_quiet = false;
    *expected_errs = g_valerr - before;
    CHECK(*expected_errs > 0, "negative control: the validation layer did not flag a RAW hazard without a barrier");
    printf("negative control: %u synchronization-validation error(s) for a copy of a just-filled buffer without a barrier\n", *expected_errs);
}

/* ---- seeded random sequences: copies (also inside one buffer) and fills of 4 buffers, all hazard kinds; both modes against a CPU model ---- */
static uint64_t g_rng = 0x2545F4914F6CDD1Dull;
static uint64_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return g_rng; }
typedef struct { int kind, a, b; uint32_t so, dof, n, pat; } rop_t;
static void test_random(void) {
    const unsigned NB = 4, SZ = 256;
    h_buf_t bufs[2][4];
    for (int m = 0; m < 2; m++) for (unsigned i = 0; i < NB; i++) bufs[m][i] = h_buf_make(SZ, 0);
    unsigned tot_planned = 0, tot_exit = 0, tot_elided = 0, tot_cmds = 0, seqs = 0;
    for (unsigned s = 0; s < 150; s++) {
        rop_t ops[14]; unsigned nop = 2 + (unsigned)(rnd() % 12);
        uint8_t cpu[4][256], init[4][256];
        for (unsigned i = 0; i < NB; i++) for (unsigned k = 0; k < SZ; k++) init[i][k] = (uint8_t)(rnd() | 1u);
        unsigned good = 0;
        for (unsigned o = 0; o < nop; o++) {
            rop_t r; r.kind = (int)(rnd() % 3); r.a = (int)(rnd() % NB); r.b = (int)(rnd() % NB); r.n = 4 * (1 + (uint32_t)(rnd() % 20)); r.so = 4 * (uint32_t)(rnd() % 40); r.dof = 4 * (uint32_t)(rnd() % 40); r.pat = (uint32_t)rnd();
            if (r.so + r.n > SZ || r.dof + r.n > SZ) { r.so = 0; r.dof = 128 * (uint32_t)(rnd() & 1); }
            if (r.kind == 0 && r.a == r.b && r.so < r.dof + r.n && r.dof < r.so + r.n) r.kind = 1;   /* overlapping copy inside one buffer is refused: use a fill instead */
            ops[good++] = r;
        }
        nop = good;
        memcpy(cpu, init, sizeof cpu);
        for (unsigned o = 0; o < nop; o++) {
            const rop_t *r = &ops[o];
            if (r->kind == 0) { uint8_t t[256]; memcpy(t, cpu[r->a] + r->so, r->n); memcpy(cpu[r->b] + r->dof, t, r->n); }
            else for (uint32_t k = 0; k < r->n; k += 4) memcpy(cpu[r->b] + r->dof + k, &r->pat, 4);
        }
        for (int mode = 0; mode < 2; mode++) {
            for (unsigned i = 0; i < NB; i++) memcpy(bufs[mode][i].p, init[i], SZ);
            lagfx_a64_obj_t ob[4]; for (unsigned i = 0; i < NB; i++) bobj(&ob[i], &bufs[mode][i]);
            lagfx_a64g_sync_set_planner(mode); lagfx_a64g_sync_stats_reset();
            VkCommandBuffer cb = h_cb_begin();
            lagfx_a64g_bsync_begin(cb);
            for (unsigned o = 0; o < nop; o++) {
                const rop_t *r = &ops[o];
                if (r->kind == 0) BLIT_CMD(cb, assert(lagfx_a64g_buffer_copy(cb, &ob[r->a], r->so, &ob[r->b], r->dof, r->n) == LAGFX_A64G_OK));
                else { lagfx_a64g_fillplan_t fp; lagfx_a64g_fill_plan_pattern(r->dof, r->n, &fp); BLIT_CMD(cb, assert(lagfx_a64g_fill_record(cb, &ob[r->b], &fp, r->pat, VK_NULL_HANDLE, 0) == LAGFX_A64G_OK)); }
            }
            lagfx_a64g_bsync_end(cb);
            dom(cb, &(lagfx_sync_t){ .cur = LAGFX_DOM_BLIT, .wrote = true }, mode == 1, LAGFX_DOM_HOST, false);
            h_cb_end(cb);
            for (unsigned i = 0; i < NB; i++) CHECK(!memcmp(bufs[mode][i].p, cpu[i], SZ), "sequence %u mode %d: buffer %u differs from the CPU model", s, mode, i);
            if (mode == 1) { lagfx_a64g_sync_stats_t st; lagfx_a64g_sync_stats_get(&st); tot_planned += st.barrier_planned; tot_exit += st.barrier_exit; tot_elided += st.elided; tot_cmds += st.commands;
                             CHECK(st.barrier_all == 0, "sequence %u: planner mode fell back to ALL_COMMANDS barriers (%llu)", s, (unsigned long long)st.barrier_all); }
        }
        seqs++;
    }
    printf("random sequences: %u, %u blit commands in planner mode: %u hazard barriers + %u exit barriers emitted instead of %u per-command ALL_COMMANDS barriers (%u elided)\n", seqs, tot_cmds, tot_planned, tot_exit, tot_cmds, tot_elided);
    CHECK(tot_planned + tot_exit < tot_cmds, "the planner emitted no fewer barriers than the old mode");
    for (int m = 0; m < 2; m++) for (unsigned i = 0; i < NB; i++) h_buf_free(&bufs[m][i]);
}

/* fallbacks: a command that announced nothing, and commands outside a segment, keep the old ALL_COMMANDS barrier (counted) */
static void test_fallbacks(void) {
    lagfx_a64g_sync_set_planner(1); lagfx_a64g_sync_stats_reset();
    lagfx_a64_obj_t a, b; bobj(&a, &R.d[0]); bobj(&b, &R.d[1]);
    VkCommandBuffer cb = h_cb_begin();
    BLIT_CMD(cb, lagfx_a64g_buffer_copy(cb, &a, 0, &b, 0, 64));   /* outside a segment */
    lagfx_a64g_bsync_begin(cb);
    lagfx_a64g_blit_before_op(); lagfx_a64g_blit_after_op(cb);    /* a command that recorded without announcing its accesses (stand-in) */
    lagfx_a64g_bsync_end(cb);
    h_cb_end(cb);
    lagfx_a64g_sync_stats_t st; lagfx_a64g_sync_stats_get(&st);
    CHECK(st.barrier_all == 2 && st.elided == 0 && st.barrier_exit == 0, "fallback counters: all=%llu elided=%llu exit=%llu", (unsigned long long)st.barrier_all, (unsigned long long)st.elided, (unsigned long long)st.barrier_exit);
    lagfx_a64g_sync_set_planner(-1);
}

int main(void) {
    if (!h_vk_init(true)) { printf("SKIP: no Vulkan device\n"); return 77; }
    printf("validation layer: %s, synchronization validation: %s\n", g_val_on ? "on" : "absent", g_syncval_on ? "on" : "unavailable");
    rig_make();
    unsigned neg = 0;
    test_stream();
    test_random();
    test_fallbacks();
    test_negative_control(&neg);
    CHECK(g_valerr == neg, "%u validation errors besides the %u of the negative control", g_valerr - neg, neg);
    printf("%d checks, %d failed, %u validation errors (excluding the negative control)\n", g_checks, g_fail, g_valerr - neg);
    printf(g_fail ? "FAIL\n" : "ALL PASS\n");
    return g_fail != 0;
}
#endif
