/*
 * libapplegfx-vulkan — bounded single-worker FIFO for the asynchronous capture writer. Included by arm64_capture.c AND by tests/arm64-capq-unit.c (so the test builds, and can be
 * mutated, without the rest of the library). API: arm64_capture.h (lagfx_cq_*). Needs <pthread.h> <stdlib.h> <string.h> <stdbool.h> <errno.h> <time.h> and arm64_capture.h.
 */
/* ---------------------------------------------------------------- bounded single-worker FIFO ---- */
typedef struct cq_item { struct cq_item *next; void *job; uint64_t bytes; } cq_item_t;
struct lagfx_cq {
    pthread_mutex_t mu; pthread_cond_t cv_work, cv_idle;
    pthread_t th; bool th_ok, stopping, discard;
    cq_item_t *head, *tail;
    uint64_t max_bytes, max_job_bytes, prio_bytes; uint32_t max_jobs, prio_jobs;
    uint64_t bytes_now, jobs_now;   /* reserved + queued + running */
    bool running;
    lagfx_cq_stats_t st;
    lagfx_cq_fn run; void *ctx;
};

static void cq_deadline(struct timespec *ts, uint32_t ms) {
    clock_gettime(CLOCK_MONOTONIC, ts);
    ts->tv_sec += ms / 1000u; ts->tv_nsec += (long)(ms % 1000u) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
}

static void *cq_main(void *arg) {
    lagfx_cq_t *q = arg;
    pthread_mutex_lock(&q->mu);
    for (;;) {
        while (!q->head && !q->stopping) pthread_cond_wait(&q->cv_work, &q->mu);
        if (!q->head) break;   /* stopping and empty */
        cq_item_t *it = q->head;
        q->head = it->next; if (!q->head) q->tail = NULL;
        const bool disc = q->discard;
        q->running = true;
        pthread_mutex_unlock(&q->mu);
        q->run(it->job, q->ctx, disc);
        pthread_mutex_lock(&q->mu);
        q->running = false;
        q->bytes_now -= it->bytes; q->jobs_now--;
        if (disc) q->st.discarded++; else q->st.done++;
        free(it);
        if (!q->jobs_now) pthread_cond_broadcast(&q->cv_idle);
    }
    pthread_mutex_unlock(&q->mu);
    return NULL;
}

lagfx_cq_t *lagfx_cq_new(uint64_t max_bytes, uint32_t max_jobs, lagfx_cq_fn run, void *ctx) {
    if (!run) return NULL;
    lagfx_cq_t *q = calloc(1, sizeof *q);
    if (!q) return NULL;
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_mutex_init(&q->mu, NULL); pthread_cond_init(&q->cv_work, &ca); pthread_cond_init(&q->cv_idle, &ca);
    pthread_condattr_destroy(&ca);
    q->max_bytes = max_bytes, q->max_jobs = max_jobs, q->run = run, q->ctx = ctx;
    if (pthread_create(&q->th, NULL, cq_main, q) != 0) { free(q); return NULL; }
    q->th_ok = true;
    return q;
}

void lagfx_cq_set_max_job_bytes(lagfx_cq_t *q, uint64_t m) { if (!q) return; pthread_mutex_lock(&q->mu); q->max_job_bytes = m; pthread_mutex_unlock(&q->mu); }

lagfx_cq_rc_t lagfx_cq_reserve(lagfx_cq_t *q, uint64_t bytes) {
    if (!q) return LAGFX_CQ_E_STOPPED;
    lagfx_cq_rc_t rc = LAGFX_CQ_OK;
    pthread_mutex_lock(&q->mu);
    if (q->stopping) rc = LAGFX_CQ_E_STOPPED, q->st.drop_stopped++;
    else if (q->max_job_bytes && bytes > q->max_job_bytes) rc = LAGFX_CQ_E_EXEC, q->st.drop_exec++;
    else if (q->jobs_now + 1 > q->max_jobs) rc = LAGFX_CQ_E_JOBS, q->st.drop_jobs++;
    else if (bytes > q->max_bytes || q->bytes_now > q->max_bytes - bytes) rc = LAGFX_CQ_E_BYTES, q->st.drop_bytes++;
    else {
        q->bytes_now += bytes, q->jobs_now++;
        if (q->bytes_now > q->st.bytes_max) q->st.bytes_max = q->bytes_now;
        if (q->jobs_now > q->st.jobs_max) q->st.jobs_max = q->jobs_now;
    }
    pthread_mutex_unlock(&q->mu);
    return rc;
}

void lagfx_cq_set_priority_reserve(lagfx_cq_t *q, uint64_t eb, uint32_t ej) { if (!q) return; pthread_mutex_lock(&q->mu); q->prio_bytes = eb, q->prio_jobs = ej; pthread_mutex_unlock(&q->mu); }

