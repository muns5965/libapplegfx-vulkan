/* The 4cd952bb stroke pipelines (macOS setup "Hello" stroke; Adreno 840 run 13:19, PSO 105 / 103 / 81 / 214): REAL shaders from the device dump, LINE_LIST, vertex layout
 * {Float2 @0, Half4 @8}, stride 16, the guest's blend (ONE, ONE_MINUS_SRC_ALPHA) into an R16G16B16A16_SFLOAT target - on lavapipe, against an independent CPU model.
 *
 * Defect covered: the reflected vertex function reads TWO float4 inputs (loc0 = float4 from a Float2 attribute, loc1 = float4 from a Half4 attribute), so the builder's "sanity
 * floor" of the stride (the sum of the reflected component counts x 4 = 32) was larger than the PSO's real stride (16) and the Vulkan binding got stride 32: vertex i was fetched
 * from byte 32 * i, i.e. from guest vertex 2 * i, and past the end of the guest's data for the second half of the draw. The floor must be the bytes the attributes really occupy.
 *
 * Fixtures (tests/fixtures, copied from the device dump /tmp/s26-1319/export/dump): stroke_vs_lib_b605a589.bin (air.vertexFetchFunction), stroke_fs_lib_8dfc23ea.bin
 * (TcmaA2LlnXhfcu), vtxdesc_pso_105.bin (the whole tag-0xe pipeline descriptor). The shaders are translated with the current translator exactly as the resolver does.
 * Model: K horizontal segments through pixel centres, each its own colour (straight alpha half4); the model is the premultiply the fragment function computes (rgb * a in half
 * precision, a) blended over a zero clear with ONE / ONE_MINUS_SRC_ALPHA. No tone mapping, no clamping, no NaN replacement. Segment end pixels are excluded from the compare
 * (line end rules are the driver's), everything else - including every pixel that must stay untouched - is compared bit for bit.
 * Lavapipe says nothing about how Adreno rasterizes lines; it proves the vertex fetch and the pipeline state the builder produces. */
#include "air/bitcode_reader.h"
#include "air2spirv/metallib_extract.h"
#include "air2spv/spv_reflect.h"
#include "air2spv/translate.h"
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "protocol/arm64_pipeline.h"
#include "vulkan/instance.h"
#include "vulkan/pipeline_build.h"
#include "vulkan/vtx_caps.h"
#include <vulkan/vulkan.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t g_mem[4096];
static bool rd(void *o, uint64_t gpa, uint64_t len, void *dst) { (void)o; if (gpa + len > sizeof g_mem) return false; memcpy(dst, g_mem + gpa, len); return true; }
static bool wr(void *o, uint64_t gpa, uint64_t len, const void *src) { (void)o; if (gpa + len > sizeof g_mem) return false; memcpy(g_mem + gpa, src, len); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; }
static lagfx_task_t *cb_create_task(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void cb_destroy_task(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool cb_map(void *a, lagfx_task_t *t, uint64_t o, const lagfx_physical_range_t *r, size_t c, bool ro) { (void)a; (void)t; (void)o; (void)r; (void)c; (void)ro; return true; }
static bool cb_unmap(void *a, lagfx_task_t *t, uint64_t o, uint64_t l) { (void)a; (void)t; (void)o; (void)l; return true; }
static struct lagfx_vk_state *g_vk;

static uint8_t *slurp(const char *name, size_t *n) {
    char path[512]; snprintf(path, sizeof path, "%s/%s", LAGFX_TEST_FIXTURE_DIR, name);
    FILE *f = fopen(path, "rb"); if (!f) { printf("FAIL: missing fixture %s\n", path); g_fail++; return NULL; }
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)l + 1u); if (!b || fread(b, 1, (size_t)l, f) != (size_t)l) { fclose(f); free(b); return NULL; }
    fclose(f); *n = (size_t)l; return b;
}

