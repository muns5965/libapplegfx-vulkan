/*
 * libapplegfx-vulkan -- registry of the gpuResourceIDs answered for tags 466 / 467 / 468 (render pipeline state, compute pipeline state, depth-stencil state).
 * src/protocol/state_ids.h
 *
 * Apple's host (pvg_metal.m info()) answers the real MTLResourceID of the object; the guest then WRITES that 8-byte id into its own data (argument buffers, indirect
 * command buffers, visible function tables) and the GPU reads it there. lagfx answers its own opaque handle (lagfx_info_state_id: kind << 56 | task << 32 | ref).
 * This registry remembers which handles were issued, and with what object-table entry, so a later dereference can tell a live handle from a forged, stale (the
 * ref was released or rewritten) or torn-down one. It has no Vulkan dependency. NOTHING consumes the resolved ref yet: the consumers (an argument-buffer read of a
 * pipeline id in a shader, executeCommandsInBuffer, setVisibleFunctionTable) are not implemented, and ArgumentBuffersTier stays 1.
 */
#ifndef LAGFX_PROTOCOL_STATE_IDS_H
#define LAGFX_PROTOCOL_STATE_IDS_H

#include <stdbool.h>
#include <stdint.h>
#include "state.h"

typedef enum {
    LAGFX_SID_OK = 0,
    LAGFX_SID_NOT_HANDLE,      /* 0, or kind outside 1..3: not one of ours */
    LAGFX_SID_KIND_MISMATCH,   /* a handle of ours, but of another kind than the caller expects */
    LAGFX_SID_UNKNOWN,         /* well-formed but never issued (forged / guessed) or already dropped */
    LAGFX_SID_TASK_GONE,       /* issued, but the task was torn down */
    LAGFX_SID_UNREADABLE,      /* the task's object entry cannot be read now */
    LAGFX_SID_STALE,           /* the ref is empty now, no longer a serialized object, or its 12-byte entry changed since the handle was issued */
} lagfx_sid_status_t;

typedef struct {
    uint64_t issued, issue_unregistered, resolved, rej_not_handle, rej_kind, rej_unknown, rej_task_gone, rej_unreadable, rej_stale, dropped;
    uint32_t live;
} lagfx_sid_stats_t;

/* Records the handle `id` (kind 1..3) of (task, ref) with the object entry as it is NOW. false (nothing recorded, counted as issue_unregistered): the entry is unreadable, empty
 * or not a serialized object (type 7), or the table is full. The caller answers the handle either way. A second issue of the same id refreshes the snapshot. */
bool lagfx_state_ids_issue(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t kind, uint32_t ref, uint64_t id);
/* Validates `id`: well-formed, of `expected_kind` (0 = any), issued, its task still live, its object entry unchanged. On OK, *kind / *task_id / *ref receive the parts (each may be NULL). */
lagfx_sid_status_t lagfx_state_ids_resolve(lagfx_protocol_t *p, uint64_t id, uint32_t expected_kind, uint32_t *kind, uint32_t *task_id, uint32_t *ref);
/* The task's handles are gone (task teardown). Returns how many were dropped. */
uint32_t lagfx_state_ids_drop_task(lagfx_protocol_t *p, uint32_t task_id);
/* Releases everything (protocol free / reset). Safe on a protocol without a registry. */
void lagfx_state_ids_free(lagfx_protocol_t *p);
void lagfx_state_ids_stats(const lagfx_protocol_t *p, lagfx_sid_stats_t *out);

#endif
