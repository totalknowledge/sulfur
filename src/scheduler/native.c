#define _POSIX_C_SOURCE 200809L

#include "native_internal.h"

#include "platform/platform_internal.h"
#include <stdatomic.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

struct sulfur_native_pool {
    pthread_t *threads;
    uint32_t thread_count;
    pthread_mutex_t call_mutex;
    pthread_mutex_t mutex;
    pthread_cond_t work_cv;
    pthread_cond_t done_cv;
    uint64_t generation;
    bool shutdown;
    sulfur_native_parallel_fn current_fn;
    void *current_user;
    uint64_t current_total;
    uint32_t current_workers;
    uint32_t active_workers;
    pthread_t job_thread;
    bool job_thread_started, jobs_shutdown;
    sulfur_scheduler_native_job *jobs, *last_job;
};

struct sulfur_scheduler_native_job {
    sulfur_scheduler_native_job *next;
    pthread_mutex_t mutex;
    pthread_cond_t completed;
    atomic_uint references;
    atomic_bool cancelled;
    sulfur_scheduler_native_job_function execute;
    sulfur_scheduler_native_complete_function complete;
    void *user;
    sulfur_scheduler_native_result result;
    bool finishing, done;
};

typedef struct native_pool_worker_arg {
    sulfur_native_pool *pool;
    uint32_t index;
} native_pool_worker_arg;

static _Thread_local bool native_pool_active;
static _Thread_local bool native_job_worker;
static pthread_mutex_t host_workers = PTHREAD_MUTEX_INITIALIZER;

void sulfur_scheduler_host_workers_acquire(void)
{
    pthread_mutex_lock(&host_workers);
}

void sulfur_scheduler_host_workers_release(void)
{
    pthread_mutex_unlock(&host_workers);
}

static void native_pool_run_slice(sulfur_native_parallel_fn fn, void *user, uint64_t total,
                                  uint32_t worker_idx, uint32_t worker_count)
{
    const uint64_t base = total / worker_count;
    const uint64_t rem = total % worker_count;
    const uint64_t begin = (uint64_t)worker_idx * base +
                           (worker_idx < rem ? worker_idx : rem);
    const uint64_t count = base + (worker_idx < rem ? 1U : 0U);
    if (count > 0U) {
        const bool previous = native_pool_active;
        native_pool_active = true;
        fn(user, begin, begin + count, worker_idx);
        native_pool_active = previous;
    }
}

static void *native_pool_worker_main(void *raw)
{
    const native_pool_worker_arg arg = *(const native_pool_worker_arg *)raw;
    free(raw);
    sulfur_native_pool *pool = arg.pool;
    uint64_t seen_gen = 0U;

    for (;;) {
        pthread_mutex_lock(&pool->mutex);
        while (!pool->shutdown && pool->generation == seen_gen) {
            pthread_cond_wait(&pool->work_cv, &pool->mutex);
        }
        if (pool->shutdown) {
            pthread_mutex_unlock(&pool->mutex);
            break;
        }
        seen_gen = pool->generation;
        const sulfur_native_parallel_fn fn = pool->current_fn;
        void *user = pool->current_user;
        const uint64_t total = pool->current_total;
        const uint32_t nworkers = pool->current_workers;
        pthread_mutex_unlock(&pool->mutex);

        if (arg.index < nworkers) {
            native_pool_run_slice(fn, user, total, arg.index, nworkers);
        }

        pthread_mutex_lock(&pool->mutex);
        if (--pool->active_workers == 0U) {
            pthread_cond_signal(&pool->done_cv);
        }
        pthread_mutex_unlock(&pool->mutex);
    }
    return NULL;
}

