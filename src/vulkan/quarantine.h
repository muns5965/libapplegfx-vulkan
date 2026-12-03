/* SPDX-License-Identifier: MIT */
/*
 * Learned pipeline quarantine (env LAGFX_QUARANTINE_FILE; unset = this module is never asked and nothing changes).
 *
 * Why: on some drivers ONE pipeline compiles fine and then the first exec that draws with it never signals its fence / the device is lost (seen: Turnip A8xx, the Uber
 * pair). The 'device lost' latch is sticky, so the rest of that run has no GPU. This file remembers WHICH pipelines were in use when that happened, so a LATER run on
 * the same device + driver version + library build can leave them out (their draws are skipped, arm64_exec_run.c) and keep the rest of the screen alive.
 *
 * Evidence only: an entry is written when the device was lost while the pipeline was in use (or while it was being compiled). Never by compile time, shader size or
 * device name.
 *
 * Identity of an entry = device (vendorID, deviceID, driverVersion, hash of the driver name) + lib (hash of lagfx_build_info(): a new library build re-verifies everything,
 * exactly like a new driver version) + pipeline key (vs, fs = lagfx_pipeline_spv_hash() of the vertex / fragment SPIR-V; desc = lagfx_pipeline_desc_hash() of the descriptor
 * the VkPipeline was built from: attachment formats, sample count, blend, vertex layout ... see pipeline_bundle.h). The same shader pair with another attachment format is
 * another pipeline and another key.
 *
 * Evidence levels:
 *   STRONG   why=compile: the driver answered VK_ERROR_DEVICE_LOST while compiling exactly this pipeline.
 *   SUSPECT  any other why (exec / pending): the device was lost under an exec that drew with n distinct pipelines; the driver does not say which one.
 * Policy (lagfx_quar_verdict): STRONG applies. A SUSPECT applies only when (a) one of its lines has n=1 (it was the ONLY pipeline of the failing exec) or (b) the key was
 * recorded as a suspect in at least 2 different runs (run=). Otherwise it is LAGFX_QUAR_SUSPECT_PENDING: known, counted, NOT applied.
 * Mode (LAGFX_QUARANTINE_MODE, the caller's business: this module only reports it): "apply" = record + skip what the policy says; anything else (unset, "record") =
 * record only, nothing is ever skipped.
 *
 * File: text, one entry per line, appended with O_APPEND, ONE write() per line, then fsync:
 *   lagfx-quarantine-2 vendor=%08x device=%08x driver_version=%08x driver_name=%016llx lib=%016llx run=%016llx vs=%016llx fs=%016llx desc=%016llx why=<[a-z]{1,8}> n=<1..9999>\n
 * Lines of the older format (lagfx-quarantine-1: shader pair only, no evidence level) are counted (old_lines) and never applied. Other lines that do not parse are ignored
 * one by one (bad_lines). A file that is not a regular file or is larger than LAGFX_QUAR_MAX_BYTES is ignored as a whole and never written to. At most
 * LAGFX_QUAR_MAX_ENTRIES lines: a full file gets no new lines. I/O errors never fail anything: they are counted and the feature degrades to "nothing recorded / nothing applied".
 * What is written: a STRONG line once per key; a SUSPECT line once per (key, run) and only while the key does not apply yet (so a key costs at most 3 lines).
 *
 * Threading: one mutex per object; record may be called from a compile worker thread.
 */
#ifndef LIBAPPLEGFX_VULKAN_QUARANTINE_H
#define LIBAPPLEGFX_VULKAN_QUARANTINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LAGFX_QUAR_MAX_ENTRIES 256u
#define LAGFX_QUAR_LINE_MAX    240u                                      /* longest accepted line, without the newline */
#define LAGFX_QUAR_MAX_BYTES   (LAGFX_QUAR_MAX_ENTRIES * 256u)           /* 64 KiB */

