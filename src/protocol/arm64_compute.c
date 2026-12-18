/* libapplegfx-vulkan — ARM64 exec: Metal compute segments (see arm64_compute.h for the evidence table; most layouts are ASSUMED) */
#include "arm64_compute.h"
#include "../common/le.h"
#include "../common/log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CMP(p) ((p)->diag2.exec.cmp)
#define CNTC(p, f) do { if (p) CMP(p).f++; } while (0)
#define CLS(p, c, tag) do { if (p) { if ((tag) >= 200u && (tag) < 264u) CMP(p).rec_cls_tag[c][(tag) - 200u]++; else CMP(p).rec_cls_over[c]++; } } while (0)


/* Per-reason accounting of skip_tex (observation only: the skip itself is unchanged). SKT(why, bind index, texture ref, object) bumps skip_tex AND skip_tex_why[why]; the first
 * LAGFX_A64_SKT_LOG skips of a run also log the binding that fired (g7-gpu-compute-skip-first). `nts` = runtime-table samplers resolved so far in this dispatch. */
static void skt_note(lagfx_protocol_t *p, int why, const lagfx_task_entry_t *task, const lagfx_a64_cmp_state_t *st, const lagfx_a64_cmp_kernel_t *kn, int bi, uint32_t tref, const lagfx_a64_obj_t *o, uint32_t nts) {
    if (!p) return;
    CMP(p).skip_tex++; CMP(p).skip_tex_why[why]++;
    if (CMP(p).skip_tex_logged >= LAGFX_A64_SKT_LOG) return;
    CMP(p).skip_tex_logged++;
    LAGFX_LOG("g7-gpu-compute-skip-first: #%llu why=%s task=%u pipe_ref=%u bind=%d kind=%d metal_index=%d tex_ref=%u obj[kind=%d mtl_format=%u %ux%u ms=%d linear=%d st_surr=%d ds=%d samples_req=%u desc=%ux%u] table_samplers=%u n_bind=%u kernel=%s",
              (unsigned long long)CMP(p).skip_tex_logged, lagfx_a64_cmp_skip_tex_name(why), task ? task->id : 0u, st ? st->pipe_ref : 0u, bi, bi >= 0 && kn ? (int)kn->bind[bi].kind : -1, bi >= 0 && kn ? kn->bind[bi].metal_index : -1, tref,
              o ? (int)o->kind : -1, o ? (unsigned)o->mtl_format : 0u, o ? (unsigned)o->width : 0u, o ? (unsigned)o->height : 0u, o ? (o->ms != NULL) : 0, o ? (int)o->linear : 0, o ? (int)o->st_surr : 0, o ? (int)(o->ds_aspects != 0) : 0, o ? (unsigned)o->samples_req : 0u,
              o ? (unsigned)o->mdesc_w : 0u, o ? (unsigned)o->mdesc_h : 0u, nts, kn ? kn->n_bind : 0u, kn && kn->entry ? kn->entry : "?");
}
_Static_assert(LAGFX_A64_SKT_COUNT <= 16, "skip_tex_why[16] in state.h");
const char *lagfx_a64_cmp_skip_tex_name(int why) {
    static const char *const n[LAGFX_A64_SKT_COUNT] = { "tex_disabled", "sampler_table", "sampler_default", "prepare_sampled", "obj_not_2d_colour", "mv_refused", "mv_alias_bind", "mv_device", "linear_or_surr", "view_null", "rw_same_tex", "mv_alias_sampled", "mv_alias_stored", "skip_kernel_diag", "fmt53_type" };
    return why >= 0 && why < LAGFX_A64_SKT_COUNT ? n[why] : "?";
}
#define SKT(why, bi, tref, o) do { skt_note(p, (why), k->task, st, kn, (bi), (tref), (o), nts); cc_skipbind(k, kn, (why), (bi), (tref), (o)); } while (0)

