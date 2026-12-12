/*
 * libapplegfx-vulkan — ARM64 deferred stamp completion queue. See arm64_completion.h for the contract and the threading rules.
 * SPDX-License-Identifier: MIT
 */
#include "arm64_completion.h"
#include "arm64_hold.h"
#include "arm64_resources.h"
#include "../device.h"
#include "../common/le.h"
#include "../common/log.h"
#include "../vulkan/instance.h"
#include "../vulkan/command.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CQ_SLOTS   LAGFX_MAX_CHANNELS

typedef struct { bool done; lagfx_arm64_gpu_work_t w; } cq_work_t;

struct lagfx_arm64_submit_ctx {
    struct lagfx_arm64_submit_ctx *next;
    uint32_t slot, stamp;
    uint32_t nwork, nbar;
    bool failed;
    uint64_t t0_ns, t_head;   /* t_head: when the entry first reached the head of its channel (the slow / hard limits run from there) */
    bool slow;                /* already counted as slow */
    bool rejected;            /* begun while the GPU was in FAULT: no work may be attached */
    cq_work_t work[LAGFX_A64CQ_MAX_WORK];
    struct { uint32_t slot, stamp; } bar[LAGFX_A64CQ_MAX_BARRIERS];
};

struct lagfx_arm64_cq {
    pthread_mutex_t lock;                 /* recursive; guards everything below */
    bool in_retire;                       /* re-entrancy guard (shell callback -> poll) */
    struct lagfx_arm64_submit_ctx *cur;   /* command being dispatched (drain thread only) */
    struct lagfx_arm64_submit_ctx *head[CQ_SLOTS], *tail[CQ_SLOTS];
    size_t pending;
    uint64_t slow_ns, hard_ns;            /* soft bound (a timeout is "not finished", never a failure); hard limit 0 = off */
    bool fault;                           /* GPU FAULT: nothing can still touch guest memory; no submits, pending stamps completed as failed */
    bool slow_logged;
    lagfx_arm64_cq_stats_t st;
    uint32_t submitted[CQ_SLOTS];         /* last stamp handed over (dispatched) per channel */
    uint32_t barrier_waits[CQ_SLOTS];     /* consecutive holds of the channel's head command */
    uint64_t barrier_pipe_since[CQ_SLOTS]; /* when the channel's current wait began to be exempt (blocker waiting for an async build); 0 = not exempt now */
    uint64_t barrier_pipe_max_ns;         /* bound of that exemption (LAGFX_ARM64_BARRIER_PIPE_MS, default 120000): a build that never ends must not hold a barrier forever */
    uint32_t held, draining;              /* channel bitmasks: head command held by a barrier / currently inside a drain */
    uint32_t retry_limit;
};

#define LAGFX_A64CQ_DEFAULT_HARD_MS 30000ull

static uint64_t now_ns(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

bool lagfx_arm64_cq_enable(lagfx_protocol_t *p) {
    if (!lagfx_protocol_is_valid(p) || !lagfx_proto_arm64(p)) return false;
    if (p->a64cq) return true;
    struct lagfx_arm64_cq *cq = calloc(1, sizeof *cq);
    if (!cq) return false;
    pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&cq->lock, &a); pthread_mutexattr_destroy(&a);
    cq->slow_ns = lagfx_vk_wait_default_ns();
    {   const char *r = getenv("LAGFX_ARM64_BARRIER_RETRIES");
        cq->retry_limit = r && *r ? (uint32_t)strtoul(r, NULL, 10) : 20000u; }   /* Henge: ~20000 retries, then let it through */
    { const char *pm = getenv("LAGFX_ARM64_BARRIER_PIPE_MS");
      cq->barrier_pipe_max_ns = (pm && *pm ? strtoull(pm, NULL, 10) : 120000ull) * 1000000ull; }
    const char *t = getenv("LAGFX_GPU_HARD_TIMEOUT_MS");
    /* DEFAULT ON (30 s). It used to default to 0 = off, so a fence that never signals (no DEVICE_LOST either: observed on Adreno stock drivers) kept the stamp pending forever
     * and the guest waited forever. Now the stamp completes as FAILED after the hard limit; LAGFX_GPU_HARD_TIMEOUT_MS=0 still turns it off explicitly. */
    cq->hard_ns = (t && *t) ? strtoull(t, NULL, 10) * 1000000ull : LAGFX_A64CQ_DEFAULT_HARD_MS * 1000000ull;
    p->a64cq = cq;
    LAGFX_LOG("arm64 completion queue enabled (slow after %llu ms, hard limit %llu ms, 0 = off; default 30000)", (unsigned long long)(cq->slow_ns / 1000000ull), (unsigned long long)(cq->hard_ns / 1000000ull));
    return true;
}

