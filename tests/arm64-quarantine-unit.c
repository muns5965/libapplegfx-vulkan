/* Learned pipeline quarantine (env LAGFX_QUARANTINE_FILE + LAGFX_QUARANTINE_MODE) through the real ARM64 exec path on lavapipe. The driver failures are INJECTED (fence result / test hooks / fake
 * builders): this proves what the library records and applies, NOT that a real driver (Turnip) behaves like the injection.
 *   (1) file unset (even with mode=apply): a device lost during an exec writes nothing, and nothing is skipped afterwards (old behaviour).
 *   (2) device lost (injected VK_ERROR_DEVICE_LOST on the exec's fence) during an exec that drew with pipeline P only: the file gets exactly P's key (vs, fs, desc) with n=1 for this device +
 *       driver + library build; later execs on the lost device add nothing (they prove nothing).
 *   (3) mode apply, a new exec state on the same file: P is not built (its draws are counted skipped), the other pipeline builds and draws; the exec completes.
 *   (4) the same entry for another driverVersion / deviceID / driver name / library build, or as a version-1 line: nothing is skipped.
 *   (4b) descriptor hash: P quarantined for a colour-only pass is NOT skipped in a pass with a depth attachment (same shaders, another attachment set = another VkPipeline), and is skipped
 *       again in the colour-only pass.
 *   (5) a corrupt and an oversized file: nothing is skipped, nothing crashes.
 *   (6) an exec that drew with TWO pipelines when the device was lost: both are recorded as SUSPECTS (n=2). Next run: both are built and drawn (counted quar_suspect_pending). A second loss
 *       under the same run id changes nothing; under ANOTHER run id both qualify and the run after that skips them.
 *   (7) fence not signalled after the bounded wait (PENDING), then the device is latched lost: recorded (why=pending); PENDING that finishes: nothing recorded.
 *   (8) VK_ERROR_DEVICE_LOST from the pipeline compile itself: synchronous (exec thread) and asynchronous (worker thread): that pipeline is recorded (why=compile = strong), a queued build
 *       that was only skipped because of the latch is not; it is skipped on the next run.
 *   (9) a failed exec WITHOUT a lost device (submit failure) records nothing.
 *   (10) modes: mode unset with a file = record, mode=record: an entry that WOULD apply is built and drawn (counted quar_would_skip_pipes) and a new loss is still written; the summary line
 *       and its counters (mode, loaded strong / qualified / pending / ignored, skipped, recorded).
 * Harness: arm64-pipe-async-bound-unit.c / arm64-exec-run-unit.c. SPDX-License-Identifier: MIT */
#define LAGFX_BOUND_AS_HARNESS 1
#include "arm64-pipe-async-bound-unit.c"

#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/command.h"
#include "vulkan/quarantine.h"
#include "vulkan/pipeline_build.h"
#include "protocol/diag.h"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

