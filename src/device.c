/*
 * libapplegfx-vulkan — device lifecycle (Phase 1.A.1 no-op object)
 * src/device.c
 *
 * Copyright © 2026 Matthew Jackson
 * SPDX-License-Identifier: MIT
 *
 * Implements lagfx_device_new / _free / _reset as heap-allocated
 * no-op state. No Vulkan, no protocol decoding; those are wired in
 * Phase 1.A.2 and Phase 1.B. This is the minimum needed for the
 * mos-qemu apple-gfx-pci-linux device to link and call into
 * libapplegfx without crashing.
 */

#include <stddef.h>
#include "common/write_tag.h"
#include <stdatomic.h>
#include "device.h"
#include "libapplegfx-vulkan.h"
#include "doorbell.h"
#include "display.h"
#include "protocol/state.h"  /* lagfx_protocol_t typedef */
#include "protocol/diag.h"
#include "protocol/arm64_completion.h"
#include "protocol/arm64_hold.h"
#include "protocol/arm64_capture.h"
#include "protocol/arm64_resources.h"
#include "dispatchers/channel_compute_dispatcher.h"
#include "vulkan/instance.h"
#include "vulkan/command.h"    /* lagfx_vk_device_lost */
#include "vulkan/render_pass.h" /* lagfx_vk_render_cache_counts_nolock (perf snapshot) */
#include "vulkan/iosurface.h"   /* white_fb teardown */
#include "shaders/catalog.h"
#include "common/log.h"
#include "common/crash_handler.h"

/* Forward decl for protocol lifecycle functions (defined in lifecycle.c) */
lagfx_protocol_t *lagfx_protocol_new(struct lagfx_device *dev);
void lagfx_protocol_free(lagfx_protocol_t *p);

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>

#ifdef LAGFX_HAVE_VULKAN
/* Load SPV from path, vkCreateShaderModule, return module.
 * Returns VK_NULL_HANDLE on any failure (logs via LAGFX_WARN). */
static VkShaderModule load_spv_module(VkDevice device, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        LAGFX_WARN("load_spv_module: cannot open '%s'", path);
        return VK_NULL_HANDLE;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || (sz % 4) != 0) {
        LAGFX_WARN("load_spv_module: '%s' bad size %ld", path, sz);
        fclose(f);
        return VK_NULL_HANDLE;
    }
    uint32_t *code = malloc((size_t)sz);
    if (!code) { fclose(f); return VK_NULL_HANDLE; }
    if (fread(code, 1, (size_t)sz, f) != (size_t)sz) {
        free(code); fclose(f);
        LAGFX_WARN("load_spv_module: '%s' short read", path);
        return VK_NULL_HANDLE;
    }
    fclose(f);

    VkShaderModuleCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = (size_t)sz,
        .pCode = code,
    };
    VkShaderModule mod = VK_NULL_HANDLE;
    VkResult r = vkCreateShaderModule(device, &ci, NULL, &mod);
    free(code);
    if (r != VK_SUCCESS) {
        LAGFX_WARN("load_spv_module: vkCreateShaderModule '%s' rc=%d", path, (int)r);
        return VK_NULL_HANDLE;
    }
    return mod;
}
#endif

/* MSIX range (4 KB) — shell owns it; we never see writes below this. */
#define LAGFX_MSIX_RANGE_END 0x1000u

/* === MMIO shims =================================================
 *
 * Thin pass-throughs to the unified doorbell entry point. ALL inbound
 * register/doorbell traffic flows through doorbell_handle_write /
 * doorbell_handle_read so we have one place to dispatch, log, and
 * surface unhandled offsets. If you need to add a new register, do it
 * in doorbell.c — do NOT special-case it here.
 */

uint32_t lagfx_mmio_read(lagfx_device_t *device, uint64_t offset) {
    if (!lagfx_device_is_valid(device)) return 0;
    if (offset < LAGFX_MSIX_RANGE_END) return 0;  /* MSI-X — shell owns */
    lagfx_diag_mmio_at((lagfx_protocol_t *)device->protocol_state, (uint32_t)offset, false);
    const uint64_t api_t0 = lagfx_api_enter();   /* hold ledger: whole call as the shell sees it (its device lock is held around it) */
    uint32_t api_v = doorbell_handle_read(device->protocol_state, offset);
    lagfx_api_leave(LAGFX_API_MMIO_R, api_t0);
    return api_v;
}

void lagfx_diag_root_ptrs(lagfx_device_t *device, uint32_t *write_ptr, uint32_t *read_ptr) {
    lagfx_protocol_t *p = lagfx_device_is_valid(device) ? (lagfx_protocol_t *)device->protocol_state : NULL;
    if (write_ptr) *write_ptr = p ? p->write_ptr : 0;
    if (read_ptr) *read_ptr = p ? p->read_ptr : 0;
}