uint64_t lagfx_arm64_cq_hard_limit_ms(lagfx_protocol_t *p) { return lagfx_protocol_is_valid(p) && p->a64cq ? p->a64cq->hard_ns / 1000000ull : 0; }

bool lagfx_arm64_cq_ensure(lagfx_protocol_t *p) {
    if (!lagfx_protocol_is_valid(p) || !lagfx_proto_arm64(p)) return false;
    if (p->a64cq) return true;
    const char *e = getenv("LAGFX_ARM64_EXEC");
    if (!e || e[0] != '1') return false;
    return lagfx_arm64_cq_enable(p);
}

static void work_release(cq_work_t *w) {
    if (w->w.release) w->w.release(w->w.opaque);
    memset(w, 0, sizeof *w);
}

lagfx_arm64_submit_ctx_t *lagfx_arm64_submit_begin(lagfx_protocol_t *p, uint32_t slot, const lagfx_cmd_header_t *hdr) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq || !hdr) return NULL;
    struct lagfx_arm64_cq *cq = p->a64cq;
    lagfx_arm64_submit_ctx_t *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->slot = slot; c->stamp = hdr->stamp; c->t0_ns = now_ns();
    /* barrier slots: {channel, stamp} * arg_count_8b, before the arguments (Henge pvg_lite.c) */
    if (hdr->payload) {
        uint32_t n = hdr->arg_count_8b;
        for (uint32_t k = 0; k < n && (k + 1u) * 8u <= hdr->payload_size; k++) {
            uint32_t bc = lagfx_le32(hdr->payload + 8u * k), bs = lagfx_le32(hdr->payload + 8u * k + 4u);
            if (bc == 0 || bc >= CQ_SLOTS || bc == slot) continue;   /* Henge: only another non-root channel is waited for */
            if (c->nbar < LAGFX_A64CQ_MAX_BARRIERS) { c->bar[c->nbar].slot = bc; c->bar[c->nbar].stamp = bs; c->nbar++; }
        }
    }
    pthread_mutex_lock(&cq->lock);
    c->rejected = cq->fault;
    cq->cur = c;
    pthread_mutex_unlock(&cq->lock);
    return c;
}

lagfx_arm64_submit_ctx_t *lagfx_arm64_submit_current(lagfx_protocol_t *p) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq) return NULL;
    return p->a64cq->cur;
}

bool lagfx_arm64_submit_add_work(lagfx_arm64_submit_ctx_t *ctx, const lagfx_arm64_gpu_work_t *w) {
    if (!w) return false;
    if (!ctx || ctx->rejected || ctx->nwork >= LAGFX_A64CQ_MAX_WORK || !w->wait) {
        if (w->release) w->release(w->opaque);
        return false;
    }
    ctx->work[ctx->nwork].done = false;
    ctx->work[ctx->nwork].w = *w;
    ctx->nwork++;
    return true;
}

void lagfx_arm64_submit_mark_failed(lagfx_arm64_submit_ctx_t *ctx) { if (ctx) ctx->failed = true; }

#ifdef LAGFX_HAVE_VULKAN
typedef struct { struct lagfx_vk_state *vk; VkFence fence; bool owns; VkSemaphore sem; uint64_t value; } vkw_t;

