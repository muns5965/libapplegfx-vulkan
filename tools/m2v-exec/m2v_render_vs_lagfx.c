/* Render-path comparison of the captured SimpleColor draw shape: the SPIR-V lagfx generated for (air.vertexFetchFunction, SimpleColorFragment) and the SPIR-V the metal2vulkan CLI generated from
 * the SAME two libraries are drawn on one Vulkan device (lavapipe) with the SAME captured inputs (vertex buffer, constant buffer, target size and format), and the pixels are compared with each
 * other and with a CPU model of the draw.
 *
 * Own code.  The metal2vulkan side's calling convention is taken from its PUBLIC documents (docs/API.md section 5 "SlotGuestBase / SlotBounds / ZeroAddress", identity domains) and from the
 * generated SPIR-V and --emit-meta JSON only (no metal2vulkan source read, copied or linked): no descriptor sets, no vertex input (the fetch function pulls its own vertices), a 56-byte
 * vertex-stage push block: 0 = slot 0 (vertex buffer) base = device address (+ bind offset) - 2^31, 8 = slot 1 (constant buffer) base likewise, 16 = ZeroAddress (u64), 48 = slot 0 bounds
 * uvec2 {bytes before the bind offset, buffer length}.  Every value pushed is listed in run_b().
 * The lagfx side is built the way the product builds it: vertex input binding 0 (stride from the case), location 0 = R32G32B32A32_SFLOAT @0, location 1 = R32G32_SFLOAT @16, a storage buffer at
 * set 0 binding 0 (the constant buffer).  Both pipelines use the SAME fixed-function state (triangle list, no cull, no blend, write mask RGBA, viewport (0,H,W,-H) = the Y-flip lagfx
 * records in cap_draw_coord vk_vp, scissor = target), so a difference can come only from the shaders and their bindings.
 *
 * Build: gcc -O1 -o m2v_render_vs_lagfx m2v_render_vs_lagfx.c -lvulkan -lm
 * Run:   VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json ./m2v_render_vs_lagfx <case_dir> [--color r,g,b,a] [--control lagfx-color | m2v-bounds0] [--dump-prefix P]
 *   (case_dir from m2v_render_case.py)  --color replaces the vertex colour of ALL vertices in both runs (harness input, not product behaviour; probes colour pass-through);
 *   --control lagfx-color: ONLY the lagfx run gets colour (0.25,0.5,0.75,1.0); --control m2v-bounds0: ONLY the m2v run gets slot-0 bounds {0,0} (every vertex read goes to ZeroAddress).
 *   A control passes when actual == the CPU model's prediction; the verdict line says CONTROL.
 * Exit code: 0 = lagfx == m2v == model (or the control's prediction held); 1 = a difference; 2+ = harness / Vulkan error.
 * SPDX-License-Identifier: MIT */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>