void lagfx_mmio_write(lagfx_device_t *device, uint64_t offset, uint32_t value) {
    if (!lagfx_device_is_valid(device)) return;
    if (offset < LAGFX_MSIX_RANGE_END) return;  /* MSI-X — shell owns */
    lagfx_diag_mmio_at((lagfx_protocol_t *)device->protocol_state, (uint32_t)offset, true);
    const uint64_t api_t0 = lagfx_api_enter();
    doorbell_handle_write(device->protocol_state, offset, value);
    lagfx_api_leave(LAGFX_API_MMIO_W, api_t0);
}

/* Opcode trace array (Task O2) — up to 8 entries, populated from LAGFX_TRACE_OPCODE.
 * Unset = empty array = no opcode-specific tracing (default behavior). */
int g_trace_opcodes[8];
int g_trace_opcodes_count = 0;

static void lagfx_init_opcode_trace(void) {
    static bool initialized = false;
    if (initialized) return;
    initialized = true;
    
    const char *env = getenv("LAGFX_TRACE_OPCODE");
    if (!env || env[0] == '\0') {
        return;  /* Unset: default to no opcode tracing */
    }
    
    g_trace_opcodes_count = 0;
    const char *p = env;
    
    while (*p && g_trace_opcodes_count < 8) {
        char *endptr = NULL;
        long val = strtol(p, &endptr, 16);
        
        if (endptr == p || val < 0 || val > 0xFFFF) {
            /* Invalid entry: skip */
            if (*p == ',') p++;
            else break;
            continue;
        }
        
        g_trace_opcodes[g_trace_opcodes_count++] = (int)val;
        p = endptr;
        
        if (*p == ',') {
            p++;
            while (*p == ' ') p++;  /* skip whitespace after comma */
        } else if (*p != '\0') {
            break;
        }
    }
    
    if (g_trace_opcodes_count > 0) {
        LAGFX_LOG("opcode trace enabled: %d opcodes (%s)",
                  g_trace_opcodes_count, env);
    }
}

/* Global log file handle — opened lazily on first write */
static FILE *lagfx_log_file = NULL;

/* Default log-file path. Override by setting LAGFX_LOG_FILE in the
 * environment; mirrors the LAGFX_LOG_LEVEL pattern from common/log.h.
 * Used by the test harness to redirect lagfx output to a per-test
 * file, and by ops who want to capture into a long-lived /var/log
 * location instead of /tmp. */
#define LAGFX_LOG_FILE_DEFAULT "/tmp/lagfx.log"

/* Internal logging function — single source of truth for all lagfx logging.
 * Opens the configured log file once, flushes after every write to ensure
 * real-time visibility in Docker logs. Falls back to stderr if file open
 * fails. */
static uint64_t lagfx_log_bytes = 0, lagfx_log_errs = 0;   /* updated from every thread that logs (async build worker, drain, main): relaxed atomics */

uint64_t lagfx_log_bytes_written(void) { return __atomic_load_n(&lagfx_log_bytes, __ATOMIC_RELAXED); }
uint64_t lagfx_log_write_errors(void) { return __atomic_load_n(&lagfx_log_errs, __ATOMIC_RELAXED); }

static void lagfx_log_internal_(const char *prefix, const char *fmt, va_list args) {
    /* Initialize opcode trace array from env var on first log call */
    lagfx_init_opcode_trace();
    
    /* Lazy-open log file on first write */
    if (!lagfx_log_file) {
        const char *path = getenv("LAGFX_LOG_FILE");
        if (!path || path[0] == '\0') {
            path = LAGFX_LOG_FILE_DEFAULT;
        }
        lagfx_log_file = fopen(path, "a");
        if (!lagfx_log_file) {
            /* Fallback to stderr if we can't open file */
            lagfx_log_file = stderr;
        }
        {   /* the FIRST line of this run's log: which Henge run produced it */
            char rid[72];
            lagfx_run_id_sanitized(rid, sizeof rid);
            fprintf(lagfx_log_file, "g7-run-id: %s\n", rid);
            fflush(lagfx_log_file);
        }
    }

    /* Self-test startup banner — emitted exactly once, before the
     * triggering log line. Bypasses level gates by design: this is a
     * sanity check that every channel is wired, not gated content. If
     * a level goes missing after a config change, the banner at the
     * top of the file makes the regression obvious. */
    static int banner_emitted = 0;
    if (!banner_emitted) {
        const char *path = getenv("LAGFX_LOG_FILE");
        if (!path || path[0] == '\0') {
            path = LAGFX_LOG_FILE_DEFAULT;
        }
        banner_emitted = 1;
        fprintf(lagfx_log_file,
                "LAGFX [INIT ] pid=%d level=%s build=%s — %s opened\n"
                "LAGFX [ERROR] startup-banner channel test\n"
                "LAGFX [WARN ] startup-banner channel test\n"
                "LAGFX [INFO ] startup-banner channel test\n"
                "LAGFX [trace] startup-banner channel test (silent unless LAGFX_LOG_LEVEL=trace)\n",
                (int)getpid(), lagfx_level_name(),
                __DATE__ " " __TIME__, path);
        fflush(lagfx_log_file);
    }

    va_list args_copy;
    va_copy(args_copy, args);
    int w1 = fprintf(lagfx_log_file, "LAGFX [%s] ", prefix);
    int w2 = vfprintf(lagfx_log_file, fmt, args_copy);
    int w3 = fprintf(lagfx_log_file, "\n");
    if (w1 < 0 || w2 < 0 || w3 < 0) __atomic_fetch_add(&lagfx_log_errs, 1, __ATOMIC_RELAXED); else __atomic_fetch_add(&lagfx_log_bytes, (uint64_t)(w1 + w2 + w3), __ATOMIC_RELAXED);
    fflush(lagfx_log_file);  /* Ensure immediate flush for real-time visibility */
    va_end(args_copy);
}

