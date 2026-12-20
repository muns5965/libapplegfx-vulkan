/* Render-path comparison of a captured UberCompositeFragment draw (air.vertexFetchFunction + UberCompositeFragment: tex.sample(uv) then alpha = clamp(alpha, 0, 1); blend ONE / ONE_MINUS_SRC_ALPHA).
 * Three results are computed from the SAME captured inputs (vertex buffer, constant buffer, 34x46 BGRA8 texture, sampler, blend state, RGBA16F target) and compared pixel by pixel:
 *   (1) lagfx: the SPIR-V lagfx produced for the pair (lagfx.vert.spv / lagfx.frag.spv in the case dir), drawn with the layout the product builds (vertex input binding 0, set 0 bindings 0/16/17/18/19),
 *   (2) metal2vulkan: the SPIR-V its CLI produced from the SAME two libraries (m2v.vert.spv / m2v.frag.spv), drawn with the calling convention read off the generated SPIR-V and --emit-meta JSON
 *       (no vertex input; vertex push block 0 = slot0 base, 8 = slot1 base, 16 = zero address, 48 = slot0 bounds; fragment push 56 = texture word {array index, Metal pixel format << 16},
 *       64 = sampler word {array index, flags}, 96 = tail word 0; set 1 binding 0 = SAMPLED_IMAGE array, binding 2 = SAMPLER array, update-after-bind + partially bound),
 *   (3) a CPU reference model written here from the shader's source-level meaning (rasterise with the top-left rule on 1/256 sub-pixel snapped positions, interpolate uv, NEAREST/LINEAR clamp-to-edge
 *       sample, clamp(alpha,0,1), blend), independent of both SPIR-V modules.
 * Both pipelines use the SAME fixed-function state (triangle list, no cull, blend from the case (Vulkan enums as recorded), write mask RGBA, viewport (0,H,W,-H), scissor = target).
 * Own code; no metal2vulkan source is read, copied or linked.  It claims nothing about Apple's output.
 *
 * Scenarios: 'repro' scenarios use the captured inputs only (clear colour is a harness input); 'control' scenarios change ONE input and must change the result as the model predicts;
 * 'sens' scenarios change the vertices (quad size) and/or sampler filter and are sensitivity tests, NOT reproductions of any capture.
 *
 * Build: gcc -O1 -ffp-contract=off -o m2v_uber_compare m2v_uber_compare.c -lvulkan -lm
 * Run:   VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json ./m2v_uber_compare <case_dir> [--only name] [--ppm-prefix P] [--lagfx-vert F --lagfx-frag F]
 *   --lagfx-vert/--lagfx-frag replace the case dir's lagfx SPIR-V (must use the product's set 0 numbering: VS binding 0, FS 16..19).
 *   Float->half stores are modelled by truncation (what lavapipe does, see the report); UC_RNE=1 switches the model to round-to-nearest-even and the repro scenarios then FAIL by 1 half-ulp.
 * Exit code: 0 = every scenario's checks held; 1 = a check failed; 2+ = harness / Vulkan error.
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
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET); uint8_t *d = malloc((size_t)l + 1); if (fread(d, 1, (size_t)l, f) != (size_t)l) exit(4); fclose(f); *n = (size_t)l; return d;
}
static VkShaderModule load(const char *path) {
    size_t n; uint8_t *w = readfile(path, &n); VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, n, (uint32_t *)w }; VkShaderModule m; VK(vkCreateShaderModule(dev, &ci, 0, &m)); free(w); return m;
}
static VkCommandBuffer begin(void) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VkCommandBuffer cb; VK(vkAllocateCommandBuffers(dev, &ai, &cb));
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT }; VK(vkBeginCommandBuffer(cb, &bi)); return cb;
}
static void submit(VkCommandBuffer cb) { VK(vkEndCommandBuffer(cb)); VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &cb }; VK(vkQueueSubmit(q, 1, &si, 0)); VK(vkQueueWaitIdle(q)); vkFreeCommandBuffers(dev, pool, 1, &cb); }

/* ---- case ---- */
typedef struct { uint32_t w, h, fmt, count, first_vertex, vtx_off, vtx_stride, vb_len, mvp_off, const_len, fsarg_off, tex_w, tex_h, tex_row, tex_mtlfmt, samp_min, samp_mag, samp_addr, blend,
                 bsrc_rgb, bdst_rgb, bop_rgb, bsrc_a, bdst_a, bop_a; } case_t;
static case_t cs; static const char *g_dir;
static uint32_t casev(const char *key) {
    char p[1024]; snprintf(p, sizeof p, "%s/case.txt", g_dir); FILE *f = fopen(p, "r"); if (!f) { perror(p); exit(4); }
    char line[512]; size_t kl = strlen(key); while (fgets(line, sizeof line, f)) if (!strncmp(line, key, kl) && line[kl] == '=') { fclose(f); return (uint32_t)strtoul(line + kl + 1, 0, 10); }
    fclose(f); fprintf(stderr, "case.txt: no key %s\n", key); exit(4);
}

/* ---- half <-> float ---- */
static float h2f(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023; float v;
    if (e == 0) v = ldexpf((float)m, -24); else if (e == 31) v = m ? NAN : INFINITY; else v = ldexpf((float)(m + 1024), (int)e - 25);
    return s ? -v : v;
}
static int g_rtz;   /* default 1: the model stores float->half by truncation, which is what lavapipe's RGBA16F store does (observed, see report); UC_RNE=1 selects round-to-nearest-even */
static int g_q8;    /* UC_Q8=1: bilinear weights quantised to 1/256 (experiment) */
static uint16_t f2h(float f) {   /* round to nearest even; finite inputs of moderate size */
    if (f == 0.0f) return signbit(f) ? 0x8000 : 0; uint32_t s = signbit(f) ? 1 : 0; double a = fabs((double)f); int e; double m = frexp(a, &e);
    int he = e - 1 + 15; double mant;
    if (he <= 0) { mant = ldexp(a, 24); double r = g_rtz ? floor(mant) : nearbyint(mant); return (uint16_t)((s << 15) | (uint32_t)r); }
    mant = (m * 2.0 - 1.0) * 1024.0; double r = g_rtz ? floor(mant) : nearbyint(mant); if (r >= 1024.0) { r = 0; he++; }
    return (uint16_t)((s << 15) | ((uint32_t)he << 10) | (uint32_t)r);
}

