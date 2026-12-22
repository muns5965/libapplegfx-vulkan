/*
 * libapplegfx-vulkan — InfoDecoder reply handlers (inner opcodes 0x1c2..0x1d0)
 * src/handlers/compute/info_replies.c
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * Restoration of the InfoDecoder reply path that was lost in the
 * 2026-05-12 dispatcher refactor (commit b652199 deleted
 * src/protocol/ops_cmdbuf.c, which carried 0x1c2..0x1d0 reply stubs).
 * Source-of-truth references:
 *
 *   - paravirt-re/library/state-machines/info-decoder-replies.tsv
 *     (RE-verified opcode → body/reply sizes, 15 entries)
 *   - paravirt-re/library/journey/info-decoder-opcodes.md
 *     (per-opcode field offsets + Metal selector mapping)
 *
 * Why this matters (Stage 20% blocker, 2026-05-13 evening):
 *
 *   The SkyLight compositor in the guest is aborting in
 *   MetalShader::CopyPipelineState → MetalCompositeSimpleColorLayer →
 *   MetalShader::CompilePipelineState. Pre-abort, SkyLight queries the
 *   Metal driver for pipeline-state capabilities via the Info-class
 *   inner opcodes 0x1c2 (ComputePipelineStateInfo) and 0x1c9
 *   (RenderPipelineStateInfo). Pre-refactor, ops_cmdbuf.c wrote
 *   non-zero replies (maxTotalThreadsPerThreadgroup=1024,
 *   threadExecutionWidth=32) into the buffer the guest had registered.
 *
 *   After the refactor the new exec_cmdbuf.c walker only OBSERVES the
 *   inner stream and never writes replies. SkyLight reads zeros for
 *   threadExecutionWidth, divides-by-zero when computing a threadgroup
 *   grid, and aborts. No encType=2 (render) segment ever appears.
 *
 *   This file restores the pre-refactor replies, RE-cross-checked
 *   against the TSV + journey doc. Where the journey doc only gives
 *   sizes (not field offsets) we use the documented size with all
 *   zeros and mark the case with TODO. The defensive guard on 0x1c2
 *   threadExecutionWidth survives — it was the load-bearing fix.
 *
 * Reply-buffer model (per journey/info-decoder-opcodes.md §"Reply
 * buffer model"):
 *
 *   For every Info-class opcode except 0x1c5 (no reply):
 *
 *     1. Inner payload carries {u32 ref, u32 buffer_id, u64
 *        reply_offset, ...args}. (Exceptions: 0x1c3 buffer_id at
 *        +0x20, 0x1ca/0x1cb at +0x1c with MTLSize between, 0x1cc with
 *        u32 objectType between ref and buffer_id.)
 *
 *     2. buffer_id is the INDEX into the outer CmdExecIndirect2
 *        resource_table[] (16-byte entries {u64 host_gpu_addr, u32
 *        length, u32 pad}). The host_gpu_addr is a task-virtual
 *        address.
 *
 *     3. Reply target GPA = lagfx_task_translate(buffer_dev_addr +
 *        reply_offset) via the per-task radix tree at task->root_page_pfn.
 *
 *     4. Write exactly reply_size bytes via shell.write_memory.
 *
 *   Reply sizes are <= 32B and 4-byte-aligned; in practice they never
 *   cross a 4 KiB page, so a single translate + write is sufficient.
 */

#include "info_replies.h"
#include "common/le.h"
#include "common/log.h"
#include "common/write_tag.h"
#include "protocol/xlate_guard.h"
#include "protocol/heap_tex_size.h"
#include "protocol/state_ids.h"
#include "vulkan/instance.h"

#include <string.h>

/* The opaque handle answered for tags 466..468 (kind 1 render pipeline, 2 compute pipeline, 3 depth-stencil state): kind << 56 | task id << 32 | ref. Never 0 (kind >= 1). */
uint64_t lagfx_info_state_id(uint32_t kind, uint32_t task_id, uint32_t ref) { return (uint64_t)(kind & 0xffu) << 56 | (uint64_t)(task_id & 0xffffffu) << 32 | ref; }
bool lagfx_info_state_id_decode(uint64_t id, uint32_t *kind, uint32_t *task_id, uint32_t *ref) {
    uint32_t k = (uint32_t)(id >> 56);
    if (k < 1u || k > 3u) return false;
    if (kind) *kind = k;
    if (task_id) *task_id = (uint32_t)(id >> 32) & 0xffffffu;
    if (ref) *ref = (uint32_t)id;
    return true;
}

