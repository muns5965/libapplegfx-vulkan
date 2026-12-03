/* Learned pipeline quarantine (env LAGFX_QUARANTINE_FILE) through the real ARM64 exec path on lavapipe. The driver failures are INJECTED (fence result / test hooks / fake builders): this proves
 * what the library records and applies, NOT that a real driver (Turnip) behaves like the injection.
 *   (1) env unset: a device lost during an exec writes nothing, and nothing is skipped afterwards (old behaviour).
 *   (2) device lost (injected VK_ERROR_DEVICE_LOST on the exec's fence) during an exec that drew with pipeline P only: the file gets exactly P's key for this device + driver;
 *       later execs on the lost device add nothing (they prove nothing).
 *   (3) a new exec state on the same file: P is not built (its draws are counted skipped), the other pipeline builds and draws; the exec completes.
 *   (4) the same file with another driverVersion / deviceID in the entry: nothing is skipped.
 *   (5) a corrupt and an oversized file: nothing is skipped, nothing crashes.
 *   (6) an exec that drew with TWO pipelines when the device was lost: BOTH are recorded (over-quarantine, by design).
 *   (7) fence not signalled after the bounded wait (PENDING), then the device is latched lost: recorded (why=pending); PENDING that finishes: nothing recorded.
 *   (8) VK_ERROR_DEVICE_LOST from the pipeline compile itself: synchronous (exec thread) and asynchronous (worker thread): that pipeline is recorded (why=compile), a queued build that was
 *       only skipped because of the latch is not.
 *   (9) a failed exec WITHOUT a lost device (submit failure) records nothing.
 * Harness: arm64-pipe-async-bound-unit.c / arm64-exec-run-unit.c. SPDX-License-Identifier: MIT */
#define LAGFX_BOUND_AS_HARNESS 1
#include "arm64-pipe-async-bound-unit.c"

#ifdef LAGFX_HAVE_VULKAN
#include "vulkan/command.h"
#include "vulkan/quarantine.h"
#include "vulkan/pipeline_build.h"
#include "protocol/diag.h"
#include <sys/stat.h>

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
    lagfx_quar_dev_t d = { vk->phys_props.vendorID, vk->phys_props.deviceID, vk->phys_props.driverVersion, vk->driver_name[0] ? lagfx_pipeline_spv_hash(vk->driver_name, strlen(vk->driver_name)) : 0 };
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
static bool is_this_dev(const lagfx_quar_entry_t *e) { lagfx_quar_dev_t d = this_dev(); return !memcmp(&e->dev, &d, sizeof d) || (e->dev.vendor == d.vendor && e->dev.device == d.device && e->dev.driver_version == d.driver_version && e->dev.driver_name == d.driver_name); }
static void put_entry(const lagfx_quar_dev_t *d, uint64_t vs, uint64_t fs, const char *mode) {
    lagfx_quar_entry_t e; memset(&e, 0, sizeof e); e.dev = *d, e.vs = vs, e.fs = fs; snprintf(e.why, sizeof e.why, "exec");
    char line[256]; size_t n = lagfx_quar_format_line(line, sizeof line, &e); assert(n);
    FILE *f = fopen(g_qpath, mode); assert(f); assert(fwrite(line, 1, n, f) == n); fclose(f);
}

/* One exec on a fresh exec state: red triangle (REF_PIPE) and / or green triangle (REF_PIPE2) over a blue clear. Synchronous compile (LAGFX_PIPE_ASYNC unset). The protocol is left alive in *pp. */
static lagfx_protocol_t *g_p; static lagfx_task_entry_t *g_t;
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
    cb_reset(); cb_pass(REF_TEX, 2, blue); cb_use_vb3();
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
/* a clear-only exec first: the targets / buffers exist and are uploaded, so the injected fence result below hits the exec's own fence */
static void q_warm(void) { static const double k[4] = { 0, 0, 0, 1 }; cb_reset(); cb_pass(REF_TEX, 2, k); exec(g_p, 1, cb_finish(), true); assert(QR->submits == 1 && QR->submit_failed == 0); }