/* The drain hold ledger charges the time a log line takes (format + write + the fflush per line) to its own sub-phase, so a trace-level run shows what the logging costs. */
static void lagfx_log_internal(const char *prefix, const char *fmt, va_list args) {
    lagfx_sub_enter(LAGFX_SUB_LOG);
    lagfx_log_internal_(prefix, fmt, args);
    lagfx_sub_leave();
}

void lagfx_log_impl(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    lagfx_log_internal("INFO", fmt, args);
    va_end(args);
}

void lagfx_warn_impl(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    lagfx_log_internal("WARN", fmt, args);
    va_end(args);
}

void lagfx_err_impl(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    lagfx_log_internal("ERROR", fmt, args);
    va_end(args);
}

void lagfx_trace_impl(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    lagfx_log_internal("trace", fmt, args);
    va_end(args);
}

/* Default MMIO region size matches Apple's layout:
 *   0x0000..0x0FFF   MSI-X vector table (4 KB)
 *   0x1000..0x3FFF   registers / doorbells (12 KB)
 * Total 16 KB. Shell may override via descriptor.mmio_region_size. */
#define LAGFX_MMIO_DEFAULT_SIZE 0x4000u

/* Helper: allocate and return a formatted error string into *errp_out
 * (if non-NULL). Uses malloc so callers free(). Keeps the lib free of
 * glib so we don't force that dep on consumers. */
static void set_err(char **errp_out, const char *msg) {
    if (!errp_out) {
        return;
    }
    size_t len = strlen(msg) + 1;
    char *buf = (char *)malloc(len);
    if (buf) {
        memcpy(buf, msg, len);
    }
    *errp_out = buf;
}

/* Apply thread_count via LP_NUM_THREADS env var for Mesa lavapipe.
 *
 * Mesa reads LP_NUM_THREADS exactly once, at ICD-init time (triggered by
 * the first Vulkan call in the process — typically vkCreateInstance).
 * After that point, changes are invisible to the already-initialized
 * worker pool. Therefore this MUST be called before the first Vulkan
 * call in the process.
 *
 * Phase 1.B hooks lagfx_vk_init() (which calls vkCreateInstance) into
 * lagfx_device_new. The ordering below is load-bearing: this function
 * MUST run before lagfx_vk_init, not after.
 *
 * n == 0 is the "unset" sentinel — we leave LP_NUM_THREADS untouched so
 * any user/system-provided value (or lavapipe's default of host-core-
 * count) wins. */
static void lagfx_apply_thread_count_env(uint32_t n) {
    if (n == 0) {
        return;
    }
    char buf[16];
    snprintf(buf, sizeof(buf), "%u", n);
    /* overwrite=1: descriptor request takes priority over environment. */
    if (setenv("LP_NUM_THREADS", buf, 1) != 0) {
        LAGFX_WARN("thread_count: setenv(LP_NUM_THREADS=%s) failed", buf);
        return;
    }
    LAGFX_LOG("thread_count: LP_NUM_THREADS=%s", buf);
}

static lagfx_device_t *device_new_impl(const lagfx_device_descriptor_t *desc, const lagfx_device_ext_t *ext, char **errp_out);

lagfx_device_t *lagfx_device_new(const lagfx_device_descriptor_t *desc, char **errp_out) {
    return device_new_impl(desc, NULL, errp_out);   /* reads no reserved field, like the original library */
}

lagfx_device_t *lagfx_device_new_v2(const lagfx_device_descriptor_t *desc, const lagfx_device_ext_t *ext, char **errp_out) {
    return device_new_impl(desc, ext, errp_out);
}