bool lagfx_a64_cmp_enabled(void) {
    const char *e = getenv("LAGFX_ARM64_COMPUTE");
    return e && e[0] == '1' && !e[1];
}
bool lagfx_a64_cmp_tex_enabled(void) {
    const char *e = getenv("LAGFX_ARM64_COMPUTE_TEX");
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
    case LAGFX_A64_CMP_TAG_SET_BUFFER_OFFSET:   /* {u32 index, u64 offset}: Apple's host (devices/pvg_metal.m, case 207) calls setBufferOffset:U64(4) atIndex:U32(0) */
        if (n < 12u) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        o->index = lagfx_le32(rec), o->offset = lagfx_le64(rec + 4), o->kind = LAGFX_A64_CMP_REC_SET_BUFFER_OFFSET;
        if (o->index >= LAGFX_A64_CMP_MAX_SLOTS) { o->kind = LAGFX_A64_CMP_REC_BAD; return false; }
        return true;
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
    case 216:   /* 0xd8 setImageblockWidth:height: {u32 width, u32 height}. Apple's host applies it only when the record has 8 bytes and both values are 1..256, and skips it silently otherwise: the same here */
        if (n < 8u) { o->kind = LAGFX_A64_CMP_REC_IGNORED; return true; }
        o->ib_w = lagfx_le32(rec), o->ib_h = lagfx_le32(rec + 4);
        o->kind = (o->ib_w && o->ib_h && o->ib_w <= 256u && o->ib_h <= 256u) ? LAGFX_A64_CMP_REC_IMAGEBLOCK : LAGFX_A64_CMP_REC_IGNORED;
        return true;
    case 212: case 213: case 214: case 215: case 227:   /* 0xd4..0xd7 fences / barriers, 0xe3 */
        o->kind = LAGFX_A64_CMP_REC_IGNORED; return true;
    /* STAY TAINTS (checked, see docs/agx-tag-correspondence.md): Apple's host skips 205 / 210 / 217 / 218 ("compute command N skipped") and goes on, but ignoring is only right when the record cannot change a
     * kernel's result, and for these four that is NOT established by any source: 209 (stage-in region) and 210 (its indirect form {u32 buffer ref, u64 offset}, henge docs/research/oss-opcodes.md 2.4) feed a
     * stage_in kernel, which is not translated here; 205 sits between the sampler (204) and texture (206) tables and 217 / 218 have no documented layout or meaning. A dispatch after an unknown state change
     * stays skipped (counted skip_bad_rec) rather than run with state the guest meant to differ. */
    case 205: case 209: case 210: case 217: case 218:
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
        if (!ok) { CNTC(p, rec_bad); CLS(p, 2, tag); if (r.kind == LAGFX_A64_CMP_REC_BAD && (tag == LAGFX_A64_CMP_TAG_SET_BUFFERS || tag == LAGFX_A64_CMP_TAG_SET_BUFFER_OFFSET || tag == LAGFX_A64_CMP_TAG_SET_PIPELINE || tag == LAGFX_A64_CMP_TAG_AUX_A || tag == LAGFX_A64_CMP_TAG_AUX_B)) st->tainted = true; q += sz; continue; }
        if (r.assumed) CNTC(p, rec_assumed); else if (r.kind != LAGFX_A64_CMP_REC_IGNORED && r.kind != LAGFX_A64_CMP_REC_UNSUPPORTED && r.kind != LAGFX_A64_CMP_REC_TAINT) CNTC(p, rec_known);
        switch (r.kind) {
        case LAGFX_A64_CMP_REC_SET_BUFFERS:
            for (uint32_t i = 0; i < r.count; i++) { uint32_t ref; uint64_t off; lagfx_a64_cmp_buffers_entry(&r, i, &ref, &off); st->buf[r.first + i].bound = ref != 0u, st->buf[r.first + i].ref = ref, st->buf[r.first + i].off = off; }
            break;
        case LAGFX_A64_CMP_REC_SET_BUFFER_OFFSET:   /* a buffer that is not bound has nothing to move: Apple's host calls Metal with it, here it is simply dropped */
            if (st->buf[r.index].bound) st->buf[r.index].off = r.offset;
            else CNTC(p, rec_ignored);
            break;
        case LAGFX_A64_CMP_REC_AUX_TABLE:
            for (uint32_t i = 0; i < r.count; i++) { const uint8_t *e = r.entries + 4u * i; st->aux[r.table][r.first + i].set = true, st->aux[r.table][r.first + i].ref = lagfx_le32(e); }
            CNTC(p, rec_aux);
            break;
        case LAGFX_A64_CMP_REC_SET_PIPELINE: st->have_pipe = true, st->pipe_ref = r.ref; break;
        case LAGFX_A64_CMP_REC_TGMEM: st->tg[r.index].set = true, st->tg[r.index].len = r.length; break;
        case LAGFX_A64_CMP_REC_DESCRIPTOR: st->dispatch_type = r.dispatch_type; break;
        case LAGFX_A64_CMP_REC_IMAGEBLOCK: st->imageblock_w = r.ib_w, st->imageblock_h = r.ib_h; break;
        case LAGFX_A64_CMP_REC_IGNORED: CNTC(p, rec_ignored); break;
        case LAGFX_A64_CMP_REC_TAINT: CNTC(p, rec_unsupported); CLS(p, 1, tag); st->tainted = true; break;
        case LAGFX_A64_CMP_REC_UNSUPPORTED: CNTC(p, rec_unsupported); CLS(p, 0, tag); break;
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
#include "../air2spv/constexpr_sampler.h"
#include "../vulkan/sampler_cache.h"
#include "arm64_sampler.h"
#include "arm64_ccap.h"

#define KCACHE 8u
#define PCACHE 16u
typedef struct { bool used, dead; uint32_t task, ref; uint64_t dep; bool dep_ok; lagfx_a64_cmp_kernel_t k; } kcache_t;   /* dep: stamp of what the kernel was resolved from (pipeline entry + descriptor + function-ref entries); diagnostic only, never used for the lookup */
typedef struct { lagfx_a64_cmp_kernel_t *k; uint64_t kgen; uint32_t local[3]; uint32_t tgkey[LAGFX_A64_CMP_MAX_SLOTS]; uint32_t ntg; lagfx_cx_pipe_t *pipe; } pcache_t;
#define SCACHE 64u
typedef struct { bool used, unnorm; uint32_t key[3]; VkSampler s; } scache_t;   /* key = the three sampler-state words the decoder reads: state, lod min, lod max */
struct lagfx_a64_cmp {
    scache_t sc[SCACHE]; struct lagfx_vk_state *vk;
    lagfx_a64_cmp_resolver_t resolver; void *rctx;
    kcache_t kc[KCACHE]; uint32_t kn; uint64_t kgen_ctr;   /* kn = slots in use or freed (a freed slot has used == false and is reused first) */
    pcache_t pc[PCACHE]; uint32_t pn;
    lagfx_cx_pipe_t **ret; uint32_t nret, capret, test_fail_retire_alloc; uint64_t destroyed;   /* VkPipelines of replaced / dropped kernels: destroyed only at flush (no exec records or is in flight), never while a command buffer may reference them */
};

lagfx_a64_cmp_t *lagfx_a64_cmp_new(struct lagfx_vk_state *vk) {
    if (!vk) return NULL;
    lagfx_a64_cmp_t *c = calloc(1, sizeof *c);
    if (c) c->vk = vk, c->resolver = lagfx_a64_cmp_resolve_default;
    return c;
}
static void drop_pipes(lagfx_a64_cmp_t *c, const lagfx_a64_cmp_kernel_t *only) {   /* only == NULL: the cache is being freed (device idle): destroy now */
    uint32_t w = 0;
    for (uint32_t i = 0; i < c->pn; i++) {
        if (!only || c->pc[i].k == only) lagfx_cx_pipe_destroy(c->pc[i].pipe); else c->pc[w++] = c->pc[i];
    }
    c->pn = w;
}
/* A kernel of the cache is replaced or dropped: its cached pipelines leave the lookup at once (matched by kernel pointer AND generation) but are destroyed only later (VUID-vkDestroyPipeline-pipeline-00765). */
static bool retire_pipes(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, const lagfx_a64_cmp_kernel_t *k) {
    uint32_t m = 0;
    for (uint32_t i = 0; i < c->pn; i++) if (c->pc[i].k == k && c->pc[i].kgen == k->gen) m++;
    if (m && c->test_fail_retire_alloc) { c->test_fail_retire_alloc--; return false; }   /* tests: simulated allocation failure */
    if (c->nret + m > c->capret) {   /* reserve first: on failure nothing has moved and the cache still owns every pipeline (the replacement is refused) */
        uint32_t nc = c->capret ? c->capret : 16u; while (nc < c->nret + m) nc *= 2u;
        lagfx_cx_pipe_t **n = realloc(c->ret, nc * sizeof *n);
        if (!n) return false;
        c->ret = n, c->capret = nc;
    }
    uint32_t w = 0;
    for (uint32_t i = 0; i < c->pn; i++) {
        if (c->pc[i].k == k && c->pc[i].kgen == k->gen) { c->ret[c->nret++] = c->pc[i].pipe; CNTC(p, kc_retired_pipes); }
        else c->pc[w++] = c->pc[i];
    }
    c->pn = w;
    return true;
}
static bool kslot_clear(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, uint32_t i) {   /* false: the parking list could not grow; the slot is left untouched */
    if (!retire_pipes(c, p, &c->kc[i].k)) { CNTC(p, kc_retire_failed); return false; }
    free(c->kc[i].k.spv);
    memset(&c->kc[i], 0, sizeof c->kc[i]);   /* used = false, spv = NULL: the slot is reused before a new one is taken */
    return true;
}
void lagfx_a64_cmp_free(lagfx_a64_cmp_t *c) {
    if (!c) return;
    drop_pipes(c, NULL);
    for (uint32_t i = 0; i < c->nret; i++) lagfx_cx_pipe_destroy(c->ret[i]);
    free(c->ret);
    for (uint32_t i = 0; i < SCACHE; i++) if (c->sc[i].used && c->sc[i].s != VK_NULL_HANDLE && c->vk && c->vk->device) vkDestroySampler(c->vk->device, c->sc[i].s, NULL);
    for (uint32_t i = 0; i < c->kn; i++) if (c->kc[i].used) free(c->kc[i].k.spv);   /* a refused slot owns nothing */
    free(c);
}
void lagfx_a64_cmp_flush(lagfx_a64_cmp_t *c) {
    if (!c) return;
    for (uint32_t i = 0; i < c->kn; i++) if (c->kc[i].used && c->kc[i].dead) {   /* logically dropped earlier but not parkable then: nothing is recorded or in flight now */
        drop_pipes(c, &c->kc[i].k); free(c->kc[i].k.spv); memset(&c->kc[i], 0, sizeof c->kc[i]);
    }
    for (uint32_t i = 0; i < c->pn; i++) lagfx_cx_recycle(c->pc[i].pipe);
    c->destroyed += c->nret;
    for (uint32_t i = 0; i < c->nret; i++) lagfx_cx_pipe_destroy(c->ret[i]);   /* nothing recorded or in flight any more (the caller's contract) */
    c->nret = 0;
}
void lagfx_a64_cmp_test_fail_retire(lagfx_a64_cmp_t *c, uint32_t n) { if (c) c->test_fail_retire_alloc = n; }
void lagfx_a64_cmp_test_counts(const lagfx_a64_cmp_t *c, uint32_t *pending, uint64_t *destroyed) { if (pending) *pending = c ? c->nret : 0; if (destroyed) *destroyed = c ? c->destroyed : 0; }
void lagfx_a64_cmp_drop_task(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, uint32_t task_id) {
    if (!c) return;
    for (uint32_t i = 0; i < c->kn; i++) if (c->kc[i].used && !c->kc[i].dead && c->kc[i].task == task_id) {
        if (!kslot_clear(c, p, i)) c->kc[i].dead = true;   /* cannot park its pipelines now: invalid for every lookup at once, kept (with its pipelines) until the flush */
        CNTC(p, kc_task_dropped);
    }
}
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

/* Set by the default resolver for the kernel it resolved last on this thread: it has an `air.imageblock` argument (Metal imageblock memory, tag 216 sizes it). kernel_get reads it
 * (a custom resolver leaves it 0). The translator has NO compute imageblock memory, so such a kernel is refused (explicitly, counted, logged), never run with undefined memory. */
static _Thread_local bool t_resolved_imageblock;
void lagfx_a64_cmp_resolver_note_imageblock(void) { t_resolved_imageblock = true; }
bool lagfx_a64_cmp_kernel_keys_imageblock(const lagfx_stage_keys_t *k) {
    if (!k) return false;
    for (uint32_t i = 0; i < k->n; i++) if (!strcmp(k->key[i], "air.imageblock")) return true;
    return false;
}

/* default resolver: ASSUMED descriptor shape (see header) */
bool lagfx_a64_cmp_resolve_default(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, lagfx_a64_cmp_kernel_t *out) {
    (void)ctx;
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    struct lagfx_vk_state *vk = dev ? dev->vk : NULL;
    uint32_t e[3], len = 0, full = 0;
    t_resolved_imageblock = false;
    if (!vk || !vk->initialized || !lagfx_a64_objects_read_entry(p, task, ref, e) || (e[0] & 0xffu) != LAGFX_A64_OBJ_SERIALIZED) return false;
    uint8_t *blob = lagfx_a64_read_payload(p, task, e, &len, &full);
    if (!blob) return false;
    lagfx_a64_pdesc_t d; lagfx_a64_fnctx_t fc = { p, task };
    uint8_t *spv = NULL; size_t spv_n = 0; lagfx_air_arg_binding_t ab[16]; size_t nab = 0; bool found = false;
    char fname[64] = ""; uint64_t lib_h = 0;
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
                    if (lagfx_air2spv_translate_module(m, &spv, &spv_n) == LAGFX_OK && spv && spv_n) {
                        nab = lagfx_air_arg_bindings(m, ab, 16); if (nab > 16u) nab = 16u; found = true;
                        snprintf(fname, sizeof fname, "%.63s", fn[k].name); lib_h = lagfx_a64_hash64(lib, ll);
                        lagfx_stage_keys_t sk;
                        if (lagfx_air_stage_keys(m, false, &sk) && lagfx_a64_cmp_kernel_keys_imageblock(&sk)) lagfx_a64_cmp_resolver_note_imageblock();
                    }
                    else { free(spv); spv = NULL; }
                    lagfx_air_module_free(m);
                }
            free(lib);
        }
    }
    uint64_t h = lagfx_a64_hash64(blob, len);
    free(blob);
    if (!found) return false;
    if (!lagfx_a64_cmp_kernel_finish(vk, spv, spv_n, ab, nab, out)) { free(spv); return false; }
    out->blob_hash = h;
    snprintf(out->fn_name, sizeof out->fn_name, "%s", fname), out->lib_hash = lib_h;
    return true;
}

/* spv (malloc'd; ownership moves into *out on success only) + the arg metadata -> a kernel record: binding map (a storage image needs LAGFX_ARM64_COMPUTE_TEX=1 and the device's
 * unformatted-store feature), entry name. A kernel whose resource has no Metal argument (a tile kernel's imageblock image) fails the map: it cannot be fed by a compute segment. */