typedef struct { uint32_t ref, buffer_id; uint64_t reply_offset; size_t reply_size; uint8_t reply[32]; const char *opname; } info_reply_t;

/* Decode one Info record and build its reply (shared by the x86 path and the ARM64 path: the record layout is the same, only the resolution of
 * buffer_id differs). false = nothing to reply (no-reply opcode, body too small, opcode out of range). */
static bool info_build(uint32_t inner_opcode, const uint8_t *body, size_t body_len, struct lagfx_vk_state *vk, uint32_t task_id, info_reply_t *o) {
    uint32_t   ref          = 0;
    uint32_t   buffer_id    = 0;
    uint64_t   reply_offset = 0;
    bool       have_triplet = false;
    size_t     reply_size   = 0;
    uint8_t    reply[32]    = {0};
    const char *opname      = "(info-stub)";

    switch (inner_opcode) {
    case 0x1c2u:
        /* RE: info-decoder-opcodes.md §0x1c2 — ComputePipelineStateInfo
         * body=0x10, reply=0x1c. Reply struct:
         *   +0x00 u32 maxTotalThreadsPerThreadgroup
         *   +0x04 u32 pad
         *   +0x08 u32 threadExecutionWidth         (DIVIDE-BY-ZERO TRAP)
         *   +0x0c u32 pad
         *   +0x10 u32 staticThreadgroupMemoryLength
         *   +0x14 u32 pad
         *   +0x18 u8  supportIndirectCommandBuffers
         *   +0x19..0x1b pad
         */
        if (body_len >= 16u) {
            ref          = lagfx_le32(body + 0);
            buffer_id    = lagfx_le32(body + 4);
            reply_offset = lagfx_le64(body + 8);
            have_triplet = true;
            reply_size   = 0x1cu;
            opname       = "0x1c2 ComputePipelineStateInfo";
            /* maxTotalThreadsPerThreadgroup = 1024 (0x400) */
            lagfx_put_le32(reply + 0x00, 1024u);
            /* threadExecutionWidth = 32 (canonical SIMD width) */
            lagfx_put_le32(reply + 0x08, 32u);
            /* staticThreadgroupMemoryLength = 0, supportIndirectCommandBuffers = 0 */
        }
        break;

    case 0x1c3u:
    case 0x1d5u: {
        /* 0x1c3 (tag 451) and 0x1d5 (tag 469): how big a texture of this description is in a heap. Layout (Apple's host, pvg_metal.m info()): the texture descriptor
         * (451: v1, 469: v2) first, then {u32 buffer ref, u64 reply offset}: 451 at +0x20 / +0x24 (body 0x2c), 469 at +0x28 / +0x2c (body 0x34). Reply 0x10 =
         * MTLSizeAndAlign { u64 size; u64 align; } computed from the description (heap_tex_size.h: device memory requirements, formula without a device). */
        const bool v2 = inner_opcode == 0x1d5u;
        const size_t at = v2 ? 0x28u : 0x20u;
        lagfx_heap_tex_desc_t d;
        if (body_len >= at + 12u && (v2 ? lagfx_heap_tex_decode_v2(body, body_len, &d) : lagfx_heap_tex_decode_v1(body, body_len, &d))) {
            uint64_t sz, al;
            lagfx_heap_tex_size_align(&d, vk, &sz, &al, NULL);
            ref          = 0;  /* no resource ref in this opcode */
            buffer_id    = lagfx_le32(body + at);
            reply_offset = lagfx_le64(body + at + 4u);
            have_triplet = true;
            reply_size   = 0x10u;
            opname       = v2 ? "0x1d5 HeapTextureSizeAndAlignV2" : "0x1c3 HeapTextureSizeAndAlign";
            lagfx_put_le64(reply + 0x00, sz);
            lagfx_put_le64(reply + 0x08, al);
        }
        break;
    }

    case 0x1d2u:
    case 0x1d3u:
    case 0x1d4u:
        /* tags 466 / 467 / 468: gpuResourceID of a render pipeline / compute pipeline / depth-stencil state. Record {u32 ref, u32 buffer_id, u64 reply_offset} (0x10), reply
         * 0x10 = {u64 MTLResourceID, u64 resource index} (Apple's host, pvg_metal.m info()). The id is lagfx's own opaque handle for (kind, task, ref) -- see
         * lagfx_info_state_id -- and the index is the ref. NOTHING in lagfx resolves such an id yet (no indirect command buffer / function table / argument-buffer
         * dereference of pipeline ids), so a guest that stores it for the GPU to use gets a stable, unique but unresolved handle. */
        if (body_len >= 16u) {
            ref          = lagfx_le32(body + 0);
            buffer_id    = lagfx_le32(body + 4);
            reply_offset = lagfx_le64(body + 8);
            have_triplet = true;
            reply_size   = 0x10u;
            opname       = inner_opcode == 0x1d2u ? "0x1d2 RenderPipelineStateResourceID" : inner_opcode == 0x1d3u ? "0x1d3 ComputePipelineStateResourceID" : "0x1d4 DepthStencilStateResourceID";
            lagfx_put_le64(reply + 0x00, lagfx_info_state_id(inner_opcode - 0x1d1u, task_id, ref));
            lagfx_put_le64(reply + 0x08, ref);
        }
        break;

    case 0x1c4u:
        /* RE: info-decoder-opcodes.md §0x1c4 — GetRasterizationRateMapInfo
         * body=0x18, reply=0x14+N*0x4. We stub fixed 0x14 header zeros;
         * per-layer trailer not yet implemented. // TODO: per-layer
         * physicalSize trailer requires layerCount loop. */
        if (body_len >= 0x18u) {
            ref          = lagfx_le32(body + 0);
            buffer_id    = lagfx_le32(body + 4);
            reply_offset = lagfx_le64(body + 8);
            have_triplet = true;
            reply_size   = 0x14u;
            opname       = "0x1c4 RasterizationRateMapInfo";
            /* all zero — guest reads zero screenSize / physicalGranularity */
        }
        break;

    case 0x1c5u:
        /* RE: info-decoder-opcodes.md §0x1c5 — CopyRasterizationRateParameterBuffer
         * No reply; guest only registers buffer copy intent. */
        opname     = "0x1c5 CopyRasterizationRateParameterBuffer";
        reply_size = 0;
        LAGFX_LOG("info_reply: %s — no-op (no reply)", opname);
        return false;

    case 0x1c6u:
    case 0x1c7u:
        /* RE: info-decoder-opcodes.md §0x1c6/0x1c7 — Map(Physical|Screen)ToScreenCoordinates
         * body=0x1c, reply=0x8 (MTLCoordinate2D = {float x; float y}).
         * Pass-through: echo the input coordinate @ +0x14. */
        if (body_len >= 0x1cu) {
            ref          = lagfx_le32(body + 0);
            buffer_id    = lagfx_le32(body + 4);
            reply_offset = lagfx_le64(body + 8);
            have_triplet = true;
            reply_size   = 0x8u;
            opname = (inner_opcode == 0x1c6u)
                ? "0x1c6 MapPhysicalToScreen"
                : "0x1c7 MapScreenToPhysical";
            memcpy(reply, body + 0x14, 8);
        }
        break;

    case 0x1c8u:
        /* RE: info-decoder-opcodes.md §0x1c8 — MapPhysicalToScreenCoordinatesMultiple
         * body=0x20+N*0x8 (count at +0x18), reply=N*0x8 (variable, NOT
         * stubbed). Log and continue — guest reads zeros for every
         * sample-point coord, but at least we know it was requested. */
        if (body_len >= 0x20u) {
            ref          = lagfx_le32(body + 0);
            buffer_id    = lagfx_le32(body + 4);
            reply_offset = lagfx_le64(body + 8);
            opname       = "0x1c8 MapPhysicalToScreenMultiple";
            LAGFX_LOG("info_reply: %s ref=0x%x buffer_id=%u reply_offset=0x%llx — "
                      "variable reply not stubbed",
                      opname, ref, buffer_id, (unsigned long long)reply_offset);
        }
        return false;  /* no reply emitted */

    case 0x1c9u:
        /* RE: info-decoder-opcodes.md §0x1c9 — RenderPipelineStateInfo
         * body=0x10, reply=0xc. Reply struct:
         *   +0x00 u32 maxTotalThreadsPerThreadgroup
         *   +0x04 u32 imageblockSampleLength
         *   +0x08 u8  threadgroupSizeMatchesTileSize
         *   +0x09 u8  supportIndirectCommandBuffers
         *   +0x0a..0x0b pad
         */
        if (body_len >= 16u) {
            ref          = lagfx_le32(body + 0);
            buffer_id    = lagfx_le32(body + 4);
            reply_offset = lagfx_le64(body + 8);
            have_triplet = true;
            reply_size   = 0xcu;
            opname       = "0x1c9 RenderPipelineStateInfo";
            /* maxTotalThreadsPerThreadgroup = 1024 — Apple GPUs advertise
             * 1024 as the canonical render threadgroup ceiling. */
            lagfx_put_le32(reply + 0x00, 1024u);
            /* imageblockSampleLength = 0, threadgroupSizeMatchesTileSize=0,
             * supportIndirectCommandBuffers=0 */
        }
        break;

    case 0x1cau:
    case 0x1cbu:
        /* RE: info-decoder-opcodes.md §0x1ca/0x1cb —
         * (Render|Compute)PipelineImageBlockMemoryLength
         * body=0x28: u32 ref @ +0, MTLSize (3*u64=24B) @ +4..+0x1b,
         * u32 buffer_id @ +0x1c, u64 reply_offset @ +0x20.
         * reply=0x4 (u32 length). 0 = no imageblock memory. */
        if (body_len >= 0x28u) {
            ref          = lagfx_le32(body + 0);
            buffer_id    = lagfx_le32(body + 0x1c);
            reply_offset = lagfx_le64(body + 0x20);
            have_triplet = true;
            reply_size   = 0x4u;
            opname = (inner_opcode == 0x1cau)
                ? "0x1ca RenderPipelineImageBlockMemoryLength"
                : "0x1cb ComputePipelineImageBlockMemoryLength";
            /* u32 = 0 (no imageblock memory) */
        }
        break;

    case 0x1ccu:
        /* RE: info-decoder-opcodes.md §0x1cc — ObjectUniqueIdentifier
         * body=0x14: u32 ref @ +0, u32 objectType @ +4, u32 buffer_id
         * @ +8, u64 reply_offset @ +0xc. reply=0x8 (MTLResourceID = u64).
         * Echo ref into low 32 bits for a stable per-resource id. */
        if (body_len >= 0x14u) {
            ref          = lagfx_le32(body + 0);
            buffer_id    = lagfx_le32(body + 8);
            reply_offset = lagfx_le64(body + 0xc);
            have_triplet = true;
            reply_size   = 0x8u;
            opname       = "0x1cc ObjectUniqueIdentifier";
            /* MTLResourceID = u64; echo ref into low 32 bits for a
             * stable per-resource id. High 32 bits stay zero. */
            lagfx_put_le32(reply + 0, ref);
        }
        break;

    case 0x1cdu:
    case 0x1ceu:
    case 0x1cfu:
    case 0x1d0u:
        /* RE: info-decoder-opcodes.md §0x1cd..0x1d0 — *HostResourceInfo
         * family. body=0x10 {u32 ref, u32 buffer_id, u64 reply_offset}.
         * Reply sizes vary (8 / 16 / 8 / 16) — all zeros (no host
         * gpuAddress / gpuResourceID published yet). // TODO: when we
         * implement Metal-side resources, populate gpuResourceID +
         * gpuAddress for buffer/texture/heap/sampler. */
        if (body_len >= 16u) {
            ref          = lagfx_le32(body + 0);
            buffer_id    = lagfx_le32(body + 4);
            reply_offset = lagfx_le64(body + 8);
            have_triplet = true;
            switch (inner_opcode) {
            case 0x1cdu:
                reply_size = 0x8u;
                opname     = "0x1cd BufferHostResourceInfo";
                break;
            case 0x1ceu:
                reply_size = 0x10u;
                opname     = "0x1ce TextureHostResourceInfo";
                break;
            case 0x1cfu:
                reply_size = 0x8u;
                opname     = "0x1cf HeapHostResourceInfo";
                break;
            default: /* 0x1d0 */
                reply_size = 0x10u;
                opname     = "0x1d0 SamplerStateHostResourceInfo";
                break;
            }
            /* reply[] all zero (default) */
        }
        break;

    default:
        /* Caller should restrict to 0x1c2..0x1d0, but be defensive. */
        LAGFX_TRACE("info_reply: opcode 0x%04x outside InfoDecoder range",
                    (unsigned)inner_opcode);
        return false;
    }

    /* Defensive: never let 0x1c2 ship threadExecutionWidth=0 — SkyLight
     * divides by it. The case above already writes 32; this is the
     * belt-and-suspenders check that survived from pre-refactor. */
    if (inner_opcode == 0x1c2u && reply_size >= 12u) {
        uint32_t tew = lagfx_le32(reply + 8);
        if (tew == 0u) {
            LAGFX_WARN("info_reply: 0x1c2 threadExecutionWidth=0 — forcing 32");
            lagfx_put_le32(reply + 8, 32u);
        }
    }

    if (!have_triplet || reply_size == 0u) {
        LAGFX_TRACE("info_reply: %s — body_len=%zu too small or no-reply opcode", opname, body_len);
        return false;
    }
    o->ref = ref; o->buffer_id = buffer_id; o->reply_offset = reply_offset; o->reply_size = reply_size; o->opname = opname;
    memcpy(o->reply, reply, sizeof o->reply);
    return true;
}

