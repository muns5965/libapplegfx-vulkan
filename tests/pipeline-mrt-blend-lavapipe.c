/*
 * libapplegfx-vulkan -- real Vulkan pixel verification of per-attachment write mask + blend (S26 PSO 6_13 condition), lavapipe.
 * tests/pipeline-mrt-blend-lavapipe.c
 *
 * SPDX-License-Identifier: MIT
 *
 * SCOPE: host (lavapipe or whatever Vulkan device the loader gives) test of the pipeline BUILDER (lagfx_pipeline_build) with a real VkPipeline, real draw, real read-back.
 * NOT Adreno correctness, NOT the production executor path (arm64_exec_run.c pipeline_for is re-implemented here in 6 lines: n_color / independent_blend / color_formats),
 * NOT PSO-verified beyond the single dump pso_6_13 (a real S26 descriptor copied from tests/pipeline-color-decode-unit.c; PSO id keys nothing here, the CONDITIONS do):
 *   RT0 BGRA8 (Metal 80) writeMask 0, blend off | RT1 RGBA16F (115) writeMask 0, blend off | RT2 R32Float (55) writeMask R (8), blend ON src ONE dst ONE (alpha 1/0), add.
 * Shaders: hand-written GLSL compiled with glslangValidator (source below, SPIR-V embedded); every fragment output location is written.
 * Expected values are worked out by hand from Vulkan blend semantics and from the pre-fill constants; they do not depend on the code under test. RT0/RT1/RT3 "unchanged" is
 * additionally compared against a control render of the same pre-fill WITHOUT the draw. The "pre-fix" cases are the mutation check: they build the descriptor the way the
 * code behaved before slot_blend existed (attachment i copies attachment 0's blend state) and MUST produce the wrong pixel (RT2 = 0.5 overwrite, RT3 G = 0.8 overwrite).
 * Inputs: (a) fields set directly; (b) lagfx_a64_decode_color_att + lagfx_a64_blend_to_desc on the real descriptor bytes, then n_color / color_formats / independent_blend set
 * as pipeline_for does. There is no real 4-attachment dump: the 4-attachment case is (a)-style only (synthetic, RT3 values chosen by hand, not from a dump).
 * Exit 77 = SKIP (no Vulkan device / format cannot be a blendable colour attachment / no independentBlend), the reason is printed.
 *
 * Fragment shaders (GLSL 450):
 *   vertex:  full-screen triangle from gl_VertexIndex
 *   f3: o0 = (1,0,0,1)  o1 = (.9,.9,.9,.9)  o2 = (.5,.5,.5,.5)
 *   f4: f3 + o3 = (.9,.8,.7,.5)
 */
#undef NDEBUG   /* the asserts ARE the test */
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include "protocol/arm64_pipeline.h"
#include <vulkan/vulkan.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 8
#define H 8
#define MEM 4096

