/*
 * libapplegfx-vulkan — Compute channel dispatcher (ch 1-4)
 * src/dispatchers/channel_compute_dispatcher.c
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * Per-channel ring drain for compute vchans. Each child channel
 * (chan_id 1..4) has its own command ring registered via
 * FIFORingDescriptor at:
 *
 *   shared_control + 0x400 + 20 * (chan_id - 1)
 *
 * where shared_control is the page registered at BAR0+0x101c
 * (ring_shared_page_pfn). See PROTOCOL.md §3, §5 and
 * paravirt-re/library/state-machines/FIFORingDescriptor.md (the
 * authoritative reference verified 2026-04-25 against a live xp dump).
 *
 * Wire format and read semantics on each ring mirror the root-channel
 * drainer (channel_0_dispatcher.c). The descriptor's read_ptr is
 * authoritative — host advances it after draining.
 */

#include "channel_compute_dispatcher.h"
#include "channel_0_dispatcher.h"
#include "ring_common.h"
#include "../doorbell.h"
#include "../device.h"
#include "../common/le.h"
#include "../common/log.h"
#include "protocol/opcodes.h"
#include "protocol/state.h"
#include "protocol/diag.h"
#include "protocol/redef_obs.h"
#include "protocol/drop_task_operand.h"
#include "protocol/arm64_exec_decode.h"
#include "protocol/arm64_completion.h"
#include "protocol/arm64_hold.h"
#include "protocol/arm64_resources.h"
#include "protocol/arm64_exec_run.h"
#include "protocol/object_resolver.h"
#include "protocol/xlate_guard.h"
#include "handlers/handlers.h"
#include "handlers/iosurface/iosurface.h"

#include <stddef.h>
#include <stdlib.h>

/* Phase 6b: Wire data captured 2026-05-28 showed 0x25
 * CmdSetObjectAndPlacementList payload is `{count: u32, objectId: u32}`
 * (see paravirt-re/library/apv-object-entry-parser-scoping-2026-05-17.md).
 * Insert the objectId into the per-task active-objects registry so
 * op_0x74 SetRenderPipelineState can query it before falling back to
 * the heap-VA lookup. Idempotent — duplicate objectIds are a no-op. */
static void
register_active_object(lagfx_task_entry_t *task, uint32_t object_id) {
    if (!task) return;
    /* Linear scan for dedup. The bounded set (64 entries) is fine for
     * Apple's observed traffic (~10s of unique objectIds per task). */
    for (uint32_t i = 0; i < task->active_objects.count; i++) {
        if (task->active_objects.object_ids[i] == object_id) return;
    }
    if (task->active_objects.count >= 64u) {
        LAGFX_WARN("register_active_object: task=%u registry full (64); dropping objectId=0x%x",
                   task->id, object_id);
        return;
    }
    task->active_objects.object_ids[task->active_objects.count++] = object_id;
}


#define LAGFX_COMPUTE_DRAIN_MAX_CMDS 128u
#define LAGFX_COMPUTE_MAX_CMD_BYTES  4096u

/* VirtualChannel ring size per FIFORingDescriptor.md (§"ring size"):
 * 0x10000 (64 KiB). See ring_common.h for the descriptor read +
 * PFN-array resolve helpers.
 */
#define LAGFX_COMPUTE_RING_SIZE  0x10000u


/* LAGFX_LOG_CURSOR_OPS=1 (default OFF): the first 8 pointer ops (ARM64 ops 4 glyph / 5 show) are logged decoded, from the command's own payload only (no guest memory is read).
 * Op 4 layout = Henge pvg_metal.m cursorGlyph: {port, 0, u64 offset, u64 mapped length, u64 stride, u16 width, u16 height, u16 hot x, u16 hot y, sum} (44 bytes, needs n >= 0x2c);
 * op 5: {?, flag}, shown = word1 & 1 (n >= 8). */
static void lagfx_compute_log_cursor_op(lagfx_protocol_t *p, const lagfx_cmd_header_t *hdr) {
    static int on = -1; static unsigned seen;
    if (on < 0) { const char *e = getenv("LAGFX_LOG_CURSOR_OPS"); on = e && e[0] == '1' && e[1] == 0; }
    if (!on || seen >= 8u || !hdr || !hdr->payload) return;
    seen++;
    const uint8_t *b = hdr->payload; uint32_t n = hdr->payload_size;
    if (hdr->opcode == 4 && n >= 0x2c) {
        uint64_t off, len, stride; uint16_t w, h, hx, hy; uint32_t port = lagfx_le32(b), sum = lagfx_le32(b + 0x28);
        memcpy(&off, b + 8, 8); memcpy(&len, b + 16, 8); memcpy(&stride, b + 24, 8);
        memcpy(&w, b + 0x20, 2); memcpy(&h, b + 0x22, 2); memcpy(&hx, b + 0x24, 2); memcpy(&hy, b + 0x26, 2);
        LAGFX_LOG("cursor-op: ch=%u stamp=0x%08x op=4 glyph port=%u offset=0x%llx mapped_len=0x%llx stride=%llu size=%ux%u hot=%u,%u sum=0x%08x (n=%u)", (unsigned)p->current_chan_id, hdr->stamp, port,
                  (unsigned long long)off, (unsigned long long)len, (unsigned long long)stride, w, h, hx, hy, sum, n);
    } else if (hdr->opcode == 5 && n >= 8) {
        LAGFX_LOG("cursor-op: ch=%u stamp=0x%08x op=5 show port=%u shown=%u (n=%u)", (unsigned)p->current_chan_id, hdr->stamp, lagfx_le32(b), lagfx_le32(b + 4) & 1u, n);
    } else LAGFX_LOG("cursor-op: ch=%u stamp=0x%08x op=%u short payload n=%u", (unsigned)p->current_chan_id, hdr->stamp, (unsigned)hdr->opcode, n);
}

