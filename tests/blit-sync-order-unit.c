/* Barrier ordering of the Render / Compute / Blit / Host dependency planner (src/translate/blit_ops.c, docs/blit-sync-matrix.md): records the transitions an encoder stream emits for
 * Render->Blit, Blit->Compute, Compute->Render (and the host read-back) and asserts srcStage / dstStage / srcAccess / dstAccess. Needs no Vulkan device (cb = VK_NULL_HANDLE: plan + log only).
 * SPDX-License-Identifier: MIT */
#include "translate/blit_ops.h"
#include <stdio.h>
#include <string.h>

#ifndef LAGFX_HAVE_VULKAN
int main(void) { printf("SKIP: built without Vulkan\n"); return 77; }
#else
static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __func__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define EQ(a, b, what) CHECK((a) == (b), what ": got 0x%x want 0x%x", (unsigned)(a), (unsigned)(b))

#define ST VkPipelineStageFlags
static const ST RENDER_RD_ST = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
static const VkAccessFlags RENDER_WR = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
static const VkAccessFlags RENDER_RD = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_INPUT_ATTACHMENT_READ_BIT;
static const ST COMPUTE_ST = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
static const VkAccessFlags COMPUTE_RD = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;

static void test_render_to_blit(void) {
    lagfx_sync_t s; lagfx_sync_init(&s);
    CHECK(!lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_RENDER, true), "the first group needs no barrier");
    CHECK(lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_BLIT, true), "render -> blit");
    EQ(s.nrec, 1u, "one record");
    const lagfx_sync_rec_t *r = &s.rec[0];
    CHECK(r->from == LAGFX_DOM_RENDER && r->to == LAGFX_DOM_BLIT, "domains");
    EQ(r->m.src_stage, RENDER_RD_ST, "src stage (every render stage)");
    EQ(r->m.src_access, RENDER_WR, "src access (attachment + shader writes)");
    EQ(r->m.dst_stage, VK_PIPELINE_STAGE_TRANSFER_BIT, "dst stage");
    EQ(r->m.dst_access, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, "dst access");
}
static void test_blit_to_compute(void) {
    lagfx_sync_t s; lagfx_sync_init(&s);
    lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_BLIT, true);
    CHECK(lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_COMPUTE, true), "blit -> compute");
    const lagfx_sync_rec_t *r = &s.rec[0];
    EQ(r->m.src_stage, VK_PIPELINE_STAGE_TRANSFER_BIT, "src stage");
    EQ(r->m.src_access, VK_ACCESS_TRANSFER_WRITE_BIT, "src access");
    EQ(r->m.dst_stage, COMPUTE_ST, "dst stage");
    EQ(r->m.dst_access, COMPUTE_RD | VK_ACCESS_SHADER_WRITE_BIT, "dst access");
}
static void test_compute_to_render(void) {
    lagfx_sync_t s; lagfx_sync_init(&s);
    lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_COMPUTE, true);
    CHECK(lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_RENDER, true), "compute -> render");
    const lagfx_sync_rec_t *r = &s.rec[0];
    EQ(r->m.src_stage, COMPUTE_ST, "src stage");
    EQ(r->m.src_access, VK_ACCESS_SHADER_WRITE_BIT, "src access");
    EQ(r->m.dst_stage, RENDER_RD_ST, "dst stage");
    EQ(r->m.dst_access, RENDER_RD | RENDER_WR, "dst access");
    CHECK(r->m.dst_stage & VK_PIPELINE_STAGE_VERTEX_INPUT_BIT && r->m.dst_access & VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT, "vertex buffers written by a kernel are visible to vertex fetch");
    CHECK(r->m.dst_stage & VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT && r->m.dst_access & VK_ACCESS_INDIRECT_COMMAND_READ_BIT, "indirect draw arguments written by a kernel are visible");
}
/* a pass that only read: WAR needs an execution dependency, no source access */
static void test_read_only_prev_and_same_domain(void) {
    lagfx_sync_t s; lagfx_sync_init(&s);
    lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_BLIT, false);   /* e.g. a copy that only read */
    lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_COMPUTE, true);
    EQ(s.rec[0].m.src_access, 0u, "read-only previous group: no source access");
    EQ(s.rec[0].m.src_stage, VK_PIPELINE_STAGE_TRANSFER_BIT, "...but still an execution dependency on its stage");
    lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_COMPUTE, true);   /* compute -> compute (serial dispatches) */
    CHECK(s.nrec == 2 && s.rec[1].from == LAGFX_DOM_COMPUTE && s.rec[1].to == LAGFX_DOM_COMPUTE, "same-domain groups are ordered too");
    EQ(s.rec[1].m.src_access, VK_ACCESS_SHADER_WRITE_BIT, "compute -> compute src access");
    lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_BLIT, true); lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_BLIT, true);
    EQ(s.rec[3].m.src_access, VK_ACCESS_TRANSFER_WRITE_BIT, "blit -> blit (copy then copy of the same resource)");
    EQ(s.rec[3].m.dst_access, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, "blit -> blit dst access");
}
static void test_full_sequence_and_host(void) {
    lagfx_sync_t s; lagfx_sync_init(&s);
    const lagfx_dom_t seq[] = { LAGFX_DOM_RENDER, LAGFX_DOM_BLIT, LAGFX_DOM_COMPUTE, LAGFX_DOM_RENDER, LAGFX_DOM_BLIT, LAGFX_DOM_HOST };
    for (unsigned i = 0; i < 6; i++) lagfx_sync_enter(&s, VK_NULL_HANDLE, seq[i], seq[i] != LAGFX_DOM_HOST);
    EQ(s.nbarriers, 5u, "5 transitions for 6 groups");
    for (unsigned i = 0; i < 5; i++) CHECK(s.rec[i].from == seq[i] && s.rec[i].to == seq[i + 1], "order of record %u", i);
    const lagfx_sync_rec_t *h = &s.rec[4];
    EQ(h->m.src_stage, VK_PIPELINE_STAGE_TRANSFER_BIT, "host: src stage");
    EQ(h->m.src_access, VK_ACCESS_TRANSFER_WRITE_BIT, "host: src access");
    EQ(h->m.dst_stage, VK_PIPELINE_STAGE_HOST_BIT, "host: dst stage");
    EQ(h->m.dst_access, VK_ACCESS_HOST_READ_BIT, "host: dst access (availability for the read-back)");
}
/* every transition: a source access bit is only ever paired with a stage that can perform it, and nothing is asked of the host except reads */
static void test_invariants(void) {
    for (int p = 1; p < LAGFX_DOM_COUNT; p++) for (int n = 1; n < LAGFX_DOM_COUNT; n++) for (int w = 0; w < 2; w++) {
        lagfx_sync_masks_t m; CHECK(lagfx_sync_plan((lagfx_dom_t)p, w, (lagfx_dom_t)n, &m), "plan %d -> %d", p, n);
        if (m.src_access & VK_ACCESS_TRANSFER_WRITE_BIT) CHECK(m.src_stage & VK_PIPELINE_STAGE_TRANSFER_BIT, "%d->%d transfer write without transfer stage", p, n);
        if (m.src_access & VK_ACCESS_SHADER_WRITE_BIT) CHECK(m.src_stage & (VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT), "%d->%d shader write without shader stage", p, n);
        if (m.src_access & VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT) CHECK(m.src_stage & VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, "%d->%d colour write stage", p, n);
        if (m.dst_access & VK_ACCESS_TRANSFER_READ_BIT) CHECK(m.dst_stage & VK_PIPELINE_STAGE_TRANSFER_BIT, "%d->%d transfer read stage", p, n);
        if (m.dst_access & VK_ACCESS_HOST_READ_BIT) CHECK(m.dst_stage & VK_PIPELINE_STAGE_HOST_BIT, "%d->%d host read stage", p, n);
        if (n == LAGFX_DOM_HOST) CHECK(m.dst_access == VK_ACCESS_HOST_READ_BIT, "%d->host asks only for host reads", p);
        if (!w) CHECK(m.src_access == 0, "%d read-only src access", p);
        CHECK(m.src_stage && m.dst_stage, "%d->%d stages non-empty", p, n);
    }
    lagfx_sync_masks_t m; CHECK(!lagfx_sync_plan(LAGFX_DOM_NONE, true, LAGFX_DOM_BLIT, &m) && !lagfx_sync_plan(LAGFX_DOM_BLIT, true, LAGFX_DOM_NONE, &m), "NONE needs no dependency");
}
static void test_image_transition_logged(void) {
    lagfx_sync_t s; lagfx_sync_init(&s);
    VkImageSubresourceRange rg = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    lagfx_sync_enter(&s, VK_NULL_HANDLE, LAGFX_DOM_RENDER, true);
    lagfx_sync_enter_image(&s, VK_NULL_HANDLE, LAGFX_DOM_BLIT, true, (VkImage)(uintptr_t)1, &rg, lagfx_sync_layout_for(LAGFX_USE_COLOR_ATTACH), lagfx_sync_layout_for(LAGFX_USE_XFER_SRC));
    CHECK(s.nrec == 1 && s.rec[0].image && s.rec[0].old_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && s.rec[0].new_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, "layout change logged with the transition");
    lagfx_sync_t f; lagfx_sync_init(&f);   /* first use of an image: layout-only barrier from TOP_OF_PIPE, no source access */
    CHECK(lagfx_sync_enter_image(&f, VK_NULL_HANDLE, LAGFX_DOM_BLIT, true, (VkImage)(uintptr_t)1, &rg, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) && f.rec[0].m.src_stage == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT && f.rec[0].m.src_access == 0, "first image use");
    EQ(lagfx_sync_layout_for(LAGFX_USE_SAMPLED), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "sampled layout");
    EQ(lagfx_sync_layout_for(LAGFX_USE_STORAGE), VK_IMAGE_LAYOUT_GENERAL, "storage layout");
    EQ(lagfx_sync_layout_for(LAGFX_USE_XFER_DST), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, "transfer dst layout");
}
int main(void) {
    test_render_to_blit(); test_blit_to_compute(); test_compute_to_render(); test_read_only_prev_and_same_domain(); test_full_sequence_and_host(); test_invariants(); test_image_transition_logged();
    printf("blit-sync-order-unit: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
#endif