/* binary16 <-> binary32, round to nearest even (normal range only: the model uses values that stay normal) */
static float h2f(uint16_t h) {
    const uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31u, m = h & 1023u; uint32_t u; float f;
    if (e == 0) { f = (float)m * (1.0f / 16777216.0f); memcpy(&u, &f, 4); u |= s; memcpy(&f, &u, 4); return f; }
    u = s | ((e + 112u) << 23) | (m << 13); memcpy(&f, &u, 4); return f;
}
static uint16_t f2h(float f) {
    uint32_t u; memcpy(&u, &f, 4);
    const uint32_t s = (u >> 16) & 0x8000u; const int e = (int)((u >> 23) & 255u) - 127 + 15; uint32_t m = u & 0x7fffffu;
    if (e <= 0 || e >= 31) return (uint16_t)s;   /* the test never produces subnormal / overflow values except exact zero */
    uint32_t h = ((uint32_t)e << 10) | (m >> 13); const uint32_t rem = m & 0x1fffu;
    if (rem > 0x1000u || (rem == 0x1000u && (h & 1u))) h++;
    return (uint16_t)(s | h);
}

#define RW 64
#define RH 64
#define K 24            /* segments, 2 vertices each */
#define X0 4            /* first / last pixel of each segment (centres 4.5 .. 59.5) */
#define X1 59
static VkRenderPass g_rp;

static VkShaderModule mkmod(const uint8_t *spv, size_t bytes) {
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = (const uint32_t *)(const void *)spv };
    VkShaderModule m = VK_NULL_HANDLE; assert(vkCreateShaderModule(g_vk->device, &ci, NULL, &m) == VK_SUCCESS); return m;
}
static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_vk->phys_device, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    assert(!"no memory type"); return 0;
}
static void mkbuf(VkDeviceSize n, VkBufferUsageFlags u, VkBuffer *b, VkDeviceMemory *m, void **map) {
    VkBufferCreateInfo bi = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = n, .usage = u };
    assert(vkCreateBuffer(g_vk->device, &bi, NULL, b) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_vk->device, *b, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    assert(vkAllocateMemory(g_vk->device, &ai, NULL, m) == VK_SUCCESS);
    assert(vkBindBufferMemory(g_vk->device, *b, *m, 0) == VK_SUCCESS);
    assert(vkMapMemory(g_vk->device, *m, 0, VK_WHOLE_SIZE, 0, map) == VK_SUCCESS);
}

/* the guest's vertex data: Float2 position (pixels) @0, Half4 straight-alpha colour @8, 16 bytes per vertex; the segment colours the model uses */
static void seg_colour(int k, uint16_t c[4]) {
    c[0] = f2h((float)(k + 1) / 32.0f); c[1] = f2h(0.5f); c[2] = f2h(1.0f - (float)k / 32.0f); c[3] = f2h(0.25f + 0.25f * (float)(k % 4));
}
static int seg_row(int k) { return 3 + 2 * k; }