static bool vkw_fence_wait(void *o, uint64_t timeout_ns, bool *failed) {
    vkw_t *w = o;
    VkResult r = lagfx_vk_fence_status_raw(w->vk, w->fence, timeout_ns);
    if (r == VK_SUCCESS) return true;
    if (r == VK_NOT_READY || r == VK_TIMEOUT) return false;
    if (failed) *failed = true;
    return true;
}
static void vkw_fence_release(void *o) {
    vkw_t *w = o;
    if (w->owns && w->fence != VK_NULL_HANDLE) vkDestroyFence(w->vk->device, w->fence, NULL);
    free(w);
}
static bool vkw_sem_wait(void *o, uint64_t timeout_ns, bool *failed) {
    vkw_t *w = o;
    VkResult r;
    if (timeout_ns) {
        VkSemaphoreWaitInfo wi = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &w->sem, .pValues = &w->value };
        r = vkWaitSemaphores(w->vk->device, &wi, timeout_ns);
    } else {
        uint64_t v = 0;
        r = vkGetSemaphoreCounterValue(w->vk->device, w->sem, &v);
        if (r == VK_SUCCESS) r = v >= w->value ? VK_SUCCESS : VK_NOT_READY;
    }
    if (r == VK_SUCCESS) return true;
    if (r == VK_NOT_READY || r == VK_TIMEOUT) return false;
    if (failed) *failed = true;
    return true;
}
static void vkw_sem_release(void *o) { free(o); }

bool lagfx_arm64_submit_add_vk_fence(lagfx_arm64_submit_ctx_t *ctx, struct lagfx_vk_state *vk, VkFence fence, bool owns) {
    if (!vk || fence == VK_NULL_HANDLE) return false;
    vkw_t *w = calloc(1, sizeof *w);
    if (!w) return false;
    w->vk = vk; w->fence = fence; w->owns = owns;
    lagfx_arm64_gpu_work_t gw = { w, vkw_fence_wait, vkw_fence_release };
    return lagfx_arm64_submit_add_work(ctx, &gw);
}
bool lagfx_arm64_submit_add_vk_timeline(lagfx_arm64_submit_ctx_t *ctx, struct lagfx_vk_state *vk, VkSemaphore sem, uint64_t value) {
    if (!vk || sem == VK_NULL_HANDLE || !vk->have_timeline_semaphore) return false;
    vkw_t *w = calloc(1, sizeof *w);
    if (!w) return false;
    w->vk = vk; w->sem = sem; w->value = value;
    lagfx_arm64_gpu_work_t gw = { w, vkw_sem_wait, vkw_sem_release };
    return lagfx_arm64_submit_add_work(ctx, &gw);
}
#endif

static void q_push(struct lagfx_arm64_cq *cq, lagfx_arm64_submit_ctx_t *c) {
    c->next = NULL;
    if (!cq->head[c->slot]) c->t_head = now_ns();   /* it is the head from the start: the slow / hard limits run from now */
    if (cq->tail[c->slot]) cq->tail[c->slot]->next = c; else cq->head[c->slot] = c;
    cq->tail[c->slot] = c;
    cq->pending++;
}

/* A barrier {ch, st} is satisfied unless channel ch still has a queued entry with stamp <= st (the queue is in submission order, so the head says). */
static bool barriers_ok(struct lagfx_arm64_cq *cq, const lagfx_arm64_submit_ctx_t *c) {
    for (uint32_t k = 0; k < c->nbar; k++) {
        const lagfx_arm64_submit_ctx_t *h = cq->head[c->bar[k].slot];
        if (h && (int32_t)(h->stamp - c->bar[k].stamp) <= 0) return false;
    }
    return true;
}

static void enter_fault(struct lagfx_arm64_cq *cq, const char *why) {
    if (cq->fault) return;
    cq->fault = true;
    cq->st.fault = true;
    LAGFX_ERR("arm64 cq: GPU FAULT (%s): pending stamps complete as failed, new exec work is rejected", why);
}

