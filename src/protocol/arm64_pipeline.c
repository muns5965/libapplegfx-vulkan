/*
 * libapplegfx-vulkan — ARM64 pipeline-state resolver. See arm64_pipeline.h.
 */
#include "vulkan/render_pass.h"
#include "vulkan/pixfmt.h"
#include "arm64_pipeline.h"
#include "arm64_objects.h"
#include "arm64_exec_decode.h"
#include "arm64_dump.h"
#include "../air2spv/constexpr_sampler.h"
#include "../air2spv/spv_reflect.h"
#include "../air2spv/translate.h"
#include "../air2spv/air_spec.h"
#include "spec_rt.h"
#include "../air2spv/binding_alloc.h"
#include "../common/le.h"
#include "../common/log.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* ---- pure decode ---- */

static __thread uint64_t t_hashed;   /* bytes this thread hashed (g7-dep-cost, GPU-005) */
uint64_t lagfx_a64_hash64(const void *data, size_t n) {
    t_hashed += n;
    const uint8_t *b = data;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

/* Content key for the capture's blob dedup / file name (src/protocol/arm64_capture.c put_blob) ONLY. lagfx_a64_hash64 (FNV-1a, one byte at a time, a serial multiply chain of
 * ~4 cycles per byte) is the identity of shaders / pipelines / payloads in logs, the spec_fs table and old captures and must not change; the capture hashed every snapshot of
 * every exec with it ON THE EXEC LOCK (Y700 2026-12-08: 275.7 s of 284.7 s total hook time in 75 hold windows). This one reads 32 bytes per step through four independent lanes
 * (no serial chain), ~10x or more faster. The value is an opaque key (the loader never recomputes it; dedup also compares byte count and full size). */
uint64_t lagfx_a64_hash64_fast(const void *data, size_t n) {
    const uint8_t *b = data;
    const uint64_t P1 = 0x9e3779b97f4a7c15ull, P2 = 0xc2b2ae3d27d4eb4full, P3 = 0x165667b19e3779f9ull;
    uint64_t a = 0x243f6a8885a308d3ull ^ (uint64_t)n, c = 0x13198a2e03707344ull, d = 0xa4093822299f31d0ull, e = 0x082efa98ec4e6c89ull;
#define ROT(x, r) (((x) << (r)) | ((x) >> (64 - (r))))
    while (n >= 32u) {
        uint64_t w[4]; memcpy(w, b, 32);
        a = ROT(a ^ (w[0] * P2), 31) * P1; c = ROT(c ^ (w[1] * P2), 31) * P1;
        d = ROT(d ^ (w[2] * P2), 31) * P1; e = ROT(e ^ (w[3] * P2), 31) * P1;
        b += 32, n -= 32u;
    }
    uint64_t h = ROT(a, 1) + ROT(c, 7) + ROT(d, 12) + ROT(e, 18);
    while (n >= 8u) { uint64_t w; memcpy(&w, b, 8); h = ROT(h ^ (w * P2), 27) * P1 + P3; b += 8, n -= 8u; }
    while (n) { h = (h ^ *b++) * P3; h = ROT(h, 11); n--; }
#undef ROT
    h ^= h >> 33; h *= P2; h ^= h >> 29; h *= P3; h ^= h >> 32;
    return h;
}

/* Colour attachment array: the LAST chunk `0c 00 00 00 <len u32> <count u8>` whose first element is `00 04 <0 u32>` (attachment index 0) followed by
 * `01 04 <pixel format>` (earlier chunks hold vertex attributes, whose `01 04` value is a vertex format). `count` is the number of 6-byte tokens of attachment 0
 * (index + format + the non-default properties); the real dump (36 descriptors) always satisfies len == 6 * count + 13: the count byte, the tokens, and the
 * start of the NEXT attachment record (`03 00 04 <idx 1>`, `01 04 <fmt>`, optionally `09 04 <writeMask>`), which `len` ends inside of. A record is only
 * accepted when len/count/tokens agree, otherwise found stays false (partial decodes are not trusted). */
/* Byte-pattern scan anchor (descriptors whose root cannot be parsed): the value is checked against this short list because the scan can also land on the vertex ATTRIBUTE section, which has the same
 * grammar (location 0 + `01 04 <MTLVertexFormat>`); a wide pixel-format table would accept a vertex format (31 Float4 is also MTLPixelFormat RG8Unorm_sRGB) there. */
static bool is_pixfmt(uint32_t f) { return f == 10u || f == 70u || f == 80u || f == 81u || f == 90u || f == 94u || f == 115u || f == 125u || f == 55u || f == 71u || f == 8u || f == 20u || f == 30u || f == 40u || f == 60u || f == 65u || f == 110u || f == 105u || f == 100u; }
/* Structural path (root tag 8 names the colour section, so the vertex section cannot be mistaken for it): attachment 0's pixelFormat must be a colour-renderable MTLPixelFormat of the complete table
 * (vulkan/pixfmt.c colour + packed 16-bit rows). The scan list above rejected RGBA8Uint, R16Float, R32Uint, RG11B10Float, RGB10A2Uint, A8Unorm, ...: with the anchor the WHOLE record (blend, write masks, slots 1..3)
 * was lost and the pipeline fell back to the fixed premultiplied source-over with every channel written. Depth / stencil, compressed, YUV, unsupported rows and values outside the enum stay rejected. */
static bool is_colour_pixfmt(uint32_t f) { const lagfx_pixfmt_info_t *i = lagfx_pixfmt_find(f); return i && (i->cls == LAGFX_PIXCLS_COLOR || i->cls == LAGFX_PIXCLS_PACKED16); }
static bool entry_fields(const uint8_t *b, uint32_t n, uint32_t at, uint32_t tags_max, uint32_t *val, uint8_t *have, uint32_t *end);
void lagfx_a64_decode_color_att(const uint8_t *b, uint32_t limit, lagfx_a64_blend_t *o);

static void blend_defaults(lagfx_a64_att_blend_t *a) { memset(a, 0, sizeof *a); a->src_rgb = 1, a->src_a = 1; }
/* One attachment record at `pos`: `<count u8>` then `count` tokens `<key u8> 04 <u32>`: key 0 = slot index (== k), key 1 = pixelFormat, then strictly increasing keys 2..9
 * (2 blendingEnabled, 3 srcRGB, 4 dstRGB, 5 rgbOp, 6 srcAlpha, 7 dstAlpha, 8 alphaOp, 9 writeMask); a property at its Metal default is not serialized. false = malformed
 * (nothing is trusted from a partial record). *next = position after the record. */
static bool parse_att_slot(const uint8_t *b, uint32_t limit, uint32_t pos, uint32_t k, lagfx_a64_slot_t *s, uint32_t *next) {
    memset(s, 0, sizeof *s); blend_defaults(&s->b); s->mask = 0xfu;
    if (pos >= limit) return false;
    const uint32_t count = b[pos];
    if (count < 2u || count > 10u || (uint64_t)pos + 1u + 6u * count > limit) return false;
    const uint8_t *t = b + pos + 1u;
    if (t[0] != 0x00u || t[1] != 0x04u || lagfx_le32(t + 2) != k || t[6] != 0x01u || t[7] != 0x04u) return false;
    s->pixfmt = lagfx_le32(t + 8);
    uint32_t prev = 1u;
    for (uint32_t j = 2; j < count; j++) {
        const uint8_t *q = t + 6u * j; const uint32_t key = q[0], v = lagfx_le32(q + 2);
        if (q[1] != 0x04u || key <= prev || key > 9u || v > 0xffu) return false;
        switch (key) {
        case 2: s->b.enabled_token = true; s->b.enabled_value = (uint8_t)v; break;
        case 3: s->b.src_rgb = (uint8_t)v; s->b.any_blend_token = true; break;
        case 4: s->b.dst_rgb = (uint8_t)v; s->b.any_blend_token = true; break;
        case 5: s->b.op_rgb = (uint8_t)v; s->b.any_blend_token = true; break;
        case 6: s->b.src_a = (uint8_t)v; s->b.any_blend_token = true; break;
        case 7: s->b.dst_a = (uint8_t)v; s->b.any_blend_token = true; break;
        case 8: s->b.op_a = (uint8_t)v; s->b.any_blend_token = true; break;
        case 9: if (v > 0xfu) return false; s->mask = (uint8_t)v; break;
        default: break;
        }
        prev = key;
    }
    if (s->b.enabled_token) s->b.any_blend_token = true;
    s->found = true; s->ntok = (uint8_t)count;
    *next = pos + 1u + 6u * count;
    return true;
}

/* One candidate chunk at offset table position i: `<offset table: n u32, first == 4n+4>` then n attachment records (parse_att_slot) starting at the count byte at i+4n; n = number of colour attachments (1..4).
 * Each later offset advances by 1 + 6*count of the previous record (== the record sequence). Metal's default (no token) is blendingEnabled = false, writeMask = all. Every read is bounds-checked against limit.
 * want_n != 0: the section's own count word must equal it (structural path). On success *o is the decoded record. */
static bool color_chunk_at(const uint8_t *b, uint32_t limit, uint32_t i, bool table_fmt, uint32_t want_n, lagfx_a64_blend_t *o) {
    if ((uint64_t)i + 4u > limit) return false;
    const uint32_t n = b[i] >= 8u && b[i] <= 20u && !(b[i] & 3u) ? (uint32_t)(b[i] - 4u) / 4u : 0u;
    const uint32_t cb = i + 4u * n;
    if (want_n && n != want_n) return false;
    if (!(n && n <= 4u && !b[i + 1] && !b[i + 2] && !b[i + 3] && (uint64_t)cb + 13u <= limit &&
          b[cb + 1] == 0x00u && b[cb + 2] == 0x04u && !lagfx_le32(b + cb + 3) && b[cb + 7] == 0x01u && b[cb + 8] == 0x04u &&
          (table_fmt ? is_colour_pixfmt(lagfx_le32(b + cb + 9)) : is_pixfmt(lagfx_le32(b + cb + 9))))) return false;
    lagfx_a64_blend_t t = *o;
    uint32_t pos = cb, nxt = 0, off0 = lagfx_le32(b + i);
    for (uint32_t k = 0; k < n; k++) {
        lagfx_a64_slot_t sl;
        if (!parse_att_slot(b, limit, pos, k, &sl, &nxt)) return false;   /* every announced attachment must be well-formed: a partial record is not trusted */
        if (k >= 1u && lagfx_le32(b + i + 4u * k) != off0 + (pos - cb)) return false;   /* the offset table must agree with the record sequence */
        t.slot[k] = sl; t.n_att = (uint8_t)(k + 1u);
        pos = nxt;
    }
    if (!t.slot[0].found) return false;
    const lagfx_a64_slot_t *s0 = &t.slot[0];
    t.found = true; t.pixfmt = s0->pixfmt; t.mask = s0->mask;
    t.enabled_token = s0->b.enabled_token, t.enabled_value = s0->b.enabled_value, t.any_blend_token = s0->b.any_blend_token;
    t.src_rgb = s0->b.src_rgb, t.dst_rgb = s0->b.dst_rgb, t.op_rgb = s0->b.op_rgb, t.src_a = s0->b.src_a, t.dst_a = s0->b.dst_a, t.op_a = s0->b.op_a;
    if (t.slot[1].found) t.found1 = true, t.pixfmt1 = t.slot[1].pixfmt, t.a1 = t.slot[1].b, t.mask1 = t.slot[1].mask;   /* legacy view of slot 1 */
    *o = t;
    return true;
}

void lagfx_a64_decode_color_att(const uint8_t *b, uint32_t limit, lagfx_a64_blend_t *o) {
    memset(o, 0, sizeof *o);
    o->src_rgb = 1, o->dst_rgb = 0, o->op_rgb = 0, o->src_a = 1, o->dst_a = 0, o->op_a = 0, o->mask = 0xfu, o->mask1 = 0xfu;
    o->a1.src_rgb = 1, o->a1.src_a = 1;
    for (uint32_t k = 0; k < 4u; k++) blend_defaults(&o->slot[k].b), o->slot[k].mask = 0xfu;
    if (limit < 21u) return;
    {   /* a serialized render pipeline descriptor (tag 0xe; the root entry names both stage functions, tags 1 and 2): root tag 8 = offset, from the header end, of the colour-attachment section
         * (`u32 n, u32 rel[n]`, entries). When that offset leads to a well-formed section header (n 1..4, rel[0] == 4n+4) the verdict is FINAL: a record that does not parse (e.g. a pixel format that is
         * not a colour format) is NOT replaced by a scan, which could land on the vertex attribute section (same grammar, `01 04 <MTLVertexFormat>`). Anything else (no tag 8, or a tag 8 that is not
         * an offset, as in hand-made descriptors) keeps the byte-pattern scan below. All 64 real descriptors (runs 20261126-230109 / -231501 / 20261208-080244-526): root tags {0,1,2,3,8}, tag 8 = offset. */
        uint32_t rv[16]; uint8_t rh[16];
        if (lagfx_le32(b) == 0xeu && entry_fields(b, limit, 16u, 16u, rv, rh, NULL) && rh[1] && rh[2] && rh[8] && (uint64_t)16u + rv[8] + 8u <= limit) {
            const uint32_t sec = 16u + rv[8], n = lagfx_le32(b + sec);
            if (n >= 1u && n <= 4u && lagfx_le32(b + sec + 4u) == 4u * n + 4u) {
                color_chunk_at(b, limit, sec + 4u, true, n, o);
                return;
            }
        }
    }
    for (uint32_t i = limit - 21u;; i--) {   /* last chunk first */
        if (color_chunk_at(b, limit, i, false, 0u, o)) return;
        if (!i) break;
    }
}

/* Decoded colour-attachment state -> pipeline desc (blend of attachment 0, write masks and blend of attachments 0..3), with a per-slot outcome:
 *   LAGFX_A64_SLOT_ABSENT      no record for the slot (the pipeline's fixed state / copy of attachment 0 stays)
 *   LAGFX_A64_SLOT_MAPPED      the record maps exactly (blend OFF maps exactly whatever its unused factors are: they are not evaluated by the hardware)
 *   LAGFX_A64_SLOT_APPROX      blend ON with a factor/operation the Vulkan mapping does not cover (source-1 factors): the slot copies attachment 0 / the default and is counted
 * A slot's failure never discards the other slots: write masks are applied for every decoded slot independently. Returns false only when no record was found
 * (desc untouched). st may be NULL. Pure. */
bool lagfx_a64_blend_to_desc_ex(const lagfx_a64_blend_t *b, lagfx_pipeline_desc_t *desc, lagfx_a64_slot_status_t *st);
bool lagfx_a64_blend_to_desc_ex(const lagfx_a64_blend_t *b, lagfx_pipeline_desc_t *desc, lagfx_a64_slot_status_t *st) {
    static const uint8_t fac[15] = { VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_SRC_ALPHA,
        VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
        VK_BLEND_FACTOR_SRC_ALPHA_SATURATE, VK_BLEND_FACTOR_CONSTANT_COLOR, VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR, VK_BLEND_FACTOR_CONSTANT_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA };
    static const uint8_t ops[5] = { VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX };
    lagfx_a64_slot_status_t local; if (!st) st = &local;
    memset(st, 0, sizeof *st);
    if (!b->found) return false;
#define VKMASK(m) ((((m) & 8u) ? VK_COLOR_COMPONENT_R_BIT : 0u) | (((m) & 4u) ? VK_COLOR_COMPONENT_G_BIT : 0u) | (((m) & 2u) ? VK_COLOR_COMPONENT_B_BIT : 0u) | (((m) & 1u) ? VK_COLOR_COMPONENT_A_BIT : 0u))
    for (uint32_t i = 0; i < 4u; i++) desc->color_write_masks[i] = 0xfu;
    desc->masks_valid = 1;
    desc->blend_set = 1;                                    /* the decoded state replaces the fixed default for attachment 0 (an unmappable attachment 0 is approximated below) */
    for (uint32_t i = 0; i < 4u; i++) {
        const lagfx_a64_slot_t *sl = &b->slot[i];
        if (!sl->found) { st->s[i] = LAGFX_A64_SLOT_ABSENT; continue; }
        const lagfx_a64_att_blend_t *a = &sl->b;
        const bool on = a->enabled_token && a->enabled_value != 0u;
        const bool vals = a->src_rgb < 15u && a->dst_rgb < 15u && a->src_a < 15u && a->dst_a < 15u && a->op_rgb < 5u && a->op_a < 5u;
        const uint32_t vm = VKMASK(sl->mask);
        desc->color_write_masks[i] = vm;
        if (i == 0) desc->color_write_mask = vm;
        if (on && !vals) {
            st->s[i] = LAGFX_A64_SLOT_APPROX;
            if (i == 0) {   /* attachment 0 keeps the pre-existing fixed premultiplied source-over (the same value a descriptor without any record gets) */
                desc->blend_enable = 1;
                desc->blend_src_rgb = VK_BLEND_FACTOR_ONE, desc->blend_dst_rgb = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, desc->blend_op_rgb = VK_BLEND_OP_ADD;
                desc->blend_src_a = VK_BLEND_FACTOR_ONE, desc->blend_dst_a = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, desc->blend_op_a = VK_BLEND_OP_ADD;
            }
            continue;
        }
        /* blend OFF with out-of-range unused factors: they are not evaluated, map them to the neutral ONE/ZERO */
        const uint32_t sr = vals ? fac[a->src_rgb] : VK_BLEND_FACTOR_ONE, dr = vals ? fac[a->dst_rgb] : VK_BLEND_FACTOR_ZERO, or_ = vals ? ops[a->op_rgb] : VK_BLEND_OP_ADD;
        const uint32_t sa = vals ? fac[a->src_a] : VK_BLEND_FACTOR_ONE, da = vals ? fac[a->dst_a] : VK_BLEND_FACTOR_ZERO, oa = vals ? ops[a->op_a] : VK_BLEND_OP_ADD;
        if (vals && lagfx_a64_blend_uses_constant(a->src_rgb, a->dst_rgb, a->src_a, a->dst_a)) desc->blend_const_dyn = 1;
        if (i == 0) {
            desc->blend_enable = on;
            desc->blend_src_rgb = sr, desc->blend_dst_rgb = dr, desc->blend_op_rgb = or_, desc->blend_src_a = sa, desc->blend_dst_a = da, desc->blend_op_a = oa;
        } else {
            desc->slot_blend[i].set = 1, desc->slot_blend[i].enable = on;
            desc->slot_blend[i].src_rgb = sr, desc->slot_blend[i].dst_rgb = dr, desc->slot_blend[i].op_rgb = or_;
            desc->slot_blend[i].src_a = sa, desc->slot_blend[i].dst_a = da, desc->slot_blend[i].op_a = oa;
        }
        st->s[i] = LAGFX_A64_SLOT_MAPPED;
    }
#undef VKMASK
    return true;
}
bool lagfx_a64_blend_to_desc(const lagfx_a64_blend_t *b, lagfx_pipeline_desc_t *desc);
bool lagfx_a64_blend_to_desc(const lagfx_a64_blend_t *b, lagfx_pipeline_desc_t *desc) {
    lagfx_a64_slot_status_t st;
    return lagfx_a64_blend_to_desc_ex(b, desc, &st) && st.s[0] == LAGFX_A64_SLOT_MAPPED;   /* legacy meaning: attachment 0 decoded and mapped exactly */
}

uint32_t lagfx_a64_frag_base(const uint8_t *vspv, size_t vsz) { return lagfx_ba_stage_base(vspv, vsz, LAGFX_A64_FRAG_BINDING_BASE); }

int lagfx_a64_fbfetch_check(int stage, bool have_local_read, uint32_t attachment, uint32_t n_bind) {
    if (stage == 0) return LAGFX_A64_FBF_VERTEX_STAGE;
    if (!have_local_read) return LAGFX_A64_FBF_NO_LOCAL_READ;
    /* the colour attachment is the InputAttachmentIndex, never the binding number (the number is a position in the module's table: it moves when resources are added) */
    if (attachment > 3u) return LAGFX_A64_FBF_BINDING_RANGE;
    if (n_bind >= LAGFX_A64_MAX_BINDINGS) return LAGFX_A64_FBF_TOO_MANY;   /* = LAGFX_A64_MAX_BINDINGS (kept literal: that macro lives in the exec header) */
    return LAGFX_A64_FBF_OK;
}
const char *lagfx_a64_fbfetch_reason_name(int reason) {
    static const char *const n[LAGFX_A64_FBF_REASONS] = { "ok", "vertex_stage", "no_local_read", "attachment_index", "too_many_bindings" };
    return reason >= 0 && reason < LAGFX_A64_FBF_REASONS ? n[reason] : "?";
}

/* Structural decode of the serialized MTLVertexDescriptor. Grammar (protocol facts, from the independent notes in the reference tree and checked against the 43
 * descriptors of the device dump): a field is `tag, 0x04, u32`; an entry is `u8 nfields` + fields; the descriptor body (after the 16-byte header) is one entry whose
 * tag 3 is the byte offset, from the header end, of the vertex descriptor root (an entry again: tag 0 = attribute section, tag 1 = layout section, offsets from the root
 * start). A section is `u32 n`, `u32 rel[n]` (offsets from the section start), then n entries. Attribute entry: tag 0 location, 1 format, 2 offset, 3 buffer index; layout
 * entry: tag 0 buffer index, 1 step function, 2 step rate, 3 stride. **A property equal to its default is not serialized**: an attribute at offset 0 has no tag 2 and one on
 * buffer 0 has no tag 3; a layout on buffer 0 has no tag 0 either. The byte-pattern scan this replaces needed all three of tags 1,2,3 back to
 * back and so dropped every attribute at offset 0 or on buffer 0 (the Float4 position of the compositor's 48-byte vertex, and BOTH attributes of the 32-byte quad vertex,
 * whose stride then fell back to the reflected tight 24). false = the blob does not have this shape (caller falls back to the scan). */
static bool entry_fields(const uint8_t *b, uint32_t n, uint32_t at, uint32_t tags_max, uint32_t *val, uint8_t *have, uint32_t *end) {
    if (at >= n) return false;
    uint32_t nf = b[at], p = at + 1u;
    for (uint32_t i = 0; i < tags_max; i++) val[i] = 0, have[i] = 0;
    for (uint32_t i = 0; i < nf; i++, p += 6u) {
        if (p + 6u > n || b[p + 1u] != 4u) return false;
        if (b[p] < tags_max) val[b[p]] = lagfx_le32(b + p + 2u), have[b[p]] = 1;
    }
    if (end) *end = p;
    return true;
}
static bool vdesc_section(const uint8_t *b, uint32_t n, uint64_t sec, uint32_t *cnt) {
    if (sec + 4u > n) return false;
    uint32_t c = lagfx_le32(b + sec);
    if (c > 64u || sec + 4u + 4ull * c > n) return false;
    *cnt = c;
    return true;
}
static bool decode_vertex_desc(const uint8_t *b, uint32_t limit, lagfx_a64_pdesc_t *out) {
    uint32_t val[8]; uint8_t have[8];
    if (!entry_fields(b, limit, 16u, 8u, val, have, NULL) || !have[3]) return false;
    uint64_t root = 16ull + val[3];
    uint32_t rv[4]; uint8_t rh[4];
    if (root >= limit || !entry_fields(b, limit, (uint32_t)root, 4u, rv, rh, NULL) || !rh[0]) return false;
    uint64_t asec = root + rv[0], lsec = root + rv[1];
    uint32_t na = 0, nl = 0;
    if (!vdesc_section(b, limit, asec, &na) || (rh[1] && !vdesc_section(b, limit, lsec, &nl))) return false;
    out->nattrs = 0, out->stride = 0, out->step_func = 1u, out->step_rate = 1u, out->nstreams = 0;
    for (uint32_t i = 0; i < na; i++) {
        uint64_t e = asec + lagfx_le32(b + asec + 4u + 4u * i);
        uint32_t av[4]; uint8_t ah[4];
        if (e >= limit || !entry_fields(b, limit, (uint32_t)e, 4u, av, ah, NULL)) return false;
        if (av[1] == 0u || av[1] > 64u) continue;   /* format 0 = invalid: the attribute reads nothing */
        if (out->nattrs < LAGFX_A64_PDESC_MAX_ATTRS) out->attrs[out->nattrs++] = (lagfx_a64_vattr_t){ av[1], av[2], av[3] };
    }
    for (uint32_t a = 1; a < out->nattrs; a++) {   /* sorted by offset, like the scan (the pipeline builder matches attributes to the reflected inputs by order) */
        lagfx_a64_vattr_t t = out->attrs[a];
        uint32_t j = a;
        while (j > 0u && out->attrs[j - 1u].off > t.off) { out->attrs[j] = out->attrs[j - 1u]; j--; }
        out->attrs[j] = t;
    }
    if (out->nattrs) {   /* the layout of each buffer the attributes name (stream 0 = the first attribute's buffer after the offset sort) */
        for (uint32_t a = 0; a < out->nattrs; a++) {
            uint32_t q = 0;
            for (; q < out->nstreams; q++) if (out->stream[q].buf == out->attrs[a].bufidx) break;
            if (q == out->nstreams) { out->stream[q].buf = out->attrs[a].bufidx, out->stream[q].stride = 0u, out->stream[q].step_func = 1u, out->stream[q].step_rate = 1u; out->nstreams++; }
        }
        for (uint32_t q = 0; q < out->nstreams; q++) {
            for (uint32_t i = 0; i < nl; i++) {
                uint64_t e = lsec + lagfx_le32(b + lsec + 4u + 4u * i);
                uint32_t lv[4]; uint8_t lh[4];
                if (e >= limit || !entry_fields(b, limit, (uint32_t)e, 4u, lv, lh, NULL)) return false;
                if (lv[0] == out->stream[q].buf && lh[3]) { out->stream[q].stride = lv[3]; if (lh[1]) out->stream[q].step_func = lv[1]; if (lh[2]) out->stream[q].step_rate = lv[2]; break; }
            }
        }
        out->stride = out->stream[0].stride, out->step_func = out->stream[0].step_func, out->step_rate = out->stream[0].step_rate;
    }
    return true;
}

bool lagfx_a64_pdesc_to_vertex_desc(const lagfx_a64_pdesc_t *d, lagfx_pipeline_desc_t *desc, uint32_t *vertex_buffer_index) {
    if (!d->nattrs) return true;
    bool multi = false;
    for (uint32_t a = 1; a < d->nattrs; a++) if (d->attrs[a].bufidx != d->attrs[0].bufidx) multi = true;
    if (multi && (d->nstreams < 2u || d->nstreams > LAGFX_VTX_MAX_BINDINGS)) return false;   /* no per-stream layout (legacy scan) or more streams than bindings: refused, never merged */
    if (vertex_buffer_index) *vertex_buffer_index = d->attrs[0].bufidx;
    desc->n_pso_attrs = (uint8_t)d->nattrs;
    for (uint32_t a = 0; a < d->nattrs; a++) desc->pso_attr_fmt[a] = d->attrs[a].fmt, desc->pso_attr_off[a] = d->attrs[a].off, desc->pso_attr_buf[a] = d->attrs[a].bufidx;
    desc->pso_attr_buf_known = 1u;
    desc->vtx_stride = d->stride;
    /* step function / rate: the defaults (perVertex, 1) are stored as 0 so that they hash like a descriptor that never carried them */
    desc->vtx_step_func_plus1 = d->step_func == 1u ? 0u : (uint8_t)(d->step_func > 250u ? 250u : d->step_func + 1u);
    desc->vtx_step_rate_plus1 = d->step_rate == 1u ? 0u : d->step_rate == 0xffffffffu ? 0xffffffffu : d->step_rate + 1u;
    if (multi) {   /* Vulkan binding j = stream j (order of first appearance); binding 0 repeats the single-stream fields above */
        desc->vtx_nbind = (uint8_t)d->nstreams;
        for (uint32_t j = 0; j < d->nstreams; j++) {
            desc->vtx_b_slot[j] = d->stream[j].buf, desc->vtx_b_stride[j] = d->stream[j].stride;
            desc->vtx_b_step_func_plus1[j] = d->stream[j].step_func == 1u ? 0u : (uint8_t)(d->stream[j].step_func > 250u ? 250u : d->stream[j].step_func + 1u);
            desc->vtx_b_step_rate_plus1[j] = d->stream[j].step_rate == 1u ? 0u : d->stream[j].step_rate == 0xffffffffu ? 0xffffffffu : d->stream[j].step_rate + 1u;
        }
    }
    return true;
}

const char *lagfx_a64_root_status_name(int st) {
    static const char *const n[LAGFX_A64_ROOT_N] = { "n/a", "ok", "malformed", "missing", "same", "bad_type" };
    return st >= 0 && st < LAGFX_A64_ROOT_N ? n[st] : "?";
}

bool lagfx_a64_pdesc_decode(const uint8_t *blob, uint32_t n, bool (*is_fn)(void *ctx, uint32_t ref), void *ctx, lagfx_a64_pdesc_t *out) {
    if (!blob || !out || n < 16u) return false;
    memset(out, 0, sizeof *out);
    out->tag = lagfx_le32(blob), out->size = lagfx_le32(blob + 4), out->ref = lagfx_le32(blob + 8), out->length = lagfx_le32(blob + 12);
    uint32_t limit = out->length && 16ull + out->length <= n ? 16u + out->length : n;   /* the body the header declares, else what we have */

    /* `04 <u32>` tokens naming a function object (x86 object_resolver.c scans `04 XX`; ARM64 object numbers are not limited to a byte). DIAGNOSTIC ONLY for a render
     * pipeline (tag 0xe): the token scan also hits unrelated fields (the root's tag 0 constant 31 / 25 / 19, a vertex format 29, an offset 32 ...), and once such a number
     * is a function object in the task (run 20261126-231501: object 31 became a fragment function after it had been a texture) it is a plausible-looking but WRONG stage
     * function. */
    uint32_t nscan = 0, scan[LAGFX_A64_PDESC_MAX_REFS];
    for (uint32_t i = 16u; i + 5u <= limit && nscan < LAGFX_A64_PDESC_MAX_REFS; i++) {
        if (blob[i] != 0x04u) continue;
        uint32_t v = lagfx_le32(blob + i + 1u);
        if (!v || (is_fn && !is_fn(ctx, v))) continue;
        bool seen = false;
        for (uint32_t k = 0; k < nscan; k++) if (scan[k] == v) { seen = true; break; }
        if (!seen) scan[nscan++] = v;
    }
    memcpy(out->scan, scan, nscan * sizeof scan[0]);
    out->nscan = nscan;
    /* The functions come from the ROOT entry (the first entry after the header; all 37 + 36 tag-0xe PSOs of the device dumps of runs 231501 / 230109 carry tag 1 = vertex
     * function ref and tag 2 = fragment function ref there, tile PSOs (tag 0x33) tag 1 = kernel). A root that does not name two distinct function objects is NOT repaired from
     * the scan: root_status says why and the resolver refuses the pipeline. Only descriptors that have no such root (other tags; a tile PSO without tag 1) fall back to the
     * scanned function tokens, which the is_fn type check already restricts to function objects. */
    uint32_t rv[4]; uint8_t rh[4];
    bool rp = entry_fields(blob, limit, 16u, 4u, rv, rh, NULL);
    out->root_status = LAGFX_A64_ROOT_NA;
    if (rp) out->root_ref1 = rh[1] ? rv[1] : 0u, out->root_ref2 = rh[2] ? rv[2] : 0u;
    if (out->tag == 0xeu) {
        if (!rp) out->root_status = LAGFX_A64_ROOT_MALFORMED;
        else if (!rh[1] || !rh[2] || !rv[1] || !rv[2]) out->root_status = LAGFX_A64_ROOT_MISSING;
        else if (rv[1] == rv[2]) out->root_status = LAGFX_A64_ROOT_SAME;
        else if (is_fn && (!is_fn(ctx, rv[1]) || !is_fn(ctx, rv[2]))) out->root_status = LAGFX_A64_ROOT_BAD_TYPE;
        else out->root_status = LAGFX_A64_ROOT_OK, out->refs[0] = rv[1], out->refs[1] = rv[2], out->nrefs = 2;
    } else if (out->tag == 0x33u && rp && rh[1] && rv[1]) {
        if (is_fn && !is_fn(ctx, rv[1])) out->root_status = LAGFX_A64_ROOT_BAD_TYPE;
        else out->root_status = LAGFX_A64_ROOT_OK, out->refs[0] = rv[1], out->nrefs = 1;
    } else {
        memcpy(out->refs, scan, nscan * sizeof scan[0]);
        out->nrefs = nscan;
    }
    if (!decode_vertex_desc(blob, limit, out)) {   /* not the serialized-descriptor shape: the legacy byte scan */
    out->nattrs = 0, out->stride = 0, out->step_func = 1u, out->step_rate = 1u, out->nstreams = 0;
    /* vertex attributes: `01 04 <fmt> 02 04 <off> 03 04 <bufidx>` (object_resolver.c lagfx_parse_pso_vertex_attrs, same plausibility limits) */
    for (uint32_t i = 16u; i + 18u <= limit; i++) {
        if (blob[i] != 0x01u || blob[i + 1u] != 0x04u || blob[i + 6u] != 0x02u || blob[i + 7u] != 0x04u || blob[i + 12u] != 0x03u || blob[i + 13u] != 0x04u) continue;
        uint32_t fmt = lagfx_le32(blob + i + 2u), off = lagfx_le32(blob + i + 8u), bid = lagfx_le32(blob + i + 14u);
        if (fmt == 0u || fmt > 64u || off > 240u || bid > 30u) continue;
        uint32_t k = 0;
        for (; k < out->nattrs; k++) if (out->attrs[k].off == off && out->attrs[k].bufidx == bid) break;
        if (k < out->nattrs) continue;
        if (out->nattrs < LAGFX_A64_PDESC_MAX_ATTRS) out->attrs[out->nattrs++] = (lagfx_a64_vattr_t){ fmt, off, bid };
        i += 17u;
    }
    for (uint32_t a = 1; a < out->nattrs; a++) {
        lagfx_a64_vattr_t t = out->attrs[a];
        uint32_t j = a;
        while (j > 0u && out->attrs[j - 1u].off > t.off) { out->attrs[j] = out->attrs[j - 1u]; j--; }
        out->attrs[j] = t;
    }
    /* stride: the most repeated plausible `04 <v> 02|01` value (object_resolver.c lagfx_parse_pso_vertex_stride) */
    uint32_t cand[64], hits[64], nc = 0;
    for (uint32_t i = 16u; i + 6u <= limit;) {
        if (blob[i] != 0x04u) { i++; continue; }
        uint32_t val = lagfx_le32(blob + i + 1u);
        uint8_t tag = blob[i + 5u];
        if ((tag == 0x02u || tag == 0x01u) && val >= 8u && val <= 256u && (val & 3u) == 0u) {
            uint32_t k = 0;
            for (; k < nc; k++) if (cand[k] == val) { hits[k]++; break; }
            if (k == nc && nc < 64u) cand[nc] = val, hits[nc] = 1u, nc++;
        }
        i += 6u;
    }
    uint32_t best = 0, bestn = 0;
    for (uint32_t k = 0; k < nc; k++) if (hits[k] > bestn || (hits[k] == bestn && cand[k] > best)) best = cand[k], bestn = hits[k];
    out->stride = best;
    }
    lagfx_a64_decode_color_att(blob, limit, &out->color0);
    return true;
}

/* ---- guest reads ---- */

uint8_t *lagfx_a64_read_payload(lagfx_protocol_t *p, const lagfx_task_entry_t *task, const uint32_t entry[3], uint32_t *len, uint32_t *full_size) {
    uint32_t size = entry[0] >> 8;
    if (full_size) *full_size = size;
    if (!size) return NULL;
    uint32_t n = size > LAGFX_A64_PIPE_MAX_BLOB ? LAGFX_A64_PIPE_MAX_BLOB : size;
    uint8_t *b = malloc(n);
    if (!b) return NULL;
    if (!lagfx_arm64_task_read(p, task, (uint64_t)entry[2] << 32 | entry[1], b, n)) { free(b); return NULL; }
    if (len) *len = n;
    return b;
}

bool lagfx_a64_payload_hash(lagfx_protocol_t *p, const lagfx_task_entry_t *task, const uint32_t entry[3], uint64_t *hash) {
    uint32_t n = 0;
    uint8_t *b = lagfx_a64_read_payload(p, task, entry, &n, NULL);
    if (!b) return false;
    *hash = lagfx_a64_hash64(b, n);
    free(b);
    return true;
}

bool lagfx_a64_is_function_ref(void *ctx, uint32_t ref) {
    lagfx_a64_fnctx_t *c = ctx;
    uint32_t e[3];
    return lagfx_a64_objects_read_entry(c->p, c->task, ref, e) && (e[0] & 0xffu) == LAGFX_A64_OBJ_FUNCTION;
}

uint8_t *lagfx_a64_read_function_lib(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint32_t *lib_len, uint64_t *lib_va) {
    uint32_t e[3];
    uint8_t h[20];
    if (!lagfx_a64_objects_read_entry(p, task, ref, e) || (e[0] & 0xffu) != LAGFX_A64_OBJ_FUNCTION) return NULL;
    lagfx_a64_dump_touch_object(p, task, ref, e);   /* a function object read through a pipeline (tag 116) that no resource list named */
    if (!lagfx_arm64_task_read(p, task, (uint64_t)e[2] << 32 | e[1], h, sizeof h)) return NULL;   /* {u64 off, u32 len, u32 tag, u32 size} (makeFunction) */
    uint64_t va = lagfx_le64(h);
    uint32_t len = lagfx_le32(h + 8);
    if (!len || len > LAGFX_A64_LIB_MAX) return NULL;
    uint8_t *b = malloc(len);
    if (!b) return NULL;
    if (!lagfx_arm64_task_read(p, task, va, b, len)) { free(b); return NULL; }
    if (lib_len) *lib_len = len;
    if (lib_va) *lib_va = va;
    return b;
}


/* A stamp of everything a cached kernel (compute, arm64_compute.c) or render pipeline object (arm64_exec_run.c pipeline_current) is resolved from: the task's address space (root page, object table address), the pipeline's 12-byte entry and descriptor bytes, and for every function ref
 * the descriptor names its entry, its payload and (default; LAGFX_KCACHE_VERIFY_LIB=0 turns it off, for the compute and the render use alike) the library bytes. The guest reuses refs (S26 20261217-025725-013: one ref was a pipeline, a texture
 * and a pipeline again), so (task, ref) alone does not identify a kernel. False = the stamp cannot be computed (pipeline entry / payload / descriptor unreadable): never treated as a match.
 * A function ref that cannot be read is part of the identity (a fixed marker), so it does not make the stamp unknowable; when it becomes readable the stamp changes. */
/* Cost of the identity checks, counters only (GPU-005): who 0 = compute kernel cache, 1 = render pipeline object (once per pipeline and exec, plus once at creation), 2 = render payload hash (every setRenderPipelineState). bytes = bytes hashed by this
 * thread meanwhile; ns = the whole check (guest reads + page walks + hash). One "g7-dep-cost:" line with the periodic diagnostics and at shutdown. No decision reads them. */
static struct { _Atomic uint64_t calls, bytes, ns, max_ns; } g_dc[3];
uint64_t lagfx_a64_dep_cost_begin(uint64_t *h0) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); *h0 = t_hashed; return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
void lagfx_a64_dep_cost_end(int who, uint64_t t0, uint64_t h0) {
    if (who < 0 || who > 2) return;
    uint64_t dummy; const uint64_t dt = lagfx_a64_dep_cost_begin(&dummy) - t0;
    g_dc[who].calls++, g_dc[who].bytes += t_hashed - h0, g_dc[who].ns += dt;
    if (dt > g_dc[who].max_ns) g_dc[who].max_ns = dt;   /* a lost race only loses a maximum */
}
size_t lagfx_a64_dep_cost_line(char *buf, size_t cap) {
    if (!buf || !cap || !(g_dc[0].calls + g_dc[1].calls + g_dc[2].calls)) return 0;
    static const char *const nm[3] = { "compute_stamp", "render_stamp", "render_payload" };
    size_t o = (size_t)snprintf(buf, cap, "g7-dep-cost:");
    for (int i = 0; i < 3 && o < cap; i++) o += (size_t)snprintf(buf + o, cap - o, " %s[calls=%llu kib=%llu ms=%.2f max_us=%.1f]", nm[i], (unsigned long long)g_dc[i].calls, (unsigned long long)(g_dc[i].bytes >> 10), (double)g_dc[i].ns / 1e6, (double)g_dc[i].max_ns / 1e3);
    return o < cap ? o : cap - 1;
}
static bool dep_stamp(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint64_t *out);
bool lagfx_a64_pipeline_dep_stamp_for(int who, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint64_t *out) {
    uint64_t h0; const uint64_t t0 = lagfx_a64_dep_cost_begin(&h0);
    const bool ok = dep_stamp(p, task, ref, out);
    lagfx_a64_dep_cost_end(who, t0, h0);
    return ok;
}
bool lagfx_a64_pipeline_dep_stamp(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint64_t *out) { return lagfx_a64_pipeline_dep_stamp_for(0, p, task, ref, out); }
static bool dep_stamp(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, uint64_t *out) {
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

/* True when the module decorates a variable BuiltIn PrimitiveId (OpDecorate <id> BuiltIn 7). */
static bool spv_decorates_primitive_id(const uint8_t *spv, size_t len) {
    if (!spv || len < 20u || (len & 3u)) return false;
    const uint32_t *w = (const uint32_t *)(const void *)spv; size_t n = len / 4u;
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffffu, wc = w[i] >> 16;
        if (!wc || i + wc > n) break;
        if (op == 71u && wc >= 4u && w[i + 2] == 11u && w[i + 3] == 7u) return true;
        i += wc;
    }
    return false;
}