static lagfx_device_t *device_new_impl(const lagfx_device_descriptor_t *desc, const lagfx_device_ext_t *ext, char **errp_out) {
    /* hold ledger: these entry points have a call site in this build (the summary prints name[unwired] otherwise) */
    lagfx_api_register(LAGFX_API_MMIO_W), lagfx_api_register(LAGFX_API_MMIO_R), lagfx_api_register(LAGFX_API_POLL), lagfx_api_register(LAGFX_API_LOCK_WAIT);
    if (!desc) {
        set_err(errp_out, "lagfx_device_new: desc is NULL");
        return NULL;
    }

    /* Diagnostic: on a fatal signal, log the crashing fn before dying.
     * Idempotent — safe to call on every device creation. */
    lagfx_install_crash_handler();

    /* Apply LP_NUM_THREADS BEFORE any Vulkan call. Must run on every
     * lagfx_device_new path, including error returns below, so that the
     * env var is consistent even if the allocation later fails.
     *
     * Ordering note (Phase 1.B): this setenv MUST precede the
     * lagfx_vk_init call below. Mesa lavapipe reads LP_NUM_THREADS at
     * ICD init triggered by the first Vulkan call in the process —
     * and vkCreateInstance inside lagfx_vk_init is exactly that first
     * call on a fresh lavapipe worker pool. Inverting the two lines
     * would silently lose the gpu_cores setting the first time through
     * and leave later devices stuck on whatever the first one picked. */
    lagfx_apply_thread_count_env(desc->thread_count);

    /* The extension (lagfx_device_new_v2): NULL = original behaviour. Only the fields its struct_size covers are read. */
    uint32_t ext_ring_shift = 0, ext_proto = 0;
    void (*ext_display_command)(void *, uint32_t, const uint8_t *, uint32_t) = NULL;
    bool (*ext_get_surface_desc)(void *, uint32_t, uint8_t *, size_t, size_t *) = NULL;
    if (ext) {
        const lagfx_device_ext_t *e = ext;
        const uint32_t sz = e->struct_size;
        if (e->magic != LAGFX_EXT_MAGIC) {
            set_err(errp_out, "lagfx_device_new_v2: ext->magic is not LAGFX_EXT_MAGIC (zeroed or wrong struct; use LAGFX_DEVICE_EXT_INIT)");
            return NULL;
        }
        if (sz < LAGFX_DEVICE_EXT_V1_MIN_SIZE) {
            set_err(errp_out, "lagfx_device_new_v2: ext->struct_size is too small (an ext struct must cover at least protocol_mode)");
            return NULL;
        }
        ext_ring_shift = e->ring_page_shift;
        ext_proto = e->protocol_mode;
        if (sz >= offsetof(lagfx_device_ext_t, flags) + sizeof(e->flags) && e->flags != 0u) {   /* never read a field beyond struct_size */
            set_err(errp_out, "lagfx_device_new_v2: ext->flags must be 0");
            return NULL;
        }
        if (sz >= offsetof(lagfx_device_ext_t, display_command) + sizeof(e->display_command)) ext_display_command = e->display_command;
        if (sz >= offsetof(lagfx_device_ext_t, get_surface_desc) + sizeof(e->get_surface_desc)) ext_get_surface_desc = e->get_surface_desc;
    }
    if (ext_proto > LAGFX_PROTO_ARM64_VMAPPLE) {
        set_err(errp_out, "lagfx_device_new: ext->protocol_mode must be 0 (x86) or 1 (arm64 vmapple)");
        return NULL;
    }
    if (ext_ring_shift != 0u && ext_ring_shift != 12u && ext_ring_shift != 14u) {
        set_err(errp_out, "lagfx_device_new: ext->ring_page_shift must be 0 (default 12), 12 or 14");
        return NULL;
    }

    lagfx_device_t *dev = (lagfx_device_t *)calloc(1, sizeof(*dev));
    if (!dev) {
        set_err(errp_out, "lagfx_device_new: out of memory");
        return NULL;
    }

    dev->magic = LAGFX_DEVICE_MAGIC;
    dev->desc  = *desc;  /* shallow copy; callbacks are function pointers */
    dev->shell_ext.display_command = ext_display_command;
    dev->shell_ext.get_surface_desc = ext_get_surface_desc;

    dev->mmio_region_size = desc->mmio_region_size
                              ? desc->mmio_region_size
                              : LAGFX_MMIO_DEFAULT_SIZE;

    /* Phase 1.A.2: attach the protocol decoder. It owns the MMIO
     * shadow and ring geometry. */
    lagfx_protocol_t *proto = lagfx_protocol_new(dev);
    if (!proto) {
        set_err(errp_out, "lagfx_device_new: protocol allocation failed");
        memset(dev, 0, sizeof(*dev));
        free(dev);
        return NULL;
    }
    proto->protocol_mode = ext_proto;
    proto->ring_page_shift = ext_ring_shift;   /* 0 = default 12 */
    LAGFX_LOG("device_new: ring_page_shift=%u protocol_mode=%s", lagfx_ring_page_shift(proto), proto->protocol_mode ? "arm64-vmapple" : "x86");
    dev->protocol_state = proto;

    /* Hand off register-shadow ownership to doorbell.c. This sets
     * STATUS_CONTROL (0x1000) to 1 so the decoder reads back as
     * "FIFO armed/enabled" from the very first lagfx_mmio_read,
     * matching Phase 1.A lifecycle-smoke expectations. The shadow
     * lives entirely inside doorbell.c — device.c does not touch it. */
    doorbell_init(proto);

    /* Phase 1.B: Vulkan instance + device + queue. In no-vulkan builds
     * this is a no-op that still returns LAGFX_OK with a tiny placeholder
     * state (see src/vulkan/instance.c). We still surface real Vulkan
     * init failures as LAGFX_ERR_BACKEND so the shell can route them to
     * a clean error path rather than a cryptic later-stage crash. */
    LAGFX_STAGE("device_new:vk_init");
    lagfx_status_t vk_st = lagfx_vk_init(&dev->vk, desc);
    if (vk_st != LAGFX_OK) {
        set_err(errp_out, "lagfx_device_new: Vulkan backend init failed");
        /* Protocol lifecycle removed - legacy protocol.c deleted */
        /* Log the intended error class + underlying status so a
         * consumer without errp_out can still see why we failed. */
        LAGFX_ERR("device_new: lagfx_vk_init failed (status=%d) -> "
                  "LAGFX_ERR_BACKEND (%d)", (int)vk_st,
                  (int)LAGFX_ERR_BACKEND);
        memset(dev, 0, sizeof(*dev));
        free(dev);
        return NULL;
    }

    /* Phase 3.C scaffold: pre-register the stock shader catalog. This
     * currently only logs; Phase 3.E promotes it to a real
     * VkShaderEXT pre-creation pass per
     * paravirt-re/phase-3-metal-vulkan-plan.md §3.E. A failure here
     * does NOT unwind the device — the catalog is a scaffold and
     * downstream consumers fall back cleanly (shader-catalog-plan.md
     * §7). */
    LAGFX_STAGE("device_new:shader_catalog");
    lagfx_status_t cat_st = lagfx_device_register_shader_catalog(dev);
    if (cat_st != LAGFX_OK) {
        LAGFX_WARN("device_new: shader catalog registration returned %d "
                   "(non-fatal, continuing)",
                   (int)cat_st);
    }

#ifdef LAGFX_HAVE_VULKAN
    /* Stage 65d Option 3: load triangle SPVs from env vars */
    const char *vpath = getenv("LAGFX_TRIANGLE_VERTEX_SPV");
    const char *fpath = getenv("LAGFX_TRIANGLE_FRAGMENT_SPV");
    if (vpath && fpath) {
        dev->triangle_vertex_module   = load_spv_module(dev->vk->device, vpath);
        dev->triangle_fragment_module = load_spv_module(dev->vk->device, fpath);
        LAGFX_LOG("lagfx_device_new: loaded triangle shaders v=%p f=%p",
                  (void *)dev->triangle_vertex_module,
                  (void *)dev->triangle_fragment_module);
    } else {
        LAGFX_LOG("lagfx_device_new: LAGFX_TRIANGLE_*_SPV not set, modules NULL");
    }
#endif

    LAGFX_STAGE("device_new:done");
    LAGFX_LOG("device_new: dev=%p mmio_size=%zu shell_opaque=%p vk=%p",
              (void *)dev, dev->mmio_region_size, dev->desc.shell.opaque,
              (void *)dev->vk);

    return dev;
}

