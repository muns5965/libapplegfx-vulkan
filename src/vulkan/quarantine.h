/* SPDX-License-Identifier: MIT */
/*
 * Learned pipeline quarantine (env LAGFX_QUARANTINE_FILE; unset = this module is never asked and nothing changes).
 *
 * Why: on some drivers ONE pipeline compiles fine and then the first exec that draws with it never signals its fence / the device is lost (seen: Turnip A8xx, the Uber
 * pair). The 'device lost' latch is sticky, so the rest of that run has no GPU. This file remembers WHICH pipelines were in use when that happened, so the NEXT run on
 * the same device + driver version does not build them (their draws are skipped, arm64_exec_run.c) and keeps the rest of the screen alive.
 *
 * Evidence only: an entry is written when the device was lost while the pipeline was in use (or while it was being compiled). Never by compile time, shader size or
 * device name. An entry applies only to the exact (vendorID, deviceID, driverVersion, driver name) it was recorded on: a driver update gets a fresh chance.
 *
 * File: text, one entry per line, appended with O_APPEND, ONE write() per line, then fsync:
 *   lagfx-quarantine-1 vendor=%08x device=%08x driver_version=%08x driver_name=%016llx vs=%016llx fs=%016llx why=<exec|pending|compile>\n
 * driver_name = lagfx_pipeline_spv_hash() of VkPhysicalDeviceDriverProperties::driverName (0 when unknown); vs / fs = lagfx_pipeline_spv_hash() of the pipeline's
 * vertex / fragment SPIR-V (the vs_hash / fs_hash of the failure bundles). Lines that do not parse are ignored one by one. A file that is not a regular file or is larger
 * than LAGFX_QUAR_MAX_BYTES is ignored as a whole and never written to. At most LAGFX_QUAR_MAX_ENTRIES lines: a full file gets no new lines.
 * I/O errors never fail anything: they are counted and the feature degrades to "nothing recorded / nothing applied".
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
#define LAGFX_QUAR_LINE_MAX    192u                                      /* longest accepted line, without the newline */
#define LAGFX_QUAR_MAX_BYTES   (LAGFX_QUAR_MAX_ENTRIES * 256u)           /* 64 KiB */

typedef struct { uint32_t vendor, device, driver_version; uint64_t driver_name; } lagfx_quar_dev_t;
typedef struct { lagfx_quar_dev_t dev; uint64_t vs, fs; char why[9]; } lagfx_quar_entry_t;
typedef struct {
    bool loaded, ignored;        /* the file was looked at / it was refused as a whole (not regular, oversized, unreadable) */
    uint32_t lines, entries, applicable, bad_lines;   /* lines in the file (own appends included) / parsed entries kept / of those for THIS device / unparsable lines */
    uint64_t matched, recorded, record_dup, record_full, io_errors;   /* match() hits / lines written / already known / refused (file full or ignored) / open, write, fsync failures */
} lagfx_quar_stats_t;
typedef struct lagfx_quar lagfx_quar_t;

/* The file to use: env LAGFX_QUARANTINE_FILE, read at every call; NULL when unset or empty (= feature off). */
const char *lagfx_quar_env_path(void);

lagfx_quar_t *lagfx_quar_new(void);
void lagfx_quar_free(lagfx_quar_t *q);
/* The device + driver this object matches and records for. Until it is set nothing matches and nothing is recorded. */
void lagfx_quar_set_device(lagfx_quar_t *q, const lagfx_quar_dev_t *dev);
/* True when (vs, fs) has an entry for this object's device. The file is read ONCE per object, by the first match / record call (path of that call). */
bool lagfx_quar_match(lagfx_quar_t *q, const char *path, uint64_t vs, uint64_t fs);
/* Appends one entry for this object's device. 1 = a line was written; 0 = already known, file full / ignored, no device, or an I/O error (counted). */
int lagfx_quar_record(lagfx_quar_t *q, const char *path, uint64_t vs, uint64_t fs, const char *why);
void lagfx_quar_stats(lagfx_quar_t *q, lagfx_quar_stats_t *out);

/* One line WITH its trailing newline; returns its length (0 = does not fit / bad why). why: 1..8 chars of [a-z]. */
size_t lagfx_quar_format_line(char *buf, size_t cap, const lagfx_quar_entry_t *e);
/* line: n bytes without the newline. Strict: anything that format_line would not have written is refused. */
bool lagfx_quar_parse_line(const char *line, size_t n, lagfx_quar_entry_t *out);

#ifdef __cplusplus
}
#endif
#endif
