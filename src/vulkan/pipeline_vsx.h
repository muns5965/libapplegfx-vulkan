/* SPDX-License-Identifier: MIT */
/*
 * libapplegfx-vulkan - the VERTEX-INTERFACE controlled-variable rows ("VX" rows) for the Adreno 730 -13 class S (pipeline-repro --vsx). DIAGNOSTIC only: opt-in, every row builds a COPY of the bundle's
 * descriptor with a rewritten COPY of its vertex module (spv_vsx.h) and destroys the pipeline again; nothing here changes what the normal path builds, and the existing matrix / reduction rows are untouched.
 *
 * Data behind it (Y700 run 20261215-081320, docs/y700-0813-mapped-view-and-adreno13.md 2.3): a vertex module that declares exactly TWO Location inputs it never reads failed vkCreateGraphicsPipelines
 * 19 / 19 times (also with a 128-byte stub fragment shader), a module with ONE unread input built 21 / 21 times; the vertex-input STATE (4 attributes {Float4@0, Float2@16, Float2@24, Half4@32}, stride 48)
 * was the same in the failing and in the passing pipelines. Every row below changes ONE factor of the failing base (Locations 0..3 = read v4float, UNREAD v2float, UNREAD v2float, read v4float) and keeps the
 * fragment stage FIXED (the 128-byte stub by default: M11a showed the real vertex stage alone fails; LAGFX_PIPELINE_VSX_FS=real uses the bundle's fragment module instead):
 *
 *   C   controls      VX0 the base as is (expected FAIL on the Y700) · VXC1 stub vertex + the same fragment stage (the pipeline STATE alone; M16)
 *   N   unread COUNT  VXN0 both unread declarations removed (state keeps all 4 attributes; = M22) · VXN1a only the first unread removed · VXN1b only the second removed ·
 *                     VXN3 one MORE unread v2float input declared AND given a state attribute (three unread) · VXN3s one more unread input declared WITHOUT a state attribute
 *   P   POSITION      the two unread inputs move among the four Locations 0..3 (types, offsets, formats and the read inputs' values unchanged): VXPUURR / VXPRRUU / VXPURRU / VXPUR_U / VXPRURU ... ids list the pattern
 *   L   Location NUMBERS  same order, other numbers: VXL4 (4..7) · VXL2 (0,2,4,6) · VXLg13 (0,1,3,4: a gap between the two unread) · VXLg7 (0,1,2,7)
 *   T   TYPE of the unread inputs  VXTf1 both float scalars · VXTmix v2float + float · VXTu2 both uvec2 · VXTi2 both ivec2 (state formats follow the shader)
 *   S   STATE vs SHADER  VXS2 state attributes of the unread inputs removed, shader declarations kept · VXS3 both removed · VXS4 state attributes narrower (R32_SFLOAT) than the vec2 declaration
 *
 * One log line per row: `pipeline-vsx: row=<id> factor=<C|N|P|L|T|S> result=BUILT|FAIL|n/a vk=<n>(<name>) ms=<t> vs=<sha16> in=[<loc>:<f|u|i><n><r|u> ...] state=[<loc>:<fmt>@<off> ...] <what>` and a
 * `pipeline-vsx: summary` line. LAGFX_PIPELINE_VSX_DUMP=<dir> also writes <dir>/<row>.vs.spv and <dir>/manifest.tsv (row, factor, bytes, sha, inputs, state) so every variant can be validated offline (spirv-val) and carried
 * to the device. LAGFX_PIPELINE_VSX_ONLY=<id,id,...> runs only those rows; LAGFX_PIPELINE_VSX_REPEAT=N (1..5) builds each row N times and prints every result (determinism).
 */
#ifndef LIBAPPLEGFX_VULKAN_PIPELINE_VSX_H
#define LIBAPPLEGFX_VULKAN_PIPELINE_VSX_H

#ifdef LAGFX_HAVE_VULKAN
#include "pipeline_build.h"
#include <stdbool.h>
#include <vulkan/vulkan.h>

typedef struct {
    void (*emit)(void *user, const char *line);   /* one log line per call (no newline) */
    void *user;
    int fs_real;                                  /* 1 = keep the bundle's fragment module, else the stub (default) */
    const char *dump_dir;                         /* NULL = env LAGFX_PIPELINE_VSX_DUMP */
    const char *only;                             /* comma list of row ids; NULL = env LAGFX_PIPELINE_VSX_ONLY, else all */
    uint32_t repeat;                              /* builds per row, 0 = env LAGFX_PIPELINE_VSX_REPEAT, else 1 */
    VkResult (*test_override)(void *user, const char *row, VkResult real);   /* TEST SEAM (NULL in production) */
} lagfx_vsx_env_t;

typedef struct { uint32_t rows, built, failed, na; } lagfx_vsx_result_t;

/* d0: the bundle's descriptor with vertex_spv / fragment_spv (+ bytes), entry points and layout set. Builds on `dev` only. */
void lagfx_pipeline_vsx_run(VkDevice dev, const lagfx_pipeline_desc_t *d0, const lagfx_vsx_env_t *env, lagfx_vsx_result_t *res);
#endif
#endif
