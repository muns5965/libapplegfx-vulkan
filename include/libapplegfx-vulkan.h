/*
 * libapplegfx-vulkan — Linux implementation of Apple's
 * ParavirtualizedGraphics framework, Vulkan backend.
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * === Status: Phase 1.A.1 — no-op scaffolding ===================
 *
 * This header is the C API consumed by the Linux port of QEMU's
 * apple-gfx-pci.m device (which lives in the mos-qemu tree at
 * hw/display/apple-gfx-pci-linux.c). It replaces the macOS-only
 * #import <ParavirtualizedGraphics/...> header that upstream QEMU
 * uses on macOS hosts.
 *
 * Shape mirrors apple-gfx.m's known callback patterns but
 * expressed in C instead of Objective-C blocks + @protocol. Will
 * be refined as reverse-engineering proceeds; Phase 1.A.1 is
 * shaped to be API-stable with room to add fields (fields are
 * grouped semantically with versioning in mind; future callback
 * additions append).
 *
 * === Architecture ==============================================
 *
 *  Guest macOS
 *     └─ AppleParavirtGPU.kext
 *           │ MMIO + DMA
 *           ▼
 *  mos-qemu apple-gfx-pci-linux.c
 *           │ calls lagfx_* functions
 *           ▼
 *  libapplegfx-vulkan (THIS LIBRARY)
 *           │ Vulkan API
 *           ▼
 *  Mesa lavapipe — CPU Vulkan driver
 *           │ rendered VkImage
 *           ▼
 *  callback back up → QEMU DisplaySurface
 */

#ifndef LIBAPPLEGFX_VULKAN_H
#define LIBAPPLEGFX_VULKAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "applegfx/export.h"
#include "applegfx/version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque handles. Implementation details hidden from consumers. */
typedef struct lagfx_device      lagfx_device_t;
typedef struct lagfx_display     lagfx_display_t;
typedef struct lagfx_task        lagfx_task_t;

/* Return status for operations that can fail. */
typedef enum {
    LAGFX_OK = 0,
    LAGFX_ERR_INVALID_ARG   = -1,
    LAGFX_ERR_OUT_OF_MEMORY = -2,
    LAGFX_ERR_VULKAN_INIT   = -3,
    LAGFX_ERR_PROTOCOL      = -4,  /* unknown / malformed paravirt traffic */
    LAGFX_ERR_INTERNAL      = -5,
    LAGFX_ERR_NO_FRAME      = -6,  /* no rendered frame available yet */
    LAGFX_ERR_BACKEND       = -7,  /* rendering backend (Vulkan) init failed */
    LAGFX_ERR_NOT_FOUND     = -8,  /* key not found in cache/registry */
} lagfx_status_t;

/* === Memory model callbacks ===================================
 *
 * Mirrors Apple's PGDeviceDescriptor memory callbacks. The Linux
 * implementation of these lives in the QEMU device shell (uses
 * QEMU's memory_region_* / dma_memory_read APIs); libapplegfx-vulkan
 * calls BACK into the shell via these function pointers when it
 * needs to read guest memory or manage task-virtual ranges.
 *
 * The "task" concept mirrors Apple's PGTask_t: a reserved virtual
 * address range in the host (created via createTask) into which
 * guest-physical ranges get mapped (via mapMemory). Guest-addressed
 * DMA buffers are then accessible in that range.
 *
 * On Linux, implementations typically use memfd_create +
 * mmap(MAP_FIXED) to mirror Darwin's mach_vm_remap semantics. See
 * src/memory/ for the reference impl, exposed via
 * lagfx_task_create/destroy/map_host_memory/unmap below.
 * ------------------------------------------------------------- */

/* Single contiguous range of guest physical memory. */
typedef struct {
    uint64_t guest_physical_address;
    uint64_t length;
} lagfx_physical_range_t;

/* Memory-model callbacks provided BY the QEMU shell TO libapplegfx-vulkan. */
typedef struct {
    void *opaque;  /* passed back in every callback (typically AppleGFXState*) */

    /* Reserve a contiguous virtual-address range of `vm_size` bytes
     * in the QEMU process. Returns a task handle (opaque to us) and
     * writes the reserved base address to *base_address_out. */
    lagfx_task_t *(*create_task)(void *opaque, uint64_t vm_size,
                                 void **base_address_out);

    /* Release the task and its backing VA range. */
    void (*destroy_task)(void *opaque, lagfx_task_t *task);

    /* Map guest-physical ranges into the task's reserved virtual range,
     * starting at `virtual_offset` into the task. `read_only` hints the
     * expected mapping protection. Multiple ranges can be mapped in one
     * call (guest sometimes submits scatter-gather). */
    bool (*map_memory)(void *opaque, lagfx_task_t *task,
                       uint64_t virtual_offset,
                       const lagfx_physical_range_t *ranges,
                       size_t range_count, bool read_only);

    /* Replace a mapped range with fresh zero pages. */
    bool (*unmap_memory)(void *opaque, lagfx_task_t *task,
                         uint64_t virtual_offset, uint64_t length);

    /* One-shot DMA read from guest RAM into host-allocated dst buffer.
     * Used for small control-plane reads that don't justify mapping. */
    bool (*read_memory)(void *opaque, uint64_t guest_physical_address,
                        uint64_t length, void *dst);

    /* One-shot DMA write from host buffer `src` into guest RAM at GPA.
     * Used for control-plane response writebacks (e.g. CmdGetDeviceInfo's
     * single-u32 answer) that don't justify a full task/map cycle. */
    bool (*write_memory)(void *opaque, uint64_t guest_physical_address,
                         uint64_t length, const void *src);

    /* Raise an MSI-X interrupt on `vector` back to the guest. */
    void (*raise_interrupt)(void *opaque, uint32_t vector);
} lagfx_shell_callbacks_t;

/* === Direct task memory API ===================================
 *
 * These are the in-tree reference implementations of task memory.
 * Shells may use these directly (and wire them into their
 * lagfx_shell_callbacks_t) instead of rolling their own. See
 * src/memory/task.c for the memfd_create + mmap(MAP_FIXED)
 * implementation.
 *
 * Note the layering: lagfx_shell_callbacks_t is the boundary we
 * call back across; lagfx_task_* are the primitives a shell can
 * use to satisfy those callbacks. QEMU may well wrap these
 * primitives with its own per-task bookkeeping.
 * ------------------------------------------------------------- */

/* Reserve a contiguous VA range of `vm_size` bytes. On success
 * writes the reserved base to *base_out and returns an opaque task
 * handle. On failure returns NULL. The reserved range is initially
 * PROT_NONE. */
LAGFX_EXPORT lagfx_task_t *lagfx_task_create(size_t vm_size, void **base_out);

/* Destroy the task and release the reserved VA range. Safe on NULL. */
LAGFX_EXPORT void lagfx_task_destroy(lagfx_task_t *task);

/* Map host-process memory into the task's reserved range at
 * `vm_offset`. `host_addr` may be NULL (leaves mapping zeroed);
 * non-NULL contents are copied in. `read_only` requests PROT_READ
 * mapping. Returns true on success. */
LAGFX_EXPORT bool lagfx_task_map_host_memory(lagfx_task_t *task, uint64_t vm_offset,
                                 void *host_addr, uint64_t len,
                                 bool read_only);

/* Unmap a range (replaces it with fresh PROT_NONE pages). */
LAGFX_EXPORT bool lagfx_task_unmap(lagfx_task_t *task, uint64_t vm_offset,
                      uint64_t len);

/* Return the base host-virtual address of the task's reserved VA window.
 * Returns NULL if the task is NULL or has no reservation. This is the
 * pointer that map_memory aliases guest pages into; consumers can
 * compute (base + virtual_offset) to get a host pointer to any
 * mapped guest range. */
LAGFX_EXPORT void *lagfx_task_get_base_ptr(const lagfx_task_t *task);

/* === Display descriptor =======================================
 * Per-display configuration + callbacks for display-plane events
 * (mode change, cursor movement, etc.)
 * ------------------------------------------------------------- */

