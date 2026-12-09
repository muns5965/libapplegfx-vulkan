/* SPDX-License-Identifier: MIT */
/* Asynchronous graphics-pipeline compile: see pipeline_async.h. */
#include "pipeline_async.h"

#ifdef LAGFX_HAVE_VULKAN

#include "../common/log.h"
#include "command.h"
#include "instance.h"
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PA_MAX_ENTRIES 64u
#define PA_MAX_THREADS 4u

lagfx_pipe_async_build_fn lagfx_pipe_async_test_builder;
lagfx_pipe_async_build_fn lagfx_pipe_test_sync_builder;
_Thread_local int32_t lagfx_pipe_async_test_vr;
int32_t lagfx_pipe_build_vr(void) { return lagfx_pipe_async_test_vr ? lagfx_pipe_async_test_vr : lagfx_pipeline_build_last_result(); }

typedef enum { E_QUEUED = 0, E_RUNNING, E_OK, E_FAIL } estate_t;
typedef struct pa_entry {
    struct pa_entry *next;
    const void *owner;
    uint8_t key[LAGFX_PA_KEY_MAX]; size_t klen;
    estate_t st;
    int32_t vr;    /* VkResult of a failed build (0 = none known) */
    bool lost;     /* the build ended with VK_ERROR_DEVICE_LOST / was skipped because the device was latched lost */
    bool orphan;   /* abandoned while RUNNING: the worker destroys the result and unlinks the entry when the build returns */
    lagfx_pipeline_desc_t desc;
    VkPipeline pl; uint32_t variant; uint64_t ns;
} pa_entry_t;

struct lagfx_pipe_async {
    pthread_mutex_t mu;
    pthread_cond_t work, changed;
    VkDevice dev;
    pa_entry_t *head, *tail; uint32_t n;
    pthread_t th[PA_MAX_THREADS]; uint32_t nth, nmax, nexit;
    bool stop, abandoned;
    struct lagfx_vk_state *vk;   /* the latch owner (see lagfx_pipe_async_set_vk), NULL = none */
    lagfx_pipe_async_lost_fn lost_cb; void *lost_ctx;   /* see lagfx_pipe_async_set_lost_cb; called under mu */
    lagfx_pa_stats_t st;
};

static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }

static void abs_deadline(struct timespec *ts, uint32_t ms) {
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000u; ts->tv_nsec += (long)(ms % 1000u) * 1000000l;
    if (ts->tv_nsec >= 1000000000l) { ts->tv_sec++; ts->tv_nsec -= 1000000000l; }
}

bool lagfx_pipe_async_enabled(void) {
    const char *e = getenv("LAGFX_PIPE_ASYNC");
    return e && e[0] == '1' && e[1] == 0;
}

lagfx_pipe_async_t *lagfx_pipe_async_new(VkDevice device, uint32_t workers) {
    lagfx_pipe_async_t *pa = calloc(1, sizeof *pa);
    if (!pa) return NULL;
    if (!workers) { const char *e = getenv("LAGFX_PIPE_WORKERS"); workers = e && *e ? (uint32_t)strtoul(e, NULL, 10) : 2u; }
    if (workers < 1u) workers = 1u;
    if (workers > PA_MAX_THREADS) workers = PA_MAX_THREADS;
    pa->dev = device, pa->nmax = workers;
    pthread_mutex_init(&pa->mu, NULL);
    pthread_cond_init(&pa->work, NULL);
    pthread_cond_init(&pa->changed, NULL);
    return pa;
}

void lagfx_pipe_async_set_vk(lagfx_pipe_async_t *pa, struct lagfx_vk_state *vk) {
    if (!pa) return;
    pthread_mutex_lock(&pa->mu);
    pa->vk = vk;
    pthread_mutex_unlock(&pa->mu);
}
void lagfx_pipe_async_set_lost_cb(lagfx_pipe_async_t *pa, lagfx_pipe_async_lost_fn fn, void *ctx) {
    if (!pa) return;
    pthread_mutex_lock(&pa->mu);
    pa->lost_cb = fn, pa->lost_ctx = ctx;
    pthread_mutex_unlock(&pa->mu);
}
static bool lost_now(const lagfx_pipe_async_t *pa) { return pa->vk && lagfx_vk_device_lost(pa->vk); }