void lagfx_info_dispatch(lagfx_protocol_t *p,
                          uint32_t inner_opcode,
                          const uint8_t *body,
                          size_t body_len,
                          const uint8_t *outer_resources,
                          uint32_t resource_count,
                          const lagfx_task_entry_t *task,
                          lagfx_info_translate_fn translate) {
    if (!p || !p->dev || body == NULL) {
        return;
    }
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    if (!dev->desc.shell.write_memory) {
        LAGFX_WARN("info_reply: no shell.write_memory — cannot reply to 0x%04x",
                   (unsigned)inner_opcode);
        return;
    }

    /* Common decode + per-opcode reply build. The values below mirror
     * pre-refactor ops_cmdbuf.c (af87e8c~1 .. b652199~1). See
     * info-decoder-opcodes.md per-opcode sections for field offsets. */
    info_reply_t ir;
    if (!info_build(inner_opcode, body, body_len, dev->vk, task ? task->id : 0u, &ir)) return;
    uint32_t ref = ir.ref, buffer_id = ir.buffer_id; uint64_t reply_offset = ir.reply_offset; size_t reply_size = ir.reply_size;
    const uint8_t *reply = ir.reply; const char *opname = ir.opname;
    /* Resolve buffer_id against outer resource_table */
    if (buffer_id >= resource_count) {
        LAGFX_WARN("info_reply: %s buffer_id=%u >= resource_count=%u — skip reply",
                   opname, buffer_id, resource_count);
        return;
    }
    if (!outer_resources) {
        LAGFX_WARN("info_reply: %s no resource_table available — skip reply",
                   opname);
        return;
    }
    const uint8_t *brec = outer_resources + (size_t)buffer_id * 16u;
    uint64_t buffer_dev_addr = lagfx_le64(brec + 0);
    uint32_t buffer_len      = lagfx_le32(brec + 8);

    if (reply_offset + (uint64_t)reply_size > (uint64_t)buffer_len) {
        LAGFX_WARN("info_reply: %s reply_offset=0x%llx + %zu > buffer_len=%u — skip",
                   opname, (unsigned long long)reply_offset,
                   reply_size, buffer_len);
        return;
    }

    /* Translate via per-task radix tree. Fall back to identity if no
     * task or translation fails (pre-2026-05-09 mode when 0x38 wasn't
     * firing; harmless because identity-VA pages tend to land in valid
     * GPA in single-task macOS boot). */
    uint64_t target_dev_addr = buffer_dev_addr + reply_offset;
    uint64_t target_gpa = 0;
    bool translated = false;
    if (task && translate) {
        translated = translate(p, task, target_dev_addr, &target_gpa);
    }
    if (!translated) {
        if (lagfx_xg_legacy_entered(p, "info_reply_identity", NULL)) {
            return;   /* ARM64 mode: never write a reply to an untranslated address used as a GPA */
        }
        target_gpa = target_dev_addr;
        LAGFX_TRACE("info_reply: %s translate failed — using identity gpa=0x%llx",
                    opname, (unsigned long long)target_gpa);
    }

    LAGFX_WTAG_BEGIN(wt, LAGFX_WR_INFO_REPLY, task ? task->id : 0, ref, LAGFX_WK_BUFFER, buffer_dev_addr >> 14, reply_size);
    const bool wr_ok = dev->desc.shell.write_memory(dev->desc.shell.opaque,
                                      target_gpa,
                                      (uint64_t)reply_size,
                                      reply);
    LAGFX_WTAG_END(wt);
    if (wr_ok) {
        LAGFX_LOG("info_reply: %s ref=0x%x buffer_id=%u "
                  "buffer_dev=0x%llx len=%u reply_offset=0x%llx "
                  "-> gpa=0x%llx %zuB",
                  opname, ref, buffer_id,
                  (unsigned long long)buffer_dev_addr, buffer_len,
                  (unsigned long long)reply_offset,
                  (unsigned long long)target_gpa, reply_size);
    } else {
        LAGFX_WARN("info_reply: %s write_memory failed at gpa=0x%llx (reply_size=%zu)",
                   opname, (unsigned long long)target_gpa, reply_size);
    }
}