typedef struct { uint32_t vendor, device, driver_version; uint64_t driver_name, lib; } lagfx_quar_dev_t;
typedef struct { uint64_t vs, fs, desc; } lagfx_quar_key_t;
typedef struct { lagfx_quar_dev_t dev; uint64_t run; lagfx_quar_key_t key; char why[9]; uint32_t n; } lagfx_quar_entry_t;
typedef enum { LAGFX_QUAR_CLEAN = 0, LAGFX_QUAR_STRONG, LAGFX_QUAR_SUSPECT_QUALIFIED, LAGFX_QUAR_SUSPECT_PENDING } lagfx_quar_verdict_t;
typedef enum { LAGFX_QUAR_OFF = 0, LAGFX_QUAR_RECORD, LAGFX_QUAR_APPLY } lagfx_quar_mode_t;
typedef struct {
    bool loaded, ignored;        /* the file was looked at / it was refused as a whole (not regular, oversized, unreadable) */
    uint32_t lines, entries, bad_lines, old_lines, other;   /* lines in the file (own appends included) / parsed version-2 entries kept / unparsable lines / version-1 lines (never applied) / entries of another device, driver or library build */
    uint32_t strong, suspect_qualified, suspect_pending;    /* DISTINCT pipeline keys of THIS device + driver + library build, by verdict */
    uint32_t applicable;                                    /* strong + suspect_qualified */
    uint64_t matched, recorded, record_dup, record_full, io_errors;   /* verdicts that apply handed out / lines written / nothing new to write / refused (file full or ignored) / open, write, fsync failures */
} lagfx_quar_stats_t;
typedef struct lagfx_quar lagfx_quar_t;

/* The file to use: env LAGFX_QUARANTINE_FILE, read at every call; NULL when unset or empty (= feature off). */
const char *lagfx_quar_env_path(void);
/* OFF when the file is unset; APPLY when LAGFX_QUARANTINE_MODE is exactly "apply"; RECORD otherwise (unset, "record", anything else: the safe default). Read at every call. */
lagfx_quar_mode_t lagfx_quar_env_mode(void);
const char *lagfx_quar_mode_name(lagfx_quar_mode_t m);

/* The run id of a new object: the hash of env LAGFX_RUN_ID when it is set (the launcher's id of this run), else one random value per process. Never 0. */
lagfx_quar_t *lagfx_quar_new(void);
void lagfx_quar_free(lagfx_quar_t *q);
/* The device + driver + library build this object matches and records for. Until it is set nothing matches and nothing is recorded. */
void lagfx_quar_set_device(lagfx_quar_t *q, const lagfx_quar_dev_t *dev);
/* Replaces the run id (tests; 0 is ignored). */
void lagfx_quar_set_run(lagfx_quar_t *q, uint64_t run);
uint64_t lagfx_quar_run(lagfx_quar_t *q);
/* The policy's answer for this key on this object's device (see the header comment). The file is read ONCE per object, by the first verdict / record call (path of that call). */
lagfx_quar_verdict_t lagfx_quar_verdict(lagfx_quar_t *q, const char *path, const lagfx_quar_key_t *key);
/* verdict is STRONG or SUSPECT_QUALIFIED (= what mode "apply" skips). */
bool lagfx_quar_match(lagfx_quar_t *q, const char *path, const lagfx_quar_key_t *key);
/* Appends one entry for this object's device and run. why "compile" = STRONG, anything else = SUSPECT; n = distinct pipelines of the failing exec (1 for a compile; clamped to 1..9999).
 * 1 = a line was written; 0 = nothing new (see "What is written"), file full / ignored, no device, or an I/O error (counted). */
int lagfx_quar_record(lagfx_quar_t *q, const char *path, const lagfx_quar_key_t *key, const char *why, uint32_t n);
void lagfx_quar_stats(lagfx_quar_t *q, lagfx_quar_stats_t *out);

/* One line WITH its trailing newline; returns its length (0 = does not fit / bad why / n outside 1..9999). why: 1..8 chars of [a-z]. */
size_t lagfx_quar_format_line(char *buf, size_t cap, const lagfx_quar_entry_t *e);
/* line: n bytes without the newline. Strict: anything that format_line would not have written is refused (a version-1 line included). */
bool lagfx_quar_parse_line(const char *line, size_t n, lagfx_quar_entry_t *out);

#ifdef __cplusplus
}
#endif
#endif
