#define _POSIX_C_SOURCE 200809L

#include "scheduler_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double scheduler_now(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
        return NAN;
    }
    return (double)time.tv_sec + (double)time.tv_nsec / 1.0e9;
}

static void *scheduler_thread_run(void *argument)
{
    sulfur_scheduler_thread *thread = argument;
    sulfur_scheduler *scheduler = thread->scheduler;
    pthread_mutex_lock(&scheduler->worker_mutex);
    for (;;) {
        while (!scheduler->stopping && thread->seen_generation == scheduler->generation) {
            (void)pthread_cond_wait(&scheduler->worker_ready, &scheduler->worker_mutex);
        }
        if (scheduler->stopping) {
            break;
        }
        thread->seen_generation = scheduler->generation;
        sulfur_scheduler_worker *worker = &scheduler->workers[thread->index];
        const bool assigned = worker->started;
        pthread_mutex_unlock(&scheduler->worker_mutex);
        if (assigned) {
            (void)sulfur_scheduler_worker_run(worker);
        }
        pthread_mutex_lock(&scheduler->worker_mutex);
        if (assigned && --scheduler->pending == 0U) {
            (void)pthread_cond_signal(&scheduler->worker_done);
        }
    }
    pthread_mutex_unlock(&scheduler->worker_mutex);
    return NULL;
}

static void scheduler_clear_buffers(sulfur_scheduler_device *device)
{
    sulfur_buffer_destroy(device->upload_staging);
    sulfur_buffer_destroy(device->readback_staging);
    device->upload_staging = NULL;
    device->readback_staging = NULL;
    for (uint32_t i = 0U; i < device->buffer_count; ++i) {
        sulfur_buffer_destroy(device->buffers[i]);
    }
    free(device->buffers);
    device->buffers = NULL;
    device->buffer_count = 0U;
    device->buffer_elements = 0U;
    for (uint32_t i = 0U; i < device->cached_count; ++i) {
        sulfur_buffer_destroy(device->cached_buffers[i]);
    }
    free(device->cached_buffers);
    device->cached_buffers = NULL;
    device->cached_count = 0U;
    device->cached_elements = 0U;
    free(device->partial_scratch);
    device->partial_scratch = NULL;
    device->partial_scratch_size = 0U;
    free(device->push_storage);
    free(device->binding_storage);
    device->push_storage = NULL;
    device->binding_storage = NULL;
    device->push_capacity = 0U;
    device->binding_capacity = 0U;
    for (uint32_t i = 0U; i < SULFUR_SCHEDULER_RESIDENT_SLOTS; ++i) {
        sulfur_buffer_destroy(device->resident_slots[i].buffer);
        device->resident_slots[i] = (sulfur_resident_slot){0};
    }
    sulfur_buffer_destroy(device->resident_upload_staging);
    sulfur_buffer_destroy(device->resident_readback_staging);
    device->resident_upload_staging = NULL;
    device->resident_readback_staging = NULL;
    device->resident_staging_capacity = 0U;
}