bool lagfx_a64_cmp_kernel_finish(struct lagfx_vk_state *vk, uint8_t *spv, size_t spv_n, const lagfx_air_arg_binding_t *ab, size_t nab, lagfx_a64_cmp_kernel_t *out) {
    memset(out, 0, sizeof *out);
    int why = 0;
    const bool simg = lagfx_a64_cmp_tex_enabled() && vk && vk->have_storage_img_write;
    if (lagfx_a64_map_stage_bindings(spv, spv_n, 2, ab, nab, false, simg, out->bind, &out->n_bind, &why) != LAGFX_A64_MAP_OK) return false;
    if (!spv_entry(spv, spv_n, out->entry, sizeof out->entry)) strcpy(out->entry, "main");
    out->spv = spv, out->spv_len = spv_n;
    out->spv_hash = lagfx_a64_hash64(spv, spv_n);
    return true;
}

/* every refused kernel says why, once per (task, ref) up to 16 lines (a refusal repeats for every segment: 204 on the S26 21:27 run, silently) */
static void reject_log(uint32_t task, uint32_t ref, const char *why, int kind) {
    static uint32_t seen[16][2]; static int n; static uint64_t total;
    total++;
    for (int i = 0; i < n; i++) if (seen[i][0] == task && seen[i][1] == ref) return;
    if (n < 16) { seen[n][0] = task; seen[n][1] = ref; n++;
        LAGFX_LOG("g7-gpu-compute-reject: task=%u kernel_ref=%u compute_tex=%s binding_kind=%d reason=%s (refusals so far %llu)", task, ref, lagfx_a64_cmp_tex_enabled() ? "ON" : "OFF", kind, why, (unsigned long long)total); }
}


/* A stamp of everything a cached kernel is resolved from: the task's address space (root page, object table address), the pipeline's 12-byte entry and descriptor bytes, and for every function ref
 * the descriptor names its entry, its payload and (default; LAGFX_KCACHE_VERIFY_LIB=0 turns it off) the library bytes. The guest reuses refs (S26 20261217-025725-013: one ref was a pipeline, a texture
 * and a pipeline again), so (task, ref) alone does not identify a kernel. False = the stamp cannot be computed (pipeline entry / payload / descriptor unreadable): never treated as a match.
 * A function ref that cannot be read is part of the identity (a fixed marker), so it does not make the stamp unknowable; when it becomes readable the stamp changes. */
static bool kernel_dep_stamp(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint64_t *out) {
    uint32_t e[3], len = 0, full = 0;
    if (!lagfx_a64_objects_read_entry(p, task, ref, e)) return false;
    uint8_t *blob = lagfx_a64_read_payload(p, task, e, &len, &full);
    if (!blob) return false;
    uint64_t h = lagfx_a64_hash64(e, sizeof e) ^ (lagfx_a64_hash64(blob, len) * 0x9E3779B97F4A7C15ull);
    h = h * 1099511628211ull ^ task->root_page_pfn; h = h * 1099511628211ull ^ task->objects_addr;
    lagfx_a64_pdesc_t d; lagfx_a64_fnctx_t fc = { p, task };
    if (!lagfx_a64_pdesc_decode(blob, len, lagfx_a64_is_function_ref, &fc, &d)) { free(blob); return false; }
    const uint32_t *refs = d.nrefs ? d.refs : d.scan; uint32_t nr = d.nrefs ? d.nrefs : d.nscan;
    const char *ve = getenv("LAGFX_KCACHE_VERIFY_LIB"); const bool lib = !(ve && ve[0] == '0');
    for (uint32_t i = 0; i < nr; i++) {
        uint32_t fe[3];
        const bool must = d.nrefs != 0;   /* refs the descriptor names itself decide the kernel; scanned candidates may be unrelated numbers */
        if (!lagfx_a64_objects_read_entry(p, task, refs[i], fe)) { if (must) { free(blob); return false; } h = h * 1099511628211ull ^ 0xBADF00Dull; continue; }
        h = h * 1099511628211ull ^ lagfx_a64_hash64(fe, sizeof fe);
        uint32_t fl = 0, ff = 0; uint8_t *fb = lagfx_a64_read_payload(p, task, fe, &fl, &ff);   /* the function object's payload (library address / size) is what changes when the ref is reused */
        if (!fb && must) { free(blob); return false; }
        h = h * 1099511628211ull ^ (fb ? lagfx_a64_hash64(fb, fl) : 0xBADF00Eull); free(fb);
        if (lib) { uint32_t ll = 0; uint8_t *lb = lagfx_a64_read_function_lib(p, task, refs[i], &ll, NULL); if (!lb && must) { free(blob); return false; }
            h = h * 1099511628211ull ^ (lb ? lagfx_a64_hash64(lb, ll) : 0xBADF00Full); free(lb); }
    }
    free(blob);
    *out = h; return true;
}

static lagfx_a64_cmp_kernel_t *kernel_get(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint32_t ib_w, uint32_t ib_h) {
    uint64_t now = 0; const bool known = kernel_dep_stamp(p, task, ref, &now);
    kcache_t *s = NULL; bool replaced = false;
    for (uint32_t i = 0; i < c->kn; i++) if (c->kc[i].used && !c->kc[i].dead && c->kc[i].task == task->id && c->kc[i].ref == ref) {
        if (known && c->kc[i].dep_ok && now == c->kc[i].dep) return &c->kc[i].k;   /* the same pipeline, descriptor and libraries it was resolved from */
        static _Atomic uint32_t lines;
        if (atomic_fetch_add(&lines, 1u) < 8u)
            LAGFX_LOG("g7-gpu-compute-kcache-%s: task=%u pipe_ref=%u cached(air_blob=%016llx lib=%016llx spv=%016llx) dep_then=%016llx dep_now=%016llx: the cached kernel is dropped and the pipeline re-resolved in the same slot",
                      known ? "stale" : "unverifiable", task->id, ref, (unsigned long long)c->kc[i].k.blob_hash, (unsigned long long)c->kc[i].k.lib_hash, (unsigned long long)c->kc[i].k.spv_hash,
                      (unsigned long long)c->kc[i].dep, (unsigned long long)now);
        if (known) CNTC(p, kc_stale); else CNTC(p, kc_unverifiable);
        if (!kslot_clear(c, p, i)) { CNTC(p, pipe_failed); return NULL; }   /* cannot park the old pipelines: keep owning them, refuse (the old kernel is NOT used either) */
        CNTC(p, kc_reresolve_attempted); replaced = true;
        break;
    }
    for (uint32_t i = 0; i < c->kn && !s; i++) if (!c->kc[i].used) s = &c->kc[i];
    if (!s) {
        if (c->kn == KCACHE) { CNTC(p, pipe_failed); CNTC(p, kc_full); return NULL; }   /* full: refused, never evicting a kernel that is still valid */
        s = &c->kc[c->kn++];
    }
    memset(s, 0, sizeof *s);
    t_resolved_imageblock = false;
    bool resolved = c->resolver(c->rctx, p, task, ref, &s->k) && s->k.spv;
    #define REFUSE_SLOT() do { free(s->k.spv); memset(s, 0, sizeof *s); } while (0)   /* a refused kernel never stays in a slot (no dangling spv for lagfx_a64_cmp_free) */
    if (t_resolved_imageblock) {   /* needs imageblock memory the translator cannot provide: refuse, whether or not the binding map also failed */
        REFUSE_SLOT();
        t_resolved_imageblock = false;
        if (replaced) CNTC(p, kc_reresolve_failed);
        CNTC(p, pipe_failed); CNTC(p, pipe_imageblock);
        char why[200]; snprintf(why, sizeof why, "kernel has an air.imageblock argument: no compute imageblock memory in the translator (tag 216 imageblock %ux%u, 0 = never set); refused, not run with undefined memory", ib_w, ib_h);
        reject_log(task->id, ref, why, 0);
        return NULL;
    }
    if (!resolved) { REFUSE_SLOT(); CNTC(p, pipe_failed); if (replaced) CNTC(p, kc_reresolve_failed); reject_log(task->id, ref, "resolver/translate/binding-map failed (no kernel from the metallib, air2spv failure, or a resource with no Metal argument)", 0); return NULL; }
    for (uint32_t i = 0; i < s->k.n_bind; i++) {   /* buffers always; images / samplers / storage images only with LAGFX_ARM64_COMPUTE_TEX=1 (checked again at every dispatch, the cache outlives the variable) */
        uint8_t kd = s->k.bind[i].kind;
        bool ok = kd == LAGFX_A64_BIND_BUFFER || (lagfx_a64_cmp_tex_enabled() && (kd == LAGFX_A64_BIND_IMAGE || kd == LAGFX_A64_BIND_SAMPLER || kd == LAGFX_A64_BIND_STORAGE_IMAGE));
        if (!ok) { REFUSE_SLOT(); CNTC(p, pipe_failed); if (replaced) CNTC(p, kc_reresolve_failed); reject_log(task->id, ref, "kernel has image / sampler / storage-image bindings but LAGFX_ARM64_COMPUTE_TEX is not 1", kd); return NULL; }
    }
    s->used = true, s->task = task->id, s->ref = ref, s->dep = now, s->dep_ok = known; s->k.gen = ++c->kgen_ctr;
    if (replaced) CNTC(p, kc_reresolved);
    CNTC(p, pipes);
    {   /* kernel identity, once per (task, ref): is the same function behind different pipe refs? (logging only; the AIR function blob hash and metallib hash come from the resolver; fn_name is empty when the resolver did not set it) */
        char kl[420]; int o = snprintf(kl, sizeof kl, "g7-gpu-compute-kernel: task=%u pipe_ref=%u fn=%s entry=%s air_blob_hash=%016llx lib_hash=%016llx spv_hash=%016llx spv_bytes=%zu n_bind=%u binds=[",
                                       task->id, ref, s->k.fn_name[0] ? s->k.fn_name : "-", s->k.entry, (unsigned long long)s->k.blob_hash, (unsigned long long)s->k.lib_hash, (unsigned long long)s->k.spv_hash, s->k.spv_len, s->k.n_bind);
        for (uint32_t i = 0; i < s->k.n_bind && (size_t)o < sizeof kl - 24; i++) o += snprintf(kl + o, sizeof kl - (size_t)o, "%s%u:%s", i ? "," : "", (unsigned)s->k.bind[i].binding, s->k.bind[i].kind == LAGFX_A64_BIND_BUFFER ? "buf" : s->k.bind[i].kind == LAGFX_A64_BIND_IMAGE ? "tex" : s->k.bind[i].kind == LAGFX_A64_BIND_SAMPLER ? "smp" : "simg");
        snprintf(kl + o, sizeof kl - (size_t)o, "]");   /* threadgroup size / specialisation (the local size) are per dispatch and per pipeline cache entry: see g7-gpu-compute-pipe-local */
        LAGFX_LOG("%s", kl);
        {   /* opt-in (host analysis): LAGFX_DUMP_COMPUTE_SPV=<existing dir> writes the translated SPIR-V once per spv_hash; no guest data, default OFF */
            const char *dd = getenv("LAGFX_DUMP_COMPUTE_SPV");
            if (dd && dd[0] && s->k.spv && s->k.spv_len) {
                char fp[512]; snprintf(fp, sizeof fp, "%s/compute_%016llx.spv", dd, (unsigned long long)s->k.spv_hash);
                FILE *f = fopen(fp, "wb"); if (f) { fwrite(s->k.spv, 1, s->k.spv_len, f); fclose(f); }
            }
        }
    }
    return &s->k;
}

