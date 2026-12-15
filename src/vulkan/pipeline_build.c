/* SPDX-License-Identifier: MIT */
#include "pipeline_build.h"
#include "vtx_caps.h"
#include "caps.h"
#include "spv_variants.h"
#include "spv_feat.h"
#include "spv_ssa.h"
#include "spv_cause.h"
#include "pipeline_bundle.h"
#include "pipeline_cache.h"
#include "render_pass.h"
#include "common/log.h"
#include "common/policy.h"
#ifdef LAGFX_HAVE_VULKAN
#include "pipeline_matrix.h"
#include "pipeline_reduce.h"
#endif

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* FNV-1a 64 (with this repo's historical offset basis 1469598103934665603, not the textbook one) of a byte range: the "hash=" printed by the "pipeline-build-fail:" log line and the name of the spv_<hash>_vs/fs.spv dump files. */
uint64_t lagfx_pipeline_spv_hash(const void *data, size_t n) {
    const uint8_t *b = data;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

#ifdef LAGFX_HAVE_VULKAN

static const char *vr_name(VkResult r) {
    switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_INVALID_SHADER_NV: return "VK_ERROR_INVALID_SHADER_NV";
    case VK_ERROR_UNKNOWN: return "VK_ERROR_UNKNOWN";
    case VK_PIPELINE_COMPILE_REQUIRED: return "VK_PIPELINE_COMPILE_REQUIRED";
    default: return "VK_ERROR_(other)";
    }
}

/* The three "once per distinct key" tables below (spv_stats_once, log_spv_words, log_build_failure) are reached from the exec thread AND the async compile workers (and the forced
 * synchronous build of an expired deferral runs next to the still-running worker of the same pipeline): the check-and-insert is serialized (an unlocked nseen++ at the limit wrote past the array). */
static pthread_mutex_t g_dedup_mu = PTHREAD_MUTEX_INITIALIZER;
static uint64_t fnv64(const void *data, size_t n) { return lagfx_pipeline_spv_hash(data, n); }

/* Structure of a large SPIR-V module, logged once per distinct module the first time it reaches vkCreateGraphicsPipelines (shader modules may already exist by then;
 * this is not a vkCreateShaderModule-stage diagnostic). Pure counting over the word stream: no semantics are assumed. Answers "where do 350 KB come from":
 * the opcodes that weigh the most in WORDS (an instruction's length varies, a count alone misleads), the biggest functions in words, calls, branches, undefs.
 * Dedup: 64 hashes; once full, further new modules are NOT printed (one note), and a seen module is never printed again. */
static void spv_stats_once(const char *stage, const void *spv, size_t bytes) {
    if (!spv || bytes < 64u * 1024u || (bytes & 3u)) return;
    static uint64_t seen[64]; static unsigned nseen; static int said_full;
    const uint64_t h = fnv64(spv, bytes);
    pthread_mutex_lock(&g_dedup_mu);
    for (unsigned i = 0; i < nseen; i++) if (seen[i] == h) { pthread_mutex_unlock(&g_dedup_mu); return; }
    if (nseen >= 64u) { const int say = !said_full; said_full = 1; pthread_mutex_unlock(&g_dedup_mu); if (say) LAGFX_WARN("g7-spv-stats: 64 distinct large modules already listed; no more are printed"); return; }
    seen[nseen++] = h;
    pthread_mutex_unlock(&g_dedup_mu);
    const uint32_t *w = (const uint32_t *)spv; const size_t nw = bytes / 4u;
    if (nw < 6u || w[0] != 0x07230203u) { LAGFX_WARN("g7-spv-stats: %s: not a SPIR-V module (%zu B)", stage, bytes); return; }
    enum { NOP = 1024 };
    size_t *cnt = (size_t *)calloc(NOP + 1u, sizeof *cnt), *wds = (size_t *)calloc(NOP + 1u, sizeof *wds);
    if (!cnt || !wds) { free(cnt); free(wds); return; }
    size_t ninst = 0, nfunc = 0, nbad = 0, curw = 0, fw[4] = {0,0,0,0}; unsigned cur_id = 0, fid[4] = {0,0,0,0};
        size_t hdr_words = 0; int in_fn = 0;   /* words before the first OpFunction: capabilities, types, decorations, constants, global variables */
    for (size_t i = 5; i < nw; ) {
        const uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        if (!wc || i + wc > nw) { nbad++; break; }
        ninst++;
        const size_t k = op < NOP ? op : NOP;
        cnt[k]++; wds[k] += wc;
        if (op == 54u) { nfunc++; in_fn = 1; curw = 0; cur_id = wc > 2 ? w[i + 2] : 0; }
        if (!in_fn) hdr_words += wc; else curw += wc;
        if (op == 56u) { in_fn = 0; size_t q = 0; while (q < 4u && fw[q] >= curw) q++; if (q < 4u) { for (size_t m = 3; m > q; m--) fw[m] = fw[m-1], fid[m] = fid[m-1]; fw[q] = curw; fid[q] = cur_id; } }
        i += wc;
    }
    size_t simg = 0, rw = 0, chain = 0;
    for (uint32_t o = 87; o <= 97; o++) simg += cnt[o];   /* OpImageSample*, OpImageFetch (95), OpImageGather (96), OpImageDrefGather (97) */
    rw = cnt[98] + cnt[99];                                /* OpImageRead, OpImageWrite (OpImage 100 is a view cast, not counted) */
    chain = cnt[65] + cnt[66] + cnt[67] + cnt[70];   /* OpAccessChain, InBoundsAccessChain, PtrAccessChain, InBoundsPtrAccessChain (70; 68 is OpArrayLength) */
    LAGFX_WARN("g7-spv-stats: %s hash=%016llx %zu B words=%zu instrs=%zu functions=%zu calls=%zu blocks=%zu br=%zu br_cond=%zu switch=%zu loop_merge=%zu selection_merge=%zu phi=%zu select=%zu undef=%zu extinst=%zu image_sample_fetch_gather=%zu image_read_write=%zu load=%zu store=%zu access_chain=%zu variable=%zu header_words(before 1st function)=%zu bad=%zu",
               stage, (unsigned long long)h, bytes, nw, ninst, nfunc, cnt[57], cnt[248], cnt[249], cnt[250], cnt[251], cnt[246], cnt[247], cnt[245], cnt[169], cnt[1], cnt[12], simg, rw, cnt[61], cnt[62], chain, cnt[59], hdr_words, nbad);
    {   /* "does this module depend on the subgroup size / invocation order": see lagfx_spv_subgroup_info (operations AND built-ins, truncation shown) */
        struct lagfx_spv_sg_info si; lagfx_spv_subgroup_info(spv, bytes, &si);
        char cl[360]; size_t cn = 0; cl[0] = 0;
        for (uint32_t c = 0; c < si.ncap && cn + 8u < sizeof cl; c++) cn += (size_t)snprintf(cl + cn, sizeof cl - cn, "%s%u", c ? "," : "", si.caps[c]);
        LAGFX_WARN("g7-spv-caps: %s hash=%016llx valid=%d capabilities=[%s]%s group_non_uniform_ops=%u quad_ops=%u legacy_group_ops=%u khr_ballot_ops=%u builtin[SubgroupSize=%u NumSubgroups=%u SubgroupId=%u LocalInvocationId=%u masks=%u] control_barrier=%u memory_barrier=%u kill=%u demote=%u (capability ids: 61 GroupNonUniform, 62 Vote, 63 Arithmetic, 64 Ballot, 65 Shuffle, 66 ShuffleRelative, 67 Clustered, 68 Quad; a built-in alone makes the module size-dependent)",
                   stage, (unsigned long long)h, (int)si.valid, cl, si.cap_total > si.ncap ? " TRUNCATED(total in cap_total)" : "", si.group_non_uniform_ops, si.quad_ops, si.legacy_group_ops, si.khr_ballot_ops,
                   si.builtin_subgroup_size, si.builtin_num_subgroups, si.builtin_subgroup_id, si.builtin_local_invocation_id, si.builtin_masks, si.control_barrier, si.memory_barrier, si.kill, si.demote);
        if (si.cap_total > si.ncap) LAGFX_WARN("g7-spv-caps: %s hash=%016llx cap_total=%u (only %u listed)", stage, (unsigned long long)h, si.cap_total, si.ncap);
    }
    for (int top = 0; top < 10; top++) {   /* the ten opcodes that weigh the most in words */
        size_t best = 0, bw = 0;
        for (size_t o = 0; o <= NOP; o++) if (wds[o] > bw) bw = wds[o], best = o;
        if (!bw) break;
        LAGFX_WARN("g7-spv-stats: %s top-opcode #%d: op=%zu%s count=%zu words=%zu bytes=%zu (%.1f%% of the module)", stage, top + 1, best, best == NOP ? "+" : "", cnt[best], wds[best], wds[best] * 4u, 100.0 * (double)wds[best] / (double)nw);
        wds[best] = 0;
    }
    LAGFX_WARN("g7-spv-stats: %s biggest functions (id:words): %u:%zu %u:%zu %u:%zu %u:%zu", stage, fid[0], fw[0], fid[1], fw[1], fid[2], fw[2], fid[3], fw[3]);
    free(cnt); free(wds);
}

/* One diagnostic line per DISTINCT failure key (bounded to 8 keys per process; a repeat of a key is silent, the 9th distinct key says once that the rest is
 * suppressed). Called only after vkCreateGraphicsPipelines failed; creates the two shader modules separately (and destroys them again) to tell which one the driver
 * rejects. Builds nothing that is used afterwards. */
#define FAIL_KEYS_MAX 8u
/* The failing SPIR-V of a pipeline, inline in the device log (once per distinct module hash, modules up to SPV_LOG_MAX bytes, at most SPV_LOG_MODULES of them), so a failure can be reproduced
 * offline from the log alone: lines "pipeline-build-fail-spv: <stage> hash=<h> bytes=<n> line=<k>/<m> <32 hex words>". Rebuild the module with scripts/spv-from-log.py. */
#define SPV_LOG_MAX 40000u
#define SPV_LOG_MODULES 12u
static void log_spv_words(const char *stage, uint64_t h, const uint32_t *spv, size_t bytes) {
    static uint64_t done[SPV_LOG_MODULES];
    static unsigned n;
    if (!spv || !bytes || (bytes & 3u) || bytes > SPV_LOG_MAX) return;
    pthread_mutex_lock(&g_dedup_mu);
    for (unsigned i = 0; i < n; i++) if (done[i] == h) { pthread_mutex_unlock(&g_dedup_mu); return; }
    if (n >= SPV_LOG_MODULES) { pthread_mutex_unlock(&g_dedup_mu); return; }
    done[n++] = h;
    pthread_mutex_unlock(&g_dedup_mu);
    size_t words = bytes / 4u, lines = (words + 31u) / 32u;
    for (size_t l = 0; l < lines; l++) {
        char buf[32 * 9 + 1];
        size_t o = 0;
        for (size_t i = l * 32u; i < words && i < (l + 1u) * 32u; i++) o += (size_t)snprintf(buf + o, sizeof buf - o, "%08x ", spv[i]);
        LAGFX_ERR("pipeline-build-fail-spv: %s hash=%016llx bytes=%zu line=%zu/%zu %s", stage, (unsigned long long)h, bytes, l + 1u, lines, buf);
    }
}

static void log_build_failure(VkDevice device, const lagfx_pipeline_desc_t *desc, const VkPipelineVertexInputStateCreateInfo *vin, VkPrimitiveTopology topo, VkFormat color_fmt, VkResult vr, bool legacy_rp) {
    static struct { uint64_t key; uint64_t count; } seen[FAIL_KEYS_MAX];
    static uint32_t nseen;
    static uint64_t suppressed;
    uint64_t vh = desc->vertex_spv ? fnv64(desc->vertex_spv, desc->vertex_spv_bytes) : 0, fh = desc->fragment_spv ? fnv64(desc->fragment_spv, desc->fragment_spv_bytes) : 0;
    char attrs[256];
    size_t ao = 0;
    attrs[0] = 0;
    for (uint32_t i = 0; i < vin->vertexAttributeDescriptionCount && ao + 40 < sizeof attrs; i++) {
        const VkVertexInputAttributeDescription *a = &vin->pVertexAttributeDescriptions[i];
        ao += (size_t)snprintf(attrs + ao, sizeof attrs - ao, "%sloc%u:fmt%d@%u", i ? "," : "", a->location, (int)a->format, a->offset);
    }
    uint64_t key = vh * 1099511628211ull ^ fh;
    key = (key ^ (uint64_t)(int64_t)vr) * 1099511628211ull;
    key = (key ^ (uint64_t)color_fmt) * 1099511628211ull;
    key = (key ^ (uint64_t)topo) * 1099511628211ull;
    key = (key ^ fnv64(attrs, strlen(attrs))) * 1099511628211ull;
    key = (key ^ (uint64_t)vin->vertexBindingDescriptionCount ^ ((uint64_t)(desc->vertex_entry_point ? fnv64(desc->vertex_entry_point, strlen(desc->vertex_entry_point)) : 0) << 1)) * 1099511628211ull;
    pthread_mutex_lock(&g_dedup_mu);
    for (uint32_t i = 0; i < nseen; i++) if (seen[i].key == key) { seen[i].count++; pthread_mutex_unlock(&g_dedup_mu); return; }
    if (nseen >= FAIL_KEYS_MAX) {
        const bool first = !suppressed++;
        pthread_mutex_unlock(&g_dedup_mu);
        if (first) LAGFX_ERR("pipeline-build-fail: more than %u distinct failure keys; further failures are not logged", FAIL_KEYS_MAX);
        return;
    }
    seen[nseen].key = key, seen[nseen].count = 1, nseen++;
    pthread_mutex_unlock(&g_dedup_mu);
    /* each module on its own */
    const char *vm = "not-checked(no spirv given)", *fm = "not-checked(no spirv given)";
    char vb[48], fb[48];
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    VkShaderModule m = VK_NULL_HANDLE;
    if (desc->vertex_spv && desc->vertex_spv_bytes && !(desc->vertex_spv_bytes & 3u)) {
        ci.codeSize = desc->vertex_spv_bytes, ci.pCode = desc->vertex_spv;
        VkResult r = vkCreateShaderModule(device, &ci, NULL, &m);
        snprintf(vb, sizeof vb, "%s", r == VK_SUCCESS ? "accepted" : vr_name(r)), vm = vb;
        if (m) vkDestroyShaderModule(device, m, NULL);
        m = VK_NULL_HANDLE;
    }
    if (desc->fragment_spv && desc->fragment_spv_bytes && !(desc->fragment_spv_bytes & 3u)) {
        ci.codeSize = desc->fragment_spv_bytes, ci.pCode = desc->fragment_spv;
        VkResult r = vkCreateShaderModule(device, &ci, NULL, &m);
        snprintf(fb, sizeof fb, "%s", r == VK_SUCCESS ? "accepted" : vr_name(r)), fm = fb;
        if (m) vkDestroyShaderModule(device, m, NULL);
    }
    log_spv_words("vs", vh, desc->vertex_spv, desc->vertex_spv_bytes);
    log_spv_words("fs", fh, desc->fragment_spv, desc->fragment_spv_bytes);
    LAGFX_ERR("pipeline-build-fail: result=%s(%d) vs[bytes=%zu hash=%016llx module=%s entry=%s] fs[bytes=%zu hash=%016llx module=%s entry=%s] "
              "vertex_bindings=%u vertex_attrs=%u[%s] stride=%u color_format=%d topology=%d render_path=%s "
              "caps_mask=0x%x air[vs=%08x fs=%08x] distinct_failures=%u",
              vr_name(vr), (int)vr, desc->vertex_spv_bytes, (unsigned long long)vh, vm, desc->vertex_entry_point ? desc->vertex_entry_point : "main",
              desc->fragment_spv_bytes, (unsigned long long)fh, fm, desc->fragment_entry_point ? desc->fragment_entry_point : "main",
              vin->vertexBindingDescriptionCount, vin->vertexAttributeDescriptionCount, attrs,
              vin->vertexBindingDescriptionCount ? vin->pVertexBindingDescriptions[0].stride : 0u, (int)color_fmt, (int)topo, legacy_rp ? "legacy_renderpass(VkRenderPass,no VkPipelineRenderingCreateInfo)" : "dynamic_rendering(VkPipelineRenderingCreateInfo,no-renderpass)", desc->caps_enabled, (unsigned)desc->air_vs_hash32, (unsigned)desc->air_fs_hash32, nseen);
}

/* Failure bundle, informational part: the Vulkan create-info state exactly as built above (one fact per line; the bundle prefixes each line with "# "). */
static void describe_state(char *buf, size_t cap, const VkGraphicsPipelineCreateInfo *g, const VkPipelineRenderingCreateInfo *ri) {
    size_t o = 0;
#define W(...) do { if (o + 1u < cap) { int w_ = snprintf(buf + o, cap - o, __VA_ARGS__); if (w_ > 0) o = (size_t)w_ >= cap - o ? cap - 1u : o + (size_t)w_; } } while (0)
    const VkPipelineVertexInputStateCreateInfo *vi = g->pVertexInputState;
    for (uint32_t i = 0; i < vi->vertexBindingDescriptionCount; i++) W("vertex_binding %u stride=%u rate=%d\n", vi->pVertexBindingDescriptions[i].binding, vi->pVertexBindingDescriptions[i].stride, (int)vi->pVertexBindingDescriptions[i].inputRate);
    for (uint32_t i = 0; i < vi->vertexAttributeDescriptionCount; i++) W("vertex_attr loc=%u binding=%u format=%d offset=%u\n", vi->pVertexAttributeDescriptions[i].location, vi->pVertexAttributeDescriptions[i].binding, (int)vi->pVertexAttributeDescriptions[i].format, vi->pVertexAttributeDescriptions[i].offset);
    W("topology %d primitiveRestart %u\n", (int)g->pInputAssemblyState->topology, g->pInputAssemblyState->primitiveRestartEnable);
    W("rendering viewMask=%u colorAttachments=%u depthFormat=%d stencilFormat=%d\n", ri->viewMask, ri->colorAttachmentCount, (int)ri->depthAttachmentFormat, (int)ri->stencilAttachmentFormat);
    for (uint32_t i = 0; i < ri->colorAttachmentCount; i++) W("color_format[%u] %d\n", i, (int)ri->pColorAttachmentFormats[i]);
    const VkPipelineColorBlendStateCreateInfo *cb = g->pColorBlendState;
    W("blend flags=0x%x logicOpEnable=%u attachments=%u\n", (unsigned)cb->flags, cb->logicOpEnable, cb->attachmentCount);
    for (uint32_t i = 0; i < cb->attachmentCount; i++) { const VkPipelineColorBlendAttachmentState *a = &cb->pAttachments[i];
        W("blend_att[%u] enable=%u color=%d/%d/%d alpha=%d/%d/%d writeMask=0x%x\n", i, a->blendEnable, (int)a->srcColorBlendFactor, (int)a->dstColorBlendFactor, (int)a->colorBlendOp, (int)a->srcAlphaBlendFactor, (int)a->dstAlphaBlendFactor, (int)a->alphaBlendOp, (unsigned)a->colorWriteMask); }
    const VkPipelineRasterizationStateCreateInfo *r = g->pRasterizationState;
    W("raster polygon=%d cull=%d front=%d depthClamp=%u discard=%u depthBias=%u lineWidth=%g\n", (int)r->polygonMode, (int)r->cullMode, (int)r->frontFace, r->depthClampEnable, r->rasterizerDiscardEnable, r->depthBiasEnable, (double)r->lineWidth);
    W("multisample samples=%d sampleShading=%u\n", (int)g->pMultisampleState->rasterizationSamples, g->pMultisampleState->sampleShadingEnable);
    const VkPipelineDepthStencilStateCreateInfo *d = g->pDepthStencilState;
    W("depth_stencil(static) depthTest=%u depthWrite=%u compare=%d stencilTest=%u (dynamic when listed below)\n", d->depthTestEnable, d->depthWriteEnable, (int)d->depthCompareOp, d->stencilTestEnable);
    W("viewport(static,ignored: dynamic) x=%g y=%g w=%g h=%g\n", (double)g->pViewportState->pViewports[0].x, (double)g->pViewportState->pViewports[0].y, (double)g->pViewportState->pViewports[0].width, (double)g->pViewportState->pViewports[0].height);
    W("dynamic_states");
    for (uint32_t i = 0; i < g->pDynamicState->dynamicStateCount; i++) W(" %d", (int)g->pDynamicState->pDynamicStates[i]);
    W("\n");
    for (uint32_t i = 0; i < g->stageCount; i++) W("stage %d module=handle entry=%s specialization=none\n", (int)g->pStages[i].stage, g->pStages[i].pName);
#undef W
    buf[o < cap ? o : cap - 1u] = 0;
}

/* g7-pipe-spvfeat (logging only; nothing reads it): one line per distinct (vertex module, fragment module, pipeline state, VkResult) with the pipeline-state hash and a structural summary of BOTH modules
 * (spv_feat.h), so that FAILED and BUILT pipelines of one device log can be compared on the same columns (the log carries the SPIR-V of failed modules only). state_hash = FNV-1a of the
 * describe_state() text (vertex input, topology, formats, blend, raster, multisample, dynamic state) WITHOUT any shader, so two failures with the same hash differ in the shaders only.
 * Bounded: 256 distinct lines, then one note; the dedup table is shared with the other once-only logs (g_dedup_mu). */
static void spv_feat_log(const lagfx_pipeline_desc_t *desc, VkResult vr, const VkGraphicsPipelineCreateInfo *g, const VkPipelineRenderingCreateInfo *ri) {
    if (!desc || !desc->vertex_spv || !desc->fragment_spv) return;
    /* WHICH module did Vulkan get? vertex_spv / fragment_spv are the modules as RESOLVED; when a variant module (pre-built table, runtime-specialized, unnormalized-sampler rewrite) was
     * handed over instead (desc->*_built_differs), describing the resolved SPIR-V as the built module would be wrong. A pre-built variant carries its own SPIR-V (fragment_built_spv) and
     * is described itself; a runtime-specialized one only has an id here (its structure is printed once at creation: g7-spec-rt-feat) and is marked, with the resolved module's
     * hash and structure shown under "orig". */
    const int vdiff = desc->vertex_built_differs != 0, fdiff = desc->fragment_built_differs != 0;
    const void *fspv = desc->fragment_spv; size_t fbytes = desc->fragment_spv_bytes; int f_orig_only = 0;
    if (fdiff) { if (desc->fragment_built_spv && desc->fragment_built_bytes) fspv = desc->fragment_built_spv, fbytes = desc->fragment_built_bytes; else f_orig_only = 1; }
    static struct { uint64_t v, f, s; int32_t r; } seen[256]; static unsigned nseen; static int said_full;
    const uint64_t hv = fnv64(desc->vertex_spv, desc->vertex_spv_bytes), hf = fdiff && desc->fragment_built_id ? desc->fragment_built_id : fnv64(fspv, fbytes);
    char st[6144]; describe_state(st, sizeof st, g, ri);
    const uint64_t sh = fnv64(st, strlen(st));
    pthread_mutex_lock(&g_dedup_mu);
    for (unsigned i = 0; i < nseen; i++) if (seen[i].v == hv && seen[i].f == hf && seen[i].s == sh && seen[i].r == (int32_t)vr) { pthread_mutex_unlock(&g_dedup_mu); return; }
    if (nseen >= 256u) { const int say = !said_full; said_full = 1; pthread_mutex_unlock(&g_dedup_mu); if (say) LAGFX_WARN("g7-pipe-spvfeat: 256 distinct (vs, fs, state, result) lines already printed; no more are printed"); return; }
    seen[nseen].v = hv, seen[nseen].f = hf, seen[nseen].s = sh, seen[nseen].r = (int32_t)vr; nseen++;
    pthread_mutex_unlock(&g_dedup_mu);
    struct lagfx_spv_feat fv, ff; char sv[768], sf[768];
    lagfx_spv_feat_scan(desc->vertex_spv, desc->vertex_spv_bytes, &fv); lagfx_spv_feat_format(&fv, sv, sizeof sv);
    lagfx_spv_feat_scan(fspv, fbytes, &ff); lagfx_spv_feat_format(&ff, sf, sizeof sf);
    LAGFX_WARN("g7-pipe-spvfeat: pipe_ref=%u gen=%llu vk=%d%s state_hash=%016llx vs{hash=%016llx %zu B %s%s} fs{hash=%016llx %zu B %s%s}", desc->log_ref, (unsigned long long)desc->log_gen, (int)vr,
               vr == VK_SUCCESS ? "" : "(FAILED)", (unsigned long long)sh, (unsigned long long)hv, desc->vertex_spv_bytes, vdiff ? "BUILT-MODULE-DIFFERS(vertex variant; structure below is the resolved module's) " : "", sv,
               (unsigned long long)hf, fbytes, fdiff ? (f_orig_only ? "BUILT-MODULE-DIFFERS(runtime-specialized; id above is the built module's, structure below is the RESOLVED module's, see g7-spec-rt-feat) " : "BUILT-MODULE=pre-built-variant ") : "", sf);
}

static _Thread_local int32_t g_last_vr;   /* VkResult of this thread's last vkCreateGraphicsPipelines in lagfx_pipeline_build() (the repro reads it) */
int32_t lagfx_pipeline_build_last_result(void) { return g_last_vr; }
static _Thread_local int64_t g_last_vk_us = -1;   /* wall time (us) of this thread's last vkCreateGraphicsPipelines in lagfx_pipeline_build(); -1 = none reached it (the A2Xghfc variant probe reads it) */
int64_t lagfx_pipeline_build_last_vk_us(void) { return g_last_vk_us; }
static _Thread_local int g_quiet;
void lagfx_pipeline_build_quiet(int on) { g_quiet = on; }

/* MTLVertexFormat (public Metal enum) -> VkFormat for the formats the PSO attribute decode may carry; VK_FORMAT_UNDEFINED = not handled (the caller falls back to
 * the reflected float tight-pack). 37 is UInt2 (UInt is 36) and 52 is ShortNormalized (UChar4Normalized_BGRA is 42); the earlier table had 37 as a one-component UInt and 52 as
 * BGRA8, which are other enum values. Neither 37 nor 52 appears in the device dumps of runs 231501/230109 (only 27 and 29 do), so this is a table correction against the
 * public enum, not a fix of an observed symptom. */
VkFormat lagfx_pso_vertex_format_to_vk(uint32_t f) {
    switch (f) {
    case 3:  return VK_FORMAT_R8G8B8A8_UINT;          /* UChar4 */
    case 9: {  /* UChar4Normalized. Metal defines this as (r,g,b,a) = bytes 0..3 (the BGRA-ordered one is 42, UChar4Normalized_BGRA). The default stays B8G8R8A8 (a compensation from a device observation, "R8G8B8A8 rendered blue UI as red";
                * the observation's evidence is NOT in this repository's history: the line arrived in the import commit ba64016). LAGFX_VERTEX_FMT9=rgba selects the Metal-conformant R8G8B8A8_UNORM so a device run can show which one the
                * screen needs, with nothing else changed. Read on every call (pipeline build only, not per draw). */
        const char *e = getenv("LAGFX_VERTEX_FMT9");
        return (e && e[0] == 'r' && e[1] == 'g' && e[2] == 'b' && e[3] == 'a' && e[4] == 0) ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM;
    }
    default: { lagfx_mtl_vfmt_t vi; return lagfx_mtl_vfmt_info(f, &vi) ? vi.vk : VK_FORMAT_UNDEFINED; }   /* every other public MTLVertexFormat: vtx_caps.c */
    }
}

/* Vertex-input state for desc (n_vtx_inputs > 0). Returns false and sets *bad_attr (the first offending reflected input, by index) when
 *  - an attribute was decoded for it but its Metal vertex format is not known to lagfx_pso_vertex_format_to_vk, or
 *  - desc->pso_attrs_serialized is set and no attribute was decoded for it (bad_attr >= n_pso_attrs).
 * The offending entry gets VK_FORMAT_UNDEFINED in vattr[] and is NOT given a guessed format; every other entry keeps its own PSO format and offset.
 * Rules by source of the layout:
 *  - serialized descriptor (pso_attrs_serialized): reflected input a uses decoded attribute a. Inputs beyond the decoded attributes are an error, never
 *    float-packed (no dumped arm64 PSO has fewer decoded attributes than reflected inputs with the current decoder: tools dump-vtxattrs over the 231501/230109 dumps;
 *    the only dumped undercounts came from the pre-ea60375 decoder that dropped attribute 0).
 *  - otherwise (x86 draw path, hand-built descriptors): n_pso_attrs >= count uses the decoded attributes; fewer (incl. 0) = reflected float tight-pack for all. */
static uint32_t vk_format_components(VkFormat f) {
    for (uint32_t m = 1u; m <= 53u; m++) { lagfx_mtl_vfmt_t vi; if (lagfx_mtl_vfmt_info(m, &vi) && vi.vk == f) return vi.ncomp; }
    return 0u;
}

bool lagfx_pipeline_vertex_input(const lagfx_pipeline_desc_t *desc, VkVertexInputBindingDescription *vbind,
                                 VkVertexInputAttributeDescription vattr[8], uint32_t *out_n, uint32_t *bad_attr) {
    return lagfx_pipeline_vertex_input_ex(desc, vbind, vattr, out_n, bad_attr, NULL);
}

/* Pairing by ELIMINATION for the one input whose source the translator could not trace (src_known=0, not unfed): when every other input resolves to exactly one decoded attribute
 * (same slot + offset, or the positional attribute for an unfed input) and exactly ONE decoded attribute is left unclaimed, that attribute is the only layout the PSO has for it.
 * Nothing is guessed: two unknown inputs, an ambiguous known input, or more than one leftover attribute all return npa (= no pairing, the caller refuses as before).
 * Seen on device (Adreno 840, FS 4cd952bb: {loc0 unknown, loc1 buf1@8} vs {Float2@0, Half4@8}, stride 16): 1,980 draws were skipped for lack of this. */
static uint32_t vin_pair_by_elimination(const lagfx_pipeline_desc_t *desc, uint32_t nvi, uint32_t npa, uint32_t a) {
    if (npa == 0u || npa > 8u) return npa;
    uint32_t claimed = 0u;
    for (uint32_t b = 0; b < nvi; b++) {
        if (b == a) continue;
        if (desc->vtx_in_src_unfed[b]) { if (b < npa) claimed |= 1u << b; continue; }
        if (!desc->vtx_in_src_known[b]) return npa;   /* a second unknown input: no elimination */
        uint32_t nhit = 0, hit = npa;
        for (uint32_t k = 0; k < npa; k++) {
            if (desc->pso_attr_off[k] != desc->vtx_in_src_off[b]) continue;
            if (desc->vtx_in_buf_known[b] && desc->pso_attr_buf_known && desc->pso_attr_buf[k] != desc->vtx_in_buf[b]) continue;
            nhit++, hit = k;
        }
        if (nhit != 1u) return npa;   /* none or ambiguous: the known input is not settled, so nothing can be left over */
        claimed |= 1u << hit;
    }
    uint32_t left = 0, pick = npa;
    for (uint32_t k = 0; k < npa; k++) if (!(claimed & (1u << k))) left++, pick = k;
    return left == 1u ? pick : npa;
}

/* Metal converts a fetched attribute to the type the vertex function DECLARES (UChar4 -> float4 gives 1.0,2.0,..: values, not normalized); Vulkan wants the vertex format class to match the shader input.
 * Only the case the table can get wrong is handled: an UNSIGNED INTEGER format read by a FLOAT input becomes the matching SCALED format (same values, converted by the fetch). Unknown class (0) changes nothing. */
VkFormat lagfx_vin_adapt_class(VkFormat f, uint8_t cls) { if (cls == 1u && lagfx_vtxcap_int_kind(f)) { VkFormat sc = lagfx_vtxcap_scaled(f); if (sc != VK_FORMAT_UNDEFINED) return sc; } return f; }
#define vin_adapt_class lagfx_vin_adapt_class
/* rw_locs != NULL: the caller (lagfx_pipeline_build) can convert a float input fetched as R8G8B8A8_UINT in the vertex shader. Then an attribute whose USCALED format the device lacks keeps
 * R8G8B8A8_UINT (if the device fetches that) and its Location is set in *rw_locs; with NULL (lagfx_pipeline_vertex_input_ex) it is refused as before. */
static bool vin_build(const lagfx_pipeline_desc_t *desc, VkVertexInputBindingDescription vbind[LAGFX_VTX_MAX_BINDINGS], uint32_t *out_nbind,
                      VkVertexInputAttributeDescription vattr[8], uint32_t *out_n, uint32_t *bad_attr, int *why, uint32_t rw_locs[2]) {
    if (why) *why = LAGFX_VIN_OK;
    if (rw_locs) rw_locs[0] = rw_locs[1] = 0u;   /* [0] = Locations fetched as UNSIGNED ints, [1] = as SIGNED ints, converted to float in the vertex shader */
    uint32_t nvi = desc->n_vtx_inputs > 8u ? 8u : desc->n_vtx_inputs;
    uint32_t off = 0u;
    const uint32_t nb = desc->vtx_nbind >= 2u ? (desc->vtx_nbind > LAGFX_VTX_MAX_BINDINGS ? LAGFX_VTX_MAX_BINDINGS : desc->vtx_nbind) : 1u;   /* vertex streams: 1 = the single-stream fields of desc */
    uint32_t boff[LAGFX_VTX_MAX_BINDINGS] = { 0u, 0u, 0u, 0u };   /* tight size of the attributes of each stream (the sanity floor of its stride) */
    uint32_t bext[LAGFX_VTX_MAX_BINDINGS] = { 0u, 0u, 0u, 0u };   /* byte extent the attributes of each stream really occupy: max(offset + size of the format fetched). boff counts the REFLECTED components (a Float2 attribute read by a float4 input counts 16, a Half4 read as float4 counts 16 not 8), so it can exceed the real extent */
    bool ok = true;
    bool serialized = desc->pso_attrs_serialized != 0u;
    uint32_t npa = desc->n_pso_attrs > 8u ? 8u : desc->n_pso_attrs;
    bool use_pso_attrs = serialized || desc->n_pso_attrs >= nvi;
    /* Source-offset pairing: when the vertex shader is a vertex fetch wrapper the translator knows, per input, the buffer offset (and slot) it loads from. Such an
     * input uses the decoded attribute with the SAME buffer slot (when both sides know it) and offset, whatever its position in the list (the descriptor may declare
     * attributes the shader does not read). Positional pairing remains only for modules where no input has a known offset. */
    bool by_offset = false;
    for (uint32_t a = 0; a < nvi; a++) if (desc->vtx_in_src_known[a]) by_offset = true;   /* an unfed input alone does not switch the mode */
    by_offset = by_offset && use_pso_attrs;
    for (uint32_t a = 0; a < nvi; a++) {
        uint32_t c = desc->vtx_in_comp[a]; if (c < 1u) c = 1u; if (c > 4u) c = 4u;
        VkFormat fmt = (c == 1u) ? VK_FORMAT_R32_SFLOAT :
                       (c == 2u) ? VK_FORMAT_R32G32_SFLOAT :
                       (c == 3u) ? VK_FORMAT_R32G32B32_SFLOAT :
                                   VK_FORMAT_R32G32B32A32_SFLOAT;
        uint32_t aoff = off;
        uint32_t kk = npa;   /* the decoded attribute this input reads (npa = none known): it names the stream */
        if (use_pso_attrs && by_offset) {
            uint32_t hit = npa, nhit = 0, hit_ok = npa, nhit_ok = 0;
            if (desc->vtx_in_src_known[a] && !desc->vtx_in_src_unfed[a]) {
                for (uint32_t k = 0; k < npa; k++) {
                    if (desc->pso_attr_off[k] != desc->vtx_in_src_off[a]) continue;
                    if (desc->vtx_in_buf_known[a] && desc->pso_attr_buf_known && desc->pso_attr_buf[k] != desc->vtx_in_buf[a]) continue;
                    nhit++, hit = k;
                    if (vk_format_components(lagfx_pso_vertex_format_to_vk(desc->pso_attr_fmt[k])) >= c) nhit_ok++, hit_ok = k;
                }
            }
            int r = LAGFX_VIN_OK;
            aoff = 0u; fmt = VK_FORMAT_UNDEFINED;
            if (desc->vtx_in_src_unfed[a]) {
                /* The wrapper hands the real function `undef` for this input: nothing it could read is wrong, and it consumes no source offset. It keeps the positional
                 * pairing this input had before offsets were known (decoded attribute a, else the reflected float format at offset 0), so the layout of these PSOs does not change. */
                if (a < npa) { kk = a; aoff = desc->pso_attr_off[a]; fmt = lagfx_pso_vertex_format_to_vk(desc->pso_attr_fmt[a]); if (fmt == VK_FORMAT_UNDEFINED) r = LAGFX_VIN_UNKNOWN_FMT; }
                else fmt = (c == 1u) ? VK_FORMAT_R32_SFLOAT : (c == 2u) ? VK_FORMAT_R32G32_SFLOAT : (c == 3u) ? VK_FORMAT_R32G32B32_SFLOAT : VK_FORMAT_R32G32B32A32_SFLOAT;
                goto paired;
            }
            if (!desc->vtx_in_src_known[a]) {
                const uint32_t k = vin_pair_by_elimination(desc, nvi, npa, a);
                if (k >= npa) r = LAGFX_VIN_UNKNOWN_SRC;
                else {   /* the only decoded attribute left; fewer components than the input loads are filled by the format conversion (Vulkan: missing components read as 0,0,1) */
                    kk = k;
                    aoff = desc->pso_attr_off[k]; fmt = lagfx_pso_vertex_format_to_vk(desc->pso_attr_fmt[k]);
                    if (fmt == VK_FORMAT_UNDEFINED) r = LAGFX_VIN_UNKNOWN_FMT;
                    else { static _Atomic uint32_t n_elim; const uint32_t q = atomic_fetch_add_explicit(&n_elim, 1u, memory_order_relaxed);
                           if (q < 8u) LAGFX_WARN("g7-vin-elim: input %u (loc%u, %u comp) has no traced source; paired with the only unclaimed decoded attribute a%u (fmt=%u off=%u) by elimination", a, (unsigned)desc->vtx_in_loc[a], (unsigned)c, k, (unsigned)desc->pso_attr_fmt[k], (unsigned)desc->pso_attr_off[k]); }
                }
            }
            else if (nhit == 0u) r = LAGFX_VIN_NO_ATTR_AT_OFFSET;
            else if (nhit_ok > 1u) r = LAGFX_VIN_AMBIGUOUS_OFFSET;        /* two attributes with this slot+offset and both fit: never pick the first silently */
            else if (nhit_ok == 0u) r = LAGFX_VIN_INCOMPATIBLE;           /* fewer components than the shader loads */
            else {
                hit = hit_ok; kk = hit_ok;
                aoff = desc->pso_attr_off[hit]; fmt = lagfx_pso_vertex_format_to_vk(desc->pso_attr_fmt[hit]);
                if (fmt == VK_FORMAT_UNDEFINED) r = LAGFX_VIN_UNKNOWN_FMT;
            }
            (void)hit;
paired:
            if (r != LAGFX_VIN_OK && ok) { ok = false; if (bad_attr) *bad_attr = a; if (why) *why = r; }
        } else if (use_pso_attrs) {
            if (a < npa) {
                kk = a;
                aoff = desc->pso_attr_off[a];
                fmt = lagfx_pso_vertex_format_to_vk(desc->pso_attr_fmt[a]);
            } else {   /* serialized descriptor with fewer attributes than reflected inputs: no layout evidence for this Location */
                aoff = 0u;
                fmt = VK_FORMAT_UNDEFINED;
            }
            if (fmt == VK_FORMAT_UNDEFINED && ok) { ok = false; if (bad_attr) *bad_attr = a; if (why) *why = a < npa ? LAGFX_VIN_UNKNOWN_FMT : LAGFX_VIN_NO_ATTR; }
        }
        {
            const VkFormat raw = fmt;
            fmt = vin_adapt_class(fmt, desc->vtx_in_class[a]);
            const bool vf = desc->vtx_fmt_valid != 0u;
            const int ik = (desc->vtx_in_class[a] == 1u) ? lagfx_vtxcap_int_kind(raw) : 0;   /* an integer attribute read by a FLOAT input: Metal converts to float VALUES */
            if (ik && !(fmt != raw && lagfx_vtxcap_ok(lagfx_pdesc_vtxmask(desc), vf, fmt))) {   /* no usable SCALED format on this device (or none exists: 32-bit / 3-component) */
                if (rw_locs && desc->vtx_in_loc[a] < 32u && lagfx_vtxcap_ok(lagfx_pdesc_vtxmask(desc), vf, raw)) {
                    fmt = raw; rw_locs[ik == 2 ? 1 : 0] |= 1u << desc->vtx_in_loc[a];   /* integer attribute + shader-side OpConvertU/SToF (same values as the SCALED fetch) */
                } else if (fmt == raw && ok) { ok = false; if (bad_attr) *bad_attr = a; if (why) *why = LAGFX_VIN_FMT_UNSUPPORTED; }   /* no conversion possible (x86 path / no shader): refuse, do not hand the driver the wrong class */
            }
        }
        if (fmt != VK_FORMAT_UNDEFINED && !lagfx_vtxcap_ok(lagfx_pdesc_vtxmask(desc), desc->vtx_fmt_valid != 0u, fmt) && ok) { ok = false; if (bad_attr) *bad_attr = a; if (why) *why = LAGFX_VIN_FMT_UNSUPPORTED; }   /* refuse explicitly instead of handing the driver an unusable format */
        uint32_t bnd = 0u;
        if (nb >= 2u) {   /* several streams: the attribute belongs to the stream of its Metal buffer slot */
            uint32_t j = nb;
            if (kk < npa && desc->pso_attr_buf_known) for (uint32_t q = 0; q < nb; q++) if (desc->vtx_b_slot[q] == desc->pso_attr_buf[kk]) { j = q; break; }
            if (j >= nb) { if (ok) { ok = false; if (bad_attr) *bad_attr = a; if (why) *why = LAGFX_VIN_NO_BINDING; } j = 0u; }   /* never silently moved to another stream */
            bnd = j;
        }
        vattr[a] = (VkVertexInputAttributeDescription){
            .location = desc->vtx_in_loc[a], .binding = bnd, .format = fmt, .offset = aoff,
        };
        off += c * 4u;
        boff[bnd] += c * 4u;
        {   /* the bytes this attribute really occupies in its stream: the decoded Metal format's size when it came from the PSO, else the reflected float layout (then equal to boff) */
            lagfx_mtl_vfmt_t vi; uint32_t sz = c * 4u;
            if (kk < npa && lagfx_mtl_vfmt_info(desc->pso_attr_fmt[kk], &vi) && vi.bytes) sz = vi.bytes;
            if (aoff + sz > bext[bnd]) bext[bnd] = aoff + sz;
        }
    }
    /* Vertex stride, in priority order (per stream; a descriptor with several streams has no env override):
     *  1. desc->vtx_stride — the REAL stride decoded from the PSO's serialized
     *     MTLVertexDescriptor (lagfx_parse_pso_vertex_stride). Authoritative
     *     and per-pipeline (CoreAnimation composites = 48, fullscreen quad = 24).
     *  2. LAGFX_VTX_STRIDE env override (diagnostic / global probe).
     *  3. round8(sum of attr sizes) — the legacy heuristic; correct only when
     *     there is no trailing padding, and WRONG for the CA composites (tight
     *     sum rounds to 24 while the real stride is 48 → every other vertex
     *     misread → horizontal-band smear). Fallback of last resort. */
    /* The decoded PSO stride is AUTHORITATIVE whenever present and sane.
     * lldb ground truth (GOAL-M2x, 2026-07-21, WindowServer
     * PGSerializerRenderCommandEncoder): the indexed-quad composite draws
     * (0x23/0x28/0x2c) bind a 48-byte-stride pool buffer — float4
     * SCREEN-SPACE pos@0 (w=1), float2 normalized texcoord@16, rgba8
     * color@32 — while the shader reflects only 2 attrs (extent 32). The
     * former "+8 B of the reflected extent" clamp rejected the real 48 →
     * stride 32 → v0 correct, v1/v2 read from attr padding → the
     * degenerate (v1==v2) triangles. The reflected extent is the shader's
     * VIEW of the vertex, not the buffer stride; only the PSO's serialized
     * MTLVertexDescriptor knows the buffer layout. */
    /* Step function / rate of each stream's layout (pipeline_build.h vtx_step_func_plus1): only what Vulkan expresses is built, the rest fails this pipeline instead of reading per vertex. */
    for (uint32_t j = 0; j < nb; j++) {
        const uint32_t tight = nb >= 2u ? boff[j] : off;
        uint32_t stride = (tight + 7u) & ~7u;
        const uint32_t dstride = nb >= 2u ? desc->vtx_b_stride[j] : desc->vtx_stride;
        /* The sanity floor of the decoded stride is the bytes the attributes really occupy, never more than the reflected-component sum: the stroke pipelines 4cd952bb (macOS setup
         * "Hello", Adreno 840 run 13:19, PSO 105/103/81/214) reflect two float4 inputs fed by {Float2 @0, Half4 @8} with stride 16; the sum (32) is above the real stride, the decoded 16
         * was rejected, the binding got 32 and every vertex i was fetched from guest vertex 2 * i. A real extent above the sum (a wider attribute read by fewer components) keeps the old floor. */
        const uint32_t real = bext[nb >= 2u ? j : 0u], floor_b = (real && real < tight) ? real : tight;
        if (dstride >= floor_b && dstride <= 256u) stride = dstride;
        if (nb < 2u) {
            const char *vs = getenv("LAGFX_VTX_STRIDE");
            if (vs) { unsigned long sv = strtoul(vs, NULL, 0); if (sv >= off && sv <= 256u) stride = (uint32_t)sv; }
        }
        VkVertexInputRate rate_kind = VK_VERTEX_INPUT_RATE_VERTEX;
        const uint32_t sf = lagfx_pdesc_step_func_plus1(desc, j), sr = lagfx_pdesc_step_rate_plus1(desc, j) ? lagfx_pdesc_step_rate_plus1(desc, j) - 1u : 1u;
        bool step_ok;
        if (sf == 0u || sf == 2u) step_ok = sr == 1u;                                                       /* perVertex: one fetch per vertex; another rate has no Vulkan form */
        else if (sf == 3u) { rate_kind = VK_VERTEX_INPUT_RATE_INSTANCE; step_ok = sr == 1u || (sr >= 2u && sr <= desc->vtx_divisor_max); }   /* perInstance: divisor = rate (needs the extension for a rate above 1) */
        else step_ok = false;                                                                                /* constant, perPatch, perPatchControlPoint */
        if (!step_ok && ok) { ok = false; if (bad_attr) *bad_attr = 0u; if (why) *why = LAGFX_VIN_STEP_UNSUPPORTED; }
        vbind[j] = (VkVertexInputBindingDescription){
            .binding = j, .stride = stride, .inputRate = rate_kind,
        };
    }
    if (out_nbind) *out_nbind = nb;
    *out_n = nvi;
    return ok;
}
bool lagfx_pipeline_vertex_input_mb(const lagfx_pipeline_desc_t *desc, VkVertexInputBindingDescription vbind[LAGFX_VTX_MAX_BINDINGS], uint32_t *out_nbind,
                                    VkVertexInputAttributeDescription vattr[8], uint32_t *out_n, uint32_t *bad_attr, int *why) {
    return vin_build(desc, vbind, out_nbind, vattr, out_n, bad_attr, why, NULL);
}
bool lagfx_pipeline_vertex_input_ex(const lagfx_pipeline_desc_t *desc, VkVertexInputBindingDescription *vbind,
                                    VkVertexInputAttributeDescription vattr[8], uint32_t *out_n, uint32_t *bad_attr, int *why) {
    if (desc->vtx_nbind >= 2u) {   /* one binding cannot carry several streams: never fold them into binding 0 */
        if (why) *why = LAGFX_VIN_MULTI_BINDING;
        if (bad_attr) *bad_attr = 0u;
        if (out_n) *out_n = 0u;
        return false;
    }
    VkVertexInputBindingDescription b[LAGFX_VTX_MAX_BINDINGS]; uint32_t nbind = 0u;
    const bool ok = vin_build(desc, b, &nbind, vattr, out_n, bad_attr, why, NULL);
    *vbind = b[0];
    return ok;
}

bool lagfx_pipeline_render_desc_why(const lagfx_pipeline_desc_t *desc, lagfx_render_desc_t *out, lagfx_legacy_refuse_t *why) {
    lagfx_legacy_refuse_t w = LAGFX_LR_NONE;
    if (!desc || !out) return false;
    memset(out, 0, sizeof *out);
    const bool ds_named = desc->dyn_state && (desc->ds_depth_format != VK_FORMAT_UNDEFINED || desc->ds_stencil_format != VK_FORMAT_UNDEFINED);
    if (ds_named && desc->ds_depth_format != VK_FORMAT_UNDEFINED && desc->ds_stencil_format != VK_FORMAT_UNDEFINED && desc->ds_depth_format != desc->ds_stencil_format) {
        /* the builder names the depth and stencil formats separately (VkPipelineRenderingCreateInfo); a legacy pass has ONE depth/stencil attachment, so they must be the same image format */
        w = LAGFX_LR_DS_MIXED; goto refuse;
    }
    const VkSampleCountFlagBits smp = desc->raster_samples ? (VkSampleCountFlagBits)desc->raster_samples : VK_SAMPLE_COUNT_1_BIT;
    if (desc->no_color) {   /* depth-only: a legacy subpass with no colour attachment (the builder then sets the blend attachment count to 0 when render_pass is given) */
        if (!ds_named) { w = LAGFX_LR_NO_DS; goto refuse; }
        out->color_count = 0;
    } else {
        const uint32_t ncol = (desc->n_color >= 2u && desc->n_color <= 4u) ? desc->n_color : 1u;
        uint32_t defined = 0;
        for (uint32_t i = 0; i < ncol; i++) {
            VkFormat f = ncol > 1u ? (VkFormat)desc->color_formats[i]
                       : desc->color_format != VK_FORMAT_UNDEFINED ? desc->color_format : VK_FORMAT_B8G8R8A8_UNORM;   /* same default as the builder */
            if (f == VK_FORMAT_UNDEFINED) continue;   /* a gap: an unused slot of the pass, its position kept */
            out->color[i].format = f; out->color[i].samples = smp; out->color[i].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            defined++;
        }
        if (defined == 0u) { w = LAGFX_LR_NO_COLOR; goto refuse; }
        out->color_count = ncol;
    }
    if (ds_named) {
        out->has_depth_stencil = true;
        out->depth_stencil.format = desc->ds_depth_format != VK_FORMAT_UNDEFINED ? desc->ds_depth_format : desc->ds_stencil_format;
        out->depth_stencil.samples = smp; out->depth_stencil.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
    if (why) *why = LAGFX_LR_NONE;
    return true;
refuse:
    memset(out, 0, sizeof *out);
    if (why) *why = w;
    return false;
}

bool lagfx_pipeline_render_desc(const lagfx_pipeline_desc_t *desc, lagfx_render_desc_t *out) { return lagfx_pipeline_render_desc_why(desc, out, NULL); }

lagfx_status_t lagfx_pipeline_build(VkDevice device,
                                    const lagfx_pipeline_desc_t *desc,
                                    VkPipeline *out_pipeline) {
    if (!device || !desc || !desc->vertex_shader || (!desc->fragment_shader && !desc->diag_no_fragment)
        || !out_pipeline) {
        return LAGFX_ERR_INVALID_ARG;
    }
    if (desc->layout == VK_NULL_HANDLE) {
        /* Vulkan spec (VUID-VkGraphicsPipelineCreateInfo-layout-06602):
         * layout must be valid even when shaders declare zero descriptor
         * bindings. Callers should pass the device's empty_layout for
         * the substitute triangle pipeline. */
        return LAGFX_ERR_INVALID_ARG;
    }

    /* Vertex input. Empty by default (procedural/vertex_id shaders). When the
     * reflected vertex shader declares stage-in attributes, build a non-empty
     * state (binding 0, tightly-packed R32..A32_SFLOAT) so the shader's
     * positions come from the bound guest vertex buffer instead of unbound
     * (= 0 = degenerate = black). Gated by the caller setting n_vtx_inputs. */
    VkVertexInputBindingDescription   vbind[LAGFX_VTX_MAX_BINDINGS] = {{0}};
    uint32_t                          nbind_out = 0u, ndiv = 0u;
    VkVertexInputBindingDivisorDescriptionKHR divisor_desc[LAGFX_VTX_MAX_BINDINGS] = {{0}};
    VkPipelineVertexInputDivisorStateCreateInfoKHR divisor_ci = {0};
    VkVertexInputAttributeDescription vattr[8];
    uint32_t nvi_out = 0u, rw_locs[2] = { 0u, 0u };
    VkPipelineVertexInputStateCreateInfo vin = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    if (desc->n_vtx_inputs > 0u) {
        uint32_t bad_attr = 0u;
        int why = 0;
        const bool can_rw = desc->vertex_spv && desc->vertex_spv_bytes >= 20u && !(desc->vertex_spv_bytes & 3u);   /* the fallback rewrites the SPIR-V: the descriptor must carry it */
        if (!vin_build(desc, vbind, &nbind_out, vattr, &nvi_out, &bad_attr, &why, can_rw ? rw_locs : NULL)) {
            /* Hardening (P06): an attribute whose MTLVertexFormat is not in the table, or (serialized descriptor) a reflected input with no decoded attribute, is an
             * explicit error for THIS pipeline. Neither is re-interpreted (no guess at the Apple GPU's reading of the format or at a layout) and the other
             * attributes are not re-packed as float either. Callers already treat a non-OK status as "this PSO is unusable": the arm64 path caches the failure and
             * skips its draws, the x86 path skips the draw. One warning per failing build (the callers cache the result per pipeline). */
            if (!g_quiet) {
                if (why == LAGFX_VIN_UNKNOWN_SRC || why == LAGFX_VIN_NO_ATTR_AT_OFFSET) {   /* evidence for the pairing rule (nothing is guessed here): every reflected input and every decoded attribute */
                    char ib[512] = "", ab[512] = ""; size_t ni = 0, na = 0;
                    for (uint32_t q = 0; q < desc->n_vtx_inputs && q < 8u && ni + 64 < sizeof ib; q++)
                        ni += (size_t)snprintf(ib + ni, sizeof ib - ni, "[loc%u c%u src_known=%d unfed=%d buf=%d off=%u] ", (unsigned)desc->vtx_in_loc[q], (unsigned)desc->vtx_in_comp[q], (int)desc->vtx_in_src_known[q], (int)desc->vtx_in_src_unfed[q],
                                               desc->vtx_in_buf_known[q] ? (int)desc->vtx_in_buf[q] : -1, (unsigned)desc->vtx_in_src_off[q]);
                    for (uint32_t q = 0; q < desc->n_pso_attrs && q < 8u && na + 48 < sizeof ab; q++)
                        na += (size_t)snprintf(ab + na, sizeof ab - na, "[a%u fmt=%u off=%u buf=%d] ", q, (unsigned)desc->pso_attr_fmt[q], (unsigned)desc->pso_attr_off[q], desc->pso_attr_buf_known ? (int)desc->pso_attr_buf[q] : -1);
                    LAGFX_WARN("g7-vin-evidence: refused input %u; reflected inputs: %s| decoded attributes: %s| stride=%u", bad_attr, ib, ab, (unsigned)desc->vtx_stride);
                }
                if (why == LAGFX_VIN_NO_ATTR_AT_OFFSET || why == LAGFX_VIN_AMBIGUOUS_OFFSET || why == LAGFX_VIN_INCOMPATIBLE || why == LAGFX_VIN_UNKNOWN_SRC)
                    LAGFX_WARN("pipeline-build: vertex input location %u (reflected input %u of %u, %u components) source buffer %d offset %u: %s (the descriptor decoded %u attributes); pipeline not built",
                               (unsigned)desc->vtx_in_loc[bad_attr], bad_attr, (unsigned)desc->n_vtx_inputs, (unsigned)desc->vtx_in_comp[bad_attr],
                               desc->vtx_in_buf_known[bad_attr] ? (int)desc->vtx_in_buf[bad_attr] : -1, (unsigned)desc->vtx_in_src_off[bad_attr],
                               why == LAGFX_VIN_NO_ATTR_AT_OFFSET ? "no decoded attribute at that offset" : why == LAGFX_VIN_AMBIGUOUS_OFFSET ? "more than one decoded attribute at that offset"
                               : why == LAGFX_VIN_INCOMPATIBLE ? "the decoded attribute has fewer components than the shader loads" : "source offset unknown while other inputs have one",
                               (unsigned)desc->n_pso_attrs);
                else if (why == LAGFX_VIN_STEP_UNSUPPORTED) {
                    uint32_t bj = 0u;   /* the first stream whose step function / rate has no Vulkan form */
                    for (; bj + 1u < (desc->vtx_nbind >= 2u ? desc->vtx_nbind : 1u) && bj + 1u < LAGFX_VTX_MAX_BINDINGS; bj++) {
                        lagfx_pipeline_desc_t one = *desc; one.vtx_nbind = 0u; one.vtx_step_func_plus1 = (uint8_t)lagfx_pdesc_step_func_plus1(desc, bj), one.vtx_step_rate_plus1 = lagfx_pdesc_step_rate_plus1(desc, bj);
                        if (!lagfx_pdesc_step_supported(&one)) break;
                    }
                    LAGFX_WARN("pipeline-build: vertex layout of stream %u (of %u, Metal buffer slot %d): step function %d (MTLVertexStepFunction: 0 constant, 1 perVertex, 2 perInstance, 3 perPatch, 4 perPatchControlPoint) with step rate %u has no Vulkan form on this device (instance-rate divisor maximum %u: 0 = not enabled; perVertex needs rate 1); pipeline not built",
                               bj, desc->vtx_nbind >= 2u ? (unsigned)desc->vtx_nbind : 1u, desc->vtx_nbind >= 2u ? (int)desc->vtx_b_slot[bj] : -1,
                               (int)lagfx_pdesc_step_func_plus1(desc, bj) - 1 < 0 ? 1 : (int)lagfx_pdesc_step_func_plus1(desc, bj) - 1, (unsigned)(lagfx_pdesc_step_rate_plus1(desc, bj) ? lagfx_pdesc_step_rate_plus1(desc, bj) - 1u : 1u), (unsigned)desc->vtx_divisor_max);
                } else if (why == LAGFX_VIN_NO_BINDING)
                    LAGFX_WARN("pipeline-build: vertex input location %u (reflected input %u of %u): its decoded attribute names a Metal buffer slot that is not one of the %u vertex streams; pipeline not built",
                               (unsigned)desc->vtx_in_loc[bad_attr], bad_attr, (unsigned)desc->n_vtx_inputs, (unsigned)desc->vtx_nbind);
                else if (why == LAGFX_VIN_FMT_UNSUPPORTED)
                    LAGFX_WARN("pipeline-build: vertex attribute %u (Metal vertex format %u, class %u) maps to a VkFormat this device cannot fetch (no VERTEX_BUFFER_BIT, see the g7 vtxfmt line) and no shader-side conversion applies (%s); pipeline not built",
                               bad_attr, (unsigned)desc->pso_attr_fmt[bad_attr], (unsigned)desc->vtx_in_class[bad_attr], can_rw ? "not a UChar4 read by a float input" : "the descriptor carries no vertex SPIR-V");
                else if (bad_attr >= desc->n_pso_attrs)
                    LAGFX_WARN("pipeline-build: vertex input location %u (reflected input %u of %u) has no decoded attribute (the serialized descriptor decoded %u); pipeline not built",
                               (unsigned)desc->vtx_in_loc[bad_attr], bad_attr, (unsigned)desc->n_vtx_inputs, (unsigned)desc->n_pso_attrs);
                else
                    LAGFX_WARN("pipeline-build: vertex attribute %u has unsupported Metal vertex format %u; pipeline not built", bad_attr, (unsigned)desc->pso_attr_fmt[bad_attr]);
            }
            return LAGFX_ERR_PROTOCOL;
        }
        vin.vertexBindingDescriptionCount   = nbind_out;
        vin.pVertexBindingDescriptions      = vbind;
        for (uint32_t bj = 0; bj < nbind_out; bj++) {   /* step rate N of a perInstance stream = divisor N (vin_build checked the device maximum) */
            if (vbind[bj].inputRate == VK_VERTEX_INPUT_RATE_INSTANCE && lagfx_pdesc_step_rate_plus1(desc, bj) > 2u)
                divisor_desc[ndiv++] = (VkVertexInputBindingDivisorDescriptionKHR){ .binding = bj, .divisor = lagfx_pdesc_step_rate_plus1(desc, bj) - 1u };
        }
        if (ndiv) {
            divisor_ci = (VkPipelineVertexInputDivisorStateCreateInfoKHR){ .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_KHR, .vertexBindingDivisorCount = ndiv, .pVertexBindingDivisors = divisor_desc };
            vin.pNext = &divisor_ci;
        }
        vin.vertexAttributeDescriptionCount = nvi_out;
        vin.pVertexAttributeDescriptions    = vattr;
        if (getenv("LAGFX_DUMP_SPV")) {
            char ab[128]; size_t an = 0;
            for (uint32_t a = 0; a < nvi_out && an + 24 < sizeof(ab); a++)
                an += (size_t)snprintf(ab+an, sizeof(ab)-an, "loc%u:c%u@%u ",
                                       vattr[a].location, desc->vtx_in_comp[a], vattr[a].offset);
            LAGFX_LOG("VTXINPUT n=%u stride=%u bindings=%u attrs: %s", nvi_out, vbind[0].stride, nbind_out, ab);
        }
    }

    /* Input assembly */
    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = desc->topology_plus1 ? (VkPrimitiveTopology)(desc->topology_plus1 - 1u) : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    /* Metal: an INDEXED draw of a strip type (line strip, triangle strip) always restarts the strip at the largest index value (0xFFFF for 16 bit, 0xFFFFFFFF for 32 bit indices); Vulkan's
     * fixed restart value is the same, but it only applies with primitiveRestartEnable (off by default). Without it the restart index is fetched as vertex 65535 / 4294967295 and joins
     * the strips with stray triangles (vector glyph strokes). List topologies: restart is not allowed there without an extension and Metal has none; non-indexed draws are unaffected. */
    ia.primitiveRestartEnable = (ia.topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP || ia.topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP) ? VK_TRUE : VK_FALSE;

    /* Viewport with the Metal→Vulkan Y-FLIP (negative height, origin at
     * y=height). Metal clip space is Y-UP; Vulkan is Y-DOWN — without the flip
     * the guest's composite geometry renders vertically MIRRORED (proven live:
     * the cursor drew huge + UPSIDE-DOWN and UI rows collapsed into horizontal
     * bands, while our upright display test-boxes confirmed the display path
     * itself is correct). A negative-height viewport (Vulkan 1.1 / KHR_
     * maintenance1) is the canonical fix. Kill-switch: LAGFX_DISABLE_YFLIP. */
    bool yflip = (getenv("LAGFX_DISABLE_YFLIP") == NULL);
    VkViewport vp = {
        .x = 0.0f, .y = yflip ? 1080.0f : 0.0f,
        .width = 1920.0f, .height = yflip ? -1080.0f : 1080.0f,
        .minDepth = 0.0f, .maxDepth = 1.0f,
    };
    VkRect2D sc = { .offset = {0, 0}, .extent = { .width = 1920, .height = 1080 } };
    VkPipelineViewportStateCreateInfo vpst = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &vp,
        .scissorCount = 1, .pScissors = &sc,
    };

    /* Rasterization state — hardcoded to triangle test values */
    VkPipelineRasterizationStateCreateInfo rsst = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };

    /* Multisample state */
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = desc->raster_samples ? (VkSampleCountFlagBits)desc->raster_samples : VK_SAMPLE_COUNT_1_BIT,   /* must equal the attachments' sample count (vkCmdDraw valid usage) */
        .alphaToCoverageEnable = desc->alpha_to_coverage ? VK_TRUE : VK_FALSE,
        .sampleShadingEnable = desc->sample_shading ? VK_TRUE : VK_FALSE,
        .minSampleShading = desc->sample_shading ? (desc->min_sample_shading_permille ? (float)desc->min_sample_shading_permille / 1000.0f : 1.0f) : 0.0f,
    };

    /* Color blend attachment — PREMULTIPLIED src-over (CoreAnimation's
     * universal convention: MTLBlendFactorOne / OneMinusSourceAlpha). The
     * earlier non-premultiplied SRC_ALPHA factor multiplied the fragment's
     * already-premultiplied RGB by alpha AGAIN — for the material passes that
     * legitimately emit alpha≈0 with nonzero RGB (additive glow/blur terms),
     * that dropped the contribution entirely: the 2026-07-23 A/B
     * (LAGFX_DISABLE_M2_SRCOVER=1) showed per-pass RT 0xb go 0→18.8% nonblack
     * the moment blending stopped scaling RGB by alpha. Premultiplied
     * src-over keeps alpha-0 pixels preserving the target AND lets alpha-0
     * nonzero-RGB terms add, exactly as CA composites.
     * Kill-switch: LAGFX_DISABLE_M2_SRCOVER → no blending. */
    VkPipelineColorBlendAttachmentState blend_att = {
        .blendEnable         = LAGFX_POLICY("M2_SRCOVER") ? VK_TRUE : VK_FALSE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp        = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp        = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT
                        | VK_COLOR_COMPONENT_G_BIT
                        | VK_COLOR_COMPONENT_B_BIT
                        | VK_COLOR_COMPONENT_A_BIT,
    };
    if (desc->blend_set) {
        blend_att.blendEnable = desc->blend_enable ? VK_TRUE : VK_FALSE;
        blend_att.srcColorBlendFactor = (VkBlendFactor)desc->blend_src_rgb, blend_att.dstColorBlendFactor = (VkBlendFactor)desc->blend_dst_rgb;
        blend_att.colorBlendOp = (VkBlendOp)desc->blend_op_rgb;
        blend_att.srcAlphaBlendFactor = (VkBlendFactor)desc->blend_src_a, blend_att.dstAlphaBlendFactor = (VkBlendFactor)desc->blend_dst_a;
        blend_att.alphaBlendOp = (VkBlendOp)desc->blend_op_a;
        blend_att.colorWriteMask = (VkColorComponentFlags)desc->color_write_mask;
        if (!LAGFX_POLICY("M2_SRCOVER")) blend_att.blendEnable = VK_FALSE;   /* LAGFX_DISABLE_M2_SRCOVER stays a diagnostic switch for ALL blending, decoded state included */
    }
    VkPipelineColorBlendAttachmentState blend_multi[4];
    VkFormat color_fmts[4];
    const uint32_t ncol = (desc->n_color >= 2u && desc->n_color <= 4u) ? desc->n_color : 1u;
    uint32_t fs_out_mask = 0xffffffffu, unwritten_masked = 0; bool fs_out_known = false;
    if (ncol > 1u && !desc->independent_blend && desc->fragment_spv) atomic_fetch_add(&lagfx_pipeline_unwritten_skipped_no_indep_blend, 1u);   /* without independentBlend the per-attachment mask cannot differ: the fix is NOT applied there */
    if (ncol > 1u && desc->independent_blend && desc->fragment_spv && !(desc->fragment_spv_bytes & 3u)) {
        const char *ue = getenv("LAGFX_UNWRITTEN_OUTPUT_MASK");
        if (!(ue && ue[0] == '0' && !ue[1])) { fs_out_known = lagfx_spv_fragment_output_mask(desc->fragment_spv, desc->fragment_spv_bytes / 4u, desc->fragment_entry_point, &fs_out_mask); if (!fs_out_known) atomic_fetch_add(&lagfx_pipeline_unwritten_scan_gave_up, 1u); }
    }
    if (ncol > 1u) {
        for (uint32_t i = 0; i < ncol; i++) {
            blend_multi[i] = blend_att;
            color_fmts[i] = (VkFormat)desc->color_formats[i];
            if (!desc->independent_blend) continue;   /* without the feature every element must be identical (VUID 00605), unused slots included */
            if (color_fmts[i] == VK_FORMAT_UNDEFINED) { blend_multi[i].blendEnable = VK_FALSE; blend_multi[i].colorWriteMask = 0; continue; }
            blend_multi[i].colorWriteMask = desc->masks_valid ? (VkColorComponentFlags)desc->color_write_masks[i] : 0xfu;
            if (fs_out_known && !(fs_out_mask & (1u << i))) { blend_multi[i].blendEnable = VK_FALSE; blend_multi[i].colorWriteMask = 0; unwritten_masked |= 1u << i; continue; }   /* the shader never writes this attachment: Metal leaves it as it was (see lagfx_spv_fragment_output_mask) */
            if (i >= 1u && desc->blend_set && desc->slot_blend[i].set) {
                blend_multi[i].blendEnable = desc->slot_blend[i].enable && LAGFX_POLICY("M2_SRCOVER") ? VK_TRUE : VK_FALSE;
                blend_multi[i].srcColorBlendFactor = (VkBlendFactor)desc->slot_blend[i].src_rgb, blend_multi[i].dstColorBlendFactor = (VkBlendFactor)desc->slot_blend[i].dst_rgb;
                blend_multi[i].colorBlendOp = (VkBlendOp)desc->slot_blend[i].op_rgb;
                blend_multi[i].srcAlphaBlendFactor = (VkBlendFactor)desc->slot_blend[i].src_a, blend_multi[i].dstAlphaBlendFactor = (VkBlendFactor)desc->slot_blend[i].dst_a;
                blend_multi[i].alphaBlendOp = (VkBlendOp)desc->slot_blend[i].op_a;
            }
        }
    }
    if (unwritten_masked) {
        atomic_fetch_add(&lagfx_pipeline_unwritten_masked_pipes, 1u); atomic_fetch_add(&lagfx_pipeline_unwritten_masked_attachments, (uint64_t)__builtin_popcount(unwritten_masked));
        static _Atomic uint32_t logged; if (atomic_fetch_add(&logged, 1u) < 8u) LAGFX_WARN("pipeline: colour attachment mask 0x%x is never written by the fragment shader (declared outputs 0x%x): colorWriteMask set to 0 for it (Metal leaves it unmodified; Vulkan would write undefined values)", unwritten_masked, fs_out_mask);
    }
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .flags = desc->raster_order_access ? 0x1u /* VK_PIPELINE_COLOR_BLEND_STATE_CREATE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_BIT_EXT (= the ARM bit) */ : 0u,
        .attachmentCount = (desc->render_pass && desc->no_color) ? 0u : ncol,   /* a legacy depth-only subpass has NO colour attachment (the one unused slot is a dynamic-rendering device) */
        .pAttachments = ncol > 1u ? blend_multi : &blend_att,
    };

    /* Shader stages — entry-point names default to "main" but can be
     * overridden via desc. The Stage 65d Option 3 substitute triangle
     * SPVs use "triangle_vertex" / "triangle_fragment" because they're
     * produced by the AIR-to-SPIRV translator, not glslang. */
    VkShaderModule rw_vm = VK_NULL_HANDLE;   /* the rewritten vertex module of the USCALED fallback (destroyed right after the pipeline is created) */
    if (rw_locs[0] | rw_locs[1]) {
        uint32_t *rw = NULL; size_t rwn = 0; char ri[160];
        int rr = lagfx_spv_variant_float_inputs_as_int(desc->vertex_spv, desc->vertex_spv_bytes / 4u, rw_locs[0], rw_locs[1], &rw, &rwn, ri, sizeof ri);
        VkResult mr = VK_ERROR_UNKNOWN;
        if (rr > 0 && rw) {
            VkShaderModuleCreateInfo mci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = rwn * 4u, .pCode = rw };
            mr = vkCreateShaderModule(device, &mci, NULL, &rw_vm);
        }
        free(rw);
        if (mr != VK_SUCCESS) {
            atomic_fetch_add_explicit(&lagfx_vtxcap_uscaled_bailouts, 1u, memory_order_relaxed);
            if (!g_quiet) LAGFX_WARN("pipeline-build: this device cannot fetch the SCALED vertex format an integer attribute read by a float input needs, and the input cannot be converted in the shader (%s, vkCreateShaderModule=%d); pipeline not built, NOT converted", ri, (int)mr);
            return LAGFX_ERR_PROTOCOL;
        }
        atomic_fetch_add_explicit(&lagfx_vtxcap_uscaled_rewrites, 1u, memory_order_relaxed);
        atomic_fetch_add_explicit(&lagfx_vtxcap_uscaled_inputs, (uint64_t)rr, memory_order_relaxed);
        static _Atomic uint32_t logged; if (atomic_fetch_add(&logged, 1u) < 8u) LAGFX_LOG("vtxfmt: no SCALED fetch for an integer attribute read by a float input on this device: attribute kept as integer, vertex shader rewritten (unsigned locations 0x%x, signed 0x%x: %s)", rw_locs[0], rw_locs[1], ri);
    }
    const char *v_entry = desc->vertex_entry_point   ? desc->vertex_entry_point   : "main";
    const char *f_entry = desc->fragment_entry_point ? desc->fragment_entry_point : "main";
    VkPipelineShaderStageCreateInfo stages[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = rw_vm ? rw_vm : desc->vertex_shader,
            .pName = v_entry,
        },
        {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = desc->fragment_shader,
            .pName = f_entry,
        },
    };

    /* Dynamic rendering pNext chain (VK_KHR_dynamic_rendering) */
    const VkFormat color_fmt = desc->no_color ? VK_FORMAT_UNDEFINED
                               : desc->color_format != VK_FORMAT_UNDEFINED
                               ? desc->color_format
                               : VK_FORMAT_B8G8R8A8_UNORM;
    VkPipelineRenderingCreateInfo rendering_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = ncol,
        .pColorAttachmentFormats = ncol > 1u ? color_fmts : &color_fmt,
        .depthAttachmentFormat = desc->dyn_state ? desc->ds_depth_format : VK_FORMAT_UNDEFINED,
        .stencilAttachmentFormat = desc->dyn_state ? desc->ds_stencil_format : VK_FORMAT_UNDEFINED,
        .pNext = desc->diag_gpci_pnext,   /* DIAGNOSTIC hook of the -13 matrix; NULL in production */
    };

    /* Depth/stencil — NULL as in triangle test (no depth) */
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
    };

    /* DYNAMIC viewport + scissor: the same pipeline draws into targets of
     * DIFFERENT sizes (the 1920×1080 scanout AND 1280×1024 per-pass surfaces).
     * A pipeline-baked 1920×1080 viewport mis-scaled the 1280×1024 per-pass
     * draws (the "zoom"). The draw site sets the viewport per-draw to the ACTUAL
     * render-target dims (with the Y-flip). Static vp/sc above become ignored
     * placeholders. */
    VkDynamicState dyn_states[20] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
    };
    uint32_t n_dyn = 2;
    if (desc->blend_const_dyn) dyn_states[n_dyn++] = VK_DYNAMIC_STATE_BLEND_CONSTANTS;   /* constant-colour / alpha factors: the encoder's blend colour is set before each draw */
    if (desc->dyn_state) {   /* Metal keeps these on the encoder, not in the pipeline: the executor sets them before each draw */
        dyn_states[n_dyn++] = VK_DYNAMIC_STATE_CULL_MODE;
        dyn_states[n_dyn++] = VK_DYNAMIC_STATE_FRONT_FACE;
        dyn_states[n_dyn++] = VK_DYNAMIC_STATE_DEPTH_BIAS;
        rsst.depthBiasEnable = VK_TRUE;   /* zero constant / slope = no bias */
        if (desc->dyn_raster & 1u) dyn_states[n_dyn++] = VK_DYNAMIC_STATE_POLYGON_MODE_EXT;
        if (desc->dyn_raster & 2u) dyn_states[n_dyn++] = VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT;
        if (desc->ds_depth_format != VK_FORMAT_UNDEFINED || desc->ds_stencil_format != VK_FORMAT_UNDEFINED) {
            dyn_states[n_dyn++] = VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE;
            dyn_states[n_dyn++] = VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE;
            dyn_states[n_dyn++] = VK_DYNAMIC_STATE_DEPTH_COMPARE_OP;
            dyn_states[n_dyn++] = VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE;
            dyn_states[n_dyn++] = VK_DYNAMIC_STATE_STENCIL_OP;
            dyn_states[n_dyn++] = VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK;
            dyn_states[n_dyn++] = VK_DYNAMIC_STATE_STENCIL_WRITE_MASK;
            dyn_states[n_dyn++] = VK_DYNAMIC_STATE_STENCIL_REFERENCE;
        }
    }
    VkPipelineDynamicStateCreateInfo dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = n_dyn, .pDynamicStates = dyn_states,
    };

    /* Graphics pipeline create info */
    const uint64_t use_rp = desc->render_pass ? desc->render_pass : desc->diag_render_pass;
    if (desc->diag_no_fragment) rsst.rasterizerDiscardEnable = VK_TRUE;   /* DIAGNOSTIC (pipeline-reduce): vertex-only pipeline */
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .flags = desc->diag_create_flags,
        .pNext = use_rp ? NULL : &rendering_info,
        .stageCount = desc->diag_no_fragment ? 1u : 2u,   /* diag_no_fragment: DIAGNOSTIC, vertex-only pipeline */
        .pStages = stages,
        .pVertexInputState = &vin,
        .pInputAssemblyState = &ia,
        .pViewportState = &vpst,
        .pRasterizationState = &rsst,
        .pMultisampleState = &ms,
        .pDepthStencilState = &ds,
        .pColorBlendState = &cb,
        .pDynamicState = &dyn,
        .layout = desc->layout,
        .renderPass = use_rp ? (VkRenderPass)(uintptr_t)use_rp : VK_NULL_HANDLE,   /* legacy backend (render_pass) or the -13 matrix hook (diag_render_pass); VK_NULL_HANDLE = dynamic rendering */
        .subpass = desc->render_pass ? desc->subpass : desc->diag_render_pass ? desc->diag_subpass : 0,
    };

    spv_stats_once("vs", desc->vertex_spv, desc->vertex_spv_bytes); spv_stats_once("fs", desc->fragment_spv, desc->fragment_spv_bytes);
    VkPipeline pipe = VK_NULL_HANDLE;
    struct timespec t_vk0; clock_gettime(CLOCK_MONOTONIC, &t_vk0);
    VkResult vr = vkCreateGraphicsPipelines(device, lagfx_pcache_for(device), 1, &gpci,   /* VK_NULL_HANDLE unless LAGFX_PIPELINE_CACHE=<file> (pipeline_cache.h) */
                                            NULL, &pipe);
    {   /* the driver's own compile time, separate from everything else in the build (shader modules are made by the caller; the retry variants come later): a multi-second one names the SPIR-V by size and hash */
        struct timespec t_vk1; clock_gettime(CLOCK_MONOTONIC, &t_vk1);
        const long long ms = (long long)(t_vk1.tv_sec - t_vk0.tv_sec) * 1000ll + (t_vk1.tv_nsec - t_vk0.tv_nsec) / 1000000ll;
        g_last_vk_us = (int64_t)(t_vk1.tv_sec - t_vk0.tv_sec) * 1000000ll + (int64_t)(t_vk1.tv_nsec - t_vk0.tv_nsec) / 1000ll;
        if (vr == VK_SUCCESS) lagfx_pcache_note_build(device, (uint64_t)ms);   /* a long compile is on disk before anything can lose the device */
        if (ms >= 1000ll) {
            uint64_t hv = 1469598103934665603ull, hf = 1469598103934665603ull;
            if (desc->vertex_spv) for (size_t i = 0; i < desc->vertex_spv_bytes; i++) hv = (hv ^ ((const uint8_t *)desc->vertex_spv)[i]) * 1099511628211ull;
            if (desc->fragment_spv) for (size_t i = 0; i < desc->fragment_spv_bytes; i++) hf = (hf ^ ((const uint8_t *)desc->fragment_spv)[i]) * 1099511628211ull;
            LAGFX_WARN("g7-pipe-slow-vk: vkCreateGraphicsPipelines alone took %lld ms (VkResult %d) vs_spirv=%zu B hash=%016llx fs_spirv=%zu B hash=%016llx", ms, (int)vr,
                       desc->vertex_spv_bytes, (unsigned long long)hv, desc->fragment_spv_bytes, (unsigned long long)hf);
            if (lagfx_pipeline_bundle_dir()) {   /* same bundle format as a failure, for a pipeline that BUILT but took >= 1 s (result is the VkResult, 0): lets the repro runner build it on the other drivers and compare time / results. Constant text, so one bundle per distinct pipeline. */
                char local[6144]; char at[1300] = "";
                describe_state(local, sizeof local, &gpci, &rendering_info);
                size_t ln = strlen(local); snprintf(local + ln, sizeof local - ln, "slow-build: vkCreateGraphicsPipelines took >= 1000 ms on the capturing device (see the g7-pipe-slow-vk log line for the time)\n");
                if (lagfx_pipeline_bundle_write(desc, vr, local, at, sizeof at)) LAGFX_WARN("g7-pipe-slow-vk: slow-build bundle written to %s", at);
            }
        }
    }
    if (rw_vm) vkDestroyShaderModule(device, rw_vm, NULL);
    g_last_vr = (int32_t)vr;
    spv_feat_log(desc, vr, &gpci, &rendering_info);   /* g7-pipe-spvfeat: logging only, once per distinct (vs, fs, state, result) */
    {   /* g7-pipe-final: the state that was PASSED TO vkCreateGraphicsPipelines, read back from the Vulkan structs (after the independentBlend copy rule, the unwritten-output mask, the M2_SRCOVER switch, ROAA and the sample state), with the VkResult. Distinct from g7-pipe-desc-mid (the caller's descriptor right after blend_for_formats). Budget: the first 64 builds, up to 512 more "interesting" ones (several colour attachments, a non-default mask, ROAA, MSAA state, an unwritten-output mask, a failure) and every ref named in LAGFX_PIPE_LOG_REFS (comma list). */
        static _Atomic uint32_t n_any, n_int; static uint32_t want[64]; static uint32_t nwant; static _Atomic int want_init;
        if (!atomic_load(&want_init)) { /* parsed once; a racing second parse stores the same values */
            const char *e = getenv("LAGFX_PIPE_LOG_REFS"); uint32_t n = 0;
            while (e && *e && n < 64u) { char *end; unsigned long v = strtoul(e, &end, 10); if (end == e) break; want[n++] = (uint32_t)v; e = *end == ',' ? end + 1 : end; if (*end != ',') break; }
            nwant = n; atomic_store(&want_init, 1);
        }
        bool named = false; for (uint32_t i = 0; i < nwant; i++) if (desc->log_ref && want[i] == desc->log_ref) named = true;
        bool interesting = vr != VK_SUCCESS || ncol > 1u || desc->raster_order_access || ms.alphaToCoverageEnable || ms.sampleShadingEnable || ms.rasterizationSamples != VK_SAMPLE_COUNT_1_BIT || unwritten_masked;
        for (uint32_t i = 0; i < (cb.attachmentCount < 4u ? cb.attachmentCount : 4u); i++) if (cb.pAttachments[i].colorWriteMask != 0xfu) interesting = true;
        const bool take = named || (atomic_fetch_add(&n_any, 1u) < 64u) || (interesting && atomic_fetch_add(&n_int, 1u) < 512u);
        if (take) {
            char sl[640]; size_t o = 0; sl[0] = 0;
            for (uint32_t i = 0; i < (cb.attachmentCount < 4u ? cb.attachmentCount : 4u) && o + 120u < sizeof sl; i++) {
                const VkPipelineColorBlendAttachmentState *a = &cb.pAttachments[i];
                o += (size_t)snprintf(sl + o, sizeof sl - o, " a%u{fmt=%d en=%u rgb=%d/%d/%d a=%d/%d/%d wm=0x%x}", i, (int)(ncol > 1u ? color_fmts[i] : color_fmt), (unsigned)a->blendEnable,
                                      (int)a->srcColorBlendFactor, (int)a->dstColorBlendFactor, (int)a->colorBlendOp, (int)a->srcAlphaBlendFactor, (int)a->dstAlphaBlendFactor, (int)a->alphaBlendOp, (unsigned)a->colorWriteMask);
            }
            LAGFX_WARN("g7-pipe-final: pipe_ref=%u gen=%llu vk=%d%s n=%u indep=%u roaa=%u samples=%u a2c=%u sshade=%u topo=%d blend_const_dyn=%u fs_out=%s0x%x unwritten=0x%x m2srcover=%d vs=%08x fs=%08x extra=%016llx%s",
                       desc->log_ref, (unsigned long long)desc->log_gen, (int)vr, vr == VK_SUCCESS ? "" : "(FAILED)", (unsigned)cb.attachmentCount, (unsigned)desc->independent_blend, (unsigned)(cb.flags & 1u),
                       (unsigned)ms.rasterizationSamples, (unsigned)ms.alphaToCoverageEnable, (unsigned)ms.sampleShadingEnable, (int)ia.topology, (unsigned)desc->blend_const_dyn,
                       fs_out_known ? "" : "unknown/", fs_out_known ? fs_out_mask : 0u, unwritten_masked, (int)LAGFX_POLICY("M2_SRCOVER"), desc->air_vs_hash32, desc->air_fs_hash32, (unsigned long long)desc->ident_extra, sl);
        }
    }
    if (vr != VK_SUCCESS && g_quiet) return LAGFX_ERR_BACKEND;
    if (vr != VK_SUCCESS) {
        LAGFX_ERR("lagfx_pipeline_build: vkCreateGraphicsPipelines failed (%d)",
                  (int)vr);
        log_build_failure(device, desc, &vin, ia.topology, color_fmt, vr, use_rp != 0);
        if (lagfx_pipeline_bundle_dir()) {   /* option, default off: a self-contained bundle of this failure (src/vulkan/pipeline_bundle.h) */
            char local[6144];
            describe_state(local, sizeof local, &gpci, &rendering_info);
            lagfx_pipeline_bundle_write(desc, vr, local, NULL, 0);
        }
        lagfx_pipeline_matrix_on_failure(device, desc, vr);   /* option LAGFX_PIPELINE_MATRIX, default off: a no-op that returns at once */
        lagfx_pipeline_reduce_on_failure(device, desc, vr);   /* option LAGFX_PIPELINE_REDUCE, default off: a no-op that returns at once */
        g_last_vr = (int32_t)vr;   /* the matrix / reduce diagnostics build OTHER pipelines through this function (thread-local g_last_vr is overwritten, e.g. with VK_SUCCESS): restore THIS build's result, the fallback gate reads it */
        return LAGFX_ERR_BACKEND;
    }

    *out_pipeline = pipe;
    return LAGFX_OK;
}