static lagfx_pipeline_desc_t mkdesc(VkShaderModule vm, VkShaderModule fm, VkPipelineLayout pl, const uint8_t *vspv, size_t vsz) {
    lagfx_pipeline_desc_t d; memset(&d, 0, sizeof d);
    d.vertex_shader = vm, d.fragment_shader = fm, d.layout = pl, d.color_format = VK_FORMAT_R16G16B16A16_SFLOAT, d.caps_enabled = g_vk->caps_enabled;
    d.vertex_spv = (const uint32_t *)(const void *)vspv, d.vertex_spv_bytes = (uint32_t)vsz;
    lagfx_pdesc_set_vtxmask(&d, (1ull << LAGFX_VTXCAP_NFMT) - 1ull), d.vtx_fmt_valid = 1;
    /* what the device log says for PSO 105: reflected inputs loc0 c4 (no traced source) and loc1 c4 reading buffer 1 @8; decoded attributes Float2 @0 and Half4 @8, stride 16 */
    d.n_vtx_inputs = 2, d.vtx_in_loc[0] = 0, d.vtx_in_loc[1] = 1, d.vtx_in_comp[0] = 4, d.vtx_in_comp[1] = 4;
    d.vtx_in_src_known[1] = 1, d.vtx_in_buf_known[1] = 1, d.vtx_in_buf[1] = 1, d.vtx_in_src_off[1] = 8;
    d.pso_attrs_serialized = 1, d.n_pso_attrs = 2, d.pso_attr_buf_known = 1;
    d.pso_attr_fmt[0] = 29 /* Float2 */, d.pso_attr_off[0] = 0, d.pso_attr_buf[0] = 1;
    d.pso_attr_fmt[1] = 27 /* Half4 */,  d.pso_attr_off[1] = 8, d.pso_attr_buf[1] = 1;
    d.vtx_stride = 16;
    d.vertex_entry_point = d.fragment_entry_point = "main";
    d.topology_plus1 = (uint8_t)(VK_PRIMITIVE_TOPOLOGY_LINE_LIST + 1);
    d.n_color = 1, d.color_formats[0] = VK_FORMAT_R16G16B16A16_SFLOAT, d.color_write_mask = 0xf, d.color_write_masks[0] = 0xf, d.masks_valid = 1;
    d.blend_set = 1, d.blend_enable = 1;   /* g7-pipe-final: a0{en=1 rgb=1/7/0 a=1/7/0 wm=0xf} */
    d.blend_src_rgb = d.blend_src_a = VK_BLEND_FACTOR_ONE, d.blend_dst_rgb = d.blend_dst_a = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, d.blend_op_rgb = d.blend_op_a = VK_BLEND_OP_ADD;
    d.render_pass = (uint64_t)(uintptr_t)g_rp, d.subpass = 0;
    return d;
}

/* binding numbers declared by a module (OpDecorate <id> Binding n) */
static uint32_t spv_binding(const uint8_t *spv, size_t bytes) {
    const uint32_t *w = (const uint32_t *)(const void *)spv; const size_t n = bytes / 4u;
    for (size_t i = 5; i < n; i += w[i] >> 16) if ((w[i] & 0xffffu) == 71u && w[i + 2] == 33u) return w[i + 3];
    return 0xffffffffu;
}

static void draw(VkPipeline p, VkPipelineLayout pl, VkDescriptorSet ds, VkBuffer vb, uint32_t nvert, uint16_t *px /* RW*RH*4 halves */) {
    VkDevice dev = g_vk->device;
    VkImageCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = { RW, RH, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VkImage img; VkDeviceMemory im; assert(vkCreateImage(dev, &ii, NULL, &img) == VK_SUCCESS);
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr);
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = memtype(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    assert(vkAllocateMemory(dev, &ai, NULL, &im) == VK_SUCCESS && vkBindImageMemory(dev, img, im, 0) == VK_SUCCESS);
    VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkImageView view; assert(vkCreateImageView(dev, &vi, NULL, &view) == VK_SUCCESS);
    VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = g_rp, .attachmentCount = 1, .pAttachments = &view, .width = RW, .height = RH, .layers = 1 };
    VkFramebuffer fb; assert(vkCreateFramebuffer(dev, &fi, NULL, &fb) == VK_SUCCESS);
    VkBuffer rb; VkDeviceMemory rm; void *rmap; mkbuf(RW * RH * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &rb, &rm, &rmap); memset(rmap, 0xCD, RW * RH * 8);
    VkCommandBufferAllocateInfo ca = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_vk->cmd_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; assert(vkAllocateCommandBuffers(dev, &ca, &cb) == VK_SUCCESS);
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; assert(vkBeginCommandBuffer(cb, &bi) == VK_SUCCESS);
    VkClearValue cv = { .color = { .float32 = { 0.f, 0.f, 0.f, 0.f } } };
    VkRenderPassBeginInfo rbi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = g_rp, .framebuffer = fb, .renderArea = { { 0, 0 }, { RW, RH } }, .clearValueCount = 1, .pClearValues = &cv };
    vkCmdBeginRenderPass(cb, &rbi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &ds, 0, NULL);
    VkViewport vp = { 0, 0, RW, RH, 0, 1 }; VkRect2D sc = { { 0, 0 }, { RW, RH } }; vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
    VkDeviceSize off = 0; vkCmdBindVertexBuffers(cb, 0, 1, &vb, &off); vkCmdDraw(cb, nvert, 1, 0, 0);
    vkCmdEndRenderPass(cb);
    VkBufferImageCopy cp = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { RW, RH, 1 } };
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, 1, &cp);
    assert(vkEndCommandBuffer(cb) == VK_SUCCESS);
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    assert(vkQueueSubmit(g_vk->graphics_queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(g_vk->graphics_queue) == VK_SUCCESS);
    memcpy(px, rmap, RW * RH * 8);
    vkFreeCommandBuffers(dev, g_vk->cmd_pool, 1, &cb); vkDestroyBuffer(dev, rb, NULL); vkFreeMemory(dev, rm, NULL);
    vkDestroyFramebuffer(dev, fb, NULL); vkDestroyImageView(dev, view, NULL); vkDestroyImage(dev, img, NULL); vkFreeMemory(dev, im, NULL);
}