static const uint32_t k_vs_spv[] = {
    0x07230203,0x00010000,0x0008000b,0x0000002b,0x00000000,0x00020011,0x00000001,0x0006000b,
    0x00000001,0x4c534c47,0x6474732e,0x3035342e,0x00000000,0x0003000e,0x00000000,0x00000001,
    0x0007000f,0x00000000,0x00000004,0x6e69616d,0x00000000,0x0000000c,0x0000001d,0x00030003,
    0x00000002,0x000001c2,0x00040005,0x00000004,0x6e69616d,0x00000000,0x00030005,0x00000009,
    0x00000070,0x00060005,0x0000000c,0x565f6c67,0x65747265,0x646e4978,0x00007865,0x00060005,
    0x0000001b,0x505f6c67,0x65567265,0x78657472,0x00000000,0x00060006,0x0000001b,0x00000000,
    0x505f6c67,0x7469736f,0x006e6f69,0x00070006,0x0000001b,0x00000001,0x505f6c67,0x746e696f,
    0x657a6953,0x00000000,0x00070006,0x0000001b,0x00000002,0x435f6c67,0x4470696c,0x61747369,
    0x0065636e,0x00070006,0x0000001b,0x00000003,0x435f6c67,0x446c6c75,0x61747369,0x0065636e,
    0x00030005,0x0000001d,0x00000000,0x00040047,0x0000000c,0x0000000b,0x0000002a,0x00030047,
    0x0000001b,0x00000002,0x00050048,0x0000001b,0x00000000,0x0000000b,0x00000000,0x00050048,
    0x0000001b,0x00000001,0x0000000b,0x00000001,0x00050048,0x0000001b,0x00000002,0x0000000b,
    0x00000003,0x00050048,0x0000001b,0x00000003,0x0000000b,0x00000004,0x00020013,0x00000002,
    0x00030021,0x00000003,0x00000002,0x00030016,0x00000006,0x00000020,0x00040017,0x00000007,
    0x00000006,0x00000002,0x00040020,0x00000008,0x00000007,0x00000007,0x00040015,0x0000000a,
    0x00000020,0x00000001,0x00040020,0x0000000b,0x00000001,0x0000000a,0x0004003b,0x0000000b,
    0x0000000c,0x00000001,0x0004002b,0x0000000a,0x0000000e,0x00000001,0x0004002b,0x0000000a,
    0x00000010,0x00000002,0x00040017,0x00000017,0x00000006,0x00000004,0x00040015,0x00000018,
    0x00000020,0x00000000,0x0004002b,0x00000018,0x00000019,0x00000001,0x0004001c,0x0000001a,
    0x00000006,0x00000019,0x0006001e,0x0000001b,0x00000017,0x00000006,0x0000001a,0x0000001a,
    0x00040020,0x0000001c,0x00000003,0x0000001b,0x0004003b,0x0000001c,0x0000001d,0x00000003,
    0x0004002b,0x0000000a,0x0000001e,0x00000000,0x0004002b,0x00000006,0x00000020,0x40000000,
    0x0004002b,0x00000006,0x00000022,0x3f800000,0x0004002b,0x00000006,0x00000025,0x00000000,
    0x00040020,0x00000029,0x00000003,0x00000017,0x00050036,0x00000002,0x00000004,0x00000000,
    0x00000003,0x000200f8,0x00000005,0x0004003b,0x00000008,0x00000009,0x00000007,0x0004003d,
    0x0000000a,0x0000000d,0x0000000c,0x000500c4,0x0000000a,0x0000000f,0x0000000d,0x0000000e,
    0x000500c7,0x0000000a,0x00000011,0x0000000f,0x00000010,0x0004006f,0x00000006,0x00000012,
    0x00000011,0x0004003d,0x0000000a,0x00000013,0x0000000c,0x000500c7,0x0000000a,0x00000014,
    0x00000013,0x00000010,0x0004006f,0x00000006,0x00000015,0x00000014,0x00050050,0x00000007,
    0x00000016,0x00000012,0x00000015,0x0003003e,0x00000009,0x00000016,0x0004003d,0x00000007,
    0x0000001f,0x00000009,0x0005008e,0x00000007,0x00000021,0x0000001f,0x00000020,0x00050050,
    0x00000007,0x00000023,0x00000022,0x00000022,0x00050083,0x00000007,0x00000024,0x00000021,
    0x00000023,0x00050051,0x00000006,0x00000026,0x00000024,0x00000000,0x00050051,0x00000006,
    0x00000027,0x00000024,0x00000001,0x00070050,0x00000017,0x00000028,0x00000026,0x00000027,
    0x00000025,0x00000022,0x00050041,0x00000029,0x0000002a,0x0000001d,0x0000001e,0x0003003e,
    0x0000002a,0x00000028,0x000100fd,0x00010038,
};
static const uint32_t k_fs3_spv[] = {
    0x07230203,0x00010000,0x0008000b,0x00000013,0x00000000,0x00020011,0x00000001,0x0006000b,
    0x00000001,0x4c534c47,0x6474732e,0x3035342e,0x00000000,0x0003000e,0x00000000,0x00000001,
    0x0008000f,0x00000004,0x00000004,0x6e69616d,0x00000000,0x00000009,0x0000000d,0x00000010,
    0x00030010,0x00000004,0x00000007,0x00030003,0x00000002,0x000001c2,0x00040005,0x00000004,
    0x6e69616d,0x00000000,0x00030005,0x00000009,0x0000306f,0x00030005,0x0000000d,0x0000316f,
    0x00030005,0x00000010,0x0000326f,0x00040047,0x00000009,0x0000001e,0x00000000,0x00040047,
    0x0000000d,0x0000001e,0x00000001,0x00040047,0x00000010,0x0000001e,0x00000002,0x00020013,
    0x00000002,0x00030021,0x00000003,0x00000002,0x00030016,0x00000006,0x00000020,0x00040017,
    0x00000007,0x00000006,0x00000004,0x00040020,0x00000008,0x00000003,0x00000007,0x0004003b,
    0x00000008,0x00000009,0x00000003,0x0004002b,0x00000006,0x0000000a,0x3f800000,0x0004002b,
    0x00000006,0x0000000b,0x00000000,0x0007002c,0x00000007,0x0000000c,0x0000000a,0x0000000b,
    0x0000000b,0x0000000a,0x0004003b,0x00000008,0x0000000d,0x00000003,0x0004002b,0x00000006,
    0x0000000e,0x3f666666,0x0007002c,0x00000007,0x0000000f,0x0000000e,0x0000000e,0x0000000e,
    0x0000000e,0x0004003b,0x00000008,0x00000010,0x00000003,0x0004002b,0x00000006,0x00000011,
    0x3f000000,0x0007002c,0x00000007,0x00000012,0x00000011,0x00000011,0x00000011,0x00000011,
    0x00050036,0x00000002,0x00000004,0x00000000,0x00000003,0x000200f8,0x00000005,0x0003003e,
    0x00000009,0x0000000c,0x0003003e,0x0000000d,0x0000000f,0x0003003e,0x00000010,0x00000012,
    0x000100fd,0x00010038,
};
static const uint32_t k_fs4_spv[] = {
    0x07230203,0x00010000,0x0008000b,0x00000017,0x00000000,0x00020011,0x00000001,0x0006000b,
    0x00000001,0x4c534c47,0x6474732e,0x3035342e,0x00000000,0x0003000e,0x00000000,0x00000001,
    0x0009000f,0x00000004,0x00000004,0x6e69616d,0x00000000,0x00000009,0x0000000d,0x00000010,
    0x00000013,0x00030010,0x00000004,0x00000007,0x00030003,0x00000002,0x000001c2,0x00040005,
    0x00000004,0x6e69616d,0x00000000,0x00030005,0x00000009,0x0000306f,0x00030005,0x0000000d,
    0x0000316f,0x00030005,0x00000010,0x0000326f,0x00030005,0x00000013,0x0000336f,0x00040047,
    0x00000009,0x0000001e,0x00000000,0x00040047,0x0000000d,0x0000001e,0x00000001,0x00040047,
    0x00000010,0x0000001e,0x00000002,0x00040047,0x00000013,0x0000001e,0x00000003,0x00020013,
    0x00000002,0x00030021,0x00000003,0x00000002,0x00030016,0x00000006,0x00000020,0x00040017,
    0x00000007,0x00000006,0x00000004,0x00040020,0x00000008,0x00000003,0x00000007,0x0004003b,
    0x00000008,0x00000009,0x00000003,0x0004002b,0x00000006,0x0000000a,0x3f800000,0x0004002b,
    0x00000006,0x0000000b,0x00000000,0x0007002c,0x00000007,0x0000000c,0x0000000a,0x0000000b,
    0x0000000b,0x0000000a,0x0004003b,0x00000008,0x0000000d,0x00000003,0x0004002b,0x00000006,
    0x0000000e,0x3f666666,0x0007002c,0x00000007,0x0000000f,0x0000000e,0x0000000e,0x0000000e,
    0x0000000e,0x0004003b,0x00000008,0x00000010,0x00000003,0x0004002b,0x00000006,0x00000011,
    0x3f000000,0x0007002c,0x00000007,0x00000012,0x00000011,0x00000011,0x00000011,0x00000011,
    0x0004003b,0x00000008,0x00000013,0x00000003,0x0004002b,0x00000006,0x00000014,0x3f4ccccd,
    0x0004002b,0x00000006,0x00000015,0x3f333333,0x0007002c,0x00000007,0x00000016,0x0000000e,
    0x00000014,0x00000015,0x00000011,0x00050036,0x00000002,0x00000004,0x00000000,0x00000003,
    0x000200f8,0x00000005,0x0003003e,0x00000009,0x0000000c,0x0003003e,0x0000000d,0x0000000f,
    0x0003003e,0x00000010,0x00000012,0x0003003e,0x00000013,0x00000016,0x000100fd,0x00010038,
};