typedef struct {
    lagfx_a64_cmp_t *c; lagfx_protocol_t *p; lagfx_a64_rexec_t *x; const lagfx_task_entry_t *task;
    /* compute dispatch capture (LAGFX_ARM64_DUMP_COMPUTE, arm64_ccap.c; observation only): the per-dispatch state, reset by do_dispatch */
    lagfx_a64_ccap_t *cc; int cd; bool cc_pre, cc_obs[LAGFX_A64_MAX_BINDINGS]; uint64_t cc_skip0[10], cc_why0[LAGFX_A64_SKT_COUNT]; 
} dctx_t;

static VkDescriptorType bind_type(uint8_t kind) {
    return kind == LAGFX_A64_BIND_IMAGE ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : kind == LAGFX_A64_BIND_SAMPLER ? VK_DESCRIPTOR_TYPE_SAMPLER :
           kind == LAGFX_A64_BIND_STORAGE_IMAGE ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
}

/* ---- runtime sampler table (tag 204) ----
 * ASSUMPTIONS (nothing here is device-verified): tag 204 = {u32 first, u32 count, count x u32 ref} indexed by the Metal sampler index (device census: 20 B, payload 0,1,2; the
 * capture lists that ref as a sampler); the ref names a serialized object (entry type LAGFX_A64_OBJ_SERIALIZED) whose payload starts with u32 tag 3 and is decoded by
 * lagfx_a64_sampler_decode_ex (arm64_sampler.h: state word bit 31 = normalized coordinates, [1:0] min / [3:2] mag filter 0 nearest 1 linear, [10:8] / [14:12] address S / T,
 * 0 clamp to edge, 1 mirror clamp to edge, 2 repeat, 3 mirror repeat, 4 / 5 clamp to zero / border; every position is INFER). A VkSampler per distinct (state, lod min, lod max). A
 * sampler that is not in the table, or whose object cannot be read / is not a tag-3 payload, is replaced by the DEFAULT sampler (linear, clamp to edge, normalized) and counted in
 * lagfx_a64_cmp_sampler_stats(): the dispatch still runs, with a state that is NOT the guest's. */
static lagfx_a64_cmp_sampler_stats_t g_sstat;
const lagfx_a64_cmp_sampler_stats_t *lagfx_a64_cmp_sampler_stats(void) { return &g_sstat; }
void lagfx_a64_cmp_sampler_stats_reset(void) { memset(&g_sstat, 0, sizeof g_sstat); }


static void samp_observe_table(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, const lagfx_task_entry_t *task, const lagfx_a64_cmp_state_t *st, int mi, lagfx_a64_ccap_samp_t *o);
static void samp_obs_from_state(lagfx_a64_ccap_samp_t *o, const lagfx_sampler_state_t *ss);
/* ---- compute dispatch capture glue (observation only; every function is a no-op unless LAGFX_ARM64_DUMP_COMPUTE selected this dispatch) ---- */
static void cc_begin(dctx_t *k, const lagfx_a64_cmp_kernel_t *kn, const lagfx_a64_cmp_state_t *st, const lagfx_a64_cmp_rec_t *d) {
    k->cc = NULL, k->cd = -1, k->cc_pre = false; memset(k->cc_obs, 0, sizeof k->cc_obs);
    if (!lagfx_a64_ccap_mode(NULL, 0)) return;
    k->cc = lagfx_a64_ccap_exec(k->p, k->x, k->task->id, kn->entry, kn->fn_name);
    if (!k->cc) return;
    lagfx_a64_ccap_kernel_t ck; memset(&ck, 0, sizeof ck);
    ck.entry = kn->entry, ck.fn = kn->fn_name, ck.spv_hash = kn->spv_hash, ck.blob_hash = kn->blob_hash, ck.lib_hash = kn->lib_hash, ck.pipe_ref = st->pipe_ref, ck.task = k->task->id, ck.dispatch_type = st->dispatch_type, ck.threads = d->threads;
    for (int i = 0; i < 3; i++) ck.n[i] = d->n[i], ck.tg[i] = d->tg[i];
    k->cd = lagfx_a64_ccap_begin(k->cc, &ck);
    const __typeof__(CMP(k->p)) *C = &CMP(k->p);
    const uint64_t s0[10] = { C->skip_no_pipe, C->skip_unbound, C->skip_unaligned, C->skip_local, C->skip_nonuniform, C->skip_tgmem, C->skip_pipe_build, C->skip_desc, C->skip_bad_rec, C->pipe_failed };
    memcpy(k->cc_skip0, s0, sizeof s0), memcpy(k->cc_why0, C->skip_tex_why, sizeof k->cc_why0 < sizeof C->skip_tex_why ? sizeof k->cc_why0 : sizeof C->skip_tex_why);
}
static void cc_obs_tex(dctx_t *k, const lagfx_a64_cmp_kernel_t *kn, int bi, uint32_t tref, lagfx_a64_obj_t *o, int role) {
    if (!k->cc || k->cd < 0 || bi < 0 || k->cc_obs[bi]) return;
    lagfx_a64_ccap_obs_tex(k->cc, k->cd, kn->bind[bi].binding, (uint32_t)kn->bind[bi].metal_index, tref, o, role, "");
    k->cc_obs[bi] = true;
}
/* a binding that made the dispatch skip (SKT): observe the texture it failed on, with the reason */
static void cc_skipbind(dctx_t *k, const lagfx_a64_cmp_kernel_t *kn, int why, int bi, uint32_t tref, lagfx_a64_obj_t *o) {
    if (!k->cc || k->cd < 0 || bi < 0 || !kn || (uint32_t)bi >= kn->n_bind || k->cc_obs[bi]) return;
    const uint8_t kd = kn->bind[bi].kind;
    if (kd != LAGFX_A64_BIND_IMAGE && kd != LAGFX_A64_BIND_STORAGE_IMAGE) return;
    lagfx_a64_ccap_obs_tex(k->cc, k->cd, kn->bind[bi].binding, (uint32_t)kn->bind[bi].metal_index, tref, o, LAGFX_A64_CCAP_ROLE_UNRESOLVED, lagfx_a64_cmp_skip_tex_name(why));
    k->cc_obs[bi] = true;
}
/* the dispatch is over (ran or skipped): describe every binding the executor did not reach from the encoder state alone (pure reads), take the snapshots of what it did resolve, close the record */
static void cc_finish(dctx_t *k, const lagfx_a64_cmp_state_t *st, bool ran) {
    if (!k->cc || k->cd < 0) return;
    lagfx_a64_cmp_kernel_t *kn = NULL;
    for (uint32_t i = 0; i < k->c->kn; i++) if (k->c->kc[i].task == k->task->id && k->c->kc[i].ref == st->pipe_ref) kn = &k->c->kc[i].k;
    char reason[64] = "ok";
    if (!ran) {
        const __typeof__(CMP(k->p)) *C = &CMP(k->p);
        const char *nm[10] = { "skip_no_pipe", "skip_unbound", "skip_unaligned", "skip_local", "skip_nonuniform", "skip_tgmem", "skip_pipe_build", "skip_desc", "skip_bad_rec", "pipe_failed" };
        const uint64_t s1[10] = { C->skip_no_pipe, C->skip_unbound, C->skip_unaligned, C->skip_local, C->skip_nonuniform, C->skip_tgmem, C->skip_pipe_build, C->skip_desc, C->skip_bad_rec, C->pipe_failed };
        snprintf(reason, sizeof reason, "skip_unknown");
        for (int i = 0; i < 10; i++) if (s1[i] != k->cc_skip0[i]) { snprintf(reason, sizeof reason, "%s", nm[i]); break; }
        for (int w = 0; w < LAGFX_A64_SKT_COUNT; w++) if (C->skip_tex_why[w] != k->cc_why0[w]) { snprintf(reason, sizeof reason, "skip_tex:%s", lagfx_a64_cmp_skip_tex_name(w)); if (w == LAGFX_A64_SKT_KERNEL_DIAG) snprintf(reason, sizeof reason, "skip_kernel_diag"); break; }
        for (uint32_t i = 0; kn && i < kn->n_bind; i++) {   /* bindings the executor never reached */
            if (k->cc_obs[i]) continue;
            const int mi = kn->bind[i].metal_index; const uint8_t kd = kn->bind[i].kind;
            if (kd == LAGFX_A64_BIND_SAMPLER) { lagfx_a64_ccap_samp_t so; if (kn->bind[i].cxs) { memset(&so, 0, sizeof so); so.source = LAGFX_A64_CCAP_SRC_CONSTEXPR; memcpy(so.raw, &kn->bind[i].cxs_raw, 8), so.nraw = so.raw_len = 8; } else samp_observe_table(k->c, k->p, k->task, st, mi, &so); lagfx_a64_ccap_obs_samp(k->cc, k->cd, kn->bind[i].binding, (uint32_t)(mi < 0 ? 0 : mi), &so); }
            else if (kd == LAGFX_A64_BIND_IMAGE || kd == LAGFX_A64_BIND_STORAGE_IMAGE) lagfx_a64_ccap_obs_tex(k->cc, k->cd, kn->bind[i].binding, (uint32_t)(mi < 0 ? 0 : mi), mi >= 0 && (uint32_t)mi < LAGFX_A64_CMP_MAX_SLOTS && st->aux[1][mi].set ? st->aux[1][mi].ref : 0u, NULL, LAGFX_A64_CCAP_ROLE_UNRESOLVED, "not_reached");
            else if (mi >= 0 && (uint32_t)mi < LAGFX_A64_CMP_MAX_SLOTS && st->buf[mi].bound) lagfx_a64_ccap_obs_buf(k->cc, k->cd, kn->bind[i].binding, (uint32_t)mi, st->buf[mi].ref, NULL, st->buf[mi].off, kn->bind[i].writable != 0, "not_reached");
            else lagfx_a64_ccap_obs_buf(k->cc, k->cd, kn->bind[i].binding, (uint32_t)(mi < 0 ? 0 : mi), 0u, NULL, 0u, kn->bind[i].writable != 0, "unbound");
        }
        if (!k->cc_pre) lagfx_a64_ccap_pre(k->cc, k->cd);   /* what was resolved before the skip still gets its bytes */
    }
    lagfx_a64_ccap_end(k->cc, k->cd, ran, reason);
    k->cc = NULL, k->cd = -1;
}
/* LAGFX_ARM64_COMPUTE_SKIP_KERNEL: one line the first time a kernel is switched off, then counts at 10 / 100 / 1000 (the counter is skip_tex_why[skip_kernel_diag]) */
static void skip_kernel_note(lagfx_protocol_t *p, const lagfx_a64_cmp_kernel_t *kn, const char *filter) {
    const uint64_t n = (p ? CMP(p).skip_tex_why[LAGFX_A64_SKT_KERNEL_DIAG] : 0u) + 1u;
    if (n == 1u || n == 10u || n == 100u || n == 1000u)
        LAGFX_LOG("g7-gpu-compute-skip-kernel: LAGFX_ARM64_COMPUTE_SKIP_KERNEL=%s switches off kernel %s (function %s): %llu dispatch(es) skipped on purpose (diagnostic; counted as skip_tex reason skip_kernel_diag; nothing else changes)",
                  filter, kn->entry, kn->fn_name[0] ? kn->fn_name : "?", (unsigned long long)n);
}

