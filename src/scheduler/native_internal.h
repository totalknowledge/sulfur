#ifndef SULFUR_SCHEDULER_NATIVE_INTERNAL_H
#define SULFUR_SCHEDULER_NATIVE_INTERNAL_H

#include <sulfur/scheduler_native.h>
#include <stdbool.h>

typedef struct sulfur_native_pool sulfur_native_pool;
typedef sulfur_scheduler_native_range_function sulfur_native_parallel_fn;

sulfur_native_pool *sulfur_native_pool_create(uint32_t thread_count);
void sulfur_native_pool_destroy(sulfur_native_pool *pool);
uint32_t sulfur_native_pool_size(const sulfur_native_pool *pool);
uint32_t sulfur_native_pool_parallel_for(sulfur_native_pool *pool,
                                         uint64_t total_items,
                                         uint64_t min_items_per_worker,
                                         sulfur_native_parallel_fn fn,
                                         void *user);

uint32_t sulfur_scheduler_native_for(sulfur_native_pool *pool, uint64_t elements, double work,
    sulfur_native_parallel_fn execute, void *user);
uint32_t sulfur_scheduler_native_partitions(sulfur_native_pool *pool, uint32_t partitions,
    sulfur_native_parallel_fn execute, void *user);
sulfur_native_pool *sulfur_scheduler_native_shared_pool(void);
void sulfur_scheduler_host_workers_acquire(void);
void sulfur_scheduler_host_workers_release(void);

#endif