sulfur_status sulfur_scheduler_create(sulfur_scheduler **scheduler)
{
    if (scheduler == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *scheduler = NULL;
    sulfur_scheduler *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_device_init(&created->context);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_device_count(created->context, &created->count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        created->devices = calloc(created->count, sizeof(*created->devices));
        created->history.active_mask = calloc(created->count,
                                              sizeof(*created->history.active_mask));
        created->history.last_shares = calloc(created->count,
                                              sizeof(*created->history.last_shares));
        created->history.best_shares = calloc(created->count,
                                              sizeof(*created->history.best_shares));
        if (created->count != 0U &&
            (created->devices == NULL || created->history.active_mask == NULL ||
             created->history.last_shares == NULL || created->history.best_shares == NULL)) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            created->history.device_count = created->count;
            created->history.last_bottleneck = SIZE_MAX;
        }
    }
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < created->count; ++i) {
        status = sulfur_device_get(created->context, i, &created->devices[i].info);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        created->workers = calloc(created->count, sizeof(*created->workers));
        created->threads = calloc(created->count, sizeof(*created->threads));
        if (created->workers == NULL || created->threads == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        int initialized = 0;
        if (pthread_mutex_init(&created->worker_mutex, NULL) == 0) {
            initialized = 1;
            if (pthread_cond_init(&created->worker_ready, NULL) == 0) {
                initialized = 2;
                if (pthread_cond_init(&created->worker_done, NULL) == 0) {
                    initialized = 3;
                    if (pthread_mutex_init(&created->phase_mutex, NULL) == 0) {
                        initialized = 4;
                        if (pthread_cond_init(&created->phase_cond, NULL) == 0) {
                            initialized = 5;
                        }
                    }
                }
            }
        }
        if (initialized == 5) {
            created->worker_sync_ready = true;
        } else {
            if (initialized >= 4) {
                (void)pthread_mutex_destroy(&created->phase_mutex);
            }
            if (initialized >= 3) {
                (void)pthread_cond_destroy(&created->worker_done);
            }
            if (initialized >= 2) {
                (void)pthread_cond_destroy(&created->worker_ready);
            }
            if (initialized >= 1) {
                (void)pthread_mutex_destroy(&created->worker_mutex);
            }
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_scheduler_destroy(created);
        return status;
    }
    *scheduler = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scheduler_destroy(sulfur_scheduler *scheduler)
{
    if (scheduler == NULL) {
        return;
    }
    if (scheduler->worker_sync_ready) {
        pthread_mutex_lock(&scheduler->worker_mutex);
        scheduler->stopping = true;
        (void)pthread_cond_broadcast(&scheduler->worker_ready);
        pthread_mutex_unlock(&scheduler->worker_mutex);
        for (size_t i = 0U; i < scheduler->count; ++i) {
            if (scheduler->threads[i].started) {
                (void)pthread_join(scheduler->threads[i].handle, NULL);
            }
        }
        (void)pthread_cond_destroy(&scheduler->phase_cond);
        (void)pthread_mutex_destroy(&scheduler->phase_mutex);
        (void)pthread_cond_destroy(&scheduler->worker_done);
        (void)pthread_cond_destroy(&scheduler->worker_ready);
        (void)pthread_mutex_destroy(&scheduler->worker_mutex);
    }
    for (size_t i = 0U; i < scheduler->count; ++i) {
        sulfur_scheduler_device *device = &scheduler->devices[i];
        scheduler_clear_buffers(device);
        for (uint32_t p = 0U; p < device->resident_pipeline_count; ++p) {
            if (device->resident_pipelines[p].pipeline != NULL) {
                (void)sulfur_compute_pipeline_destroy(device->resident_pipelines[p].pipeline);
                device->resident_pipelines[p].pipeline = NULL;
            }
        }
        device->resident_pipeline_count = 0U;
        if (device->pipeline != NULL) {
            (void)sulfur_compute_pipeline_destroy(device->pipeline);
        }
        if (device->device != NULL) {
            (void)sulfur_device_close(device->device);
        }
    }
    free(scheduler->history.best_shares);
    free(scheduler->history.last_shares);
    free(scheduler->history.active_mask);
    free(scheduler->threads);
    free(scheduler->workers);
    free(scheduler->devices);
    sulfur_device_destroy(scheduler->context);
    free(scheduler);
}

void sulfur_scheduler_result_destroy(sulfur_scheduler_result *result)
{
    if (result == NULL) {
        return;
    }
    free(result->devices);
    *result = (sulfur_scheduler_result){0};
}

static bool scheduler_supported(const sulfur_scheduler_device *device,
                                const sulfur_scheduler_workload *workload)
{
    bool compute = false;
    for (uint32_t i = 0U; i < device->info.queue_family_count; ++i) {
        compute |= device->info.queue_families[i].compute;
    }
    if (!compute || !sulfur_compute_features_supported(workload->program->required_features,
                                                       device->info.capabilities)) {
        return false;
    }
    uint64_t invocations = 1U;
    for (uint32_t i = 0U; i < 3U; ++i) {
        if (workload->program->local_size[i] > device->info.limits.max_workgroup_size[i]) {
            return false;
        }
        invocations *= workload->program->local_size[i];
    }
    return invocations <= device->info.limits.max_workgroup_invocations &&
           workload->program->shared_memory_bytes <= device->info.limits.max_shared_memory_size;
}

static sulfur_status scheduler_ensure_device_open(sulfur_scheduler *scheduler, size_t index,
                                                  sulfur_compute_capabilities required)
{
    sulfur_scheduler_device *dev = &scheduler->devices[index];
    if (dev->device != NULL) {
        if (!sulfur_compute_features_supported(required, dev->device->enabled_features)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_compute_capabilities base_features = required;
    base_features.float_64 |= dev->info.capabilities.float_64;
    base_features.integer_64 |= dev->info.capabilities.integer_64;
    base_features.storage_buffer_float_64 |= dev->info.capabilities.storage_buffer_float_64;
    base_features.storage_buffer_integer_64 |= dev->info.capabilities.storage_buffer_integer_64;
    base_features.subgroup_arithmetic |= dev->info.capabilities.subgroup_arithmetic;
    base_features.subgroup_ballot |= dev->info.capabilities.subgroup_ballot;
    base_features.subgroup_vote |= dev->info.capabilities.subgroup_vote;
    base_features.subgroup_shuffle |= dev->info.capabilities.subgroup_shuffle;
    base_features.subgroup_compute |= dev->info.capabilities.subgroup_compute;

    sulfur_compute_capabilities open_features = base_features;
    open_features.cooperative_matrix |= dev->info.capabilities.cooperative_matrix;
    open_features.ray_query |= dev->info.capabilities.ray_query;
    open_features.integer_dot_product |= dev->info.capabilities.integer_dot_product;
    sulfur_status status = sulfur_device_open(scheduler->context, index, &open_features,
                                              &dev->device);
    if (status != SULFUR_STATUS_SUCCESS && open_features.ray_query && !required.ray_query) {
        open_features.ray_query = false;
        status = sulfur_device_open(scheduler->context, index, &open_features, &dev->device);
    }
    if (status != SULFUR_STATUS_SUCCESS &&
        ((open_features.cooperative_matrix && !required.cooperative_matrix) ||
         (open_features.integer_dot_product && !required.integer_dot_product))) {
        status = sulfur_device_open(scheduler->context, index, &base_features, &dev->device);
    }
    return status;
}

static sulfur_status ensure_resident_staging(sulfur_scheduler_device *dev, uint64_t bytes)
{
    if (dev->device == NULL || bytes == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t cap = bytes < (64ULL * 1024ULL * 1024ULL)
        ? bytes : (64ULL * 1024ULL * 1024ULL);
    if (dev->resident_upload_staging != NULL && dev->resident_readback_staging != NULL &&
        dev->resident_staging_capacity >= cap) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_buffer_destroy(dev->resident_upload_staging);
    sulfur_buffer_destroy(dev->resident_readback_staging);
    dev->resident_upload_staging = NULL;
    dev->resident_readback_staging = NULL;
    dev->resident_staging_capacity = 0U;
    const sulfur_buffer_desc up_desc = {
        .size = cap,
        .usage = SULFUR_BUFFER_TRANSFER_SOURCE,
        .preference = SULFUR_MEMORY_UPLOAD,
    };
    const sulfur_buffer_desc dn_desc = {
        .size = cap,
        .usage = SULFUR_BUFFER_TRANSFER_DESTINATION,
        .preference = SULFUR_MEMORY_READBACK,
    };
    if (sulfur_buffer_create(dev->device, &up_desc, &dev->resident_upload_staging) !=
            SULFUR_STATUS_SUCCESS ||
        sulfur_buffer_create(dev->device, &dn_desc, &dev->resident_readback_staging) !=
            SULFUR_STATUS_SUCCESS) {
        sulfur_buffer_destroy(dev->resident_upload_staging);
        sulfur_buffer_destroy(dev->resident_readback_staging);
        dev->resident_upload_staging = NULL;
        dev->resident_readback_staging = NULL;
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    dev->resident_staging_capacity = cap;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scheduler_resident_pipeline(sulfur_scheduler *scheduler,
                                                 size_t device_index,
                                                 sulfur_compute_program *program,
                                                 sulfur_compute_pipeline **pipeline)
{
    if (scheduler == NULL || program == NULL || pipeline == NULL ||
        device_index >= scheduler->count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pipeline = NULL;
    sulfur_status status = scheduler_ensure_device_open(scheduler, device_index,
                                                        program->required_features);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_scheduler_device *dev = &scheduler->devices[device_index];
    for (uint32_t i = 0U; i < dev->resident_pipeline_count; ++i) {
        if (dev->resident_pipelines[i].program == program &&
            dev->resident_pipelines[i].pipeline != NULL) {
            *pipeline = dev->resident_pipelines[i].pipeline;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    sulfur_compute_pipeline *prepared = NULL;
    status = sulfur_compute_prepare(program, dev->device, &prepared);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t slot = 0U;
    if (dev->resident_pipeline_count < SULFUR_SCHEDULER_PIPELINE_CACHE) {
        slot = dev->resident_pipeline_count++;
    } else {
        slot = dev->resident_pipeline_next++ % SULFUR_SCHEDULER_PIPELINE_CACHE;
        if (dev->resident_pipelines[slot].pipeline != NULL) {
            (void)sulfur_compute_pipeline_destroy(dev->resident_pipelines[slot].pipeline);
        }
    }
    dev->resident_pipelines[slot].program = program;
    dev->resident_pipelines[slot].pipeline = prepared;
    *pipeline = prepared;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scheduler_resident_begin(sulfur_scheduler *scheduler, size_t device_index)
{
    if (scheduler == NULL || device_index >= scheduler->count) {
        return;
    }
    sulfur_scheduler_device *dev = &scheduler->devices[device_index];
    for (uint32_t i = 0U; i < SULFUR_SCHEDULER_RESIDENT_SLOTS; ++i) {
        dev->resident_slots[i].state = SULFUR_RESIDENT_UNINITIALIZED;
        dev->resident_slots[i].valid_bytes = 0U;
    }
}

sulfur_status sulfur_scheduler_resident_acquire(sulfur_scheduler *scheduler,
                                                size_t device_index,
                                                uint32_t slot_index,
                                                uint64_t bytes,
                                                sulfur_buffer **buffer_out,
                                                uint64_t *allocations,
                                                uint64_t *reuses)
{
    if (scheduler == NULL || buffer_out == NULL || device_index >= scheduler->count ||
        slot_index >= SULFUR_SCHEDULER_RESIDENT_SLOTS || bytes == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *buffer_out = NULL;
    sulfur_scheduler_device *dev = &scheduler->devices[device_index];
    if (dev->device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_resident_slot *slot = &dev->resident_slots[slot_index];
    if (slot->buffer != NULL && slot->capacity >= bytes) {
        slot->state = SULFUR_RESIDENT_UNINITIALIZED;
        slot->valid_bytes = 0U;
        if (reuses != NULL) {
            ++(*reuses);
        }
        *buffer_out = slot->buffer;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_buffer_desc desc = {
        .size = bytes,
        .usage = SULFUR_BUFFER_STORAGE | SULFUR_BUFFER_TRANSFER_SOURCE |
                 SULFUR_BUFFER_TRANSFER_DESTINATION,
        .preference = SULFUR_MEMORY_DEVICE,
    };
    sulfur_buffer *created = NULL;
    const sulfur_status status = sulfur_buffer_create(dev->device, &desc, &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_buffer_destroy(slot->buffer);
    slot->buffer = created;
    slot->capacity = bytes;
    slot->valid_bytes = 0U;
    slot->state = SULFUR_RESIDENT_UNINITIALIZED;
    ++slot->generation;
    if (allocations != NULL) {
        ++(*allocations);
    }
    *buffer_out = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scheduler_resident_upload(sulfur_scheduler *scheduler,
                                               size_t device_index,
                                               uint32_t slot_index,
                                               const void *src,
                                               uint64_t offset,
                                               uint64_t size,
                                               double *elapsed_seconds,
                                               uint64_t *bytes_transferred)
{
    if (scheduler == NULL || src == NULL || device_index >= scheduler->count ||
        slot_index >= SULFUR_SCHEDULER_RESIDENT_SLOTS || size == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scheduler_device *dev = &scheduler->devices[device_index];
    sulfur_resident_slot *slot = &dev->resident_slots[slot_index];
    if (slot->buffer == NULL || offset > slot->capacity || size > slot->capacity - offset) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double t0 = scheduler_now();
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_buffer_info binfo = {0};
    if (sulfur_buffer_get_info(slot->buffer, &binfo) == SULFUR_STATUS_SUCCESS &&
        !binfo.memory.host_visible &&
        ensure_resident_staging(dev, size) == SULFUR_STATUS_SUCCESS) {
        uint64_t done = 0U;
        while (done < size && status == SULFUR_STATUS_SUCCESS) {
            const uint64_t chunk = (size - done) < dev->resident_staging_capacity
                ? (size - done) : dev->resident_staging_capacity;
            status = sulfur_buffer_write_staged(slot->buffer, offset + done,
                                                (const char *)src + (size_t)done,
                                                chunk, dev->resident_upload_staging);
            done += chunk;
        }
    } else {
        status = sulfur_buffer_write(slot->buffer, offset, src, size);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        slot->state = SULFUR_RESIDENT_VALID;
        if (offset + size > slot->valid_bytes) {
            slot->valid_bytes = offset + size;
        }
        ++slot->generation;
        if (elapsed_seconds != NULL) {
            *elapsed_seconds += scheduler_now() - t0;
        }
        if (bytes_transferred != NULL) {
            *bytes_transferred += size;
        }
    }
    return status;
}

sulfur_status sulfur_scheduler_resident_readback(sulfur_scheduler *scheduler,
                                                 size_t device_index,
                                                 uint32_t slot_index,
                                                 void *dst,
                                                 uint64_t offset,
                                                 uint64_t size,
                                                 double *elapsed_seconds,
                                                 uint64_t *bytes_transferred)
{
    if (scheduler == NULL || dst == NULL || device_index >= scheduler->count ||
        slot_index >= SULFUR_SCHEDULER_RESIDENT_SLOTS || size == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scheduler_device *dev = &scheduler->devices[device_index];
    sulfur_resident_slot *slot = &dev->resident_slots[slot_index];
    if (slot->buffer == NULL || slot->state == SULFUR_RESIDENT_UNINITIALIZED) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (offset > slot->valid_bytes || size > slot->valid_bytes - offset) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double t0 = scheduler_now();
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_buffer_info binfo = {0};
    if (sulfur_buffer_get_info(slot->buffer, &binfo) == SULFUR_STATUS_SUCCESS &&
        !binfo.memory.host_visible &&
        ensure_resident_staging(dev, size) == SULFUR_STATUS_SUCCESS) {
        uint64_t done = 0U;
        while (done < size && status == SULFUR_STATUS_SUCCESS) {
            const uint64_t chunk = (size - done) < dev->resident_staging_capacity
                ? (size - done) : dev->resident_staging_capacity;
            status = sulfur_buffer_read_staged(slot->buffer, offset + done,
                                               (char *)dst + (size_t)done,
                                               chunk, dev->resident_readback_staging);
            done += chunk;
        }
    } else {
        status = sulfur_buffer_read(slot->buffer, offset, dst, size);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (elapsed_seconds != NULL) {
            *elapsed_seconds += scheduler_now() - t0;
        }
        if (bytes_transferred != NULL) {
            *bytes_transferred += size;
        }
    }
    return status;
}

void sulfur_scheduler_resident_mark_written(sulfur_scheduler *scheduler,
                                            size_t device_index,
                                            uint32_t slot_index,
                                            uint64_t valid_bytes)
{
    if (scheduler == NULL || device_index >= scheduler->count ||
        slot_index >= SULFUR_SCHEDULER_RESIDENT_SLOTS) {
        return;
    }
    sulfur_resident_slot *slot = &scheduler->devices[device_index].resident_slots[slot_index];
    slot->state = SULFUR_RESIDENT_DIRTY;
    slot->valid_bytes = valid_bytes <= slot->capacity ? valid_bytes : slot->capacity;
    ++slot->generation;
}

sulfur_status sulfur_scheduler_resident_exchange(sulfur_scheduler *scheduler,
                                                 size_t src_device_index,
                                                 uint32_t src_slot,
                                                 size_t dst_device_index,
                                                 uint32_t dst_slot,
                                                 uint64_t src_offset,
                                                 uint64_t dst_offset,
                                                 uint64_t size,
                                                 double *elapsed_seconds,
                                                 uint64_t *cross_device_bytes)
{
    if (scheduler == NULL || src_device_index >= scheduler->count ||
        dst_device_index >= scheduler->count ||
        src_slot >= SULFUR_SCHEDULER_RESIDENT_SLOTS ||
        dst_slot >= SULFUR_SCHEDULER_RESIDENT_SLOTS || size == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_resident_slot *src = &scheduler->devices[src_device_index].resident_slots[src_slot];
    sulfur_resident_slot *dst = &scheduler->devices[dst_device_index].resident_slots[dst_slot];
    if (src->buffer == NULL || dst->buffer == NULL ||
        src->state == SULFUR_RESIDENT_UNINITIALIZED) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (src_offset > src->valid_bytes || size > src->valid_bytes - src_offset ||
        dst_offset > dst->capacity || size > dst->capacity - dst_offset) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double t0 = scheduler_now();
    if (src_device_index == dst_device_index) {
        const sulfur_status st = sulfur_buffer_copy(src->buffer, src_offset,
                                                    dst->buffer, dst_offset, size);
        if (st == SULFUR_STATUS_SUCCESS) {
            dst->state = SULFUR_RESIDENT_VALID;
            if (dst_offset + size > dst->valid_bytes) {
                dst->valid_bytes = dst_offset + size;
            }
            ++dst->generation;
            if (elapsed_seconds != NULL) {
                *elapsed_seconds += scheduler_now() - t0;
            }
        }
        return st;
    }
    const uint64_t chunk_cap = size < (4ULL * 1024ULL * 1024ULL)
        ? size : (4ULL * 1024ULL * 1024ULL);
    void *bounce = malloc((size_t)chunk_cap);
    if (bounce == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    uint64_t done = 0U;
    while (done < size && status == SULFUR_STATUS_SUCCESS) {
        const uint64_t chunk = (size - done) < chunk_cap ? (size - done) : chunk_cap;
        status = sulfur_scheduler_resident_readback(scheduler, src_device_index, src_slot,
                                                    bounce, src_offset + done, chunk, NULL, NULL);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_upload(scheduler, dst_device_index, dst_slot,
                                                      bounce, dst_offset + done, chunk, NULL, NULL);
        }
        done += chunk;
    }
    free(bounce);
    if (status == SULFUR_STATUS_SUCCESS) {
        if (elapsed_seconds != NULL) {
            *elapsed_seconds += scheduler_now() - t0;
        }
        if (cross_device_bytes != NULL) {
            *cross_device_bytes += size;
        }
    }
    return status;
}

sulfur_status sulfur_scheduler_select_devices(sulfur_scheduler *scheduler,
                                              const sulfur_compute_program *program,
                                              uint64_t largest_buffer_bytes,
                                              uint64_t total_buffer_bytes,
                                              uint64_t comm_bytes_per_step,
                                              uint32_t steps,
                                              bool allow_heterogeneous,
                                              size_t max_devices,
                                              size_t *out_indices,
                                              double *out_shares,
                                              size_t *out_count)
{
    if (scheduler == NULL || program == NULL || out_indices == NULL || out_shares == NULL ||
        out_count == NULL || max_devices == 0U || largest_buffer_bytes == 0U ||
        total_buffer_bytes < largest_buffer_bytes) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out_count = 0U;
    sulfur_scheduler_workload workload = {
        .program = (sulfur_compute_program *)program,
        .element_count = total_buffer_bytes / largest_buffer_bytes,
    };
    size_t eligible_idx[16];
    double eligible_est[16];
    size_t eligible_n = 0U;
    for (size_t i = 0U; i < scheduler->count && eligible_n < 16U; ++i) {
        const sulfur_scheduler_device *cand = &scheduler->devices[i];
        if (!scheduler_supported(cand, &workload) ||
            cand->info.limits.max_storage_buffer_range < largest_buffer_bytes) {
            continue;
        }
        uint64_t available = 0U;
        for (uint32_t j = 0U; j < cand->info.memory_heap_count; ++j) {
            const sulfur_memory_heap *heap = &cand->info.memory_heaps[j];
            const uint64_t free_bytes = heap->budget_available
                ? (heap->budget > heap->usage ? heap->budget - heap->usage : 0U)
                : heap->size;
            if (heap->device_local && free_bytes > available) {
                available = free_bytes;
            }
        }
        if (total_buffer_bytes > UINT64_MAX / 2U || available < total_buffer_bytes * 2U) {
            continue;
        }
        double est = cand->info.type == SULFUR_DEVICE_TYPE_DISCRETE_GPU
            ? 0.0010 + (double)total_buffer_bytes / 32.0e9
            : cand->info.type == SULFUR_DEVICE_TYPE_INTEGRATED_GPU
                ? 0.0030 + (double)total_buffer_bytes / 12.0e9
                : 0.0200 + (double)total_buffer_bytes / 4.0e9;
        for (uint32_t p = 0U; p < cand->profile_count; ++p) {
            const sulfur_scheduler_profile *prof = &cand->profiles[p];
            if (prof->program == program && prof->samples != 0U) {
                est = prof->fixed_seconds +
                      prof->variable_seconds_per_element * (double)workload.element_count;
                break;
            }
        }
        eligible_idx[eligible_n] = i;
        eligible_est[eligible_n] = est > 1.0e-6 ? est : 1.0e-6;
        ++eligible_n;
    }
    if (eligible_n == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    /* Sort eligible devices by ascending estimated completion time */
    for (size_t i = 0U; i < eligible_n; ++i) {
        for (size_t j = i + 1U; j < eligible_n; ++j) {
            if (eligible_est[j] < eligible_est[i]) {
                const double te = eligible_est[i]; eligible_est[i] = eligible_est[j]; eligible_est[j] = te;
                const size_t ti = eligible_idx[i]; eligible_idx[i] = eligible_idx[j]; eligible_idx[j] = ti;
            }
        }
    }
    const double best_single = eligible_est[0];
    size_t chosen = 1U;
    if (allow_heterogeneous && eligible_n >= 2U && max_devices >= 2U) {
        const double comm_cost = (double)comm_bytes_per_step * (double)steps / 6.0e9 +
                                 0.00025 * (double)steps;
        double rate_sum = 1.0 / eligible_est[0];
        for (size_t k = 1U; k < eligible_n && k < max_devices; ++k) {
            const double new_rate = rate_sum + 1.0 / eligible_est[k];
            const double hetero_time = (1.0 / new_rate) + comm_cost;
            if (hetero_time < best_single * 0.92) {
                rate_sum = new_rate;
                chosen = k + 1U;
            } else {
                break;
            }
        }
    }
    double total_rate = 0.0;
    for (size_t i = 0U; i < chosen; ++i) {
        const sulfur_status st = scheduler_ensure_device_open(scheduler, eligible_idx[i],
                                                              program->required_features);
        if (st != SULFUR_STATUS_SUCCESS) {
            if (i == 0U) {
                return st;
            }
            chosen = i;
            break;
        }
        total_rate += 1.0 / eligible_est[i];
    }
    for (size_t i = 0U; i < chosen; ++i) {
        out_indices[i] = eligible_idx[i];
        out_shares[i] = (1.0 / eligible_est[i]) / total_rate;
    }
    *out_count = chosen;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scheduler_resident_device(sulfur_scheduler *scheduler,
                                              const sulfur_compute_program *program,
                                              uint64_t largest_buffer_bytes,
                                              uint64_t total_buffer_bytes,
                                              sulfur_device **device,
                                              size_t *index)
{
    if (scheduler == NULL || program == NULL || device == NULL || index == NULL ||
        largest_buffer_bytes == 0U || total_buffer_bytes < largest_buffer_bytes) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *device = NULL;
    *index = SIZE_MAX;
    sulfur_scheduler_workload workload = {.program = (sulfur_compute_program *)program,
                                          .element_count = largest_buffer_bytes != 0U
                                              ? total_buffer_bytes / largest_buffer_bytes : 1U};
    size_t preferred = SIZE_MAX;
    double fastest = INFINITY;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        sulfur_scheduler_device *candidate = &scheduler->devices[i];
        if (!scheduler_supported(candidate, &workload) ||
            candidate->info.limits.max_storage_buffer_range < largest_buffer_bytes) {
            continue;
        }
        uint64_t available = 0U;
        for (uint32_t j = 0U; j < candidate->info.memory_heap_count; ++j) {
            const sulfur_memory_heap *heap = &candidate->info.memory_heaps[j];
            const uint64_t free_bytes = heap->budget_available
                ? (heap->budget > heap->usage ? heap->budget - heap->usage : 0U)
                : heap->size;
            if (heap->device_local && free_bytes > available) {
                available = free_bytes;
            }
        }
        if (total_buffer_bytes > UINT64_MAX / 2U ||
            available < total_buffer_bytes * 2U) {
            continue;
        }
        double estimate = candidate->info.type == SULFUR_DEVICE_TYPE_DISCRETE_GPU
            ? 0.0010 + (double)total_buffer_bytes / 32.0e9
            : candidate->info.type == SULFUR_DEVICE_TYPE_INTEGRATED_GPU
                ? 0.0012 + (double)total_buffer_bytes / 16.0e9
                : 0.0015 + (double)total_buffer_bytes / 8.0e9;
        for (uint32_t p = 0U; p < candidate->profile_count; ++p) {
            const sulfur_scheduler_profile *profile = &candidate->profiles[p];
            if (profile->program == program && profile->samples != 0U) {
                estimate = profile->fixed_seconds +
                           profile->variable_seconds_per_element *
                           (double)workload.element_count;
                break;
            }
        }
        if (preferred == SIZE_MAX || estimate < fastest) {
            preferred = i;
            fastest = estimate;
        }
    }
    if (preferred == SIZE_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_scheduler_device *selected = &scheduler->devices[preferred];
    const sulfur_status open_status = scheduler_ensure_device_open(scheduler, preferred,
                                                                   program->required_features);
    if (open_status != SULFUR_STATUS_SUCCESS) {
        return open_status;
    }
    *device = selected->device;
    *index = preferred;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scheduler_execute(sulfur_scheduler *scheduler,
                                       const sulfur_scheduler_workload *workload,
                                       sulfur_scheduler_result *result)
{
    if (scheduler == NULL || result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double call_started = scheduler_now();
    sulfur_status status = sulfur_scheduler_validate(workload);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *result = (sulfur_scheduler_result){0};
    result->devices = calloc(scheduler->count, sizeof(*result->devices));
    if (result->devices == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    result->device_result_count = scheduler->count;
    result->discovered_devices = scheduler->count;
    result->total_elements = workload->element_count;
    uint64_t layout = 1469598103934665603ULL;
    for (uint32_t i = 0U; i < workload->binding_count; ++i) {
        const sulfur_scheduler_binding *binding = &workload->bindings[i];
        layout = (layout ^ binding->binding) * 1099511628211ULL;
        layout = (layout ^ binding->bytes_per_element) * 1099511628211ULL;
        layout = (layout ^ binding->shared_bytes) * 1099511628211ULL;
        layout = (layout ^ binding->partial_bytes) * 1099511628211ULL;
        layout = (layout ^ binding->halo_elements) * 1099511628211ULL;
        layout = (layout ^ (binding->input != NULL)) * 1099511628211ULL;
        layout = (layout ^ (binding->output != NULL)) * 1099511628211ULL;
    }
    sulfur_scheduler_worker *workers = scheduler->workers;
    memset(workers, 0, scheduler->count * sizeof(*workers));
    for (size_t i = 0U; i < scheduler->count; ++i) {
        sulfur_scheduler_device *device = &scheduler->devices[i];
        sulfur_scheduler_device_result *detail = &result->devices[i];
        detail->discovered_index = i;
        memcpy(detail->name, device->info.name, sizeof(detail->name));
        if (!scheduler_supported(device, workload)) {
            detail->exclusion_reason = "compute features or workgroup limits";
            continue;
        }
        workers[i].capacity = sulfur_scheduler_capacity(&device->info, workload);
        for (uint32_t j = 0U; j < workload->binding_count; ++j) {
            const uint64_t bytes = workload->bindings[j].bytes_per_element;
            (void)bytes;
        }
        if (workers[i].capacity == 0U) {
            detail->exclusion_reason = "partition buffer or memory limits";
            continue;
        }
        detail->eligible = true;
        ++result->eligible_devices;
    }
    if (result->eligible_devices == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const double initialized_at = scheduler_now();
    const bool small = workload->element_count < 8192U;
    size_t preferred = SIZE_MAX;
    double fastest = INFINITY;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        const sulfur_scheduler_device *device = &scheduler->devices[i];
        if (!result->devices[i].eligible) {
            continue;
        }
        if (preferred == SIZE_MAX) {
            preferred = i;
        }
        if (device->profile_program == workload->program &&
            device->profile_key == workload->profile_key &&
            device->profile_layout == layout &&
            device->profile_samples != 0U) {
            const double estimate = sulfur_scheduler_completion_time(
                device, workload->element_count, workers[i].capacity);
            if (estimate < fastest) {
                fastest = estimate;
                preferred = i;
            }
        }
    }
    size_t active = 0U;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        if (!result->devices[i].eligible) {
            continue;
        }
        if (small && i != preferred) {
            result->devices[i].exclusion_reason = "workload too small for another device";
            continue;
        }
        sulfur_scheduler_device *device = &scheduler->devices[i];
        if (device->program != workload->program && device->pipeline != NULL) {
            (void)sulfur_compute_pipeline_destroy(device->pipeline);
            device->pipeline = NULL;
            device->program = NULL;
        }
        if (device->device == NULL) {
            status = scheduler_ensure_device_open(scheduler, i,
                                                  workload->program->required_features);
        }
        if (status == SULFUR_STATUS_SUCCESS && device->pipeline == NULL) {
            status = sulfur_compute_prepare(workload->program, device->device, &device->pipeline);
            if (status == SULFUR_STATUS_SUCCESS) {
                device->program = workload->program;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            result->devices[i].exclusion_reason = "logical device or pipeline setup failed";
            workers[i].target = 0U;
            status = SULFUR_STATUS_SUCCESS;
            continue;
        }
        sulfur_scheduler_profile_load(device, workload->program,
                                     workload->profile_key, layout);
        if (device->profile_key != workload->profile_key ||
            device->profile_program != workload->program ||
            device->profile_layout != layout) {
            device->seconds_per_element = 0.0;
            device->fixed_seconds = 0.0;
            device->variable_seconds_per_element = 0.0;
            device->upload_fixed = 0.0;
            device->upload_per_element = 0.0;
            device->readback_fixed = 0.0;
            device->readback_per_element = 0.0;
            device->compute_per_element = 0.0;
            device->submission_fixed = 0.0;
            device->previous_upload = 0.0;
            device->previous_readback = 0.0;
            device->previous_profile_elements = 0U;
            device->profile_samples = 0U;
            device->relative_variability = 0.0;
            device->bias_scale = 1.0;
            device->shift_streak = 0;
            device->profile_key = workload->profile_key;
            device->profile_program = workload->program;
            device->profile_layout = layout;
        }
        const double buffer_started = scheduler_now();
        uint64_t capacity = workers[i].capacity;
        uint64_t needed = capacity < workload->element_count ? capacity :
                          workload->element_count;
        status = sulfur_scheduler_buffers(device, workload, needed, capacity,
                                          &result->devices[i]);
        while (status == SULFUR_STATUS_ALLOCATION_FAILED && capacity > 1U) {
            capacity /= 2U;
            needed = capacity < workload->element_count ? capacity : workload->element_count;
            status = sulfur_scheduler_buffers(device, workload, needed, capacity,
                                              &result->devices[i]);
        }
        result->devices[i].buffer_setup_seconds += scheduler_now() - buffer_started;
        if (status != SULFUR_STATUS_SUCCESS) {
            result->devices[i].exclusion_reason = "partition allocation failed";
            workers[i].target = 0U;
            status = SULFUR_STATUS_SUCCESS;
            continue;
        }
        workers[i].capacity = capacity;
        workers[i].target = capacity;
        ++active;
    }
    if (active == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    result->initialization_seconds = scheduler_now() - initialized_at;
    sulfur_scheduler_run run = {
        .workload = workload,
        .result = result,
        .scheduler = scheduler,
        .layout = layout,
        .workers = workers,
        .worker_count = scheduler->count,
        .active_workers = active,
        .error = SULFUR_STATUS_SUCCESS,
        .mutex = &scheduler->phase_mutex,
        .phase = &scheduler->phase_cond,
    };
    const double started = scheduler_now();
    bool unprofiled = false;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        unprofiled |= workers[i].target != 0U &&
                      scheduler->devices[i].profile_samples == 0U;
    }
    const bool explored = active > 1U && unprofiled;
    run.exploring = explored;
    if (run.exploring) {
        for (size_t i = 0U; i < scheduler->count; ++i) {
            if (workers[i].target == 0U) {
                continue;
            }
            workers[i].reserved_first = run.next;
            const uint64_t probe = workload->element_count / (2U * active);
            workers[i].reserved_count = workers[i].capacity < 4096U
                ? workers[i].capacity : 4096U;
            if (workers[i].reserved_count > probe) {
                workers[i].reserved_count = probe;
            }
            run.next += workers[i].reserved_count;
            result->devices[i].assigned_elements += workers[i].reserved_count;
        }
    } else if (active == 1U && unprofiled) {
        for (size_t i = 0U; i < scheduler->count; ++i) {
            if (workers[i].target != 0U) {
                workers[i].reserved_count = workers[i].capacity < workload->element_count
                    ? workers[i].capacity : workload->element_count;
                run.next = workers[i].reserved_count;
                result->devices[i].assigned_elements = workers[i].reserved_count;
                break;
            }
        }
    } else {
        sulfur_scheduler_plan(&run);
    }
    size_t participants = 0U;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        if (!result->devices[i].eligible || workers[i].target == 0U ||
            (workers[i].reserved_count == 0U && run.next == workload->element_count)) {
            continue;
        }
        workers[i].run = &run;
        workers[i].index = i;
        workers[i].started = true;
        ++participants;
    }
    if (participants == 1U) {
        for (size_t i = 0U; i < scheduler->count; ++i) {
            if (workers[i].started) {
                (void)sulfur_scheduler_worker_run(&workers[i]);
                break;
            }
        }
    } else if (participants > 1U) {
        pthread_mutex_lock(&scheduler->worker_mutex);
        for (size_t i = 0U; i < scheduler->count; ++i) {
            if (!workers[i].started || scheduler->threads[i].started) {
                continue;
            }
            sulfur_scheduler_thread *thread = &scheduler->threads[i];
            thread->scheduler = scheduler;
            thread->index = i;
            thread->seen_generation = scheduler->generation;
            if (pthread_create(&thread->handle, NULL, scheduler_thread_run, thread) != 0) {
                run.error = SULFUR_STATUS_INITIALIZATION_FAILED;
                break;
            }
            thread->started = true;
            ++result->worker_creations;
        }
        if (run.error == SULFUR_STATUS_SUCCESS) {
            scheduler->pending = participants;
            ++scheduler->generation;
            (void)pthread_cond_broadcast(&scheduler->worker_ready);
            while (scheduler->pending != 0U) {
                (void)pthread_cond_wait(&scheduler->worker_done, &scheduler->worker_mutex);
            }
        }
        pthread_mutex_unlock(&scheduler->worker_mutex);
    }
    const double finished = scheduler_now();
    result->execution_seconds = finished - started;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        sulfur_scheduler_device_result *detail = &result->devices[i];
        result->completed_elements += detail->completed_elements;
        result->partitions += detail->partitions;
        if (detail->partitions != 0U) {
            detail->participated = true;
            ++result->participating_devices;
            detail->observed_elements_per_second = detail->completed_elements /
                (detail->upload_seconds + detail->compute_host_seconds + detail->readback_seconds);
        }
        if (scheduler->devices[i].device != NULL) {
            sulfur_scheduler_device *device = &scheduler->devices[i];
            sulfur_buffer_info info;
            for (uint32_t j = 0U; j < device->buffer_count; ++j) {
                if (sulfur_buffer_get_info(device->buffers[j], &info) == SULFUR_STATUS_SUCCESS) {
                    detail->active_buffer_bytes += info.allocated_size;
                }
            }
            for (uint32_t j = 0U; j < device->cached_count; ++j) {
                if (sulfur_buffer_get_info(device->cached_buffers[j], &info) ==
                    SULFUR_STATUS_SUCCESS) {
                    detail->cached_buffer_bytes += info.allocated_size;
                }
            }
            if (device->upload_staging != NULL &&
                sulfur_buffer_get_info(device->upload_staging, &info) == SULFUR_STATUS_SUCCESS) {
                detail->staging_bytes += info.allocated_size;
            }
            if (device->readback_staging != NULL &&
                sulfur_buffer_get_info(device->readback_staging, &info) == SULFUR_STATUS_SUCCESS) {
                detail->staging_bytes += info.allocated_size;
            }
            sulfur_memory_stats stats;
            if (sulfur_device_memory_stats(device->device, &stats) ==
                SULFUR_STATUS_SUCCESS) {
                detail->retained_allocated_bytes = stats.allocated_bytes;
                detail->peak_allocated_bytes = stats.peak_allocated_bytes;
            }
        }
    }
    const sulfur_status outcome = run.error != SULFUR_STATUS_SUCCESS ? run.error :
        result->completed_elements == workload->element_count ? SULFUR_STATUS_SUCCESS :
        SULFUR_STATUS_COMPUTE_FAILED;
    if (outcome == SULFUR_STATUS_SUCCESS) {
        sulfur_scheduler_evaluate(scheduler, workload, layout, workers, result, explored);
    }
    result->elapsed_seconds = scheduler_now() - call_started;
    if (result->elapsed_seconds > 0.0) {
        result->elements_per_second = result->completed_elements / result->elapsed_seconds;
    }
    return outcome;
}