/* Dispatch a single command to appropriate handler. */
static void dispatch_command(lagfx_protocol_t *p, const lagfx_cmd_header_t *hdr) {
    if (!p || !hdr) {
        return;
    }

    LAGFX_TRACE("compute dispatch: opcode=0x%04x stamp=0x%08x", hdr->opcode, hdr->stamp);

    /* ARM64 + LAGFX_ARM64_EXEC=1: explicit resource sync/invalidate/purge hints (0x34 0x35 0x3e 0x3f) act on the guest<->host mirror; otherwise unchanged. */
    if (lagfx_a64_resource_cmd(p, hdr)) return;

    switch (hdr->opcode) {
        /* CmdExecIndirect2 on a compute channel — the inner stream is
         * where Metal commands live. See render-decoder-handlers.md. */
        case LAGFX_OP_EXEC_INDIRECT2: { /* 0x20 */
            if (lagfx_proto_arm64(p)) {
                /* Apple Henge pvg_metal.m: 0x20 with n>=4 payload bytes (after the barrier slots) drops the object cache of
                 * tasks[args[0]>>1]. It is never an exec in this mode; a short payload is ignored, not routed to exec. */
                uint32_t skip = (uint32_t)hdr->arg_count_8b * 8u;
                if (hdr->payload && hdr->payload_size >= skip + 4u) {
                    uint32_t slot = lagfx_le32(hdr->payload + skip);
                    uint32_t tid = lagfx_drop_task_from_operand(p, slot);   /* LAGFX_DROP_TASK_OPERAND: default slot >> 1, "task": the operand itself; exactly one task either way */
                    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, tid);
                    if (t && t->live) t->active_objects.count = 0;
                    /* Henge removes the task's whole object dictionary: every object the host built for it is rebuilt from guest memory on next use. The objects are matched
                     * by {task, ref} and the table entry only, so without this a task re-created with the same layout (0x20 -> 0x38 -> 0x44) was handed the old task's objects. */
                    lagfx_robs_drop_t robs_d; lagfx_robs_drop_begin(p, &robs_d, slot, tid);   /* observation only: counters + census before / after */
                    lagfx_a64_exec_drop_task(p, tid);
                    lagfx_robs_drop_end(p, &robs_d, t && t->live);
                    LAGFX_LOG("compute: 0x20 drop-task-cache ch=%u stamp=0x%08x slot=%u task=%u live=%d operand=%s range=%s",
                              (unsigned)p->current_chan_id, hdr->stamp, slot, tid, (t && t->live) ? 1 : 0,
                              lagfx_drop_operand_mode_name(lagfx_drop_operand_mode(p)), lagfx_drop_task_in_range(tid) ? "ok" : "out_of_range");
                } else {
                    LAGFX_WARN("compute: 0x20 (arm64) payload too short (%u, skip %u): ignored, not an exec",
                               (unsigned)hdr->payload_size, skip);
                }
            } else {
                lagfx_compute_exec_cmdbuf(p, hdr);
            }
            break;
        }

        case 0x01: case 0x02: case 0x08:
            if (lagfx_proto_arm64(p)) {   /* Display ops of the ARM64 protocol: the shell owns them */
                lagfx_device_t *dev = (lagfx_device_t *)p->dev;
                static unsigned dseen;
                if (dseen++ < 8u || (dseen % 256u) == 0u)
                    LAGFX_LOG("compute: arm64 display op 0x%02x ch=%u forwarded=%d (n=%u)", hdr->opcode, (unsigned)p->current_chan_id,
                               dev && dev->shell_ext.display_command && hdr->payload, dseen);
                p->diag2.display_submits++;
                lagfx_a64_res_display_swap(p);   /* =swap mode: the owed display surfaces reach the guest before the shell looks */
                lagfx_a64_exec_hold_swap_stamp(p);   /* a copy that did not finish in the bounded wait: the swap's stamp waits for it */
                lagfx_a64_display_count(p, hdr);
                if (dev && dev->shell_ext.display_command && hdr->payload) {
                    dev->shell_ext.display_command(dev->desc.shell.opaque, p->current_chan_id,
                                                    hdr->payload - LAGFX_CMD_HEADER_BYTES, hdr->length);
                    p->diag2.disp.handed_to_shell++;
                } else {
                    p->diag2.disp.not_handed++;
                    LAGFX_WARN("compute: arm64 display op 0x%02x ch=%u ignored (no display_command callback or no payload)",
                               hdr->opcode, (unsigned)p->current_chan_id);
                }
            }
            break;

        case LAGFX_OP_CHANNEL_EVENT_37:  /* 0x37 — x86 per-channel CmdExecIndirect2 */
            if (lagfx_proto_arm64(p)) {
                /* ARM64: the reference decoder (Apple pvg_lite.c channel_command) names only 0x38 / 0x44 / 0x43 / display ops 1,2,8 and ignores every
                 * other op; the arm64 exec carrier is 0x43/0x45 ({task, nres, nbuf}, 16 KiB task VAs). 0x37's arm64 layout is not known, so it is
                 * neither run through the legacy 4 KiB walker nor guessed at: counted + logged (first payload bytes), stamp completed by the drain. */
                lagfx_xg_reject(p, LAGFX_XG_REJ_COMPUTE_37, hdr);
            } else {
                lagfx_compute_exec_cmdbuf(p, hdr);
            }
            break;

        /* Channel-event / immediate-vchan opcodes fired by the kext
         * on the Immediate (ch=2) and Uploads/Downloads (ch=3/4)
         * channels. Log + ack — these don't carry render workloads
         * (no inner-PGCmdHeader stream); they're kext-internal lifecycle
         * events. Documented in paravirt-re/library/PROTOCOL.md §13
         * + journey/opcodes-0x35-0x36-0x39.md. */
        case LAGFX_OP_UNMAP_MEMORY_IMMEDIATE: /* 0x22 — CmdUnmapMemoryImmediate */
            /* (raw bytes of every 0x20/0x22/0x25 are logged by lagfx_diag_cmd before this switch) */
            LAGFX_LOG("compute: 0x22 CmdUnmapMemoryImmediate ch=%u stamp=0x%08x "
                      "payload_size=%u",
                      (unsigned)p->current_chan_id, hdr->stamp,
                      (unsigned)hdr->payload_size);
            break;
        case LAGFX_OP_SET_OBJECT_LIST:        /* 0x24 CmdSetObjectList */
            /* Stub. Payload per command-buffer-format.md:254 is
             * `objectArray[], count`. Phase 6b will parse the
             * objectArray (APVObjectEntry records) to register
             * pipeline-state metallib bytes. Today: log+ack discards
             * the payload. */
            LAGFX_LOG("compute: 0x24 CmdSetObjectList ch=%u stamp=0x%08x payload_size=%u",
                      (unsigned)p->current_chan_id, hdr->stamp,
                      (unsigned)hdr->payload_size);
            break;
        case LAGFX_OP_SET_OBJECT_PLACEMENT:   /* 0x25 CmdSetObjectAndPlacementList */
            /* Phase 6b — wire data captured 2026-05-28 confirmed
             * payload = `{count: u32, objectId: u32}` (NOT the dual-
             * array TLV ENTRY-007 anticipated). Decode the objectId
             * and register it in the per-task active-objects set so
             * op_0x74 can query active membership before doing the
             * heap-VA lookup.
             *
             * Mislabeled enum kept for backwards-compatibility —
             * 0x25 carries object+placement together, not just
             * placement (command-buffer-format.md:255). */
            LAGFX_LOG("compute: 0x25 CmdSetObjectAndPlacementList ch=%u stamp=0x%08x payload_size=%u",
                      (unsigned)p->current_chan_id, hdr->stamp,
                      (unsigned)hdr->payload_size);
            if (lagfx_proto_arm64(p)) {
                /* Apple Henge pvg_metal.m: payload = {task, ref}; 0x25 REMOVES ref
                 * from tasks[task]'s object set (it does not register). */
                uint32_t skip = (uint32_t)hdr->arg_count_8b * 8u;
                if (hdr->payload && hdr->payload_size >= skip + 8u) {
                    uint32_t tid = lagfx_le32(hdr->payload + skip);
                    uint32_t ref = lagfx_le32(hdr->payload + skip + 4u);
                    lagfx_task_entry_t *t = lagfx_protocol_find_task(p, tid);
                    uint32_t removed = 0;
                    lagfx_robs_note(tid, LAGFX_ROBS_REQ_REMOVE_0X25, 1);   /* observation only */
                    if (lagfx_a64_res_enabled()) lagfx_a64_res_forget(p, tid, ref);   /* the mirror of a removed ref goes too */
                    if (t && t->live) {
                        for (uint32_t i = 0; i < t->active_objects.count; i++) {
                            if (t->active_objects.object_ids[i] == ref) {
                                t->active_objects.object_ids[i] =
                                    t->active_objects.object_ids[--t->active_objects.count];
                                removed = 1;
                                break;
                            }
                        }
                    }
                    if (removed) lagfx_robs_note(tid, LAGFX_ROBS_REQ_REMOVE_ACTIVE_HIT, 1);
                    LAGFX_LOG("compute: 0x25 remove-object ch=%u stamp=0x%08x task=%u ref=0x%x live=%d removed=%u",
                              (unsigned)p->current_chan_id, hdr->stamp, tid, ref,
                              (t && t->live) ? 1 : 0, removed);
                }
            } else {
                if (hdr->payload && hdr->payload_size >= 8u) {
                uint32_t count     = lagfx_le32(hdr->payload + 0);
                uint32_t object_id = lagfx_le32(hdr->payload + 4);
                /* Channel ID was set when the dispatcher entered the
                 * per-channel drain; we resolve task via the current
                 * task association on the channel (or fall back to
                 * task[0] if not yet bound, which matches the
                 * observed early-boot pattern). */
                /* NOTE: the 0x25 payload carries no task id; pvg_lite.c does not
                 * decode 0x25 either, so the task is NOT known. First-live-task
                 * is a fallback only; raw payload logged for verification. */
                LAGFX_LOG("compute: 0x25 raw arg_count_8b=%u first16=%08x %08x %08x %08x (task selection=fallback)",
                          (unsigned)hdr->arg_count_8b,
                          lagfx_le32(hdr->payload), lagfx_le32(hdr->payload + 4),
                          hdr->payload_size >= 12u ? lagfx_le32(hdr->payload + 8) : 0u,
                          hdr->payload_size >= 16u ? lagfx_le32(hdr->payload + 12) : 0u);
                lagfx_task_entry_t *task = NULL;
                for (uint32_t ti = 0; ti < LAGFX_MAX_TASKS; ti++) {
                    if (p->tasks[ti].live) { task = &p->tasks[ti]; break; }
                }
                {   /* diagnostics only: which task the fallback picked, which are live, and which task the last 0x44 named (not known to be the same one) */
                    char live[160]; uint32_t lo = 0, nlive = 0;
                    live[0] = 0;
                    for (uint32_t ti = 0; ti < LAGFX_MAX_TASKS; ti++) {
                        if (!p->tasks[ti].live) continue;
                        nlive++;
                        if (lo + 12 < sizeof live) lo += (uint32_t)snprintf(live + lo, sizeof live - lo, "%u ", p->tasks[ti].id);
                    }
                    uint32_t ch = p->current_chan_id;
                    LAGFX_LOG("diag 0x25 ch=%u stamp=0x%08x arg8=%u picked_task=%d (first live, fallback) live_tasks=%u [%s] last0x44_on_this_ch=%s%u last0x44_any_ch=%s%u (%llu cmds ago) payload_first_u32=%u",
                              ch, hdr->stamp, (unsigned)hdr->arg_count_8b, task ? (int)task->id : -1, nlive, live,
                              (ch < LAGFX_MAX_CHANNELS && p->diag2.last44_valid[ch]) ? "" : "none:", (ch < LAGFX_MAX_CHANNELS) ? p->diag2.last44_task[ch] : 0u,
                              p->diag2.last44_global_valid ? "" : "none:", p->diag2.last44_global_task,
                              (unsigned long long)(p->diag2.seq - p->diag2.last44_global_seq), lagfx_le32(hdr->payload));
                }
                if (task) {
                    register_active_object(task, object_id);
                    LAGFX_LOG("compute: 0x25 registered objectId=0x%x (count=%u) in task=%u (active=%u)",
                              object_id, count, task->id,
                              task->active_objects.count);
                } else {
                    LAGFX_WARN("compute: 0x25 no live task to register objectId=0x%x", object_id);
                }
            }
            }
            break;
        case LAGFX_OP_DEFINE_HOST_TASK:       /* 0x38 on compute ch (pvg_lite.c:826) */
            lagfx_define_host_task(p, hdr);
            break;
        case 0x44:                            /* task object/placement lists (pvg_lite.c:834) */
            if (hdr->payload && hdr->payload_size >= (uint32_t)hdr->arg_count_8b * 8u + 4u)
                lagfx_diag_note_0x44(p, p->current_chan_id, lagfx_le32(hdr->payload + (uint32_t)hdr->arg_count_8b * 8u));
            lagfx_define_task_lists(p, hdr);
            break;
        case LAGFX_OP_IOSURFACE_LOOKUP:       /* 0x28 */
            /* Live evidence shows 0x28 on compute channels too — route
             * to the real lookup handler so resource_registry stays
             * in sync with the cross-task IOSurface lifecycle. */
            lagfx_iosurface_lookup(p, hdr);
            break;
        case LAGFX_OP_CHANNEL_EVENT_34:       /* 0x34 */
        case LAGFX_OP_CHANNEL_EVENT_35:       /* 0x35 */
        case LAGFX_OP_CHANNEL_EVENT_36:       /* 0x36 */
            /* ChannelEventMachine-adjacent (kext-internal scheduler
             * pings). Log + ack. 0x37 is handled above as the
             * per-channel CmdExecIndirect2. */
            LAGFX_LOG("compute: channel_event 0x%02x ch=%u stamp=0x%08x payload_size=%u",
                      (unsigned)hdr->opcode, (unsigned)p->current_chan_id,
                      hdr->stamp, (unsigned)hdr->payload_size);
            break;
        case LAGFX_OP_MAP_MEMORY_IMMEDIATE:   /* 0x39 — CmdMapMemoryImmediate */
            /* 20 B: {flag u32, gpa=PFN<<12 u64, size u64}. These establish the
             * real object->GPA mappings; decode them to correlate a ~5 MB region
             * to the wallpaper surface 0x10 (its placement descriptor reads black,
             * so the true backing is mapped here). */
            if (hdr->payload && hdr->payload_size >= 20u) {
                uint32_t flag = lagfx_le32(hdr->payload + 0);
                uint64_t gpa  = lagfx_le64(hdr->payload + 4);
                uint64_t sz   = lagfx_le64(hdr->payload + 12);
                LAGFX_LOG("MAPMEM 0x39 stamp=0x%08x flag=0x%x gpa=0x%llx size=%llu%s",
                          hdr->stamp, flag, (unsigned long long)gpa,
                          (unsigned long long)sz,
                          sz >= 4u*1024u*1024u ? " <== BIG" : "");
                if (sz >= 4u*1024u*1024u && gpa != 0u) {
                    bool known = false;
                    for (uint32_t bm = 0; bm < p->big_maps_n && bm < 16u; bm++)
                        if (p->big_maps[bm].gpa == gpa) { known = true; break; }
                    if (!known && p->big_maps_n < 16u) {
                        p->big_maps[p->big_maps_n].gpa = gpa;
                        p->big_maps[p->big_maps_n].size = sz;
                        p->big_maps_n++;
                    }
                }
            } else {
                LAGFX_LOG("compute: 0x39 CmdMapMemoryImmediate ch=%u stamp=0x%08x payload_size=%u",
                          (unsigned)p->current_chan_id, hdr->stamp,
                          (unsigned)hdr->payload_size);
            }
            break;

        case LAGFX_OP_VCHAN_REPLACE_PHYSICAL: { /* 0x3c — per-resource replacePhysical on Immediate vchan */
            /* RE: paravirt-re — single kext emit-site at vaddr 0x14564494
             * in AppleParavirtResource::replacePhysical() (vaddr 0x145643f2,
             * mangled __ZN21AppleParavirtResource15replacePhysicalEv).
             * See paravirt-re/classes/AppleParavirtResource.md and the
             * caller annotated/AppleParavirtMemoryMap-commitIntoGPUPageTable.annotated.asm
             * (loop body at 0x1455dc4e calls this for each resource in
             * task[+0xa0] when [chan+0x114] re-binding flag is set).
             *
             * Wire trailer: 8 bytes `{u32 eventID/taskID, u32 counter}` —
             * same emit-helper family as 0x25/0x36 (single
             * apvgpu_cmd_builder_reserve(8) after channel lock, then
             * `[r12]=eventID; [r12+4]=[chan+0x180]=counter`). Total
             * command size = 12 (header) + 8 (trailer) = 20 bytes;
             * matches the live ring delta `(wp - rp) == 0x14` observed
             * in /tmp/lagfx.log compute-drain traces.
             *
             * Semantics: kext notifies host that a per-task Resource has
             * had its host backing pages relocated and any host-side
             * mapping caches should be invalidated. The downstream side-
             * table publishes (two `vt[+0x1b8]` calls at kext 0x14564598 /
             * 0x145645b6) update `[accel_shared+0x380]`'s per-task tracker
             * with the new task[+0x20] / task[+0x270] pointers — these
             * are kext-internal cleanup, not wire data we need to
             * consume.
             *
             * Log+ack correct because: until lagfx allocates real
             * VkImage/VkBuffer per-resource (Stage 30 work; the
             * pre-refactor real-translation paths in dead-code-to-revive/
             * have been ported as parse-and-trace stubs per
             * project_m5_inflight.md), there is no host-side mapping
             * cache to invalidate. The kext does NOT wait on a
             * 0x3c-specific stamp completion — `stamp` is the standard
             * per-channel monotonic that the universal complete_stamp
             * path already raises after dispatch.
             *
             * TODO (Stage 30): when per-resource Vulkan backing lands,
             * look up the resource by `eventID` (== task->id via
             * 0x14563376) and flush any host-side mapping cache. The
             * `counter` field is the per-channel emit counter and is
             * not load-bearing for host behaviour. */
            uint32_t eventID = 0, counter = 0;
            if (hdr->payload && hdr->payload_size >= 8) {
                eventID = lagfx_le32(hdr->payload + 0);
                counter = lagfx_le32(hdr->payload + 4);
            }
            LAGFX_LOG("compute: 0x3c VchanReplacePhysical ch=%u stamp=0x%08x "
                      "eventID=%u counter=%u payload_size=%u",
                      (unsigned)p->current_chan_id, hdr->stamp,
                      eventID, counter, (unsigned)hdr->payload_size);
            break;
        }

        case 0x3b: {
            /* M2c wire RE (2026-07-19): per-ref BACKING/RESIDENCY UPDATE.
             * Payload {u32 seq, u32 ref, u32 =5, u32 =6, u64 addr} (24 B).
             * Live refs 0x13/0x8/0xa/0xc/0xe with addr ~0x226e14. Was dropped
             * entirely before the ring-wrap fix; store latest addr per ref so
             * the resolve paths (gated LAGFX_M2_BACKUPD) can prefer it over
             * the stale placement-table PFN walk. */
            if (hdr->payload && hdr->payload_size >= 24u) {
                uint32_t bseq = lagfx_le32(hdr->payload + 0);
                uint32_t bref = lagfx_le32(hdr->payload + 4);
                uint64_t baddr = lagfx_le64(hdr->payload + 16);
                uint32_t sl = 0; bool found = false;
                for (; sl < p->backing_update_n && sl < 64u; sl++)
                    if (p->backing_update[sl].valid
                        && p->backing_update[sl].ref == bref) { found = true; break; }
                if (!found && p->backing_update_n < 64u)
                    sl = p->backing_update_n++;
                if (sl < 64u) {
                    p->backing_update[sl].ref = bref;
                    p->backing_update[sl].addr = baddr;
                    p->backing_update[sl].valid = 1u;
                }
                /* M2q: the guest announced a CPU write of this ref's backing —
                 * mark the realized texture dirty so the sample-bind refresh
                 * re-reads it even over GPU-rendered content. */
                {
                    lagfx_resource_entry_t *bte =
                        lagfx_resource_lookup_texture(&p->resources, bref);
                    if (bte) bte->backing_dirty = 1u;
                }
                LAGFX_LOG("compute: 0x3b BackingUpdate ch=%u seq=%u ref=0x%x addr=0x%llx",
                          (unsigned)p->current_chan_id, bseq, bref,
                          (unsigned long long)baddr);
            }
            break;
        }

        case 0x43: case 0x45:
            if (lagfx_proto_arm64(p)) {
                /* ARM64 GPU exec: the command buffers are read from the task's address space and their segments walked and counted, nothing
                 * is rendered, and the stamp is completed by the drain loop as for every command (src/protocol/arm64_exec_decode.c). */
                lagfx_arm64_exec_decode(p, hdr);
            } else {
                LAGFX_WARN("compute dispatch: ch=%u unknown opcode 0x%04x stamp=0x%08x", (unsigned)p->current_chan_id, hdr->opcode, hdr->stamp);
                p->unknown_opcode_count++;
            }
            break;

        case 0x04: case 0x05:
            /* ARM64 display channel pointer ops. The original (Henge devices/pvg_metal.m hv_pvg_metal_submit, `if (op == 4) cursorGlyph`, `if (op == 5)` cursor show) uses the SAME
             * numbering as this switch (op = header word 0 & 0xffff); op 4 = a new pointer image in the kernel task's memory, op 5 = pointer shown flag. Neither writes guest memory: the original only
             * redraws its host pointer and then completes the stamp, exactly what the drain loop does here. No pointer is drawn by this library (the shell owns the display), so the op is counted as
             * known-and-ignored (not "unknown") and, only with LAGFX_LOG_CURSOR_OPS=1, its first fields are logged. The x86 numbering has other meanings for 4 / 5 and keeps the unknown path. */
            if (!lagfx_proto_arm64(p)) {
                LAGFX_WARN("compute dispatch: ch=%u unknown opcode 0x%04x stamp=0x%08x", (unsigned)p->current_chan_id, hdr->opcode, hdr->stamp);
                p->unknown_opcode_count++;
            } else {
                p->diag2.ignored_known++;
                lagfx_compute_log_cursor_op(p, hdr);
            }
            break;

        case 0x0a: case 0x0c:
            /* Display-side ops the guest sends on ch4 that Henge's own decoder does not act on either (Apple pvg_lite.c handles 1, 2, 8 only): counted by the diag line, no warning. */
            if (!lagfx_proto_arm64(p)) {
                LAGFX_WARN("compute dispatch: ch=%u unknown opcode 0x%04x stamp=0x%08x", (unsigned)p->current_chan_id, hdr->opcode, hdr->stamp);
                p->unknown_opcode_count++;
            } else {
                p->diag2.ignored_known++;
            }
            break;

        default:
            LAGFX_WARN("compute dispatch: ch=%u unknown opcode 0x%04x stamp=0x%08x",
                       (unsigned)p->current_chan_id, hdr->opcode, hdr->stamp);
            /* M2c wire RE (LAGFX_DUMP_SPV): raw payload hex for unknown opcodes.
             * 0x3b flows now that the ring-wrap drop is fixed and is a suspect
             * for the slab-content upload that would fill the composite vertex
             * buffers we read as text/poison. */
            if (getenv("LAGFX_DUMP_SPV") && hdr->payload && hdr->payload_size) {
                char uh[200]; size_t un = 0;
                uint32_t cap = hdr->payload_size < 64u ? hdr->payload_size : 64u;
                for (uint32_t k = 0; k < cap && un + 3 < sizeof(uh); k++)
                    un += (size_t)snprintf(uh + un, sizeof(uh) - un, "%02x ",
                                           hdr->payload[k]);
                LAGFX_LOG("UNKOP 0x%04x len=%u: %s", hdr->opcode,
                          (unsigned)hdr->payload_size, uh);
            }
            p->unknown_opcode_count++;
            break;
    }
}