static void entry_unlink(lagfx_pipe_async_t *pa, pa_entry_t *e) {
    pa_entry_t **pp = &pa->head, *prev = NULL;
    while (*pp && *pp != e) prev = *pp, pp = &(*pp)->next;
    if (!*pp) return;
    *pp = e->next;
    if (pa->tail == e) pa->tail = prev;
    pa->n--;
}
static void entry_append(lagfx_pipe_async_t *pa, pa_entry_t *e) {
    e->next = NULL;
    if (pa->tail) pa->tail->next = e; else pa->head = e;
    pa->tail = e; pa->n++;
}
static void entry_destroy(lagfx_pipe_async_t *pa, pa_entry_t *e) {   /* mu NOT needed: e is unlinked */
    if (e->st == E_OK && e->pl && pa->dev) vkDestroyPipeline(pa->dev, e->pl, NULL);
    free(e);
}
static pa_entry_t *find(lagfx_pipe_async_t *pa, const void *owner, const void *key, size_t klen) {
    for (pa_entry_t *e = pa->head; e; e = e->next) if (e->owner == owner && e->klen == klen && !memcmp(e->key, key, klen)) return e;
    return NULL;
}
static uint32_t inflight_locked(const lagfx_pipe_async_t *pa) {
    uint32_t n = 0;
    for (const pa_entry_t *e = pa->head; e; e = e->next) if (e->st == E_QUEUED || e->st == E_RUNNING) n++;
    return n;
}

static void pa_free_struct(lagfx_pipe_async_t *pa) {   /* mu held by the caller, no other user: all threads are gone */
    while (pa->head) { pa_entry_t *e = pa->head; pa->head = e->next; if (!pa->abandoned) entry_destroy(pa, e); else free(e); }
    pthread_mutex_unlock(&pa->mu);
    pthread_mutex_destroy(&pa->mu); pthread_cond_destroy(&pa->work); pthread_cond_destroy(&pa->changed);
    free(pa);
}