/* ---- descriptor binding map (pure; shared by the resolver and examples/dump-draws) ---- */

/* Per stage: the reflected set-0 bindings in binding order, each matched to the n-th Metal argument of its KIND (buffer / texture / sampler) from Apple's arg
 * metadata. By kind, not by position: the translator emits an extra sampler binding for an inline `constexpr sampler` that has no argument; such a sampler
 * gets metal_index -1 = the default sampler. Appends to bind[*n_bind]; on a failure the entries already appended stay (the pipeline is dropped anyway). */
int lagfx_a64_map_stage_bindings(const uint8_t *spv, size_t len, int st, const lagfx_air_arg_binding_t *ab, size_t nab, bool have_local_read, bool have_storage_img_write,
                                 lagfx_a64_bind_t *bind, uint32_t *n_bind, int *fbf_why) {
    lagfx_spv_binding_t tmp[LAGFX_A64_MAX_REFLECT];
    size_t nt = lagfx_spv_reflect_bindings(spv, len, tmp, LAGFX_A64_MAX_REFLECT);
    if (nt > LAGFX_A64_MAX_REFLECT) return LAGFX_A64_MAP_FAIL;   /* reflect returns the TOTAL: more than the buffer holds must fail, not be truncated */
    for (size_t a = 1; a < nt; a++) { lagfx_spv_binding_t x = tmp[a]; size_t b = a; while (b && tmp[b - 1].binding > x.binding) tmp[b] = tmp[b - 1], b--; tmp[b] = x; }
    uint32_t nth[6] = { 0, 0, 0, 0, 0, 0 };   /* by lagfx_spv_binding_kind_t */
    lagfx_spv_cxs_t cx[LAGFX_CONSTEXPR_SAMPLER_MAX];
    size_t ncx = lagfx_spv_reflect_constexpr_samplers(spv, len, cx, LAGFX_CONSTEXPR_SAMPLER_MAX);
    if (ncx > LAGFX_CONSTEXPR_SAMPLER_MAX) ncx = LAGFX_CONSTEXPR_SAMPLER_MAX;
    for (size_t t = 0; t < nt; t++) {
        if (tmp[t].set != 0u) continue;
        if (t && tmp[t - 1].set == 0u && tmp[t - 1].binding == tmp[t].binding) continue;   /* byte-buffer views of one buffer alias its binding (translator): ONE descriptor and ONE Metal argument, not one per view */
        if (tmp[t].kind == LAGFX_SPV_BINDING_INPUT_ATTACHMENT) {   /* framebuffer fetch: the input attachment with InputAttachmentIndex n reads colour attachment n of the current pass */
            int why = lagfx_a64_fbfetch_check(st, have_local_read, tmp[t].role_index, *n_bind);
            if (why != LAGFX_A64_FBF_OK) { if (fbf_why) *fbf_why = why; return LAGFX_A64_MAP_FBFETCH; }
            bind[*n_bind].binding = (uint8_t)tmp[t].binding, bind[*n_bind].kind = (uint8_t)LAGFX_SPV_BINDING_INPUT_ATTACHMENT, bind[*n_bind].writable = 0;
            bind[*n_bind].stage = 1, bind[*n_bind].metal_index = (int16_t)tmp[t].role_index;
            bind[*n_bind].ia_class = tmp[t].sampled_class;
            (*n_bind)++;
            continue;
        }
        if (tmp[t].kind != LAGFX_SPV_BINDING_STORAGE_BUFFER && tmp[t].kind != LAGFX_SPV_BINDING_SAMPLED_IMAGE && tmp[t].kind != LAGFX_SPV_BINDING_SAMPLER &&
            tmp[t].kind != LAGFX_SPV_BINDING_STORAGE_IMAGE) return LAGFX_A64_MAP_FAIL;
        if (tmp[t].kind == LAGFX_SPV_BINDING_STORAGE_IMAGE && (st == 0 || !have_storage_img_write)) return st == 0 ? LAGFX_A64_MAP_VERTEX_RES : LAGFX_A64_MAP_FAIL;   /* fragment writes only; needs the device features */
        if (*n_bind >= LAGFX_A64_MAX_BINDINGS || tmp[t].binding > 255u) return LAGFX_A64_MAP_FAIL;
        uint8_t want = tmp[t].kind == LAGFX_SPV_BINDING_STORAGE_BUFFER ? 1 : (tmp[t].kind == LAGFX_SPV_BINDING_SAMPLED_IMAGE || tmp[t].kind == LAGFX_SPV_BINDING_STORAGE_IMAGE) ? 2 : 3;
        uint8_t want_w = tmp[t].kind == LAGFX_SPV_BINDING_STORAGE_IMAGE;   /* textures split by access: written ones are storage images */
        if (tmp[t].kind == LAGFX_SPV_BINDING_SAMPLER) {   /* a constexpr sampler of the shader: no Metal slot; the host builds the VkSampler from the decoded AIR word */
            size_t q = 0;
            while (q < ncx && cx[q].binding != tmp[t].binding) q++;
            if (q < ncx) {
                bind[*n_bind].binding = (uint8_t)tmp[t].binding, bind[*n_bind].kind = (uint8_t)tmp[t].kind, bind[*n_bind].stage = (uint8_t)st, bind[*n_bind].metal_index = -1;
                bind[*n_bind].writable = 0, bind[*n_bind].cxs = 1, bind[*n_bind].cxs_raw = cx[q].raw;
                (*n_bind)++;
                continue;
            }
        }
        uint32_t n = nth[tmp[t].kind]++, seen = 0;
        int midx = -1; uint8_t wr = 0;
        for (size_t k = 0; k < nab; k++) if (ab[k].kind == want && (want != 2 || ab[k].written == want_w) && seen++ == n) { midx = ab[k].metal_index; wr = ab[k].written; break; }
        if (midx > 31 || (midx < 0 && tmp[t].kind != LAGFX_SPV_BINDING_SAMPLER)) return LAGFX_A64_MAP_FAIL;   /* a buffer/texture nobody can feed */
        bind[*n_bind].binding = (uint8_t)tmp[t].binding;
        bind[*n_bind].kind = (uint8_t)tmp[t].kind;
        bind[*n_bind].stage = (uint8_t)st;
        bind[*n_bind].metal_index = (int16_t)midx;
        bind[*n_bind].img_class = (uint8_t)((tmp[t].kind == LAGFX_SPV_BINDING_SAMPLED_IMAGE || tmp[t].kind == LAGFX_SPV_BINDING_STORAGE_IMAGE) ? tmp[t].sampled_class : 0u);
        bind[*n_bind].cxs = 0, bind[*n_bind].cxs_raw = 0, bind[*n_bind].dim3 = (uint8_t)(tmp[t].kind == LAGFX_SPV_BINDING_SAMPLED_IMAGE && tmp[t].image_dim == 2u);
        bind[*n_bind].arr = (uint8_t)(tmp[t].kind == LAGFX_SPV_BINDING_SAMPLED_IMAGE && tmp[t].image_dim == 1u && tmp[t].image_arrayed);   /* Dim3D sampled image: needs a 3D view */
        /* writable = the arg metadata allows writes (air.write / air.read_write: every non-const `device T *`) AND the translated module has a use that may write through the
         * binding (reflect may_write). Metadata alone over-reports: VfxXgh's `vertex_buffer` is air.read_write, yet the function is `readonly` and its SPIR-V never stores to it. */
        bind[*n_bind].writable = tmp[t].kind == LAGFX_SPV_BINDING_STORAGE_BUFFER ? (uint8_t)(wr && tmp[t].may_write) : 0u;
        (*n_bind)++;
    }
    return LAGFX_A64_MAP_OK;
}