typedef struct {
    uint32_t width_px;
    uint32_t height_px;
    uint32_t refresh_rate_hz;
} lagfx_display_mode_t;

typedef struct {
    uint16_t x;
    uint16_t y;
} lagfx_coord_t;

typedef struct {
    void *opaque;  /* identifies the display for callback routing */

    /* Display has produced a new frame; shell should mark its
     * DisplaySurface dirty and schedule a read-out. */
    void (*frame_ready)(void *opaque);

    /* Guest requested a mode change; shell should resize its
     * DisplaySurface to (width_px, height_px). */
    void (*mode_changed)(void *opaque,
                          uint32_t width_px, uint32_t height_px);

    /* Cursor glyph changed. Bitmap is 32-bpp BGRA, (width, height)
     * pixels, hotspot in glyph coordinates. */
    void (*cursor_glyph)(void *opaque,
                          const uint8_t *bgra_pixels,
                          uint32_t width, uint32_t height,
                          lagfx_coord_t hotspot);

    /* Cursor moved; read current position via get_cursor_position(). */
    void (*cursor_moved)(void *opaque);

    /* Cursor show/hide. */
    void (*cursor_show)(void *opaque, bool show);
} lagfx_display_callbacks_t;

typedef struct {
    const char *name;               /* display name, e.g. "QEMU display" */
    uint32_t size_mm_width;          /* for DPI calc; 400 = 20" landscape */
    uint32_t size_mm_height;

    const lagfx_display_mode_t *modes;
    uint32_t mode_count;

    lagfx_display_callbacks_t callbacks;
} lagfx_display_descriptor_t;

/* === Device settings extension (versioned, explicit entry point) ===
 *
 * Everything added after the original public ABI is passed to lagfx_device_new_v2(desc, ext, errp) (declared below), NOT through the descriptor:
 * lagfx_device_descriptor_t and lagfx_shell_callbacks_t are bit-identical to the original header, and lagfx_device_new (the original entry point) reads
 * no `reserved` field at all, exactly like the original library. So a caller built against the original header can never have an uninitialised
 * field misread as new-API input, and a caller built against this header that links against a library without lagfx_device_new_v2 fails to link / dlsym
 * instead of silently getting the x86 defaults (detect with dlsym("lagfx_device_new_v2") or a weak reference; lagfx_abi_version() is the second check).
 *
 * lagfx_device_new_v2 reads a field of `ext` only when `struct_size` covers it (an older, smaller ext struct stays valid; fields it does not cover read as 0 =
 * the default). Set struct_size = sizeof(lagfx_device_ext_t) and magic = LAGFX_EXT_MAGIC (LAGFX_DEVICE_EXT_INIT does both). A struct_size smaller than
 * LAGFX_DEVICE_EXT_V1_MIN_SIZE (the first 4 fields, i.e. struct_size .. protocol_mode), a wrong magic, an unknown protocol_mode or an unknown ring_page_shift
 * makes lagfx_device_new_v2 fail with *errp_out set (the magic catches a zeroed or wrong struct, e.g. a forgotten struct_size). A struct_size LARGER than this
 * header's struct is accepted (a newer caller): the trailing bytes are ignored. ext == NULL is the same as lagfx_device_new.
 * The library copies the values it needs during the call and keeps no pointer to the struct: the caller may free or reuse it afterwards.
 */
#define LAGFX_PROTO_X86 0u
#define LAGFX_PROTO_ARM64_VMAPPLE 1u

#define LAGFX_API_VERSION 1u   /* version of this extension API (lagfx_abi_version() returns the value the library was built with) */

#define LAGFX_EXT_MAGIC 0x5845474Cu   /* 'L' 'G' 'E' 'X' as little-endian bytes */

struct lagfx_device_ext {
    uint32_t struct_size;      /* sizeof(lagfx_device_ext_t) the caller was built with; must cover at least struct_size .. protocol_mode */
    uint32_t magic;            /* must be LAGFX_EXT_MAGIC */

    /* Guest PFN -> address shift. 0 = default (12, 4 KiB pages). 14 = the guest hands over 16 KiB page numbers. Any other value makes lagfx_device_new fail. */
    uint32_t ring_page_shift;

    /* Guest protocol flavour. 0 = LAGFX_PROTO_X86 (default). 1 = LAGFX_PROTO_ARM64_VMAPPLE: the command semantics Apple Henge (pvg_lite.c / pvg_metal.m)
     * implements for an arm64 vmapple guest. Independent of ring_page_shift. Any other value makes lagfx_device_new fail. */
    uint32_t protocol_mode;

    uint32_t flags;            /* reserved, must be 0 */
    uint32_t reserved0;        /* reserved, must be 0 (pads the pointers below to 8 bytes) */

    /* Callbacks added after the original lagfx_shell_callbacks_t. They receive the SAME `opaque` as lagfx_shell_callbacks_t.opaque. */
    /* OPTIONAL, protocol_mode == LAGFX_PROTO_ARM64_VMAPPLE only. Called for the Display ops (1 set-page, 2 ack, 8 swap) found on any child
     * channel, with the raw command exactly as the guest wrote it: 12-byte header {u16 op, u16 barrier-slot count, u32 length, u32 stamp},
     * the barrier slots, then the arguments. `len` is the header's length. The shell owns the shared display page and the swapped-surface state for these
     * ops. The library still completes the stamp cell and raises the interrupt (raise_interrupt) after the callback returns, as for every command. NULL: the ops are logged and ignored. */
    void (*display_command)(void *opaque, uint32_t chan_id, const uint8_t *cmd, uint32_t len);

    /* OPTIONAL, protocol_mode == LAGFX_PROTO_ARM64_VMAPPLE with LAGFX_ARM64_EXEC=1 only. Copies the shell's surface descriptor for `mapping_id` (the id a type-11
     * "mapped texture" object names; the shell learned the descriptor from the Display set-page op, see display_command) into `out` (`cap` bytes) and stores
     * the number of bytes copied in *len_out. The descriptor must be at least 0x70 bytes: +0 u32 page list (bit 0 present, pfn << 12), +4 u32 fourcc, +0x18 u64 alloc,
     * +0x20 u64 width, +0x28 u64 height, +0x30 u64 row bytes, +0x3e u8 (>= 2: IOSurface backed), +0x60 u32 first-page byte offset (see vulkan/surface_writeback.h).
     * Returns true on success, false if the id is unknown (the texture is then unusable and counted, never fatal). Called on the exec thread; must not re-enter
     * the library. NULL: mapped textures are unsupported. */
    bool (*get_surface_desc)(void *opaque, uint32_t mapping_id, uint8_t *out, size_t cap, size_t *len_out);

    /* room for growth: new fields are appended below and read only when struct_size covers them */
    void *reserved_ext[4];     /* must be NULL */
};
typedef struct lagfx_device_ext lagfx_device_ext_t;

/* Smallest struct_size lagfx_device_new accepts: through protocol_mode (offsetof(flags)). */
#define LAGFX_DEVICE_EXT_V1_MIN_SIZE 16u
/* Initialiser: lagfx_device_ext_t e = LAGFX_DEVICE_EXT_INIT; (zeroes the rest, sets struct_size and magic) */
#define LAGFX_DEVICE_EXT_INIT { .struct_size = (uint32_t)sizeof(struct lagfx_device_ext), .magic = LAGFX_EXT_MAGIC }

/* === Device descriptor ========================================
 * Parameters for creating a paravirt GPU device.
 * ------------------------------------------------------------- */