size_t lagfx_device_poll_completions(lagfx_device_t *device) {
    if (!lagfx_device_is_valid(device) || !device->protocol_state) return 0;
    /* retires finished stamps AND resumes held channels (barrier dependency or exec in flight) without a new doorbell */
    const uint64_t api_t0 = lagfx_api_enter();
    size_t api_n = lagfx_arm64_poll_completions((lagfx_protocol_t *)device->protocol_state);
    lagfx_api_leave(LAGFX_API_POLL, api_t0);
    return api_n;
}

size_t lagfx_device_poll_completions_ex(lagfx_device_t *device, uint32_t flags, uint32_t *held_out) {
    if (held_out) *held_out = 0;
    if (!lagfx_device_is_valid(device) || !device->protocol_state) return 0;
    const uint64_t api_t0 = lagfx_api_enter();
    size_t api_n = lagfx_arm64_poll_completions_ex((lagfx_protocol_t *)device->protocol_state, flags & LAGFX_POLL_NO_REDRIVE, held_out);
    lagfx_api_leave(LAGFX_API_POLL, api_t0);
    return api_n;
}

void lagfx_device_diag_tick(lagfx_device_t *device) {
    if (!lagfx_device_is_valid(device) || !device->protocol_state) return;
    lagfx_diag_tick((lagfx_protocol_t *)device->protocol_state);
}

void lagfx_device_diag_final(lagfx_device_t *device) {
    if (!lagfx_device_is_valid(device) || !device->protocol_state) return;
    lagfx_diag_final((lagfx_protocol_t *)device->protocol_state);
}

