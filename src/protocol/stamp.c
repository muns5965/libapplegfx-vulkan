/*
 * libapplegfx-vulkan — Stamp advancement infrastructure
 * src/protocol/stamp.c
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 */

#include "state.h"
#include "../device.h"  /* Full lagfx_device definition for shell callback access */
#include "../common/log.h"
#include "../common/write_tag.h"

/* Monotonic stamp-cell advance — never regresses.
 *
 * Stamp cell GPA per PROTOCOL.md §6.1 is:
 *
 *   cell_gpa = (ring_base_pfn << 12) + slot * 4
 *
 * NOT `ring_base_gpa + slot*4`. The latter is wrong because
 * `ring_base_gpa = (ring_base_pfn << 12) + ring_start_offset`, which
 * pushes the stamp cell into the command FIFO ring page instead of
 * the stampBases[] page. Without this distinction the kext parks in
 * waitForStamp forever because `*stampBases[slot]` (a different page
 * from where we wrote) never advances. See also
 * stampBases-runtime-address.md and the howto/how-to-host-stamp-
 * completion.md canonical implementation.
 */
void lagfx_advance_stamp_cell(lagfx_protocol_t *p, uint32_t slot, uint32_t target) {
    if (!lagfx_protocol_is_valid(p)) return;

    /* No ring base PFN yet → kext hasn't published the stamp page;
     * suppress the write (writing to GPA=0+slot*4 would clobber low
     * RAM in the guest). The stamp-unit test exercises this guard. */
    if (p->ring_base_pfn == 0u) {
        LAGFX_TRACE("stamp_cell[%u]: ring_base_pfn=0, suppressing write target=%u",
                    slot, target);
        return;
    }

    /* (ring_base_pfn << 12) + slot*4 — NOT ring_base_gpa. */
    uint64_t cell_addr = lagfx_pfn_to_gpa(p, p->ring_base_pfn) + (slot * 4);
    uint32_t cur = 0u;

    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    if (dev && dev->desc.shell.read_memory) {
        if (!dev->desc.shell.read_memory(dev->desc.shell.opaque, cell_addr, 4, &cur)) {
            LAGFX_LOG("stamp_cell[%u]: read failed at 0x%llx, using cur=0", slot, (long long)cell_addr);
        }
    } else if (dev && !dev->desc.shell.read_memory) {
        /* Shell has no read_memory callback — tests can inspect cell value directly */
        LAGFX_LOG("stamp_cell[%u]: no read_memory callback, using cur=0", slot);
    }

    /* Write max(target, cur+1), floor of 1 */
    uint32_t next = target > cur ? target : cur + 1;
    if (next < 1) next = 1;

    if (dev && dev->desc.shell.write_memory) {
        LAGFX_WTAG_BEGIN(wt, LAGFX_WR_STAMP, 0, slot, 0, 0, 4);
        const bool wr_ok = dev->desc.shell.write_memory(dev->desc.shell.opaque, cell_addr, 4, &next);
        LAGFX_WTAG_END(wt);
        if (!wr_ok) {
            LAGFX_LOG("stamp_cell[%u]: write failed at 0x%llx", slot, (long long)cell_addr);
        } else {
            LAGFX_LOG("stamp_cell[%u]: %u -> %u", slot, cur, next);
        }
    } else if (!dev || !dev->desc.shell.write_memory) {
        /* Shell has no write_memory callback — tests can inspect cell value directly */
        LAGFX_LOG("stamp_cell[%u]: no write_memory callback, would write %u", slot, next);
    }
}

/* Complete stamp for a specific slot, without raising the interrupt. The stamp cell and the pending bit are published; the caller raises the
 * interrupt (lagfx_protocol_raise_completion_irq) once for however many slots it completed (arm64 deferred completion batches). */
void lagfx_protocol_complete_stamp_slot_noirq(lagfx_protocol_t *p, uint32_t slot, uint32_t stamp) {
    if (!lagfx_protocol_is_valid(p)) return;

    p->last_completed_stamp = stamp;
    p->total_cmds_completed += 1;

    /* Advance the stamp cell monotonically */
    lagfx_advance_stamp_cell(p, slot, stamp);

    /* Set pending bitmask bit for this slot with release ordering, so
     * the BAR-read thread that does the xchg-acquire sees both the
     * stamp-cell DMA write above and this bit. See state.h's
     * pending_stamps_bitmask doc-block for the cross-thread contract. */
    uint32_t prev = atomic_fetch_or_explicit(&p->pending_stamps_bitmask,
                                              (1u << slot),
                                              memory_order_release);
    uint32_t new_mask = prev | (1u << slot);

    LAGFX_LOG("complete_stamp[slot=%u]: stamp=0x%08x mask=0x%x",
              slot, stamp, new_mask);
}

void lagfx_protocol_raise_completion_irq(lagfx_protocol_t *p) {
    if (!lagfx_protocol_is_valid(p)) return;
    lagfx_device_t *dev = (lagfx_device_t *)p->dev;
    if (dev && dev->desc.shell.raise_interrupt) {
        dev->desc.shell.raise_interrupt(dev->desc.shell.opaque, 0u);
        p->diag2.irq_raised++;
    }
}

/* Complete stamp for a specific slot (cell + pending bit + interrupt). Unchanged behaviour. */
void lagfx_protocol_complete_stamp_slot(lagfx_protocol_t *p, uint32_t slot, uint32_t stamp) {
    if (!lagfx_protocol_is_valid(p)) return;
    lagfx_protocol_complete_stamp_slot_noirq(p, slot, stamp);
    lagfx_protocol_raise_completion_irq(p);
}

/* Complete stamp for root channel (slot 0) */
void lagfx_protocol_complete_stamp(lagfx_protocol_t *p, uint32_t stamp) {
    lagfx_protocol_complete_stamp_slot(p, SLOT_ROOT_CHANNEL, stamp);
}