#else  /* !LAGFX_HAVE_VULKAN */

/* Vulkan-disabled stub build: NULL out_pipeline + return error. */
lagfx_status_t lagfx_pipeline_build(VkDevice device,
                                    const lagfx_pipeline_desc_t *desc,
                                    VkPipeline *out_pipeline) {
    (void)device; (void)desc;
    if (out_pipeline) *out_pipeline = NULL;
    return LAGFX_ERR_NOT_FOUND;
}

#endif  /* LAGFX_HAVE_VULKAN */


/* ---- build with value-preserving fallback ---- */
int lagfx_pipeline_test_fail_original = 0;
_Atomic uint64_t lagfx_pipeline_fallback_tries;

/* ---- opt-in -13 retry ladder: counters + per-key result cache (pipeline_build.h) ---- */
lagfx_pipe_retry_stats_t lagfx_pipe_retry_stats;
int32_t (*lagfx_pipe_retry_test_rung_vr)(const char *rung_id, unsigned rung_index);
#define PR_CACHE_N 64u
static struct { uint64_t key; int8_t rung; bool used; } g_pr_cache[PR_CACHE_N];   /* rung >= 0: the first rung that built; -1: every rung failed */
static unsigned g_pr_next;
static pthread_mutex_t g_pr_mu = PTHREAD_MUTEX_INITIALIZER;
static int pr_cache_get(uint64_t key, int *rung) {
    int hit = 0;
    pthread_mutex_lock(&g_pr_mu);
    for (unsigned i = 0; i < PR_CACHE_N; i++) if (g_pr_cache[i].used && g_pr_cache[i].key == key) { *rung = g_pr_cache[i].rung; hit = 1; break; }
    pthread_mutex_unlock(&g_pr_mu);
    return hit;
}
static void pr_cache_put(uint64_t key, int rung) {   /* rung -2 = forget the key */
    pthread_mutex_lock(&g_pr_mu);
    unsigned slot = PR_CACHE_N;
    for (unsigned i = 0; i < PR_CACHE_N; i++) if (g_pr_cache[i].used && g_pr_cache[i].key == key) { slot = i; break; }
    if (rung == -2) { if (slot != PR_CACHE_N) g_pr_cache[slot].used = false; }
    else {
        if (slot == PR_CACHE_N) slot = g_pr_next++ % PR_CACHE_N;
        g_pr_cache[slot].key = key, g_pr_cache[slot].rung = (int8_t)rung, g_pr_cache[slot].used = true;
    }
    pthread_mutex_unlock(&g_pr_mu);
}
void lagfx_pipe_retry_reset(void) {
    pthread_mutex_lock(&g_pr_mu);
    memset(g_pr_cache, 0, sizeof g_pr_cache); g_pr_next = 0;
    pthread_mutex_unlock(&g_pr_mu);
    atomic_store(&lagfx_pipe_retry_stats.ladders, 0); atomic_store(&lagfx_pipe_retry_stats.rungs_tried, 0); atomic_store(&lagfx_pipe_retry_stats.rungs_na, 0);
    atomic_store(&lagfx_pipe_retry_stats.built, 0); atomic_store(&lagfx_pipe_retry_stats.exhausted, 0); atomic_store(&lagfx_pipe_retry_stats.cache_hits, 0);
    atomic_store(&lagfx_pipe_retry_stats.cache_skips, 0); atomic_store(&lagfx_pipe_retry_stats.stop_lost, 0); atomic_store(&lagfx_pipe_retry_stats.stop_other, 0);
    atomic_store(&lagfx_pipe_retry_stats.stop_bound, 0);
}