/* The sticky 'device lost' latch (src/vulkan/command.c), for a shell thread: one atomic load, no lock. */
int lagfx_device_gpu_lost(lagfx_device_t *device) {
#ifdef LAGFX_HAVE_VULKAN
    if (!lagfx_device_is_valid(device) || !device->vk) return 0;
    return lagfx_vk_device_lost(device->vk) ? 1 : 0;
#else
    (void)device;
    return 0;
#endif
}

/* ---- lagfx_device_perf_snapshot(): lock-free, read-only copy of counters the library already keeps (hold ledger, dirty-row write-back, framebuffer cache). Contract: include/libapplegfx-vulkan.h.
 * Lives in device.c ON PURPOSE: a shell that links the static archive and references this symbol weakly (to run against older libraries) does not pull a separate object file out of the archive;
 * device.c is always linked. LOCKS: none (not the exec lock a drain holds across a fence wait, not the shell's lagfx_mu, not the render-cache mutex); each field is one relaxed load. The ledger cells are
 * relaxed atomics; the write-back counters (diag2.exec.run.*) are plain uint64 increments by the single exec thread, read with a relaxed atomic load (a value may be a little behind). Must not race lagfx_device_free. */
/* the public phase / sub-phase indices are the ledger's, by construction */
_Static_assert((int)LAGFX_PERF_PH_COUNT == (int)LAGFX_HOLD_COUNT, "perf phase table must match lagfx_hold_phase_t");
_Static_assert((int)LAGFX_PERF_SUB_COUNT == (int)LAGFX_SUB_COUNT, "perf sub-phase table must match lagfx_sub_phase_t");
_Static_assert((int)LAGFX_PERF_PH_F_FREE == (int)LAGFX_HOLD_F_FREE && (int)LAGFX_PERF_PH_X_WAIT == (int)LAGFX_HOLD_X_WAIT && (int)LAGFX_PERF_PH_PIPE_FAIL == (int)LAGFX_HOLD_PIPE_FAIL, "phase order");
_Static_assert((int)LAGFX_PERF_SUB_EXEC_END == (int)LAGFX_SUB_EXEC_END, "sub-phase order");

#define RL(x) __atomic_load_n(&(x), __ATOMIC_RELAXED)

int lagfx_device_perf_snapshot(lagfx_device_t *device, lagfx_perf_snapshot_t *out) {
    if (!out) return -1;
    uint32_t cap = out->struct_size;
    if (cap < LAGFX_PERF_SNAPSHOT_MIN_SIZE) return -1;
    lagfx_perf_snapshot_t s;
    memset(&s, 0, sizeof s);
    s.version = LAGFX_PERF_SNAPSHOT_VERSION;

    lagfx_hold_stats_t h;
    lagfx_hold_get(&h);   /* relaxed loads of the ledger's atomics */
    for (int i = 0; i < LAGFX_HOLD_COUNT; i++) { s.phase_n[i] = h.ph[i].n; s.phase_ns[i] = h.ph[i].total_ns; s.phase_bytes[i] = h.ph[i].bytes; }
    for (int i = 0; i < LAGFX_SUB_COUNT; i++) { s.sub_n[i] = h.sub_n[i]; s.sub_ns[i] = h.sub_ns[i]; }
    s.pipe_create_n = h.ph[LAGFX_HOLD_PIPE_BUILD].n;
    s.pipe_fail_n = h.ph[LAGFX_HOLD_PIPE_FAIL].n;
    s.valid |= LAGFX_PERF_V_HOLD | LAGFX_PERF_V_SUB;

    if (lagfx_device_is_valid(device)) {
        lagfx_protocol_t *p = (lagfx_protocol_t *)device->protocol_state;
        if (p && lagfx_proto_arm64(p)) {
            const __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
            s.wb_count = RL(R->mapped_written_back);
            s.wb_bytes_actual = RL(R->mapped_bytes_down);
            s.wb_bytes_full_equiv = RL(R->wbd_down_equiv);
            s.wb_ns = h.ph[LAGFX_HOLD_F_WB].total_ns;
            s.valid |= LAGFX_PERF_V_WB;
            lagfx_wba_fill_perf(&p->diag2.exec.wba, &s);   /* version 2: per-cause / per-resource write-back audit (src/protocol/wb_audit.c) */
            int mode = lagfx_a64_wbd_mode();
            s.wb_dirty_mode = (uint64_t)mode;
            s.valid |= LAGFX_PERF_V_WB_MODE;
            if (mode == 1 || mode == 2) {
                s.wb_rows_full_equiv = RL(R->wbd_rows_equiv);
                s.wb_rows_target = RL(R->wbd_rows_actual);
                s.valid |= LAGFX_PERF_V_WB_ROWS;
            }
            if (mode == 2) {   /* in mode 2 wbd_down_actual is the PROJECTION of the band copy; the real copies stay full (wb_bytes_actual) */
                s.wb_bytes_predicted = RL(R->wbd_down_actual);
                s.valid |= LAGFX_PERF_V_WB_PREDICTED;
            }
        }
#ifdef LAGFX_HAVE_VULKAN
        if (lagfx_vk_render_cache_counts_nolock(device->vk, &s.fb_created, &s.fb_reuse_hits, &s.fb_full)) s.valid |= LAGFX_PERF_V_FB;
#endif
    }

    s.struct_size = cap < (uint32_t)sizeof s ? cap : (uint32_t)sizeof s;
    memset(out, 0, cap);   /* the caller's whole struct: bytes beyond ours read 0, with their valid bits clear */
    memcpy(out, &s, s.struct_size);
    return 0;
}