static void *worker(void *arg) {
    lagfx_pipe_async_t *pa = arg;
    pthread_mutex_lock(&pa->mu);
    for (;;) {
        pa_entry_t *e = NULL;
        while (!pa->stop) {
            for (e = pa->head; e && e->st != E_QUEUED; e = e->next) {}
            if (e) break;
            pthread_cond_wait(&pa->work, &pa->mu);
        }
        if (pa->stop) break;
        if (lost_now(pa)) {   /* the device is gone: do not hand this build to the driver (20-34 s each on Turnip), report it as FAILED so the channel that waits for it is released */
            e->pl = VK_NULL_HANDLE, e->variant = 0, e->ns = 0, e->lost = true, e->st = E_FAIL;
            pa->st.built_fail++, pa->st.skipped_lost++;
            pthread_cond_broadcast(&pa->changed);
            continue;
        }
        e->st = E_RUNNING;
        lagfx_pipe_async_build_fn fn = lagfx_pipe_async_test_builder ? lagfx_pipe_async_test_builder : lagfx_pipeline_build_fallback;
        VkDevice dev = pa->dev;
        const lagfx_pipeline_desc_t desc = e->desc;   /* the entry may only be touched under mu: build from a copy, publish below */
        pthread_mutex_unlock(&pa->mu);
        VkPipeline pl = VK_NULL_HANDLE; uint32_t var = 0;
        const uint64_t t0 = now_ns();
        lagfx_status_t s = fn(dev, &desc, &pl, &var);
        const uint64_t dt = now_ns() - t0;
        const int32_t fvr = s != LAGFX_OK ? lagfx_pipe_build_vr() : 0;
        const bool devlost = s != LAGFX_OK && fvr == VK_ERROR_DEVICE_LOST;   /* read on THIS thread: the result of the call the thread-local belongs to */
        lagfx_pipe_async_test_vr = 0;
        pthread_mutex_lock(&pa->mu);
        if (devlost && pa->vk && !lagfx_vk_device_lost(pa->vk)) {   /* latch from HERE: the next queued build must not start another compile on a dead device while the exec thread has not looked yet */
            LAGFX_ERR("g7-gpu-lost: the driver answered VK_ERROR_DEVICE_LOST after a %llu ms pipeline compile (worker thread): no GPU work is submitted from now on; queued builds are skipped, commands that need the GPU complete as failed", (unsigned long long)(dt / 1000000ull));
            lagfx_vk_mark_device_lost(pa->vk);
        } else if (devlost && pa->vk) lagfx_vk_mark_device_lost(pa->vk);
        if (devlost && pa->lost_cb) pa->lost_cb(pa->lost_ctx, &desc);   /* evidence for the learned quarantine (arm64_exec_run.c): THIS pipeline was being compiled when the driver lost the device */
        if (e->orphan) {   /* nobody will ask for this result any more (a synchronous build of the same pipeline replaced it): drop it, do not hold a table slot / VkPipeline until the owner dies */
            entry_unlink(pa, e);
            pa->st.dropped++;
            pthread_cond_broadcast(&pa->changed);
            const bool gave_up = pa->abandoned;   /* read under mu: lagfx_pipe_async_free sets it under mu (a read after the unlock below was a data race) */
            pthread_mutex_unlock(&pa->mu);
            if (pl && !gave_up) vkDestroyPipeline(dev, pl, NULL);
            free(e);
            pthread_mutex_lock(&pa->mu);
            continue;
        }
        e->pl = pl, e->variant = var, e->ns = dt, e->lost = devlost, e->vr = fvr;
        if (devlost) pa->st.lost_builds++;
        if (dt > pa->st.max_build_ns) pa->st.max_build_ns = dt;
        if (dt >= 1000000000ull) pa->st.slow_builds++;
        if (s == LAGFX_OK && pl) { e->st = E_OK; pa->st.built_ok++; }
        else {
            if (pl && !pa->abandoned) vkDestroyPipeline(dev, pl, NULL);   /* a failing builder must not return a handle; never leak one */
            e->pl = VK_NULL_HANDLE, e->st = E_FAIL; pa->st.built_fail++;
        }
        pthread_cond_broadcast(&pa->changed);
    }
    pa->nexit++;
    pthread_cond_broadcast(&pa->changed);
    if (pa->abandoned && pa->nexit == pa->nth) { pa_free_struct(pa); return NULL; }   /* the owner gave up joining us: the last one out frees */
    pthread_mutex_unlock(&pa->mu);
    return NULL;
}

lagfx_pa_result_t lagfx_pipe_async_request(lagfx_pipe_async_t *pa, const void *owner, const void *key, size_t klen, const lagfx_pipeline_desc_t *desc,
                                           VkPipeline *out, lagfx_pa_info_t *info) {
    if (!pa || !key || !klen || klen > LAGFX_PA_KEY_MAX || !desc || !out) return LAGFX_PA_REFUSED;
    pthread_mutex_lock(&pa->mu);
    pa_entry_t *e = find(pa, owner, key, klen);
    if (e && e->orphan) { pa->st.refused++; pthread_mutex_unlock(&pa->mu); return LAGFX_PA_REFUSED; }   /* its build is still running but nobody wants it: build synchronously */
    if (e) {
        if (e->st == E_QUEUED || e->st == E_RUNNING) { pa->st.dedup_hits++; pthread_mutex_unlock(&pa->mu); return LAGFX_PA_PENDING; }
        lagfx_pa_result_t r = e->st == E_OK ? LAGFX_PA_READY : LAGFX_PA_FAILED;
        *out = e->pl;
        if (info) info->build_ns = e->ns, info->variant = e->variant, info->device_lost = e->lost, info->vr = e->vr;
        entry_unlink(pa, e);
        pa->st.consumed++;
        pthread_mutex_unlock(&pa->mu);
        free(e);   /* the pipeline now belongs to the caller */
        return r;
    }
    if (pa->stop || pa->n >= PA_MAX_ENTRIES) { pa->st.refused++; pthread_mutex_unlock(&pa->mu); return LAGFX_PA_REFUSED; }
    e = calloc(1, sizeof *e);
    if (!e) { pa->st.refused++; pthread_mutex_unlock(&pa->mu); return LAGFX_PA_REFUSED; }
    e->owner = owner, e->klen = klen, memcpy(e->key, key, klen), e->desc = *desc, e->st = E_QUEUED;
    if (pa->nth < pa->nmax && inflight_locked(pa) >= pa->nth) {   /* every thread busy (or none yet): one more */
        if (pthread_create(&pa->th[pa->nth], NULL, worker, pa) == 0) pa->nth++;
        else if (pa->nth == 0) { free(e); pa->st.refused++; pthread_mutex_unlock(&pa->mu); return LAGFX_PA_REFUSED; }   /* cannot make any worker: synchronous */
    }
    entry_append(pa, e);
    pa->st.requested++;
    pthread_cond_signal(&pa->work);
    pthread_mutex_unlock(&pa->mu);
    return LAGFX_PA_PENDING;
}