static void channel_compute_dispatcher_redrive_held_cb(lagfx_protocol_t *p);
/* ARM64, macOS 13's GPU driver: its work command 0x37 is 0x43's {task, resources, buffers} with 24-byte resource entries ({ref, flags} and four more words)
 * ahead of the 16-byte buffers. Henge's pvg_metal.m (upstream 623d9f11) replays it as 0x43; this does the same in the command's own scratch copy, in place
 * (every destination word is at or before its source word), so the exec carrier and everything behind it see an ordinary 0x43. The barriers (arg_count_8b * 8
 * bytes, first in the payload) stay where they are. false = does not fit / bad counts: the command is left as 0x37 (counted and logged by the reject path). */
static bool a64_repack_0x37(uint8_t *cmd_buf, uint32_t length, uint16_t arg_count_8b, uint32_t *new_length) {
    const uint32_t skip = (uint32_t)arg_count_8b * 8u;
    if (length < LAGFX_CMD_HEADER_BYTES + skip + 12u) return false;
    uint8_t *args = cmd_buf + LAGFX_CMD_HEADER_BYTES + skip;
    const uint32_t n = length - LAGFX_CMD_HEADER_BYTES - skip;
    uint32_t nres = lagfx_le32(args + 4), nbuf = lagfx_le32(args + 8);
    if (nres >= 65536u || nbuf >= 65536u || 12ull + nres * 24ull + nbuf * 16ull > n) return false;
    for (uint32_t i = 0; i < nres; i++) {   /* {ref, flags} of each 24-byte entry, packed to 8 bytes (forward: dest <= source) */
        memmove(args + 12u + i * 8u, args + 12u + i * 24u, 8u);
    }
    memmove(args + 12u + nres * 8u, args + 12u + nres * 24u, nbuf * 16ull);
    *new_length = LAGFX_CMD_HEADER_BYTES + skip + 12u + nres * 8u + nbuf * 16u;
    return true;
}