#define VK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s:%d %s -> %d\n", __FILE__, __LINE__, #x, (int)r_); exit(2); } } while (0)
static VkInstance inst; static VkPhysicalDevice pd; static VkDevice dev; static VkQueue q; static uint32_t qf; static VkCommandPool pool; static VkPhysicalDeviceMemoryProperties mp;

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    fprintf(stderr, "no memory type\n"); exit(3);
}
typedef struct { VkBuffer b; VkDeviceMemory m; void *p; VkDeviceAddress a; VkDeviceSize n; } buf_t;
static buf_t mkbuf(VkDeviceSize n, VkBufferUsageFlags u) {
    buf_t r = { 0 }; r.n = n;
    VkBufferCreateInfo ci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, n, u | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_SHARING_MODE_EXCLUSIVE };
    VK(vkCreateBuffer(dev, &ci, 0, &r.b));
    VkMemoryRequirements rq; vkGetBufferMemoryRequirements(dev, r.b, &rq);
    VkMemoryAllocateFlagsInfo fi = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, 0, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0 };
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &fi, rq.size, memtype(rq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VK(vkAllocateMemory(dev, &ai, 0, &r.m)); VK(vkBindBufferMemory(dev, r.b, r.m, 0)); VK(vkMapMemory(dev, r.m, 0, VK_WHOLE_SIZE, 0, &r.p));
    VkBufferDeviceAddressInfo da = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, 0, r.b }; r.a = vkGetBufferDeviceAddress(dev, &da);
    memset(r.p, 0, n); return r;
}
static uint8_t *readfile(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(4); }
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET); uint8_t *d = malloc((size_t)l); if (fread(d, 1, (size_t)l, f) != (size_t)l) exit(4); fclose(f); *n = (size_t)l; return d;
}
static VkShaderModule load(const char *path) {
    size_t n; uint8_t *w = readfile(path, &n); VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, n, (uint32_t *)w }; VkShaderModule m; VK(vkCreateShaderModule(dev, &ci, 0, &m)); free(w); return m;
}
static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VkCommandBuffer cb; VK(vkAllocateCommandBuffers(dev, &ai, &cb));
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; VK(vkBeginCommandBuffer(cb, &bi)); return cb;
}
static void submit(VkCommandBuffer cb) { VK(vkEndCommandBuffer(cb)); VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &cb }; VK(vkQueueSubmit(q, 1, &si, 0)); VK(vkQueueWaitIdle(q)); }

/* ---- case ---- */
typedef struct { uint32_t w, h, fmt, count, first_vertex, vtx_off, vtx_stride, vb_len, mvp_off, mvp_len; } case_t;
static case_t cs;
static uint32_t casev(const char *dir, const char *key) {
    char p[1024]; snprintf(p, sizeof p, "%s/case.txt", dir); FILE *f = fopen(p, "r"); if (!f) { perror(p); exit(4); }
    char line[512]; size_t kl = strlen(key); while (fgets(line, sizeof line, f)) if (!strncmp(line, key, kl) && line[kl] == '=') { fclose(f); return (uint32_t)strtoul(line + kl + 1, 0, 10); }
    fclose(f); fprintf(stderr, "case.txt: no key %s\n", key); exit(4);
}

/* ---- half <-> float ---- */
static float h2f(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023; float v;
    if (e == 0) v = ldexpf((float)m, -24); else if (e == 31) v = m ? NAN : INFINITY; else v = ldexpf((float)(m + 1024), (int)e - 25);
    return s ? -v : v;
}
static uint16_t f2h(float f) {   /* round to nearest even; finite, in-range inputs only (the model colours are 0..1) */
    if (f == 0.0f) return 0; uint32_t s = signbit(f) ? 1 : 0; double a = fabs((double)f); int e; double m = frexp(a, &e);   /* a = m * 2^e, m in [0.5,1) */
    int he = e - 1 + 15; double mant;
    if (he <= 0) { mant = ldexp(a, 24); double r = nearbyint(mant); return (uint16_t)((s << 15) | (uint32_t)r); }
    mant = (m * 2.0 - 1.0) * 1024.0; double r = nearbyint(mant); if (r >= 1024.0) { r = 0; he++; }
    return (uint16_t)((s << 15) | ((uint32_t)he << 10) | (uint32_t)r);
}