/* A runtime-specialized fragment module must present the SAME resource contract as the original module the pipeline's layout / descriptor writes were made for. The binding number of
 * an input attachment has no meaning (it is identified by InputAttachmentIndex, see lagfx_a64_fbfetch_check), so those are renumbered to the original's number for the same colour
 * attachment; every other resource must already carry the original's binding number and kind. false = some resource of the module is not in the original's table (the module is not
 * used). Rewrites `spv` in place (module already offset by the fragment binding base). */
bool lagfx_a64_conform_spec_bindings(uint8_t *spv, size_t len, const lagfx_a64_bind_t *bind, uint32_t nb) {
    if (!spv || len < 20u || (len & 3u)) return false;
    uint32_t *sw = (uint32_t *)(void *)spv;   /* the caller's buffer is a malloc'ed SPIR-V: word aligned */
    const size_t nw = len / 4u;
    struct { uint32_t id, ia, bpos; bool has_ia, has_b; } v[64]; unsigned nv = 0;
    for (size_t i = 5; i < nw;) {
        const uint32_t op = sw[i] & 0xffffu, n = sw[i] >> 16;
        if (!n || i + n > nw) return false;
        if (op == 71u && n >= 4u && (sw[i + 2] == 43u || sw[i + 2] == 33u)) {   /* OpDecorate id InputAttachmentIndex / Binding */
            unsigned k = 0; while (k < nv && v[k].id != sw[i + 1]) k++;
            if (k == nv) { if (nv == 64u) return false; v[nv].id = sw[i + 1], v[nv].has_ia = v[nv].has_b = false, nv++; }
            if (sw[i + 2] == 43u) v[k].ia = sw[i + 3], v[k].has_ia = true; else v[k].bpos = (uint32_t)(i + 3), v[k].has_b = true;
        }
        i += n;
    }
    for (unsigned k = 0; k < nv; k++) {
        if (!v[k].has_ia || !v[k].has_b) continue;
        unsigned j = 0; while (j < nb && !(bind[j].kind == LAGFX_A64_BIND_INPUT && bind[j].stage == 1u && bind[j].metal_index == (int16_t)v[k].ia)) j++;
        if (j == nb) return false;   /* reads an attachment the original did not */
        sw[v[k].bpos] = bind[j].binding;
    }
    lagfx_spv_binding_t tmp[LAGFX_A64_MAX_REFLECT];
    const size_t nt = lagfx_spv_reflect_bindings(spv, len, tmp, LAGFX_A64_MAX_REFLECT);
    if (nt > LAGFX_A64_MAX_REFLECT) return false;
    for (size_t t = 0; t < nt; t++) {
        if (tmp[t].set != 0u) return false;
        unsigned j = 0; while (j < nb && !(bind[j].binding == tmp[t].binding && bind[j].kind == (uint8_t)tmp[t].kind && bind[j].stage == 1u)) j++;
        if (j == nb) return false;
    }
    return true;
}