static size_t drain_impl(lagfx_protocol_t *p, uint32_t chan_id);

/* Drain ring buffer for compute channels. Returns number of commands processed. */
static size_t drain_impl(lagfx_protocol_t *p, uint32_t chan_id);

/* Re-run channels whose head command is held by a barrier (queue on only). Counts as a drain nesting (no redrive from the polls inside). */
size_t channel_compute_retry_held(lagfx_protocol_t *p) {
    size_t n = 0;
    uint32_t held = lagfx_arm64_held_channels(p);
    if (!held) return 0;
    p->a64_drain_depth++;
    for (uint32_t ch = 1; held && ch <= 4; ch++) {
        if (!(held & (1u << ch))) continue;
        held &= ~(1u << ch);
        if (!lagfx_arm64_chan_enter(p, ch)) continue;
        uint8_t save = p->current_chan_id; p->current_chan_id = (uint8_t)ch;
        n += drain_impl(p, ch);
        p->current_chan_id = save;
        lagfx_arm64_chan_leave(p, ch);
    }
    p->a64_drain_depth--;
    return n;
}

/* Async pipeline compile (LAGFX_PIPE_ASYNC=1): bound of a deferred command's wait (LAGFX_PIPE_DEFER_MS, default 120000 = the barrier exemption's bound). A driver compile that never
 * returns must not keep the channel (and, through a64_pipe_wait_mask, every other channel's exec) held for ever: once a channel's bit is older than the bound it is released and its
 * command re-runs ONCE more (a64_pipe_force_sync_mask: the exec cannot defer again) and takes the build only if it has finished; otherwise the command FAILS (counted, cached, no
 * synchronous compile is ever started here). Exec lock held. */