static const uint8_t pso_6_13[188] = {0x0e,0x00,0x00,0x00,0xbc,0x00,0x00,0x00,0x0d,0x00,0x00,0x00,0xa9,0x00,0x00,0x00,0x04,0x00,0x04,0x19,0x00,0x00,0x00,0x08,0x04,0x48,0x00,0x00,0x00,0x01,0x04,0x0c,0x00,0x00,0x00,0x02,0x04,0x0b,0x00,0x00,0x00,0x63,0x6f,0x6d,0x2e,0x61,0x70,0x70,0x6c,0x65,0x2e,0x63,0x6f,0x72,0x65,0x61,0x6e,0x69,0x6d,0x61,0x74,0x69,0x6f,0x6e,0x2e,0x50,0x42,0x47,0x52,0x41,0x42,0x73,0x6f,0x76,0x58,0x6d,0x77,0x5f,0x54,0x70,0x72,0x63,0x41,0x33,0x58,0x68,0x66,0x00,0x03,0x00,0x00,0x00,0x10,0x00,0x00,0x00,0x2f,0x00,0x00,0x00,0x42,0x00,0x00,0x00,0x05,0x00,0x04,0x00,0x00,0x00,0x00,0x01,0x04,0x50,0x00,0x00,0x00,0x04,0x04,0x05,0x00,0x00,0x00,0x07,0x04,0x05,0x00,0x00,0x00,0x09,0x04,0x00,0x00,0x00,0x00,0x03,0x00,0x04,0x01,0x00,0x00,0x00,0x01,0x04,0x73,0x00,0x00,0x00,0x09,0x04,0x00,0x00,0x00,0x00,0x05,0x00,0x04,0x02,0x00,0x00,0x00,0x01,0x04,0x37,0x00,0x00,0x00,0x02,0x04,0x01,0x00,0x00,0x00,0x04,0x04,0x01,0x00,0x00,0x00,0x09,0x04,0x08,0x00,0x00,0x00,0x00,0x00,0x00};


static uint8_t g_mem[MEM];
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > MEM) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > MEM) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }

static struct lagfx_vk_state *g_vk;
static int g_checks, g_fail;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; printf("  FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_vk->phys_device, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    abort();
}