/* ---- textures (CPU copy = what the model samples) ---- */
typedef struct { uint32_t w, h; int f16; uint8_t *raw; size_t rawn; float *rgba; VkFormat vkf; uint32_t mtl; } tex_t;
static tex_t mktex_bgra8(const uint8_t *bytes /* w*h*4 BGRA */, uint32_t w, uint32_t h) {
    tex_t t = { w, h, 0, 0, 0, 0, VK_FORMAT_B8G8R8A8_UNORM, 80 }; t.rawn = (size_t)w * h * 4; t.raw = malloc(t.rawn); memcpy(t.raw, bytes, t.rawn); t.rgba = malloc((size_t)w * h * 16);
    for (size_t i = 0; i < (size_t)w * h; i++) { t.rgba[i * 4 + 0] = t.raw[i * 4 + 2] / 255.0f; t.rgba[i * 4 + 1] = t.raw[i * 4 + 1] / 255.0f; t.rgba[i * 4 + 2] = t.raw[i * 4 + 0] / 255.0f; t.rgba[i * 4 + 3] = t.raw[i * 4 + 3] / 255.0f; }
    return t;
}
static tex_t mktex_f16(const float *rgba, uint32_t w, uint32_t h) {
    tex_t t = { w, h, 1, 0, 0, 0, VK_FORMAT_R16G16B16A16_SFLOAT, 115 }; t.rawn = (size_t)w * h * 8; t.raw = malloc(t.rawn); t.rgba = malloc((size_t)w * h * 16);
    for (size_t i = 0; i < (size_t)w * h * 4; i++) { uint16_t h16 = f2h(rgba[i]); memcpy(t.raw + i * 2, &h16, 2); t.rgba[i] = h2f(h16); }
    return t;
}
typedef struct { VkImage i; VkDeviceMemory m; VkImageView v; } img_t;
static img_t mkimg(VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags u) {
    img_t r = { 0 };
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D, f, { w, h, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, u, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED };
    VK(vkCreateImage(dev, &ci, 0, &r.i)); VkMemoryRequirements rq; vkGetImageMemoryRequirements(dev, r.i, &rq);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, rq.size, memtype(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    VK(vkAllocateMemory(dev, &ai, 0, &r.m)); VK(vkBindImageMemory(dev, r.i, r.m, 0));
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, r.i, VK_IMAGE_VIEW_TYPE_2D, f, { 0, 0, 0, 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VK(vkCreateImageView(dev, &vi, 0, &r.v)); return r;
}
static img_t upload(const tex_t *t) {
    img_t im = mkimg(t->vkf, t->w, t->h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT); buf_t st = mkbuf(t->rawn, VK_BUFFER_USAGE_TRANSFER_SRC_BIT); memcpy(st.p, t->raw, t->rawn);
    VkCommandBuffer cb = begin(); VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    VkImageMemoryBarrier b1 = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, im.i, sr };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b1);
    VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { t->w, t->h, 1 } }; vkCmdCopyBufferToImage(cb, st.b, im.i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
    VkImageMemoryBarrier b2 = b1; b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b2.dstAccessMask = VK_ACCESS_SHADER_READ_BIT; b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b2.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, 0, 0, 0, 1, &b2); submit(cb); return im;
}

/* ---- pipelines ---- */
static VkRenderPass rp;
static VkPipeline mkpipe(VkPipelineLayout pl, VkShaderModule vs, VkShaderModule fs, const VkPipelineVertexInputStateCreateInfo *vin, int blend) {
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main" }, { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main" } };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, 0, 1, 0 };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO }; rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.frontFace = VK_FRONT_FACE_CLOCKWISE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO }; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba = { 0 }; ba.colorWriteMask = 0xF;
    if (blend) { ba.blendEnable = VK_TRUE; ba.srcColorBlendFactor = cs.bsrc_rgb; ba.dstColorBlendFactor = cs.bdst_rgb; ba.colorBlendOp = cs.bop_rgb; ba.srcAlphaBlendFactor = cs.bsrc_a; ba.dstAlphaBlendFactor = cs.bdst_a; ba.alphaBlendOp = cs.bop_a; }
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, 0, 0, 1, &ba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR }; VkPipelineDynamicStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, 0, 0, 2, dyn };
    VkGraphicsPipelineCreateInfo gi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, 0, 0, 2, st, vin, &ia, 0, &vp, &rs, &ms, 0, &cb, &ds, pl, rp, 0 };
    VkPipeline p; VK(vkCreateGraphicsPipelines(dev, 0, 1, &gi, 0, &p)); return p;
}