/* true when the entry may complete now; *failed_out says it completes as failed (device lost / FAULT), *leak that unfinished work must not be released. */
static bool entry_ready(struct lagfx_arm64_cq *cq, lagfx_arm64_submit_ctx_t *c, uint64_t now, bool *fault_out, bool *leak) {
    if (cq->fault) { *fault_out = true; return true; }
    bool all = true;
    for (uint32_t i = 0; i < c->nwork; i++) {
        cq_work_t *w = &c->work[i];
        if (!w->w.wait) continue;          /* already released */
        bool f = false;
        if (w->w.wait(w->w.opaque, 0, &f)) {
            if (f) { enter_fault(cq, "device lost / work failed"); *fault_out = true; work_release(w); return true; }
            work_release(w);
        } else all = false;
    }
    if (all && barriers_ok(cq, c)) return true;
    if (!c->t_head) c->t_head = now;
    uint64_t age = now - c->t_head;
    if (cq->hard_ns && age >= cq->hard_ns) {
        cq->st.hard_timeouts++;
        enter_fault(cq, "hard timeout");
        *fault_out = true; *leak = true;   /* the fence may still be in flight: never destroyed */
        return true;
    }
    if (!c->slow && age >= cq->slow_ns) {   /* NOT a failure: the GPU may still be using the memory, so no stamp until it signals */
        c->slow = true; cq->st.slow++;
        if (!cq->slow_logged) { cq->slow_logged = true; LAGFX_WARN("arm64 cq: slot %u stamp 0x%x still pending after %llu ms (slow, kept pending)", c->slot, c->stamp, (unsigned long long)(age / 1000000ull)); }
    }
    return false;
}

static size_t retire_locked(lagfx_protocol_t *p, struct lagfx_arm64_cq *cq) {
    if (cq->in_retire) return 0;
    cq->in_retire = true;
    uint32_t last[CQ_SLOTS]; bool has[CQ_SLOTS]; memset(has, 0, sizeof has);
    size_t n = 0;
    uint64_t now = now_ns();
    bool progress = true;
    while (progress) {
        progress = false;
        for (uint32_t s = 0; s < CQ_SLOTS; s++) {
            for (lagfx_arm64_submit_ctx_t *c; (c = cq->head[s]) != NULL; ) {
                bool fault = false, leak = false;
                if (!entry_ready(cq, c, now, &fault, &leak)) break;
                if (fault) {                 /* completed as failed, counted apart from successes */
                    for (uint32_t i = 0; i < c->nwork; i++) if (c->work[i].w.wait) { if (leak) memset(&c->work[i], 0, sizeof c->work[i]); else work_release(&c->work[i]); }
                    cq->st.fault_completed++;
                } else if (c->failed) cq->st.failed_pre++;
                else cq->st.ok++;
                cq->head[s] = c->next; if (!c->next) cq->tail[s] = NULL;
                cq->pending--;
                last[s] = c->stamp; has[s] = true; n++; progress = true;
                free(c);
            }
        }
    }
    for (uint32_t s = 0; s < CQ_SLOTS; s++)
        if (has[s]) lagfx_protocol_complete_stamp_slot_noirq(p, s, last[s]);
    if (n) lagfx_protocol_raise_completion_irq(p);   /* once per batch */
    cq->in_retire = false;
    return n;
}

bool lagfx_arm64_submit_end(lagfx_protocol_t *p, lagfx_arm64_submit_ctx_t *c) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq || !c) return false;
    struct lagfx_arm64_cq *cq = p->a64cq;
    pthread_mutex_lock(&cq->lock);
    if (cq->cur == c) cq->cur = NULL;
    if (c->slot < CQ_SLOTS) cq->submitted[c->slot] = c->stamp;   /* handed over: barriers of other channels may now pass */
    bool immediate = c->slot >= CQ_SLOTS || cq->fault ||
                     (c->nwork == 0 && !cq->head[c->slot] && barriers_ok(cq, c));
    if (immediate) {
        if (c->rejected || cq->fault) cq->st.fault_rejected++;   /* cheap rejection while FAULTed: stamp still completes */
        else if (c->failed) cq->st.failed_pre++;                 /* failure before any submit: completes as failed (as Apple does) */
        else cq->st.ok++;
        lagfx_protocol_complete_stamp_slot(p, c->slot, c->stamp);   /* exactly the pre-queue behaviour */
        free(c);
    } else {
        q_push(cq, c);
    }
    pthread_mutex_unlock(&cq->lock);
    return immediate;
}

void lagfx_arm64_submit_cancel(lagfx_protocol_t *p, lagfx_arm64_submit_ctx_t *c) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq || !c) return;
    pthread_mutex_lock(&p->a64cq->lock);
    if (p->a64cq->cur == c) p->a64cq->cur = NULL;
    pthread_mutex_unlock(&p->a64cq->lock);
    for (uint32_t i = 0; i < c->nwork; i++) if (c->work[i].w.release) c->work[i].w.release(c->work[i].w.opaque);
    free(c);
}

