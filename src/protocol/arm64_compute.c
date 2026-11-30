/* libapplegfx-vulkan — ARM64 exec: Metal compute segments (see arm64_compute.h for the evidence table; most layouts are ASSUMED) */
#include "arm64_compute.h"
#include "../common/le.h"
#include "../common/log.h"
#include <stdlib.h>
#include <string.h>

#define CMP(p) ((p)->diag2.exec.cmp)
#define CNTC(p, f) do { if (p) CMP(p).f++; } while (0)

bool lagfx_a64_cmp_enabled(void) {
    const char *e = getenv("LAGFX_ARM64_COMPUTE");
    return e && e[0] == '1' && !e[1];
}

/* ---- pure decoder ---- */

bool lagfx_a64_cmp_decode(uint32_t tag, const uint8_t *rec, uint32_t n, lagfx_a64_cmp_rec_t *o) {
    memset(o, 0, sizeof *o);
    switch (tag) {
    case LAGFX_A64_CMP_TAG_SET_BUFFERS: {   /* ASSUMED {first, count, count x {ref, u64 off}} */
        o->assumed = true;
        if (n < 8u) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        o->first = lagfx_le32(rec), o->count = lagfx_le32(rec + 4);
        if (o->count > LAGFX_A64_CMP_MAX_SLOTS || o->first > LAGFX_A64_CMP_MAX_SLOTS || o->first + o->count > LAGFX_A64_CMP_MAX_SLOTS || (uint64_t)n < 8ull + 12ull * o->count) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        o->entries = rec + 8, o->kind = LAGFX_A64_CMP_REC_SET_BUFFERS;
        return true;
    }
    case LAGFX_A64_CMP_TAG_SET_PIPELINE:    /* ASSUMED {u32 ref} */
        o->assumed = true;
        if (n < 4u) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        o->ref = lagfx_le32(rec), o->kind = LAGFX_A64_CMP_REC_SET_PIPELINE;
        return true;
    case LAGFX_A64_CMP_TAG_TGMEM:           /* documented {u64 length, u32 index} */
        if (n < 12u) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        o->length = lagfx_le64(rec), o->index = lagfx_le32(rec + 8), o->kind = LAGFX_A64_CMP_REC_TGMEM;
        if (o->index >= LAGFX_A64_CMP_MAX_SLOTS) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        return true;
    case LAGFX_A64_CMP_TAG_DESCRIPTOR:      /* documented {u32 dispatch type} */
        if (n < 4u) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        o->dispatch_type = lagfx_le32(rec), o->kind = LAGFX_A64_CMP_REC_DESCRIPTOR;
        return true;
    case LAGFX_A64_CMP_TAG_DISPATCH_TG: case LAGFX_A64_CMP_TAG_DISPATCH_THREADS:   /* ASSUMED 6 x u64 */
        o->assumed = true;
        if (n < 48u) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        o->threads = tag == LAGFX_A64_CMP_TAG_DISPATCH_THREADS;
        for (int i = 0; i < 3; i++) o->n[i] = lagfx_le64(rec + 8 * i), o->tg[i] = lagfx_le64(rec + 24 + 8 * i);
        o->kind = LAGFX_A64_CMP_REC_DISPATCH;
        return true;
    case LAGFX_A64_CMP_TAG_AUX_A: case LAGFX_A64_CMP_TAG_AUX_B:   /* ASSUMED shape {first, count, count x u32} (see the header): anything else stays a taint */
        o->assumed = true;
        if (n < 8u) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        o->first = lagfx_le32(rec), o->count = lagfx_le32(rec + 4), o->table = tag == LAGFX_A64_CMP_TAG_AUX_B;
        if (o->count > LAGFX_A64_CMP_MAX_SLOTS || o->first > LAGFX_A64_CMP_MAX_SLOTS || o->first + o->count > LAGFX_A64_CMP_MAX_SLOTS || (uint64_t)n != 8ull + 4ull * o->count) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        o->entries = rec + 8, o->kind = LAGFX_A64_CMP_REC_AUX_TABLE;
        return true;
    case 212: case 213: case 214: case 215: case 216: case 227:   /* 0xd4..0xd8 fences / barriers / imageblock size, 0xe3 */
        o->kind = LAGFX_A64_CMP_REC_IGNORED; return true;
    case 205: case 207: case 209: case 210: case 217: case 218:   /* 0xcd, 0xcf, 0xd1, 0xd2, 0xd9, 0xda */
        o->kind = LAGFX_A64_CMP_REC_TAINT; return true;
    default:
        o->kind = LAGFX_A64_CMP_REC_UNSUPPORTED; return true;   /* indirect dispatches, ICB, control flow, ... */
    }
}