static void pipe_wait_expire(lagfx_protocol_t *p) {
    const char *e = getenv("LAGFX_PIPE_DEFER_MS");
    const uint64_t max_ns = (e && *e ? strtoull(e, NULL, 10) : 120000ull) * 1000000ull;
    const uint64_t now = lagfx_hold_now_ns();
    for (uint32_t ch = 0; ch < 32u; ch++) {
        const uint32_t b = 1u << ch;
        if (!(p->a64_pipe_wait_mask & b)) continue;
        if (!p->a64_pipe_wait_t0_ns[ch]) { p->a64_pipe_wait_t0_ns[ch] = now; continue; }   /* a bit without a start time (set by a test / older path): the bound starts now */
        if (now - p->a64_pipe_wait_t0_ns[ch] < max_ns) continue;
        LAGFX_WARN("pipeline-async: channel %u waited %llu ms for a pipeline build: wait released, the command re-runs and fails if the build is still not finished", ch, (unsigned long long)((now - p->a64_pipe_wait_t0_ns[ch]) / 1000000ull));
        p->a64_pipe_wait_mask &= ~b, p->a64_pipe_force_sync_mask |= b, p->a64_held_chan_mask |= b;
        p->diag2.exec.run.pipe_wait_timeouts++;
    }
}
/* The channel has no command left in its ring (reset, dropped as garbage, descriptor gone): a wait / hold recorded for it is stale and would block the other channels for ever. */
static void pipe_wait_clear_stale(lagfx_protocol_t *p, uint32_t chan_id) {
    const uint32_t b = 1u << (chan_id & 31u);
    if (p->a64_pipe_wait_mask & b) p->diag2.exec.run.pipe_wait_stale_cleared++;
    p->a64_pipe_wait_mask &= ~b, p->a64_pipe_force_sync_mask &= ~b, p->a64_held_chan_mask &= ~b;
    lagfx_a64_exec_chan_wait_clear(p, chan_id);
}