/* one attachment of a test configuration */
typedef struct { VkFormat fmt; unsigned bpp; float clr[4]; } att_t;
typedef struct { unsigned n; att_t a[4]; const uint32_t *fs; size_t fs_bytes; } cfg_t;

/* Build the pipeline from `d0` (the caller's descriptor; modules / render pass filled here), draw one full-screen triangle (if do_draw) over the cleared attachments and read
 * every attachment back into out[i] (W*H*bpp bytes). Returns false when the pipeline did not build. */
static bool render(const cfg_t *c, const lagfx_pipeline_desc_t *d0, bool legacy, bool do_draw, uint8_t *out[4]) {
    VkDevice dev = g_vk->device;
    VkShaderModule vs, fs;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_vs_spv, .pCode = k_vs_spv };
    assert(vkCreateShaderModule(dev, &ci, NULL, &vs) == VK_SUCCESS);
    ci.codeSize = c->fs_bytes, ci.pCode = c->fs; assert(vkCreateShaderModule(dev, &ci, NULL, &fs) == VK_SUCCESS);
    VkRenderPass rp = VK_NULL_HANDLE;
    if (legacy) {
        VkAttachmentDescription ad[4]; VkAttachmentReference ar[4];
        for (unsigned i = 0; i < c->n; i++) {
            ad[i] = (VkAttachmentDescription){ .format = c->a[i].fmt, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
            ar[i] = (VkAttachmentReference){ i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        }
        VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = c->n, .pColorAttachments = ar };
        VkSubpassDependency dep = { .srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT };
        VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = c->n, .pAttachments = ad, .subpassCount = 1, .pSubpasses = &sp, .dependencyCount = 1, .pDependencies = &dep };
        assert(vkCreateRenderPass(dev, &rpi, NULL, &rp) == VK_SUCCESS);
    }
    lagfx_pipeline_desc_t d = *d0;
    d.vertex_shader = vs, d.fragment_shader = fs, d.layout = g_vk->empty_layout, d.color_format = c->a[0].fmt;
    d.vertex_spv = k_vs_spv, d.vertex_spv_bytes = sizeof k_vs_spv, d.fragment_spv = c->fs, d.fragment_spv_bytes = c->fs_bytes, d.caps_enabled = g_vk->caps_enabled;
    d.vertex_entry_point = d.fragment_entry_point = "main";
    if (legacy) d.render_pass = (uint64_t)(uintptr_t)rp, d.subpass = 0;
    VkPipeline pipe = VK_NULL_HANDLE;
    bool built = lagfx_pipeline_build(dev, &d, &pipe) == LAGFX_OK && pipe;
    VkImage img[4]; VkDeviceMemory im[4]; VkImageView view[4]; VkBuffer rb[4]; VkDeviceMemory rm[4]; void *rmap[4];
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (built) {
        for (unsigned i = 0; i < c->n; i++) {
            VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = c->a[i].fmt, .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1,
                .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
            assert(vkCreateImage(dev, &ii, NULL, &img[i]) == VK_SUCCESS);
            VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img[i], &mr);
            VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
            assert(vkAllocateMemory(dev, &ai, NULL, &im[i]) == VK_SUCCESS); assert(vkBindImageMemory(dev, img[i], im[i], 0) == VK_SUCCESS);
            VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = c->a[i].fmt, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            assert(vkCreateImageView(dev, &vi, NULL, &view[i]) == VK_SUCCESS);
            VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)W * H * c->a[i].bpp, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
            assert(vkCreateBuffer(dev, &bi, NULL, &rb[i]) == VK_SUCCESS);
            vkGetBufferMemoryRequirements(dev, rb[i], &mr);
            VkMemoryAllocateInfo bai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
            assert(vkAllocateMemory(dev, &bai, NULL, &rm[i]) == VK_SUCCESS); assert(vkBindBufferMemory(dev, rb[i], rm[i], 0) == VK_SUCCESS);
            assert(vkMapMemory(dev, rm[i], 0, VK_WHOLE_SIZE, 0, &rmap[i]) == VK_SUCCESS);
            memset(rmap[i], 0xCD, (size_t)W * H * c->a[i].bpp);
        }
        if (legacy) { VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = c->n, .pAttachments = view, .width = W, .height = H, .layers = 1 };
                      assert(vkCreateFramebuffer(dev, &fi, NULL, &fb) == VK_SUCCESS); }
        VkCommandBufferAllocateInfo ca = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_vk->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
        VkCommandBuffer cb; assert(vkAllocateCommandBuffers(dev, &ca, &cb) == VK_SUCCESS);
        VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        assert(vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS);
        VkClearValue clr[4]; for (unsigned i = 0; i < 4; i++) memset(&clr[i], 0, sizeof clr[i]);
        for (unsigned i = 0; i < c->n; i++) memcpy(clr[i].color.float32, c->a[i].clr, sizeof c->a[i].clr);
        VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        PFN_vkCmdBeginRendering begin = NULL; PFN_vkCmdEndRendering end = NULL;
        if (legacy) {
            VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { W, H } }, .clearValueCount = c->n, .pClearValues = clr };
            vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
        } else {
            VkImageMemoryBarrier b[4];
            for (unsigned i = 0; i < c->n; i++) b[i] = (VkImageMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img[i], .subresourceRange = sr };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, c->n, b);
            begin = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRendering"); if (!begin) begin = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR");
            end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRendering"); if (!end) end = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR");
            assert(begin && end);
            VkRenderingAttachmentInfo ra[4];
            for (unsigned i = 0; i < c->n; i++) ra[i] = (VkRenderingAttachmentInfo){ .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view[i], .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = clr[i] };
            VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { W, H } }, .layerCount = 1, .colorAttachmentCount = c->n, .pColorAttachments = ra };
            begin(cb, &ri);
        }
        if (do_draw) {
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            VkViewport vp = { 0, 0, W, H, 0, 1 }; VkRect2D sc = { { 0, 0 }, { W, H } };
            vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
            vkCmdDraw(cb, 3, 1, 0, 0);
        }
        if (legacy) vkCmdEndRenderPass(cb);
        else {
            end(cb);
            VkImageMemoryBarrier b[4];
            for (unsigned i = 0; i < c->n; i++) b[i] = (VkImageMemoryBarrier){ .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img[i], .subresourceRange = sr };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, c->n, b);
        }
        for (unsigned i = 0; i < c->n; i++) {
            VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
            vkCmdCopyImageToBuffer(cb, img[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb[i], 1, &cp);
        }
        assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
        VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
        assert(vkQueueSubmit(g_vk->graphics_queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS);
        assert(vkQueueWaitIdle(g_vk->graphics_queue) == VK_SUCCESS);
        for (unsigned i = 0; i < c->n; i++) memcpy(out[i], rmap[i], (size_t)W * H * c->a[i].bpp);
        vkFreeCommandBuffers(dev, g_vk->cmd_pool, 1, &cb);
        for (unsigned i = 0; i < c->n; i++) {
            vkDestroyBuffer(dev, rb[i], NULL); vkFreeMemory(dev, rm[i], NULL);
            vkDestroyImageView(dev, view[i], NULL); vkDestroyImage(dev, img[i], NULL); vkFreeMemory(dev, im[i], NULL);
        }
        if (fb) vkDestroyFramebuffer(dev, fb, NULL);
        vkDestroyPipeline(dev, pipe, NULL);
    }
    if (rp) vkDestroyRenderPass(dev, rp, NULL);
    vkDestroyShaderModule(dev, vs, NULL); vkDestroyShaderModule(dev, fs, NULL);
    return built;
}