static void *native_job_worker_main(void *raw)
{
    sulfur_native_pool *pool = raw;
    native_job_worker = true;
    pthread_mutex_lock(&pool->mutex);
    for (;;) {
        while (!pool->jobs_shutdown && pool->jobs == NULL) {
            pthread_cond_wait(&pool->work_cv, &pool->mutex);
        }
        sulfur_scheduler_native_job *job = pool->jobs;
        if (job == NULL) {
            break;
        }
        pool->jobs = job->next;
        if (pool->jobs == NULL) {
            pool->last_job = NULL;
        }
        const bool shutdown = pool->jobs_shutdown;
        pthread_mutex_unlock(&pool->mutex);

        sulfur_scheduler_native_result result = {.status = SULFUR_STATUS_SUCCESS};
        if (shutdown) {
            sulfur_scheduler_native_job_cancel(job);
        }
        if (!sulfur_scheduler_native_job_cancelled(job)) {
            result.status = job->execute(job, job->user);
        }
        pthread_mutex_lock(&job->mutex);
        result.cancelled = sulfur_scheduler_native_job_cancelled(job);
        job->result = result;
        job->finishing = true;
        pthread_mutex_unlock(&job->mutex);
        if (job->complete != NULL) {
            job->complete(job->user, result);
        }
        pthread_mutex_lock(&job->mutex);
        job->done = true;
        pthread_cond_broadcast(&job->completed);
        pthread_mutex_unlock(&job->mutex);
        sulfur_scheduler_native_job_release(job);

        pthread_mutex_lock(&pool->mutex);
    }
    pthread_mutex_unlock(&pool->mutex);
    return NULL;
}

sulfur_native_pool *sulfur_native_pool_create(uint32_t thread_count)
{
    if (thread_count == 0U) {
#ifdef _WIN32
        const long online = (long)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
#else
        const long online = sysconf(_SC_NPROCESSORS_ONLN);
#endif
        thread_count = (online > 0 && online <= SULFUR_SCHEDULER_NATIVE_MAX_WORKERS) ? (uint32_t)online :
            (online > SULFUR_SCHEDULER_NATIVE_MAX_WORKERS ? SULFUR_SCHEDULER_NATIVE_MAX_WORKERS : 1U);
    }
    if (thread_count > SULFUR_SCHEDULER_NATIVE_MAX_WORKERS) {
        thread_count = SULFUR_SCHEDULER_NATIVE_MAX_WORKERS;
    }
    sulfur_native_pool *pool = calloc(1U, sizeof(*pool));
    if (pool == NULL) {
        return NULL;
    }
    pool->thread_count = thread_count;
    if (pthread_mutex_init(&pool->call_mutex, NULL) != 0) {
        free(pool);
        return NULL;
    }
    if (pthread_mutex_init(&pool->mutex, NULL) != 0) {
        pthread_mutex_destroy(&pool->call_mutex);
        free(pool);
        return NULL;
    }
    if (pthread_cond_init(&pool->work_cv, NULL) != 0) {
        pthread_mutex_destroy(&pool->mutex);
        pthread_mutex_destroy(&pool->call_mutex);
        free(pool);
        return NULL;
    }
    if (pthread_cond_init(&pool->done_cv, NULL) != 0) {
        pthread_cond_destroy(&pool->work_cv);
        pthread_mutex_destroy(&pool->mutex);
        pthread_mutex_destroy(&pool->call_mutex);
        free(pool);
        return NULL;
    }
    if (thread_count > 1U) {
        pool->threads = calloc(thread_count - 1U, sizeof(*pool->threads));
        if (pool->threads == NULL) {
            sulfur_native_pool_destroy(pool);
            return NULL;
        }
        for (uint32_t i = 1U; i < thread_count; ++i) {
            native_pool_worker_arg *arg = malloc(sizeof(*arg));
            if (arg == NULL) {
                pool->thread_count = i;
                sulfur_native_pool_destroy(pool);
                return NULL;
            }
            arg->pool = pool;
            arg->index = i;
            if (pthread_create(&pool->threads[i - 1U], NULL, native_pool_worker_main, arg) != 0) {
                free(arg);
                pool->thread_count = i;
                sulfur_native_pool_destroy(pool);
                return NULL;
            }
        }
    }
    return pool;
}