/* (1) */
static void test_env_unset_is_inert(void) {
    unsetenv("LAGFX_QUARANTINE_FILE"); unlink(g_qpath);
    put_entry(&(lagfx_quar_dev_t){ 0 }, 0, 0, "wb"); unlink(g_qpath);   /* (the helper works) */
    q_begin(); q_warm();
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);
    q_exec(true, true);
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk) && QR->submit_failed == 1 && QR->draws == 2);
    assert(access(g_qpath, F_OK) != 0);                                  /* nothing written anywhere */
    assert(QR->quar_skip_draws == 0 && QR->quar_skip_pipes == 0 && QR->quar_recorded == 0 && QR->quar_applicable == 0);
    q_end();
    /* a file that WOULD quarantine both pipelines exists, but the env is unset: both build and draw */
    lagfx_quar_dev_t d = this_dev();
    put_entry(&d, H_VS3, H_RED, "wb"); put_entry(&d, H_VS3, H_GREEN, "ab");
    struct stat s0; stat(g_qpath, &s0);
    q_begin(); q_exec(true, true);
    assert(QR->draws == 2 && QR->draws_skipped == 0 && QR->quar_skip_draws == 0 && QR->submits == 1 && QR->submit_failed == 0);
    assert(atomic_load(&g_b_red) == 1 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN);
    q_end();
    struct stat s1; stat(g_qpath, &s1); assert(s0.st_size == s1.st_size);
    unlink(g_qpath);
    puts("PASS: LAGFX_QUARANTINE_FILE unset: a lost device writes nothing; an existing file is neither read nor applied");
}

/* (2) + (3) + (4) */
static void test_record_then_skip(void) {
    setenv("LAGFX_QUARANTINE_FILE", g_qpath, 1); unlink(g_qpath);
    lagfx_quar_entry_t e[8];
    q_begin(); q_warm();
    q_exec(false, true);                                                 /* the green pipeline runs fine in an EARLIER exec: not evidence */
    assert(QR->submits == 2 && QR->draws == 1 && access(g_qpath, F_OK) != 0);
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);
    q_exec(true, false);                                                 /* P = the red pipeline; the device is lost under this exec */
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk) && QR->submit_failed == 1);
    assert(file_entries(e, 8) == 1 && is_this_dev(&e[0]) && e[0].vs == H_VS3 && e[0].fs == H_RED && !strcmp(e[0].why, "exec"));
    assert(QR->quar_recorded == 1);
    for (int i = 0; i < 3; i++) q_exec(true, true);                      /* the device stays lost (sticky): these fail, and prove nothing about their pipelines */
    assert(lagfx_vk_device_lost(g_dev->vk) && file_entries(e, 8) == 1);
    assert(QR->quar_skip_draws == 0);                                    /* nothing was skipped in the recording run */
    q_end();

    q_begin();                                                           /* "the next run": the same file, a fresh exec state */
    q_exec(true, true);
    assert(QR->submits == 1 && QR->submit_failed == 0 && QR->submit_pending == 0);
    assert(QR->quar_skip_draws == 1 && QR->quar_skip_pipes == 1 && QR->draws == 1 && QR->draws_skipped == 1 && QR->no_pipeline == 1 && QR->quar_applicable == 1);
    assert(atomic_load(&g_b_red) == 0 && atomic_load(&g_b_green) == 1);  /* P was never handed to the builder; the other pipeline was */
    assert(q_pixel() == GREEN && !lagfx_vk_device_lost(g_dev->vk));
    q_exec(true, false); q_exec(true, false);
    assert(QR->quar_skip_draws == 3 && QR->quar_skip_pipes == 1 && atomic_load(&g_b_red) == 0 && QR->submits == 3);   /* stays skipped, counted once as a pipeline */
    assert(q_pixel() == 0xff0000ffu);                                    /* only the blue clear */
    lagfx_diag_final(g_p);                                               /* the summary line is printed (not parsed here) */
    assert(file_entries(e, 8) == 1);                                     /* applying writes nothing */
    q_end();

    /* (4) the same pipeline recorded for ANOTHER driver version / device: a fresh chance */
    for (int m = 0; m < 3; m++) {
        lagfx_quar_dev_t d = this_dev();
        if (m == 0) d.driver_version += 1u; else if (m == 1) d.device ^= 0x10u; else d.driver_name ^= 1u;
        put_entry(&d, H_VS3, H_RED, "wb");
        q_begin(); q_exec(true, true);
        assert(QR->quar_skip_draws == 0 && QR->draws == 2 && atomic_load(&g_b_red) == 1 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN && QR->quar_applicable == 0);
        q_end();
    }
    unlink(g_qpath); unsetenv("LAGFX_QUARANTINE_FILE");
    puts("PASS: device lost during an exec that drew with P: P's key is written once; the next run skips P (not built, draws counted) and builds the others; another driverVersion / device / driver name does not apply");
}