lagfx_cq_rc_t lagfx_cq_reserve_prio(lagfx_cq_t *q, uint64_t bytes) {
    if (!q) return LAGFX_CQ_E_STOPPED;
    lagfx_cq_rc_t rc = LAGFX_CQ_OK;
    pthread_mutex_lock(&q->mu);
    const uint64_t mb = q->max_bytes + q->prio_bytes; const uint32_t mj = q->max_jobs + q->prio_jobs;
    if (q->stopping) rc = LAGFX_CQ_E_STOPPED, q->st.drop_stopped++;
    else if (q->max_job_bytes && bytes > q->max_job_bytes) rc = LAGFX_CQ_E_EXEC, q->st.drop_exec++;
    else if (q->jobs_now + 1 > mj) rc = LAGFX_CQ_E_JOBS, q->st.prio_refused++;
    else if (bytes > mb || q->bytes_now > mb - bytes) rc = LAGFX_CQ_E_BYTES, q->st.prio_refused++;
    else {
        q->bytes_now += bytes, q->jobs_now++; q->st.prio_admitted++;
        if (q->bytes_now > q->st.bytes_max) q->st.bytes_max = q->bytes_now;
        if (q->jobs_now > q->st.jobs_max) q->st.jobs_max = q->jobs_now;
    }
    pthread_mutex_unlock(&q->mu);
    return rc;
}

void lagfx_cq_cancel(lagfx_cq_t *q, uint64_t bytes) {
    if (!q) return;
    pthread_mutex_lock(&q->mu);
    q->bytes_now -= bytes; q->jobs_now--;
    if (!q->jobs_now) pthread_cond_broadcast(&q->cv_idle);
    pthread_mutex_unlock(&q->mu);
}

void lagfx_cq_push(lagfx_cq_t *q, void *job, uint64_t bytes) {
    if (!q) return;
    cq_item_t *it = malloc(sizeof *it);   /* the slot is reserved: a failure here must still run the job (as a discard) so its memory is freed and the counters balance */
    pthread_mutex_lock(&q->mu);
    if (!it) { q->bytes_now -= bytes; q->jobs_now--; q->st.discarded++; pthread_mutex_unlock(&q->mu); q->run(job, q->ctx, true); return; }
    it->next = NULL, it->job = job, it->bytes = bytes;
    if (q->tail) q->tail->next = it; else q->head = it;
    q->tail = it;
    q->st.submitted++;
    pthread_cond_signal(&q->cv_work);
    pthread_mutex_unlock(&q->mu);
}

bool lagfx_cq_flush(lagfx_cq_t *q, uint32_t timeout_ms) {
    if (!q) return true;
    struct timespec dl;
    cq_deadline(&dl, timeout_ms);
    pthread_mutex_lock(&q->mu);
    while (q->jobs_now) { if (!timeout_ms || pthread_cond_timedwait(&q->cv_idle, &q->mu, &dl) == ETIMEDOUT) break; }
    bool idle = q->jobs_now == 0;
    pthread_mutex_unlock(&q->mu);
    return idle;
}

/* SHUTDOWN BOUND: `timeout_ms` bounds only the wait for QUEUED jobs. After it expires the remaining jobs are discarded, but pthread_join() below has NO time limit: a job the
 * worker is already executing (a slow / blocked write, ENOSPC retry) is waited for to its end. So timeout_ms is NOT an absolute upper bound of VM shutdown time. The worker's
 * memory is never freed under it. Open item: make the join bounded (worker-owned cleanup) -- not done; no device / slow-storage test exists. */
uint64_t lagfx_cq_free(lagfx_cq_t *q, uint32_t timeout_ms) {
    if (!q) return 0;
    struct timespec dl;
    cq_deadline(&dl, timeout_ms);
    pthread_mutex_lock(&q->mu);
    q->stopping = true;
    while (q->jobs_now) { if (!timeout_ms || pthread_cond_timedwait(&q->cv_idle, &q->mu, &dl) == ETIMEDOUT) break; }
    q->discard = q->jobs_now != 0;
    pthread_cond_broadcast(&q->cv_work);
    pthread_mutex_unlock(&q->mu);
    pthread_join(q->th, NULL);
    uint64_t d = q->st.discarded;
    pthread_mutex_destroy(&q->mu); pthread_cond_destroy(&q->cv_work); pthread_cond_destroy(&q->cv_idle);
    free(q);
    return d;
}

void lagfx_cq_stats(lagfx_cq_t *q, lagfx_cq_stats_t *o) {
    memset(o, 0, sizeof *o);
    if (!q) return;
    pthread_mutex_lock(&q->mu);
    *o = q->st; o->bytes_now = q->bytes_now, o->jobs_now = q->jobs_now;
    pthread_mutex_unlock(&q->mu);
}