/* ---- configurations (pre-fill constants; expected values below are worked out from these by hand) ---- */
static const cfg_t CFG3 = { 3, { { VK_FORMAT_B8G8R8A8_UNORM, 4, { 0.1f, 0.2f, 0.3f, 0.4f } },       /* RT0 (R,G,B,A) = .1 .2 .3 .4 -> bytes B,G,R,A = 76.5 51 25.5 102 (round either way: +-1) */
                              { VK_FORMAT_R16G16B16A16_SFLOAT, 8, { 0.5f, 0.25f, 0.125f, 1.0f } }, /* exact in half: 0x3800 0x3400 0x3000 0x3C00 */
                              { VK_FORMAT_R32_SFLOAT, 4, { 0.25f, 0, 0, 0 } } },
                            k_fs3_spv, sizeof k_fs3_spv };
static const cfg_t CFG4 = { 4, { { VK_FORMAT_B8G8R8A8_UNORM, 4, { 0.1f, 0.2f, 0.3f, 0.4f } },
                              { VK_FORMAT_R16G16B16A16_SFLOAT, 8, { 0.5f, 0.25f, 0.125f, 1.0f } },
                              { VK_FORMAT_R32_SFLOAT, 4, { 0.25f, 0, 0, 0 } },
                              { VK_FORMAT_R8G8B8A8_UNORM, 4, { 0.2f, 0.4f, 0.6f, 0.8f } } },     /* RT3 bytes R,G,B,A = 51 102 153 204 (exact) */
                            k_fs4_spv, sizeof k_fs4_spv };

static bool all_same(const uint8_t *p, unsigned bpp) { for (unsigned i = 1; i < W * H; i++) if (memcmp(p, p + (size_t)i * bpp, bpp)) return false; return true; }
static bool near_(int a, int b) { return abs(a - b) <= 1; }

typedef struct { float rt2; int rt3_g; bool rt0_written; } want_t;   /* rt2: expected R32F value; rt3_g: expected RT3 byte G (4-att only; < 0 = n/a); rt0_written: RT0 overwritten with (1,0,0,1) */