#define NOINJ 0x7fffffff
static char g_qdir[256], g_qpath[320];
static uint64_t H_VS3, H_VS, H_RED, H_GREEN;   /* SPIR-V hashes: the float3 vertex shader (g_ds), the plain one, the red and the green fragment shader */
static _Atomic int g_b_red, g_b_green;
static lagfx_status_t counting_builder(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {
    if (d->fragment_spv && lagfx_pipeline_spv_hash(d->fragment_spv, d->fragment_spv_bytes) == H_GREEN) atomic_fetch_add(&g_b_green, 1); else atomic_fetch_add(&g_b_red, 1);
    return lagfx_pipeline_build_fallback(dev, d, out, var);
}
static lagfx_status_t lost_builder(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {
    (void)dev; (void)d;
    atomic_fetch_add(&g_calls, 1);
    usleep((useconds_t)atomic_load(&g_delay_ms) * 1000u);
    lagfx_pipe_async_test_vr = VK_ERROR_DEVICE_LOST;
    *out = VK_NULL_HANDLE; if (var) *var = 0;
    return LAGFX_ERR_BACKEND;
}
static void vk_reset(void) {
    lagfx_vk_test_inject_fence_result(NOINJ); lagfx_vk_test_inject_submit_result(NOINJ); lagfx_a64_test_hook = 0;
    vkDeviceWaitIdle(g_dev->vk->device);
    __atomic_store_n(&g_dev->vk->device_lost, false, __ATOMIC_RELEASE);
}
/* The loss is only INJECTED: lavapipe really runs the submitted work. Let it finish before anything it uses is released (on a really lost device nothing runs any more). */
static void inject_off(void) { lagfx_vk_test_inject_fence_result(NOINJ); vkDeviceWaitIdle(g_dev->vk->device); }
static lagfx_quar_dev_t this_dev(void) {
    const struct lagfx_vk_state *vk = g_dev->vk;
    const char *bi = lagfx_build_info();
    lagfx_quar_dev_t d = { vk->phys_props.vendorID, vk->phys_props.deviceID, vk->phys_props.driverVersion, vk->driver_name[0] ? lagfx_pipeline_spv_hash(vk->driver_name, strlen(vk->driver_name)) : 0, lagfx_pipeline_spv_hash(bi, strlen(bi)) };
    return d;
}
/* the file's entries (asserts that EVERY line parses) */
static uint32_t file_entries(lagfx_quar_entry_t *e, uint32_t cap) {
    static char b[70000];
    FILE *f = fopen(g_qpath, "rb"); if (!f) return 0;
    size_t n = fread(b, 1, sizeof b - 1, f); fclose(f);
    uint32_t c = 0;
    for (size_t off = 0; off < n; ) {
        char *nl = memchr(b + off, '\n', n - off);
        assert(nl);                                             /* every line is complete */
        assert(c < cap && lagfx_quar_parse_line(b + off, (size_t)(nl - (b + off)), &e[c]));
        c++; off = (size_t)(nl - b) + 1u;
    }
    return c;
}
static bool is_this_dev(const lagfx_quar_entry_t *e) { lagfx_quar_dev_t d = this_dev(); return e->dev.vendor == d.vendor && e->dev.device == d.device && e->dev.driver_version == d.driver_version && e->dev.driver_name == d.driver_name && e->dev.lib == d.lib; }
static bool key_is(const lagfx_quar_entry_t *e, const lagfx_quar_key_t *k) { return e->key.vs == k->vs && e->key.fs == k->fs && e->key.desc == k->desc; }
static void put_entry(const lagfx_quar_dev_t *d, const lagfx_quar_key_t *k, const char *why, uint32_t cnt, const char *mode) {
    lagfx_quar_entry_t e; memset(&e, 0, sizeof e); e.dev = *d, e.key = *k, e.run = 0x7e57ull, e.n = cnt; snprintf(e.why, sizeof e.why, "%s", why);
    char line[320]; size_t n = lagfx_quar_format_line(line, sizeof line, &e); assert(n);
    FILE *f = fopen(g_qpath, mode); assert(f); assert(fwrite(line, 1, n, f) == n); fclose(f);
}
static void q_env(const char *mode, const char *run) {   /* NULL = unset */
    setenv("LAGFX_QUARANTINE_FILE", g_qpath, 1);
    if (mode) setenv("LAGFX_QUARANTINE_MODE", mode, 1); else unsetenv("LAGFX_QUARANTINE_MODE");
    if (run) setenv("LAGFX_RUN_ID", run, 1); else unsetenv("LAGFX_RUN_ID");
}
static void q_env_off(void) { unsetenv("LAGFX_QUARANTINE_FILE"); unsetenv("LAGFX_QUARANTINE_MODE"); unsetenv("LAGFX_RUN_ID"); }
static lagfx_quar_key_t K_RED, K_GREEN;   /* the keys the library itself wrote for the red / green pipeline in the colour-only pass (learn_keys) */

/* One exec on a fresh exec state: red triangle (REF_PIPE) and / or green triangle (REF_PIPE2) over a blue clear. Synchronous compile (LAGFX_PIPE_ASYNC unset). The protocol is left alive in *pp. */
static lagfx_protocol_t *g_p; static lagfx_task_entry_t *g_t;
static int g_q_depth;   /* q_exec: the pass also has a Depth32Float attachment (another pipeline descriptor for the same shaders) */
static void q_begin(void) {
    setenv("LAGFX_ARM64_EXEC", "1", 1); unsetenv("LAGFX_PIPE_ASYNC"); unsetenv("LAGFX_PIPE_CHAN_HOLD");
    g_p = mk(LAGFX_PROTO_ARM64_VMAPPLE);
    g_t = def_task(g_p, 1);
    build_objects(); build_ds_objects();
    lagfx_a64_exec_set_pipeline_resolver(g_p, resolver, NULL);
    g_ds.on = 1, g_quar_spv = 1;
    atomic_store(&g_b_red, 0); atomic_store(&g_b_green, 0);
    lagfx_pipe_test_sync_builder = counting_builder;
}
static void q_exec(bool red, bool green) {
    static const double blue[4] = { 0, 0, 1, 1 };
    cb_reset();
    if (g_q_depth) cb_pass_ds(REF_TEX, 2, REF_D32, 2, 1.0, 0, 0, 0); else cb_pass(REF_TEX, 2, blue);
    cb_use_vb3();
    if (red) { cb_pipeline(REF_PIPE); cb_draw(0, 3); }
    if (green) { cb_pipeline(REF_PIPE2); cb_draw(0, 3); }
    exec(g_p, 1, cb_finish(), true);
}
static uint32_t q_pixel(void) {
    uint8_t img[RT_W * RT_H * 4]; uint32_t w, h;
    assert(lagfx_a64_exec_readback_texture(g_p, g_t, REF_TEX, img, sizeof img, &w, &h));
    return px(img, 8, 8);
}
static void q_end(void) {
    lagfx_a64_exec_drop_task(g_p, 1); lagfx_a64_exec_free(g_p); free(g_p); g_p = NULL;
    g_ds.on = 0, g_quar_spv = 0; lagfx_pipe_test_sync_builder = NULL;
    vk_reset();
}
#define QR (&g_p->diag2.exec.run)
#define BLUE 0xff0000ffu
/* a clear-only exec first: the targets / buffers exist and are uploaded, so the injected fence result below hits the exec's own fence */
static void q_warm(void) { static const double k[4] = { 0, 0, 0, 1 }; cb_reset(); cb_pass(REF_TEX, 2, k); exec(g_p, 1, cb_finish(), true); assert(QR->submits == 1 && QR->submit_failed == 0); }
/* one "run" that loses the device under an exec drawing the given pipelines; returns the lines the file has afterwards */
static uint32_t q_lose(bool red, bool green, lagfx_quar_entry_t *e, uint32_t cap) {
    q_begin(); q_warm();
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);
    q_exec(red, green);
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk) && QR->submit_failed == 1 && QR->quar_skip_draws == 0);
    const uint32_t n = file_entries(e, cap);
    q_end();
    return n;
}
/* the library's own keys: one recording run that loses the device under red + green */
static void learn_keys(void) {
    lagfx_quar_entry_t e[4];
    q_env(NULL, "learn"); unlink(g_qpath);
    assert(q_lose(true, true, e, 4) == 2);
    for (int i = 0; i < 2; i++) { assert(is_this_dev(&e[i]) && e[i].key.vs == H_VS3 && e[i].key.desc && e[i].n == 2u && !strcmp(e[i].why, "exec")); if (e[i].key.fs == H_RED) K_RED = e[i].key; else K_GREEN = e[i].key; }
    assert(K_RED.fs == H_RED && K_GREEN.fs == H_GREEN);
    assert(K_RED.desc == K_GREEN.desc);   /* both pipelines of the harness share one descriptor shape (they differ in the fragment SPIR-V only) */
    unlink(g_qpath); q_env_off();
}