#ifdef LAGFX_HAVE_VULKAN   /* retries ATTEMPTED (a module rewrite applied and a rebuild made) */

/* One quiet rebuild of `desc` with other modules (and optionally without the rasterization-order flag). The modules live only for the call. */
bool lagfx_spv_fragment_output_mask(const uint32_t *spv, size_t words, const char *entry, uint32_t *mask) {
    *mask = 0xffffffffu;
    if (!spv || words < 6u || spv[0] != 0x07230203u) return false;
    if (!entry || !entry[0]) entry = "main";
    enum { MAXV = 128, MAXL = 512, MAXT = 1024 };
    uint32_t out_id[MAXV], out_ty[MAXV], nout = 0, loc_id[MAXL], loc_val[MAXL], nloc = 0, bi_id[MAXV], nbi = 0, scal[MAXT], nscal = 0, vec[MAXT], nvec = 0, iface[MAXV * 2], niface = 0;
    bool entry_found = false;
    for (size_t i = 5; i < words;) {
        uint32_t op = spv[i] & 0xffffu, wc = spv[i] >> 16;
        if (!wc || i + wc > words) return false;
        if (op == 15u && wc >= 4u && spv[i + 1] == 4u) {   /* OpEntryPoint Fragment <id> "name" interface... : only the selected entry's interface counts */
            const char *nm = (const char *)&spv[i + 3]; size_t maxn = (size_t)(wc - 3u) * 4u, nl = strnlen(nm, maxn);
            if (nl < maxn && !strcmp(nm, entry) && !entry_found) {
                entry_found = true; size_t k = i + 3u + (nl / 4u + 1u);
                for (; k < i + wc; k++) { if (niface >= MAXV * 2u) return false; iface[niface++] = spv[k]; }
            }
        } else if ((op == 21u || op == 22u) && wc >= 2u) { if (nscal >= MAXT) return false; scal[nscal++] = spv[i + 1]; }
        else if (op == 23u && wc >= 4u) { bool ok = false; for (uint32_t q = 0; q < nscal; q++) ok |= scal[q] == spv[i + 2]; if (ok) { if (nvec >= MAXT) return false; vec[nvec++] = spv[i + 1]; } }
        else if (op == 71u && wc >= 4u) {   /* OpDecorate */
            if (spv[i + 2] == 30u) { if (nloc >= MAXL) return false; loc_id[nloc] = spv[i + 1], loc_val[nloc++] = spv[i + 3]; }   /* Location */
            else if (spv[i + 2] == 11u) { if (nbi >= MAXV) return false; bi_id[nbi++] = spv[i + 1]; }                          /* BuiltIn */
            else if (spv[i + 2] == 31u) return false;                                                                           /* Component: partial-location outputs are not analysed */
        } else if (op == 59u && wc >= 4u && spv[i + 3] == 3u) { if (nout >= MAXV) return false; out_ty[nout] = spv[i + 1], out_id[nout++] = spv[i + 2]; }   /* OpVariable ... Output */
        i += wc;
    }
    if (!entry_found) return false;
    uint32_t m = 0;
    for (uint32_t k = 0; k < nout; k++) {
        bool in_iface = false; for (uint32_t q = 0; q < niface; q++) in_iface |= iface[q] == out_id[k];
        if (!in_iface) continue;   /* declared (SPIR-V >= 1.4 lists every global) but not part of this entry's interface */
        bool builtin = false; for (uint32_t q = 0; q < nbi; q++) builtin |= bi_id[q] == out_id[k];
        if (builtin) continue;   /* FragDepth / SampleMask */
        int32_t loc = -1; for (uint32_t q = 0; q < nloc; q++) if (loc_id[q] == out_id[k]) loc = (int32_t)loc_val[q];
        if (loc < 0 || loc > 31) return false;
        /* the variable's type is OpTypePointer(Output, T): T must be a scalar or vector, else give up (arrays / structs / matrices occupy several locations) */
        uint32_t pt = out_ty[k]; bool ok = false;
        for (size_t i = 5; i < words && !ok;) { uint32_t op = spv[i] & 0xffffu, wc = spv[i] >> 16; if (!wc) break;
            if (op == 32u && wc >= 4u && spv[i + 1] == pt) { uint32_t t = spv[i + 3]; for (uint32_t q = 0; q < nscal; q++) ok |= scal[q] == t; for (uint32_t q = 0; q < nvec; q++) ok |= vec[q] == t; }
            i += wc; }
        if (!ok) return false;
        m |= 1u << loc;
    }
    *mask = m; return true;
}
_Atomic uint64_t lagfx_pipeline_unwritten_masked_pipes, lagfx_pipeline_unwritten_masked_attachments, lagfx_pipeline_unwritten_skipped_no_indep_blend, lagfx_pipeline_unwritten_scan_gave_up;
int32_t (*lagfx_pipeline_test_module_vr)(const uint32_t *vs, size_t vs_words, const uint32_t *fs, size_t fs_words);
static lagfx_status_t build_with_modules(VkDevice device, const lagfx_pipeline_desc_t *desc, const uint32_t *vs, size_t vsn, const uint32_t *fs, size_t fsn, bool drop_roaa, VkPipeline *out) {
    if (lagfx_pipeline_test_module_vr) { int32_t tv = lagfx_pipeline_test_module_vr(vs, vsn / 4u, fs, fsn / 4u); if (tv) { g_last_vr = tv; return LAGFX_ERR_BACKEND; } }
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    lagfx_status_t st = LAGFX_ERR_BACKEND;
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vsn, .pCode = vs };
    VkResult r = vkCreateShaderModule(device, &ci, NULL, &vm);
    if (r == VK_SUCCESS) { ci.codeSize = fsn, ci.pCode = fs; r = vkCreateShaderModule(device, &ci, NULL, &fm); }
    if (r == VK_SUCCESS) {
        lagfx_pipeline_desc_t d = *desc;
        d.vertex_shader = vm, d.fragment_shader = fm, d.vertex_spv = vs, d.vertex_spv_bytes = vsn, d.fragment_spv = fs, d.fragment_spv_bytes = fsn;
        if (drop_roaa) d.raster_order_access = 0;
        lagfx_pipeline_bundle_suppress(1);
        lagfx_pipeline_build_quiet(1);
        st = lagfx_pipeline_build(device, &d, out);
        lagfx_pipeline_build_quiet(0);
        lagfx_pipeline_bundle_suppress(0);
    }
    if (vm) vkDestroyShaderModule(device, vm, NULL);
    if (fm) vkDestroyShaderModule(device, fm, NULL);
    return st;
}