static size_t drain_impl(lagfx_protocol_t *p, uint32_t chan_id) {
    if (!lagfx_protocol_is_valid(p)) {
        return 0;
    }
    lagfx_xg_tick(p);   /* g7-gpu-xlate statistics line (arm64 only, throttled) */
    /* ARM64 deferred completion (LAGFX_ARM64_EXEC=1): retire what the GPU finished since the last drain. No-op when off. */
    if (p->a64cq || lagfx_arm64_cq_ensure(p)) lagfx_arm64_poll_completions(p);

    /* Look up the per-channel ring geometry from the FIFORingDescriptor.
     * Helper lives in ring_common.{c,h}; shared with display dispatcher. */
    uint64_t desc_gpa = 0;
    uint32_t write_ptr = 0;
    uint32_t read_ptr = 0;
    uint64_t page0_gpa = 0;
    lagfx_sub_enter(LAGFX_SUB_GMEM);
    const bool desc_ok = lagfx_ring_fifo_descriptor_read(p, chan_id, &desc_gpa, &write_ptr, &read_ptr, &page0_gpa);
    lagfx_sub_leave();
    if (!desc_ok) {
        pipe_wait_clear_stale(p, chan_id);
        return 0;
    }

    lagfx_sub_enter(LAGFX_SUB_GMEM);
    uint32_t ring_size = lagfx_ring_size_from_table(p, page0_gpa, LAGFX_COMPUTE_RING_SIZE);
    lagfx_sub_leave();

    if (write_ptr == read_ptr) {
        pipe_wait_clear_stale(p, chan_id);   /* nothing left in the ring (guest reset it / the command was dropped): no deferred command, so nothing to wait behind */
        LAGFX_TRACE("compute drain: ch=%u caught up rp=0x%x wp=0x%x",
                    chan_id, read_ptr, write_ptr);
        return 0;
    }

    LAGFX_LOG("compute drain: ch=%u desc_gpa=0x%llx page0_gpa=0x%llx "
              "ring_size=0x%x rp=0x%x wp=0x%x",
              chan_id,
              (unsigned long long)desc_gpa,
              (unsigned long long)page0_gpa,
              ring_size, read_ptr, write_ptr);

    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    if (!dev || !dev->desc.shell.read_memory) {
        LAGFX_WARN("compute drain: no shell.read_memory callback");
        return 0;
    }

    uint32_t rp = read_ptr;
    size_t cmds = 0;
    p->a64_held_chan_mask &= ~(1u << (chan_id & 31u));   /* set again below if the next command is held again */
    const bool a64 = lagfx_proto_arm64(p);
    /* ARM64 (Apple pvg_lite.c do_channel): free-running u32 counters; more pending than the ring holds means the pointers are garbage: drop it all. */
    if (a64 && (uint32_t)(write_ptr - rp) > ring_size) {
        LAGFX_WARN("compute drain: ch=%u %x bytes pending in a %x-byte ring; dropped", chan_id, (unsigned)(write_ptr - rp), ring_size);
        rp = write_ptr;
        pipe_wait_clear_stale(p, chan_id);
    }
    for (unsigned i = 0; i < LAGFX_COMPUTE_DRAIN_MAX_CMDS; ++i) {
        if (rp == write_ptr) break;
        if (a64 && (uint32_t)(write_ptr - rp) < LAGFX_CMD_HEADER_BYTES) {   /* a partial header is not yet a command: wait, do not read past wp */
            break;
        }

        /* Header read MUST be chunk-resolved: at rp=0xffc the 12-byte header
         * straddles the ring-page boundary and the ring's data pages are NOT
         * physically contiguous — the old flat read pulled the length dword
         * from the wrong physical page → length=0 → "bad length … stop" →
         * every later command in the batch silently dropped. */
        uint8_t hdr_buf[LAGFX_CMD_HEADER_BYTES];
        lagfx_sub_enter(LAGFX_SUB_GMEM);
        const bool hdr_ok = lagfx_ring_read_bytes(p, page0_gpa, ring_size, rp, LAGFX_CMD_HEADER_BYTES, hdr_buf);
        lagfx_sub_leave();
        if (!hdr_ok) {
            LAGFX_WARN("compute drain: ch=%u header read failed at rp=0x%x",
                       chan_id, rp);
            break;
        }

        uint16_t opcode       = lagfx_le16(hdr_buf + 0);
        uint16_t arg_count_8b = lagfx_le16(hdr_buf + 2);
        uint32_t length       = lagfx_le32(hdr_buf + 4);
        uint32_t stamp        = lagfx_le32(hdr_buf + 8);

        if (a64 && (length < LAGFX_CMD_HEADER_BYTES || length > (uint32_t)(write_ptr - rp) || (length & 3u))) {
            /* Apple drops the rest of the ring on such a command instead of stopping with rp unmoved (which would stall this channel forever). */
            LAGFX_WARN("compute drain: ch=%u bad command len=0x%x op=0x%04x at rp=0x%x (%x bytes pending); rest dropped",
                       chan_id, length, opcode, rp, (unsigned)(write_ptr - rp));
            rp = write_ptr;
            pipe_wait_clear_stale(p, chan_id);
            break;
        }
        /* Barriers gate processing across channels (queue on): the command stays in the ring until the channel it names has submitted up to the stamp. */
        if (a64 && p->a64cq && arg_count_8b && length >= LAGFX_CMD_HEADER_BYTES + 8u) {
            uint32_t nb = arg_count_8b < LAGFX_A64CQ_MAX_BARRIERS ? arg_count_8b : LAGFX_A64CQ_MAX_BARRIERS;
            if (nb * 8u > length - LAGFX_CMD_HEADER_BYTES) nb = (length - LAGFX_CMD_HEADER_BYTES) / 8u;
            uint8_t bar[LAGFX_A64CQ_MAX_BARRIERS * 8u];
            lagfx_sub_enter(LAGFX_SUB_GMEM);
            const bool bar_ok = nb && lagfx_ring_read_bytes(p, page0_gpa, ring_size, rp + LAGFX_CMD_HEADER_BYTES, nb * 8u, bar);
            lagfx_sub_leave();
            if (bar_ok) {
                uint32_t dep = lagfx_arm64_barrier_blocker(p, chan_id, bar, nb);
                if (dep >= 1 && dep <= 4 && lagfx_arm64_chan_enter(p, dep)) {   /* hand the dependency's work over first (Henge do_channel) */
                    uint8_t save = p->current_chan_id; p->current_chan_id = (uint8_t)dep;
                    lagfx_arm64_barrier_note_drain(p);
                    drain_impl(p, dep);
                    p->current_chan_id = save;
                    lagfx_arm64_chan_leave(p, dep);
                }
                if (lagfx_arm64_barrier_gate(p, chan_id, bar, nb) == LAGFX_BARRIER_HOLD) {   /* rp stays: retried by the end of any drain / the poll (no doorbell) */
                    p->a64_redrive = channel_compute_dispatcher_redrive_held_cb;
                    break;
                }
            }
        }
        if (a64 && length > LAGFX_COMPUTE_MAX_CMD_BYTES && length <= ring_size) {
            /* valid for Apple, larger than our scratch: skip it visibly rather than stall */
            LAGFX_WARN("compute drain: ch=%u command len=0x%x op=0x%04x exceeds scratch; skipped", chan_id, length, opcode);
            if (p->a64cq) {   /* deferred-completion mode: a skipped command still completes its stamp (in order), the guest must not wait for it */
                lagfx_cmd_header_t sh = { .opcode = opcode, .arg_count_8b = arg_count_8b, .length = length, .stamp = stamp };
                lagfx_arm64_submit_dropped(p, chan_id, &sh);
            }
            rp += length;
            continue;
        }
        if (length < LAGFX_CMD_HEADER_BYTES ||
            length > LAGFX_COMPUTE_MAX_CMD_BYTES ||
            length > ring_size) {
            LAGFX_WARN("compute drain: ch=%u bad length 0x%x at rp=0x%x "
                       "opcode=0x%04x first8=%02x%02x%02x%02x%02x%02x%02x%02x — stop",
                       chan_id, length, rp, opcode,
                       hdr_buf[0], hdr_buf[1], hdr_buf[2], hdr_buf[3],
                       hdr_buf[4], hdr_buf[5], hdr_buf[6], hdr_buf[7]);
            break;
        }

        /* ARM64 + LAGFX_ARM64_EXEC=1: while an exec is still running on the GPU (bounded wait ran out: slow, NOT failed) the next command that would touch the
         * same resources (exec 0x43/0x45, synchronize/invalidate 0x34/0x35/0x3e) stays UNPROCESSED in the ring: the read pointer is not advanced, nothing completes
         * early and nothing fails. Commands behind it on this channel wait too (order). channel_compute_dispatcher_redrain_held() / the next drain retries once
         * the exec finished. Only a FAULTed GPU (device lost / hard timeout) does not hold: the command then completes as failed through the queue. */
        const uint32_t cbit = 1u << (chan_id & 31u);
        /* Async pipeline compile (LAGFX_PIPE_ASYNC=1): an exec deferred on ANOTHER channel keeps its place (order), and on this channel the deferred command waits while anything still compiles. */
        if (a64 && p->a64_pipe_wait_mask) pipe_wait_expire(p);   /* a build that never ends must not hold anything for ever */
        const bool is_exec = opcode == 0x43 || opcode == 0x45 || (a64 && opcode == 0x37);   /* 0x37: macOS 13's exec, repacked as 0x43 below */
        bool pipe_wait;
        if (a64 && p->a64_pipe_wait_mask && lagfx_a64_exec_chan_hold_enabled()) {
            /* LAGFX_PIPE_CHAN_HOLD=1: only THIS channel waits for ITS build (or for an older deferred command it shares a resource with: decided inside the exec, which defers a conflicting
             * exec itself). An exec of another channel runs; synchronize / invalidate still wait while any channel is deferred (they read what an earlier exec may write). */
            const bool own = (p->a64_pipe_wait_mask & cbit) && lagfx_a64_exec_chan_wait_held(p, chan_id);
            pipe_wait = own || (!is_exec && (p->a64_pipe_wait_mask & ~cbit));
        } else pipe_wait = a64 && p->a64_pipe_wait_mask && ((p->a64_pipe_wait_mask & ~cbit) || lagfx_a64_exec_pipe_inflight(p) > 0);
        if (a64 && p->a64cq && (is_exec || opcode == 0x34 || opcode == 0x35 || opcode == 0x3e) &&
            (pipe_wait || (lagfx_a64_res_is_pending(p) && !lagfx_arm64_gpu_faulted(p) && lagfx_a64_res_poll(p, 0) == LAGFX_A64_PENDING))) {
            p->a64_held_chan_mask |= 1u << (chan_id & 31u);
            p->a64_redrive = channel_compute_dispatcher_redrive_held_cb;
            p->diag2.exec.run.held++;
            break;
        }

        /* Read body. For compute (64 KiB ring) a command can straddle
         * a page boundary within the same ring slot — resolve each
         * 4 KiB chunk independently because page0[i] may map to
         * non-contiguous physical pages.
         *
         * Body lands in the protocol's compute scratch (state.h's
         * "Per-dispatcher scratch buffers"). BQL-serialised. */
        uint8_t *cmd_buf = p->scratch_compute;
        lagfx_sub_enter(LAGFX_SUB_GMEM);
        bool body_ok = true;
        uint32_t bytes_read = 0;
        while (bytes_read < length) {
            uint64_t chunk_gpa = 0;
            if (!lagfx_ring_resolve_data_gpa(p, page0_gpa, ring_size,
                                        rp + bytes_read, &chunk_gpa)) {
                body_ok = false;
                break;
            }
            uint32_t chunk_off_in_page = (uint32_t)(chunk_gpa & (lagfx_ring_page_size(p) - 1u));
            uint32_t chunk_len = lagfx_ring_page_size(p) - chunk_off_in_page;
            if (chunk_len > length - bytes_read) {
                chunk_len = length - bytes_read;
            }
            if (!dev->desc.shell.read_memory(dev->desc.shell.opaque,
                                              chunk_gpa, chunk_len,
                                              cmd_buf + bytes_read)) {
                LAGFX_WARN("compute drain: ch=%u body chunk DMA failed",
                           chan_id);
                body_ok = false;
                break;
            }
            bytes_read += chunk_len;
        }
        lagfx_sub_leave();
        if (!body_ok) break;

        uint16_t hop = opcode;
        uint32_t hlen = length;   /* the command as handed on (rp still advances by `length`, the ring's size of it) */
        if (a64 && opcode == 0x37 && a64_repack_0x37(cmd_buf, length, arg_count_8b, &hlen)) hop = 0x43;
        lagfx_cmd_header_t hdr;
        hdr.opcode       = hop;
        hdr.arg_count_8b = arg_count_8b;
        hdr.length       = hlen;
        hdr.stamp        = stamp;
        hdr.payload_size = (uint16_t)((hlen > LAGFX_CMD_HEADER_BYTES)
                                       ? (hlen - LAGFX_CMD_HEADER_BYTES)
                                       : 0u);
        hdr.payload      = (hdr.payload_size > 0)
                              ? (cmd_buf + LAGFX_CMD_HEADER_BYTES)
                              : NULL;

        lagfx_diag_cmd(p, LAGFX_DIAG_COMPUTE, chan_id, rp, cmd_buf, length);   /* diagnostics only */
        /* ARM64 + LAGFX_ARM64_EXEC=1: the stamp is completed by the completion queue (now if no GPU work was attached, else after it finished). */
        lagfx_arm64_submit_ctx_t *sctx = a64 ? lagfx_arm64_submit_begin(p, chan_id, &hdr) : NULL;
        p->a64_pipe_wait_mask &= ~cbit;   /* re-set below if this run is deferred again */
        p->a64_exec_deferred = false;
        const bool force_sync = a64 && (p->a64_pipe_force_sync_mask & cbit);
        if (force_sync) lagfx_a64_exec_force_sync(p, true);   /* the wait ran out: this one run builds synchronously, it cannot defer */
        lagfx_sub_enter(LAGFX_SUB_DECODE);
        dispatch_command(p, &hdr);
        lagfx_sub_leave();
        if (force_sync) lagfx_a64_exec_force_sync(p, false), p->a64_pipe_force_sync_mask &= ~cbit;
        if (a64 && p->a64_exec_deferred) {   /* a draw needs a pipeline that is still compiling: the exec was thrown away, the command stays in the ring (rp not advanced, no stamp, not counted) */
            p->a64_exec_deferred = false;
            lagfx_arm64_submit_cancel(p, sctx);
            if (!(p->a64_pipe_wait_mask & cbit)) p->a64_pipe_wait_t0_ns[chan_id & 31u] = lagfx_hold_now_ns();
            p->a64_pipe_wait_mask |= cbit, p->a64_held_chan_mask |= cbit;
            p->a64_redrive = channel_compute_dispatcher_redrive_held_cb;
            p->diag2.exec.run.held++;
            break;
        }

        /* Per-channel stamp slot = chan_id (1..4 → SLOT_COMPUTE_1..4). */
        if (sctx) lagfx_arm64_submit_end(p, sctx);
        else      lagfx_protocol_complete_stamp_slot(p, chan_id, stamp);

        p->total_cmds_seen++;
        cmds++;
        rp = rp + length;  /* absolute, monotonic — see per-channel-ring-pfn-array.md */
    }

    if (a64 && p->a64cq && rp != write_ptr && cmds >= LAGFX_COMPUTE_DRAIN_MAX_CMDS) {   /* per-drain cap reached with commands left: the poll resumes them (never dropped, no new doorbell) */
        p->a64_held_chan_mask |= 1u << (chan_id & 31u);
        p->a64_redrive = channel_compute_dispatcher_redrive_held_cb;
    }

    /* Publish the drained position back to the descriptor so the
     * kext's watchdog observes progress (channel-progress-flag-RE.md). */
    lagfx_ring_publish_read_ptr(p, desc_gpa, rp);
    if (p->a64cq) lagfx_arm64_poll_completions(p);   /* one IRQ for everything this drain queued that is already finished */

    LAGFX_LOG("compute drain: ch=%u drained=%zu new rp=0x%x",
              chan_id, cmds, rp);
    return cmds;
}

