/*
 * libapplegfx-vulkan - write tag (diagnostics only; docs/research/mapped-release-switch.md of the Henge repo)
 * src/common/write_tag.h
 *
 * A thread-local label that says WHICH library code path is inside a shell.write_memory call, so a host that observes the stores (Henge's write-shadow ledger) can name the writer
 * of a store that has no mapped-write-back context. Read-only for the library: no decision anywhere depends on it. Off by default: lagfx_wtag_on is 0 until the host calls
 * lagfx_arm64_write_tag_enable(1); then every tagged write site pays two thread-local copies, otherwise one load of a plain int.
 * SPDX-License-Identifier: MIT
 */
#ifndef LAGFX_COMMON_WRITE_TAG_H
#define LAGFX_COMMON_WRITE_TAG_H

#include <stdint.h>

/* values are part of the host-visible ABI (lagfx_arm64_write_tag_t.writer): append only */
enum {
    LAGFX_WR_NONE = 0,          /* no tag (an untagged site) */
    LAGFX_WR_TASK_WRITE = 1,    /* guest_download from exec_finish: a GPU-written buffer / texture of a task back into its pages (lagfx_arm64_task_write, translated at write time) */
    LAGFX_WR_SYNC_TO_GUEST = 2, /* guest_download from a synchronize command (0x35 / 0x3e: lagfx_a64_res_sync_to_guest) */
    LAGFX_WR_INFO_REPLY = 3,    /* information-segment reply into a task buffer / the x86 reply path */
    LAGFX_WR_STAMP = 4,         /* stamp cell / completion */
    LAGFX_WR_DISPLAY = 5,       /* display write-back (scanout frame, clear, shared state, vblank mailbox, legacy surface write) */
    LAGFX_WR_MAPPED_WB = 6,     /* ms_finish_down: mapped-surface write-back (also carries the library's write context) */
    LAGFX_WR_RING = 7,          /* ring read-pointer publish */
    LAGFX_WR_OTHER = 8,         /* device info replies and other control writes */
    LAGFX_WR_COUNT = 9
};
enum { LAGFX_WK_NONE = 0, LAGFX_WK_BUFFER = 1, LAGFX_WK_TEXTURE = 2, LAGFX_WK_MAPPED = 3 };   /* object kind of the tag */

typedef struct lagfx_wtag { uint32_t writer, task, ref, kind; uint64_t obj, length, off; } lagfx_wtag_t;   /* obj: 16 KiB page number (task VA >> 14) of a task object, mapping id of a mapped surface; off: byte offset of the current write inside the object (0 when unknown) */

extern int lagfx_wtag_on;
void lagfx_wtag_push(lagfx_wtag_t *old, uint32_t writer, uint32_t task, uint32_t ref, uint32_t kind, uint64_t obj, uint64_t length);
void lagfx_wtag_pop(const lagfx_wtag_t *old);
void lagfx_wtag_set_off(uint64_t off);
int lagfx_wtag_get(lagfx_wtag_t *out);   /* 1 and *out filled while a tag is set on the calling thread */

/* usage:  LAGFX_WTAG_BEGIN(tg, LAGFX_WR_STAMP, 0, 0, 0, 0, 0);  write...;  LAGFX_WTAG_END(tg);   (no return / goto out between the two) */
#define LAGFX_WTAG_BEGIN(v, w, task, ref, kind, obj, len) lagfx_wtag_t v; const int v##_on = lagfx_wtag_on; if (v##_on) lagfx_wtag_push(&v, (w), (task), (ref), (kind), (obj), (len))
#define LAGFX_WTAG_END(v) do { if (v##_on) lagfx_wtag_pop(&v); } while (0)

#endif