/* ---- opt-in -13 retry ladder (see pipeline_build.h) ---- */
enum { PR_NSTEP = 7, PR_NEXACT = 4 };
static const char *const k_pr_id[PR_NSTEP] = { "S1-sink", "S2-dce", "S3-idx32", "S4-spv13", "A1-undef0", "A2-nanmax", "A3-fetch0" };

static bool pr_enabled(void) { const char *e = getenv("LAGFX_PIPE_RETRY"); return e && e[0] == '1' && !e[1]; }
static long pr_env_long(const char *name, long def, long lo, long hi) {
    const char *e = getenv(name); if (!e || !e[0]) return def;
    char *end = NULL; long v = strtol(e, &end, 10);
    if (end == e) return def;
    return v < lo ? lo : v > hi ? hi : v;
}
static uint64_t pr_key(const lagfx_pipeline_desc_t *d) {
    uint64_t h = lagfx_pipeline_spv_hash(d->vertex_spv, d->vertex_spv_bytes), f = lagfx_pipeline_spv_hash(d->fragment_spv, d->fragment_spv_bytes);
    uint64_t st[12] = { d->color_format, d->n_color, d->color_formats[0], d->color_formats[1], d->color_formats[2], d->color_formats[3], d->ds_depth_format, d->ds_stencil_format,
                        d->raster_order_access, d->topology_plus1, (uint64_t)d->no_color | ((uint64_t)d->dyn_state << 8) | ((uint64_t)d->independent_blend << 16) | ((uint64_t)d->dyn_raster << 24),
                        lagfx_pdesc_vtxmask(d) ^ ((uint64_t)(d->vtx_fmt_valid != 0u) << 63) };   /* the per-device vertex format mask selects the vertex module variant (USCALED fallback) */
    uint64_t k = h * 1099511628211ull ^ f;
    /* Everything else that selects the VkPipeline: blend factors / ops / write masks (slot_blend too), rasterization samples, alpha-to-coverage, sample shading, blend-constant dynamics, the vertex
     * layout (attributes, stride, input classes), entry points, the descriptor binding table (ident_extra), legacy-pass vs dynamic rendering. lagfx_pipeline_desc_hash is the same value-based identity the
     * learned quarantine uses (no pointer, no handle). Without it a pipeline whose ORIGINAL modules build was sent to the rung another pipeline of the same shaders / formats needed (possibly an APPROXIMATE
     * one), and the retry cache stored one answer for pipelines that differ in blend, mask, sample count or vertex layout. */
    return lagfx_pipeline_spv_hash(st, sizeof st) ^ (k * 0x9e3779b97f4a7c15ull) ^ (lagfx_pipeline_desc_hash(d) * 0xc2b2ae3d27d4eb4full);
}
static uint64_t pr_pair_hash(const uint32_t *vs, size_t vn, const uint32_t *fs, size_t fn, bool roaa_drop) {
    return lagfx_pipeline_spv_hash(vs, vn * 4u) * 31u ^ lagfx_pipeline_spv_hash(fs, fn * 4u) ^ (roaa_drop ? 0x5bd1e995u : 0);
}