bool lagfx_arm64_submit_dropped(lagfx_protocol_t *p, uint32_t slot, const lagfx_cmd_header_t *hdr) {
    lagfx_arm64_submit_ctx_t *c = lagfx_arm64_submit_begin(p, slot, hdr);
    if (!c) return false;
    c->failed = true;
    c->nbar = 0;   /* a dropped command was not executed: nothing to order against, only the channel's earlier completions */
    return lagfx_arm64_submit_end(p, c);
}

bool lagfx_a64_exec_trylock(lagfx_protocol_t *p) {
    uintptr_t me = (uintptr_t)pthread_self(), cur = atomic_load(&p->a64_exec_owner);
    if (cur == me) { p->a64_exec_depth++; return true; }
    uintptr_t zero = 0;
    if (atomic_compare_exchange_strong(&p->a64_exec_owner, &zero, me)) { p->a64_exec_depth = 1; return true; }
    return false;
}
void lagfx_a64_exec_lock(lagfx_protocol_t *p) {
    if (lagfx_a64_exec_trylock(p)) return;
    const uint64_t lw_t0 = lagfx_hold_now_ns();   /* hold ledger: the spin is time a caller holding the shell's device lock waits for another thread's drain / poll */
    while (!lagfx_a64_exec_trylock(p)) { struct timespec ts = { 0, 50000 }; nanosleep(&ts, NULL); }
    lagfx_api_lock_wait_note(lw_t0);
}
void lagfx_a64_exec_unlock(lagfx_protocol_t *p) { if (p->a64_exec_depth && --p->a64_exec_depth == 0) atomic_store(&p->a64_exec_owner, 0); }

size_t lagfx_arm64_poll_completions_ex(lagfx_protocol_t *p, uint32_t flags, uint32_t *held_out) {
    if (held_out) *held_out = 0;
    if (!lagfx_protocol_is_valid(p)) return 0;
    { struct timespec pts; clock_gettime(CLOCK_MONOTONIC, &pts); __atomic_store_n(&p->diag2.last_poll_ns, (uint64_t)pts.tv_sec * 1000000000ull + (uint64_t)pts.tv_nsec, __ATOMIC_RELAXED); }   /* diagnostics: when was the queue last given a chance to retire */
    if (!lagfx_a64_exec_trylock(p)) return 0;   /* another thread is draining / retiring / tearing down: it polls itself */
    const uint64_t hold_t0 = lagfx_hold_now_ns();
    size_t n = 0;
    if (p->a64cq) {
        struct lagfx_arm64_cq *cq = p->a64cq;
        if (pthread_mutex_trylock(&cq->lock) == 0) {
            n = cq->pending ? retire_locked(p, cq) : 0;
            pthread_mutex_unlock(&cq->lock);
        }
    }
    /* execution hold: commands left in the ring behind an exec that was still running resume HERE, without a new guest doorbell (not from a poll made inside a drain) */
    const bool held_now = p->a64_held_chan_mask || lagfx_arm64_held_channels(p);
    if (held_now && (flags & LAGFX_POLL_NO_REDRIVE)) {
        /* retire-only (the shell's tick holds its device lock): the redrive submits the held command and waits for its fence, so it is left to a caller that may block; reported through held_out */
        if (held_out) *held_out = 1;
    } else if (held_now && p->a64_redrive && !p->a64_drain_depth) {
        p->a64_redrive(p);
        if (p->a64cq && pthread_mutex_trylock(&p->a64cq->lock) == 0) { n += p->a64cq->pending ? retire_locked(p, p->a64cq) : 0; pthread_mutex_unlock(&p->a64cq->lock); }
    }
    if (!p->a64_drain_depth) (void)lagfx_a64_res_present_idle(p);   /* pay the display surfaces still owed to the guest (the last frame before the guest goes quiet); never waits */
    lagfx_hold_note(LAGFX_HOLD_POLL, hold_t0, 0);
    lagfx_a64_exec_unlock(p);
    return n;
}

