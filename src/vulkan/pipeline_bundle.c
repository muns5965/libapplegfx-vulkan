/* SPDX-License-Identifier: MIT */
#include "pipeline_bundle.h"
#include "common/log.h"
#include "descriptor_layout.h"
#include "instance.h"
#include "protocol/arm64_dump.h"

#ifdef LAGFX_HAVE_VULKAN

#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define STATE_MAX (64u * 1024u)
#define SPV_MAX   (8u << 20)
#define BC_MAX    (4u << 20)

/* the scalar fields of lagfx_pipeline_desc_t, written as "desc.<name> v0 v1 ..." (elem = 1 or 4 bytes, unsigned) */
typedef struct { const char *name; size_t off; unsigned elem, count; } field_t;
#define F1(f, n) { #f, offsetof(lagfx_pipeline_desc_t, f), 1u, n }
#define F4(f, n) { #f, offsetof(lagfx_pipeline_desc_t, f), 4u, n }
static const field_t k_fields[] = {
    F4(color_format, 1), F4(depth_format, 1), F1(vtx_in_loc, 8), F1(vtx_in_comp, 8), F1(vtx_in_class, 8), F1(n_vtx_inputs, 1), F1(vtx_in_src_known, 8), F1(vtx_in_src_unfed, 8), F4(vtx_in_src_off, 8), F1(vtx_in_buf_known, 8), F4(vtx_in_buf, 8), F4(pso_attr_buf, 8), F1(pso_attr_buf_known, 1), F4(vtx_stride, 1), F1(vtx_step_func_plus1, 1), F4(vtx_step_rate_plus1, 1), F4(vtx_divisor_max, 1), F4(pso_attr_fmt, 8), F4(pso_attr_off, 8), F1(n_pso_attrs, 1), F1(pso_attrs_serialized, 1),
    F1(topology_plus1, 1), F4(caps_enabled, 1), F4(vtx_fmt_mask, 1), F4(vtx_fmt_mask_hi, 1), F1(vtx_fmt_valid, 1), F1(blend_set, 1), F1(blend_enable, 1), F1(blend_const_dyn, 1), F4(blend_src_rgb, 1), F4(blend_dst_rgb, 1), F4(blend_op_rgb, 1), F4(blend_src_a, 1), F4(blend_dst_a, 1),
    F4(blend_op_a, 1), F4(color_write_mask, 1), F1(n_color, 1), F1(independent_blend, 1), F1(masks_valid, 1), F1(raster_order_access, 1), F1(raster_samples, 1), F1(alpha_to_coverage, 1), F1(sample_shading, 1), F4(min_sample_shading_permille, 1), F4(color_formats, 4), F4(color_write_masks, 4),
    F4(ds_depth_format, 1), F4(ds_stencil_format, 1), F1(dyn_state, 1), F1(no_color, 1), F1(dyn_raster, 1),
    /* several vertex streams: LAST on purpose. Written and hashed only for a descriptor with vtx_nbind >= 2 (a single-stream descriptor keeps its bundle text and its hash); parsed always (absent = 0 = single stream). */
    F1(vtx_nbind, 1), F4(vtx_b_slot, LAGFX_VTX_MAX_BINDINGS), F4(vtx_b_stride, LAGFX_VTX_MAX_BINDINGS), F1(vtx_b_step_func_plus1, LAGFX_VTX_MAX_BINDINGS), F4(vtx_b_step_rate_plus1, LAGFX_VTX_MAX_BINDINGS),
};
#define NFIELDS (sizeof k_fields / sizeof k_fields[0])
#define NFIELDS_MB 5u   /* the trailing multi-stream entries of k_fields */
#define NFIELDS_FOR(d) ((d)->vtx_nbind >= 2u ? NFIELDS : NFIELDS - NFIELDS_MB)
static const char *const k_env[] = { "LAGFX_VTX_STRIDE", "LAGFX_DISABLE_YFLIP", "LAGFX_DISABLE_M2_SRCOVER", "LAGFX_VK_CAPS_OFF", "LAGFX_VK_NO_LOCAL_READ", "LAGFX_VK_NO_RASTER_ORDER" };