typedef struct {
    /* Callbacks into the QEMU device shell. */
    lagfx_shell_callbacks_t shell;

    /* Optional: hint about MMIO register range size. If 0, library
     * uses its default (Apple: 16 KB total, registers at 0x1000+). */
    size_t mmio_region_size;

    /* Optional: Vulkan instance handle if shell already created one;
     * if NULL, library creates its own targeting lavapipe. Advanced
     * use only — typical callers pass NULL. */
    void /* VkInstance */ *shell_vulkan_instance;

    /* Requested lavapipe worker-thread count.
     *   0 = unset; let lavapipe pick its default (host core count).
     *   N > 0 = apply via setenv("LP_NUM_THREADS", "N", 1) before the
     *           first Vulkan call. Values above Mesa's internal cap
     *           (historically LP_MAX_THREADS = 32) are accepted and
     *           silently clamped by the ICD.
     *
     * End-to-end path: QEMU `-device apple-gfx-pci,gpu_cores=N` -> this
     * field -> LP_NUM_THREADS. Must be consumed BEFORE vkCreateInstance;
     * lagfx_device_new does this inside the library.
     *
     * LP_NUM_THREADS is process-global: if multiple lagfx devices are
     * created in one process, the first thread_count value wins for
     * the lavapipe worker pool (env var is read once at ICD init).
     * See libapplegfx-vulkan/README.md + gpu-cores spec. */
    uint32_t thread_count;

    /* Reserved for future expansion — must be NULL for now. (Unchanged from the original header. The library does not read it; new settings are passed
     * to lagfx_device_new_v2, see lagfx_device_ext_t.) */
    void *reserved[3];
} lagfx_device_descriptor_t;

/* === Device lifecycle ========================================= */

/* Create a new paravirt GPU device. Shell provides callbacks via
 * the descriptor. Returns opaque handle or NULL on failure (in which
 * case *errp_out is set to a malloc'd string if non-NULL; caller
 * must free()).
 *
 * In Phase 1.A.1 this is a no-op object: allocates state, copies in
 * descriptor fields, marks it live. Vulkan init and protocol state
 * come in 1.A.2+. */
LAGFX_EXPORT lagfx_device_t *lagfx_device_new(const lagfx_device_descriptor_t *desc,
                                  char **errp_out);

/* Same as lagfx_device_new, plus the settings of lagfx_device_ext_t (protocol_mode, ring_page_shift, display_command, get_surface_desc). ext == NULL is exactly
 * lagfx_device_new. Present only in libraries whose lagfx_abi_version() >= 1; a caller that needs the ext must refuse to run against a library without it. */
LAGFX_EXPORT lagfx_device_t *lagfx_device_new_v2(const lagfx_device_descriptor_t *desc,
                                  const lagfx_device_ext_t *ext, char **errp_out);

/* ARM64 only, env LAGFX_ARM64_EXEC=1 only (otherwise both return 0): the library completes a command's stamp cell and raises the interrupt only
 * after the GPU work recorded for it finished. Nothing wakes the library when a GPU fence signals, so the shell calls
 * lagfx_device_poll_completions() from a timer (on the thread it already calls the library from, e.g. under the BQL; it raises the interrupt
 * through the raise_interrupt callback) for as long as lagfx_device_pending_completions() is non-zero. Returns the number of stamps retired. */
LAGFX_EXPORT size_t lagfx_device_poll_completions(lagfx_device_t *device);
/* Same, with flags. LAGFX_POLL_NO_REDRIVE (1): retire finished GPU work only (write-back, stamp, interrupt) and do NOT resume held ring commands: nothing is submitted and no fence is
 * waited for, so the call is short and a shell may make it while it holds a lock it cannot afford to hold across a GPU wait. *held_out (optional) is set to 1 when a held command is
 * left behind (its redrive is owed: call lagfx_device_poll_completions() from a thread that may block); it is 0 otherwise and always 0 with flags == 0. flags == 0 is exactly
 * lagfx_device_poll_completions(). Unknown flag bits are ignored. Present only in libraries that export it (weak reference in the shell). */
#define LAGFX_POLL_NO_REDRIVE 1u
LAGFX_EXPORT size_t lagfx_device_poll_completions_ex(lagfx_device_t *device, uint32_t flags, uint32_t *held_out);
LAGFX_EXPORT size_t lagfx_device_pending_completions(lagfx_device_t *device);

/* Display cause bits for MMIO +0x1014 (bit n = display n; the guest reads it and it clears). The shell sets them when it has an event for the guest's display
 * interrupt (it also writes the shared page's pending word itself and raises the interrupt, which this does not do). Thread-safe: an atomic OR with release
 * ordering, paired with the doorbell read's exchange-and-clear. */
LAGFX_EXPORT void lagfx_device_signal_display(lagfx_device_t *device, uint32_t bits);
/* The guest's read of MMIO +0x1014 WITHOUT any shell lock: one atomic exchange-and-clear (acquire) of the display cause bits plus relaxed counters; the same result and counters as
 * lagfx_mmio_read(device, 0x1014), but it does not run the periodic statistics (which read state a drain changes), so a shell may call it while another thread is inside the library. */
#define LAGFX_HAVE_TAKE_DISPLAY_BITS 1
LAGFX_EXPORT uint32_t lagfx_device_take_display_bits(lagfx_device_t *device);
/* ---- Mapped-surface release (experiment, default OFF: nothing changes unless the environment variable LAGFX_ARM64_MAPPED_RELEASE is exactly "1" in the library's process) ----
 * lagfx_arm64_mapping_released(): the shell tells the library that the guest unmapped the IOSurface `mapping_id` (mapper ring op 2; `mapping_id` is the id the shell's get_surface_desc is asked for).
 * Thread-safe and LOCK-FREE (no library lock, no shell lock: the event is queued and applied by the library's exec thread before its next mapped write-back). The library then stops writing that surface to the guest
 * (owed write-backs discarded, a copy still in flight is dropped at its finish) until the descriptor / page list for that id reads differently (a new surface under the same id: generation + 1).
 * Returns 1 queued, 0 ignored (switch off, no ARM64 protocol: the library behaves exactly as without this call), -1 queue full / bad argument. */
#define LAGFX_HAVE_MAPPING_RELEASED 1
LAGFX_EXPORT int lagfx_arm64_mapping_released(lagfx_device_t *device, uint32_t mapping_id);
/* Diagnostics, read-only: while a mapped-surface write-back is running on the CALLING thread (i.e. from inside the shell's write_memory callback) fill *out and return 1; else 0. Thread-local, lock-free.
 * mapping / mgen: mapping id and its per-mapping generation; wgen: the mirror surface's creation generation; task / ref: the object of the exec that listed it (0 for a sync / swap copy); gen: the write-back
 * generation of the copy (see lagfx_arm64_down_gen); execs: the library's exec counter. */
typedef struct lagfx_arm64_write_ctx { uint32_t mapping, mgen, task, ref, ev; uint64_t wgen, gen, execs; } lagfx_arm64_write_ctx_t;   /* ev: diagnostic bits, 1 an object over the surface was removed (0x25), 2 task dropped, 4 rebuilt after a REDEFINE */
LAGFX_EXPORT int lagfx_arm64_write_context(lagfx_arm64_write_ctx_t *out);
/* Diagnostics, read-only, no lock (may be a moment old): the last write-back generation handed out. A copy whose context `gen` is <= the value read at a release was recorded before it. 0 = none / no ARM64 protocol. */
LAGFX_EXPORT uint64_t lagfx_arm64_down_gen(lagfx_device_t *device);
/* Diagnostics, read-only: WHICH library code path is inside the shell's write_memory callback on the CALLING thread (the write-shadow ledger names the writer of a store with it). Off until the host calls
 * lagfx_arm64_write_tag_enable(1) (default: off, the tagged sites then cost one load of an int). While a tag is set on this thread fill *out and return 1; else 0. Thread-local, lock-free. No library decision depends on it.
 *   writer: 1 task_write (a GPU-written task buffer / texture copied back, exec finish), 2 sync_to_guest (synchronize command 0x35 / 0x3e), 3 info_reply, 4 stamp, 5 display, 6 mapped_wb (surface write-back; the context of
 *   lagfx_arm64_write_context is set too), 7 ring (read pointer), 8 other (device info). kind: 1 buffer, 2 texture, 3 mapped surface / scanout. obj: 16 KiB page number of the object's first page (task address >> 14), mapping id
 *   for a mapped surface, gpa >> 14 for display / other writes. length: bytes of the object (or of the write for sites without an object). off: byte offset of the current write inside the object (task_write / sync_to_guest). */