/* ---- image / render pass / pipelines ---- */
static VkFormat vkfmt(uint32_t f) { return (VkFormat)f; }
typedef struct { VkImage i; VkDeviceMemory m; VkImageView v; } img_t;
static img_t mkimg(VkFormat f, uint32_t w, uint32_t h) {
    img_t r = { 0 };
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D, f, { w, h, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED };
    VK(vkCreateImage(dev, &ci, 0, &r.i)); VkMemoryRequirements rq; vkGetImageMemoryRequirements(dev, r.i, &rq);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, rq.size, memtype(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VK(vkAllocateMemory(dev, &ai, 0, &r.m)); VK(vkBindImageMemory(dev, r.i, r.m, 0));
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, r.i, VK_IMAGE_VIEW_TYPE_2D, f, { 0, 0, 0, 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VK(vkCreateImageView(dev, &vi, 0, &r.v)); return r;
}
static VkRenderPass rp;
static VkPipeline mkpipe(VkPipelineLayout pl, VkShaderModule vs, VkShaderModule fs, const VkPipelineVertexInputStateCreateInfo *vin) {
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main" }, { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main" } };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, 0, 1, 0 };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO }; rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_CLOCKWISE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO }; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba = { 0 }; ba.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, 0, 0, 1, &ba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR }; VkPipelineDynamicStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, 0, 0, 2, dyn };
    VkGraphicsPipelineCreateInfo gi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, 0, 0, 2, st, vin, &ia, 0, &vp, &rs, &ms, 0, &cb, &ds, pl, rp, 0 };
    VkPipeline p; VK(vkCreateGraphicsPipelines(dev, 0, 1, &gi, 0, &p)); return p;
}

static float g_clear[4] = { 0.25f, 0.5f, 0.75f, 0.5f };   /* sentinel: distinguishes "not drawn" from "drawn black" (0,0,0,1) */
static void run_draw(img_t im, buf_t rb, VkPipeline pipe, VkPipelineLayout pl, VkDescriptorSet *set, const void *push, uint32_t pushsz, VkBuffer vb, VkDeviceSize vboff, VkFramebuffer fb) {
    VkCommandBuffer cb = begin(); VkClearValue cv; memcpy(cv.color.float32, g_clear, 16);
    VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, rp, fb, { { 0, 0 }, { cs.w, cs.h } }, 1, &cv }; vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkViewport v = { 0, (float)cs.h, (float)cs.w, -(float)cs.h, 0, 1 }; VkRect2D sc = { { 0, 0 }, { cs.w, cs.h } }; vkCmdSetViewport(cb, 0, 1, &v); vkCmdSetScissor(cb, 0, 1, &sc);
    if (set) vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, set, 0, 0);
    if (push) vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, pushsz, push);
    if (vb) vkCmdBindVertexBuffers(cb, 0, 1, &vb, &vboff);
    vkCmdDraw(cb, cs.count, 1, cs.first_vertex, 0); vkCmdEndRenderPass(cb);
    VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { cs.w, cs.h, 1 } };
    VkImageMemoryBarrier br = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im.i, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &br);
    vkCmdCopyImageToBuffer(cb, im.i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.b, 1, &bc); submit(cb);
}