/* Observation only (the capture): the ci that lagfx_a64_sampler_decode_ex builds from the table payload b[0..n) -> the record fields. Pure. */
static void samp_obs_from_ci(lagfx_a64_ccap_samp_t *o, const VkSamplerCreateInfo *ci) {
    o->decoded = true, o->min_f = (uint32_t)ci->minFilter, o->mag_f = (uint32_t)ci->magFilter, o->mip_f = (uint32_t)ci->mipmapMode, o->addr_u = (uint32_t)ci->addressModeU, o->addr_v = (uint32_t)ci->addressModeV, o->addr_w = (uint32_t)ci->addressModeW;
    o->border = (uint32_t)ci->borderColor, o->unnorm = ci->unnormalizedCoordinates ? 1u : 0u, o->aniso = ci->anisotropyEnable ? (uint32_t)ci->maxAnisotropy : 0u, o->lod_min = ci->minLod, o->lod_max = ci->maxLod;
}
static void samp_obs_from_state(lagfx_a64_ccap_samp_t *o, const lagfx_sampler_state_t *ss) {
    o->decoded = true, o->min_f = (uint32_t)ss->min_filter, o->mag_f = (uint32_t)ss->mag_filter, o->mip_f = (uint32_t)ss->mip_mode, o->addr_u = (uint32_t)ss->addr_u, o->addr_v = (uint32_t)ss->addr_v, o->addr_w = (uint32_t)ss->addr_w;
    o->border = (uint32_t)ss->border, o->unnorm = ss->unnormalized ? 1u : 0u, o->aniso = ss->max_anisotropy > 1.0f ? (uint32_t)ss->max_anisotropy : 0u, o->lod_min = ss->lod_min, o->lod_max = ss->lod_max;
}
/* The table entry of Metal sampler index mi as the executor would read it, WITHOUT creating anything or counting (pure reads): source / ref / raw payload bytes / decoded state. */
static void samp_observe_table(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, const lagfx_task_entry_t *task, const lagfx_a64_cmp_state_t *st, int mi, lagfx_a64_ccap_samp_t *o) {
    memset(o, 0, sizeof *o);
    o->source = LAGFX_A64_CCAP_SRC_DEFAULT_UNSET;
    if (mi < 0 || (uint32_t)mi >= LAGFX_A64_CMP_MAX_SLOTS || !st->aux[0][mi].set) return;
    o->table_ref = st->aux[0][mi].ref;
    o->source = LAGFX_A64_CCAP_SRC_DEFAULT_UNREADABLE;
    uint32_t e[3], len = 0, full = 0;
    if (!lagfx_a64_objects_read_entry(p, task, o->table_ref, e) || (e[0] & 0xffu) != LAGFX_A64_OBJ_SERIALIZED || (e[0] >> 8) < 20u) return;
    uint8_t *d = lagfx_a64_read_payload(p, task, e, &len, &full);
    if (!d) return;
    o->raw_len = len, o->nraw = len < sizeof o->raw ? len : (uint32_t)sizeof o->raw; memcpy(o->raw, d, o->nraw);
    free(d);
    if (len < 20u || lagfx_le32(o->raw) != 3u) return;
    VkSamplerCreateInfo ci;
    (void)lagfx_a64_sampler_decode_ex(o->raw, o->nraw, c->vk->have_sampler_anisotropy, c->vk->phys_props.limits.maxSamplerAnisotropy, c->vk->have_sampler_mirror_clamp, &ci);
    samp_obs_from_ci(o, &ci);
    o->source = LAGFX_A64_CCAP_SRC_TABLE;
}

/* *out = the sampler of Metal sampler index mi (VK_NULL_HANDLE = use the default one), *unnorm = it samples unnormalized (texel) coordinates. false = Vulkan refused to create one. */
static bool table_sampler(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, const lagfx_task_entry_t *task, const lagfx_a64_cmp_state_t *st, int mi, VkSampler *out, bool *unnorm) {
    struct lagfx_vk_state *vk = c->vk;
    *out = VK_NULL_HANDLE; *unnorm = false;
    if (mi < 0 || (uint32_t)mi >= LAGFX_A64_CMP_MAX_SLOTS || !st->aux[0][mi].set) { g_sstat.default_unset++; return true; }
    uint32_t e[3], len = 0, full = 0;
    if (!lagfx_a64_objects_read_entry(p, task, st->aux[0][mi].ref, e) || (e[0] & 0xffu) != LAGFX_A64_OBJ_SERIALIZED || (e[0] >> 8) < 20u) { g_sstat.default_unreadable++; return true; }
    uint8_t *d = lagfx_a64_read_payload(p, task, e, &len, &full);
    if (!d || len < 20u || lagfx_le32(d) != 3u) { free(d); g_sstat.default_unreadable++; return true; }
    uint8_t b[32]; memset(b, 0, sizeof b); memcpy(b, d, len < sizeof b ? len : sizeof b);
    uint32_t n = len < sizeof b ? len : (uint32_t)sizeof b; free(d);
    uint32_t key[3] = { lagfx_le32(b + 12), n >= 24u ? lagfx_le32(b + 20) : 0u, n >= 28u ? lagfx_le32(b + 24) : 0x7f7fffffu };
    for (uint32_t i = 0; i < SCACHE; i++) if (c->sc[i].used && !memcmp(c->sc[i].key, key, sizeof key)) { *out = c->sc[i].s; *unnorm = c->sc[i].unnorm; g_sstat.table_binds++; return true; }
    uint32_t slot = 0; while (slot < SCACHE && c->sc[slot].used) slot++;
    if (slot == SCACHE) { g_sstat.cache_full++; return true; }   /* never evicting a sampler a recorded descriptor set may use: the default one */
    VkSamplerCreateInfo ci;
    uint32_t sf = lagfx_a64_sampler_decode_ex(b, n, vk->have_sampler_anisotropy, vk->phys_props.limits.maxSamplerAnisotropy, vk->have_sampler_mirror_clamp, &ci);
    VkSampler s = VK_NULL_HANDLE;
    if (vkCreateSampler(vk->device, &ci, NULL, &s) != VK_SUCCESS) return false;
    c->sc[slot] = (scache_t){ true, (sf & LAGFX_A64_SAMP_UNNORM_APPLIED) != 0, { key[0], key[1], key[2] }, s };
    g_sstat.samplers_created++;
    if (c->sc[slot].unnorm) g_sstat.unnormalized++;
    *out = s; *unnorm = c->sc[slot].unnorm; g_sstat.table_binds++;
    return true;
}