#define LAGFX_HAVE_WRITE_TAG 1
typedef struct lagfx_arm64_write_tag { uint32_t writer, task, ref, kind; uint64_t obj, length, off; } lagfx_arm64_write_tag_t;
LAGFX_EXPORT int lagfx_arm64_write_tag(lagfx_arm64_write_tag_t *out);
LAGFX_EXPORT void lagfx_arm64_write_tag_enable(int on);
/* Diagnostics, read-only, default OFF (lagfx_arm64_write_origin_enable(1); enable before the guest creates objects, an earlier upload is not known): while write_memory runs for a task object's page
 * (writer task_write / sync_to_guest) fill *out and return 1; else 0. Thread-local. It answers whether the bytes stored are the ones the library last READ from the guest (A), and whether the guest's
 * page (B) changed since: cls 0 no upload known, 1 A=B=C, 2 A=B only the host side changed, 3 B=C the store changes nothing, 4 A=C and B differs (old uploaded bytes over newer guest bytes), 5 all differ,
 * 6 the page was unmapped at the upload. page_moved: the task address led to another physical page at the upload. gpu_wr: GPU writes recorded since the upload (a shader-writable bind counts even if nothing was
 * written). Times are CLOCK_MONOTONIC ns. The guest may write at the same time: a snapshot, no claim of consistency; cls 4 is a pattern to look at, not a proof of damage. */
#define LAGFX_HAVE_WRITE_ORIGIN 1
typedef struct lagfx_arm64_write_origin { uint32_t cls, up_n, recreated, page_moved; uint64_t obj_gen, root_pfn, va, up_gpa, wb_gpa, up_ns, now_ns, gpu_wr, up_hash, cur_hash, src_hash; } lagfx_arm64_write_origin_t;
LAGFX_EXPORT int lagfx_arm64_write_origin(lagfx_arm64_write_origin_t *out);
LAGFX_EXPORT void lagfx_arm64_write_origin_enable(int on);
/* Cheap, timer-callable: prints the periodic (10 s) GPU statistics line even while the guest is idle and makes no MMIO accesses. */
LAGFX_EXPORT void lagfx_device_diag_tick(lagfx_device_t *device);
/* Prints the cumulative g7-gpu-final statistics now (idempotent apart from the extra print; no teardown). For a host whose exit path never frees the device. */
LAGFX_EXPORT void lagfx_device_diag_final(lagfx_device_t *device);
/* 1 when the device's GPU state is latched LOST: the driver answered VK_ERROR_DEVICE_LOST, or a submitted fence never signalled within the bounded waits. The latch is sticky
 * for the life of the device (no GPU work is recorded or submitted any more; guest commands that need the GPU complete as failed), so a shell can show "GPU lost, restart"
 * instead of a frozen screen. 0 otherwise, and 0 for NULL / a device without Vulkan. One atomic load: cheap, takes no lock, callable from any thread at any time while the
 * device is alive. Present in libraries that export the symbol (added after LAGFX_API_VERSION 1; detect with dlsym or a weak reference). */
LAGFX_EXPORT int lagfx_device_gpu_lost(lagfx_device_t *device);

/* ---- Performance snapshot (read-only, versioned, sized) -------------------------------------------------------------------------------------------------------------
 * lagfx_device_perf_snapshot() copies the library's own hold ledger (the "g7-gpu-hold" counters: drain, exec_end, submit, fence wait, write-back, pipeline builds, drain sub-phases),
 * the dirty-row write-back counters (LAGFX_WB_DIRTY) and the framebuffer cache counters into a caller struct. It ADDS NO MEASUREMENT: every field is a counter or a
 * clock total the library already keeps for its log lines; nothing here reads a clock or changes what a drain does.
 *
 * Concurrency / consistency: takes NO lock (not lagfx_mu, not the exec lock, not the render-cache mutex) and never waits, so it returns at once even while another thread
 * is inside a drain that is waiting for a 2 s fence. Every field is ONE relaxed load; two fields may come from slightly different instants (e.g. drain_ns may already include
 * a drain that the matching phase_n does not count yet), each field on its own is monotonic non-decreasing (cumulative since library init / the device's creation, never reset
 * by this call; the stop row of a host is simply a last snapshot). Callable from any thread while `device` is alive (do not race it with lagfx_device_free). `device` may be
 * NULL: only the process-wide hold ledger is then filled (no write-back / framebuffer fields; their valid bits stay 0).
 *
 * Sizing / versioning: the caller sets struct_size = sizeof(lagfx_perf_snapshot_t) of the header it compiled against (the other input fields are ignored). The library zeroes
 * those bytes, fills the fields that lie entirely inside struct_size (a smaller, older struct stays valid; a larger one has its tail left 0), and on return struct_size = the
 * bytes written and version = LAGFX_PERF_SNAPSHOT_VERSION of the library. New fields are only ever APPENDED. Returns 0, or -1 for a NULL snapshot / struct_size below
 * LAGFX_PERF_SNAPSHOT_MIN_SIZE (nothing written then). Present in libraries that export the symbol (detect with a weak reference).
 *
 * Unknown is flagged, never 0-guessed: a value is meaningful only when its bit in `valid` is set. A field whose bit is 0 reads 0 and means "not available".
 *   write-back: wb_bytes_full_equiv = what whole-surface copies would have moved; wb_bytes_actual = what the staging -> guest copies really moved (always real, also in mode 2,
 *   where the copies stay full); wb_bytes_predicted = what LAGFX_WB_DIRTY=1 WOULD have moved, set only in mode 2 and ONLY a model output. saving_actual = 1 - actual/full_equiv,
 *   saving_predicted = 1 - predicted/full_equiv; the caller computes them, and must never present the predicted one as an actual saving. wb_rows_*: rows of the surfaces whose
 *   write-back was planned (full_equiv) vs the rows the dirty tracking selected (target: really copied in mode 1, a projection only in mode 2; mode 0 does not count rows).
 *   wb_count / wb_bytes_actual count surface copies into guest memory that completed; wb_ns is the time of the write-back loop (phase F_WB: surface + linear/texture
 *   downloads, i.e. includes some work wb_count does not count).
 *   fb_*: framebuffer cache of the render-pass path; fb_reuse_hits is the cache-hit count (a reuse and a hit are the same event); fb_full = creations refused (cache full). */
#define LAGFX_PERF_SNAPSHOT_VERSION 2u   /* 2: appended the write-back audit block (per cause / per resource, LAGFX_WB_AUDIT); every version-1 field is unchanged */
#define LAGFX_PERF_SNAPSHOT_MIN_SIZE 16u   /* struct_size, version, valid */