/* ---- scenarios ---- */
typedef struct {
    const char *name, *kind;      /* kind: repro | control | sens */
    float clear[4]; int linear; int quad; float qx0, qy0, qx1, qy1; int tex;   /* tex: 0 real, 1 poke one texel, 2 invert all bytes, 3 RGBA16F with alpha outside [0,1] */
    float shift_x, shift_y; int blend; int m2v_decoy; int base_of;           /* base_of: index of the scenario this control is compared against (-1 none) */
} scn_t;
static const float CLR0[4] = { 0, 0, 0, 0 }, CLR1[4] = { 0.25f, 0.5f, 0.75f, 0.5f };
#define S(n, k, c, lin, qd, a, b, c2, d, t, sx, sy, bl, dec, base) { n, k, { c[0], c[1], c[2], c[3] }, lin, qd, a, b, c2, d, t, sx, sy, bl, dec, base }
static const scn_t scns[] = {
    /*0*/  S("base-clear0",         "repro",   CLR0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, -1),
    /*1*/  S("base-clear1",         "repro",   CLR1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, -1),
    /*2*/  S("ctl-noblend",         "control", CLR1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1),
    /*3*/  S("ctl-texel-poke",      "control", CLR1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 1),
    /*4*/  S("ctl-tex-invert",      "control", CLR1, 0, 0, 0, 0, 0, 0, 2, 0, 0, 1, 0, 1),
    /*5*/  S("ctl-const-shift",     "control", CLR1, 0, 0, 0, 0, 0, 0, 0, 30, 10, 1, 0, 1),
    /*6*/  S("ctl-m2v-decoy-tex",   "control", CLR1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1),
    /*7*/  S("ctl-alpha-outside01", "control", CLR1, 0, 0, 0, 0, 0, 0, 3, 0, 0, 1, 0, 1),
    /*8*/  S("sens-quad960x540-nearest",   "sens", CLR1, 0, 1, 0, 0, 960, 540, 0, 0, 0, 1, 0, -1),
    /*9*/  S("sens-quad960x540-linear",    "sens", CLR1, 1, 1, 0, 0, 960, 540, 0, 0, 0, 1, 0, -1),
    /*10*/ S("sens-quad1920x1080-nearest", "sens", CLR1, 0, 1, 0, 0, 1920, 1080, 0, 0, 0, 1, 0, -1),
    /*11*/ S("sens-quad1920x1080-linear",  "sens", CLR1, 1, 1, 0, 0, 1920, 1080, 0, 0, 0, 1, 0, -1),
    /*12*/ S("sens-base-quad-linear",      "sens", CLR1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, -1),
};
#define NS ((int)(sizeof scns / sizeof scns[0]))

/* ---- CPU model ---- */
typedef struct { float x, y, u, v; } mv_t;
static float sample_ch(const tex_t *t, int c, double u, double v, int linear) {
    if (!linear) { long x = (long)floor(u * t->w), y = (long)floor(v * t->h); if (x < 0) x = 0; if (x >= (long)t->w) x = t->w - 1; if (y < 0) y = 0; if (y >= (long)t->h) y = t->h - 1; return t->rgba[((size_t)y * t->w + x) * 4 + c]; }
    double fx = u * t->w - 0.5, fy = v * t->h - 0.5; long x0 = (long)floor(fx), y0 = (long)floor(fy); double ax = fx - x0, ay = fy - y0; if (g_q8) { ax = floor(ax * 256.0) / 256.0; ay = floor(ay * 256.0) / 256.0; } double r = 0;
    for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) { long x = x0 + i, y = y0 + j; if (x < 0) x = 0; if (x >= (long)t->w) x = t->w - 1; if (y < 0) y = 0; if (y >= (long)t->h) y = t->h - 1;
        r += (double)t->rgba[((size_t)y * t->w + x) * 4 + c] * (i ? ax : 1 - ax) * (j ? ay : 1 - ay); }
    return (float)r;
}
/* out: w*h*4 half words.  stats: covered px, px with 0<alpha<1 after clamp. */
static void model(const uint8_t *vbd, const uint8_t *cb, const tex_t *t, const scn_t *s, uint16_t *out, unsigned *covered, unsigned *partial, unsigned *clamped) {
    mv_t v[6]; float m[16]; memcpy(m, cb + cs.mvp_off, 64); 
    for (uint32_t i = 0; i < cs.count; i++) { const uint8_t *p = vbd + cs.vtx_off + (size_t)(cs.first_vertex + i) * cs.vtx_stride; memcpy(&v[i].x, p, 8); memcpy(&v[i].u, p + 8, 8); }
    if (s->quad) { float xs[6] = { s->qx0, s->qx0, s->qx1, s->qx1, s->qx0, s->qx1 }, ys[6] = { s->qy0, s->qy1, s->qy0, s->qy0, s->qy1, s->qy1 }; for (int i = 0; i < 6; i++) { v[i].x = xs[i]; v[i].y = ys[i]; } }
    size_t npx = (size_t)cs.w * cs.h; uint16_t clr[4]; for (int c = 0; c < 4; c++) clr[c] = f2h(s->clear[c]);
    for (size_t i = 0; i < npx; i++) memcpy(out + i * 4, clr, 8);
    *covered = *partial = *clamped = 0;
    for (uint32_t tr = 0; tr + 2 < cs.count + 0 && tr < cs.count; tr += 3) {
        double px[3], py[3];
        for (int k = 0; k < 3; k++) {   /* the vertex function's arithmetic: (col1*y + col0*x) + col3, then NDC, then the Y-flipped viewport (0,H,W,-H); snapped to 1/256 */
            const mv_t *a = &v[tr + k]; float cx = (m[4] * a->y + m[0] * a->x) + m[12], cy = (m[5] * a->y + m[1] * a->x) + m[13], cw = (m[7] * a->y + m[3] * a->x) + m[15];
            float nx = cx / cw, ny = cy / cw; float wx = (nx * 0.5f + 0.5f) * (float)cs.w, wy = (float)cs.h + (-(float)cs.h) * (ny * 0.5f + 0.5f);
            px[k] = nearbyint((double)wx * 256.0) / 256.0; py[k] = nearbyint((double)wy * 256.0) / 256.0;
        }
        int o[3] = { 0, 1, 2 }; double area = (px[1] - px[0]) * (py[2] - py[0]) - (py[1] - py[0]) * (px[2] - px[0]); if (area == 0) continue; if (area < 0) { o[1] = 2; o[2] = 1; area = -area; }
        double X[3], Y[3]; for (int k = 0; k < 3; k++) { X[k] = px[o[k]]; Y[k] = py[o[k]]; }
        double minx = fmin(X[0], fmin(X[1], X[2])), maxx = fmax(X[0], fmax(X[1], X[2])), miny = fmin(Y[0], fmin(Y[1], Y[2])), maxy = fmax(Y[0], fmax(Y[1], Y[2]));
        long x0 = (long)floor(minx), x1 = (long)ceil(maxx), y0 = (long)floor(miny), y1 = (long)ceil(maxy); if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > (long)cs.w) x1 = cs.w; if (y1 > (long)cs.h) y1 = cs.h;
        int tl[3]; for (int k = 0; k < 3; k++) { int k2 = (k + 1) % 3; double dx = X[k2] - X[k], dy = Y[k2] - Y[k]; tl[k] = (dy < 0) || (dy == 0 && dx > 0); }   /* top-left rule, inside = positive edge function */
        for (long y = y0; y < y1; y++) for (long x = x0; x < x1; x++) {
            double cx = x + 0.5, cy = y + 0.5, e[3]; int inside = 1;
            for (int k = 0; k < 3; k++) { int k2 = (k + 1) % 3; e[k] = (X[k2] - X[k]) * (cy - Y[k]) - (Y[k2] - Y[k]) * (cx - X[k]); if (e[k] < 0 || (e[k] == 0 && !tl[k])) { inside = 0; break; } }
            if (!inside) continue;
            double w0 = e[1] / area, w1 = e[2] / area, w2 = e[0] / area;   /* weight of vertex 0 is the edge opposite it: edge 1 (v1->v2) */
            double u = w0 * v[tr + o[0]].u + w1 * v[tr + o[1]].u + w2 * v[tr + o[2]].u, vv = w0 * v[tr + o[0]].v + w1 * v[tr + o[1]].v + w2 * v[tr + o[2]].v;
            float src[4]; for (int c = 0; c < 4; c++) src[c] = sample_ch(t, c, u, vv, s->linear);
            if (src[3] < 0.0f || src[3] > 1.0f) (*clamped)++;
            src[3] = src[3] < 0.0f ? 0.0f : src[3] > 1.0f ? 1.0f : src[3];
            uint16_t *o16 = out + ((size_t)y * cs.w + x) * 4; float res[4];
            if (s->blend) { /* ONE, ONE_MINUS_SRC_ALPHA, ADD for colour and alpha (the factors this case records) */
                for (int c = 0; c < 4; c++) { float d = h2f(o16[c]); res[c] = src[c] * 1.0f + d * (1.0f - src[3]); } }
            else for (int c = 0; c < 4; c++) res[c] = src[c];
            for (int c = 0; c < 4; c++) o16[c] = f2h(res[c]);
            (*covered)++; if (src[3] > 0.0f && src[3] < 1.0f) (*partial)++;
        }
    }
}