typedef struct { const uint32_t *vs, *fs; size_t vn, fn; uint32_t *ovs, *ofs; bool roaa_drop; } pr_mods_t;   /* current modules; ovs / ofs = the owned buffers (NULL while still the caller's) */
typedef int (*pr_rewrite_fn)(const uint32_t *, size_t, uint32_t **, size_t *, char *, size_t);

static void pr_apply(pr_mods_t *m, pr_rewrite_fn fn, bool on_vs, bool on_fs) {
    for (int stage = 0; stage < 2; stage++) {
        if (stage == 0 ? !on_vs : !on_fs) continue;
        const uint32_t *in = stage == 0 ? m->vs : m->fs; size_t n = stage == 0 ? m->vn : m->fn;
        uint32_t *o = NULL; size_t on = 0;
        if (fn(in, n, &o, &on, NULL, 0) > 0 && o) {
            if (stage == 0) { free(m->ovs); m->ovs = o; m->vs = o; m->vn = on; } else { free(m->ofs); m->ofs = o; m->fs = o; m->fn = on; }
        } else free(o);
    }
}
/* applies step `step` on top of m (cumulative). false = the step does not apply at all (A3 without a framebuffer-fetch read). */
static bool pr_step(pr_mods_t *m, unsigned step) {
    switch (step) {
    case 0: pr_apply(m, lagfx_spv_variant_sink_input_loads, false, true); return true;
    case 1: pr_apply(m, lagfx_spv_variant_dce_globals, true, true); pr_apply(m, lagfx_spv_variant_drop_dead_undef, false, true); pr_apply(m, lagfx_spv_variant_drop_unused_inputs, false, true); return true;
    case 2: pr_apply(m, lagfx_spv_variant_index32, false, true); return true;
    case 3: pr_apply(m, lagfx_spv_variant_downgrade13, true, true); return true;
    case 4: pr_apply(m, lagfx_spv_variant_undef_composites, false, true); return true;
    case 5: pr_apply(m, lagfx_spv_variant_nanmax, false, true); return true;
    case 6: {
        uint32_t *xo = NULL; size_t xn = 0; uint32_t nr32 = 0;
        int x = lagfx_cause_fetch(m->fs, m->fn, LAGFX_CAUSE_FETCH_ZERO_DROP, 0, &xo, &xn, &nr32, NULL, 0);
        if (x == 1 && xo) { free(m->ofs); m->ofs = xo; m->fs = xo; m->fn = xn; m->roaa_drop = true; return true; }
        free(xo); return false;
    }
    }
    return false;
}
static void pr_free(pr_mods_t *m) { free(m->ovs); free(m->ofs); m->ovs = m->ofs = NULL; }