uint32_t lagfx_a64_cmp_walk(lagfx_protocol_t *p, const uint8_t *body, uint64_t len, lagfx_a64_cmp_state_t *st, lagfx_a64_cmp_dispatch_fn fn, void *ctx) {
    uint32_t done = 0, guard = 0; uint64_t q = 0;
    CNTC(p, segments);
    while (q + 8u <= len && guard++ < 65536u) {
        uint32_t tag = lagfx_le32(body + q), sz = lagfx_le32(body + q + 4);
        if (sz < 8u || q + sz > len) { CNTC(p, rec_bad); break; }
        lagfx_a64_cmp_rec_t r;
        bool ok = lagfx_a64_cmp_decode(tag, body + q + 8, sz - 8u, &r);
        CNTC(p, records);
        if (!ok) { CNTC(p, rec_bad); if (r.kind == LAGFX_A64_CMP_REC_BAD && (tag == LAGFX_A64_CMP_TAG_SET_BUFFERS || tag == LAGFX_A64_CMP_TAG_SET_PIPELINE || tag == LAGFX_A64_CMP_TAG_AUX_A || tag == LAGFX_A64_CMP_TAG_AUX_B)) st->tainted = true; q += sz; continue; }
        if (r.assumed) CNTC(p, rec_assumed); else if (r.kind != LAGFX_A64_CMP_REC_IGNORED && r.kind != LAGFX_A64_CMP_REC_UNSUPPORTED && r.kind != LAGFX_A64_CMP_REC_TAINT) CNTC(p, rec_known);
        switch (r.kind) {
        case LAGFX_A64_CMP_REC_SET_BUFFERS:
            for (uint32_t i = 0; i < r.count; i++) { uint32_t ref; uint64_t off; lagfx_a64_cmp_buffers_entry(&r, i, &ref, &off); st->buf[r.first + i].bound = ref != 0u, st->buf[r.first + i].ref = ref, st->buf[r.first + i].off = off; }
            break;
        case LAGFX_A64_CMP_REC_AUX_TABLE:
            for (uint32_t i = 0; i < r.count; i++) { const uint8_t *e = r.entries + 4u * i; st->aux[r.table][r.first + i].set = true, st->aux[r.table][r.first + i].ref = lagfx_le32(e); }
            CNTC(p, rec_aux);
            break;
        case LAGFX_A64_CMP_REC_SET_PIPELINE: st->have_pipe = true, st->pipe_ref = r.ref; break;
        case LAGFX_A64_CMP_REC_TGMEM: st->tg[r.index].set = true, st->tg[r.index].len = r.length; break;
        case LAGFX_A64_CMP_REC_DESCRIPTOR: st->dispatch_type = r.dispatch_type; break;
        case LAGFX_A64_CMP_REC_IGNORED: CNTC(p, rec_ignored); break;
        case LAGFX_A64_CMP_REC_TAINT: CNTC(p, rec_unsupported); st->tainted = true; break;
        case LAGFX_A64_CMP_REC_UNSUPPORTED: CNTC(p, rec_unsupported); break;
        case LAGFX_A64_CMP_REC_DISPATCH:
            if (st->tainted || !st->have_pipe) { CNTC(p, skip_bad_rec); if (!st->have_pipe) CNTC(p, skip_no_pipe); break; }
            if (fn && fn(ctx, st, &r)) done++;
            break;
        default: break;
        }
        q += sz;
    }
    return done;
}