lagfx_pa_result_t lagfx_pipe_async_take_finished(lagfx_pipe_async_t *pa, const void *owner, const void *key, size_t klen, VkPipeline *out, lagfx_pa_info_t *info) {
    if (!pa || !key || !klen || klen > LAGFX_PA_KEY_MAX || !out) return LAGFX_PA_REFUSED;
    pthread_mutex_lock(&pa->mu);
    pa_entry_t *e = find(pa, owner, key, klen);
    if (!e || e->orphan) { pthread_mutex_unlock(&pa->mu); return LAGFX_PA_REFUSED; }
    if (e->st == E_QUEUED || e->st == E_RUNNING) { pthread_mutex_unlock(&pa->mu); return LAGFX_PA_PENDING; }
    lagfx_pa_result_t r = e->st == E_OK ? LAGFX_PA_READY : LAGFX_PA_FAILED;
    *out = e->pl;
    if (info) info->build_ns = e->ns, info->variant = e->variant, info->device_lost = e->lost, info->vr = e->vr;
    entry_unlink(pa, e);
    pa->st.consumed++;
    pthread_mutex_unlock(&pa->mu);
    free(e);
    return r;
}

lagfx_pa_result_t lagfx_pipe_async_peek(lagfx_pipe_async_t *pa, const void *owner, const void *key, size_t klen) {
    if (!pa || !key || !klen || klen > LAGFX_PA_KEY_MAX) return LAGFX_PA_REFUSED;
    pthread_mutex_lock(&pa->mu);
    pa_entry_t *e = find(pa, owner, key, klen);
    lagfx_pa_result_t r = !e || e->orphan ? LAGFX_PA_REFUSED : (e->st == E_QUEUED || e->st == E_RUNNING) ? LAGFX_PA_PENDING : e->st == E_OK ? LAGFX_PA_READY : LAGFX_PA_FAILED;
    pthread_mutex_unlock(&pa->mu);
    return r;
}

void lagfx_pipe_async_abandon(lagfx_pipe_async_t *pa, const void *owner, const void *key, size_t klen) {
    if (!pa || !key || !klen || klen > LAGFX_PA_KEY_MAX) return;
    pthread_mutex_lock(&pa->mu);
    pa_entry_t *e = find(pa, owner, key, klen);
    if (e && e->st == E_QUEUED) { entry_unlink(pa, e); pa->st.dropped++; pthread_mutex_unlock(&pa->mu); free(e); return; }
    if (e && e->st == E_RUNNING) e->orphan = true;   /* the entry stays linked while the driver call runs: forget_owner / free still wait for it */
    else if (e) { VkPipeline pl = e->st == E_OK ? e->pl : VK_NULL_HANDLE; entry_unlink(pa, e); pa->st.dropped++; pthread_mutex_unlock(&pa->mu); if (pl && !pa->abandoned) vkDestroyPipeline(pa->dev, pl, NULL); free(e); return; }
    pthread_mutex_unlock(&pa->mu);
}

uint32_t lagfx_pipe_async_inflight(lagfx_pipe_async_t *pa) {
    if (!pa) return 0;
    pthread_mutex_lock(&pa->mu);
    uint32_t n = inflight_locked(pa);
    pthread_mutex_unlock(&pa->mu);
    return n;
}