void sulfur_native_pool_destroy(sulfur_native_pool *pool)
{
    if (pool == NULL) {
        return;
    }
    if (pool->job_thread_started) {
        pthread_mutex_lock(&pool->mutex);
        pool->jobs_shutdown = true;
        pthread_cond_broadcast(&pool->work_cv);
        pthread_mutex_unlock(&pool->mutex);
        pthread_join(pool->job_thread, NULL);
    }
    if (pool->threads != NULL) {
        pthread_mutex_lock(&pool->mutex);
        pool->shutdown = true;
        pthread_cond_broadcast(&pool->work_cv);
        pthread_mutex_unlock(&pool->mutex);
        for (uint32_t i = 1U; i < pool->thread_count; ++i) {
            pthread_join(pool->threads[i - 1U], NULL);
        }
        free(pool->threads);
    }
    pthread_cond_destroy(&pool->done_cv);
    pthread_cond_destroy(&pool->work_cv);
    pthread_mutex_destroy(&pool->mutex);
    pthread_mutex_destroy(&pool->call_mutex);
    free(pool);
}

uint32_t sulfur_native_pool_size(const sulfur_native_pool *pool)
{
    return pool != NULL ? pool->thread_count : 1U;
}

uint32_t sulfur_native_pool_parallel_for(sulfur_native_pool *pool,
                                         uint64_t total_items,
                                         uint64_t min_items_per_worker,
                                         sulfur_native_parallel_fn fn,
                                         void *user)
{
    if (fn == NULL || total_items == 0U) {
        return 0U;
    }
    if (min_items_per_worker == 0U) {
        min_items_per_worker = 1U;
    }
    uint32_t workers = pool != NULL ? pool->thread_count : 1U;
    const uint64_t max_useful = 1U + (total_items - 1U) / min_items_per_worker;
    if (max_useful < (uint64_t)workers) {
        workers = (uint32_t)max_useful;
    }
    if (workers <= 1U || native_pool_active) {
        fn(user, 0U, total_items, 0U);
        return 1U;
    }

    if (pthread_mutex_trylock(&host_workers) != 0) {
        fn(user, 0U, total_items, 0U);
        return 1U;
    }
    pthread_mutex_lock(&pool->call_mutex);
    pthread_mutex_lock(&pool->mutex);
    pool->current_fn = fn;
    pool->current_user = user;
    pool->current_total = total_items;
    pool->current_workers = workers;
    pool->active_workers = pool->thread_count - 1U;
    ++pool->generation;
    pthread_cond_broadcast(&pool->work_cv);
    pthread_mutex_unlock(&pool->mutex);

    native_pool_run_slice(fn, user, total_items, 0U, workers);

    pthread_mutex_lock(&pool->mutex);
    while (pool->active_workers > 0U) {
        pthread_cond_wait(&pool->done_cv, &pool->mutex);
    }
    pthread_mutex_unlock(&pool->mutex);
    pthread_mutex_unlock(&pool->call_mutex);
    sulfur_scheduler_host_workers_release();
    return workers;
}

uint32_t sulfur_scheduler_native_for(sulfur_native_pool *pool, uint64_t elements, double work,
    sulfur_native_parallel_fn execute, void *user)
{
    const double work_per_element = elements != 0 ? work / (double)elements : 0;
    const uint64_t minimum = work_per_element >= 16384 ? 1U :
        work_per_element > 1 ? (uint64_t)(16384.0 / work_per_element) : 16384U;
    return sulfur_native_pool_parallel_for(pool, elements, minimum, execute, user);
}

uint32_t sulfur_scheduler_native_partitions(sulfur_native_pool *pool, uint32_t partitions,
    sulfur_native_parallel_fn execute, void *user)
{
    return sulfur_native_pool_parallel_for(pool, partitions, 1, execute, user);
}

static pthread_once_t shared_pool_once = PTHREAD_ONCE_INIT;
static sulfur_native_pool *shared_pool;

static void shared_pool_destroy(void)
{
    sulfur_native_pool_destroy(shared_pool);
    shared_pool = NULL;
}