static bool do_dispatch_core(void *vctx, const lagfx_a64_cmp_state_t *st, const lagfx_a64_cmp_rec_t *d) {
    dctx_t *k = vctx; lagfx_a64_cmp_t *c = k->c; lagfx_protocol_t *p = k->p; struct lagfx_vk_state *vk = c->vk;
    const VkPhysicalDeviceLimits *lim = &vk->phys_props.limits;
    lagfx_a64_cmp_kernel_t *kn = kernel_get(c, p, k->task, st->pipe_ref, st->imageblock_w, st->imageblock_h);
    if (!kn) { CNTC(p, skip_no_pipe); return false; }
    uint32_t nts = 0;   /* runtime-table samplers resolved so far (skip observation only) */
    cc_begin(k, kn, st, d);   /* compute dispatch capture (default off): records what this dispatch was given, whether it runs or not */
    {   /* LAGFX_ARM64_COMPUTE_SKIP_KERNEL=<substring> (diagnostic, default unset): this kernel's dispatches are skipped on purpose and counted */
        char skf[64];
        if (lagfx_a64_cmp_skip_kernel_match(kn->entry, kn->fn_name, skf, sizeof skf)) {
            skip_kernel_note(p, kn, skf);
            SKT(LAGFX_A64_SKT_KERNEL_DIAG, -1, 0u, NULL);
            return false;
        }
    }
    if (!lagfx_a64_cmp_tex_enabled()) for (uint32_t i = 0; i < kn->n_bind; i++) if (kn->bind[i].kind != LAGFX_A64_BIND_BUFFER) { SKT(LAGFX_A64_SKT_TEX_DISABLED, (int)i, 0u, NULL); return false; }   /* cached while the variable was set */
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
    for (uint32_t i = 0; i < c->pn; i++) if (c->pc[i].k == kn && c->pc[i].kgen == kn->gen && !memcmp(c->pc[i].local, tg, sizeof tg) && !memcmp(c->pc[i].tgkey, tgkey, sizeof tgkey)) { pc = &c->pc[i]; break; }
    if (!pc) {
        if (c->pn == PCACHE) { CNTC(p, skip_pipe_build); return false; }
        lagfx_cx_bind_t cb[LAGFX_A64_MAX_BINDINGS];
        for (uint32_t i = 0; i < kn->n_bind; i++) cb[i] = (lagfx_cx_bind_t){ kn->bind[i].binding, bind_type(kn->bind[i].kind) };
        lagfx_cx_pipe_t *np = lagfx_cx_pipe_create_ex(vk->device, (const uint32_t *)(const void *)kn->spv, kn->spv_len, kn->entry, cb, kn->n_bind, 0, (const uint32_t (*)[2])spec, nspec, lim);
        if (!np) { CNTC(p, skip_pipe_build); return false; }
        { static uint32_t told; if (told++ < 64u) { uint64_t sh = 1469598103934665603ull; char sv[160]; int so = 0; for (uint32_t q = 0; q < nspec; q++) { sh = (sh ^ spec[q][0]) * 1099511628211ull; sh = (sh ^ spec[q][1]) * 1099511628211ull; if (so < (int)sizeof sv - 24) so += snprintf(sv + so, sizeof sv - (size_t)so, "%s%u=%u", q ? "," : "", spec[q][0], spec[q][1]); } sv[so < (int)sizeof sv ? so : (int)sizeof sv - 1] = 0;
          LAGFX_LOG("g7-gpu-compute-pipe-local: pipe_ref=%u spv_hash=%016llx local=%u,%u,%u nspec=%u spec_values_hash=%016llx spec[id=value]=%s (specialisation constants: local size + threadgroup-memory element counts)", st->pipe_ref, (unsigned long long)kn->spv_hash, tg[0], tg[1], tg[2], nspec, (unsigned long long)sh, sv); } }
        pc = &c->pc[c->pn++];
        memset(pc, 0, sizeof *pc); pc->k = kn; pc->kgen = kn->gen; memcpy(pc->local, tg, sizeof tg); memcpy(pc->tgkey, tgkey, sizeof tgkey); pc->pipe = np;
    }
    /* buffers */
    lagfx_cx_res_t res[LAGFX_A64_MAX_BINDINGS]; lagfx_a64_obj_t *wobj[LAGFX_A64_MAX_BINDINGS]; uint32_t nw = 0;
    VkDeviceSize al = lim->minStorageBufferOffsetAlignment ? lim->minStorageBufferOffsetAlignment : 1;
    uint32_t nb_tex = 0, nb_samp = 0, nb_simg = 0;
    VkSampler tsamp[LAGFX_A64_MAX_BINDINGS]; bool any_unnorm = false;   /* runtime samplers from the tag-204 table; a view sampled with an unnormalized sampler must be level 0 / layer 0 */
    for (uint32_t i = 0; i < kn->n_bind; i++) {
        tsamp[i] = VK_NULL_HANDLE;
        if (kn->bind[i].kind == LAGFX_A64_BIND_SAMPLER && !kn->bind[i].cxs) {
            bool un = false;
            if (!table_sampler(c, p, k->task, st, kn->bind[i].metal_index, &tsamp[i], &un)) { SKT(LAGFX_A64_SKT_SAMPLER_TABLE, (int)i, 0u, NULL); return false; }
            any_unnorm = any_unnorm || un;
            if (tsamp[i] != VK_NULL_HANDLE) nts++;
        }
    }
    lagfx_a64_obj_t *sampled[LAGFX_A64_MAX_BINDINGS], *stored[LAGFX_A64_MAX_BINDINGS], *mview[LAGFX_A64_MAX_BINDINGS]; uint32_t nsm = 0, nst = 0, nmv = 0;
    for (uint32_t i = 0; i < kn->n_bind; i++) {
        int mi = kn->bind[i].metal_index;
        const uint8_t kd = kn->bind[i].kind;
        if (kd == LAGFX_A64_BIND_SAMPLER) {
            /* constexpr sampler: its own state; a runtime sampler argument: the state of the tag-204 table entry of its Metal sampler index (table_sampler above); when there is none
             * (not in the table / object unreadable: counted in lagfx_a64_cmp_sampler_stats) the DEFAULT sampler (LINEAR, clamp-to-edge, as the tile executor). */
            lagfx_sampler_state_t ss = lagfx_sampler_state_default();
            if (kn->bind[i].cxs) { lagfx_constexpr_sampler_t cs; if (lagfx_constexpr_sampler_decode(kn->bind[i].cxs_raw, &cs)) ss = lagfx_sampler_state_from_constexpr_norm(&cs); }
            if (k->cc && k->cd >= 0) {   /* observation: the sampler state that is really bound */
                lagfx_a64_ccap_samp_t so;
                if (kn->bind[i].cxs) { memset(&so, 0, sizeof so); so.source = LAGFX_A64_CCAP_SRC_CONSTEXPR; samp_obs_from_state(&so, &ss); memcpy(so.raw, &kn->bind[i].cxs_raw, 8), so.nraw = so.raw_len = 8; }
                else {
                    samp_observe_table(c, p, k->task, st, mi, &so);
                    if (tsamp[i] == VK_NULL_HANDLE) { if (so.source == LAGFX_A64_CCAP_SRC_TABLE) so.source = LAGFX_A64_CCAP_SRC_DEFAULT_CACHE_FULL; samp_obs_from_state(&so, &ss); }   /* the default sampler is what is bound */
                }
                lagfx_a64_ccap_obs_samp(k->cc, k->cd, kn->bind[i].binding, (uint32_t)mi, &so);
                k->cc_obs[i] = true;
            }
            if (tsamp[i] != VK_NULL_HANDLE) { res[i] = (lagfx_cx_res_t){ .binding = kn->bind[i].binding, .sampler = tsamp[i] }; nb_samp++; continue; }
            if (vk->sampler_cache.device == VK_NULL_HANDLE) lagfx_sampler_cache_init_caps(&vk->sampler_cache, vk->device, vk->have_sampler_anisotropy, vk->phys_props.limits.maxSamplerAnisotropy, vk->have_sampler_mirror_clamp);
            VkSampler sv = lagfx_sampler_cache_get(&vk->sampler_cache, &ss);
            if (!sv) { SKT(LAGFX_A64_SKT_SAMPLER_DEFAULT, (int)i, 0u, NULL); return false; }
            res[i] = (lagfx_cx_res_t){ .binding = kn->bind[i].binding, .sampler = sv };
            nb_samp++;
            continue;
        }
        if (kd == LAGFX_A64_BIND_IMAGE || kd == LAGFX_A64_BIND_STORAGE_IMAGE) {
            /* Tag 206 ("table B": {first, count, count x u32 ref}) is the TEXTURE table, indexed by the Metal texture index. Device evidence (S23 capture, kernel VTMTSComputeFunction:
             * 2 textures + 1 sampler): a segment carries two 206 records (first 0 -> ref 8, first 1 -> ref 7; refs 7 / 8 are registry textures) and one 204 record (first 0 -> ref 3,
             * which the capture lists as a SAMPLER). Tag 204 is therefore the SAMPLER table (applied by table_sampler). Before this the roles were swapped. */
            if (mi < 0 || (uint32_t)mi >= LAGFX_A64_CMP_MAX_SLOTS || !st->aux[1][mi].set) { CNTC(p, skip_unbound); return false; }
            const uint32_t tref = st->aux[1][mi].ref;
            if (!lagfx_a64_res_prepare_sampled(k->x, tref)) { SKT(LAGFX_A64_SKT_PREPARE, (int)i, tref, NULL); return false; }   /* resolves / creates the texture, takes the guest's bytes on first use */
            lagfx_a64_obj_t *o = lagfx_a64_res_object(k->x, tref);
            if (!o || o->kind != LAGFX_A64_TEXTURE || o->ds_aspects || o->samples_req > 1u) { SKT(LAGFX_A64_SKT_OBJ, (int)i, tref, o); return false; }
            VkImageView v;
            uint32_t f53m = 0, f53w = 0, f53h = 0;
            if (kd == LAGFX_A64_BIND_IMAGE) {
                cc_obs_tex(k, kn, (int)i, tref, o, LAGFX_A64_CCAP_ROLE_SAMPLED);
                uint32_t svf = 0;
                v = lagfx_a64_res_sample_view_for(k->x, o, kn->bind[i].dim3 != 0, kn->bind[i].arr != 0, any_unnorm && !kn->bind[i].dim3 && !kn->bind[i].arr, &svf);
                if (v && lagfx_a64_res_is_f53_mapped(o, &f53m, &f53w, &f53h)) {
                    /* The numeric class of the VkImageView that was ACTUALLY selected (not the knob: the unnormalized-coordinate path binds the plain BGRA8 UNORM view even with LAGFX_FMT53_UINTVIEW=1) must be the one
                     * the final shader's image declares (OpTypeImage Sampled Type: 0 float, 1 uint, 2 sint), else VUID-vkCmdDispatch-format-07753. Nothing is forced: a mismatch refuses the dispatch with a diagnostic. */
                    const int vc = lagfx_a64_res_view_numclass(o, v); const uint8_t cls = kn->bind[i].img_class;
                    if (vc < 0 || (int)cls != vc) {
                        CNTC(p, f53_type_refused);
                        static _Atomic uint32_t tl; if (atomic_fetch_add(&tl, 1u) < 8u)
                            LAGFX_WARN("g7-fmt53-type: task=%u binding=%u tex_ref=%u mapping %u %ux%u: the shader reads this image as %s but the selected view is %s (LAGFX_FMT53_UINTVIEW=%d): dispatch refused, not forced",
                                       k->task->id, (unsigned)kn->bind[i].binding, tref, f53m, f53w, f53h, cls == 0u ? "float" : cls == 1u ? "uint" : cls == 2u ? "sint" : "unknown", vc == 1 ? "R32_UINT" : vc == 0 ? "float" : "unknown", lagfx_fmt53_uintview() ? 1 : 0);
                        SKT(LAGFX_A64_SKT_F53_TYPE, (int)i, tref, o); return false;
                    }
                }
                sampled[nsm++] = o; nb_tex++;
            } else {
                /* A mapped (type 11) surface whose DESCRIPTION is not the surface (Y700 log: RGBA32Uint 960x2160 over a 3840x2160 BGRA surface, i.e. 4 pixels per uint4 texel). The image here is the SURFACE's size and
                 * format, so binding it directly would store texel (x, y) on pixel (x, y) as a converted value instead of on pixels 4x..4x+3 and write the whole wrong image back to the guest.
                 * MV_OK (mtl_format 123, 4:1 width, same height, BGRA8 UNORM surface, a texture2d<uint> kernel): a real R32G32B32A32_UINT image of the description's extent, copied in before and out after the
                 * dispatch (lagfx_a64_res_mapped_view). Every other description that differs from the surface is refused and counted (skip_tex + skip_mapped_view + the reason): UNSUPPORTED, not wrongly bound.
                 * Checked BEFORE the st_surr refusal: the view does not use the BGRA8 image as a storage image, so it also works on a device (Adreno 730) that cannot. */
                const int mvk = lagfx_a64_res_mapped_view_kind(o, kn->bind[i].img_class);
                cc_obs_tex(k, kn, (int)i, tref, o, mvk == 1 ? LAGFX_A64_CCAP_ROLE_MVIEW4 : LAGFX_A64_CCAP_ROLE_STORED);
                if (mvk != 0) {
                    if (mvk != 1) { SKT(LAGFX_A64_SKT_MV_REFUSED, (int)i, tref, o); CNTC(p, skip_mapped_view); if (mvk == 2) CNTC(p, mv_refuse_class); else if (mvk == 3) CNTC(p, mv_refuse_format); else CNTC(p, mv_refuse_geometry); return false; }
                    for (uint32_t q = 0; q < nmv; q++) if (mview[q]->ms == o->ms) { SKT(LAGFX_A64_SKT_MV_ALIAS_BIND, (int)i, tref, o); CNTC(p, skip_mapped_view); CNTC(p, mv_refuse_alias); return false; }   /* two views of one surface in ONE dispatch: the second copy-out would overwrite the first */
                    v = lagfx_a64_res_mapped_view(k->x, o);
                    if (!v) { SKT(LAGFX_A64_SKT_MV_DEVICE, (int)i, tref, o); CNTC(p, skip_mapped_view); CNTC(p, mv_refuse_device); return false; }
                    mview[nmv++] = o;
                } else {
                    if (o->linear || o->st_surr) { SKT(LAGFX_A64_SKT_LINEAR_SURR, (int)i, tref, o); return false; }   /* buffer-backed textures and BGRA8 surrogates (shader swizzle needed) cannot be written */
                    v = lagfx_a64_res_storage_view(k->x, o);
                }
                stored[nst++] = o; nb_simg++;
            }
            if (!v) { SKT(LAGFX_A64_SKT_VIEW_NULL, (int)i, tref, o); return false; }
            res[i] = (lagfx_cx_res_t){ .binding = kn->bind[i].binding, .view = v, .layout = VK_IMAGE_LAYOUT_GENERAL };
            continue;
        }
        if (mi < 0 || (uint32_t)mi >= LAGFX_A64_CMP_MAX_SLOTS || !st->buf[mi].bound) { CNTC(p, skip_unbound); return false; }
        lagfx_a64_obj_t *o = lagfx_a64_res_object(k->x, st->buf[mi].ref);
        uint64_t off = st->buf[mi].off;
        if (k->cc && k->cd >= 0) { lagfx_a64_ccap_obs_buf(k->cc, k->cd, kn->bind[i].binding, (uint32_t)mi, st->buf[mi].ref, o, off, kn->bind[i].writable != 0, o ? "" : "unresolved"); k->cc_obs[i] = true; }
        if (!o || o->kind != LAGFX_A64_BUFFER || !o->buf || off >= o->length) { CNTC(p, skip_unbound); return false; }
        if (off % al) { CNTC(p, skip_unaligned); return false; }
        VkDeviceSize range = o->length - off;
        if (lim->maxStorageBufferRange && range > lim->maxStorageBufferRange) range = lim->maxStorageBufferRange;
        res[i] = (lagfx_cx_res_t){ .binding = kn->bind[i].binding, .buffer = o->buf, .offset = off, .range = range };
        if (kn->bind[i].writable) wobj[nw++] = o;
    }
    for (uint32_t a = 0; a < nst; a++) for (uint32_t b = 0; b < nsm; b++) if (stored[a] == sampled[b]) { SKT(LAGFX_A64_SKT_RW_SAME, -1, 0u, stored[a]); return false; }   /* the same texture read and written by one dispatch */
    for (uint32_t a = 0; a < nmv; a++) {   /* the same surface also read (another description) or written (a plain storage binding) by this dispatch: no defined order against the copy-in / copy-out, refused */
        for (uint32_t b = 0; b < nsm; b++) if (sampled[b]->ms == mview[a]->ms) { SKT(LAGFX_A64_SKT_MV_ALIAS_SAMPLED, -1, 0u, mview[a]); CNTC(p, skip_mapped_view); CNTC(p, mv_refuse_alias); return false; }
        for (uint32_t b = 0; b < nst; b++) if (stored[b] != mview[a] && stored[b]->ms == mview[a]->ms) { SKT(LAGFX_A64_SKT_MV_ALIAS_STORED, -1, 0u, mview[a]); CNTC(p, skip_mapped_view); CNTC(p, mv_refuse_alias); return false; }
    }
    if (k->cc && k->cd >= 0) lagfx_a64_ccap_pre(k->cc, k->cd), k->cc_pre = true;   /* read-only snapshots of what this dispatch reads / will overwrite, recorded BEFORE it */
    for (uint32_t i = 0; i < nmv; i++) lagfx_a64_res_mapped_view_pre(k->x, mview[i]);
    if (!lagfx_cx_record(pc->pipe, lagfx_a64_res_cmdbuf(k->x), res, kn->n_bind, NULL, 0, gr[0], gr[1], gr[2])) { CNTC(p, skip_desc); return false; }
    for (uint32_t i = 0; i < nw; i++) lagfx_a64_res_buf_written(k->x, wobj[i]);
    for (uint32_t i = 0; i < nmv; i++) lagfx_a64_res_mapped_view_post(k->x, mview[i]);
    if (k->cc && k->cd >= 0) lagfx_a64_ccap_post(k->cc, k->cd);   /* ... and of what it wrote (after the view's copy-out) */
    CMP(p).mv_binds += nmv;
    for (uint32_t i = 0; i < nst; i++) lagfx_a64_res_tex_written(k->x, stored[i]);   /* storage-image outputs: owed for write-back even if the wire resource list omitted them */
    CNTC(p, dispatches); CMP(p).groups += (uint64_t)gr[0] * gr[1] * gr[2];
    if (p) CMP(p).tex_binds += nb_tex, CMP(p).samp_binds += nb_samp, CMP(p).simg_binds += nb_simg;
    return true;
}