/* Runtime specialization of a fragment function (arm64_exec_run.h spec_fs; pure CPU): AIR-level constant propagation of the Buffer0 config (air_spec.c), translated with the same
 * settings as the original (vs_keys, demote, narrow, fragment binding base). Cached process-wide by (shader pair + translator settings, the config bytes the module depends on).
 * Fails closed: a specialization that cannot be translated yields no module (the caller keeps the existing behaviour); the reference-stub fallback of the translator is off here.
 * Returns 1 = module (*rid its identity; *spv, when asked, a malloc'ed copy), 0 = nothing to fold / not applicable, -1 = failed. Declined and failed results are cached per exact config. */
int lagfx_a64_spec_fs_build(const uint8_t *bc, size_t bc_len, const lagfx_stage_keys_t *vkeys, uint32_t fbase, uint64_t vs_hash, uint64_t fs_hash, bool demote, bool narrow,
                            const uint8_t *cfg, uint32_t len, uint64_t *rid, uint8_t **spv, size_t *sz) {
    if (!bc || !bc_len || !cfg || !len || len > LAGFX_AIR_SPEC_MAX_CFG) return 0;
    const uint64_t ctxk[4] = { vs_hash, fs_hash, (uint64_t)demote | (uint64_t)narrow << 1 | (uint64_t)(vkeys ? vkeys->typed : 0) << 2 | (uint64_t)fbase << 8, len };
    const uint64_t ctx = lagfx_specrt_hash(ctxk, sizeof ctxk);
    lagfx_specrt_hit_t hit;
    if (lagfx_specrt_find(ctx, cfg, len, &hit, spv)) {
        if (hit.status != 1) return hit.status;
        if (rid) *rid = hit.spv_hash;
        if (sz) *sz = hit.spv_bytes;
        return spv && !*spv ? -1 : 1;
    }
    uint8_t *out = NULL; size_t osz = 0; int st = -1; uint8_t mask[LAGFX_SPECRT_CFG_MAX]; memset(mask, 0, sizeof mask);
    lagfx_air_module_t *m = NULL; lagfx_air_spec_info_t info;
    if (lagfx_air_module_open(bc, bc_len, &m) != LAGFX_OK || !m) goto done;
    memset(&info, 0, sizeof info);
    const lagfx_status_t ss = lagfx_air_specialize_buffer(m, 0, cfg, len, &info);
    if (ss != LAGFX_OK || !info.changed) { st = ss == LAGFX_OK ? 0 : -1; goto done; }   /* nothing to fold / not understood: the module is untouched, not used */
    memcpy(mask, info.mask, sizeof mask);
    lagfx_air2spv_set_discard_demote(demote), lagfx_air2spv_set_narrow_int64(narrow ? 1 : 0), lagfx_air2spv_set_no_stub_fallback(1);
    const lagfx_status_t ts = lagfx_air2spv_translate_module_ex(m, vkeys, &out, &osz);
    lagfx_air2spv_set_no_stub_fallback(0);
    if (ts != LAGFX_OK || !out || !osz || (osz & 3u)) { free(out); out = NULL; goto done; }
    lagfx_spv_offset_bindings(out, osz, fbase);
    st = 1;
done:
    lagfx_air_module_free(m);
    if (st != 1) { lagfx_specrt_put(ctx, cfg, len, NULL, st, NULL, 0); free(out); return st; }
    (void)lagfx_specrt_put(ctx, cfg, len, mask, 1, out, osz);   /* false = over the byte cap: still usable now, rebuilt on the next draw */
    if (rid) *rid = lagfx_specrt_hash(out, osz);
    if (sz) *sz = osz;
    if (spv) *spv = out; else free(out);
    return 1;
}