#ifdef LAGFX_HAVE_VULKAN
#include "arm64_pipeline.h"
#include "compute_exec.h"
#include "arm64_objects.h"
#include "../device.h"
#include "../vulkan/instance.h"
#include "../vulkan/caps.h"
#include "../air/bitcode_reader.h"
#include "../air2spv/translate.h"
#include "../air2spv/spv_reflect.h"
#include "../air2spirv/metallib_extract.h"

#define KCACHE 8u
#define PCACHE 16u
typedef struct { bool used; uint32_t task, ref; lagfx_a64_cmp_kernel_t k; } kcache_t;
typedef struct { lagfx_a64_cmp_kernel_t *k; uint32_t local[3]; uint32_t tgkey[LAGFX_A64_CMP_MAX_SLOTS]; uint32_t ntg; lagfx_cx_pipe_t *pipe; } pcache_t;
struct lagfx_a64_cmp {
    struct lagfx_vk_state *vk;
    lagfx_a64_cmp_resolver_t resolver; void *rctx;
    kcache_t kc[KCACHE]; uint32_t kn;
    pcache_t pc[PCACHE]; uint32_t pn;
};

lagfx_a64_cmp_t *lagfx_a64_cmp_new(struct lagfx_vk_state *vk) {
    if (!vk) return NULL;
    lagfx_a64_cmp_t *c = calloc(1, sizeof *c);
    if (c) c->vk = vk, c->resolver = lagfx_a64_cmp_resolve_default;
    return c;
}
static void drop_pipes(lagfx_a64_cmp_t *c, const lagfx_a64_cmp_kernel_t *only) {
    uint32_t w = 0;
    for (uint32_t i = 0; i < c->pn; i++) {
        if (!only || c->pc[i].k == only) lagfx_cx_pipe_destroy(c->pc[i].pipe); else c->pc[w++] = c->pc[i];
    }
    c->pn = w;
}
void lagfx_a64_cmp_free(lagfx_a64_cmp_t *c) {
    if (!c) return;
    drop_pipes(c, NULL);
    for (uint32_t i = 0; i < c->kn; i++) free(c->kc[i].k.spv);
    free(c);
}
void lagfx_a64_cmp_flush(lagfx_a64_cmp_t *c) { if (c) for (uint32_t i = 0; i < c->pn; i++) lagfx_cx_recycle(c->pc[i].pipe); }
void lagfx_a64_cmp_set_resolver(lagfx_a64_cmp_t *c, lagfx_a64_cmp_resolver_t fn, void *ctx) { if (c) c->resolver = fn ? fn : lagfx_a64_cmp_resolve_default, c->rctx = fn ? ctx : NULL; }

static bool spv_entry(const uint8_t *spv, size_t n, char *out, size_t cap) {
    if (n < 20u) return false;
    size_t w = 5u, nw = n / 4u;
    while (w < nw) {
        uint32_t ins = lagfx_le32(spv + 4u * w), op = ins & 0xffffu, wc = ins >> 16;
        if (!wc || w + wc > nw) return false;
        if (op == 15u && wc >= 4u) {   /* OpEntryPoint model id name... */
            size_t b = 4u * (w + 3u), mx = 4u * (w + wc), i = 0;
            while (b + i < mx && i + 1u < cap && spv[b + i]) out[i] = (char)spv[b + i], i++;
            out[i] = 0; return i > 0;
        }
        w += wc;
    }
    return false;
}