size_t lagfx_device_wb_audit_json(lagfx_device_t *device, char *buf, size_t cap) {
    if (!buf || !cap || !lagfx_device_is_valid(device)) return 0;
    lagfx_protocol_t *p = (lagfx_protocol_t *)device->protocol_state;
    if (!p || !lagfx_proto_arm64(p)) return 0;
    return lagfx_wba_json(&p->diag2.exec.wba, buf, cap);
}

void lagfx_device_signal_display(lagfx_device_t *device, uint32_t bits) {
    if (!bits || !lagfx_device_is_valid(device) || !device->protocol_state) return;
    lagfx_protocol_t *p = (lagfx_protocol_t *)device->protocol_state;
    atomic_fetch_or_explicit(&p->pending_displays_bitmask, bits, memory_order_release);
    atomic_fetch_add_explicit(&p->sig_total, 1u, memory_order_relaxed);
    for (int b = 0; b < 4; b++)
        if (bits & (1u << b)) atomic_fetch_add_explicit(&p->sig_bit[b], 1u, memory_order_relaxed);
}

int lagfx_arm64_mapping_released(lagfx_device_t *device, uint32_t mapping_id) {
    if (!lagfx_device_is_valid(device) || !device->protocol_state) return -1;
    return lagfx_a64_res_mapping_released((lagfx_protocol_t *)device->protocol_state, mapping_id);
}
int lagfx_arm64_write_context(lagfx_arm64_write_ctx_t *out) {
    lagfx_a64_write_ctx_t c;
    if (!out || !lagfx_a64_res_write_context(&c)) return 0;
    out->mapping = c.mapping, out->mgen = c.mgen, out->task = c.task, out->ref = c.ref, out->ev = c.ev, out->wgen = c.wgen, out->gen = c.gen, out->execs = c.execs;
    return 1;
}
int lagfx_arm64_write_tag(lagfx_arm64_write_tag_t *out) {
    lagfx_wtag_t t;
    if (!out || !lagfx_wtag_get(&t)) return 0;
    out->writer = t.writer, out->task = t.task, out->ref = t.ref, out->kind = t.kind, out->obj = t.obj, out->length = t.length, out->off = t.off;
    return 1;
}
void lagfx_arm64_write_tag_enable(int on) { lagfx_wtag_on = on ? 1 : 0; }
int lagfx_arm64_write_origin(lagfx_arm64_write_origin_t *out) {
    lagfx_worig_t w;
    if (!out || !lagfx_worig_get(&w)) return 0;
    out->cls = w.cls, out->up_n = w.up_n, out->recreated = w.recreated, out->page_moved = w.page_moved, out->obj_gen = w.obj_gen, out->root_pfn = w.root_pfn, out->va = w.va, out->up_gpa = w.up_gpa, out->wb_gpa = w.wb_gpa;
    out->up_ns = w.up_ns, out->now_ns = w.now_ns, out->gpu_wr = w.gpu_wr, out->up_hash = w.up_hash, out->cur_hash = w.cur_hash, out->src_hash = w.src_hash;
    return 1;
}
void lagfx_arm64_write_origin_enable(int on) { lagfx_worig_on = on ? 1 : 0; }
uint64_t lagfx_arm64_down_gen(lagfx_device_t *device) {
    if (!lagfx_device_is_valid(device) || !device->protocol_state) return 0;
    return lagfx_a64_res_down_gen((lagfx_protocol_t *)device->protocol_state);
}

uint32_t lagfx_device_take_display_bits(lagfx_device_t *device) {
    if (!lagfx_device_is_valid(device) || !device->protocol_state) return 0;
    return lagfx_proto_take_display_bits((lagfx_protocol_t *)device->protocol_state);
}

size_t lagfx_device_pending_completions(lagfx_device_t *device) {
    if (!lagfx_device_is_valid(device) || !device->protocol_state) return 0;
    lagfx_protocol_t *p = (lagfx_protocol_t *)device->protocol_state;
    if (!lagfx_a64_exec_trylock(p)) return 1;   /* a drain / retire / teardown is running right now: keep the timer going */
    size_t n = lagfx_arm64_cq_pending(p) + (size_t)__builtin_popcount(lagfx_arm64_held_channels(p)) + (p->a64_held_chan_mask ? 1u : 0u);   /* barrier-held channels and a held exec command both need the shell's timer */
    if (!n && lagfx_a64_res_owed_or_parked(p)) n = 1;   /* a rendered display surface is still owed to the guest: keep the timer going so lagfx_a64_res_present_idle() pays it */
    lagfx_a64_exec_unlock(p);
    return n;
}

