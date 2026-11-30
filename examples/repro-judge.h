/* Automatic PASS / FAIL verdict of pipeline-repro: the report's machine lines (REPRO-OBS-BUILD / REPRO-OBS-DRAW) + the draw readback dump (LAGFX_REPRO_DRAW_DUMP) judged against an
 * expectation file. Pure C (no Vulkan): the CLI examples/pipeline-repro.c and the host test tests/repro-judge-unit.c both compile examples/repro-judge.c. SPDX-License-Identifier: MIT
 *
 * Expectation file: one `key=value` per line, `#` starts a comment. Keys (all optional, but at least one is required; the verdict is PASS only when EVERY given key holds):
 *   reproduced=0|1          the recorded build result reproduced (1) / did not (0)       build_result=<int>      VkResult of the as-is rebuild (e.g. 0, -13)
 *   draw=completed|skipped|build_failed|submit_failed|fence_timeout|device_lost            the synthetic / replayed draw's verdict (needs --draw)
 *   output_changed=none|any|<k>[,<k>...]   which colour attachments differ from their initial contents (exact set for a list; none = no attachment; any = at least one)
 *   min_changed_px<k>=<n>   max_changed_px<k>=<n>   (k = 0..3) bounds on the number of pixels of attachment k that differ from the initial contents
 *   image<k>=<file>         expected image of attachment k: PPM P6 (RGB; compared with an 8-bit RGBA/BGRA attachment, alpha ignored) or a .raw file written by LAGFX_REPRO_DRAW_DUMP (same size, bytes compared)
 *   image<k>_tol=<n>        per-channel / per-byte tolerance (default 1: the clear-colour conversion of 0.5 may round either way)       image<k>_max_diff_px=<n>   pixels allowed to differ (default 0) */
#ifndef LAGFX_REPRO_JUDGE_H
#define LAGFX_REPRO_JUDGE_H
#include <stddef.h>

/* Returns 1 = PASS, 0 = FAIL, -1 = the verdict could not be made (bad expectation text, unreadable image...: `reason` says why). `reason` always gets one line (no newline).
 * dump_dir may be NULL when no image key is used. */
int lagfx_repro_judge(const char *report, const char *expect_text, const char *dump_dir, char *reason, size_t reason_n);
/* Writes attachment k of a draw dump as a binary PPM (P6, RGB) - a golden image for image<k>=. 0 = ok, -1 = failed (unsupported format / unreadable dump). */
int lagfx_repro_judge_write_ppm(const char *dump_dir, unsigned k, const char *ppm_path);
#endif