/* default resolver: ASSUMED descriptor shape (see header) */
bool lagfx_a64_cmp_resolve_default(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx;
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    struct lagfx_vk_state *vk = dev ? dev->vk : NULL;
    uint32_t e[3], len = 0, full = 0;
    if (!vk || !vk->initialized || !lagfx_a64_objects_read_entry(p, task, ref, e) || (e[0] & 0xffu) != LAGFX_A64_OBJ_SERIALIZED) return false;
    uint8_t *blob = lagfx_a64_read_payload(p, task, e, &len, &full);
    if (!blob) return false;
    lagfx_a64_pdesc_t d; lagfx_a64_fnctx_t fc = { p, task };
    uint8_t *spv = NULL; size_t spv_n = 0; lagfx_air_arg_binding_t ab[16]; size_t nab = 0; bool found = false;
    if (lagfx_a64_pdesc_decode(blob, len, lagfx_a64_is_function_ref, &fc, &d)) {
        const uint32_t *refs = d.nrefs ? d.refs : d.scan; uint32_t nr = d.nrefs ? d.nrefs : d.nscan;
        for (uint32_t i = 0; i < nr && !found; i++) {
            uint32_t ll = 0; uint8_t *lib = lagfx_a64_read_function_lib(p, task, refs[i], &ll, NULL);
            if (!lib) continue;
            lagfx_metallib_function_t fn[8]; size_t nfn = 0;
            if (lagfx_metallib_extract_functions(lib, ll, fn, 8, &nfn) == LAGFX_OK)
                for (size_t k = 0; k < nfn && k < 8 && !found; k++) {
                    if (!fn[k].bitcode || !fn[k].bitcode_len || fn[k].stage != LAGFX_METALLIB_STAGE_KERNEL) continue;
                    lagfx_air_module_t *m = NULL;
                    if (lagfx_air_module_open(fn[k].bitcode, fn[k].bitcode_len, &m) != LAGFX_OK || !m) continue;
                    if (lagfx_air2spv_translate_module(m, &spv, &spv_n) == LAGFX_OK && spv && spv_n) { nab = lagfx_air_arg_bindings(m, ab, 16); if (nab > 16u) nab = 16u; found = true; }
                    else { free(spv); spv = NULL; }
                    lagfx_air_module_free(m);
                }
            free(lib);
        }
    }
    uint64_t h = lagfx_a64_hash64(blob, len);
    free(blob);
    if (!found) return false;
    memset(out, 0, sizeof *out);
    int why = 0;
    if (lagfx_a64_map_stage_bindings(spv, spv_n, 2, ab, nab, false, false, out->bind, &out->n_bind, &why) != LAGFX_A64_MAP_OK) { free(spv); return false; }
    if (!spv_entry(spv, spv_n, out->entry, sizeof out->entry)) strcpy(out->entry, "main");
    out->spv = spv, out->spv_len = spv_n, out->blob_hash = h;
    return true;
}

static lagfx_a64_cmp_kernel_t *kernel_get(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref) {
    for (uint32_t i = 0; i < c->kn; i++) if (c->kc[i].task == task->id && c->kc[i].ref == ref) return &c->kc[i].k;
    if (c->kn == KCACHE) { CNTC(p, pipe_failed); return NULL; }   /* full: refused, never evicting a kernel a cached VkPipeline points at */
    kcache_t *s = &c->kc[c->kn];
    memset(s, 0, sizeof *s);
    if (!c->resolver(c->rctx, p, task, ref, &s->k) || !s->k.spv) { CNTC(p, pipe_failed); return NULL; }
    for (uint32_t i = 0; i < s->k.n_bind; i++) if (s->k.bind[i].kind != LAGFX_A64_BIND_BUFFER) { free(s->k.spv); CNTC(p, pipe_failed); return NULL; }   /* buffers only */
    s->used = true, s->task = task->id, s->ref = ref, c->kn++;
    CNTC(p, pipes);
    return &s->k;
}

typedef struct { lagfx_a64_cmp_t *c; lagfx_protocol_t *p; lagfx_a64_rexec_t *x; const lagfx_task_entry_t *task; } dctx_t;