/* (1) */
static void test_env_unset_is_inert(void) {
    q_env_off(); unlink(g_qpath);
    setenv("LAGFX_QUARANTINE_MODE", "apply", 1);                         /* a mode without a file is nothing */
    q_begin(); q_warm();
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);
    q_exec(true, true);
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk) && QR->submit_failed == 1 && QR->draws == 2);
    assert(access(g_qpath, F_OK) != 0);                                  /* nothing written anywhere */
    assert(QR->quar_skip_draws == 0 && QR->quar_skip_pipes == 0 && QR->quar_recorded == 0 && QR->quar_applicable == 0 && QR->quar_mode == 0 && QR->quar_would_skip_pipes == 0 && QR->quar_suspect_pending == 0);
    q_end();
    /* a file that WOULD quarantine both pipelines exists, but the env is unset: both build and draw */
    lagfx_quar_dev_t d = this_dev();
    put_entry(&d, &K_RED, "compile", 1, "wb"); put_entry(&d, &K_GREEN, "compile", 1, "ab");
    struct stat s0; stat(g_qpath, &s0);
    q_begin(); q_exec(true, true);
    assert(QR->draws == 2 && QR->draws_skipped == 0 && QR->quar_skip_draws == 0 && QR->submits == 1 && QR->submit_failed == 0 && QR->quar_mode == 0);
    assert(atomic_load(&g_b_red) == 1 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN);
    q_end();
    struct stat s1; stat(g_qpath, &s1); assert(s0.st_size == s1.st_size);
    q_env("apply", NULL);                                                /* (the same file DOES skip both once the env names it: the entries above are real keys) */
    q_begin(); q_exec(true, true);
    assert(QR->quar_skip_draws == 2 && QR->draws == 0 && atomic_load(&g_b_red) + atomic_load(&g_b_green) == 0);
    q_end();
    unlink(g_qpath); q_env_off();
    puts("PASS: LAGFX_QUARANTINE_FILE unset: a lost device writes nothing; an existing file is neither read nor applied (mode alone is nothing)");
}