const char *lagfx_vk_result_name(VkResult r) {
    switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_UNKNOWN: return "VK_ERROR_UNKNOWN";
    case VK_PIPELINE_COMPILE_REQUIRED: return "VK_PIPELINE_COMPILE_REQUIRED";
    default: return "VK_RESULT(other)";
    }
}

const char *lagfx_pipeline_bundle_dir(void) {
    const char *d = getenv("LAGFX_PIPEFAIL_BUNDLE_DIR");
    if (d && d[0]) return d;
    d = getenv("LAGFX_AIR_CAPTURE_DIR");   /* selective capture: failure bundles (+ rejected AIR, arm64_pipeline.c) without the full dump */
    if (d && d[0]) return d;
    if (lagfx_a64_dump_enabled() && lagfx_a64_dump_dir_fd() >= 0) {   /* the existing dump option: same directory */
        d = getenv("LAGFX_ARM64_DUMP_DIR");
        if (d && d[0]) return d;
    }
    return NULL;
}

static struct { uint64_t key[LAGFX_BUNDLE_MAX_FAILURES]; uint32_t n; } g_seen;   /* the writer's bound: process-wide on purpose (it limits disk use); the REPRO keeps no global state */
static pthread_mutex_t g_seen_mu = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local int g_suppress;
void lagfx_pipeline_bundle_suppress(int on) { g_suppress = on; }

