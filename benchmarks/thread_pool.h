#ifndef SULFUR_BENCH_THREAD_POOL_H
#define SULFUR_BENCH_THREAD_POOL_H

#include <stddef.h>
#include <stdint.h>

typedef struct bench_thread_pool bench_thread_pool;

typedef void (*bench_parallel_fn)(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx);

bench_thread_pool *bench_pool_create(uint32_t thread_count);
void bench_pool_destroy(bench_thread_pool *pool);
uint32_t bench_pool_size(const bench_thread_pool *pool);
void bench_pool_parallel_for(bench_thread_pool *pool, uint64_t total_items,
                             bench_parallel_fn fn, void *user);

#endif