/* (2) + (3) + (4) */
static void test_record_then_skip(void) {
    q_env("apply", "run-a"); unlink(g_qpath);
    lagfx_quar_entry_t e[8];
    q_begin(); q_warm();
    q_exec(false, true);                                                 /* the green pipeline runs fine in an EARLIER exec: not evidence */
    assert(QR->submits == 2 && QR->draws == 1 && access(g_qpath, F_OK) != 0);
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);
    q_exec(true, false);                                                 /* P = the red pipeline; the device is lost under this exec */
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk) && QR->submit_failed == 1);
    assert(file_entries(e, 8) == 1 && is_this_dev(&e[0]) && key_is(&e[0], &K_RED) && !strcmp(e[0].why, "exec") && e[0].n == 1u && e[0].run);
    assert(QR->quar_recorded == 1 && QR->quar_mode == 2);
    for (int i = 0; i < 3; i++) q_exec(true, true);                      /* the device stays lost (sticky): these fail, and prove nothing about their pipelines */
    assert(lagfx_vk_device_lost(g_dev->vk) && file_entries(e, 8) == 1);
    assert(QR->quar_skip_draws == 0);                                    /* nothing was skipped in the recording run */
    q_end();

    q_env("apply", "run-b");
    q_begin();                                                           /* "the next run": the same file, a fresh exec state. P was the ONLY pipeline of its failing exec (n=1): it applies */
    q_exec(true, true);
    assert(QR->submits == 1 && QR->submit_failed == 0 && QR->submit_pending == 0);
    assert(QR->quar_skip_draws == 1 && QR->quar_skip_pipes == 1 && QR->draws == 1 && QR->draws_skipped == 1 && QR->no_pipeline == 1 && QR->quar_applicable == 1);
    assert(QR->quar_file_strong == 0 && QR->quar_file_suspect_qualified == 1 && QR->quar_file_suspect_pending == 0 && QR->quar_file_ignored == 0 && QR->quar_suspect_pending == 0);
    assert(atomic_load(&g_b_red) == 0 && atomic_load(&g_b_green) == 1);  /* P was never handed to the builder; the other pipeline was */
    assert(q_pixel() == GREEN && !lagfx_vk_device_lost(g_dev->vk));
    q_exec(true, false); q_exec(true, false);
    assert(QR->quar_skip_draws == 3 && QR->quar_skip_pipes == 1 && atomic_load(&g_b_red) == 0 && QR->submits == 3);   /* stays skipped, counted once as a pipeline */
    assert(q_pixel() == BLUE);                                           /* only the blue clear */
    assert(file_entries(e, 8) == 1);                                     /* applying writes nothing */
    q_end();

    /* (4) the same pipeline with STRONG evidence, but for ANOTHER driver version / device / driver name / library build: a fresh chance */
    for (int m = 0; m < 4; m++) {
        lagfx_quar_dev_t d = this_dev();
        if (m == 0) d.driver_version += 1u; else if (m == 1) d.device ^= 0x10u; else if (m == 2) d.driver_name ^= 1u; else d.lib ^= 1u;
        put_entry(&d, &K_RED, "compile", 1, "wb");
        q_begin(); q_exec(true, true);
        assert(QR->quar_skip_draws == 0 && QR->draws == 2 && atomic_load(&g_b_red) == 1 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN && QR->quar_applicable == 0);
        assert(QR->quar_file_ignored == 1 && QR->quar_file_strong == 0 && QR->quar_would_skip_pipes == 0);
        q_end();
    }
    {   /* a version-1 line (shader pair only) for exactly these shaders on exactly this device: ignored, counted */
        lagfx_quar_dev_t d = this_dev();
        FILE *f = fopen(g_qpath, "wb"); assert(f);
        fprintf(f, "lagfx-quarantine-1 vendor=%08x device=%08x driver_version=%08x driver_name=%016llx vs=%016llx fs=%016llx why=exec\n", d.vendor, d.device, d.driver_version, (unsigned long long)d.driver_name, (unsigned long long)H_VS3, (unsigned long long)H_RED);
        fclose(f);
        q_begin(); q_exec(true, true);
        assert(QR->quar_skip_draws == 0 && QR->draws == 2 && atomic_load(&g_b_red) == 1 && q_pixel() == GREEN && QR->quar_applicable == 0 && QR->quar_file_ignored == 1 && QR->quar_bad_lines == 0);
        q_end();
    }
    unlink(g_qpath); q_env_off();
    puts("PASS: device lost during an exec that drew with P only: P's key (vs, fs, desc, n=1) is written once; mode apply skips P on the next run and builds the others; another driverVersion / device / driver name / library build and a version-1 line do not apply");
}

/* (4b) */
static void test_desc_hash(void) {
    lagfx_quar_dev_t d = this_dev();
    lagfx_quar_entry_t e[8];
    q_env("apply", "run-a");
    put_entry(&d, &K_RED, "compile", 1, "wb");                           /* strong, for the red pipeline of the COLOUR-ONLY pass */
    q_begin();
    g_q_depth = 1;
    q_exec(true, true);                                                  /* the same shaders in a pass with a depth attachment: another VkPipeline, another desc hash */
    assert(QR->quar_skip_draws == 0 && QR->quar_skip_pipes == 0 && QR->draws == 2 && QR->draws_skipped == 0 && atomic_load(&g_b_red) == 1 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN);
    g_q_depth = 0;
    q_exec(true, true);                                                  /* the colour-only pass: this is the quarantined pipeline */
    assert(QR->quar_skip_draws == 1 && QR->quar_skip_pipes == 1 && atomic_load(&g_b_red) == 1 && atomic_load(&g_b_green) == 2 && q_pixel() == GREEN);
    g_q_depth = 1;
    q_exec(true, false);                                                 /* and the depth-pass variant of the same object still draws */
    assert(QR->quar_skip_draws == 1 && QR->draws == 4 && q_pixel() == RED);
    g_q_depth = 0;
    q_end();
    /* what the library records for the depth-pass variant differs from the colour-only key in desc only */
    unlink(g_qpath);
    g_q_depth = 1;
    assert(q_lose(true, false, e, 8) == 1);
    g_q_depth = 0;
    assert(e[0].key.vs == K_RED.vs && e[0].key.fs == K_RED.fs && e[0].key.desc != K_RED.desc && e[0].n == 1u);
    q_begin(); q_exec(true, false);                                      /* ...so the colour-only variant is not skipped by it */
    assert(QR->quar_skip_draws == 0 && QR->draws == 1 && q_pixel() == RED && QR->quar_applicable == 1);
    g_q_depth = 1; q_exec(true, false); g_q_depth = 0;
    assert(QR->quar_skip_draws == 1 && QR->quar_skip_pipes == 1);        /* ...and the depth variant is */
    q_end();
    unlink(g_qpath); q_env_off();
    puts("PASS: the descriptor hash is part of the key: the same shader pair with another attachment set is another pipeline (not skipped), and is recorded under its own desc");
}