void lagfx_device_free(lagfx_device_t *device) {
    if (!device) {
        return;
    }
    if (device->magic != LAGFX_DEVICE_MAGIC) {
        LAGFX_ERR("device_free: bad magic on %p (got 0x%08x)",
                  (void *)device, device->magic);
        return;
    }

    /* Detach any displays still attached. They remain owned by the
     * caller; we just drop our pointer. display_free handles the
     * reverse direction via lagfx_device_detach_display. */
    for (size_t i = 0; i < LAGFX_MAX_DISPLAYS; ++i) {
        if (device->displays[i]) {
            LAGFX_WARN("device_free: display %p still attached at slot %zu",
                       (void *)device->displays[i], i);
            device->displays[i]->device = NULL;
            device->displays[i] = NULL;
        }
    }

    /* Release protocol state. Allocated in lagfx_device_new via
     * lagfx_protocol_new; mirror the lifetime here so ASAN doesn't
     * report a leak on device teardown. */
    if (device->protocol_state) {
        lagfx_protocol_t *pfree = (lagfx_protocol_t *)device->protocol_state;
        /* ARM64 deferred completion: outstanding GPU work (fences) is waited for (bounded) and released while Vulkan is still alive. */
        lagfx_arm64_cq_shutdown(pfree, 2000);
        /* Asynchronous capture (LAGFX_CAPTURE_ASYNC=1): wait (bounded, LAGFX_CAPTURE_ASYNC_FLUSH_MS, default 10 s) for the queued capture jobs, discard what is left, write the run's `cap_end` line and let
         * the next VM in this process start a fresh run. A process that is killed instead never gets here: its index has no cap_end = incomplete. No-op when capture or async is off. */
        lagfx_a64_capture_end_run(pfree, lagfx_device_gpu_lost(device) ? "device_lost" : "stop");
        lagfx_diag_final(pfree);   /* cumulative GPU statistics once more at VM end (also when the guest went idle long before) */
#ifdef LAGFX_HAVE_VULKAN
        /* The lazily-created opaque-white fallback texture is protocol-owned
         * but Vulkan-backed — destroy it while vk is still alive. */
        if (pfree->white_fb_ios && device->vk) {
            lagfx_vk_iosurface_destroy(device->vk,
                                       (lagfx_vk_iosurface_t *)pfree->white_fb_ios);
            pfree->white_fb_ios = 0;
        }
#endif
        lagfx_protocol_free(pfree);
        device->protocol_state = NULL;
    }

    /* Stage 65d Option 3: destroy triangle shader modules if loaded */
#ifdef LAGFX_HAVE_VULKAN
    if (device->triangle_vertex_module != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device->vk->device, device->triangle_vertex_module, NULL);
        device->triangle_vertex_module = VK_NULL_HANDLE;
    }
    if (device->triangle_fragment_module != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device->vk->device, device->triangle_fragment_module, NULL);
        device->triangle_fragment_module = VK_NULL_HANDLE;
    }
#endif

   /* Tear down Vulkan state (safe on NULL; in no-vulkan builds this
     * just free()s the placeholder struct). */
    if (device->vk) {
        lagfx_vk_shutdown(device->vk);
        device->vk = NULL;
    }

    LAGFX_LOG("device_free: dev=%p", (void *)device);

    /* Zero before free so use-after-free is noisy. */
    memset(device, 0, sizeof(*device));
    free(device);
}

void lagfx_device_reset(lagfx_device_t *device) {
    if (!lagfx_device_is_valid(device)) {
        LAGFX_ERR("device_reset: invalid device %p", (void *)device);
        return;
    }

    LAGFX_LOG("device_reset: dev=%p", (void *)device);

    /* Drain decoder tables + inflight state; registers stay. */
    /* Protocol reset moved to protocol layer - removed legacy call */
    /* Phase 1.B+: re-init GPU state. */
}

/* === Internal display attach/detach ============================ */

int lagfx_device_attach_display(lagfx_device_t *device,
                                lagfx_display_t *display) {
    if (!lagfx_device_is_valid(device) || !display) {
        return LAGFX_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < LAGFX_MAX_DISPLAYS; ++i) {
        if (!device->displays[i]) {
            device->displays[i] = display;
            device->display_count++;
            return LAGFX_OK;
        }
    }
    return LAGFX_ERR_INTERNAL;  /* no free slot */
}

void lagfx_device_detach_display(lagfx_device_t *device,
                                 lagfx_display_t *display) {
    if (!lagfx_device_is_valid(device) || !display) {
        return;
    }
    for (size_t i = 0; i < LAGFX_MAX_DISPLAYS; ++i) {
        if (device->displays[i] == display) {
            device->displays[i] = NULL;
            if (device->display_count > 0) {
                device->display_count--;
            }
            return;
        }
    }
}