/* ---- CPU model ---- */
typedef struct { float c[4]; float x, y; } vtx_t;
static void model(const uint8_t *vbd, const uint8_t *mvp, const float colour[4] /* NULL = captured */, uint8_t *cov, float *outcol /* w*h*4 */, uint32_t *ambig) {
    vtx_t v[3 * 64]; if (cs.count > 192 || cs.count % 3) { fprintf(stderr, "model: count %u unsupported\n", cs.count); exit(5); }
    float m[16]; memcpy(m, mvp + cs.mvp_off, 64);
    for (uint32_t i = 0; i < cs.count; i++) {
        const uint8_t *p = vbd + cs.vtx_off + (size_t)(cs.first_vertex + i) * cs.vtx_stride; memcpy(v[i].c, p, 16); memcpy(&v[i].x, p + 16, 8);
        if (colour) memcpy(v[i].c, colour, 16);
    }
    memset(cov, 0, (size_t)cs.w * cs.h); *ambig = 0;
    for (uint32_t t = 0; t < cs.count / 3; t++) {
        double px[3], py[3];
        for (int k = 0; k < 3; k++) {   /* position = col0*x + col1*y + col3 (the vertex function's arithmetic), then NDC, then the Y-flipped viewport */
            vtx_t *a = &v[3 * t + k]; float cx = m[0] * a->x + m[4] * a->y + m[12], cy = m[1] * a->x + m[5] * a->y + m[13], cw = m[3] * a->x + m[7] * a->y + m[15];
            px[k] = ((double)cx / cw * 0.5 + 0.5) * cs.w; py[k] = (1.0 - ((double)cy / cw * 0.5 + 0.5)) * cs.h;
        }
        double area = (px[1] - px[0]) * (py[2] - py[0]) - (py[1] - py[0]) * (px[2] - px[0]); if (fabs(area) < 1e-12) continue;
        uint32_t x0 = 0, y0 = 0, x1 = cs.w, y1 = cs.h;
        for (uint32_t y = y0; y < y1; y++) for (uint32_t x = x0; x < x1; x++) {
            double cx = x + 0.5, cy = y + 0.5, e[3]; int inside = 1, edge = 0;
            for (int k = 0; k < 3; k++) { int k2 = (k + 1) % 3; e[k] = ((px[k2] - px[k]) * (cy - py[k]) - (py[k2] - py[k]) * (cx - px[k])) / area; if (e[k] < -1e-9) inside = 0; if (fabs(e[k]) < 1e-9) edge = 1; }
            if (!inside) continue; if (edge) (*ambig)++;
            /* barycentric weights: e[1]->v0 side etc.; all colours in the cases used are equal across the triangle, so the weights only matter for non-uniform colours */
            double w0 = e[1], w1 = e[2], w2 = e[0]; float *o = outcol + ((size_t)y * cs.w + x) * 4; cov[(size_t)y * cs.w + x] = 1;
            for (int c = 0; c < 4; c++) o[c] = (float)(w0 * v[3 * t].c[c] + w1 * v[3 * t + 1].c[c] + w2 * v[3 * t + 2].c[c]);
        }
    }
}
static void expect_px(uint32_t fmt, const uint8_t *cov, const float *col, size_t i, uint32_t *words /* 2 words max */, int *nbytes) {
    float c[4]; if (cov[i]) memcpy(c, col + i * 4, 16); else memcpy(c, g_clear, 16);
    if (fmt == 97) { uint16_t h[4]; for (int k = 0; k < 4; k++) h[k] = f2h(c[k]); memcpy(words, h, 8); *nbytes = 8; }
    else if (fmt == 44) { uint8_t b[4]; float s[4] = { c[2], c[1], c[0], c[3] }; for (int k = 0; k < 4; k++) { float x = s[k] < 0 ? 0 : s[k] > 1 ? 1 : s[k]; b[k] = (uint8_t)nearbyintf(x * 255.0f); } memcpy(words, b, 4); *nbytes = 4; }
    else { fprintf(stderr, "format %u unsupported by the model\n", fmt); exit(5); }
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <case_dir> [--color r,g,b,a] [--control lagfx-color|m2v-bounds0]\n", argv[0]); return 1; }
    const char *dir = argv[1]; float ov[4]; int have_ov = 0; const char *control = 0; const char *dump = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--color") && i + 1 < argc) { if (sscanf(argv[++i], "%f,%f,%f,%f", ov, ov + 1, ov + 2, ov + 3) != 4) return 1; have_ov = 1; }
        else if (!strcmp(argv[i], "--control") && i + 1 < argc) control = argv[++i];
        else if (!strcmp(argv[i], "--dump-prefix") && i + 1 < argc) dump = argv[++i];
        else { fprintf(stderr, "unknown arg %s\n", argv[i]); return 1; }
    }
    if (control && strcmp(control, "lagfx-color") && strcmp(control, "m2v-bounds0")) { fprintf(stderr, "unknown control %s\n", control); return 1; }
    cs.w = casev(dir, "w"); cs.h = casev(dir, "h"); cs.fmt = casev(dir, "fmt"); cs.count = casev(dir, "count"); cs.first_vertex = casev(dir, "first_vertex"); cs.vtx_off = casev(dir, "vtx_off");
    cs.vtx_stride = casev(dir, "vtx_stride"); cs.vb_len = casev(dir, "vb_len"); cs.mvp_off = casev(dir, "mvp_off"); cs.mvp_len = casev(dir, "mvp_len");
    char path[1024]; size_t vbn, mvn; snprintf(path, sizeof path, "%s/vb.bin", dir); uint8_t *vbd = readfile(path, &vbn); snprintf(path, sizeof path, "%s/mvp.bin", dir); uint8_t *mvd = readfile(path, &mvn);
    if (vbn != cs.vb_len || mvn != cs.mvp_len || cs.mvp_off + 64 > mvn || cs.vtx_off + (size_t)(cs.first_vertex + cs.count) * cs.vtx_stride > vbn) { fprintf(stderr, "case sizes inconsistent\n"); return 4; }

    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "m2v-render-vs-lagfx", 1, "none", 1, VK_API_VERSION_1_2 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &app }; VK(vkCreateInstance(&ici, 0, &inst));
    uint32_t n = 1; VK(vkEnumeratePhysicalDevices(inst, &n, &pd)); if (!n) return 5;
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp); printf("device: %s (Vulkan %u.%u)\n", pp.deviceName, VK_VERSION_MAJOR(pp.apiVersion), VK_VERSION_MINOR(pp.apiVersion));
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES }; f12.bufferDeviceAddress = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12 }; f2.features.shaderInt64 = VK_TRUE;
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, 0); VkQueueFamilyProperties qp[8]; if (nq > 8) nq = 8; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    for (qf = 0; qf < nq; qf++) if (qp[qf].queueFlags & VK_QUEUE_GRAPHICS_BIT) break;
    float prio = 1; VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, qf, 1, &prio };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi }; VK(vkCreateDevice(pd, &dci, 0, &dev)); vkGetDeviceQueue(dev, qf, 0, &q);
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qf }; VK(vkCreateCommandPool(dev, &pci, 0, &pool));

    /* inputs: the captured buffers, byte for byte; the colour override / control copies are separate buffers */
    buf_t vb = mkbuf(vbn, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), mv = mkbuf(mvn, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), zero = mkbuf(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memcpy(vb.p, vbd, vbn); memcpy(mv.p, mvd, mvn);
    static const float ctl_col[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
    const float *col_a = have_ov ? ov : 0, *col_b = have_ov ? ov : 0;           /* NULL = the captured colours */
    if (control && !strcmp(control, "lagfx-color")) col_a = ctl_col;
    buf_t vba = mkbuf(vbn, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT), vbb = mkbuf(vbn, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memcpy(vba.p, vbd, vbn); memcpy(vbb.p, vbd, vbn);
    for (uint32_t i = 0; i < cs.count; i++) { size_t o = cs.vtx_off + (size_t)(cs.first_vertex + i) * cs.vtx_stride; if (col_a) memcpy((uint8_t *)vba.p + o, col_a, 16); if (col_b) memcpy((uint8_t *)vbb.p + o, col_b, 16); }

    img_t im = mkimg(vkfmt(cs.fmt), cs.w, cs.h); buf_t rb = mkbuf((VkDeviceSize)cs.w * cs.h * (cs.fmt == 97 ? 8 : 4), VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    { VkAttachmentDescription ad = { 0, vkfmt(cs.fmt), VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
      VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }; VkSubpassDescription sd = { 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, 1, &ar };
      VkRenderPassCreateInfo ri = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, 1, &ad, 1, &sd }; VK(vkCreateRenderPass(dev, &ri, 0, &rp)); }
    VkFramebuffer fb; { VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, rp, 1, &im.v, cs.w, cs.h, 1 }; VK(vkCreateFramebuffer(dev, &fi, 0, &fb)); }

    /* pipeline A: lagfx */
    char p1[1024], p2[1024]; snprintf(p1, sizeof p1, "%s/lagfx.vert.spv", dir); snprintf(p2, sizeof p2, "%s/lagfx.frag.spv", dir);
    VkDescriptorSetLayout la; VkPipelineLayout pla; VkPipeline pa; VkDescriptorSet sa; VkDescriptorPool dp;
    { VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT }; VkDescriptorSetLayoutCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 1, &b }; VK(vkCreateDescriptorSetLayout(dev, &ci, 0, &la));
      VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &la }; VK(vkCreatePipelineLayout(dev, &pl, 0, &pla));
      VkVertexInputBindingDescription vbd1 = { 0, cs.vtx_stride, VK_VERTEX_INPUT_RATE_VERTEX }; VkVertexInputAttributeDescription at[2] = { { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32G32_SFLOAT, 16 } };
      VkPipelineVertexInputStateCreateInfo vin = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, 0, 0, 1, &vbd1, 2, at };
      pa = mkpipe(pla, load(p1), load(p2), &vin);
      VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 }; VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 1, 1, &ps }; VK(vkCreateDescriptorPool(dev, &dpi, 0, &dp));
      VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dp, 1, &la }; VK(vkAllocateDescriptorSets(dev, &ai, &sa));
      VkDescriptorBufferInfo bi = { mv.b, 0, 64 }; VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, &bi }; vkUpdateDescriptorSets(dev, 1, &w, 0, 0); }
    /* pipeline B: metal2vulkan: set 0 empty, 56-byte vertex push block, no vertex input */
    VkDescriptorSetLayout lb; VkPipelineLayout plb; VkPipeline pb;
    { VkDescriptorSetLayoutCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO }; VK(vkCreateDescriptorSetLayout(dev, &ci, 0, &lb));
      VkPushConstantRange pr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 56 }; VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &lb, 1, &pr }; VK(vkCreatePipelineLayout(dev, &pl, 0, &plb));
      snprintf(p1, sizeof p1, "%s/m2v.vert.spv", dir); snprintf(p2, sizeof p2, "%s/m2v.frag.spv", dir);
      VkPipelineVertexInputStateCreateInfo vin = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO }; pb = mkpipe(plb, load(p1), load(p2), &vin); }

    uint32_t *out[2] = { malloc(rb.n), malloc(rb.n) };
    run_draw(im, rb, pa, pla, &sa, 0, 0, vba.b, cs.vtx_off, fb); memcpy(out[0], rb.p, rb.n);
    uint8_t push[56]; memset(push, 0, sizeof push);
    { uint64_t s0 = vb.a + cs.vtx_off - 0x80000000ull, s1 = mv.a + cs.mvp_off - 0x80000000ull, za = zero.a; uint32_t before = cs.vtx_off, len = cs.vb_len;
      if (control && !strcmp(control, "m2v-bounds0")) { before = 0; len = 0; }
      /* slot 0 must carry the colour override copy for the m2v run */
      s0 = vbb.a + cs.vtx_off - 0x80000000ull;
      memcpy(push + 0, &s0, 8); memcpy(push + 8, &s1, 8); memcpy(push + 16, &za, 8); memcpy(push + 48, &before, 4); memcpy(push + 52, &len, 4);
      printf("m2v push: slot0=0x%llx slot1=0x%llx zero=0x%llx bounds={before=%u,len=%u}\n", (unsigned long long)s0, (unsigned long long)s1, (unsigned long long)za, before, len); }
    run_draw(im, rb, pb, plb, 0, push, 56, 0, 0, fb); memcpy(out[1], rb.p, rb.n);

    /* CPU model for each run (the colours may differ between runs only in the controls) */
    size_t npx = (size_t)cs.w * cs.h; uint8_t *cov_a = malloc(npx), *cov_b = malloc(npx); float *col_ma = malloc(npx * 16), *col_mb = malloc(npx * 16); uint32_t amb_a, amb_b;
    model(vbd, mvd, col_a, cov_a, col_ma, &amb_a);
    const float *cb_model = col_b; uint8_t *cov_b_use = cov_b;
    model(vbd, mvd, cb_model, cov_b, col_mb, &amb_b);
    if (control && !strcmp(control, "m2v-bounds0")) memset(cov_b_use, 0, npx);   /* prediction: every vertex reads zeros -> position = col3 for all vertices -> degenerate, nothing drawn */
    unsigned covered = 0, ab = 0, a_bad = 0, b_bad = 0, a_alpha_expected_mismatch = 0; const int bpp = cs.fmt == 97 ? 8 : 4;
    for (size_t i = 0; i < npx; i++) {
        uint32_t ea[2] = { 0 }, eb[2] = { 0 }; int nb; expect_px(cs.fmt, cov_a, col_ma, i, ea, &nb); expect_px(cs.fmt, cov_b_use, col_mb, i, eb, &nb);
        const uint8_t *pa_ = (const uint8_t *)out[0] + i * bpp, *pb_ = (const uint8_t *)out[1] + i * bpp;
        covered += cov_a[i]; ab += memcmp(pa_, pb_, bpp) != 0; a_bad += memcmp(pa_, ea, bpp) != 0; b_bad += memcmp(pb_, eb, bpp) != 0;
    }
    (void)a_alpha_expected_mismatch;
    /* report: pixel counts and a few sample pixels */
    uint32_t cxs[3] = { cs.w / 2, 0, cs.w - 1 }, cys[3] = { cs.h / 2, 0, cs.h - 1 };
    for (int k = 0; k < 3; k++) { size_t i = (size_t)cys[k] * cs.w + cxs[k]; const uint8_t *a = (const uint8_t *)out[0] + i * bpp, *b = (const uint8_t *)out[1] + i * bpp;
        if (cs.fmt == 97) { const uint16_t *ha = (const uint16_t *)a, *hb = (const uint16_t *)b;
            printf("px(%u,%u) lagfx=(%g,%g,%g,%g) m2v=(%g,%g,%g,%g)\n", cxs[k], cys[k], h2f(ha[0]), h2f(ha[1]), h2f(ha[2]), h2f(ha[3]), h2f(hb[0]), h2f(hb[1]), h2f(hb[2]), h2f(hb[3])); }
        else printf("px(%u,%u) lagfx(BGRA)=%02x%02x%02x%02x m2v=%02x%02x%02x%02x\n", cxs[k], cys[k], a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]); }
    if (dump) { char pth[1100]; for (int w = 0; w < 2; w++) { snprintf(pth, sizeof pth, "%s.%s.raw", dump, w ? "m2v" : "lagfx"); FILE *f = fopen(pth, "wb"); fwrite(out[w], 1, rb.n, f); fclose(f); } }
    printf("size %ux%u fmt %u  vertices %u  model-covered(lagfx run) %u px  ambiguous-centre px %u/%u\n", cs.w, cs.h, cs.fmt, cs.count, covered, amb_a, amb_b);
    printf("lagfx vs m2v differing px: %u | lagfx vs model: %u | m2v vs model: %u\n", ab, a_bad, b_bad);
    if (!control) { int ok = ab == 0 && a_bad == 0 && b_bad == 0; printf("VERDICT %s: lagfx == m2v == CPU model%s\n", ok ? "PASS" : "FAIL", ok ? "" : " NOT held"); return ok ? 0 : 1; }
    { /* control: both runs must equal their OWN model prediction, and lagfx != m2v must hold (a control that changes nothing is not informative) */
      unsigned pred_ab = 0; for (size_t i = 0; i < npx; i++) { uint32_t ea[2] = { 0 }, eb[2] = { 0 }; int nb; expect_px(cs.fmt, cov_a, col_ma, i, ea, &nb); expect_px(cs.fmt, cov_b_use, col_mb, i, eb, &nb); pred_ab += memcmp(ea, eb, bpp) != 0; }
      int ok = a_bad == 0 && b_bad == 0 && ab == pred_ab && pred_ab > 0; printf("CONTROL %s: predicted lagfx!=m2v px %u, actual %u, informative=%s -> %s\n", control, pred_ab, ab, pred_ab > 0 ? "yes" : "NO", ok ? "PASS" : "FAIL"); return ok ? 0 : 1; }
}