/* (5) */
static void test_bad_files(void) {
    q_env("apply", NULL);
    { unsigned char junk[5000]; for (size_t i = 0; i < sizeof junk; i++) junk[i] = (unsigned char)(i * 73u + 11u);
      FILE *f = fopen(g_qpath, "wb"); assert(f); fwrite(junk, 1, sizeof junk, f); fclose(f); }
    q_begin(); q_exec(true, true);
    assert(QR->quar_skip_draws == 0 && QR->draws == 2 && q_pixel() == GREEN);
    q_end();
    { lagfx_quar_dev_t d = this_dev(); put_entry(&d, &K_RED, "compile", 1, "wb");   /* valid lines for THIS device, but far too many bytes: ignored as a whole */
      for (int i = 0; i < 600; i++) put_entry(&d, &K_RED, "compile", 1, "ab"); }
    struct stat s0; stat(g_qpath, &s0); assert((uint64_t)s0.st_size > LAGFX_QUAR_MAX_BYTES);
    q_begin(); q_warm();
    q_exec(true, true);
    assert(QR->quar_skip_draws == 0 && QR->draws == 2 && q_pixel() == GREEN);
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);
    q_exec(true, false);
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk) && QR->quar_recorded == 0);
    q_end();
    struct stat s1; stat(g_qpath, &s1); assert(s0.st_size == s1.st_size);   /* an ignored file is not appended to */
    unlink(g_qpath);
    setenv("LAGFX_QUARANTINE_FILE", g_qdir, 1);                          /* a directory */
    q_begin(); q_warm();
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);
    q_exec(true, false);
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk) && QR->quar_recorded == 0);
    q_end();
    q_env_off();
    puts("PASS: corrupt / oversized / non-regular quarantine file: nothing applied, nothing written, no crash");
}

/* (6) + (9) */
static void test_two_pipelines_and_plain_failure(void) {
    q_env("apply", "run-a"); unlink(g_qpath);
    lagfx_quar_entry_t e[8];
    q_begin(); q_warm();
    lagfx_a64_test_hook = 3;                                             /* (9) the submit fails, the device is NOT lost: no evidence */
    q_exec(true, true);
    assert(QR->submit_failed == 1 && !lagfx_vk_device_lost(g_dev->vk) && access(g_qpath, F_OK) != 0);
    lagfx_a64_test_hook = 5;                                             /* the fence wait fails without a lost device */
    q_exec(true, true);
    assert(QR->submit_failed == 2 && !lagfx_vk_device_lost(g_dev->vk) && access(g_qpath, F_OK) != 0);
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);             /* (6) run A */
    q_exec(true, true);
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk));
    assert(file_entries(e, 8) == 2 && is_this_dev(&e[0]) && is_this_dev(&e[1]) && e[0].n == 2u && e[1].n == 2u && e[0].run == e[1].run && !strcmp(e[0].why, "exec"));
    assert((key_is(&e[0], &K_RED) && key_is(&e[1], &K_GREEN)) || (key_is(&e[0], &K_GREEN) && key_is(&e[1], &K_RED)));
    const uint64_t run_a = e[0].run;
    q_end();

    q_env("apply", "run-a");                                             /* the SAME run id again (one run): two suspects of one exec, one run -> NOT applied */
    q_begin(); q_exec(true, true);
    assert(QR->quar_skip_draws == 0 && QR->quar_skip_pipes == 0 && QR->draws == 2 && QR->draws_skipped == 0 && QR->submits == 1 && atomic_load(&g_b_red) == 1 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN);
    assert(QR->quar_suspect_pending == 2 && QR->quar_file_suspect_pending == 2 && QR->quar_file_suspect_qualified == 0 && QR->quar_applicable == 0);
    q_exec(true, true);
    assert(QR->quar_suspect_pending == 2 && QR->draws == 4);              /* counted once per pipeline, not per draw */
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);             /* the device is lost under them again, still run A: no new line, nothing qualifies */
    q_exec(true, true);
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk) && file_entries(e, 8) == 2 && QR->quar_recorded == 0);
    q_end();

    q_env("apply", "run-b");                                             /* run B: still only suspects of ONE run: built and drawn */
    q_begin(); q_warm(); q_exec(true, true);
    assert(QR->quar_skip_draws == 0 && QR->draws == 2 && atomic_load(&g_b_red) == 1 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN && QR->quar_suspect_pending == 2);
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);             /* ...and run B loses the device under the same two pipelines */
    q_exec(true, true);
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk) && file_entries(e, 8) == 4 && QR->quar_recorded == 2);
    assert(e[2].run == e[3].run && e[2].run != run_a && e[2].n == 2u && e[3].n == 2u);
    assert(QR->quar_file_suspect_qualified == 2 && QR->quar_file_suspect_pending == 0);
    q_end();

    q_env("apply", "run-c");                                             /* run C: both were suspects in 2 separate runs: skipped; the exec itself completes */
    q_begin(); q_exec(true, true);
    assert(QR->quar_skip_draws == 2 && QR->quar_skip_pipes == 2 && QR->draws == 0 && QR->submits == 1 && QR->submit_failed == 0 && atomic_load(&g_b_red) + atomic_load(&g_b_green) == 0);
    assert(q_pixel() == BLUE && QR->quar_suspect_pending == 0 && QR->quar_file_suspect_qualified == 2);
    q_end();
    assert(file_entries(e, 8) == 4);
    unlink(g_qpath); q_env_off();
    puts("PASS: two pipelines in the failing exec are SUSPECTS (n=2): built and drawn on later runs until a second run id records them again, then skipped; a failed exec without a lost device records nothing");
}