/* ---- the resolver (Vulkan) ---- */

#ifndef LAGFX_HAVE_VULKAN
bool lagfx_a64_pipeline_resolve(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, const uint32_t entry[3], lagfx_a64_pipeline_src_t *out) {
    (void)ctx; (void)p; (void)task; (void)ref; (void)entry; (void)out;
    return false;
}
#else

#include "../device.h"
#include "arm64_tile.h"
#include "../vulkan/instance.h"
#include "../vulkan/descriptor_layout.h"
#include "../vulkan/pipeline_bundle.h"
#include "../vulkan/spv_ssa.h"
#include "../air/bitcode_reader.h"
#include "../air2spv/translate.h"
#include "../air2spv/spv_reflect.h"
#include "../air2spirv/metallib_extract.h"
#include <vulkan/vulkan.h>

#define CNTP(p) ((p)->diag2.exec.pipe)

typedef struct {
    VkDevice dev;
    VkShaderModule vs, fs;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout pl;
    char vname[64], fname[64];
    uint8_t *vspv, *fspv; size_t vsz, fsz;   /* the SPIR-V the modules were made from (diagnostics of a failed vkCreateGraphicsPipelines; owned) */
    lagfx_pipeline_diag_t diag;              /* failure bundle inputs (only filled when the bundle option is on: pipeline_bundle.h) */
    uint8_t *vbc, *fbc;                      /* copies of the AIR bitcode, same condition (owned) */
    char vfn[96], ffn[96], origin[96];
    uint8_t *sbc; size_t sbc_len;            /* the fragment AIR kept for runtime specialization (spec_fs; only for a large fragment module that has a buffer-0 argument; owned) */
    lagfx_stage_keys_t vkeys; uint32_t fbase; uint64_t vs_hash, fs_hash;   /* what the fragment translation was made with (stage-in linking, the fragment binding base) */
} pres_t;