/* hold phases: index of phase_n / phase_ns / phase_bytes. The phases are NESTED (drain contains exec_end, resolve, pipe_*; exec_end contains x_*; x_finish contains f_*): do not add them up. */
enum {
    LAGFX_PERF_PH_DRAIN = 0,   /* outermost doorbell drain */
    LAGFX_PERF_PH_POLL,        /* completion poll */
    LAGFX_PERF_PH_EXEC_END,    /* submit + bounded fence wait + write-back + retirement */
    LAGFX_PERF_PH_RESOLVE,     /* pipeline object resolution (guest reads, AIR -> SPIR-V) */
    LAGFX_PERF_PH_PIPE_BUILD,  /* pipeline build that succeeded (driver compile) */
    LAGFX_PERF_PH_PIPE_FAIL,   /* pipeline build that failed */
    LAGFX_PERF_PH_X_SUBMIT,    /* inside exec_end: end command buffer + fence + queue submit  (GPU submit count / ns) */
    LAGFX_PERF_PH_X_WAIT,      /* inside exec_end: the bounded fence wait (fence wait ns) */
    LAGFX_PERF_PH_X_FINISH,    /* inside exec_end: after the fence: write-backs, hooks, retirement */
    LAGFX_PERF_PH_F_WB,        /* inside x_finish: the write-back loop (count, ns, bytes written back) */
    LAGFX_PERF_PH_F_HOOK,      /* inside x_finish: capture hook */
    LAGFX_PERF_PH_F_FREE,      /* inside x_finish: exec_free + dead_flush */
    LAGFX_PERF_PH_COUNT
};
/* drain sub-phases: EXCLUSIVE self time inside the outermost drain (they do not overlap; their sum + "other" = drain_ns, other = phase_ns[DRAIN] - sum). */
enum {
    LAGFX_PERF_SUB_DECODE = 0, LAGFX_PERF_SUB_SYNC, LAGFX_PERF_SUB_RECORD, LAGFX_PERF_SUB_DESC,
    LAGFX_PERF_SUB_FB, LAGFX_PERF_SUB_GMEM, LAGFX_PERF_SUB_LOG, LAGFX_PERF_SUB_EXEC_END,
    LAGFX_PERF_SUB_COUNT
};
/* bits of lagfx_perf_snapshot_t.valid */
#define LAGFX_PERF_V_HOLD          (1ull << 0)   /* phase_n / phase_ns / phase_bytes, pipe_create_n / pipe_fail_n */
#define LAGFX_PERF_V_SUB           (1ull << 1)   /* sub_n / sub_ns */
#define LAGFX_PERF_V_WB            (1ull << 2)   /* wb_count, wb_bytes_actual, wb_bytes_full_equiv, wb_ns (ARM64 protocol device) */
#define LAGFX_PERF_V_WB_MODE       (1ull << 3)   /* wb_dirty_mode (0 off, 1 on, 2 verify-only) */
#define LAGFX_PERF_V_WB_ROWS       (1ull << 4)   /* wb_rows_full_equiv, wb_rows_target (LAGFX_WB_DIRTY 1 or 2 only) */
#define LAGFX_PERF_V_WB_PREDICTED  (1ull << 5)   /* wb_bytes_predicted: LAGFX_WB_DIRTY=2 only; a MODEL output, not an observation. In mode 2 wb_rows_target is predicted too. */
#define LAGFX_PERF_V_FB            (1ull << 6)   /* fb_created, fb_reuse_hits, fb_full (render-pass framebuffer cache exists on this device) */
#define LAGFX_PERF_V_WB_SPLIT      (1ull << 7)   /* version 2: wb_exec_*, wb_copies_*, wb_cause_*, wb_no_swap_between, wb_tab_* (always-on counters of an ARM64 protocol device) */
#define LAGFX_PERF_V_WB_TOP        (1ull << 8)   /* version 2: wb_top[0 .. wb_top_n) = the resources with the most write-back bytes (bounded table) */
#define LAGFX_PERF_V_WB_AUDIT      (1ull << 9)   /* version 2: wb_audit_* and the identical_* / rows_* fields of wb_top: ONLY when LAGFX_WB_AUDIT=1 (content hashing; diagnosis, costs CPU). 0 = not measured, NOT zero identical copies */

/* write-back causes (primary cause of a copy: what the GPU did to the surface since its previous copy; priority resolve > compute > blit > fb_clear > fb_draw > other target > upload round trip > no writer) */
enum {
    LAGFX_PERF_WBC_FB_DRAW = 0,     /* colour attachment, load action Load, rows bounded by the draws' scissors */
    LAGFX_PERF_WBC_FB_CLEAR,        /* colour attachment, load action Clear / DontCare (whole render area) */
    LAGFX_PERF_WBC_BLIT_DST,        /* buffer -> texture / texture -> texture copy into the surface */
    LAGFX_PERF_WBC_COMPUTE,         /* storage-image view / texture listed as written by a compute dispatch */
    LAGFX_PERF_WBC_RESOLVE,         /* multisample resolve into the surface */
    LAGFX_PERF_WBC_OTHER_TARGET,    /* attachment path that cannot be bounded (resolve target, tile resume, unbounded viewport) */
    LAGFX_PERF_WBC_UPLOAD_RT,       /* the guest uploaded the surface (flag 1 pull) and it went back with no GPU writer in between: a round trip of the uploaded bytes */
    LAGFX_PERF_WBC_NO_WRITER,       /* flagged / synchronized with no tracked GPU writer at all */
    LAGFX_PERF_WBC_BUFFER,          /* not a mapped display surface: a buffer / linear / task texture downloaded into guest pages (compute buffer, texture round trip) */
    LAGFX_PERF_WB_CAUSES
};
#define LAGFX_PERF_WB_TOP 8u
typedef struct lagfx_perf_wb_res {
    uint64_t id;                 /* mapping id (kind 0) / object ref (kinds 1, 2) */
    uint64_t gen;                /* creation generation of the resource (a re-created / re-mapped resource with the same id has another gen: reuse is distinguishable) */
    uint32_t kind, task, w, h, bpp, primary_cause;   /* kind 0 = mapped display surface (an image used as colour attachment), 1 = buffer / linear download (w = bytes), 2 = task texture download (w = bytes); primary_cause = the cause with the most bytes */
    uint64_t copies, bytes, full_bytes, no_swap_between;
    uint64_t dirty_rows;         /* sum over copies of the rows the dirty tracking knew to be written (full surface height when it could not tell); the tracking is maintained in every mode, it only SELECTS the copy with LAGFX_WB_DIRTY=1 */
    uint64_t full_fallbacks;     /* copies where the tracking could not bound the written rows (baseline / remap / failed write-back / undo / unbounded writer / nothing tracked): a whole-surface copy was the only safe choice */
    uint32_t last_y0, last_y1;   /* dirty row range of the last copy */
    uint64_t hash_ns, hashed_bytes;   /* audit only: time spent hashing this resource / bytes hashed */
    uint32_t list_pages, list_runs, list_max_run, list_valid;   /* audit only, mapped surfaces: the guest page list as last read: 16 KiB pages, runs of consecutive guest-physical pages, longest run (pages). list_valid 0 = not read. Answers whether a surface is contiguous in guest-physical space (zero-copy feasibility); says nothing about host VA */
    uint64_t cause_copies[LAGFX_PERF_WB_CAUSES], cause_bytes[LAGFX_PERF_WB_CAUSES];
    uint64_t hashed_copies, identical_copies, identical_bytes, rows_total, rows_changed;   /* audit only (LAGFX_PERF_V_WB_AUDIT): identical = copies whose whole content equals the previous copy of this resource */
} lagfx_perf_wb_res_t;