/* (7) */
static void test_pending_then_lost(void) {
    q_env("apply", "run-a"); unlink(g_qpath);
    lagfx_quar_entry_t e[8];
    q_begin(); q_warm();
    lagfx_a64_test_hook = 7;                                             /* the bounded wait ends without the fence: PENDING */
    q_exec(true, false);
    assert(lagfx_a64_test_hook == 10 && lagfx_a64_res_is_pending(g_p) && QR->submit_pending == 1 && access(g_qpath, F_OK) != 0);
    assert(lagfx_a64_exec_poll(g_p) == 1 && access(g_qpath, F_OK) != 0); /* still running: nothing is known yet */
    lagfx_a64_test_hook = 0;
    for (int i = 0; i < 2000 && lagfx_a64_exec_poll(g_p); i++) usleep(2000);
    assert(lagfx_a64_exec_poll(g_p) == 0 && access(g_qpath, F_OK) != 0); /* it finished: no entry */
    lagfx_vk_mark_device_lost(g_dev->vk);                                /* a LATER loss (no exec in flight) must not blame the finished exec */
    assert(lagfx_a64_exec_poll(g_p) == 0 && access(g_qpath, F_OK) != 0);
    q_end();

    q_begin(); q_warm();
    lagfx_a64_test_hook = 7;
    q_exec(true, false);
    assert(lagfx_a64_test_hook == 10 && lagfx_a64_res_is_pending(g_p) && access(g_qpath, F_OK) != 0);
    lagfx_vk_mark_device_lost(g_dev->vk);                                /* what lagfx_vk_retire_fence does when the fence never signals (and what VK_ERROR_DEVICE_LOST does) */
    (void)lagfx_a64_exec_poll(g_p);
    assert(file_entries(e, 8) == 1 && is_this_dev(&e[0]) && key_is(&e[0], &K_RED) && !strcmp(e[0].why, "pending") && e[0].n == 1u);
    (void)lagfx_a64_exec_poll(g_p);
    assert(file_entries(e, 8) == 1);                                     /* once */
    lagfx_a64_test_hook = 0;
    q_end();
    unlink(g_qpath); q_env_off();
    puts("PASS: fence not signalled (PENDING) then device latched lost: the exec's pipeline is recorded (why=pending, n=1); a PENDING exec that finishes records nothing");
}

static _Atomic int g_fail_vr, g_fail_calls_left;   /* vr to report; number of calls that still fail (-1: all) */
static lagfx_status_t vr_builder(VkDevice dev, const lagfx_pipeline_desc_t *d, VkPipeline *out, uint32_t *var) {
    atomic_fetch_add(&g_calls, 1);
    int left = atomic_load(&g_fail_calls_left);
    if (left != 0) {
        if (left > 0) atomic_fetch_sub(&g_fail_calls_left, 1);
        lagfx_pipe_async_test_vr = atomic_load(&g_fail_vr);
        *out = VK_NULL_HANDLE; if (var) *var = 0;
        return LAGFX_ERR_BACKEND;
    }
    return lagfx_pipeline_build_fallback(dev, d, out, var);
}
/* the policy per VkResult: a memory shortage is retried (bounded), anything else is cached at once */
static void test_vkresult_policy(void) {
    q_env_off();
    /* OUT_OF_HOST_MEMORY twice, then the driver recovers: the third exec draws */
    q_begin(); q_warm();
    atomic_store(&g_calls, 0); atomic_store(&g_fail_vr, VK_ERROR_OUT_OF_HOST_MEMORY); atomic_store(&g_fail_calls_left, 2);
    lagfx_pipe_test_sync_builder = vr_builder;
    q_exec(true, false); assert(atomic_load(&g_calls) == 1 && q_pixel() == BLUE && g_p->diag2.exec.pipe.pipe_build_transient == 1);
    q_exec(true, false); assert(atomic_load(&g_calls) == 2 && q_pixel() == BLUE && g_p->diag2.exec.pipe.pipe_build_transient == 2);
    q_exec(true, false); assert(atomic_load(&g_calls) == 3 && q_pixel() != BLUE && g_p->diag2.exec.pipe.pipe_build_transient == 2);   /* built: the shortage was not a verdict */
    q_exec(true, false); assert(atomic_load(&g_calls) == 3);                                                                         /* and now it is cached as a built pipeline */
    q_end();
    /* OUT_OF_DEVICE_MEMORY for good: 3 retries, then the failure is cached (no 5th compile) */
    q_begin(); q_warm();
    atomic_store(&g_calls, 0); atomic_store(&g_fail_vr, VK_ERROR_OUT_OF_DEVICE_MEMORY); atomic_store(&g_fail_calls_left, -1);
    lagfx_pipe_test_sync_builder = vr_builder;
    for (int i = 0; i < 8; i++) q_exec(true, false);
    assert(atomic_load(&g_calls) == 4 && g_p->diag2.exec.pipe.pipe_build_transient == 3 && g_p->diag2.exec.pipe.pipe_build_transient_gaveup == 1 && q_pixel() == BLUE);
    q_end();
    /* UNKNOWN (-13): cached at once: one compile, no retry */
    q_begin(); q_warm();
    atomic_store(&g_calls, 0); atomic_store(&g_fail_vr, VK_ERROR_UNKNOWN); atomic_store(&g_fail_calls_left, -1);
    lagfx_pipe_test_sync_builder = vr_builder;
    for (int i = 0; i < 5; i++) q_exec(true, false);
    assert(atomic_load(&g_calls) == 1 && g_p->diag2.exec.pipe.pipe_build_transient == 0 && q_pixel() == BLUE);
    q_end();
    atomic_store(&g_fail_calls_left, 0);
    puts("PASS: pipeline build failure policy per VkResult: memory shortage retried (bounded, then cached), UNKNOWN cached at once");
}