/* One rung's driver call (or the injected result). Leaves g_last_vr = this rung's VkResult. */
static lagfx_status_t pr_build(VkDevice device, const lagfx_pipeline_desc_t *desc, const pr_mods_t *m, const char *id, unsigned idx, VkPipeline *out, int32_t *vr_out) {
    lagfx_status_t st;
    int32_t inj = lagfx_pipe_retry_test_rung_vr ? lagfx_pipe_retry_test_rung_vr(id, idx) : 0;
    if (inj) { g_last_vr = inj; st = LAGFX_ERR_BACKEND; }
    else st = build_with_modules(device, desc, m->vs, m->vn * 4u, m->fs, m->fn * 4u, m->roaa_drop, out);
    *vr_out = g_last_vr;
    return st;
}

static long long pr_now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000ll + t.tv_nsec / 1000000ll; }

/* Walks the ladder (only >= 0: replays the cumulative steps and builds just that rung, the cached winner). b* = module pair after the unused-capability strip (what variant 1 already tried). */
static lagfx_status_t pr_ladder(VkDevice device, const lagfx_pipeline_desc_t *desc, const uint32_t *bvs, size_t bvn, const uint32_t *bfs, size_t bfn, uint64_t key, int only, VkPipeline *out) {
    lagfx_pipe_retry_stats_t *S = &lagfx_pipe_retry_stats;
    const char *ap = getenv("LAGFX_PIPE_RETRY_APPROX");
    const unsigned nsteps = (ap && ap[0] == '1') || only >= (int)PR_NEXACT ? PR_NSTEP : PR_NEXACT;
    const long maxr = pr_env_long("LAGFX_PIPE_RETRY_MAX", 8, 1, 16), budget = pr_env_long("LAGFX_PIPE_RETRY_BUDGET_MS", 60000, 1, 600000);
    const long long t0 = pr_now_ms();
    pr_mods_t m = { .vs = bvs, .fs = bfs, .vn = bvn, .fn = bfn };
    uint64_t prev = pr_pair_hash(m.vs, m.vn, m.fs, m.fn, false);
    long tried = 0; int32_t vr = VK_ERROR_UNKNOWN;
    lagfx_status_t st = LAGFX_ERR_BACKEND;
    bool ended_by_error = false;
    if (only < 0) atomic_fetch_add(&S->ladders, 1u);
    for (unsigned step = 0; step < nsteps; step++) {
        const bool applicable = pr_step(&m, step);
        if (only >= 0 && (int)step != only) continue;
        const uint64_t h = pr_pair_hash(m.vs, m.vn, m.fs, m.fn, m.roaa_drop);
        if (!applicable || (only < 0 && h == prev)) {   /* the rewrite changed nothing: the driver would see the module it already refused */
            atomic_fetch_add(&S->rungs_na, 1u);
            LAGFX_WARN("g7-pipe-retry: rung=%s skipped (no change to the module) key=%016llx", k_pr_id[step], (unsigned long long)key);
            continue;
        }
        prev = h;
        if (tried >= maxr || pr_now_ms() - t0 >= budget) {
            atomic_fetch_add(&S->stop_bound, 1u);
            LAGFX_WARN("g7-pipe-retry: stop before rung=%s: bound reached (rungs=%ld/%ld, %lld/%ld ms) key=%016llx", k_pr_id[step], tried, maxr, pr_now_ms() - t0, budget, (unsigned long long)key);
            ended_by_error = true;
            break;
        }
        tried++; atomic_fetch_add(&S->rungs_tried, 1u); atomic_fetch_add(&lagfx_pipeline_fallback_tries, 1u);
        const long long r0 = pr_now_ms();
        st = pr_build(device, desc, &m, k_pr_id[step], step, out, &vr);
        LAGFX_WARN("g7-pipe-retry: rung=%s %s vr=%d ms=%lld key=%016llx fs=%zu B%s", k_pr_id[step], step < PR_NEXACT ? "exact" : "APPROX", (int)vr, pr_now_ms() - r0, (unsigned long long)key, m.fn * 4u, st == LAGFX_OK ? " BUILT" : "");
        if (st == LAGFX_OK) {
            pr_cache_put(key, (int)step);
            atomic_fetch_add(&S->built, 1u);
            if (step >= PR_NEXACT) LAGFX_WARN("g7-pipe-retry: BUILT by the APPROXIMATE rung %s: the pipeline is not guaranteed to compute what the original shader does", k_pr_id[step]);
            pr_free(&m);
            return LAGFX_OK;
        }
        if (vr == VK_ERROR_DEVICE_LOST) { atomic_fetch_add(&S->stop_lost, 1u); LAGFX_ERR("g7-pipe-retry: VK_ERROR_DEVICE_LOST at rung=%s: ladder stopped, the caller's device-lost latch applies", k_pr_id[step]); ended_by_error = true; break; }
        if (vr != VK_ERROR_UNKNOWN) { atomic_fetch_add(&S->stop_other, 1u); LAGFX_WARN("g7-pipe-retry: rung=%s ended with VkResult %d (not -13): ladder stopped", k_pr_id[step], (int)vr); ended_by_error = true; break; }
        if (only >= 0) break;
    }
    pr_free(&m);
    if (only < 0 && !ended_by_error) { atomic_fetch_add(&S->exhausted, 1u); pr_cache_put(key, -1); LAGFX_WARN("g7-pipe-retry: ladder exhausted without a build (rungs=%ld) key=%016llx", tried, (unsigned long long)key); g_last_vr = VK_ERROR_UNKNOWN; }
    return st;
}