size_t lagfx_arm64_poll_completions(lagfx_protocol_t *p) { return lagfx_arm64_poll_completions_ex(p, 0, NULL); }

size_t lagfx_arm64_cq_pending(lagfx_protocol_t *p) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq) return 0;
    pthread_mutex_lock(&p->a64cq->lock);
    size_t n = p->a64cq->pending;
    pthread_mutex_unlock(&p->a64cq->lock);
    return n;
}

void lagfx_arm64_cq_stats(lagfx_protocol_t *p, lagfx_arm64_cq_stats_t *out) {
    memset(out, 0, sizeof *out);
    if (lagfx_protocol_is_valid(p) && p->a64cq) {
        pthread_mutex_lock(&p->a64cq->lock);
        *out = p->a64cq->st;
        pthread_mutex_unlock(&p->a64cq->lock);
    }
}

bool lagfx_arm64_gpu_faulted(lagfx_protocol_t *p) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq) return false;
    pthread_mutex_lock(&p->a64cq->lock);
    bool f = p->a64cq->fault;
    pthread_mutex_unlock(&p->a64cq->lock);
    return f;
}

/* tests only: change the hard limit of an enabled queue (the env knob is read once at enable) */
void lagfx_arm64_test_set_hard_ms(lagfx_protocol_t *p, uint64_t ms) { if (lagfx_protocol_is_valid(p) && p->a64cq) p->a64cq->hard_ns = ms * 1000000ull; }

void lagfx_arm64_gpu_fault(lagfx_protocol_t *p, const char *why) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq) return;
    pthread_mutex_lock(&p->a64cq->lock);
    if (!p->a64cq->fault) { p->a64cq->st.hard_timeouts++; enter_fault(p->a64cq, why); }
    pthread_mutex_unlock(&p->a64cq->lock);
}

static void drain_work(cq_work_t *w, uint64_t deadline_ns) {
    if (!w->w.wait) return;
    uint64_t now = now_ns();
    bool f = false;
    uint64_t left = deadline_ns > now ? deadline_ns - now : 0;
    if (!w->w.wait(w->w.opaque, left, &f))
        LAGFX_WARN("arm64 cq: GPU work still unfinished at teardown; releasing anyway");
    work_release(w);
}

void lagfx_arm64_cq_shutdown(lagfx_protocol_t *p, uint32_t timeout_ms) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq) return;
    lagfx_a64_exec_lock(p);   /* no drain / poll runs while the queue is freed */
    if (!p->a64cq) { lagfx_a64_exec_unlock(p); return; }
    struct lagfx_arm64_cq *cq = p->a64cq;
    pthread_mutex_lock(&cq->lock);
    uint64_t deadline = now_ns() + (uint64_t)timeout_ms * 1000000ull;
    size_t dropped = 0;
    for (uint32_t s = 0; s < CQ_SLOTS; s++) {
        for (lagfx_arm64_submit_ctx_t *c = cq->head[s], *nx; c; c = nx) {
            nx = c->next;
            for (uint32_t i = 0; i < c->nwork; i++) drain_work(&c->work[i], deadline);
            free(c); dropped++;
        }
        cq->head[s] = cq->tail[s] = NULL;
    }
    if (cq->cur) { for (uint32_t i = 0; i < cq->cur->nwork; i++) drain_work(&cq->cur->work[i], deadline); free(cq->cur); cq->cur = NULL; }
    if (dropped) LAGFX_WARN("arm64 cq: shutdown with %zu uncompleted command(s); their stamps are not written", dropped);
    p->a64cq = NULL;
    p->a64_pipe_wait_mask = 0;
    p->a64_held_chan_mask = 0;   /* the guest is going away: nothing stays held in its ring */
    pthread_mutex_unlock(&cq->lock);
    pthread_mutex_destroy(&cq->lock);
    free(cq);
    lagfx_a64_exec_unlock(p);
}

/* ---- barriers gate PROCESSING (Henge pvg_lite.c ~930-960): a command carrying {channel, stamp} slots is not processed until that channel has
 * SUBMITTED (dispatched) work up to the stamp (signed compare). Bounded: after retry_limit holds it is let through and counted. ---- */