/* (5) */
static void test_bad_files(void) {
    setenv("LAGFX_QUARANTINE_FILE", g_qpath, 1);
    { unsigned char junk[5000]; for (size_t i = 0; i < sizeof junk; i++) junk[i] = (unsigned char)(i * 73u + 11u);
      FILE *f = fopen(g_qpath, "wb"); assert(f); fwrite(junk, 1, sizeof junk, f); fclose(f); }
    q_begin(); q_exec(true, true);
    assert(QR->quar_skip_draws == 0 && QR->draws == 2 && q_pixel() == GREEN);
    q_end();
    { lagfx_quar_dev_t d = this_dev(); put_entry(&d, H_VS3, H_RED, "wb");   /* valid lines for THIS device, but far too many bytes: ignored as a whole */
      for (int i = 0; i < 600; i++) put_entry(&d, H_VS3, H_RED, "ab"); }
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
    unsetenv("LAGFX_QUARANTINE_FILE");
    puts("PASS: corrupt / oversized / non-regular quarantine file: nothing applied, nothing written, no crash");
}

/* (6) + (9) */
static void test_two_pipelines_and_plain_failure(void) {
    setenv("LAGFX_QUARANTINE_FILE", g_qpath, 1); unlink(g_qpath);
    lagfx_quar_entry_t e[8];
    q_begin(); q_warm();
    lagfx_a64_test_hook = 3;                                             /* (9) the submit fails, the device is NOT lost: no evidence */
    q_exec(true, true);
    assert(QR->submit_failed == 1 && !lagfx_vk_device_lost(g_dev->vk) && access(g_qpath, F_OK) != 0);
    lagfx_a64_test_hook = 5;                                             /* the fence wait fails without a lost device */
    q_exec(true, true);
    assert(QR->submit_failed == 2 && !lagfx_vk_device_lost(g_dev->vk) && access(g_qpath, F_OK) != 0);
    lagfx_vk_test_inject_fence_result(VK_ERROR_DEVICE_LOST);             /* (6) */
    q_exec(true, true);
    inject_off();
    assert(lagfx_vk_device_lost(g_dev->vk));
    assert(file_entries(e, 8) == 2 && is_this_dev(&e[0]) && is_this_dev(&e[1]) && e[0].vs == H_VS3 && e[1].vs == H_VS3);
    assert((e[0].fs == H_RED && e[1].fs == H_GREEN) || (e[0].fs == H_GREEN && e[1].fs == H_RED));
    q_end();
    q_begin(); q_exec(true, true);                                       /* next run: both are skipped (the stated over-quarantine), the exec itself completes */
    assert(QR->quar_skip_draws == 2 && QR->quar_skip_pipes == 2 && QR->draws == 0 && QR->submits == 1 && QR->submit_failed == 0 && atomic_load(&g_b_red) + atomic_load(&g_b_green) == 0);
    assert(q_pixel() == 0xff0000ffu);
    q_end();
    unlink(g_qpath); unsetenv("LAGFX_QUARANTINE_FILE");
    puts("PASS: an exec that drew with two pipelines when the device was lost records BOTH; a failed exec without a lost device records nothing");
}