static bool do_dispatch(void *vctx, const lagfx_a64_cmp_state_t *st, const lagfx_a64_cmp_rec_t *d) {
    dctx_t *k = vctx;
    k->cc = NULL, k->cd = -1;
    const bool ok = do_dispatch_core(vctx, st, d);
    cc_finish(k, st, ok);
    return ok;
}

void lagfx_a64_cmp_segment(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, lagfx_a64_rexec_t *x, const lagfx_task_entry_t *task, const uint8_t *body, uint64_t len) {
    if (!c || !p || !x || !task) return;
    lagfx_a64_cmp_state_t st; memset(&st, 0, sizeof st);
    dctx_t k = { .c = c, .p = p, .x = x, .task = task, .cd = -1 };
    (void)lagfx_a64_cmp_walk(p, body, len, &st, do_dispatch, &k);
}

bool lagfx_a64_cmp_pipeline_info(lagfx_a64_cmp_t *c, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint32_t *max_threads, uint32_t *static_tg_bytes) {
    if (!c || !p || !task) return false;
    lagfx_a64_cmp_kernel_t *kn = kernel_get(c, p, task, ref, 0, 0);
    if (!kn) return false;
    uint64_t bytes = 0;
    if (!lagfx_spv_reflect_workgroup_bytes(kn->spv, kn->spv_len, NULL, 0, &bytes)) return false;   /* unsized: do not guess */
    uint32_t mt = c->vk->phys_props.limits.maxComputeWorkGroupInvocations;
    if (max_threads) *max_threads = mt > 1024u ? 1024u : mt;
    if (static_tg_bytes) *static_tg_bytes = bytes > 0xffffffffull ? 0xffffffffu : (uint32_t)bytes;
    return true;
}
/* ---- compute kernel probe: default ON, log only, executes nothing ----
 * Real runs carry 51..204 compute segments per boot (g7-seg-census: tag 200 / 203 / 204 / 206 / 208 / 219) and every one is counted seg_unsupported while
 * LAGFX_ARM64_COMPUTE is off. No log or dump so far names the kernel (only render PSOs are dumped), so nobody knows whether the buffers-only executor would accept
 * the real kernels. This probe answers exactly that: per distinct (task, tag-208 pipeline ref) it decodes the pipeline object, finds the KERNEL-stage functions and
 * reads their argument metadata (no SPIR-V translation, no Vulkan call) and logs the binding kinds plus a verdict. */