static void pres_release(void *u) {
    pres_t *r = u;
    if (!r) return;
    if (r->pl) vkDestroyPipelineLayout(r->dev, r->pl, NULL);
    if (r->dsl) vkDestroyDescriptorSetLayout(r->dev, r->dsl, NULL);
    if (r->vs) vkDestroyShaderModule(r->dev, r->vs, NULL);
    if (r->fs) vkDestroyShaderModule(r->dev, r->fs, NULL);
    free(r->sbc);
    free(r->vspv); free(r->fspv); free(r->vbc); free(r->fbc);
    free(r);
}

/* The first OpEntryPoint's name (so the module is used under the name the translator gave it). */
static bool spv_entry_name(const uint8_t *spv, size_t n, char *out, size_t cap) {
    if (n < 20u || (n & 3u)) return false;
    for (size_t w = 5; w * 4u + 4u <= n;) {
        uint32_t ins = lagfx_le32(spv + w * 4u), op = ins & 0xffffu, wc = ins >> 16;
        if (!wc || (w + wc) * 4u > n) return false;
        if (op == 15u && wc >= 4u) {   /* OpEntryPoint model id name... */
            size_t room = (size_t)(wc - 3u) * 4u;
            const char *s = (const char *)spv + (w + 3u) * 4u;
            size_t l = strnlen(s, room);
            if (l >= cap || l == room) return false;
            memcpy(out, s, l + 1u);
            return true;
        }
        w += wc;
    }
    return false;
}

/* True if the SPIR-V decorates a variable BuiltIn PointSize. */
static bool spv_writes_point_size(const uint8_t *spv, size_t n) {
    if (n < 20u || (n & 3u)) return false;
    for (size_t w = 5; w * 4u + 4u <= n;) {
        uint32_t ins = lagfx_le32(spv + w * 4u), op = ins & 0xffffu, wc = ins >> 16;
        if (!wc || (w + wc) * 4u > n) return false;
        if (op == 71u && wc >= 4u && lagfx_le32(spv + (w + 2u) * 4u) == 11u && lagfx_le32(spv + (w + 3u) * 4u) == 1u) return true;   /* OpDecorate id BuiltIn PointSize */
        w += wc;
    }
    return false;
}

typedef struct {
    uint8_t *lib; uint32_t len;
    lagfx_metallib_function_t fn[8]; size_t nfn;
} lib_t;

/* Translates one function (AIR bitcode) with the in-process air2spv translator; also returns its Metal resource map. */
static bool translate(lagfx_protocol_t *p, const lagfx_metallib_function_t *f, const lagfx_stage_keys_t *vs_keys, lagfx_stage_keys_t *keys_out, uint8_t **spv, size_t *sz, lagfx_air_arg_binding_t *ab, size_t *nab) {
    lagfx_air_module_t *m = NULL;
    *nab = 0;
    if (lagfx_air_module_open(f->bitcode, f->bitcode_len, &m) != LAGFX_OK || !m) { CNTP(p).rf_module++; return false; }
    if (keys_out && !lagfx_air_stage_keys(m, true, keys_out)) memset(keys_out, 0, sizeof *keys_out);   /* vertex: its output keys, for the paired fragment */
    lagfx_stage_link_totals_t l0, l1;
    lagfx_air2spv_link_totals(&l0);
    lagfx_discard_totals_t d0, d1;
    lagfx_air2spv_discard_totals(&d0);
    {   /* air.discard_fragment: OpDemoteToHelperInvocation where the device enabled shaderDemoteToHelperInvocation, else OpKill (S06) */
        lagfx_device_t *dv = (lagfx_device_t *)p->dev;
        lagfx_air2spv_set_discard_demote(dv && dv->vk && (dv->vk->caps_enabled & LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_DEMOTE)));
    }
    {   /* a device without shaderInt64: i64 (index / address math) is translated as 32-bit; genuine 64-bit data is refused by the translator. The capability gate below stays. */
        lagfx_device_t *dv = (lagfx_device_t *)p->dev;
        bool narrow = dv && dv->vk && !(dv->vk->caps_enabled & LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_INT64)) && !(getenv("LAGFX_NO_INT64_NARROW") && !strcmp(getenv("LAGFX_NO_INT64_NARROW"), "1"));
        lagfx_air2spv_set_narrow_int64(narrow ? 1 : 0);
    }
    lagfx_status_t st = lagfx_air2spv_translate_module_ex(m, vs_keys, spv, sz);   /* fragment: stage-in Locations follow the vertex keys; a typed vs_keys also links the interface types */
    lagfx_air2spv_link_totals(&l1);   /* process-wide counters: the delta is this translation's (resolution runs on one thread) */
    lagfx_air2spv_discard_totals(&d1);
    CNTP(p).discard_demote += d1.demote - d0.demote; CNTP(p).discard_kill += d1.kill - d0.kill; CNTP(p).discard_dropped += d1.dropped - d0.dropped;
    CNTP(p).link_mismatch_fixed += l1.mismatch_fixed - l0.mismatch_fixed; CNTP(p).link_missing_zeroed += l1.missing_zeroed - l0.missing_zeroed; CNTP(p).link_unlinked += l1.unlinked - l0.unlinked;
    if (st == LAGFX_OK && *spv) {
        *nab = lagfx_air_arg_bindings(m, ab, LAGFX_A64_MAX_ARGS);
        if (*nab > LAGFX_A64_MAX_ARGS) *nab = LAGFX_A64_MAX_ARGS;
    }
    lagfx_air_module_free(m);
    if (st != LAGFX_OK || !*spv || !*sz) {
        const char *why = lagfx_air2spv_last_narrow_refusal();
        const char *dd = getenv("LAGFX_ARM64_DUMP_DIR");
        if (!dd || !dd[0]) dd = getenv("LAGFX_AIR_CAPTURE_DIR");   /* selective capture (rejected AIR + pipeline-failure bundles only), independent of the full dump option */
        unsigned long long h = (unsigned long long)lagfx_a64_hash64(f->bitcode, f->bitcode_len);
        LAGFX_WARN("arm64 translate: '%s' (bitcode hash %016llx) not translated (status %d%s%s)", f->name, h, (int)st, why[0] ? ", Int64 narrowing refusal: " : "", why);
        if (dd && dd[0] && f->bitcode) {   /* the AIR that failed, named by its content hash (a pipeline ref can be reused by another guest task) */
            char path[512]; snprintf(path, sizeof path, "%s/xlatereject_%016llx.air.bc", dd, h);
            FILE *fp = fopen(path, "wb"); if (fp) { fwrite(f->bitcode, 1, f->bitcode_len, fp); fclose(fp); }
        }
        free(*spv); *spv = NULL; CNTP(p).rf_translate++; return false;
    }
    CNTP(p).xlate_air2spv++;
    /* OPT-IN (LAGFX_SPV_SSA=1..4, default OFF: nothing below runs and the module is the translator's, byte for byte): Function variables -> SSA, see src/vulkan/spv_ssa.h. A failure keeps the original. */
    if (lagfx_spv_ssa_env_mode()) lagfx_spv_ssa_apply_env(spv, sz, keys_out ? "vertex" : "fragment");
    return true;
}