/* Run one case on one render path and check every attachment. `base` = control images (same pre-fill, no draw). */
static void run_case(const char *name, const cfg_t *c, const lagfx_pipeline_desc_t *d, bool legacy, want_t w) {
    uint8_t *img[4], *base[4];
    for (unsigned i = 0; i < c->n; i++) { img[i] = malloc((size_t)W * H * c->a[i].bpp); base[i] = malloc((size_t)W * H * c->a[i].bpp); }
    const bool b1 = render(c, d, legacy, false, base), b2 = render(c, d, legacy, true, img);
    const char *path = legacy ? "legacy" : "dynamic";
    printf("case %-34s [%s]: built=%d\n", name, path, (int)(b1 && b2));
    CHECK(b1 && b2, "%s [%s]: pipeline did not build", name, path);
    if (b1 && b2) {
        /* control: pre-fill exactly as hand-computed (RT0 +-1 for the .5 rounding cases, RT3 exact, RT1 half bit patterns, RT2 exact) */
        const uint8_t *b0 = base[0];
        CHECK(near_(b0[0], 77) && near_(b0[1], 51) && near_(b0[2], 26) && near_(b0[3], 102), "%s [%s]: control RT0 bytes %u %u %u %u", name, path, b0[0], b0[1], b0[2], b0[3]);
        const uint16_t *h = (const uint16_t *)base[1];
        CHECK(h[0] == 0x3800 && h[1] == 0x3400 && h[2] == 0x3000 && h[3] == 0x3C00, "%s [%s]: control RT1 halves %04x %04x %04x %04x", name, path, h[0], h[1], h[2], h[3]);
        float f; memcpy(&f, base[2], 4); CHECK(f == 0.25f, "%s [%s]: control RT2 = %g", name, path, (double)f);
        if (c->n == 4) CHECK(base[3][0] == 51 && base[3][1] == 102 && base[3][2] == 153 && base[3][3] == 204, "%s [%s]: control RT3", name, path);
        for (unsigned i = 0; i < c->n; i++) CHECK(all_same(base[i], c->a[i].bpp) && all_same(img[i], c->a[i].bpp), "%s [%s]: RT%u not uniform", name, path, i);
        /* RT0 */
        if (!w.rt0_written) CHECK(!memcmp(img[0], base[0], 4), "%s [%s]: RT0 (writeMask 0) CHANGED: %u %u %u %u", name, path, img[0][0], img[0][1], img[0][2], img[0][3]);
        else CHECK(img[0][0] == 0 && img[0][1] == 0 && img[0][2] == 255 && img[0][3] == 255, "%s [%s]: RT0 expected overwrite (B,G,R,A = 0 0 255 255), got %u %u %u %u", name, path, img[0][0], img[0][1], img[0][2], img[0][3]);
        /* RT1 (writeMask 0 in every case except the all-0xf one, which is not used here) */
        CHECK(!memcmp(img[1], base[1], 8) || w.rt0_written, "%s [%s]: RT1 (writeMask 0) CHANGED", name, path);
        if (w.rt0_written) { const uint16_t *g = (const uint16_t *)img[1]; CHECK(g[0] == 0x3B33 || g[0] == 0x3B34, "%s [%s]: RT1 expected overwrite with .9 (half 0x3B33), got %04x", name, path, g[0]); }
        /* RT2 */
        memcpy(&f, img[2], 4);
        CHECK(fabsf(f - w.rt2) < 1e-6f, "%s [%s]: RT2 = %g, expected %g", name, path, (double)f, (double)w.rt2);
        /* RT3 */
        if (c->n == 4) {
            CHECK(img[3][0] == 51 && img[3][2] == 153 && img[3][3] == 204, "%s [%s]: RT3 channels outside the writeMask changed: %u %u %u", name, path, img[3][0], img[3][2], img[3][3]);
            CHECK(near_(img[3][1], w.rt3_g), "%s [%s]: RT3 G = %u, expected %d", name, path, img[3][1], w.rt3_g);
        }
        printf("  RT0 %u %u %u %u | RT1 %04x | RT2 %g%s\n", img[0][0], img[0][1], img[0][2], img[0][3], ((const uint16_t *)img[1])[0], (double)f, c->n == 4 ? "" : "");
        if (c->n == 4) printf("  RT3 %u %u %u %u\n", img[3][0], img[3][1], img[3][2], img[3][3]);
    }
    for (unsigned i = 0; i < c->n; i++) { free(img[i]); free(base[i]); }
}

/* ---- descriptors ---- */
#define F_ONE VK_BLEND_FACTOR_ONE
#define F_ZERO VK_BLEND_FACTOR_ZERO
static const VkFormat FM3[4] = { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_SFLOAT, VK_FORMAT_UNDEFINED };

