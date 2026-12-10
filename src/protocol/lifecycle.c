/*
 * libapplegfx-vulkan — Protocol lifecycle management
 * src/protocol/lifecycle.c
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 */

#include "protocol/gamma_diag.h"
#include "draw_diag.h"
#include "state.h"
#include "state_ids.h"
#include "arm64_completion.h"
#include "arm64_exec_run.h"
#include "arm64_resources.h"
#include "../common/log.h"

#include <stdlib.h>
#include <string.h>

lagfx_protocol_t* lagfx_protocol_new(struct lagfx_device *dev) {
    lagfx_protocol_t *p = calloc(1, sizeof(*p));
    if (!p) {
        LAGFX_ERR("protocol_new: out of memory");
        return NULL;
    }

    p->magic = LAGFX_PROTOCOL_MAGIC;
    p->dev = dev;  /* Set back-reference to device */

    /* Set initial register shadow (STATUS_CONTROL: present + ready) */
    p->reg[REG_STATUS_CONTROL] = 0x3u;

    LAGFX_LOG("protocol_new: created");
    return p;
}

void lagfx_protocol_free(lagfx_protocol_t *p) {
    if (!lagfx_protocol_is_valid(p)) return;

    LAGFX_LOG("protocol_free: seen=%llu completed=%llu",
              (unsigned long long)p->total_cmds_seen,
              (unsigned long long)p->total_cmds_completed);

    lagfx_arm64_cq_shutdown(p, 0);   /* normally already done by lagfx_device_free while Vulkan is alive */
    lagfx_wba_free(&p->diag2.exec.wba);
    lagfx_state_ids_free(p);
    lagfx_a64_exec_free(p);   /* ARM64 exec objects + resource mirror, before the Vulkan device goes (device.c frees the protocol first) */
    free(p->scratch_exec_heap);
    lagfx_draw_diag_free(p);
    lagfx_gd_reset();   /* the gamma selection is process-wide: a new protocol instance (VM restart in the same process) must not inherit the previous table */
    memset(p, 0, sizeof(*p));
    free(p);
}

void lagfx_protocol_reset(lagfx_protocol_t *p) {
    if (!lagfx_protocol_is_valid(p)) return;

    lagfx_a64_exec_lock(p);   /* a concurrent drain / timer poll waits (or skips) until the reset is over */
    /* Clear tables and inflight state; preserve ring geometry */
    lagfx_arm64_cq_shutdown(p, 1000);   /* uncompleted stamps are dropped; the guest is being reset */
    lagfx_state_ids_free(p);            /* every handle belonged to a task */
    lagfx_a64_exec_free(p);             /* the tasks (and so every object ref, pipeline and mirror) go away */
    memset(p->tasks, 0, sizeof(p->tasks));
    memset(p->fifos, 0, sizeof(p->fifos));
    memset(p->display_child_rings, 0, sizeof(p->display_child_rings));

    p->total_cmds_seen = 0;
    p->total_cmds_completed = 0;
    p->unknown_opcode_count = 0;
    p->write_ptr = 0;
    p->read_ptr = 0;
    p->a64_pipe_wait_mask = 0, p->a64_exec_deferred = false;
    p->a64_held_chan_mask = 0;   /* nothing is held across a reset */
    /* Atomic stores are required because cross-thread readers may
     * already be observing the field. memory_order_relaxed is fine
     * here — caller is responsible for quiescing the device before
     * reset; the atomics just keep the write race-free. */
    atomic_store_explicit(&p->pending_stamps_bitmask, 0u,
                          memory_order_relaxed);
    atomic_store_explicit(&p->pending_displays_bitmask, 0u,
                          memory_order_relaxed);
    lagfx_a64_exec_unlock(p);
}