/* The public drain. ARM64 + LAGFX_ARM64_EXEC=1: runs under the execution lock (state.h a64_exec_owner), so the ring read pointer, the held masks and the exec
 * mirror are only ever touched by one thread: a held command is read, executed and its rp advanced by exactly one drain. Queue on: the channel is guarded
 * against recursion (barrier dependency drains) and, at the end, channels held by a barrier are retried (this drain may have released one). */
size_t channel_compute_dispatcher_drain(lagfx_protocol_t *p, uint32_t chan_id) {
    if (!lagfx_protocol_is_valid(p)) return 0;
    bool lk = lagfx_proto_arm64(p) && lagfx_a64_res_enabled();
    if (lk) lagfx_a64_exec_lock(p);
    /* The door dispatcher stores current_chan_id BEFORE this lock is taken: a second vCPU ringing another channel's doorbell while this drain runs overwrote it, and the exec path reads it (stamp slot,
     * per-channel hold bookkeeping, display index). Set it from the argument once the lock is ours; nested drains (dependency / redrive) already set the same value. */
    p->current_chan_id = (uint8_t)chan_id;
    const bool outer = p->a64_drain_depth == 0;   /* hold ledger: only the outermost drain (barrier retries recurse) */
    const uint64_t hold_t0 = outer ? lagfx_hold_now_ns() : 0;
    if (outer) lagfx_sub_drain_begin_at(hold_t0);
    p->a64_drain_depth++;
    bool own = lagfx_arm64_cq_ensure(p) && lagfx_arm64_chan_enter(p, chan_id);   /* queue off: no guard, nothing changes */
    size_t n = drain_impl(p, chan_id);
    if (own) {
        lagfx_arm64_chan_leave(p, chan_id);
        if (lagfx_arm64_held_channels(p)) n += channel_compute_retry_held(p);
    }
    p->a64_drain_depth--;
    if (outer) { lagfx_sub_drain_end(); lagfx_hold_note(LAGFX_HOLD_DRAIN, hold_t0, 0); }
    if (lk) lagfx_a64_exec_unlock(p);
    return n;
}

