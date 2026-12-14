/* Shared by arm64-vertex-step-unit.c / arm64-vertex-mixed-unit.c: capture of an executor draw (LAGFX_ARM64_DUMP_DATA) -> index.txt, then the pipeline-repro replay of that capture (lagfx_replay_load +
 * lagfx_repro_draw, bundle desc = the desc the executor built from) on lavapipe, returning the 16 x 16 colour attachment. The replay draws with a positive-height viewport (Vulkan orientation, no Metal
 * y flip), so its image is the vertical mirror of the executor's. Needs the harness of arm64-exec-run-unit.c. SPDX-License-Identifier: MIT */
#ifndef ARM64_CAPTURE_REPLAY_HELPER_H
#define ARM64_CAPTURE_REPLAY_HELPER_H
#include "protocol/arm64_capture.h"
#include "protocol/arm64_dump.h"
#include "vulkan/pipeline_bundle.h"
#include "vulkan/repro_draw.h"
#include "vulkan/repro_replay.h"
#include <dirent.h>
#include <unistd.h>

static char g_capdir[256];
static void cap_fresh_dir(void) {
    snprintf(g_capdir, sizeof g_capdir, "/tmp/lagfx-capstep-%d-XXXXXX", (int)getpid());
    assert(mkdtemp(g_capdir));
    setenv("LAGFX_ARM64_DUMP_DIR", g_capdir, 1);
    lagfx_a64_dump_reset();
    lagfx_a64_capture_reset();
}
static void cap_on(void) { setenv("LAGFX_ARM64_EXEC", "1", 1); setenv("LAGFX_ARM64_DUMP", "1", 1); setenv("LAGFX_ARM64_DUMP_DATA", "1", 1); }
static void cap_off(void) {
    unsetenv("LAGFX_ARM64_DUMP_DATA"); unsetenv("LAGFX_ARM64_DUMP"); unsetenv("LAGFX_ARM64_DUMP_DIR"); unsetenv("LAGFX_REPRO_DRAW_DUMP");
    lagfx_a64_dump_reset(); lagfx_a64_capture_reset();
}
static void cap_lines_filtered(const char *dir_in, const char *dir_out, const char *const *drop_keys, size_t ndrop) {   /* copies index.txt dropping the named `key=` tokens of cap_draw lines (an OLDER writer's file) */
    char pi[400], po[400]; snprintf(pi, sizeof pi, "%s/index.txt", dir_in), snprintf(po, sizeof po, "%s/index.txt", dir_out);
    FILE *fi = fopen(pi, "r"), *fo = fopen(po, "w"); assert(fi && fo);
    static char l[16384];
    while (fgets(l, sizeof l, fi)) {
        if (strncmp(l, "cap_draw ", 9)) { fputs(l, fo); continue; }
        for (char *t = strtok(l, " \n"); t; t = strtok(NULL, " \n")) {
            bool drop = false;
            for (size_t k = 0; k < ndrop; k++) if (!strncmp(t, drop_keys[k], strlen(drop_keys[k]))) drop = true;
            if (!drop) fprintf(fo, "%s ", t);
        }
        fputc('\n', fo);
    }
    fclose(fi); fclose(fo);
}
static void cap_copy_blobs(const char *from, const char *to) {   /* the .bin files next to index.txt (hard links when possible) */
    DIR *d = opendir(from); assert(d);
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "index.txt")) continue;
        char a[600], b[600]; snprintf(a, sizeof a, "%s/%s", from, e->d_name), snprintf(b, sizeof b, "%s/%s", to, e->d_name);
        if (link(a, b) != 0) { FILE *fi = fopen(a, "rb"), *fo = fopen(b, "wb"); if (fi && fo) { char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof buf, fi)) > 0) fwrite(buf, 1, n, fo); } if (fi) fclose(fi); if (fo) fclose(fo); }
    }
    closedir(d);
}
static void emit_none(void *u, const char *l) { (void)u; (void)l; }
/* Fills *b from the descriptor the executor built the pipeline from (shader bytes as captured). */
static void bundle_from_desc(struct lagfx_vk_state *vk, lagfx_bundle_t *b, const lagfx_pipeline_desc_t *d, const uint32_t *vs, size_t vsb, const uint32_t *fs, size_t fsb, uint32_t pipe_ref) {
    memset(b, 0, sizeof *b);
    b->desc = *d;
    b->desc.vertex_shader = b->desc.fragment_shader = VK_NULL_HANDLE, b->desc.layout = VK_NULL_HANDLE, b->desc.vertex_spv = b->desc.fragment_spv = NULL, b->desc.vertex_spv_bytes = b->desc.fragment_spv_bytes = 0;
    b->desc.color_format = VK_FORMAT_B8G8R8A8_UNORM, b->desc.raster_samples = 1, b->desc.caps_enabled = vk->caps_enabled;
    b->vs_bytes = vsb, b->fs_bytes = fsb;
    b->vs_spv = malloc(vsb), b->fs_spv = malloc(fsb);
    memcpy(b->vs_spv, vs, vsb), memcpy(b->fs_spv, fs, fsb);
    snprintf(b->vs_entry, sizeof b->vs_entry, "main"), snprintf(b->fs_entry, sizeof b->fs_entry, "main");
    b->have_exec = true, b->exec.pipe_ref = pipe_ref;
}
/* Replays the capture in `dir` for bundle `b`: true + the 16x16 BGRA image (rows as drawn, no flip), else *why. */
static bool replay_capture(struct lagfx_vk_state *vk, const lagfx_bundle_t *b, const char *dir, uint8_t *img, char *why, size_t whyn) {
    static lagfx_replay_t rp;
    memset(&rp, 0, sizeof rp);
    if (!lagfx_replay_load(dir, b, -1, &rp) || !rp.ok) { snprintf(why, whyn, "%s", rp.why); lagfx_replay_free(&rp); return false; }
    char dd[] = "/tmp/lagfx-repdump-XXXXXX"; assert(mkdtemp(dd));
    setenv("LAGFX_REPRO_DRAW_DUMP", dd, 1);
    lagfx_repro_draw_io_t io = { .emit = emit_none, .user = NULL, .timeout_ms = 20000, .replay = &rp };
    lagfx_repro_draw_result_t res; memset(&res, 0, sizeof res);
    lagfx_repro_draw(vk, b, vk->empty_layout, VK_NULL_HANDLE, &io, &res);
    unsetenv("LAGFX_REPRO_DRAW_DUMP");
    lagfx_replay_free(&rp);
    if (res.verdict != LAGFX_RD_OK) { snprintf(why, whyn, "repro verdict %d", (int)res.verdict); return false; }
    char path[400]; snprintf(path, sizeof path, "%s/colour0.raw", dd);
    FILE *f = fopen(path, "rb"); assert(f);
    assert(fread(img, 1, 16u * 16u * 4u, f) == 16u * 16u * 4u);
    fclose(f);
    return true;
}
static void flip_rows(const uint8_t *in, uint8_t *out) { for (uint32_t y = 0; y < 16; y++) memcpy(out + y * 64, in + (15 - y) * 64, 64); }
#endif