bool lagfx_pipe_async_wait_idle(lagfx_pipe_async_t *pa, uint32_t ms) {
    if (!pa) return true;
    struct timespec dl; abs_deadline(&dl, ms);
    pthread_mutex_lock(&pa->mu);
    while (inflight_locked(pa) && pthread_cond_timedwait(&pa->changed, &pa->mu, &dl) != ETIMEDOUT) {}
    bool idle = inflight_locked(pa) == 0;
    pthread_mutex_unlock(&pa->mu);
    return idle;
}

bool lagfx_pipe_async_forget_owner(lagfx_pipe_async_t *pa, const void *owner, uint32_t wait_ms) {
    if (!pa) return true;
    struct timespec dl; abs_deadline(&dl, wait_ms);
    pthread_mutex_lock(&pa->mu);
    for (pa_entry_t *e = pa->head, *nx; e; e = nx) {   /* queued: cancel now */
        nx = e->next;
        if (e->owner == owner && e->st == E_QUEUED) { entry_unlink(pa, e); free(e); pa->st.dropped++; }
    }
    for (;;) {
        bool running = false;
        for (pa_entry_t *e = pa->head; e; e = e->next) if (e->owner == owner && e->st == E_RUNNING) running = true;
        if (!running) break;
        if (pthread_cond_timedwait(&pa->changed, &pa->mu, &dl) == ETIMEDOUT) { pthread_mutex_unlock(&pa->mu); return false; }
    }
    pa_entry_t *dead = NULL;
    for (pa_entry_t *e = pa->head, *nx; e; e = nx) {
        nx = e->next;
        if (e->owner == owner) { entry_unlink(pa, e); e->next = dead; dead = e; }
    }
    pthread_mutex_unlock(&pa->mu);
    while (dead) { pa_entry_t *e = dead; dead = e->next; entry_destroy(pa, e); }
    return true;
}

void lagfx_pipe_async_stats(lagfx_pipe_async_t *pa, lagfx_pa_stats_t *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!pa) return;
    pthread_mutex_lock(&pa->mu);
    *out = pa->st;
    pthread_mutex_unlock(&pa->mu);
}

bool lagfx_pipe_async_free(lagfx_pipe_async_t *pa, uint32_t join_ms) {
    if (!pa) return true;
    struct timespec dl; abs_deadline(&dl, join_ms);
    pthread_mutex_lock(&pa->mu);
    pa->stop = true;
    for (pa_entry_t *e = pa->head, *nx; e; e = nx) {   /* cancel everything not started */
        nx = e->next;
        if (e->st == E_QUEUED) { entry_unlink(pa, e); free(e); pa->st.dropped++; }
    }
    pthread_cond_broadcast(&pa->work);
    while (pa->nexit < pa->nth) if (pthread_cond_timedwait(&pa->changed, &pa->mu, &dl) == ETIMEDOUT) break;
    if (pa->nexit < pa->nth) {   /* an uninterruptible driver call is still running: do not wait longer, do not touch the device */
        pa->abandoned = true;
        uint32_t n = pa->nth, running = pa->nth - pa->nexit; pthread_t th[PA_MAX_THREADS]; memcpy(th, pa->th, sizeof th);
        LAGFX_WARN("pipeline-async: %u build(s) still running after %u ms at shutdown: workers detached, state leaked (the driver call cannot be cancelled)", (unsigned)running, (unsigned)join_ms);
        pthread_mutex_unlock(&pa->mu);
        for (uint32_t i = 0; i < n; i++) pthread_detach(th[i]);
        return false;   /* pa belongs to the last exiting worker now: not touched again */
    }
    uint32_t n = pa->nth; pthread_t th[PA_MAX_THREADS]; memcpy(th, pa->th, sizeof th);
    pthread_mutex_unlock(&pa->mu);
    for (uint32_t i = 0; i < n; i++) pthread_join(th[i], NULL);
    pthread_mutex_lock(&pa->mu);
    pa_free_struct(pa);
    return true;
}

#endif /* LAGFX_HAVE_VULKAN */