static bool do_dispatch(void *vctx, const lagfx_a64_cmp_state_t *st, const lagfx_a64_cmp_rec_t *d) {
    dctx_t *k = vctx; lagfx_a64_cmp_t *c = k->c; lagfx_protocol_t *p = k->p; struct lagfx_vk_state *vk = c->vk;
    const VkPhysicalDeviceLimits *lim = &vk->phys_props.limits;
    lagfx_a64_cmp_kernel_t *kn = kernel_get(c, p, k->task, st->pipe_ref);
    if (!kn) { CNTC(p, skip_no_pipe); return false; }
    uint32_t tg[3], gr[3];
    for (int i = 0; i < 3; i++) { if (!d->tg[i] || !d->n[i] || d->tg[i] > 0xffffffffull || d->n[i] > 0xffffffffull) { CNTC(p, skip_local); return false; } tg[i] = (uint32_t)d->tg[i]; }
    if (tg[0] > lim->maxComputeWorkGroupSize[0] || tg[1] > lim->maxComputeWorkGroupSize[1] || tg[2] > lim->maxComputeWorkGroupSize[2] || (uint64_t)tg[0] * tg[1] * tg[2] > lim->maxComputeWorkGroupInvocations) { CNTC(p, skip_local); return false; }
    if (d->threads) {
        const uint32_t th[3] = { (uint32_t)d->n[0], (uint32_t)d->n[1], (uint32_t)d->n[2] }; bool nu = false;
        if (!lagfx_cx_threads_to_groups(th, tg, gr, &nu)) { CNTC(p, skip_local); return false; }
        if (nu) { CNTC(p, skip_nonuniform); return false; }
    } else for (int i = 0; i < 3; i++) gr[i] = (uint32_t)d->n[i];
    if (gr[0] > lim->maxComputeWorkGroupCount[0] || gr[1] > lim->maxComputeWorkGroupCount[1] || gr[2] > lim->maxComputeWorkGroupCount[2]) { CNTC(p, skip_local); return false; }
    /* threadgroup arguments: explicit lengths from setThreadgroupMemoryLength */
    lagfx_spv_tgarg_t ta[16]; size_t nta = lagfx_spv_reflect_threadgroup_args(kn->spv, kn->spv_len, ta, 16);
    if (nta > 16u) { CNTC(p, skip_tgmem); return false; }
    uint32_t spec[3 + 16][2], nspec = 0, tgkey[LAGFX_A64_CMP_MAX_SLOTS] = { 0 };
    for (uint32_t i = 0; i < 3; i++) spec[nspec][0] = i, spec[nspec][1] = tg[i], nspec++;
    for (size_t i = 0; i < nta; i++) {
        uint32_t mi = ta[i].metal_index;
        if (mi >= LAGFX_A64_CMP_MAX_SLOTS || !st->tg[mi].set || !ta[i].elem_bytes || st->tg[mi].len % ta[i].elem_bytes || !st->tg[mi].len || st->tg[mi].len / ta[i].elem_bytes > 0xffffffffull) { CNTC(p, skip_tgmem); return false; }
        spec[nspec][0] = ta[i].spec_id, spec[nspec][1] = tgkey[mi] = (uint32_t)(st->tg[mi].len / ta[i].elem_bytes), nspec++;
    }
    /* pipeline (cached per kernel, local size, threadgroup lengths) */
    pcache_t *pc = NULL;
    for (uint32_t i = 0; i < c->pn; i++) if (c->pc[i].k == kn && !memcmp(c->pc[i].local, tg, sizeof tg) && !memcmp(c->pc[i].tgkey, tgkey, sizeof tgkey)) { pc = &c->pc[i]; break; }
    if (!pc) {
        if (c->pn == PCACHE) { CNTC(p, skip_pipe_build); return false; }
        lagfx_cx_bind_t cb[LAGFX_A64_MAX_BINDINGS];
        for (uint32_t i = 0; i < kn->n_bind; i++) cb[i] = (lagfx_cx_bind_t){ kn->bind[i].binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER };
        lagfx_cx_pipe_t *np = lagfx_cx_pipe_create_ex(vk->device, (const uint32_t *)(const void *)kn->spv, kn->spv_len, kn->entry, cb, kn->n_bind, 0, (const uint32_t (*)[2])spec, nspec, lim);
        if (!np) { CNTC(p, skip_pipe_build); return false; }
        pc = &c->pc[c->pn++];
        memset(pc, 0, sizeof *pc); pc->k = kn; memcpy(pc->local, tg, sizeof tg); memcpy(pc->tgkey, tgkey, sizeof tgkey); pc->pipe = np;
    }
    /* buffers */
    lagfx_cx_res_t res[LAGFX_A64_MAX_BINDINGS]; lagfx_a64_obj_t *wobj[LAGFX_A64_MAX_BINDINGS]; uint32_t nw = 0;
    VkDeviceSize al = lim->minStorageBufferOffsetAlignment ? lim->minStorageBufferOffsetAlignment : 1;
    for (uint32_t i = 0; i < kn->n_bind; i++) {
        int mi = kn->bind[i].metal_index;
        if (mi < 0 || (uint32_t)mi >= LAGFX_A64_CMP_MAX_SLOTS || !st->buf[mi].bound) { CNTC(p, skip_unbound); return false; }
        lagfx_a64_obj_t *o = lagfx_a64_res_object(k->x, st->buf[mi].ref);
        uint64_t off = st->buf[mi].off;
        if (!o || o->kind != LAGFX_A64_BUFFER || !o->buf || off >= o->length) { CNTC(p, skip_unbound); return false; }
        if (off % al) { CNTC(p, skip_unaligned); return false; }
        VkDeviceSize range = o->length - off;
        if (lim->maxStorageBufferRange && range > lim->maxStorageBufferRange) range = lim->maxStorageBufferRange;
        res[i] = (lagfx_cx_res_t){ .binding = kn->bind[i].binding, .buffer = o->buf, .offset = off, .range = range };
        if (kn->bind[i].writable) wobj[nw++] = o;
    }
    if (!lagfx_cx_record(pc->pipe, lagfx_a64_res_cmdbuf(k->x), res, kn->n_bind, NULL, 0, gr[0], gr[1], gr[2])) { CNTC(p, skip_desc); return false; }
    for (uint32_t i = 0; i < nw; i++) lagfx_a64_res_buf_written(k->x, wobj[i]);
    CNTC(p, dispatches); CMP(p).groups += (uint64_t)gr[0] * gr[1] * gr[2];
    return true;
}