/* ---- ARM64 exec (information segments, type 4) ---------------------------------------------------------------------------------------------------------------------
 * The records are the InfoDecoder ones (tags 450..464 = 0x1c2..0x1d0; the logged payloads match the documented layouts: tag 450 = {ref, buffer_id, u64 offset}, tag 460 =
 * {ref, objectType, buffer_id, u64 offset}). What differs from the x86 path is the reply target: there is no outer resource table here; buffer_id is a REF of the exec's
 * task object table (the same ref space as `ref`), a buffer object (type 1 / 19) whose entry points at a header {u64 length, u32 ?, u32 first page (16 KiB units)}; the reply
 * goes to task address (first page << 14) + reply_offset, the way arm64_resources.c writes buffer pages back. Same bounds rule as the x86 path (offset + size <= length). */
#include "protocol/arm64_exec_decode.h"

int lagfx_info_dispatch_a64(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t inner_opcode, const uint8_t *body, size_t body_len) {
    if (!p || !task || !body) return -1;
    info_reply_t ir;
    if (!info_build(inner_opcode, body, body_len, ((lagfx_device_t *)p->dev)->vk, task->id, &ir)) return 0;   /* no-reply opcode or too small a body: nothing to answer */
    if (!lagfx_task_lists_ready(task) || !task->objects_addr || (task->objects_len && ((uint64_t)ir.buffer_id + 1u) * 12u > task->objects_len)) {
        LAGFX_WARN("info_reply(arm64): %s buffer_id=%u has no object table entry (lists_set=%d)", ir.opname, ir.buffer_id, (int)task->lists_set);
        return -1;
    }
    uint8_t eb[12], hd[16];
    if (!lagfx_arm64_task_read(p, task, task->objects_addr + (uint64_t)ir.buffer_id * 12u, eb, 12)) {
        LAGFX_WARN("info_reply(arm64): %s object entry %u unreadable", ir.opname, ir.buffer_id);
        return -1;
    }
    uint32_t type = lagfx_le32(eb) & 0xffu;
    uint64_t at = (uint64_t)lagfx_le32(eb + 8) << 32 | lagfx_le32(eb + 4);
    if ((type != 1u && type != 19u) || !lagfx_arm64_task_read(p, task, at, hd, 16)) {
        LAGFX_WARN("info_reply(arm64): %s buffer_id=%u is not a readable buffer object (type %u)", ir.opname, ir.buffer_id, type);
        return -1;
    }
    uint64_t len = lagfx_le64(hd), page = lagfx_le32(hd + 8);
    if (!page || ir.reply_offset > len || (uint64_t)ir.reply_size > len - ir.reply_offset) {
        LAGFX_WARN("info_reply(arm64): %s buffer_id=%u length=%llu offset=0x%llx + %zu does not fit (page %llu)", ir.opname, ir.buffer_id, (unsigned long long)len,
                   (unsigned long long)ir.reply_offset, ir.reply_size, (unsigned long long)page);
        return -1;
    }
    LAGFX_WTAG_BEGIN(wt, LAGFX_WR_INFO_REPLY, task->id, ir.ref, LAGFX_WK_BUFFER, page, len);
    const bool tw_ok = lagfx_arm64_task_write(p, task, (page << 14) + ir.reply_offset, ir.reply, ir.reply_size);
    LAGFX_WTAG_END(wt);
    if (!tw_ok) {
        LAGFX_WARN("info_reply(arm64): %s write to task address 0x%llx failed", ir.opname, (unsigned long long)((page << 14) + ir.reply_offset));
        return -1;
    }
    if (inner_opcode >= 0x1d2u && inner_opcode <= 0x1d4u)   /* tags 466..468: remember the handle just written, so a dereference can tell it from a forged / stale one (state_ids.h) */
        (void)lagfx_state_ids_issue(p, task, inner_opcode - 0x1d1u, ir.ref, lagfx_le64(ir.reply));
    static unsigned shown;
    if (shown++ < 16u)
        LAGFX_LOG("info_reply(arm64): %s ref=%u buffer_id=%u offset=0x%llx %zuB written", ir.opname, ir.ref, ir.buffer_id, (unsigned long long)ir.reply_offset, ir.reply_size);
    return 1;
}