static uint32_t first_blocker(struct lagfx_arm64_cq *cq, uint32_t slot, const uint8_t *slots, uint32_t n) {
    for (uint32_t k = 0; k < n; k++) {
        uint32_t bc = lagfx_le32(slots + 8u * k), bs = lagfx_le32(slots + 8u * k + 4u);
        if (bc == 0 || bc >= CQ_SLOTS || bc == slot) continue;
        if ((int32_t)(cq->submitted[bc] - bs) < 0) return bc;
    }
    return 0;
}

uint32_t lagfx_arm64_barrier_blocker(lagfx_protocol_t *p, uint32_t slot, const uint8_t *slots, uint32_t n) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq || !slots) return 0;
    pthread_mutex_lock(&p->a64cq->lock);
    uint32_t r = first_blocker(p->a64cq, slot, slots, n);
    pthread_mutex_unlock(&p->a64cq->lock);
    return r;
}

lagfx_barrier_verdict_t lagfx_arm64_barrier_gate(lagfx_protocol_t *p, uint32_t slot, const uint8_t *slots, uint32_t n) {
    if (!lagfx_protocol_is_valid(p) || !p->a64cq || !slots || slot >= CQ_SLOTS) return LAGFX_BARRIER_GO;
    struct lagfx_arm64_cq *cq = p->a64cq;
    pthread_mutex_lock(&cq->lock);
    lagfx_barrier_verdict_t v = LAGFX_BARRIER_GO;
    uint32_t b = first_blocker(cq, slot, slots, n);
    if (!b) { cq->barrier_waits[slot] = 0; cq->barrier_pipe_since[slot] = 0; cq->held &= ~(1u << slot); }
    else if (b < 32u && (p->a64_pipe_wait_mask & (1u << b)) &&
             (cq->barrier_pipe_since[slot] ? now_ns() - cq->barrier_pipe_since[slot] < cq->barrier_pipe_max_ns : (cq->barrier_pipe_since[slot] = now_ns(), true))) {
        /* The blocker's head command is deferred behind a pipeline that is still compiling in the background (async compile). It cannot advance until the build finishes, so waiting
         * here is not a stuck dependency: hold WITHOUT spending the retry budget (the budget counts calls, and the poll can call thousands of times a second; observed: 4 premature
         * timeouts during one 38 s build). A build that never finishes is bounded by the pipeline-async timeout and the GPU hard timeout, not by this counter. */
        cq->held |= 1u << slot; cq->st.barrier_holds++; cq->st.barrier_pipe_holds++; v = LAGFX_BARRIER_HOLD;
    }
    else if (cq->barrier_waits[slot] + 1u < cq->retry_limit) {
        cq->barrier_waits[slot]++; cq->held |= 1u << slot; cq->st.barrier_holds++; v = LAGFX_BARRIER_HOLD;
    } else {
        LAGFX_WARN("arm64 barrier: channel %u gave up waiting for channel %u (submitted 0x%x); letting it through", slot, b, cq->submitted[b]);
        cq->barrier_waits[slot] = 0; cq->barrier_pipe_since[slot] = 0; cq->held &= ~(1u << slot); cq->st.barrier_timeouts++; v = LAGFX_BARRIER_LET_THROUGH;
    }
    pthread_mutex_unlock(&cq->lock);
    return v;
}

void lagfx_arm64_barrier_note_drain(lagfx_protocol_t *p) { if (lagfx_protocol_is_valid(p) && p->a64cq) p->a64cq->st.barrier_drains++; }
uint32_t lagfx_arm64_held_channels(lagfx_protocol_t *p) { return lagfx_protocol_is_valid(p) && p->a64cq ? p->a64cq->held : 0; }
bool lagfx_arm64_chan_enter(lagfx_protocol_t *p, uint32_t ch) {   /* recursion guard for dependency drains */
    if (!lagfx_protocol_is_valid(p) || !p->a64cq || ch >= CQ_SLOTS) return true;
    if (p->a64cq->draining & (1u << ch)) return false;
    p->a64cq->draining |= 1u << ch; return true;
}
void lagfx_arm64_chan_leave(lagfx_protocol_t *p, uint32_t ch) { if (lagfx_protocol_is_valid(p) && p->a64cq && ch < CQ_SLOTS) p->a64cq->draining &= ~(1u << ch); }