/* ---- compare ---- */
typedef struct { unsigned diff; double maxd; unsigned mx, my; unsigned maxbits; } cmp_t;
static cmp_t compare(const uint16_t *a, const uint16_t *b) {
    cmp_t r = { 0, 0, 0, 0, 0 };
    for (size_t i = 0; i < (size_t)cs.w * cs.h; i++) { int bad = 0; for (int c = 0; c < 4; c++) { uint16_t x = a[i * 4 + c], y = b[i * 4 + c]; if (x != y) { bad = 1; double d = fabs((double)h2f(x) - (double)h2f(y)); if (d > r.maxd || isnan(d)) { r.maxd = d; r.mx = (unsigned)(i % cs.w); r.my = (unsigned)(i / cs.w); } } }
        r.diff += bad; }
    return r;
}
static void writeppm(const char *prefix, const char *scn, const char *who, const uint16_t *img, long x0, long y0, long w, long h, long step) {
    char p[1100]; snprintf(p, sizeof p, "%s_%s_%s.ppm", prefix, scn, who); FILE *f = fopen(p, "wb"); if (!f) return; fprintf(f, "P6\n%ld %ld\n255\n", w / step, h / step);
    for (long y = 0; y < h; y += step) for (long x = 0; x < w; x += step) { long X = x0 + x, Y = y0 + y; uint8_t px[3] = { 0, 0, 0 }; if (X < (long)cs.w && Y < (long)cs.h) for (int c = 0; c < 3; c++) { float v = h2f(img[((size_t)Y * cs.w + X) * 4 + c]); px[c] = (uint8_t)nearbyintf((v < 0 ? 0 : v > 1 ? 1 : v) * 255.0f); } fwrite(px, 1, 3, f); }
    fclose(f);
}