#define SPECRT_MIN_FS_SPV 65536u   /* only a fragment module the Adreno driver may refuse (the A2Xghfc uber module is 286 KB) is worth keeping the AIR for */
static int spec_fs_cb(const lagfx_a64_pipeline_src_t *src, lagfx_protocol_t *p, const uint8_t *cfg, uint32_t len, uint64_t *rid, uint8_t **spv, size_t *sz) {
    pres_t *r = src ? src->user : NULL;
    if (!r || !r->sbc) return 0;
    lagfx_device_t *dv = (lagfx_device_t *)p->dev;
    const bool demote = dv && dv->vk && (dv->vk->caps_enabled & LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_DEMOTE));
    const bool narrow = dv && dv->vk && !(dv->vk->caps_enabled & LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_INT64)) && !(getenv("LAGFX_NO_INT64_NARROW") && !strcmp(getenv("LAGFX_NO_INT64_NARROW"), "1"));
    return lagfx_a64_spec_fs_build(r->sbc, r->sbc_len, &r->vkeys, r->fbase, r->vs_hash, r->fs_hash, demote, narrow, cfg, len, rid, spv, sz);
}

bool lagfx_a64_pipeline_resolve(void *ctx, lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t ref, const uint32_t entry[3], lagfx_a64_pipeline_src_t *out) {
    (void)ctx; (void)ref;
    bool ok = false;
    uint8_t *blob = NULL, *vspv = NULL, *fspv = NULL;
    size_t vsz = 0, fsz = 0, nvab = 0, nfab = 0;
    lagfx_air_arg_binding_t vab[LAGFX_A64_MAX_ARGS], fab[LAGFX_A64_MAX_ARGS];
    lib_t libs[LAGFX_A64_PDESC_MAX_REFS];
    uint32_t nlib = 0;
    pres_t *r = NULL;
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    struct lagfx_vk_state *vk = dev ? dev->vk : NULL;
    CNTP(p).resolve_failed++;   /* turned back into resolved on success */
    if (!vk || !vk->initialized || vk->device == VK_NULL_HANDLE) { CNTP(p).rf_no_vulkan++; return false; }

    uint32_t blen = 0, full = 0;
    blob = lagfx_a64_read_payload(p, task, entry, &blen, &full);
    lagfx_a64_pdesc_t d;
    lagfx_a64_fnctx_t fc = { p, task };
    if (!blob || blen < 16u || full > LAGFX_A64_PIPE_MAX_BLOB) { CNTP(p).rf_no_blob++; goto done; }
    if (!lagfx_a64_pdesc_decode(blob, blen, lagfx_a64_is_function_ref, &fc, &d)) { CNTP(p).rf_no_blob++; goto done; }
    if ((d.tag == 0xeu || d.tag == 0x33u) && d.root_status != LAGFX_A64_ROOT_OK && d.root_status != LAGFX_A64_ROOT_NA) {   /* the root entry does not name the stage functions: refuse, never guess from the token scan */
        CNTP(p).rf_root[d.root_status]++;
        LAGFX_WARN("arm64 pipeline %u: descriptor root does not name valid stage functions (%s: tag1=%u tag2=%u; %u scanned function tokens ignored); pipeline refused", ref, lagfx_a64_root_status_name(d.root_status), d.root_ref1, d.root_ref2, d.nscan);
        goto done;
    }
    if (d.tag == 0x33u) { ok = lagfx_a64_tile_resolve(p, task, ref, blob, blen, &d, out); goto done; }   /* tile pipeline: a compute kernel (arm64_tile.c) */
    if (d.tag != 0xeu) { CNTP(p).rf_bad_tag++; goto done; }
    if (!d.nrefs) { CNTP(p).rf_no_refs++; goto done; }

    const lagfx_metallib_function_t *vf = NULL, *ff = NULL;
    for (uint32_t i = 0; i < 2u && i < d.nrefs; i++) {   /* refs[0] = tag 1 must yield a vertex function, refs[1] = tag 2 a fragment function; no other ref is tried */
        lib_t *l = &libs[nlib];
        memset(l, 0, sizeof *l);
        l->lib = lagfx_a64_read_function_lib(p, task, d.refs[i], &l->len, NULL);
        if (!l->lib) continue;
        nlib++;
        if (lagfx_metallib_extract_functions(l->lib, l->len, l->fn, 8, &l->nfn) != LAGFX_OK) continue;
        for (size_t k = 0; k < l->nfn && k < 8; k++) {
            if (!l->fn[k].bitcode || !l->fn[k].bitcode_len) continue;
            if (i == 0 && !vf && l->fn[k].stage == LAGFX_METALLIB_STAGE_VERTEX) vf = &l->fn[k];
            if (i == 1 && !ff && l->fn[k].stage == LAGFX_METALLIB_STAGE_FRAGMENT) ff = &l->fn[k];
        }
    }
    if (!nlib) { CNTP(p).rf_no_lib++; goto done; }
    if (!vf || !ff) { CNTP(p).rf_no_stage++; CNTP(p).rf_root_stage++; LAGFX_WARN("arm64 pipeline %u: root tag1=%u / tag2=%u name no vertex / fragment function (vertex %s, fragment %s); pipeline refused", ref, d.refs[0], d.refs[1], vf ? "ok" : "wrong stage", ff ? "ok" : "wrong stage"); goto done; }
    lagfx_stage_keys_t vkeys;
    memset(&vkeys, 0, sizeof vkeys);
    if (!translate(p, vf, NULL, &vkeys, &vspv, &vsz, vab, &nvab)) goto done;
    {   /* LAGFX_A64_NO_STAGE_LINK=1: untyped keys -> the fragment translator keeps its pre-linker behaviour (Locations by key, no conversion, no zeroed inputs) */
        const char *nl = getenv("LAGFX_A64_NO_STAGE_LINK");
        if (nl && nl[0] && nl[0] != '0') vkeys.typed = 0;
    }
    if (!translate(p, ff, &vkeys, NULL, &fspv, &fsz, fab, &nfab)) goto done;
    {   /* device-capability gate: a module that declares a capability the device was not created with must not reach vkCreateShaderModule / a pipeline */
        uint32_t nv, nf;
        bool okv = lagfx_spv_required_caps_ex(vspv, vsz, &nv), okf = lagfx_spv_required_caps_ex(fspv, fsz, &nf);
        if (!okv || !okf) { CNTP(p).rf_missing_cap++; LAGFX_WARN("arm64 pipeline %u: shader module could not be analysed for capabilities; pipeline not built", ref); goto done; }
        uint32_t need = nv | nf;
        uint32_t miss = need & ~vk->caps_enabled;
        if (miss) {
            for (unsigned c = 0; c < LAGFX_VK_CAP_COUNT; c++) if (miss & LAGFX_VK_CAP_BIT(c)) CNTP(p).stub_missing_cap[c]++;
            CNTP(p).rf_missing_cap++;
            LAGFX_WARN("arm64 pipeline %u: shader needs device capabilities that are not enabled (mask 0x%x); pipeline not built, its draws are skipped", ref, miss);
            {   /* what the rejected pair is, and (for Int64) where the 64-bit integers are used; the modules are saved when LAGFX_ARM64_DUMP_DIR is set, so the same pair can be replayed on S26 and S8 */
                char rep[2][200] = { "", "" };
                if (miss & LAGFX_VK_CAP_BIT(LAGFX_VK_CAP_INT64)) lagfx_spv_int64_report(vspv, vsz, rep[0], sizeof rep[0]), lagfx_spv_int64_report(fspv, fsz, rep[1], sizeof rep[1]);
                LAGFX_WARN("arm64 pipeline %u: rejected pair vs='%s' (need 0x%x, bitcode hash %016llx) fs='%s' (need 0x%x, hash %016llx)%s%s%s%s%s%s", ref, vf->name, nv, (unsigned long long)lagfx_a64_hash64(vf->bitcode, vf->bitcode_len),
                           ff->name, nf, (unsigned long long)lagfx_a64_hash64(ff->bitcode, ff->bitcode_len), rep[0][0] ? " vs " : "", rep[0], rep[0][0] ? "; fs " : "", rep[1], "", "");
                const char *dd = getenv("LAGFX_ARM64_DUMP_DIR");
                if (dd && dd[0]) {
                    char path[512]; const struct { const char *tag; const void *d; size_t n; } f[] = { { "vs.spv", vspv, vsz }, { "fs.spv", fspv, fsz }, { "vs.air.bc", vf->bitcode, vf->bitcode_len }, { "fs.air.bc", ff->bitcode, ff->bitcode_len } };
                    for (unsigned q = 0; q < 4u; q++) {
                        snprintf(path, sizeof path, "%s/capreject_%016llx_%016llx_%s", dd, (unsigned long long)lagfx_a64_hash64(vf->bitcode, vf->bitcode_len), (unsigned long long)lagfx_a64_hash64(ff->bitcode, ff->bitcode_len), f[q].tag);
                        FILE *fp = fopen(path, "wb"); if (fp) { fwrite(f[q].d, 1, f[q].n, fp); fclose(fp); }
                    }
                }
            }
            goto done;
        }
    }

    /* vertex layout: one Vulkan stream (the builder's limit), fed by the Metal buffer slot the attributes name */
    memset(out, 0, sizeof *out);
    snprintf(out->vs_name, sizeof out->vs_name, "%s", vf->name), snprintf(out->fs_name, sizeof out->fs_name, "%s", ff->name);   /* diagnostics: names the shader pair in logs */
    out->vs_hash = lagfx_a64_hash64(vf->bitcode, vf->bitcode_len), out->fs_hash = lagfx_a64_hash64(ff->bitcode, ff->bitcode_len);
    lagfx_spv_vertex_input_t vin[8];
    size_t nvi = lagfx_spv_reflect_vertex_inputs(vspv, vsz, vin, 8);
    if (nvi > 8u) nvi = 8u;
    for (size_t v = 0; v < nvi; v++) out->desc.vtx_in_loc[v] = (uint8_t)vin[v].location, out->desc.vtx_in_comp[v] = (uint8_t)vin[v].components, out->desc.vtx_in_class[v] = vin[v].scalar_class,
        out->desc.vtx_in_src_known[v] = vin[v].has_src_offset, out->desc.vtx_in_src_unfed[v] = vin[v].src_unfed, out->desc.vtx_in_src_off[v] = vin[v].src_offset,
        out->desc.vtx_in_buf_known[v] = vin[v].has_src_buffer, out->desc.vtx_in_buf[v] = vin[v].src_buffer;
    out->desc.n_vtx_inputs = (uint8_t)nvi;
    out->desc.pso_attrs_serialized = nvi ? 1u : 0u;   /* the descriptor is the layout source: a reflected input without a decoded attribute fails the pipeline (lagfx_pipeline_vertex_input) */
    if (nvi && d.nattrs) {
        if (!lagfx_a64_pdesc_to_vertex_desc(&d, &out->desc, &out->vertex_buffer_index)) { CNTP(p).rf_multi_stream++; goto done; }
    }

    /* descriptor bindings: fragment bindings move to a range disjoint from the vertex module's (as the x86 draw path does), then the merged set-0 layout */
    const uint32_t fbase = lagfx_a64_frag_base(vspv, vsz);
    lagfx_spv_offset_bindings(fspv, fsz, fbase);
    const uint8_t *blobs[2] = { vspv, fspv };
    const size_t lens[2] = { vsz, fsz };
    r = calloc(1, sizeof *r);
    if (!r) goto done;
    r->dev = vk->device;
    {   /* the pipeline's binding table: one derivation (shared allocator), refused loudly when a set+binding holds two descriptor types; its key identifies the layout in the pipeline caches */
        VkDescriptorSetLayoutBinding lb[LAGFX_LAYOUT_MAX_BINDINGS];
        uint32_t nlb = 0;
        lagfx_layout_info_t li;
        if (lagfx_layout_derive(blobs, lens, 2, lb, LAGFX_LAYOUT_MAX_BINDINGS, &nlb, &li) != LAGFX_OK) { CNTP(p).rf_layout++; LAGFX_WARN("arm64 pipeline %u: invalid descriptor binding table, pipeline refused:\n%s", ref, li.report); goto done; }
        out->layout_key = li.key;
    }
    if (lagfx_build_pipeline_layout_from_spv(vk->device, blobs, lens, 2, &r->dsl, &r->pl) != LAGFX_OK) { CNTP(p).rf_layout++; goto done; }
    /* Per stage: the reflected bindings in binding order, each matched to the n-th Metal argument of its KIND (buffer / texture / sampler) from Apple's arg
     * metadata. By kind, not by position: the translator emits an extra sampler binding for an inline `constexpr sampler` that has no argument; such a sampler
     * gets metal_index -1 = the default sampler. */
    for (int st = 0; st < 2; st++) {
        int why = 0;
        int mr = lagfx_a64_map_stage_bindings(blobs[st], lens[st], st, st ? fab : vab, st ? nfab : nvab, lagfx_vk_fetch_capable(vk), vk->have_storage_img_write, out->bind, &out->n_bind, &why);
        if (mr == LAGFX_A64_MAP_FBFETCH) {
            CNTP(p).stub_fbfetch++;
            if (CNTP(p).stub_fbfetch_why[why]++ == 0)
                LAGFX_LOG("arm64 pipeline %u: framebuffer-fetch pipeline not built (%s): stage=%d n_bind=%u local_read=%d", ref, lagfx_a64_fbfetch_reason_name(why), st, out->n_bind, (int)vk->have_local_read);
            goto done;
        }
        if (mr == LAGFX_A64_MAP_VERTEX_RES) { CNTP(p).rf_vertex_res++; goto done; }
        if (mr != LAGFX_A64_MAP_OK) { CNTP(p).rf_bindings++; goto done; }
        for (uint32_t k = 0; k < out->n_bind; k++) if (out->bind[k].kind == LAGFX_SPV_BINDING_INPUT_ATTACHMENT && out->bind[k].stage == 1u) CNTP(p).fbfetch_pipes++;
    }
    out->fs_primitive_id = spv_decorates_primitive_id(fspv, fsz);
    VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = vsz, ci.pCode = (const uint32_t *)vspv;
    if (vkCreateShaderModule(vk->device, &ci, NULL, &r->vs) != VK_SUCCESS) { CNTP(p).rf_module++; goto done; }
    ci.codeSize = fsz, ci.pCode = (const uint32_t *)fspv;
    if (vkCreateShaderModule(vk->device, &ci, NULL, &r->fs) != VK_SUCCESS) { CNTP(p).rf_module++; goto done; }
    if (!spv_entry_name(vspv, vsz, r->vname, sizeof r->vname)) strcpy(r->vname, "main");
    if (!spv_entry_name(fspv, fsz, r->fname, sizeof r->fname)) strcpy(r->fname, "main");

    out->desc.vertex_shader = r->vs, out->desc.fragment_shader = r->fs;
    out->desc.vertex_entry_point = r->vname, out->desc.fragment_entry_point = r->fname;
    out->desc.layout = r->pl ? r->pl : vk->empty_layout;
    out->dsl = r->dsl;
    out->no_point_size = !spv_writes_point_size(vspv, vsz);
    out->desc.air_vs_hash32 = (uint32_t)(out->vs_hash >> 32), out->desc.air_fs_hash32 = (uint32_t)(out->fs_hash >> 32);
    out->desc.vertex_spv = (const uint32_t *)vspv, out->desc.vertex_spv_bytes = vsz;   /* ownership moves into r (freed by pres_release) */
    out->desc.fragment_spv = (const uint32_t *)fspv, out->desc.fragment_spv_bytes = fsz;
    out->desc.caps_enabled = vk->caps_enabled;
    lagfx_pdesc_set_vtxmask(&out->desc, vk->vtx_fmt_mask), out->desc.vtx_fmt_valid = vk->vtx_fmt_valid;   /* per-device vertex format support (vtx_caps.h) */
    out->desc.vtx_divisor_max = vk->vtx_divisor_max;   /* the device's instance-rate divisor (0 = not enabled): decides whether a step rate above 1 builds */
    {
        lagfx_a64_slot_status_t st;
        if (lagfx_a64_blend_to_desc_ex(&d.color0, &out->desc, &st) && st.s[0] == LAGFX_A64_SLOT_MAPPED) {
            CNTP(p).blend_decoded++;
            if (!out->desc.blend_enable) CNTP(p).blend_off++;
        } else CNTP(p).stub_blend++;          /* no record, or attachment 0 blend ON with an unmappable factor (approximated by the fixed source-over) */
        if (d.color0.found1) CNTP(p).color1_seen++;
        if (d.color0.slot[2].found || d.color0.slot[3].found) CNTP(p).color23_seen++;
        for (uint32_t i = 1; i < 4u; i++) if (st.s[i] == LAGFX_A64_SLOT_APPROX) { CNTP(p).blend_slot_approx++; break; }
    }
    if (lagfx_pipeline_bundle_dir()) {   /* option on: keep what a failure bundle needs (the AIR bitcode is freed with the libraries below) */
        r->vbc = malloc(vf->bitcode_len), r->fbc = malloc(ff->bitcode_len);
        if (r->vbc) memcpy(r->vbc, vf->bitcode, vf->bitcode_len);
        if (r->fbc) memcpy(r->fbc, ff->bitcode, ff->bitcode_len);
        snprintf(r->vfn, sizeof r->vfn, "%.95s", vf->name), snprintf(r->ffn, sizeof r->ffn, "%.95s", ff->name);
        snprintf(r->origin, sizeof r->origin, "arm64 pso task=%u ref=%u", task->id, ref);
        r->diag = (lagfx_pipeline_diag_t){ .vk = vk, .vs_bc = r->vbc, .fs_bc = r->fbc, .vs_bc_bytes = r->vbc ? vf->bitcode_len : 0, .fs_bc_bytes = r->fbc ? ff->bitcode_len : 0, .vs_fn = r->vfn, .fs_fn = r->ffn, .origin = r->origin };
        out->desc.diag = &r->diag;
    }
    r->vspv = vspv, r->vsz = vsz, r->fspv = fspv, r->fsz = fsz;
    if (fsz >= SPECRT_MIN_FS_SPV && lagfx_specrt_enabled()) {   /* a large fragment module with a buffer-0 argument may be refused by the driver: keep its AIR so it can be specialized to a draw's config (spec_fs_cb) */
        bool b0 = false;
        for (size_t k = 0; k < nfab; k++) if (fab[k].kind == 1 && fab[k].metal_index == 0) b0 = true;
        if (b0 && (r->sbc = malloc(ff->bitcode_len)) != NULL) {
            memcpy(r->sbc, ff->bitcode, ff->bitcode_len);
            r->sbc_len = ff->bitcode_len, r->vkeys = vkeys, r->fbase = fbase, r->vs_hash = out->vs_hash, r->fs_hash = out->fs_hash;
            out->spec_fs = spec_fs_cb;
        }
    }
    vspv = fspv = NULL;
    out->blob_hash = lagfx_a64_hash64(blob, blen);
    out->release = pres_release, out->user = r;
    /* depth/stencil and raster state are no longer stubs: they are encoder state (tags 104 107 108 115 119, arm64_exec_run.c), applied dynamically. What stays taken from the pass
     * instead of the descriptor is the attachment pixel formats (stub_color_format_from_pass). stub_depth_stencil now counts passes the device could not give depth state to. */
    CNTP(p).stub_color_format_from_pass++;
    CNTP(p).resolve_failed--, CNTP(p).resolved++;
    ok = true;
    r = NULL;   /* owned by out now */
done:
    pres_release(r);
    free(blob); free(vspv); free(fspv);
    for (uint32_t i = 0; i < nlib; i++) free(libs[i].lib);
    return ok;
}
#endif /* LAGFX_HAVE_VULKAN */