/* what pipeline_for sets for nslots > 1 (arm64_exec_run.c): n_color, independent_blend (device feature), one format per slot; color_format = fmts[0] */
static void as_pipeline_for(lagfx_pipeline_desc_t *d, const VkFormat f[4], unsigned n) {
    d->n_color = (uint8_t)n; d->independent_blend = g_vk->have_independent_blend;
    for (unsigned i = 0; i < 4; i++) d->color_formats[i] = (uint32_t)f[i];
    d->color_format = f[0];
}
static void set_slot(lagfx_pipeline_desc_t *d, int i, int en, uint32_t sr, uint32_t dr, uint32_t orr, uint32_t sa, uint32_t da, uint32_t oa) {
    d->slot_blend[i].set = 1, d->slot_blend[i].enable = (uint8_t)en, d->slot_blend[i].src_rgb = sr, d->slot_blend[i].dst_rgb = dr, d->slot_blend[i].op_rgb = orr;
    d->slot_blend[i].src_a = sa, d->slot_blend[i].dst_a = da, d->slot_blend[i].op_a = oa;
}
/* (a) fields set directly: RT0 off (ONE/ONE_MINUS_SRC_ALPHA like the dump), RT1 off, RT2 ON ONE/ONE add, alpha ONE/ZERO */
static void desc_direct3(lagfx_pipeline_desc_t *d) {
    memset(d, 0, sizeof *d);
    d->blend_set = 1; d->blend_enable = 0; d->blend_src_rgb = d->blend_src_a = F_ONE; d->blend_dst_rgb = d->blend_dst_a = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; d->blend_op_rgb = d->blend_op_a = VK_BLEND_OP_ADD;
    d->color_write_mask = 0; d->masks_valid = 1;
    d->color_write_masks[0] = 0; d->color_write_masks[1] = 0; d->color_write_masks[2] = VK_COLOR_COMPONENT_R_BIT; d->color_write_masks[3] = 0xf;
    set_slot(d, 1, 0, F_ONE, F_ZERO, VK_BLEND_OP_ADD, F_ONE, F_ZERO, VK_BLEND_OP_ADD);
    set_slot(d, 2, 1, F_ONE, F_ONE, VK_BLEND_OP_ADD, F_ONE, F_ZERO, VK_BLEND_OP_ADD);
    as_pipeline_for(d, FM3, 3);
}
/* (b) real descriptor bytes through the production decode + mapping */
static bool desc_decoded3(lagfx_pipeline_desc_t *d) {
    memset(d, 0, sizeof *d);
    lagfx_a64_blend_t o; lagfx_a64_decode_color_att(pso_6_13, sizeof pso_6_13, &o);
    if (!o.found || o.n_att != 3 || o.slot[0].pixfmt != 80 || o.slot[1].pixfmt != 115 || o.slot[2].pixfmt != 55) return false;   /* Metal BGRA8Unorm, RGBA16Float, R32Float */
    if (!lagfx_a64_blend_to_desc(&o, d)) return false;
    as_pipeline_for(d, FM3, 3);
    return true;
}
/* pre-fix A: attachment i copies attachment 0's blend state (slot_blend never set), masks as decoded -> RT2 mask R, blend OFF */
static void prefix_a(lagfx_pipeline_desc_t *d) { for (int i = 1; i < 4; i++) d->slot_blend[i].set = 0; }
/* pre-fix B: additionally the old single mask: every attachment writeMask 0xf (masks_valid = 0), blend of RT0 = off */
static void prefix_b(lagfx_pipeline_desc_t *d) { prefix_a(d); d->masks_valid = 0; d->color_write_mask = 0xf; }

static void desc_direct4(lagfx_pipeline_desc_t *d) {
    desc_direct3(d);
    d->color_write_masks[3] = VK_COLOR_COMPONENT_G_BIT;   /* RT3: G only */
    set_slot(d, 3, 1, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, F_ONE, F_ZERO, VK_BLEND_OP_ADD);
    const VkFormat f4[4] = { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM };
    as_pipeline_for(d, f4, 4);
}

static bool fmt_ok(VkFormat f, bool blend) {
    VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(g_vk->phys_device, f, &p);
    VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | (blend ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT : 0);
    bool ok = (p.optimalTilingFeatures & need) == need;
    printf("device: %-28s colour attachment%s%s: %s\n", f == VK_FORMAT_R32_SFLOAT ? "R32_SFLOAT" : f == VK_FORMAT_R8G8B8A8_UNORM ? "R8G8B8A8_UNORM" : f == VK_FORMAT_B8G8R8A8_UNORM ? "B8G8R8A8_UNORM" : "R16G16B16A16_SFLOAT",
           blend ? " + BLEND" : "", " + TRANSFER_SRC", ok ? "yes" : "NO");
    return ok;
}