const char *lagfx_a64_cmp_probe_classify(const lagfx_air_arg_binding_t *ab, size_t n, lagfx_a64_cmp_probe_counts_t *c) {
    lagfx_a64_cmp_probe_counts_t z; memset(&z, 0, sizeof z);
    for (size_t i = 0; ab && i < n; i++) {
        if (ab[i].kind == 1) z.buffers++;
        else if (ab[i].kind == 2) { z.textures++; if (ab[i].written) z.textures_written++; }
        else if (ab[i].kind == 3) z.samplers++;
        else z.other++;
    }
    if (c) *c = z;
    if (!n) return "no_arg_metadata";
    if (z.other) return "unknown_kind";
    if (z.textures_written) return "needs_storage_image";
    if (z.textures || z.samplers) return "needs_texture_or_sampler";
    return "buffers_only";
}

uint32_t lagfx_a64_cmp_probe_refs(const uint8_t *body, uint64_t len, uint32_t *refs, uint32_t cap) {
    uint32_t n = 0; uint64_t q = 0, guard = 0;
    while (body && q + 8u <= len && guard++ < 4096u) {
        uint32_t tag = lagfx_le32(body + q), sz = lagfx_le32(body + q + 4);
        if (sz < 8u || sz > len - q) break;
        if (tag == LAGFX_A64_CMP_TAG_SET_PIPELINE && sz >= 12u) {
            uint32_t ref = lagfx_le32(body + q + 8), i = 0;
            while (i < n && refs[i] != ref) i++;
            if (i == n && n < cap) refs[n++] = ref;
        }
        q += sz;
    }
    return n;
}

#define PROBE_SEEN 16u
static struct { uint32_t task, ref; } g_probe_seen[PROBE_SEEN];
static uint32_t g_probe_n, g_probe_overflow;
static lagfx_a64_cmp_probe_stats_t g_probe_st;
void lagfx_a64_cmp_probe_reset(void) { g_probe_n = 0, g_probe_overflow = 0; memset(&g_probe_st, 0, sizeof g_probe_st); }
const lagfx_a64_cmp_probe_stats_t *lagfx_a64_cmp_probe_stats(void) { return &g_probe_st; }

static void probe_one(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref) {
    for (uint32_t i = 0; i < g_probe_n; i++) if (g_probe_seen[i].task == task->id && g_probe_seen[i].ref == ref) return;
    if (g_probe_n >= PROBE_SEEN) { if (!g_probe_overflow++) LAGFX_LOG("g7-cmp-probe: more than %u distinct compute pipelines, the rest are not probed", PROBE_SEEN); return; }
    g_probe_seen[g_probe_n].task = task->id, g_probe_seen[g_probe_n].ref = ref, g_probe_n++;
    g_probe_st.pipelines++;
    uint32_t e[3], len = 0, full = 0;
    if (!lagfx_a64_objects_read_entry(p, task, ref, e)) { LAGFX_LOG("g7-cmp-probe: task=%u pipe_ref=%u object entry unreadable", task->id, ref); return; }
    if ((e[0] & 0xffu) != LAGFX_A64_OBJ_SERIALIZED) { LAGFX_LOG("g7-cmp-probe: task=%u pipe_ref=%u object type=%u tag=0x%x is not a serialized pipeline", task->id, ref, e[0] & 0xffu, e[0] >> 8); return; }
    uint8_t *blob = lagfx_a64_read_payload(p, task, e, &len, &full);
    if (!blob) { LAGFX_LOG("g7-cmp-probe: task=%u pipe_ref=%u object payload unreadable (size %u)", task->id, ref, e[1]); return; }
    lagfx_a64_pdesc_t d; lagfx_a64_fnctx_t fc = { p, task };
    unsigned nk = 0;
    if (!lagfx_a64_pdesc_decode(blob, len, lagfx_a64_is_function_ref, &fc, &d)) LAGFX_LOG("g7-cmp-probe: task=%u pipe_ref=%u blob %u bytes: descriptor not decodable", task->id, ref, len);
    else {
        const uint32_t *refs = d.nrefs ? d.refs : d.scan; uint32_t nr = d.nrefs ? d.nrefs : d.nscan;
        for (uint32_t i = 0; i < nr; i++) {
            uint32_t ll = 0; uint8_t *lib = lagfx_a64_read_function_lib(p, task, refs[i], &ll, NULL);
            if (!lib) continue;
            lagfx_metallib_function_t fn[8]; size_t nfn = 0;
            if (lagfx_metallib_extract_functions(lib, ll, fn, 8, &nfn) == LAGFX_OK)
                for (size_t k = 0; k < nfn && k < 8; k++) {
                    if (fn[k].stage != LAGFX_METALLIB_STAGE_KERNEL) continue;
                    nk++;
                    lagfx_air_arg_binding_t ab[16]; size_t nab = 0; lagfx_air_module_t *m = NULL;
                    if (fn[k].bitcode && fn[k].bitcode_len && lagfx_air_module_open(fn[k].bitcode, fn[k].bitcode_len, &m) == LAGFX_OK && m) {
                        nab = lagfx_air_arg_bindings(m, ab, 16); if (nab > 16u) nab = 16u;
                        lagfx_air_module_free(m);
                    }
                    lagfx_a64_cmp_probe_counts_t c; const char *v = lagfx_a64_cmp_probe_classify(ab, nab, &c);
                    g_probe_st.kernels++; if (!strcmp(v, "buffers_only")) g_probe_st.buffers_only++;
                    char idx[160]; size_t o = 0; idx[0] = 0;
                    for (size_t b = 0; b < nab && o + 12u < sizeof idx; b++) o += (size_t)snprintf(idx + o, sizeof idx - o, "%s%u:%d%s", b ? " " : "", ab[b].kind, (int)ab[b].metal_index, ab[b].written ? "w" : "");
                    LAGFX_LOG("g7-cmp-probe: task=%u pipe_ref=%u kernel_fn='%s' lib_ref=%u args=%zu[buffer=%u texture=%u(written=%u) sampler=%u other=%u] kind:metal_index[%s] verdict=%s (the buffers-only executor accepts buffers_only; this is a metadata read, nothing was translated or run)",
                              task->id, ref, fn[k].name, refs[i], nab, c.buffers, c.textures, c.textures_written, c.samplers, c.other, idx, v);
                }
            free(lib);
        }
        if (!nk) g_probe_st.no_kernel++;
        if (!nk) LAGFX_LOG("g7-cmp-probe: task=%u pipe_ref=%u blob %u bytes: %u function ref(s), none of them a KERNEL-stage function (the ASSUMED pipeline shape does not hold)", task->id, ref, len, nr);
    }
    free(blob);
}

void lagfx_a64_cmp_probe_segment(lagfx_protocol_t *p, const lagfx_task_entry_t *task, const uint8_t *body, uint64_t len) {
    if (!p || !task || !body) return;
    uint32_t refs[8], n = lagfx_a64_cmp_probe_refs(body, len, refs, 8);
    for (uint32_t i = 0; i < n; i++) probe_one(p, task, refs[i]);
}
#endif /* LAGFX_HAVE_VULKAN */