typedef struct lagfx_perf_snapshot {
    uint32_t struct_size;      /* in: caller's sizeof; out: bytes written */
    uint32_t version;          /* out: LAGFX_PERF_SNAPSHOT_VERSION of the library */
    uint64_t valid;            /* out: LAGFX_PERF_V_* */
    uint64_t phase_n[LAGFX_PERF_PH_COUNT];       /* calls (drain count, GPU submit count = phase_n[X_SUBMIT], ...) */
    uint64_t phase_ns[LAGFX_PERF_PH_COUNT];      /* cumulative ns (drain_ns, submit ns, fence wait ns = phase_ns[X_WAIT], ...) */
    uint64_t phase_bytes[LAGFX_PERF_PH_COUNT];   /* payload bytes the phase moved (exec_end / x_finish / f_wb: written back) */
    uint64_t sub_n[LAGFX_PERF_SUB_COUNT];        /* entries of each drain sub-phase */
    uint64_t sub_ns[LAGFX_PERF_SUB_COUNT];       /* exclusive ns of each drain sub-phase */
    uint64_t pipe_create_n, pipe_fail_n;         /* pipeline builds that succeeded / failed */
    uint64_t wb_count, wb_bytes_actual, wb_bytes_full_equiv, wb_ns;
    uint64_t wb_dirty_mode;                      /* 0, 1 or 2 */
    uint64_t wb_rows_full_equiv, wb_rows_target;
    uint64_t wb_bytes_predicted;                 /* PREDICTED (mode 2 only) */
    uint64_t fb_created, fb_reuse_hits, fb_full;
    /* ---- version 2 (appended) ---- */
    uint64_t wb_exec_n;                          /* execs begun (cumulative); execs per second = the caller's delta over its own clock */
    uint64_t wb_exec_copy_n;                     /* execs that made at least one copy */
    uint64_t wb_copies_in_exec, wb_copies_outside_exec;   /* copies made by an exec's own finish / by a synchronize or display-swap pay-out */
    uint64_t wb_copy_max_per_exec;
    uint64_t wb_copies_per_exec_hist[8];         /* execs with 0, 1, ... 6, 7 or more copies (the exec in progress is not counted yet) */
    uint64_t wb_cause_copies[LAGFX_PERF_WB_CAUSES], wb_cause_bytes[LAGFX_PERF_WB_CAUSES];   /* by primary cause (LAGFX_PERF_WBC_*) */
    uint64_t wb_no_swap_between;                 /* copies with no display swap since the previous copy of the same resource (the guest's read of the pages is NOT observable; this is the proxy) */
    uint64_t wb_tab_evictions, wb_tab_used;      /* the bounded table (32 entries) */
    uint64_t wb_audit_hashed, wb_audit_identical, wb_audit_identical_bytes, wb_audit_rows_total, wb_audit_rows_changed;   /* LAGFX_PERF_V_WB_AUDIT only */
    uint64_t wb_full_fallbacks;                  /* copies whose written rows the tracking could not bound (always counted) */
    uint64_t wb_audit_hash_ns, wb_audit_hashed_bytes;   /* LAGFX_PERF_V_WB_AUDIT only: CPU time and bytes of the content hashing (throughput = bytes / ns) */
    uint64_t wb_audit_book_ns;                   /* LAGFX_PERF_V_WB_AUDIT only: the audit's own table bookkeeping time (everything in the audit call except hashing), so the audit cost can be separated from wb_ns (the real copy loop; wb_ns includes the audit's total when LAGFX_WB_AUDIT=1) */
    uint64_t wb_top_n;
    lagfx_perf_wb_res_t wb_top[LAGFX_PERF_WB_TOP];
} lagfx_perf_snapshot_t;
LAGFX_EXPORT int lagfx_device_perf_snapshot(lagfx_device_t *device, lagfx_perf_snapshot_t *out);
/* Write-back audit summary as one JSON object (bounded: top 8 resources), for a runner that wants a file next to its perf files (write tmp + rename). Same data and rules as the
 * snapshot's version-2 block, kept OUT of the fixed perf CSV on purpose. Returns the bytes written (excluding the NUL), 0 when the device has no ARM64 protocol / cap too small. Lock-free like the snapshot. */
LAGFX_EXPORT size_t lagfx_device_wb_audit_json(lagfx_device_t *device, char *buf, size_t cap);

/* Display gamma for a shell that scans the guest surface out itself (the ARM64 vmapple path: the library only writes the finished surface back into guest pages and
 * counts the swap; it never presents). Applies the op 0x08 gamma table the library has ACCEPTED (checksum-validated, see docs/g7-gamma-select.md) to `npixels` 4-byte
 * B,G,R,A pixels, alpha untouched, in place. Does nothing unless the environment variable LAGFX_GAMMA_APPLY is exactly "1" in the process that loaded the library.
 * Returns 1 if the pixels were changed, 0 if there was nothing to do (switch off, no accepted table, exact or near identity), -1 on a table that could not be built or on
 * NULL arguments. Not device-verified: no non-identity table has ever been captured, plane order R,G,B and the colour space are ASSUMED (see gamma_apply.h). */
LAGFX_EXPORT int lagfx_display_gamma_apply_bgra8(uint8_t *pixels, size_t npixels);

/* Destroy the device and all associated displays. Safe on NULL. */
LAGFX_EXPORT void lagfx_device_free(lagfx_device_t *device);

/* Reset device state — clear in-flight command buffers, reset
 * internal state, preserving the configured callbacks. */
LAGFX_EXPORT void lagfx_device_reset(lagfx_device_t *device);

/* === MMIO dispatch ============================================
 * The QEMU shell calls these on every guest MMIO access to the
 * device's BAR. Offsets are byte offsets within the BAR; Apple's
 * layout has MSI-X vectors at 0x0-0xfff and registers at 0x1000+.
 * The library interprets reads/writes according to its internal
 * protocol state machine (per Phase 0 spec).
 *
 * In Phase 1.A.1 read returns 0 and write is ack'd; both log via
 * LAGFX_LOG to stderr. Real dispatch lives in src/protocol/ when
 * Phase 1.A.2 wires it.
 * ------------------------------------------------------------- */

/* 4-byte read (Apple's protocol is 4-byte aligned per their docs). */
LAGFX_EXPORT uint32_t lagfx_mmio_read(lagfx_device_t *device, uint64_t offset);

/* Diagnostics only, no side effects (unlike a 0x100c read, which runs the root ring): the root ring's write and read pointers as the library holds them. */
LAGFX_EXPORT void lagfx_diag_root_ptrs(lagfx_device_t *device, uint32_t *write_ptr, uint32_t *read_ptr);

/* 4-byte write. */
LAGFX_EXPORT void lagfx_mmio_write(lagfx_device_t *device, uint64_t offset,
                       uint32_t value);

/* === Display ================================================== */

/* Attach a display to a device. Returns handle or NULL (with
 * *errp_out set to a malloc'd string if non-NULL). */
LAGFX_EXPORT lagfx_display_t *lagfx_display_new(lagfx_device_t *device,
                                    const lagfx_display_descriptor_t *desc,
                                    uint32_t port, uint32_t serial_num,
                                    char **errp_out);

/* Detach + free. Safe on NULL. */
LAGFX_EXPORT void lagfx_display_free(lagfx_display_t *display);

/* Shell queries current cursor position. */
LAGFX_EXPORT lagfx_coord_t lagfx_display_cursor_position(lagfx_display_t *display);

/* Read the current display surface into a caller-provided buffer.
 * Returns pixels in BGRA8 (matches QEMU's DisplaySurface format by
 * default) and writes the stride into *stride_out.
 *
 * Typical usage: shell's graphic-update callback calls this to get
 * the latest rendered frame into its DisplaySurface.
 *
 * Returns LAGFX_ERR_NO_FRAME if no new frame is available yet
 * (normal during Phase 1.A.1 because no rendering is wired).
 * new_frame_out, stride_out may be NULL. */
LAGFX_EXPORT lagfx_status_t lagfx_display_read_frame(lagfx_display_t *display,
                                         void *dst,
                                         size_t dst_size_bytes,
                                         size_t *stride_out,
                                         bool *new_frame_out);

/* ARM64 vmapple swap path: write the display's current rendered frame (BGRA8) into the guest surface described by `desc` (the surface descriptor
 * the shell keeps for the swapped mapping id: page list at +0, fourcc at +4, alloc +0x18, width +0x20, height +0x28, row bytes +0x30, first-page
 * offset +0x60; 16 KiB guest pages; at least 0x64 bytes, see Henge pvg_lite.c decode_surface). The shell calls this from its display_command
 * handler for Display op 8 (swap) after it resolved the mapping, and it uses the device's shell.read_memory / write_memory. Only 'BGRA' surfaces;
 * the top-left min(w,h) overlap is written without scaling. Returns LAGFX_ERR_NO_FRAME when no frame was rendered yet; nothing is written on
 * any error. Not wired into the library's own display_command forwarding (the shell owns the descriptor table). */
LAGFX_EXPORT lagfx_status_t lagfx_display_write_guest_surface(lagfx_display_t *display, const uint8_t *desc, size_t desc_len);

/* Advance the display shared-state vblank counter and DMA-write it
 * to the guest. The shell should call this at ~60 Hz from a timer.
 * Returns false if the shared state hasn't been installed yet. */