/* (8) */
static void test_lost_in_compile(void) {
    q_env("apply", "run-a"); unlink(g_qpath);
    lagfx_quar_entry_t e[8];
    /* synchronous compile on the exec thread */
    q_begin(); q_warm();
    arm(0, 0); lagfx_pipe_test_sync_builder = lost_builder;
    q_exec(true, true);                                                  /* red's compile loses the device; green is never compiled (latch) and is NOT recorded */
    assert(lagfx_vk_device_lost(g_dev->vk) && atomic_load(&g_calls) == 1);
    assert(file_entries(e, 8) == 1 && is_this_dev(&e[0]) && key_is(&e[0], &K_RED) && !strcmp(e[0].why, "compile") && e[0].n == 1u);
    q_end();
    q_begin(); q_exec(true, true);                                       /* strong: applies at once (same run id or not) */
    assert(QR->quar_skip_draws == 1 && atomic_load(&g_b_red) == 0 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN && QR->quar_file_strong == 1 && QR->quar_file_suspect_qualified == 0);
    q_end();
    unlink(g_qpath);

    /* asynchronous compile on a worker thread (the bound harness: REF_PIPE = plain vertex shader + red fragment shader) */
    setenv("LAGFX_PIPE_CHAN_HOLD", "1", 1);
    lagfx_task_entry_t *t; lagfx_protocol_t *p = start(200, 0, &t);
    g_quar_spv = 1;
    lagfx_pipe_async_test_builder = lost_builder;
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 1);
    assert((p->a64_pipe_wait_mask & CH1) && !lagfx_vk_device_lost(g_dev->vk) && access(g_qpath, F_OK) != 0);
    timer_until_idle(p, 10000);
    assert(lagfx_vk_device_lost(g_dev->vk) && atomic_load(&g_calls) == 1);
    assert(file_entries(e, 8) == 1 && is_this_dev(&e[0]) && e[0].key.vs == H_VS && e[0].key.fs == H_RED && e[0].key.desc && !strcmp(e[0].why, "compile") && e[0].n == 1u);
    for (int i = 0; i < 3; i++) draw_ch(p, 1, 2, 2, (double[4]){1, 0, 0, 1}, 1);
    assert(file_entries(e, 8) == 1 && atomic_load(&g_calls) == 1);
    finish(p);
    vk_reset();
    /* next run, async: the pipeline is not requested from the workers at all (the worker hashed the same descriptor the exec thread asks about) */
    lagfx_pipe_async_test_builder = slow_builder;
    p = start(0, 0, &t);
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 2);
    timer_until_idle(p, 10000);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    assert(ring_empty(1) && atomic_load(&g_calls) == 0 && R->quar_skip_draws == 2 && R->quar_skip_pipes == 1 && R->submits == 1 && R->submit_failed == 0 && lagfx_a64_exec_pipe_inflight(p) == 0);
    finish(p);
    g_quar_spv = 0; lagfx_pipe_async_test_builder = NULL; unsetenv("LAGFX_PIPE_CHAN_HOLD"); unsetenv("LAGFX_PIPE_ASYNC");
    vk_reset();
    unlink(g_qpath); q_env_off();
    puts("PASS: VK_ERROR_DEVICE_LOST from the compile (exec thread and worker thread): that pipeline is recorded (why=compile, strong) and skipped on the next run; pipelines only refused by the latch are not recorded");
}