/* Retries the channels that hold a command behind an in-flight exec (see the hold in the drain_impl). Runs with the execution lock (taken here when called
 * directly; from lagfx_arm64_poll_completions it is already held). Cheap no-op when nothing is held. */
size_t channel_compute_dispatcher_redrain_held(lagfx_protocol_t *p) {
    size_t n = 0;
    if (!lagfx_protocol_is_valid(p) || !p->a64_held_chan_mask) return 0;
    if (!lagfx_a64_exec_trylock(p)) return 0;   /* the other thread is draining: it will run them */
    if (p->a64_pipe_wait_mask) pipe_wait_expire(p);
    if (!(lagfx_a64_res_is_pending(p) && !lagfx_arm64_gpu_faulted(p) && lagfx_a64_res_poll(p, 0) == LAGFX_A64_PENDING) && (lagfx_a64_exec_chan_hold_enabled() || !(p->a64_pipe_wait_mask && lagfx_a64_exec_pipe_inflight(p) > 0))) {   /* chan-hold mode: each channel decides in its own drain */
        uint32_t mask = p->a64_held_chan_mask;
        for (uint32_t ch = 0; ch < 32u; ch++)
            if (mask & (1u << ch)) { uint8_t save = p->current_chan_id; p->current_chan_id = (uint8_t)ch; n += channel_compute_dispatcher_drain(p, ch); p->current_chan_id = save; }
    }
    lagfx_a64_exec_unlock(p);
    return n;
}
/* The poll's redrive (exec lock held, not inside a drain): both kinds of held channel, exec-held first. */
static void channel_compute_dispatcher_redrive_held_cb(lagfx_protocol_t *p) {
    channel_compute_dispatcher_redrain_held(p);
    channel_compute_retry_held(p);
}