LAGFX_EXPORT bool lagfx_timer_tick_vblank(
    lagfx_device_t *dev,
    void *shell_opaque,
    bool (*write_memory)(void *, uint64_t, uint64_t, const void *),
    bool (*read_memory)(void *, uint64_t, uint64_t, void *));

/* === Shader catalog (Phase 3.C scaffold) ======================
 *
 * Enumerates the stock shaders libapplegfx-vulkan ships pre-built
 * for the paravirt compositor fast path. Each kind maps to a
 * vertex + fragment SPIR-V blob embedded in the library at build
 * time from src/shaders/msl/<name>.metal (Apple-side source of
 * truth) and src/shaders/glsl/<name>.{vert,frag} (the GLSL twin
 * compiled to SPIR-V).
 *
 * The catalog is keyed on this enum at Phase 3.C scaffold time;
 * Phase 3.C.2 flips the primary key to SHA-256-truncated-64 of
 * the raw AIR bytes submitted by the guest (see
 * paravirt-re/shader-catalog-plan.md §5). The enum then becomes
 * a secondary/debug index.
 *
 * Enum values are 32-bit so they can be exchanged across
 * in-process boundaries (tests, future FFI). Values are
 * append-only — never reorder or delete. */
typedef enum {
    LAGFX_SHADER_BLIT           = 1,  /* texture-sample blit  */
    LAGFX_SHADER_CLEAR          = 2,  /* fullscreen colour fill */
    LAGFX_SHADER_COMPOSITE_OVER = 3,  /* Porter-Duff OVER    */
    LAGFX_SHADER_CURSOR         = 4,  /* cursor glyph quad   */
    LAGFX_SHADER_COLOR_FILL     = 5,  /* solid-colour region */
} lagfx_shader_kind_t;

/* Pre-register the 5-shader catalog into the device's internal
 * table. Called from lagfx_device_new; exposed for tests that
 * want to simulate a fresh device without going through the full
 * lifecycle. */
LAGFX_EXPORT lagfx_status_t lagfx_device_register_shader_catalog(lagfx_device_t *device);

/* === Capability / introspection =============================== */

LAGFX_EXPORT int lagfx_version_major(void);
LAGFX_EXPORT int lagfx_version_minor(void);
LAGFX_EXPORT int lagfx_version_patch(void);
LAGFX_EXPORT const char *lagfx_build_info(void);  /* short build/ident string */
/* Version of the lagfx_device_ext_t / lagfx_device_new_v2 API this library implements (LAGFX_API_VERSION at build time). A caller can compare it with the header it compiled against. */
LAGFX_EXPORT unsigned lagfx_abi_version(void);

/* === Pipeline failure repro ===================================
 *
 * A failed vkCreateGraphicsPipelines can leave a bundle directory pipefail_<hash>/ (option LAGFX_PIPEFAIL_BUNDLE_DIR=<dir>, or LAGFX_ARM64_DUMP=1 + LAGFX_ARM64_DUMP_DIR;
 * default off; layout in src/vulkan/pipeline_bundle.h). lagfx_pipeline_repro_run() rebuilds exactly that pipeline from the bundle on a Vulkan device it creates itself
 * (the library's own device init, so the same enabled features / extensions as in production on the same hardware), repeats the as-is build 3 times, and describes the
 * result, the driver and any difference between the recorded and the current device / environment in a text report.
 *
 * Callable from an Android app: it keeps no process-global state of its own (the library's one-time device-init log lines apart), prints nothing to stdout and returns the
 * report in a malloc'd buffer (lagfx_pipeline_repro_free_report). It uses its own VkInstance / VkDevice and releases everything before returning. It does not touch an
 * existing lagfx_device_t.
 */
#define LAGFX_PIPELINE_REPRO_MATRIX 0x1u   /* also run the variant matrix: DIAGNOSTIC rebuilds of a COPY of the state / SPIR-V (some change its meaning, each is labelled). Default off. */

#define LAGFX_PIPELINE_REPRO_M13    0x2u   /* run the -13 matrix (rows M0..M10, src/vulkan/pipeline_matrix.h) on the bundle's pair: one log line per row, "pipeline-matrix: row=<id> result=BUILT|FAIL|n/a ...". Default off. */

#define LAGFX_PIPELINE_REPRO_REDUCE  0x4u   /* run the fragment-module reduction ladder (src/vulkan/pipeline_reduce.h): one `pipeline-reduce: row=<id> result=BUILT|FAIL|CRASH|TIMEOUT|INVALID|n/a ...` line per row. Default off. */
#define LAGFX_PIPELINE_REPRO_DRAW    0x10u  /* after the as-is rebuild: a SYNTHETIC draw of the pipeline (64x64 target, covering triangle, dummy descriptors): submit, bounded fence wait, readback (src/vulkan/repro_draw.h). Reports DRAW: COMPLETED / FENCE NOT SIGNALLED / DEVICE_LOST / SKIPPED separately from the build result; also on with env LAGFX_REPRO_DRAW=1. */
#define LAGFX_PIPELINE_REPRO_VSX     0x40u  /* run the VX rows (src/vulkan/pipeline_vsx.h): controlled-variable rewrites of the vertex module's input interface (count / position / Location numbers / type / state-vs-declaration), one `pipeline-vsx: row=<id> ...` line per row. Env: LAGFX_PIPELINE_VSX_FS=real|stub, _DUMP=<dir>, _ONLY=<ids>, _REPEAT=<n>. Default off. */
#define LAGFX_PIPELINE_REPRO_ISOLATE 0x8u   /* with REDUCE: every row runs in a forked child that opens its OWN Vulkan instance (the parent never creates one: Vulkan after fork is not safe), 20 s timeout, so a compiler crash costs one row. */

#define LAGFX_PIPELINE_REPRO_LIST_CAPTURE 0x20u  /* LIST MODE (handled before any Vulkan object exists; every other flag is ignored): read the bundle and the Render Replay capture (opts.capture_dir / env LAGFX_REPRO_CAPTURE_DIR / the bundle's parent dir) and report, as report lines, `CAPLIST:` (summary: shader names, pipe_ref, counts, framebuffer fetch, auto=<draw>), one `CAPDRAW n= pass= pipe_ref= target=WxH count= instances= match=SPIRV fetch= ref= vs_fn= fs_fn=` per executed draw whose SPIR-V equals the bundle's (max 64, then `CAPDRAW (+N more)`) and `CAPAUTO:` (the draw a run without a draw number would use). result.reproduced stays 0. */

typedef struct {
    uint32_t struct_size;   /* sizeof(lagfx_pipeline_repro_opts_t); 0 = defaults. Older (smaller) sizes stay valid: the fields below are read only when struct_size covers them */
    uint32_t flags;         /* LAGFX_PIPELINE_REPRO_* */
    const char *reduce_only;   /* REDUCE: comma list of row ids to run (resume / re-run one row) ; NULL = env LAGFX_PIPELINE_REDUCE_ONLY or all */
    const char *reduce_from;   /* REDUCE: start at this row id (resume) ; NULL = env LAGFX_PIPELINE_REDUCE_FROM */
    uint32_t reduce_timeout_ms;   /* isolated rows; 0 = 20000 */
    uint32_t reduce_list_only;    /* 1 = print the static row ids and exit */
    uint32_t draw_timeout_ms;     /* DRAW: bounded fence wait; 0 = 10000 */
    const char *capture_dir;      /* DRAW: a Render Replay capture directory (LAGFX_ARM64_DUMP_DATA=1) whose draw supplies REAL inputs (src/vulkan/repro_replay.h); NULL = env LAGFX_REPRO_CAPTURE_DIR, else the bundle's parent directory when it holds a capture */
    uint32_t capture_draw_set;    /* 1 = use capture_draw (the cap_draw n=) instead of the automatic choice (env LAGFX_REPRO_CAPTURE_DRAW=<n>) */
    uint32_t capture_draw;
} lagfx_pipeline_repro_opts_t;