/* (7) */
static void test_pending_then_lost(void) {
    setenv("LAGFX_QUARANTINE_FILE", g_qpath, 1); unlink(g_qpath);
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
    assert(file_entries(e, 8) == 1 && is_this_dev(&e[0]) && e[0].vs == H_VS3 && e[0].fs == H_RED && !strcmp(e[0].why, "pending"));
    (void)lagfx_a64_exec_poll(g_p);
    assert(file_entries(e, 8) == 1);                                     /* once */
    lagfx_a64_test_hook = 0;
    q_end();
    unlink(g_qpath); unsetenv("LAGFX_QUARANTINE_FILE");
    puts("PASS: fence not signalled (PENDING) then device latched lost: the exec's pipeline is recorded (why=pending); a PENDING exec that finishes records nothing");
}

/* (8) */
static void test_lost_in_compile(void) {
    setenv("LAGFX_QUARANTINE_FILE", g_qpath, 1); unlink(g_qpath);
    lagfx_quar_entry_t e[8];
    /* synchronous compile on the exec thread */
    q_begin(); q_warm();
    arm(0, 0); lagfx_pipe_test_sync_builder = lost_builder;
    q_exec(true, true);                                                  /* red's compile loses the device; green is never compiled (latch) and is NOT recorded */
    assert(lagfx_vk_device_lost(g_dev->vk) && atomic_load(&g_calls) == 1);
    assert(file_entries(e, 8) == 1 && is_this_dev(&e[0]) && e[0].vs == H_VS3 && e[0].fs == H_RED && !strcmp(e[0].why, "compile"));
    q_end();
    q_begin(); q_exec(true, true);
    assert(QR->quar_skip_draws == 1 && atomic_load(&g_b_red) == 0 && atomic_load(&g_b_green) == 1 && q_pixel() == GREEN);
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
    assert(file_entries(e, 8) == 1 && is_this_dev(&e[0]) && e[0].vs == H_VS && e[0].fs == H_RED && !strcmp(e[0].why, "compile"));
    for (int i = 0; i < 3; i++) draw_ch(p, 1, 2, 2, (double[4]){1, 0, 0, 1}, 1);
    assert(file_entries(e, 8) == 1 && atomic_load(&g_calls) == 1);
    finish(p);
    vk_reset();
    /* next run, async: the pipeline is not requested from the workers at all */
    lagfx_pipe_async_test_builder = slow_builder;
    p = start(0, 0, &t);
    draw_ch(p, 1, 2, 2, (double[4]){0, 1, 0, 1}, 2);
    timer_until_idle(p, 10000);
    __typeof__(p->diag2.exec.run) *R = &p->diag2.exec.run;
    assert(ring_empty(1) && atomic_load(&g_calls) == 0 && R->quar_skip_draws == 2 && R->quar_skip_pipes == 1 && R->submits == 1 && R->submit_failed == 0 && lagfx_a64_exec_pipe_inflight(p) == 0);
    finish(p);
    g_quar_spv = 0; lagfx_pipe_async_test_builder = NULL; unsetenv("LAGFX_PIPE_CHAN_HOLD"); unsetenv("LAGFX_PIPE_ASYNC");
    vk_reset();
    unlink(g_qpath); unsetenv("LAGFX_QUARANTINE_FILE");
    puts("PASS: VK_ERROR_DEVICE_LOST from the compile (exec thread and worker thread): that pipeline is recorded (why=compile) and skipped on the next run; pipelines only refused by the latch are not recorded");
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
    RUN_TEST(test_env_unset_is_inert);
    RUN_TEST(test_record_then_skip);
    RUN_TEST(test_bad_files);
    RUN_TEST(test_two_pipelines_and_plain_failure);
    RUN_TEST(test_pending_then_lost);
    RUN_TEST(test_lost_in_compile);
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