static void shared_pool_initialize(void)
{
    shared_pool = sulfur_native_pool_create(0);
    if (shared_pool != NULL && atexit(shared_pool_destroy) != 0) {
        sulfur_native_pool_destroy(shared_pool);
        shared_pool = NULL;
    }
}

sulfur_native_pool *sulfur_scheduler_native_shared_pool(void)
{
    (void)pthread_once(&shared_pool_once, shared_pool_initialize);
    return shared_pool;
}

uint32_t sulfur_scheduler_run_native(uint64_t elements, double work_estimate,
    sulfur_scheduler_native_range_function execute, void *user)
{
    sulfur_native_pool *pool = elements > 1 && work_estimate > 16384.0 && execute != NULL
        ? sulfur_scheduler_native_shared_pool() : NULL;
    return sulfur_scheduler_native_for(pool, elements, work_estimate, execute, user);
}

sulfur_status sulfur_scheduler_submit_native(sulfur_scheduler_native_job_function execute, void *user,
    sulfur_scheduler_native_complete_function complete, sulfur_scheduler_native_job **output)
{
    if (output == NULL || execute == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *output = NULL;
    sulfur_native_pool *pool = sulfur_scheduler_native_shared_pool();
    if (pool == NULL) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_scheduler_native_job *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (pthread_mutex_init(&job->mutex, NULL) != 0) {
        free(job);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (pthread_cond_init(&job->completed, NULL) != 0) {
        pthread_mutex_destroy(&job->mutex);
        free(job);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    atomic_init(&job->references, 1);
    atomic_init(&job->cancelled, false);
    job->execute = execute;
    job->complete = complete;
    job->user = user;
    pthread_mutex_lock(&pool->mutex);
    if (pool->jobs_shutdown || (!pool->job_thread_started &&
        pthread_create(&pool->job_thread, NULL, native_job_worker_main, pool) != 0)) {
        pthread_mutex_unlock(&pool->mutex);
        sulfur_scheduler_native_job_release(job);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    pool->job_thread_started = true;
    atomic_fetch_add_explicit(&job->references, 1, memory_order_relaxed);
    if (pool->last_job == NULL) {
        pool->jobs = job;
    } else {
        pool->last_job->next = job;
    }
    pool->last_job = job;
    *output = job;
    pthread_cond_broadcast(&pool->work_cv);
    pthread_mutex_unlock(&pool->mutex);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_scheduler_native_job_cancelled(const sulfur_scheduler_native_job *job)
{
    return job != NULL && atomic_load_explicit(&job->cancelled, memory_order_acquire);
}

void sulfur_scheduler_native_job_cancel(sulfur_scheduler_native_job *job)
{
    if (job != NULL) {
        pthread_mutex_lock(&job->mutex);
        if (!job->finishing) {
            atomic_store_explicit(&job->cancelled, true, memory_order_release);
        }
        pthread_mutex_unlock(&job->mutex);
    }
}

bool sulfur_scheduler_native_job_poll(sulfur_scheduler_native_job *job, sulfur_scheduler_native_result *result)
{
    if (job == NULL) {
        return false;
    }
    pthread_mutex_lock(&job->mutex);
    const bool ready = job->finishing;
    if (ready && result != NULL) {
        *result = job->result;
    }
    pthread_mutex_unlock(&job->mutex);
    return ready;
}

sulfur_status sulfur_scheduler_native_job_join(sulfur_scheduler_native_job *job, sulfur_scheduler_native_result *result)
{
    if (job == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    pthread_mutex_lock(&job->mutex);
    if (native_job_worker && !job->done) {
        pthread_mutex_unlock(&job->mutex);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    while (!job->done) {
        pthread_cond_wait(&job->completed, &job->mutex);
    }
    if (result != NULL) {
        *result = job->result;
    }
    pthread_mutex_unlock(&job->mutex);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scheduler_native_job_release(sulfur_scheduler_native_job *job)
{
    if (job != NULL && atomic_fetch_sub_explicit(&job->references, 1, memory_order_acq_rel) == 1) {
        pthread_cond_destroy(&job->completed);
        pthread_mutex_destroy(&job->mutex);
        free(job);
    }
}