lagfx_status_t lagfx_pipeline_build_fallback(VkDevice device, const lagfx_pipeline_desc_t *desc, VkPipeline *out, uint32_t *variant) {
    if (variant) *variant = 0;
    lagfx_status_t st;
    const bool pr_on = pr_enabled() && desc && desc->vertex_spv && desc->vertex_spv_bytes && desc->fragment_spv && desc->fragment_spv_bytes && !(desc->vertex_spv_bytes & 3u) && !(desc->fragment_spv_bytes & 3u);
    uint64_t pr_k = 0;
    if (pr_on) {   /* a key whose ladder already built goes straight to that rung (the failing original is not compiled again); an exhausted key is not walked again (below) */
        int rg = 0; pr_k = pr_key(desc);
        if (pr_cache_get(pr_k, &rg) && rg >= 0) {
            uint32_t *vo0 = NULL, *fo0 = NULL; size_t von0 = 0, fon0 = 0;
            int a0 = lagfx_spv_variant_strip_caps(desc->vertex_spv, desc->vertex_spv_bytes / 4u, &vo0, &von0, NULL, 0);
            int b0 = lagfx_spv_variant_strip_caps(desc->fragment_spv, desc->fragment_spv_bytes / 4u, &fo0, &fon0, NULL, 0);
            lagfx_status_t cs = pr_ladder(device, desc, a0 > 0 ? vo0 : desc->vertex_spv, a0 > 0 ? von0 : desc->vertex_spv_bytes / 4u, b0 > 0 ? fo0 : desc->fragment_spv,
                                          b0 > 0 ? fon0 : desc->fragment_spv_bytes / 4u, pr_k, rg, out);
            free(vo0); free(fo0);
            if (cs == LAGFX_OK) { atomic_fetch_add(&lagfx_pipe_retry_stats.cache_hits, 1u); if (variant) *variant = 3; LAGFX_WARN("g7-pipe-retry: cached rung=%s built directly key=%016llx", k_pr_id[rg], (unsigned long long)pr_k); return LAGFX_OK; }
            if (g_last_vr == VK_ERROR_DEVICE_LOST) return cs;   /* never mask a device loss */
            pr_cache_put(pr_k, -2);   /* the cached rung no longer builds: forget it and take the normal path (the ladder may walk once more) */
        }
    }
    g_last_vr = VK_SUCCESS;   /* stays VK_SUCCESS when the build failed before vkCreateGraphicsPipelines (bad vertex input / protocol): nothing a module rewrite can fix */
    if (lagfx_pipeline_test_fail_original) { st = LAGFX_ERR_BACKEND; g_last_vr = VK_ERROR_UNKNOWN; }
    else st = lagfx_pipeline_build(device, desc, out);
    if (st == LAGFX_OK) return st;
    const int32_t orig_vr = g_last_vr;
    {   /* retry only for the results a module rewrite can plausibly change: a compile / feature-style refusal. Device loss, out of memory, a failure before Vulkan, a stale cache: never. */
        const int32_t vr = g_last_vr;
        if (vr != VK_ERROR_UNKNOWN && vr != VK_ERROR_FEATURE_NOT_PRESENT && vr != VK_ERROR_INITIALIZATION_FAILED && vr != -1000012000 /* VK_ERROR_INVALID_SHADER_NV */) return st;
    }
    if (!desc || !desc->vertex_spv || !desc->vertex_spv_bytes || !desc->fragment_spv || !desc->fragment_spv_bytes) return st;
    /* variant 1: unused capability declarations removed from both stages */
    uint32_t *vo = NULL, *fo = NULL; size_t von = 0, fon = 0; char vi[200] = "", fi[200] = "";
    int a = lagfx_spv_variant_strip_caps(desc->vertex_spv, desc->vertex_spv_bytes / 4u, &vo, &von, vi, sizeof vi);
    int b = lagfx_spv_variant_strip_caps(desc->fragment_spv, desc->fragment_spv_bytes / 4u, &fo, &fon, fi, sizeof fi);
    /* variant 2 (OPT-IN, default OFF: LAGFX_PIPE_FALLBACK_SINK_INPUT=1): the fragment module's Input loads moved to their use block, on top of variant 1. Value-preserving; whether it helps Adreno is NOT
     * established (needs a device). */
    const char *sink_env = getenv("LAGFX_PIPE_FALLBACK_SINK_INPUT");
    uint32_t *so = NULL; size_t son = 0; char si[100] = "";
    int c = 0;
    if (sink_env && sink_env[0] == '1') c = lagfx_spv_variant_sink_input_loads(b > 0 ? fo : desc->fragment_spv, b > 0 ? fon : desc->fragment_spv_bytes / 4u, &so, &son, si, sizeof si);
    const uint32_t *vs = a > 0 ? vo : desc->vertex_spv, *fs = c > 0 ? so : (b > 0 ? fo : desc->fragment_spv);
    size_t vsn = a > 0 ? von * 4u : desc->vertex_spv_bytes, fsn = c > 0 ? son * 4u : (b > 0 ? fon * 4u : desc->fragment_spv_bytes);
    if (a > 0 || b > 0 || c > 0) {
        atomic_fetch_add(&lagfx_pipeline_fallback_tries, 1u);
        if (build_with_modules(device, desc, vs, vsn, fs, fsn, false, out) == LAGFX_OK) {
            if (variant) *variant = 1;
            LAGFX_WARN("pipeline-fallback: the original failed; BUILT with unused capability declarations removed (vs: %s | fs: %s) / input loads sunk: %s", vi[0] ? vi : "unchanged", fi[0] ? fi : "unchanged", c > 0 ? si : "no");
            st = LAGFX_OK;
        }
    }
    /* variant 4 (default ON, opt out LAGFX_PIPE_FALLBACK_UNUSED_IN=0): Location Input variables the module never reads are removed (also from the entry-point interface), on top of variant 1. VALUE-PRESERVING:
     * the pipeline's vertex-input state keeps declaring the attributes (an attribute the shader does not consume is legal). Device evidence (Adreno 730, system driver, run 20261205-000917-246): the small
     * vertex module vs=bff42686ad34ddb5 (AIR 636d180b, 4 attributes, 2 unread) fails -13 as is, BUILDS with the 2 unread inputs (6 instructions) removed (matrix row M22). Only the failing path pays for it. */
    if (st != LAGFX_OK) {
        const char *ui_env = getenv("LAGFX_PIPE_FALLBACK_UNUSED_IN");
        if (!(ui_env && ui_env[0] == '0' && !ui_env[1])) {
            const uint32_t *vb = a > 0 ? vo : desc->vertex_spv, *fb = b > 0 ? fo : desc->fragment_spv;
            const size_t vbn = a > 0 ? von : desc->vertex_spv_bytes / 4u, fbn = b > 0 ? fon : desc->fragment_spv_bytes / 4u;
            uint32_t *uvo = NULL, *ufo = NULL; size_t uvn = 0, ufn = 0; char uvi[140] = "", ufi[140] = "";
            int uv = lagfx_spv_variant_drop_unused_inputs(vb, vbn, &uvo, &uvn, uvi, sizeof uvi);
            int uf = lagfx_spv_variant_drop_unused_inputs(fb, fbn, &ufo, &ufn, ufi, sizeof ufi);
            if (uv > 0 || uf > 0) {
                atomic_fetch_add(&lagfx_pipeline_fallback_tries, 1u);
                if (build_with_modules(device, desc, uv > 0 ? uvo : vb, (uv > 0 ? uvn : vbn) * 4u, uf > 0 ? ufo : fb, (uf > 0 ? ufn : fbn) * 4u, false, out) == LAGFX_OK) {
                    if (variant) *variant = 4;
                    LAGFX_WARN("pipeline-fallback: the original failed; BUILT with unread Location inputs removed (vs: %s | fs: %s)", uv > 0 ? uvi : "unchanged", uf > 0 ? ufi : "unchanged");
                    st = LAGFX_OK;
                } else LAGFX_WARN("pipeline-fallback: unread-input variant also failed to build (vs: %s | fs: %s)", uv > 0 ? uvi : "unchanged", uf > 0 ? ufi : "unchanged");
            }
            free(uvo); free(ufo);
        }
    }
    /* variant 2 (OPT-IN, default OFF: LAGFX_PIPE_FALLBACK_FETCH_STRIP=1; the Henge run option "fetch strip" sets it per run): the fragment module's framebuffer-fetch removed - every SubpassData OpImageRead
     * becomes the constant (0,0,0,0), the input-attachment variables / decorations / capability leave the module, the rasterization-order flag is not set. The pipeline LAYOUT is the caller's
     * (unchanged: it still lists the INPUT_ATTACHMENT bindings, which the shader no longer uses), so the draw-time descriptor sets stay compatible. THIS CHANGES WHAT THE SHADER COMPUTES:
     * it is equal to the original only where the attachment holds 0 at every read (a cleared transparent-black target); for any other content a blend-in-shader result loses its destination term.
     * Only tried when everything above failed; it is the "reduced variant" of the Adreno 840 stock uber -13 (task #10 / #11); whether the driver builds it is NOT known (needs the device). */
    if (st != LAGFX_OK) {
        const char *fs_env = getenv("LAGFX_PIPE_FALLBACK_FETCH_STRIP");
        if (fs_env && fs_env[0] == '1') {
            uint32_t *xo = NULL; size_t xon = 0; char xi[160] = "";
            uint32_t nr32 = 0;
            const uint32_t *fbase = b > 0 ? fo : desc->fragment_spv; const size_t fbase_n = b > 0 ? fon : desc->fragment_spv_bytes / 4u;
            int x = lagfx_cause_fetch(fbase, fbase_n, LAGFX_CAUSE_FETCH_ZERO_DROP, 0, &xo, &xon, &nr32, xi, sizeof xi);
            if (x == 1 && xo) {
                atomic_fetch_add(&lagfx_pipeline_fallback_tries, 1u);
                if (build_with_modules(device, desc, a > 0 ? vo : desc->vertex_spv, a > 0 ? von * 4u : desc->vertex_spv_bytes, xo, xon * 4u, true, out) == LAGFX_OK) {
                    if (variant) *variant = 2;
                    LAGFX_WARN("pipeline-fallback: the original failed; BUILT as the REDUCED variant fetch-strip: %u framebuffer-fetch read(s) replaced by 0, rasterization-order flag off, input attachments removed from the fragment module (%s). NOT equivalent to the original unless the attachment is 0 at every read", nr32, xi);
                    st = LAGFX_OK;
                } else LAGFX_WARN("pipeline-fallback: fetch-strip variant (%u read(s) -> 0) also failed to build", nr32);
            } else LAGFX_WARN("pipeline-fallback: fetch-strip requested but not applicable (%s)", xi[0] ? xi : "no SubpassData read");
            free(xo);
        }
    }
    /* variant 5 (default ON, opt out LAGFX_PIPE_FALLBACK_SSA=0): the LARGE fragment module with its promotable Function variables turned into SSA values (spv_ssa, LSSA_DCE | LSSA_MAXPHI(8)), on top of
     * variants 1 and 4. MEANING-PRESERVING (not an approximation). Only tried after every variant above failed with -13 and only for a fragment module of >= 64 KiB: the unrecovered Adreno 730 case
     * (A2Xghfc, 286 KB, 353 Function variables, 2211 loads / 1478 stores, no OpPhi) is the target; whether the driver builds it is NOT established (needs the device). Small modules never get here
     * changed: the first-try path and variants 1/4 are untouched. */
    if (st != LAGFX_OK && orig_vr == VK_ERROR_UNKNOWN && g_last_vr != VK_ERROR_DEVICE_LOST) {
        const char *ss_env = getenv("LAGFX_PIPE_FALLBACK_SSA");
        if (!(ss_env && ss_env[0] == '0' && !ss_env[1])) {
            const uint32_t *fb = b > 0 ? fo : desc->fragment_spv; const size_t fbn = b > 0 ? fon : desc->fragment_spv_bytes / 4u;
            const uint32_t *vb = a > 0 ? vo : desc->vertex_spv; const size_t vbn = a > 0 ? von : desc->vertex_spv_bytes / 4u;
            if (fbn * 4u >= 65536u) {
                uint32_t *po = NULL; size_t pn = 0; char pw[160] = ""; lagfx_ssa_stats_t ps; memset(&ps, 0, sizeof ps);
                int pc = lagfx_spv_ssa_promote(fb, fbn, LSSA_DCE | LSSA_MAXPHI(8), &po, &pn, &ps, pw, sizeof pw);
                if (pc == 1 && po) {
                    uint32_t *ufo = NULL; size_t ufn = 0; char ufi[140] = "";
                    int uf = lagfx_spv_variant_drop_unused_inputs(po, pn, &ufo, &ufn, ufi, sizeof ufi);
                    atomic_fetch_add(&lagfx_pipeline_fallback_tries, 1u);
                    if (build_with_modules(device, desc, vb, vbn * 4u, uf > 0 ? ufo : po, (uf > 0 ? ufn : pn) * 4u, false, out) == LAGFX_OK) {
                        if (variant) *variant = 5;
                        LAGFX_WARN("pipeline-fallback: the original failed; BUILT with the fragment module SSA-promoted (%u of %u locals promoted, %u -> %u words)", ps.promoted, ps.vars, ps.words_before, ps.words_after);
                        st = LAGFX_OK;
                    } else LAGFX_WARN("pipeline-fallback: SSA-promoted fragment variant also failed to build (%u of %u locals promoted)", ps.promoted, ps.vars);
                    free(ufo);
                }
                free(po);
            }
        }
    }
    if (st != LAGFX_OK && pr_on && orig_vr == VK_ERROR_UNKNOWN && g_last_vr != VK_ERROR_DEVICE_LOST) {   /* opt-in -13 ladder, after everything above failed */
        int rg = 0;
        if (pr_cache_get(pr_k, &rg) && rg == -1) { atomic_fetch_add(&lagfx_pipe_retry_stats.cache_skips, 1u); LAGFX_WARN("g7-pipe-retry: key=%016llx already exhausted: ladder not walked again", (unsigned long long)pr_k); g_last_vr = VK_ERROR_UNKNOWN; }
        else if (pr_ladder(device, desc, a > 0 ? vo : desc->vertex_spv, a > 0 ? von : desc->vertex_spv_bytes / 4u, b > 0 ? fo : desc->fragment_spv, b > 0 ? fon : desc->fragment_spv_bytes / 4u, pr_k, -1, out) == LAGFX_OK) {
            if (variant) *variant = 3;
            st = LAGFX_OK;
        }
    }
    free(vo); free(fo); free(so);
    return st;
}

#else  /* !LAGFX_HAVE_VULKAN */
lagfx_status_t lagfx_pipeline_build_fallback(VkDevice device, const lagfx_pipeline_desc_t *desc, VkPipeline *out, uint32_t *variant) {
    if (variant) *variant = 0;
    return lagfx_pipeline_build(device, desc, out);   /* the stub: NOT_FOUND */
}
#endif  /* LAGFX_HAVE_VULKAN */