/* ---- main ---- */
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <case_dir> [--only name] [--ppm-prefix P] [--lagfx-vert F --lagfx-frag F]\n", argv[0]); return 1; }
    g_rtz = getenv("UC_RNE") == 0; g_q8 = getenv("UC_Q8") != 0; g_dir = argv[1]; const char *only = 0, *ppm = 0, *lv = 0, *lf = 0; 
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--only") && i + 1 < argc) only = argv[++i]; else if (!strcmp(argv[i], "--ppm-prefix") && i + 1 < argc) ppm = argv[++i];
        else if (!strcmp(argv[i], "--lagfx-vert") && i + 1 < argc) lv = argv[++i]; else if (!strcmp(argv[i], "--lagfx-frag") && i + 1 < argc) lf = argv[++i];
        else { fprintf(stderr, "unknown arg %s\n", argv[i]); return 1; }
    }
    cs.w = casev("w"); cs.h = casev("h"); cs.fmt = casev("fmt"); cs.count = casev("count"); cs.first_vertex = casev("first_vertex"); cs.vtx_off = casev("vtx_off"); cs.vtx_stride = casev("vtx_stride");
    cs.vb_len = casev("vb_len"); cs.mvp_off = casev("mvp_off"); cs.const_len = casev("const_len"); cs.fsarg_off = casev("fsarg_off"); cs.tex_w = casev("tex_w"); cs.tex_h = casev("tex_h"); cs.tex_row = casev("tex_row");
    cs.tex_mtlfmt = casev("tex_mtlfmt"); cs.samp_min = casev("samp_min"); cs.samp_mag = casev("samp_mag"); cs.samp_addr = casev("samp_addr"); cs.blend = casev("blend");
    cs.bsrc_rgb = casev("blend_src_rgb"); cs.bdst_rgb = casev("blend_dst_rgb"); cs.bop_rgb = casev("blend_op_rgb"); cs.bsrc_a = casev("blend_src_a"); cs.bdst_a = casev("blend_dst_a"); cs.bop_a = casev("blend_op_a");
    if (cs.count != 6 || cs.fmt != 97 || !cs.blend || cs.tex_row != cs.tex_w * 4) { fprintf(stderr, "case shape unsupported by this harness (count %u fmt %u blend %u)\n", cs.count, cs.fmt, cs.blend); return 4; }
    char path[1100]; size_t vbn, cn, tn; snprintf(path, sizeof path, "%s/vb.bin", g_dir); uint8_t *vbd = readfile(path, &vbn); snprintf(path, sizeof path, "%s/const.bin", g_dir); uint8_t *cbd = readfile(path, &cn);
    snprintf(path, sizeof path, "%s/tex.bin", g_dir); uint8_t *tbd = readfile(path, &tn);
    if (vbn != cs.vb_len || cn != cs.const_len || tn != (size_t)cs.tex_row * cs.tex_h || cs.mvp_off + 64 > cn || cs.fsarg_off + 16 > cn || cs.vtx_off + (size_t)(cs.first_vertex + cs.count) * cs.vtx_stride > vbn) { fprintf(stderr, "case sizes inconsistent\n"); return 4; }

    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "m2v-uber-compare", 1, "none", 1, VK_API_VERSION_1_2 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &app }; VK(vkCreateInstance(&ici, 0, &inst));
    uint32_t n = 1; VkResult er = vkEnumeratePhysicalDevices(inst, &n, &pd); if ((er != VK_SUCCESS && er != VK_INCOMPLETE) || !n) return 5;
    VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp); printf("device: %s (Vulkan %u.%u)\n", pp.deviceName, VK_VERSION_MAJOR(pp.apiVersion), VK_VERSION_MINOR(pp.apiVersion));
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES }; f12.bufferDeviceAddress = VK_TRUE; f12.shaderInt8 = VK_TRUE; f12.runtimeDescriptorArray = VK_TRUE;
    f12.descriptorBindingPartiallyBound = VK_TRUE; f12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE; f12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE; f12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12 }; f2.features.shaderInt64 = VK_TRUE; f2.features.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, 0); VkQueueFamilyProperties qp[8]; if (nq > 8) nq = 8; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qp);
    for (qf = 0; qf < nq; qf++) if (qp[qf].queueFlags & VK_QUEUE_GRAPHICS_BIT) break;
    float prio = 1; VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, qf, 1, &prio };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi }; VK(vkCreateDevice(pd, &dci, 0, &dev)); vkGetDeviceQueue(dev, qf, 0, &q);
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qf }; VK(vkCreateCommandPool(dev, &pci, 0, &pool));

    buf_t vb = mkbuf(vbn, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), cbuf = mkbuf(cn, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), zero = mkbuf(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    size_t npx = (size_t)cs.w * cs.h; buf_t rb = mkbuf(npx * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    img_t rt = mkimg(VK_FORMAT_R16G16B16A16_SFLOAT, cs.w, cs.h, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    { VkAttachmentDescription ad = { 0, VK_FORMAT_R16G16B16A16_SFLOAT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL };
      VkAttachmentReference ar = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }; VkSubpassDescription sd = { 0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, 1, &ar };
      VkRenderPassCreateInfo ri = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, 1, &ad, 1, &sd }; VK(vkCreateRenderPass(dev, &ri, 0, &rp)); }
    VkFramebuffer fb; { VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, rp, 1, &rt.v, cs.w, cs.h, 1 }; VK(vkCreateFramebuffer(dev, &fi, 0, &fb)); }

    /* samplers (as captured: nearest/nearest, no mip, clamp-to-edge (VkSamplerAddressMode 2), lod 0..0.25) and a linear one for the sensitivity runs */
    VkSampler smp[2];
    for (int k = 0; k < 2; k++) { VkFilter fl = k ? VK_FILTER_LINEAR : (cs.samp_min ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
        VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, 0, 0, fl, fl, VK_SAMPLER_MIPMAP_MODE_NEAREST, cs.samp_addr, cs.samp_addr, cs.samp_addr, 0, VK_FALSE, 1, VK_FALSE, VK_COMPARE_OP_NEVER, 0, 0.25f, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_FALSE };
        VK(vkCreateSampler(dev, &si, 0, &smp[k])); }

    /* lagfx layout: set 0: 0 storage buffer (VS), 16 sampled image, 17 storage buffer, 18/19 samplers (FS), as the product */
    uint32_t B = 16; char p1[1100], p2[1100];
    VkDescriptorSetLayout la; VkPipelineLayout pla; VkPipeline pa[2]; VkDescriptorSet sa; VkDescriptorPool dpa;
    { VkDescriptorSetLayoutBinding b[5] = { { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT }, { B + 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT },
          { B + 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT }, { B + 2, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT }, { B + 3, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT } };
      VkDescriptorSetLayoutCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 5, b }; VK(vkCreateDescriptorSetLayout(dev, &ci, 0, &la));
      VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &la }; VK(vkCreatePipelineLayout(dev, &pl, 0, &pla));
      VkVertexInputBindingDescription vbd1 = { 0, cs.vtx_stride, VK_VERTEX_INPUT_RATE_VERTEX };
      VkVertexInputAttributeDescription at[3] = { { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 }, { 2, 0, VK_FORMAT_R32_SFLOAT, 16 } };   /* the PSO's vertex_attrs 29:0,29:8,28:16 */
      VkPipelineVertexInputStateCreateInfo vin = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, 0, 0, 1, &vbd1, 3, at };
      snprintf(p1, sizeof p1, "%s", lv ? lv : ""); if (!lv) snprintf(p1, sizeof p1, "%s/lagfx.vert.spv", g_dir); snprintf(p2, sizeof p2, "%s", lf ? lf : ""); if (!lf) snprintf(p2, sizeof p2, "%s/lagfx.frag.spv", g_dir);
      VkShaderModule lvs = load(p1), lfs = load(p2); pa[0] = mkpipe(pla, lvs, lfs, &vin, 0); pa[1] = mkpipe(pla, lvs, lfs, &vin, 1);
      VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 2 } };
      VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 1, 3, ps }; VK(vkCreateDescriptorPool(dev, &dpi, 0, &dpa));
      VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dpa, 1, &la }; VK(vkAllocateDescriptorSets(dev, &ai, &sa)); }
    /* metal2vulkan layout: set 0 empty, set 1 = binding 0 SAMPLED_IMAGE[NI], binding 2 SAMPLER[NS], flags UPDATE_AFTER_BIND|UPDATE_UNUSED_WHILE_PENDING|PARTIALLY_BOUND; push 0..56 VS, 56..100 FS */
    uint32_t NI = 65536, NSM = 4000;
    VkDescriptorSetLayout lb0, lb1; VkPipelineLayout plb; VkPipeline pb[2]; VkDescriptorSet sb; VkDescriptorPool dpb;
    { VkDescriptorSetLayoutCreateInfo c0 = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO }; VK(vkCreateDescriptorSetLayout(dev, &c0, 0, &lb0));
      VkDescriptorSetLayoutBinding b[2] = { { 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, NI, VK_SHADER_STAGE_ALL }, { 2, VK_DESCRIPTOR_TYPE_SAMPLER, NSM, VK_SHADER_STAGE_ALL } };
      VkDescriptorBindingFlags bf[2] = { 7, 7 }; VkDescriptorSetLayoutBindingFlagsCreateInfo bfi = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, 0, 2, bf };
      VkDescriptorSetLayoutCreateInfo c1 = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &bfi, VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT, 2, b }; VK(vkCreateDescriptorSetLayout(dev, &c1, 0, &lb1));
      VkDescriptorSetLayout ls[2] = { lb0, lb1 }; VkPushConstantRange pr[2] = { { VK_SHADER_STAGE_VERTEX_BIT, 0, 56 }, { VK_SHADER_STAGE_FRAGMENT_BIT, 56, 44 } };
      VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 2, ls, 2, pr }; VK(vkCreatePipelineLayout(dev, &pl, 0, &plb));
      snprintf(p1, sizeof p1, "%s/m2v.vert.spv", g_dir); snprintf(p2, sizeof p2, "%s/m2v.frag.spv", g_dir);
      VkPipelineVertexInputStateCreateInfo vin = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO }; VkShaderModule mvs = load(p1), mfs = load(p2); pb[0] = mkpipe(plb, mvs, mfs, &vin, 0); pb[1] = mkpipe(plb, mvs, mfs, &vin, 1);
      VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, NI }, { VK_DESCRIPTOR_TYPE_SAMPLER, NSM } };
      VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT, 1, 2, ps }; VK(vkCreateDescriptorPool(dev, &dpi, 0, &dpb));
      VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dpb, 1, &lb1 }; VK(vkAllocateDescriptorSets(dev, &ai, &sb)); }

    /* textures: real (captured), poke, invert, f16-alpha, decoy */
    tex_t t_real = mktex_bgra8(tbd, cs.tex_w, cs.tex_h);
    uint8_t *tmp = malloc(tn); memcpy(tmp, tbd, tn); { size_t o = ((size_t)10 * cs.tex_w + 10) * 4; tmp[o] = 50; tmp[o + 1] = 100; tmp[o + 2] = 200; tmp[o + 3] = 128; } tex_t t_poke = mktex_bgra8(tmp, cs.tex_w, cs.tex_h);
    for (size_t i = 0; i < tn; i++) tmp[i] = (uint8_t)(255 - tbd[i]); tex_t t_inv = mktex_bgra8(tmp, cs.tex_w, cs.tex_h);
    float *fa = malloc((size_t)cs.tex_w * cs.tex_h * 16); for (uint32_t y = 0; y < cs.tex_h; y++) for (uint32_t x = 0; x < cs.tex_w; x++) { float *p = fa + ((size_t)y * cs.tex_w + x) * 4; p[0] = 0.25f; p[1] = 0.125f; p[2] = 0.5f; p[3] = -0.5f + 2.0f * (float)x / (float)(cs.tex_w - 1); }
    tex_t t_f16 = mktex_f16(fa, cs.tex_w, cs.tex_h);
    for (size_t i = 0; i < tn; i += 4) { tmp[i] = 255; tmp[i + 1] = 128; tmp[i + 2] = 0; tmp[i + 3] = 128; } tex_t t_decoy = mktex_bgra8(tmp, cs.tex_w, cs.tex_h);
    tex_t *texs[4] = { &t_real, &t_poke, &t_inv, &t_f16 };
    img_t decoy_img = upload(&t_decoy);

    uint16_t *res[3] = { malloc(npx * 8), malloc(npx * 8), malloc(npx * 8) }, *keep[NS][3]; for (int i = 0; i < NS; i++) for (int k = 0; k < 3; k++) keep[i][k] = 0;
    int fails = 0, ran = 0; uint8_t *vbc = malloc(vbn), *cbc = malloc(cn);
    printf("case: %ux%u RGBA16F target, %u vertices, texture %ux%u (Metal fmt %u), sampler min/mag %u/%u addr %u, blend VkBlendFactor src %u dst %u op %u\n", cs.w, cs.h, cs.count, cs.tex_w, cs.tex_h, cs.tex_mtlfmt, cs.samp_min, cs.samp_mag, cs.samp_addr, cs.bsrc_rgb, cs.bdst_rgb, cs.bop_rgb);
    for (int si = 0; si < NS; si++) {
        const scn_t *s = &scns[si]; if (only && strcmp(only, "all") && strcmp(only, s->name) && si != 1) continue;   /* base-clear1 is the reference of the controls */
        ran++;
        memcpy(vbc, vbd, vbn); memcpy(cbc, cbd, cn);
        if (s->quad) { float xs[6] = { s->qx0, s->qx0, s->qx1, s->qx1, s->qx0, s->qx1 }, ys[6] = { s->qy0, s->qy1, s->qy0, s->qy0, s->qy1, s->qy1 };
            for (int i = 0; i < 6; i++) { uint8_t *p = vbc + cs.vtx_off + (size_t)(cs.first_vertex + i) * cs.vtx_stride; memcpy(p, &xs[i], 4); memcpy(p + 4, &ys[i], 4); } }
        { float m[16]; memcpy(m, cbc + cs.mvp_off, 64); m[12] += s->shift_x * m[0]; m[13] += s->shift_y * m[5]; memcpy(cbc + cs.mvp_off, m, 64); }
        memcpy(vb.p, vbc, vbn); memcpy(cbuf.p, cbc, cn);
        const tex_t *tx = texs[s->tex]; img_t im = upload(tx); VkSampler sm = s->linear ? smp[1] : smp[0];
        /* lagfx descriptors */
        { VkDescriptorBufferInfo b0 = { cbuf.b, cs.mvp_off, 64 }, b1 = { cbuf.b, cs.fsarg_off, 16 }; VkDescriptorImageInfo i0 = { 0, im.v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, s0 = { sm, 0, 0 };
          VkWriteDescriptorSet w[5] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, &b0 }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, B + 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &i0 },
              { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, B + 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, &b1 }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, B + 2, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &s0 },
              { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sa, B + 3, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &s0 } };
          vkUpdateDescriptorSets(dev, 5, w, 0, 0); }
        /* m2v descriptors: real/variant texture at array index 5, decoy at 6, sampler at index 3 */
        { VkDescriptorImageInfo i5 = { 0, im.v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, i6 = { 0, decoy_img.v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, s3 = { sm, 0, 0 };
          VkWriteDescriptorSet w[3] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sb, 0, 5, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &i5 }, { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sb, 0, 6, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &i6 },
              { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sb, 2, 3, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &s3 } }; vkUpdateDescriptorSets(dev, 3, w, 0, 0); }
        uint8_t push[100]; memset(push, 0, sizeof push);
        { uint64_t s0 = vb.a + cs.vtx_off - 0x80000000ull, s1 = cbuf.a + cs.mvp_off - 0x80000000ull, za = zero.a; uint32_t before = cs.vtx_off, len = cs.vb_len;
          memcpy(push + 0, &s0, 8); memcpy(push + 8, &s1, 8); memcpy(push + 16, &za, 8); memcpy(push + 48, &before, 4); memcpy(push + 52, &len, 4);
          uint32_t tw[2] = { s->m2v_decoy ? 6u : 5u, (s->m2v_decoy ? 80u : tx->mtl) << 16 }, sw[2] = { 3u, 0u }, tail = 0; memcpy(push + 56, tw, 8); memcpy(push + 64, sw, 8); memcpy(push + 96, &tail, 4); }
        for (int who = 0; who < 2; who++) {
            VkCommandBuffer cb = begin(); VkClearValue cv; memcpy(cv.color.float32, s->clear, 16);
            VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, rp, fb, { { 0, 0 }, { cs.w, cs.h } }, 1, &cv }; vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, (who ? pb : pa)[s->blend]);
            VkViewport v = { 0, (float)cs.h, (float)cs.w, -(float)cs.h, 0, 1 }; VkRect2D sc = { { 0, 0 }, { cs.w, cs.h } }; vkCmdSetViewport(cb, 0, 1, &v); vkCmdSetScissor(cb, 0, 1, &sc);
            if (!who) { vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pla, 0, 1, &sa, 0, 0); VkDeviceSize off = cs.vtx_off; vkCmdBindVertexBuffers(cb, 0, 1, &vb.b, &off); }
            else { VkDescriptorSet ss[2] = { sb, sb }; vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, plb, 1, 1, &ss[0], 0, 0);
                   vkCmdPushConstants(cb, plb, VK_SHADER_STAGE_VERTEX_BIT, 0, 56, push); vkCmdPushConstants(cb, plb, VK_SHADER_STAGE_FRAGMENT_BIT, 56, 44, push + 56); }
            vkCmdDraw(cb, cs.count, 1, cs.first_vertex, 0); vkCmdEndRenderPass(cb);
            VkBufferImageCopy bc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { cs.w, cs.h, 1 } };
            VkImageMemoryBarrier br = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, rt.i, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &br);
            vkCmdCopyImageToBuffer(cb, rt.i, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.b, 1, &bc); submit(cb); memcpy(res[who], rb.p, npx * 8);
        }
        unsigned cov, par, clp, cov2, par2, clp2; model(vbc, cbc, tx, s, res[2], &cov, &par, &clp);
        uint16_t *res_m2v_model = res[2];
        if (s->m2v_decoy) { res_m2v_model = malloc(npx * 8); model(vbc, cbc, &t_decoy, s, res_m2v_model, &cov2, &par2, &clp2); }
        cmp_t ab = compare(res[0], res[1]), am = compare(res[0], res[2]), bm = compare(res[1], res_m2v_model);
        printf("[%s] %-28s covered %7u  partial-alpha(0<a<1) %5u  alpha-clamped %5u | lagfx!=m2v %6u (max %.6g @%u,%u) | lagfx!=model %6u (max %.6g) | m2v!=model %6u (max %.6g)\n",
               s->kind, s->name, cov, par, clp, ab.diff, ab.maxd, ab.mx, ab.my, am.diff, am.maxd, bm.diff, bm.maxd);
        if (getenv("UC_DEBUG")) { int sh = 0; for (size_t i = 0; i < npx && sh < 6; i++) if (memcmp(res[0] + i * 4, res[2] + i * 4, 8)) { sh++; printf("   dbg px(%zu,%zu) hw=%04x %04x %04x %04x model=%04x %04x %04x %04x\n", i % cs.w, i / cs.w, res[0][i*4], res[0][i*4+1], res[0][i*4+2], res[0][i*4+3], res[2][i*4], res[2][i*4+1], res[2][i*4+2], res[2][i*4+3]); } }
        int ok;
        if (!strcmp(s->kind, "control") && s->m2v_decoy) { unsigned pred = 0; for (size_t i = 0; i < npx; i++) pred += memcmp(res[2] + i * 4, res_m2v_model + i * 4, 8) != 0; ok = am.diff == 0 && bm.diff == 0 && ab.diff == pred && pred > 0; printf("      CONTROL m2v decoy texture: predicted lagfx!=m2v %u px, actual %u -> %s\n", pred, ab.diff, ok ? "PASS" : "FAIL"); }
        else ok = ab.diff == 0 && am.diff == 0 && bm.diff == 0;
        if (!strcmp(s->kind, "sens")) {
            /* sensitivity input is not a reproduction, but the verdict must still be able to fail:
               lagfx vs metal2vulkan must be bit-identical; CPU model must match exactly for NEAREST,
               and within LINEAR_TOL (2/255, lavapipe bilinear precision; observed max 1.74/255) for LINEAR. */
            const double LINEAR_TOL = 2.0 / 255.0;
            ok = ab.diff == 0 && (s->linear ? (am.maxd <= LINEAR_TOL && bm.maxd <= LINEAR_TOL) : (am.diff == 0 && bm.diff == 0));
            printf("      (sensitivity: input changed, not a reproduction; lagfx==m2v required, model %s -> %s)\n", s->linear ? "within 2/255 (LINEAR)" : "exact (NEAREST)", ok ? "PASS" : "FAIL"); }
        if (!strcmp(s->kind, "control") && s->base_of >= 0 && keep[s->base_of][0]) {
            unsigned ch[3]; for (int k = 0; k < 3; k++) { ch[k] = 0; for (size_t i = 0; i < npx; i++) ch[k] += memcmp(res[k] + i * 4, keep[s->base_of][k] + i * 4, 8) != 0; }
            printf("      CONTROL vs %s: px changed lagfx %u | m2v %u | model %u (informative if model > 0)\n", scns[s->base_of].name, ch[0], ch[1], s->m2v_decoy ? 0 : ch[2]); if (!s->m2v_decoy && ch[2] == 0) ok = 0; }
        if (!ok) fails++;
        if (ppm) { long x0 = 0, y0 = 0, w = 96, h = 96, st = 1; if (s->quad) { w = cs.w; h = cs.h; st = 8; } if (s->shift_x) { x0 = 24; } if (s->linear && !s->quad) {}
                   writeppm(ppm, s->name, "lagfx", res[0], x0, y0, w, h, st); writeppm(ppm, s->name, "m2v", res[1], x0, y0, w, h, st); writeppm(ppm, s->name, "model", res_m2v_model, x0, y0, w, h, st); }
        if (si >= 8 && si <= 11) { keep[si][0] = malloc(npx * 8); memcpy(keep[si][0], res[0], npx * 8); }
        if (si == 1 || si == 0) { for (int k = 0; k < 3; k++) { keep[si][k] = malloc(npx * 8); memcpy(keep[si][k], k == 2 ? res[2] : res[k], npx * 8); } }
        if (s->m2v_decoy) free(res_m2v_model);
        vkDestroyImageView(dev, im.v, 0); vkDestroyImage(dev, im.i, 0); vkFreeMemory(dev, im.m, 0);
    }
    for (int p = 8; p <= 10; p += 2) if (keep[p][0] && keep[p + 1][0]) { cmp_t c = compare(keep[p][0], keep[p + 1][0]); unsigned big = 0; for (size_t i = 0; i < npx; i++) for (int k = 0; k < 4; k++) if (fabs((double)h2f(keep[p][0][i*4+k]) - (double)h2f(keep[p+1][0][i*4+k])) > 2.0 / 255.0) { big++; break; }
        printf("SENS nearest vs linear (lagfx hardware result, %s vs %s): %u px differ, max abs %.6g (= %.2f/255), %u px differ by more than 2/255\n", scns[p].name, scns[p + 1].name, c.diff, c.maxd, c.maxd * 255.0, big); }
    printf("SUMMARY: %d scenarios run, %d failed checks\n", ran, fails);
    return fails ? 1 : 0;
}