typedef struct { char *p; size_t n, cap; } sb_t;
static void sb(sb_t *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sb(sb_t *b, const char *fmt, ...) {
    if (b->n + 1u >= b->cap) return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(b->p + b->n, b->cap - b->n, fmt, ap);
    va_end(ap);
    if (w > 0) b->n = (size_t)w >= b->cap - b->n ? b->cap - 1u : b->n + (size_t)w;
}
static void sb_fields(sb_t *b, const lagfx_pipeline_desc_t *d) {
    for (size_t i = 0; i < NFIELDS_FOR(d); i++) {
        const field_t *f = &k_fields[i];
        sb(b, "desc.%s", f->name);
        for (unsigned k = 0; k < f->count; k++) {
            const uint8_t *q = (const uint8_t *)d + f->off + (size_t)k * f->elem;
            uint32_t v = 0;
            if (f->elem == 1u) v = *q; else memcpy(&v, q, 4);
            sb(b, " %u", v);
        }
        sb(b, "\n");
    }
    for (unsigned i = 0; i < 4; i++) {
        const __typeof__(d->slot_blend[0]) *s = &d->slot_blend[i];
        sb(b, "desc.slot_blend %u %u %u %u %u %u %u %u %u\n", i, s->set, s->enable, s->src_rgb, s->dst_rgb, s->op_rgb, s->src_a, s->dst_a, s->op_a);
    }
}

/* See pipeline_bundle.h. The SAME field table as the bundle's "desc.<field>" lines, by VALUE (little-endian u32 per element): no pointer, no handle, no padding byte is hashed. */
uint64_t lagfx_pipeline_desc_hash(const lagfx_pipeline_desc_t *d) {
    if (!d) return 0;
    uint64_t h = 1469598103934665603ull;
#define HB(b)   (h = (h ^ (uint8_t)(b)) * 1099511628211ull)
#define H32(v)  do { const uint32_t v_ = (uint32_t)(v); HB(v_); HB(v_ >> 8); HB(v_ >> 16); HB(v_ >> 24); } while (0)
#define HSTR(s) do { for (const char *s_ = (s); *s_; s_++) HB(*s_); HB(0); } while (0)
    HSTR("lagfx-desc-1");
    for (size_t i = 0; i < NFIELDS_FOR(d); i++) {
        const field_t *f = &k_fields[i];
        for (unsigned k = 0; k < f->count; k++) {
            const uint8_t *q = (const uint8_t *)d + f->off + (size_t)k * f->elem;
            uint32_t v = 0;
            if (f->elem == 1u) v = *q; else memcpy(&v, q, 4);
            H32(v);
        }
    }
    for (unsigned i = 0; i < 4; i++) {
        const __typeof__(d->slot_blend[0]) *s = &d->slot_blend[i];
        H32(s->set); H32(s->enable); H32(s->src_rgb); H32(s->dst_rgb); H32(s->op_rgb); H32(s->src_a); H32(s->dst_a); H32(s->op_a);
    }
    H32(d->render_pass != 0);   /* legacy VkRenderPass build vs dynamic rendering (the handle itself differs per run) */
    H32(d->subpass);
    HSTR(d->vertex_entry_point ? d->vertex_entry_point : "main");
    HSTR(d->fragment_entry_point ? d->fragment_entry_point : "main");
    H32(d->ident_extra); H32(d->ident_extra >> 32);
#undef HB
#undef H32
#undef HSTR
    return h ? h : 1u;   /* 0 means "no hash" to the callers */
}

static bool write_file(const char *dir, const char *name, const void *data, size_t n) {
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    const uint8_t *p = data;
    size_t off = 0;
    while (off < n) { ssize_t w = write(fd, p + off, n - off); if (w <= 0) { close(fd); return false; } off += (size_t)w; }
    return close(fd) == 0;
}

/* The bundle's state text for one build (malloc'd, STATE_MAX bounded; NULL when the inputs cannot make a bundle) + the identity key. */
static char *compose_state(const lagfx_pipeline_desc_t *desc, VkResult vr, const char *derived, const lagfx_bundle_exec_ctx_t *ctx, size_t *out_n, uint64_t *out_key) {
    if (!desc || !desc->vertex_spv || !desc->fragment_spv || !desc->vertex_spv_bytes || !desc->fragment_spv_bytes) return NULL;
    if (desc->vertex_spv_bytes > SPV_MAX || desc->fragment_spv_bytes > SPV_MAX) return NULL;
    char *st = malloc(STATE_MAX);
    if (!st) return NULL;
    sb_t b = { st, 0, STATE_MAX };
    const lagfx_pipeline_diag_t *dg = desc->diag;
    uint64_t vh = lagfx_pipeline_spv_hash(desc->vertex_spv, desc->vertex_spv_bytes), fh = lagfx_pipeline_spv_hash(desc->fragment_spv, desc->fragment_spv_bytes);
    sb(&b, "lagfx-pipefail-bundle 1\nresult %d\ntranslator %s\norigin %s\n", (int)vr, lagfx_build_info(), dg && dg->origin ? dg->origin : "unknown");
    sb(&b, "vs_entry %s\nfs_entry %s\nvs_fn %s\nfs_fn %s\n", desc->vertex_entry_point ? desc->vertex_entry_point : "main", desc->fragment_entry_point ? desc->fragment_entry_point : "main",
       dg && dg->vs_fn ? dg->vs_fn : "?", dg && dg->fs_fn ? dg->fs_fn : "?");
    sb(&b, "vs_hash %016llx\nfs_hash %016llx\nvs_bytes %zu\nfs_bytes %zu\n", (unsigned long long)vh, (unsigned long long)fh, desc->vertex_spv_bytes, desc->fragment_spv_bytes);
    sb_fields(&b, desc);
    {   /* layout: what lagfx_build_pipeline_layout_from_spv() makes of these two modules (that is what the resolver builds the layout from) */
        VkDescriptorSetLayoutBinding binds[LAGFX_BUNDLE_MAX_DSL];
        const uint8_t *blobs[2] = { (const uint8_t *)desc->vertex_spv, (const uint8_t *)desc->fragment_spv };
        const size_t lens[2] = { desc->vertex_spv_bytes, desc->fragment_spv_bytes };
        uint32_t n = 0;
        lagfx_layout_info_t li;
        lagfx_status_t ls = lagfx_layout_derive(blobs, lens, 2, binds, LAGFX_BUNDLE_MAX_DSL, &n, &li);
        sb(&b, "layout.sets %u\n", n ? 1u : 0u);
        for (uint32_t i = 0; i < n; i++) sb(&b, "layout.binding %u %u %u %u\n", binds[i].binding, (unsigned)binds[i].descriptorType, binds[i].descriptorCount, (unsigned)binds[i].stageFlags);
        sb(&b, "layout.key %016llx\n", (unsigned long long)li.key);   /* the pipeline-cache key of the binding table: any change of a binding / type / stage set / input-attachment index changes it */
        if (ls != LAGFX_OK) {   /* two descriptor types on one binding (or no room): the table above is empty ON PURPOSE, the layout cannot exist; the report names the bindings */
            sb(&b, "layout.error %d conflicts=%u overflows=%u\n", (int)ls, li.n_conflict, li.n_overflow);
            for (const char *p = li.report; *p;) { const char *e = strchr(p, '\n'); size_t l = e ? (size_t)(e - p) : strlen(p); sb(&b, "# layout %.*s\n", (int)l, p); p += l + (e ? 1 : 0); }
        }
        sb(&b, "# layout source: derived from the SPIR-V by lagfx_layout_derive (shared binding table); no push constant ranges are ever declared by lagfx_build_pipeline_layout_from_spv\n");
    }
    sb(&b, "spec_constants 0\n");
    if (ctx) {   /* only the executor's own record of the failed exec; nothing here is guessed */
        if (ctx->w && ctx->h) sb(&b, "exec.target %u %u %u\n", ctx->w, ctx->h, ctx->samples ? ctx->samples : 1u);
        sb(&b, "exec.pipe_ref %u\nexec.first_draw %u\nexec.pass %u\nexec.fetch %u\n", ctx->pipe_ref, ctx->first_draw, ctx->pass, ctx->fetch ? 1u : 0u);
    }
    if (dg && dg->vk) {
        const struct lagfx_vk_state *vk = dg->vk;
        sb(&b, "dev.name %s\ndev.driver_version %u\ndev.api_version %u\ndev.vendor_id %u\ndev.device_id %u\n", vk->phys_props.deviceName, vk->phys_props.driverVersion, vk->phys_props.apiVersion, vk->phys_props.vendorID, vk->phys_props.deviceID);
        sb(&b, "dev.driver_name %s\ndev.driver_info %s\ndev.extensions %s\ndev.features %s\ndev.caps_enabled %u\n", vk->driver_name, vk->driver_info, vk->dev_exts, vk->dev_features, vk->caps_enabled);
    } else sb(&b, "# dev.*: unknown (the caller gave no lagfx_pipeline_diag_t.vk)\n");
    for (size_t i = 0; i < sizeof k_env / sizeof k_env[0]; i++) { const char *e = getenv(k_env[i]); sb(&b, "env.%s %s\n", k_env[i], e ? e : "(unset)"); }
    if (derived) for (const char *q = derived; *q;) {   /* informational lines, each prefixed so the loader skips them */
        const char *nl = strchr(q, '\n');
        size_t l = nl ? (size_t)(nl - q) : strlen(q);
        sb(&b, "# %.*s\n", (int)l, q);
        q += l + (nl ? 1 : 0);
    }
    /* identity of the failure: both modules + the whole state text (distinct states of the same modules get their own bundle) */
    *out_key = lagfx_pipeline_spv_hash(st, b.n) ^ (vh * 1099511628211ull) ^ (fh * 0x9e3779b97f4a7c15ull);
    *out_n = b.n;
    return st;
}

/* Writes pipefail_<key>/ ; false (nothing written) if the directory cannot be made / already exists. `extra` = optional text for exec-failure.txt. */
typedef struct { const char *st; size_t n; const void *vs, *fs, *vsbc, *fsbc; size_t vsn, fsn, vsbcn, fsbcn; } bundle_src_t;
static bool emit_bundle(const char *base, uint64_t key, const bundle_src_t *s, const char *extra, char *out_dir, size_t out_cap) {
    char dir[1300];
    snprintf(dir, sizeof dir, "%s/pipefail_%016llx", base, (unsigned long long)key);
    bool ok = false;
    if (mkdir(dir, 0700) == 0) {
        ok = write_file(dir, "state", s->st, s->n) && write_file(dir, "vs.spv", s->vs, s->vsn) && write_file(dir, "fs.spv", s->fs, s->fsn);
        if (ok && s->vsbc && s->vsbcn && s->vsbcn <= BC_MAX) write_file(dir, "vs.bc", s->vsbc, s->vsbcn);
        if (ok && s->fsbc && s->fsbcn && s->fsbcn <= BC_MAX) write_file(dir, "fs.bc", s->fsbc, s->fsbcn);
        if (ok && extra) ok = write_file(dir, "exec-failure.txt", extra, strlen(extra));
        if (!ok) LAGFX_WARN("pipeline-build-fail: bundle %s incomplete: errno %d", dir, errno);
    } else if (errno != EEXIST) LAGFX_WARN("pipeline-build-fail: cannot create bundle dir %s: errno %d (%s)", dir, errno, strerror(errno));
    else LAGFX_LOG("pipeline-build-fail: bundle %s already exists", dir);
    if (ok && out_dir) snprintf(out_dir, out_cap, "%s", dir);
    return ok;
}

bool lagfx_pipeline_bundle_write(const lagfx_pipeline_desc_t *desc, VkResult vr, const char *derived, char *out_dir, size_t out_cap) {
    const char *base = lagfx_pipeline_bundle_dir();
    if (g_suppress || !base) return false;
    size_t n = 0;
    uint64_t key = 0;
    char *st = compose_state(desc, vr, derived, NULL, &n, &key);
    if (!st) return false;
    pthread_mutex_lock(&g_seen_mu);   /* async workers and the exec thread both get here */
    for (uint32_t i = 0; i < g_seen.n; i++) if (g_seen.key[i] == key) { pthread_mutex_unlock(&g_seen_mu); free(st); return false; }
    if (g_seen.n >= LAGFX_BUNDLE_MAX_FAILURES) { pthread_mutex_unlock(&g_seen_mu); free(st); return false; }
    g_seen.key[g_seen.n++] = key;
    pthread_mutex_unlock(&g_seen_mu);
    const lagfx_pipeline_diag_t *dg = desc->diag;
    bundle_src_t src = { st, n, desc->vertex_spv, desc->fragment_spv, dg ? dg->vs_bc : NULL, dg ? dg->fs_bc : NULL, desc->vertex_spv_bytes, desc->fragment_spv_bytes, dg ? dg->vs_bc_bytes : 0, dg ? dg->fs_bc_bytes : 0 };
    char dir[1300] = "";
    bool ok = emit_bundle(base, key, &src, NULL, dir, sizeof dir);
    free(st);
    if (ok) {
        LAGFX_ERR("pipeline-build-fail: failure bundle written to %s (rebuild offline: examples/pipeline-repro <dir>)", dir);
        if (out_dir) snprintf(out_dir, out_cap, "%s", dir);
    }
    return ok;
}

/* ---- capture on a GPU EXECUTION failure (independent of the build time / result) -------------------------------------------------------------
 * The exec that failed (fence timeout / VK_ERROR_DEVICE_LOST) knows which pipelines it drew with; the caller passes THOSE pipelines' descriptors (their SPIR-V / AIR are
 * kept by the pipeline object while the option is on). Own budget (LAGFX_BUNDLE_MAX_EXEC_FAIL directories), so slow / failed builds do not use it up; the same pipeline
 * state is written once. The mutex only guards the budget / seen set: no file I/O under it. */
#define LAGFX_BUNDLE_MAX_EXEC_FAIL 16u
static struct { uint64_t key[LAGFX_BUNDLE_MAX_EXEC_FAIL]; uint32_t n; } g_exec_seen;
static pthread_mutex_t g_exec_mu = PTHREAD_MUTEX_INITIALIZER;

void lagfx_pipeline_bundle_reset(void) {
    memset(&g_seen, 0, sizeof g_seen);
    pthread_mutex_lock(&g_exec_mu);
    memset(&g_exec_seen, 0, sizeof g_exec_seen);
    pthread_mutex_unlock(&g_exec_mu);
}

bool lagfx_pipeline_bundle_write_exec(const lagfx_pipeline_desc_t *desc, const char *why, char *out_dir, size_t out_cap) { return lagfx_pipeline_bundle_write_exec_ctx(desc, why, NULL, out_dir, out_cap); }

bool lagfx_pipeline_bundle_write_exec_ctx(const lagfx_pipeline_desc_t *desc, const char *why, const lagfx_bundle_exec_ctx_t *ctx, char *out_dir, size_t out_cap) {
    const char *base = lagfx_pipeline_bundle_dir();
    if (g_suppress || !base) return false;
    char derived[384];
    snprintf(derived, sizeof derived, "exec-failure bundle: this pipeline was used by an exec that failed (the descriptor is the one the pipeline was last built from; the object's base descriptor when no build was recorded); the cause is in exec-failure.txt");
    size_t n = 0;
    uint64_t key = 0;
    char *st = compose_state(desc, VK_SUCCESS, derived, ctx, &n, &key);
    if (!st) return false;
    pthread_mutex_lock(&g_exec_mu);
    bool dup = false;
    for (uint32_t i = 0; i < g_exec_seen.n; i++) if (g_exec_seen.key[i] == key) dup = true;
    bool full = g_exec_seen.n >= LAGFX_BUNDLE_MAX_EXEC_FAIL;
    if (!dup && !full) g_exec_seen.key[g_exec_seen.n++] = key;   /* reserved before the I/O; released again below when nothing was written */
    pthread_mutex_unlock(&g_exec_mu);
    if (dup || full) { free(st); return false; }
    const lagfx_pipeline_diag_t *dg = desc->diag;
    bundle_src_t src = { st, n, desc->vertex_spv, desc->fragment_spv, dg ? dg->vs_bc : NULL, dg ? dg->fs_bc : NULL, desc->vertex_spv_bytes, desc->fragment_spv_bytes, dg ? dg->vs_bc_bytes : 0, dg ? dg->fs_bc_bytes : 0 };
    char dir[1300] = "";
    char extra[256];
    snprintf(extra, sizeof extra, "exec-failure %s\n", why ? why : "?");
    bool ok = emit_bundle(base, key, &src, extra, dir, sizeof dir);
    free(st);
    if (!ok) {   /* nothing (complete) was written: a later failure may try again */
        pthread_mutex_lock(&g_exec_mu);
        for (uint32_t i = 0; i < g_exec_seen.n; i++) if (g_exec_seen.key[i] == key) { g_exec_seen.key[i] = g_exec_seen.key[--g_exec_seen.n]; break; }
        pthread_mutex_unlock(&g_exec_mu);
        return false;
    }
    LAGFX_WARN("g7-exec-fail-bundle: %s: wrote %s (vs %zu B, fs %zu B)", why ? why : "?", dir, desc->vertex_spv_bytes, desc->fragment_spv_bytes);
    if (out_dir) snprintf(out_dir, out_cap, "%s", dir);
    return true;
}

/* ---- loader ---- */

static uint8_t *slurp(const char *dir, const char *name, size_t max, size_t *n) {
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat sts;
    uint8_t *buf = NULL;
    if (fstat(fd, &sts) == 0 && S_ISREG(sts.st_mode) && sts.st_size >= 0 && (uint64_t)sts.st_size <= max && (buf = malloc((size_t)sts.st_size + 1u))) {
        size_t off = 0;
        while (off < (size_t)sts.st_size) { ssize_t r = read(fd, buf + off, (size_t)sts.st_size - off); if (r <= 0) break; off += (size_t)r; }
        if (off != (size_t)sts.st_size) { free(buf); buf = NULL; } else { buf[off] = 0; *n = off; }
    }
    close(fd);
    return buf;
}
void lagfx_bundle_free(lagfx_bundle_t *b) {
    if (!b) return;
    free(b->vs_spv), free(b->fs_spv), free(b->vs_bc), free(b->fs_bc);
    memset(b, 0, sizeof *b);
}
static void errf(char *err, size_t cap, const char *fmt, const char *a) { if (err && cap) snprintf(err, cap, fmt, a); }

bool lagfx_bundle_load(const char *dir, lagfx_bundle_t *b, char *err, size_t err_cap) {
    if (!dir || !b) return false;
    memset(b, 0, sizeof *b);
    size_t sn = 0;
    char *st = (char *)slurp(dir, "state", STATE_MAX, &sn);
    if (!st) { errf(err, err_cap, "cannot read %s/state", dir); return false; }
    if (strncmp(st, "lagfx-pipefail-bundle 1\n", 24) != 0) { errf(err, err_cap, "%s: not a lagfx-pipefail-bundle 1", dir); free(st); return false; }
    for (char *line = st, *nx; line && *line; line = nx) {
        nx = strchr(line, '\n');
        if (nx) *nx++ = 0;
        if (line[0] == '#' || !line[0]) continue;
        char *sp = strchr(line, ' '), *val = sp ? sp + 1 : line + strlen(line);
        if (sp) *sp = 0;
        if (!strcmp(line, "result")) b->result = (int32_t)strtol(val, NULL, 10);
        else if (!strcmp(line, "translator")) snprintf(b->translator, sizeof b->translator, "%s", val);
        else if (!strcmp(line, "origin")) snprintf(b->origin, sizeof b->origin, "%s", val);
        else if (!strcmp(line, "vs_entry")) snprintf(b->vs_entry, sizeof b->vs_entry, "%s", val);
        else if (!strcmp(line, "fs_entry")) snprintf(b->fs_entry, sizeof b->fs_entry, "%s", val);
        else if (!strcmp(line, "vs_fn")) snprintf(b->vs_fn, sizeof b->vs_fn, "%s", val);
        else if (!strcmp(line, "fs_fn")) snprintf(b->fs_fn, sizeof b->fs_fn, "%s", val);
        else if (!strcmp(line, "vs_hash")) b->vs_hash = strtoull(val, NULL, 16);
        else if (!strcmp(line, "fs_hash")) b->fs_hash = strtoull(val, NULL, 16);
        else if (!strcmp(line, "layout.sets")) b->n_sets = (uint32_t)strtoul(val, NULL, 10);
        else if (!strcmp(line, "layout.key")) b->layout_key = strtoull(val, NULL, 16);
        else if (!strcmp(line, "layout.error")) b->layout_error = true;
        else if (!strcmp(line, "exec.target")) { unsigned w, h, sm; if (sscanf(val, "%u %u %u", &w, &h, &sm) == 3) b->have_exec = true, b->exec.w = w, b->exec.h = h, b->exec.samples = sm; }
        else if (!strcmp(line, "exec.pipe_ref")) b->exec.pipe_ref = (uint32_t)strtoul(val, NULL, 10);
        else if (!strcmp(line, "exec.first_draw")) b->exec.first_draw = (uint32_t)strtoul(val, NULL, 10);
        else if (!strcmp(line, "exec.pass")) b->exec.pass = (uint32_t)strtoul(val, NULL, 10);
        else if (!strcmp(line, "exec.fetch")) b->exec.fetch = strtoul(val, NULL, 10) != 0;
        else if (!strcmp(line, "layout.binding") && b->n_dsl < LAGFX_BUNDLE_MAX_DSL) {
            unsigned bi, ty, ct, sf;
            if (sscanf(val, "%u %u %u %u", &bi, &ty, &ct, &sf) == 4) b->dsl[b->n_dsl++] = (VkDescriptorSetLayoutBinding){ .binding = bi, .descriptorType = (VkDescriptorType)ty, .descriptorCount = ct, .stageFlags = sf };
        } else if (!strcmp(line, "layout.push") && b->n_push < LAGFX_BUNDLE_MAX_PUSH) {
            unsigned sf, off, sz;
            if (sscanf(val, "%u %u %u", &sf, &off, &sz) == 3) b->push[b->n_push++] = (VkPushConstantRange){ .stageFlags = sf, .offset = off, .size = sz };
        } else if (!strncmp(line, "dev.", 4)) {
            b->have_dev = true;
            const char *k = line + 4;
            if (!strcmp(k, "name")) snprintf(b->dev_name, sizeof b->dev_name, "%s", val);
            else if (!strcmp(k, "driver_name")) snprintf(b->dev_driver_name, sizeof b->dev_driver_name, "%s", val);
            else if (!strcmp(k, "driver_info")) snprintf(b->dev_driver_info, sizeof b->dev_driver_info, "%s", val);
            else if (!strcmp(k, "extensions")) snprintf(b->dev_exts, sizeof b->dev_exts, "%s", val);
            else if (!strcmp(k, "features")) snprintf(b->dev_features, sizeof b->dev_features, "%s", val);
            else if (!strcmp(k, "driver_version")) b->dev_driver_version = (uint32_t)strtoul(val, NULL, 10);
            else if (!strcmp(k, "api_version")) b->dev_api_version = (uint32_t)strtoul(val, NULL, 10);
            else if (!strcmp(k, "vendor_id")) b->dev_vendor = (uint32_t)strtoul(val, NULL, 10);
            else if (!strcmp(k, "device_id")) b->dev_device = (uint32_t)strtoul(val, NULL, 10);
            else if (!strcmp(k, "caps_enabled")) b->dev_caps = (uint32_t)strtoul(val, NULL, 10);
        } else if (!strncmp(line, "env.", 4) && b->n_env < 8u) snprintf(b->env[b->n_env++], sizeof b->env[0], "%s=%s", line + 4, val);
        else if (!strcmp(line, "desc.slot_blend")) {
            unsigned v[9];
            if (sscanf(val, "%u %u %u %u %u %u %u %u %u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8]) == 9 && v[0] < 4) {
                b->desc.slot_blend[v[0]].set = (uint8_t)v[1], b->desc.slot_blend[v[0]].enable = (uint8_t)v[2], b->desc.slot_blend[v[0]].src_rgb = v[3], b->desc.slot_blend[v[0]].dst_rgb = v[4];
                b->desc.slot_blend[v[0]].op_rgb = v[5], b->desc.slot_blend[v[0]].src_a = v[6], b->desc.slot_blend[v[0]].dst_a = v[7], b->desc.slot_blend[v[0]].op_a = v[8];
            }
        } else if (!strncmp(line, "desc.", 5)) {
            for (size_t i = 0; i < NFIELDS; i++) {
                const field_t *f = &k_fields[i];
                if (strcmp(line + 5, f->name)) continue;
                char *c = val;
                for (unsigned k = 0; k < f->count; k++) {
                    char *e = NULL;
                    uint32_t v = (uint32_t)strtoul(c, &e, 10);
                    if (e == c) break;
                    c = e;
                    uint8_t *q = (uint8_t *)&b->desc + f->off + (size_t)k * f->elem;
                    if (f->elem == 1u) *q = (uint8_t)v; else memcpy(q, &v, 4);
                }
            }
        }
    }
    free(st);
    b->vs_spv = slurp(dir, "vs.spv", SPV_MAX, &b->vs_bytes), b->fs_spv = slurp(dir, "fs.spv", SPV_MAX, &b->fs_bytes);
    b->vs_bc = slurp(dir, "vs.bc", BC_MAX, &b->vs_bc_bytes), b->fs_bc = slurp(dir, "fs.bc", BC_MAX, &b->fs_bc_bytes);
    if (!b->vs_spv || !b->fs_spv || (b->vs_bytes & 3u) || (b->fs_bytes & 3u) || !b->vs_bytes || !b->fs_bytes) { errf(err, err_cap, "%s: vs.spv / fs.spv missing or not word aligned", dir); lagfx_bundle_free(b); return false; }
    if (!b->vs_entry[0]) strcpy(b->vs_entry, "main");
    if (!b->fs_entry[0]) strcpy(b->fs_entry, "main");
    return true;
}

#endif /* LAGFX_HAVE_VULKAN */