int main(void) {
    lagfx_device_descriptor_t dd; memset(&dd, 0, sizeof dd);
    dd.shell.opaque = (void *)0xfeedu; dd.shell.create_task = cb_create_task; dd.shell.destroy_task = cb_destroy_task; dd.shell.map_memory = cb_map; dd.shell.unmap_memory = cb_unmap;
    dd.shell.read_memory = rd; dd.shell.write_memory = wr; dd.shell.raise_interrupt = irq; dd.thread_count = 1;
    char *err = NULL; lagfx_device_t *dv = lagfx_device_new(&dd, &err);
    if (!dv || !dv->vk || !dv->vk->initialized) { printf("SKIP: no Vulkan device\n"); return 77; }
    g_vk = dv->vk;
    printf("INFO: device '%s'\n", g_vk->phys_props.deviceName);

    /* ---- translate the device's pair exactly like the resolver (vertex first, fragment with the vertex keys, fragment bindings offset) ---- */
    size_t vln = 0, fln = 0; uint8_t *vlib = slurp("stroke_vs_lib_b605a589.bin", &vln), *flib = slurp("stroke_fs_lib_8dfc23ea.bin", &fln);
    if (!vlib || !flib) return 1;
    lagfx_metallib_function_t vfn[8], ffn[8]; size_t nv = 0, nf = 0;
    assert(lagfx_metallib_extract_functions(vlib, vln, vfn, 8, &nv) == LAGFX_OK && lagfx_metallib_extract_functions(flib, fln, ffn, 8, &nf) == LAGFX_OK);
    const lagfx_metallib_function_t *vf = NULL, *ff = NULL;
    for (size_t k = 0; k < nv; k++) if (vfn[k].bitcode && vfn[k].stage == LAGFX_METALLIB_STAGE_VERTEX && !vf) vf = &vfn[k];
    for (size_t k = 0; k < nf; k++) if (ffn[k].bitcode && ffn[k].stage == LAGFX_METALLIB_STAGE_FRAGMENT && !ff) ff = &ffn[k];
    assert(vf && ff);
    lagfx_air_module_t *vmod = NULL, *fmod = NULL; uint8_t *vspv = NULL, *fspv = NULL; size_t vsz = 0, fsz = 0; lagfx_stage_keys_t vk; memset(&vk, 0, sizeof vk);
    assert(lagfx_air_module_open(vf->bitcode, vf->bitcode_len, &vmod) == LAGFX_OK && lagfx_air_module_open(ff->bitcode, ff->bitcode_len, &fmod) == LAGFX_OK);
    if (!lagfx_air_stage_keys(vmod, true, &vk)) memset(&vk, 0, sizeof vk);
    assert(lagfx_air2spv_translate_module_ex(vmod, NULL, &vspv, &vsz) == LAGFX_OK && lagfx_air2spv_translate_module_ex(fmod, &vk, &fspv, &fsz) == LAGFX_OK);
    lagfx_spv_offset_bindings(fspv, fsz, lagfx_a64_frag_base(vspv, vsz));
    printf("INFO: translated vs %zu B, fs %zu B (device log: vs 1448 B / fs 1468 B)\n", vsz, fsz);
    CHECK(vsz == 1448 && fsz == 1468, "the translated pair has the byte sizes of the device log (g7-pipe-spvfeat pipe_ref=105: vs 1448 B, fs 1468 B), got %zu / %zu", vsz, fsz);
    const uint32_t vbind = spv_binding(vspv, vsz), fbind = spv_binding(fspv, fsz);
    CHECK(vbind == 0 && fbind == 16, "vertex storage buffer at binding 0, fragment at 16 (got %u / %u)", vbind, fbind);

    /* ---- the vertex-input state the builder derives for the real descriptor ---- */
    {   lagfx_pipeline_desc_t d = mkdesc(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, vspv, vsz);
        VkVertexInputBindingDescription vb; VkVertexInputAttributeDescription va[8]; uint32_t n = 0, bad = 0; int why = 0;
        CHECK(lagfx_pipeline_vertex_input_ex(&d, &vb, va, &n, &bad, &why) && n == 2, "vertex input builds (why %d)", why);
        CHECK(va[0].format == VK_FORMAT_R32G32_SFLOAT && va[0].offset == 0 && va[1].format == VK_FORMAT_R16G16B16A16_SFLOAT && va[1].offset == 8, "attributes: Float2 @0, Half4 @8");
        CHECK(vb.stride == 16, "binding stride is the PSO's 16 bytes (the reflected-inputs floor gave 32): got %u", vb.stride);
    }

    /* ---- Vulkan objects ---- */
    {   VkAttachmentDescription ad = { .format = VK_FORMAT_R16G16B16A16_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
        VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkSubpassDescription sp = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ar };
        VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ad, .subpassCount = 1, .pSubpasses = &sp };
        assert(vkCreateRenderPass(g_vk->device, &rpi, NULL, &g_rp) == VK_SUCCESS); }
    VkDevice dev = g_vk->device;
    VkDescriptorSetLayoutBinding lb[2] = { { .binding = vbind, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_VERTEX_BIT },
                                           { .binding = fbind, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT } };
    VkDescriptorSetLayoutCreateInfo dli = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = lb };
    VkDescriptorSetLayout dsl; assert(vkCreateDescriptorSetLayout(dev, &dli, NULL, &dsl) == VK_SUCCESS);
    VkPipelineLayoutCreateInfo pli = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl };
    VkPipelineLayout pl; assert(vkCreatePipelineLayout(dev, &pli, NULL, &pl) == VK_SUCCESS);
    VkDescriptorPoolSize psz = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 };
    VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &psz };
    VkDescriptorPool dpool; assert(vkCreateDescriptorPool(dev, &dpi, NULL, &dpool) == VK_SUCCESS);
    VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &dsl };
    VkDescriptorSet ds; assert(vkAllocateDescriptorSets(dev, &dai, &ds) == VK_SUCCESS);

    /* vertex-stage buffer 0: four float4 columns, pixel -> NDC (x' = 2x/W - 1, y' = 2y/H - 1); fragment-stage buffer: unused by the fragment function (zeros) */
    VkBuffer mb, cfgb; VkDeviceMemory mm, cm; void *mmap_, *cmap;
    mkbuf(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &mb, &mm, &mmap_); mkbuf(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &cfgb, &cm, &cmap); memset(cmap, 0, 256);
    { float m[16] = { 2.0f / RW, 0, 0, 0,   0, 2.0f / RH, 0, 0,   0, 0, 1, 0,   -1, -1, 0, 1 }; memcpy(mmap_, m, sizeof m); }
    VkDescriptorBufferInfo bi0 = { mb, 0, VK_WHOLE_SIZE }, bi1 = { cfgb, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wds[2] = { { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = vbind, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi0 },
                                    { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = ds, .dstBinding = fbind, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi1 } };
    vkUpdateDescriptorSets(dev, 2, wds, 0, NULL);

    /* the guest's vertex buffer: K segments x 2 vertices x 16 bytes; the buffer is twice as long and zero-filled behind the data, as a pool buffer would hold other (here: empty) data */
    VkBuffer vb; VkDeviceMemory vm_; void *vmap; const uint32_t nvert = 2u * K, guest_bytes = nvert * 16u;
    mkbuf(guest_bytes * 4u, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vb, &vm_, &vmap); memset(vmap, 0, guest_bytes * 4u);
    for (int k = 0; k < K; k++) {
        uint16_t c[4]; seg_colour(k, c);
        for (int e = 0; e < 2; e++) { uint8_t *v = (uint8_t *)vmap + (size_t)(2 * k + e) * 16u; float xy[2] = { (e ? X1 : X0) + 0.5f, (float)seg_row(k) + 0.5f }; memcpy(v, xy, 8); memcpy(v + 8, c, 8); }
    }

    VkShaderModule vmod_ = mkmod(vspv, vsz), fmod_ = mkmod(fspv, fsz);
    lagfx_pipeline_desc_t d = mkdesc(vmod_, fmod_, pl, vspv, vsz);
    VkPipeline p = VK_NULL_HANDLE; lagfx_status_t st = lagfx_pipeline_build(dev, &d, &p);
    CHECK(st == LAGFX_OK && p, "the stroke pipeline builds with the device's descriptor (status %d)", (int)st);
    if (p) {
        static uint16_t px[RW * RH * 4];
        draw(p, pl, ds, vb, nvert, px);
        /* independent CPU model: (rgb * a in half precision, a) over a zero clear with ONE / ONE_MINUS_SRC_ALPHA = the premultiplied colour itself */
        int bad_in = 0, bad_out = 0, shown = 0;
        for (int y = 0; y < RH; y++) for (int x = 0; x < RW; x++) {
            uint16_t want[4] = { 0, 0, 0, 0 }; bool interior = true;
            for (int k = 0; k < K; k++) if (seg_row(k) == y) {
                if (x < X0 || x > X1) break;
                if (x == X0 || x == X1) { interior = false; break; }   /* end pixels: line end rules are the driver's */
                uint16_t c[4]; seg_colour(k, c); const float a = h2f(c[3]);
                want[0] = f2h(h2f(c[0]) * a), want[1] = f2h(h2f(c[1]) * a), want[2] = f2h(h2f(c[2]) * a), want[3] = c[3];
            }
            if (!interior) continue;   /* endpoint pixel of a segment: not compared */
            const uint16_t *got = &px[(y * RW + x) * 4];
            const bool ok = !memcmp(got, want, 8);
            if (!ok) { if (want[3]) bad_in++; else bad_out++; if (shown++ < 6) printf("INFO: pixel (%d,%d) got %04x %04x %04x %04x want %04x %04x %04x %04x\n", x, y, got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]); }
        }
        CHECK(bad_in == 0, "%d stroke pixels differ from the CPU model", bad_in);
        CHECK(bad_out == 0, "%d pixels outside the model's segments were written (stray lines)", bad_out);
        printf("INFO: compared %d interior stroke pixels per run; mismatches: inside=%d outside=%d\n", K * (X1 - X0 - 1), bad_in, bad_out);
        vkDestroyPipeline(dev, p, NULL);
    }
    vkDestroyShaderModule(dev, vmod_, NULL); vkDestroyShaderModule(dev, fmod_, NULL);
    vkDestroyBuffer(dev, vb, NULL); vkFreeMemory(dev, vm_, NULL); vkDestroyBuffer(dev, mb, NULL); vkFreeMemory(dev, mm, NULL); vkDestroyBuffer(dev, cfgb, NULL); vkFreeMemory(dev, cm, NULL);
    vkDestroyDescriptorPool(dev, dpool, NULL); vkDestroyPipelineLayout(dev, pl, NULL); vkDestroyDescriptorSetLayout(dev, dsl, NULL); vkDestroyRenderPass(dev, g_rp, NULL);
    free(vspv); free(fspv); free(vlib); free(flib); lagfx_air_module_free(vmod); lagfx_air_module_free(fmod);
    lagfx_device_free(dv);
    printf(g_fail ? "FAILED: %d check(s)\n" : "OK: stroke-line-stride\n", g_fail);
    return g_fail ? 1 : 0;
}