void lagfx_a64_cmp_segment(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, lagfx_a64_rexec_t *x, const lagfx_task_entry_t *task, const uint8_t *body, uint64_t len) {
    if (!c || !p || !x || !task) return;
    lagfx_a64_cmp_state_t st; memset(&st, 0, sizeof st);
    dctx_t k = { c, p, x, task };
    (void)lagfx_a64_cmp_walk(p, body, len, &st, do_dispatch, &k);
}

bool lagfx_a64_cmp_pipeline_info(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint32_t *max_threads, uint32_t *static_tg_bytes) {
    if (!c || !p || !task) return false;
    lagfx_a64_cmp_kernel_t *kn = kernel_get(c, p, task, ref);
    if (!kn) return false;
    uint64_t bytes = 0;
    if (!lagfx_spv_reflect_workgroup_bytes(kn->spv, kn->spv_len, NULL, 0, &bytes)) return false;   /* unsized: do not guess */
    uint32_t mt = c->vk->phys_props.limits.maxComputeWorkGroupInvocations;
    if (max_threads) *max_threads = mt > 1024u ? 1024u : mt;
    if (static_tg_bytes) *static_tg_bytes = bytes > 0xffffffffull ? 0xffffffffu : (uint32_t)bytes;
    return true;
}
#endif /* LAGFX_HAVE_VULKAN */