int main(void) {
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.opaque = (void *)0xfeedu; dd.shell.create_task = cb_create_task; dd.shell.destroy_task = cb_destroy_task; dd.shell.map_memory = cb_map; dd.shell.unmap_memory = cb_unmap;
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 1;
    char *err = NULL; lagfx_device_t *dv = lagfx_device_new(&dd, &err);
    if (!dv || !dv->vk || !dv->vk->initialized) { puts("SKIP: no Vulkan device"); return 77; }
    g_vk = dv->vk;
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(g_vk->phys_device, &pp);
    printf("device: %s (apiVersion %u.%u) independentBlend=%d dynamicRendering=%d\n", pp.deviceName, VK_VERSION_MAJOR(pp.apiVersion), VK_VERSION_MINOR(pp.apiVersion), (int)g_vk->have_independent_blend, (int)g_vk->have_dynamic_rendering);
    if (!g_vk->have_independent_blend) { puts("SKIP: independentBlend is not enabled on this device: per-attachment write masks / blend cannot differ (VUID 00605)"); return 77; }
    if (!fmt_ok(VK_FORMAT_R32_SFLOAT, true)) { puts("SKIP: R32_SFLOAT cannot be a blendable colour attachment on this device"); return 77; }
    if (!fmt_ok(VK_FORMAT_B8G8R8A8_UNORM, true) || !fmt_ok(VK_FORMAT_R16G16B16A16_SFLOAT, false)) { puts("SKIP: BGRA8 / RGBA16F colour attachment unsupported"); return 77; }
    const bool have4 = fmt_ok(VK_FORMAT_R8G8B8A8_UNORM, true);
    int planned = 0, skipped = 0;
    const want_t good3 = { 0.75f, -1, false }, fix_a3 = { 0.5f, -1, false }, fix_b3 = { 0.5f, -1, true };   /* pre-fix A: overwrite 0.5; pre-fix B: RT0/RT1 also overwritten */
    const want_t good4 = { 0.75f, 153, false }, fix_a4 = { 0.5f, 204, false };                           /* RT3 G: .8*.5 + .4*(1-.5) = .6 -> 153 ; overwrite = .8 -> 204 */

    /* (b) first: the real descriptor must map to the same fields as (a) */
    lagfx_pipeline_desc_t da, db;
    desc_direct3(&da);
    bool dec = desc_decoded3(&db);
    CHECK(dec, "pso_6_13 did not decode as 3 attachments (80/115/55)");
    if (dec) {
        CHECK(db.masks_valid && db.color_write_masks[0] == 0 && db.color_write_masks[1] == 0 && db.color_write_masks[2] == VK_COLOR_COMPONENT_R_BIT, "decoded masks %x %x %x", db.color_write_masks[0], db.color_write_masks[1], db.color_write_masks[2]);
        CHECK(!db.blend_enable && db.blend_set, "decoded RT0 blend must be off");
        CHECK(db.slot_blend[1].set && !db.slot_blend[1].enable, "decoded RT1 blend must be off");
        CHECK(db.slot_blend[2].set && db.slot_blend[2].enable && db.slot_blend[2].src_rgb == F_ONE && db.slot_blend[2].dst_rgb == F_ONE && db.slot_blend[2].op_rgb == VK_BLEND_OP_ADD &&
              db.slot_blend[2].src_a == F_ONE && db.slot_blend[2].dst_a == F_ZERO && db.slot_blend[2].op_a == VK_BLEND_OP_ADD, "decoded RT2 blend != ONE/ONE add (alpha 1/0)");
        CHECK(!memcmp(&db.slot_blend[2], &da.slot_blend[2], sizeof da.slot_blend[2]) && !memcmp(db.color_write_masks, da.color_write_masks, 3 * sizeof(uint32_t)), "decoded desc differs from the hand-set one");
    }
    for (int pass = 0; pass < 2; pass++) {
        const bool legacy = pass == 0;
        if (!legacy && !g_vk->have_dynamic_rendering) { printf("SKIP (part): dynamic rendering not available: dynamic path cases not run\n"); skipped += 7; planned += 7; continue; }
        planned += 7;
        run_case("3att direct (fix)", &CFG3, &da, legacy, good3);
        if (dec) run_case("3att decoded pso_6_13 (fix)", &CFG3, &db, legacy, good3); else { skipped++; }
        lagfx_pipeline_desc_t x = da; prefix_a(&x); run_case("3att PRE-FIX A (slot copies RT0)", &CFG3, &x, legacy, fix_a3);
        x = da; prefix_b(&x); run_case("3att PRE-FIX B (mask 0xf, blend off)", &CFG3, &x, legacy, fix_b3);
        {   /* independentBlend = 0 descriptor (what pipeline_for gives a device without the feature): every attachment gets attachment 0's state (mask 0, blend off), so RT2 is NEVER written
             * (stays 0.25) although slot 2 carries mask R + ONE/ONE: documents the real behaviour (counted as blend_indep_mismatch by pipeline_for; see pipeline-e2e-pso613-lavapipe). */
            lagfx_pipeline_desc_t x0 = da; x0.independent_blend = 0;
            run_case("3att independent_blend=0 (att 0 state for all)", &CFG3, &x0, legacy, (want_t){ 0.25f, -1, false });
        }
        if (have4) {
            lagfx_pipeline_desc_t d4; desc_direct4(&d4);
            run_case("4att direct (fix)", &CFG4, &d4, legacy, good4);
            prefix_a(&d4); run_case("4att PRE-FIX A (slot copies RT0)", &CFG4, &d4, legacy, fix_a4);
        } else { puts("SKIP (part): R8G8B8A8_UNORM blend unsupported: 4-attachment cases not run"); skipped += 2; }
    }
    printf("%s: planned %d cases, executed %d, skipped %d; %d checks, %d failed\n", g_fail ? "FAIL" : "PASS", planned, planned - skipped, skipped, g_checks, g_fail);
    lagfx_device_free(dv);
    return g_fail ? 1 : 0;
}