/* (10) */
static char *final_summary(void) {   /* lagfx_diag_final's stderr, captured */
    static char b[65536];
    char tmp[400]; snprintf(tmp, sizeof tmp, "%s/stderr.txt", g_qdir);
    fflush(stderr);
    int saved = dup(2), fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600); assert(saved >= 0 && fd >= 0);
    dup2(fd, 2); close(fd);
    lagfx_diag_final(g_p);
    fflush(stderr); dup2(saved, 2); close(saved);
    FILE *f = fopen(tmp, "rb"); assert(f); size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0; unlink(tmp);
    char *l = strstr(b, "g7-quarantine: mode=");
    if (l) { char *nl = strchr(l, '\n'); if (nl) *nl = 0; fprintf(stderr, "%s\n", l); }
    return l;
}
static void test_modes_and_summary(void) {
    lagfx_quar_dev_t d = this_dev(), other = this_dev();
    lagfx_quar_entry_t e[8];
    other.driver_version += 7u;
    for (int m = 0; m < 2; m++) {                                        /* m 0: mode unset with a file (= record); m 1: mode=record */
        q_env(m ? "record" : NULL, "run-r");
        put_entry(&d, &K_RED, "compile", 1, "wb");                       /* strong for red: mode apply would skip it */
        q_begin(); q_warm(); q_exec(true, true);
        assert(QR->quar_mode == 1 && QR->quar_skip_draws == 0 && QR->quar_skip_pipes == 0 && QR->draws == 2 && QR->draws_skipped == 0 && atomic_load(&g_b_red) == 1 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN);
        assert(QR->quar_would_skip_pipes == 1 && QR->quar_file_strong == 1 && QR->quar_applicable == 1);
        q_exec(true, true);
        assert(QR->quar_would_skip_pipes == 1 && QR->draws == 4);         /* once per pipeline */
        lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);         /* record mode still WRITES: the device is lost under green alone */
        q_exec(false, true);
        inject_off();
        assert(lagfx_vk_device_lost(g_dev->vk) && file_entries(e, 8) == 2 && key_is(&e[1], &K_GREEN) && e[1].n == 1u && QR->quar_recorded == 1 && QR->quar_skip_draws == 0);
        char *l = final_summary();
        assert(l && strstr(l, "mode=record loaded[strong=1 suspect_qualified=1 suspect_pending=0 ignored_old_or_other_device=0 unparsable=0] this_run[pipelines_skipped=0 draws_skipped=0 would_skip_pipelines=1 suspect_pending_pipelines_drawn=0 recorded=1]"));
        q_end();
    }
    /* mode apply over a file with one of everything: strong red, a pending suspect green (n=3, one run), another device's entry, an old-format line, a garbage line */
    q_env("apply", "run-s");
    put_entry(&d, &K_RED, "compile", 1, "wb"); put_entry(&d, &K_GREEN, "exec", 3, "ab"); put_entry(&other, &K_GREEN, "compile", 1, "ab");
    { FILE *f = fopen(g_qpath, "ab"); assert(f); fputs("lagfx-quarantine-1 vendor=00000001 device=00000002 driver_version=00000003 driver_name=0000000000000004 vs=0000000000000005 fs=0000000000000006 why=exec\nnot a line\n", f); fclose(f); }
    q_begin(); q_exec(true, true); q_exec(true, true);
    assert(QR->quar_mode == 2 && QR->quar_skip_draws == 2 && QR->quar_skip_pipes == 1 && QR->draws == 2 && atomic_load(&g_b_red) == 0 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN);
    assert(QR->quar_file_strong == 1 && QR->quar_file_suspect_qualified == 0 && QR->quar_file_suspect_pending == 1 && QR->quar_file_ignored == 2 && QR->quar_bad_lines == 1 && QR->quar_suspect_pending == 1 && QR->quar_recorded == 0 && QR->quar_would_skip_pipes == 0);
    char *l = final_summary();
    assert(l && strstr(l, "mode=apply loaded[strong=1 suspect_qualified=0 suspect_pending=1 ignored_old_or_other_device=2 unparsable=1] this_run[pipelines_skipped=1 draws_skipped=2 would_skip_pipelines=0 suspect_pending_pipelines_drawn=1 recorded=0]"));
    q_end();
    unlink(g_qpath); q_env_off();
    puts("PASS: mode unset with a file = record, mode=record: nothing is skipped (would-skip counted) and losses are still written; mode=apply skips; the g7-quarantine summary shows mode / loaded strong, qualified, pending, ignored / skipped / recorded");
}

int main(void) {
    lagfx_test_validation_allow("Undefined-Value-ShaderOutputNotConsumed");
    g_mem = calloc(1, MEM_SIZE);
    g_dev = make_device();
    assert(g_dev);
    if (!(g_dev->vk && g_dev->vk->initialized)) { puts("SKIP: no Vulkan device"); lagfx_device_free(g_dev); free(g_mem); return 77; }
    snprintf(g_qdir, sizeof g_qdir, "/tmp/lagfx-quar-exec-XXXXXX");
    assert(mkdtemp(g_qdir));
    snprintf(g_qpath, sizeof g_qpath, "%s/quarantine.txt", g_qdir);
    H_VS3 = lagfx_pipeline_spv_hash(k_vs3_spv, sizeof k_vs3_spv), H_VS = lagfx_pipeline_spv_hash(k_vs_spv, sizeof k_vs_spv);
    H_RED = lagfx_pipeline_spv_hash(k_fs_spv, sizeof k_fs_spv), H_GREEN = lagfx_pipeline_spv_hash(k_fs_green_spv, sizeof k_fs_green_spv);
    assert(H_RED != H_GREEN && H_VS != H_VS3);
    vk_reset();
    q_env_off();
    learn_keys();
    RUN_TEST(test_env_unset_is_inert);
    RUN_TEST(test_record_then_skip);
    RUN_TEST(test_desc_hash);
    RUN_TEST(test_bad_files);
    RUN_TEST(test_two_pipelines_and_plain_failure);
    RUN_TEST(test_pending_then_lost);
    RUN_TEST(test_lost_in_compile);
    RUN_TEST(test_vkresult_policy);
    RUN_TEST(test_modes_and_summary);
    unlink(g_qpath); rmdir(g_qdir);
    vk_reset();
    if (g_vs) vkDestroyShaderModule(g_dev->vk->device, g_vs, NULL);
    if (g_fs) vkDestroyShaderModule(g_dev->vk->device, g_fs, NULL);
    lagfx_device_free(g_dev);
    free(g_mem);
    return 0;
}
#else
int main(void) { puts("SKIP: built without Vulkan"); return 77; }
#endif
