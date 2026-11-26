#include "benchmarks/thread_pool.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>

struct bench_thread_pool {
    pthread_t *threads;
    uint32_t thread_count;
    pthread_mutex_t mutex;
    pthread_cond_t work_cv;
    pthread_cond_t done_cv;
    uint64_t generation;
    bool shutdown;
    bench_parallel_fn current_fn;
    void *current_user;
    uint64_t current_total;
    uint32_t active_workers;
};

typedef struct pool_worker_arg {
    bench_thread_pool *pool;
    uint32_t index;
} pool_worker_arg;

static void run_slice(bench_parallel_fn fn, void *user, uint64_t total,
                      uint32_t worker_idx, uint32_t worker_count)
{
    const uint64_t base = total / worker_count;
    const uint64_t rem = total % worker_count;
    const uint64_t begin = (uint64_t)worker_idx * base +
                           (worker_idx < rem ? worker_idx : rem);
    const uint64_t count = base + (worker_idx < rem ? 1U : 0U);
    if (count > 0U) {
        fn(user, begin, begin + count, worker_idx);
    }
}

static void *pool_worker_main(void *raw)
{
    pool_worker_arg arg = *(pool_worker_arg *)raw;
    free(raw);
    bench_thread_pool *pool = arg.pool;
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
        const bench_parallel_fn fn = pool->current_fn;
        void *user = pool->current_user;
        const uint64_t total = pool->current_total;
        const uint32_t nthreads = pool->thread_count;
        pthread_mutex_unlock(&pool->mutex);

        run_slice(fn, user, total, arg.index, nthreads);

        pthread_mutex_lock(&pool->mutex);
        if (--pool->active_workers == 0U) {
            pthread_cond_signal(&pool->done_cv);
        }
        pthread_mutex_unlock(&pool->mutex);
    }
    return NULL;
}

bench_thread_pool *bench_pool_create(uint32_t thread_count)
{
    if (thread_count == 0U) {
        thread_count = 1U;
    }
    bench_thread_pool *pool = calloc(1U, sizeof(*pool));
    if (pool == NULL) {
        return NULL;
    }
    pool->thread_count = thread_count;
    if (pthread_mutex_init(&pool->mutex, NULL) != 0) {
        free(pool);
        return NULL;
    }
    if (pthread_cond_init(&pool->work_cv, NULL) != 0) {
        pthread_mutex_destroy(&pool->mutex);
        free(pool);
        return NULL;
    }
    if (pthread_cond_init(&pool->done_cv, NULL) != 0) {
        pthread_cond_destroy(&pool->work_cv);
        pthread_mutex_destroy(&pool->mutex);
        free(pool);
        return NULL;
    }
    if (thread_count > 1U) {
        pool->threads = calloc(thread_count - 1U, sizeof(*pool->threads));
        if (pool->threads == NULL) {
            bench_pool_destroy(pool);
            return NULL;
        }
        for (uint32_t i = 1U; i < thread_count; ++i) {
            pool_worker_arg *arg = malloc(sizeof(*arg));
            if (arg == NULL) {
                pool->thread_count = i;
                bench_pool_destroy(pool);
                return NULL;
            }
            arg->pool = pool;
            arg->index = i;
            if (pthread_create(&pool->threads[i - 1U], NULL, pool_worker_main, arg) != 0) {
                free(arg);
                pool->thread_count = i;
                bench_pool_destroy(pool);
                return NULL;
            }
        }
    }
    return pool;
}

void bench_pool_destroy(bench_thread_pool *pool)
{
    if (pool == NULL) {
        return;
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
    free(pool);
}

uint32_t bench_pool_size(const bench_thread_pool *pool)
{
    return pool != NULL ? pool->thread_count : 1U;
}

void bench_pool_parallel_for(bench_thread_pool *pool, uint64_t total_items,
                             bench_parallel_fn fn, void *user)
{
    if (fn == NULL || total_items == 0U) {
        return;
    }
    if (pool == NULL || pool->thread_count <= 1U) {
        fn(user, 0U, total_items, 0U);
        return;
    }
    pthread_mutex_lock(&pool->mutex);
    pool->current_fn = fn;
    pool->current_user = user;
    pool->current_total = total_items;
    pool->active_workers = pool->thread_count - 1U;
    ++pool->generation;
    pthread_cond_broadcast(&pool->work_cv);
    pthread_mutex_unlock(&pool->mutex);

    run_slice(fn, user, total_items, 0U, pool->thread_count);

    pthread_mutex_lock(&pool->mutex);
    while (pool->active_workers > 0U) {
        pthread_cond_wait(&pool->done_cv, &pool->mutex);
    }
    pthread_mutex_unlock(&pool->mutex);
}