typedef struct {
    int32_t  vk_result;          /* VkResult of the as-is rebuild (the last of 3; valid when the call returned LAGFX_OK) */
    int32_t  recorded_result;    /* VkResult recorded in the bundle */
    uint32_t as_is_consistent;   /* 1 = the 3 as-is rebuilds gave the same VkResult */
    uint32_t reproduced;         /* 1 = consistent AND equal to the recorded result */
    uint32_t variants_ok, variants_failed, variants_na;   /* matrix only: variants that built / failed / did not apply */
} lagfx_pipeline_repro_result_t;

/* Returns LAGFX_OK when the repro ran (the outcome is in *result and the report), LAGFX_ERR_INVALID_ARG, LAGFX_ERR_NOT_FOUND (bundle unreadable, or a build without
 * Vulkan) or LAGFX_ERR_VULKAN_INIT. `result` and `report` may be NULL; a returned report must be released with lagfx_pipeline_repro_free_report(). */
LAGFX_EXPORT lagfx_status_t lagfx_pipeline_repro_run(const char *bundle_dir, const lagfx_pipeline_repro_opts_t *opts, lagfx_pipeline_repro_result_t *result, char **report);
LAGFX_EXPORT void lagfx_pipeline_repro_free_report(char *report);

/* === A2Xghfc variant COMPILE probe ================================
 *
 * Diagnostic, isolated, compile-only: builds the original A2Xghfc fragment module and its prepared variants (tests/fixtures/a2xghfc-variants) as graphics pipelines through
 * lagfx_pipeline_build() on a Vulkan device the call creates itself, one pipeline per module folder of `variants_dir` (each: state, vs.spv, fs.spv) and per PSO condition: when the folder
 * has COND_* bundle folders (real failure bundles: state + vs.spv + fs.spv) every module is built once under each condition, using THAT bundle's own `state`; without them the module's own `state` is the condition, and records VkResult, vkCreateGraphicsPipelines wall time, peak-RSS growth, pipeline-cache use and the driver identity per row. A last row, the
 * negative control (a copy of the first module cut before its OpEntryPoint), must FAIL. It draws nothing and compares nothing: BUILT means "the driver compiled it", never "same output".
 * Nothing it creates outlives the call; it never touches a lagfx_device_t and never applies a variant to real rendering. The same function runs once at the first device init
 * when the environment has LAGFX_A2X_VARIANT_PROBE=1 (or "only": the process then ends right after the probe) and LAGFX_A2X_VARIANT_PROBE_DIR=<variants_dir>; unset = nothing happens.
 * The report lines ("a2x-probe: ...", "a2x-probe-row:" tab-separated) are also written to the library log at warn level.
 */
#define LAGFX_A2X_PROBE_ROWS 96u
#define LAGFX_A2X_PROBE_NO_CONTROL 0x1u   /* skip the negative control (the report then says it was skipped) */
#define LAGFX_A2X_PROBE_ISOLATE    0x2u   /* every row in a forked child with its OWN Vulkan instance and a wall-clock timeout (the caller's process never calls the driver). Ignored in a LAGFX_NO_PROCESS build (the Henge runner): rows then run in-process, protected by the journal + watchdog + crash handler (a hang / crash ends the process, the journal records the row, a rerun resumes after it). */

/* Optional SPIR-V validator, called per row BEFORE the driver call on <variant folder>/fs.spv; recorded separately from pipeline creation. Returns 0 = not available / not run, 1 = valid, 2 = invalid (msg: one short line). */
typedef int (*lagfx_a2x_validate_fn)(const char *spv_path, char *msg, size_t msg_cap, void *user);

typedef struct {
    uint32_t struct_size;   /* sizeof(lagfx_a2x_probe_opts_t); smaller / 0 = defaults */
    uint32_t flags;         /* LAGFX_A2X_PROBE_* */
    const char *prefix;     /* only module folders whose name starts with this; NULL = all. Folders named COND_* are PSO conditions, never modules */
    uint32_t timeout_ms;    /* per row (isolated child, or the in-process watchdog); 0 = 120000 */
    const char *journal;    /* append-only progress file: START <row> is written and fsync'd BEFORE the driver call, END <row> <result> after; rows with an END are not repeated on a rerun, a START without END is reported INTERRUPTED and not repeated. NULL = no journal */
    const char *journal_key;   /* identity of the run the journal belongs to (e.g. "turnip-a8xx"); a journal with another key is discarded */
    lagfx_a2x_validate_fn validate; void *validate_user;
} lagfx_a2x_probe_opts_t;

typedef struct {
    char     id[96];                 /* "<module folder>@<PSO condition>" (condition = RT<fmt>_<fmt>... from the state's colour formats); "NEGCTRL_truncated_no_entrypoint" for the control */
    char     module[64], condition[32];
    uint32_t is_control, skipped, resumed;   /* skipped = same module and same state as an earlier row (not built again); resumed = taken from the journal of an earlier run */
    int32_t  stage;                  /* 0 built | 1 layout / shader module creation failed | 2 vkCreateGraphicsPipelines failed | 3 failed before the driver call (NOT a driver result) | 4 bundle unreadable | 5 TIMEOUT | 6 CRASH (signal) | 7 INTERRUPTED (an earlier process died inside this row) | 8 isolated child exited with an error */
    int32_t  signal_no, child_exit;
    int32_t  val_status;             /* SPIR-V validation of this module, independent of the pipeline: 0 not run / no validator, 1 valid, 2 invalid */
    int32_t  module_result;          /* VkResult of vkCreateShaderModule (INT32_MIN = not reached) */
    int32_t  vk_result;              /* VkResult of vkCreateGraphicsPipelines (INT32_MIN = not reached) */
    int64_t  vk_us, total_us;        /* wall time of vkCreateGraphicsPipelines alone (-1 = not reached) / of the whole lagfx_pipeline_build call */
    int64_t  rss_before_kb, rss_after_kb, rss_peak_delta_kb;   /* resident set of the building process; peak sampled about every millisecond; -1 = unavailable */
    uint32_t cache_used;             /* a VkPipelineCache was passed to vkCreateGraphicsPipelines (only with LAGFX_PIPELINE_CACHE) */
    uint64_t fs_hash;                /* lagfx_pipeline_spv_hash of the fragment module (FNV-1a 64) */
    uint32_t fs_bytes, caps_needed, caps_missing;
    int32_t  color_formats[4]; uint32_t n_color, raster_order, samples;   /* the PSO condition the row was built with (from the state) */
} lagfx_a2x_probe_row_t;

typedef struct {
    uint32_t n_rows, n_built, n_failed, n_skipped;   /* the control is counted in n_rows only; n_failed includes timeouts, crashes and interrupted rows */
    uint32_t n_timeout, n_crash, n_interrupted, n_resumed, n_val_invalid;
    uint32_t control_ran, control_failed;            /* control_failed = 1 is the EXPECTED outcome */
    char     device_name[256], driver_name[256], driver_info[256];
    uint32_t vendor_id, device_id, driver_version, api_version;
    int32_t  driver_id;              /* VkDriverId */
    lagfx_a2x_probe_row_t rows[LAGFX_A2X_PROBE_ROWS];
} lagfx_a2x_probe_result_t;

/* LAGFX_OK = the probe ran (outcomes are in *result and the report); LAGFX_ERR_NOT_FOUND (folder unreadable / empty, or a build without Vulkan), LAGFX_ERR_VULKAN_INIT (no row could be built because no device could be created), LAGFX_ERR_INVALID_ARG.
 * `opts`, `result` and `report` may be NULL; a returned report is released with lagfx_a2x_variant_probe_free_report(). */
LAGFX_EXPORT lagfx_status_t lagfx_a2x_variant_probe(const char *variants_dir, const lagfx_a2x_probe_opts_t *opts, lagfx_a2x_probe_result_t *result, char **report);
LAGFX_EXPORT void lagfx_a2x_variant_probe_free_report(char *report);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* LIBAPPLEGFX_VULKAN_H */
