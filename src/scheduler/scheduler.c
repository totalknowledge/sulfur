#define _POSIX_C_SOURCE 200809L

#include "scheduler_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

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

static void resident_slot_clear_ranges(sulfur_resident_slot *slot)
{
    slot->valid_range_count = 0U;
    slot->state = SULFUR_RESIDENT_UNINITIALIZED;
}

static bool resident_slot_range_valid(const sulfur_resident_slot *slot,
                                      uint64_t offset, uint64_t size)
{
    if (slot == NULL || size == 0U || offset > slot->capacity ||
        size > slot->capacity - offset) {
        return false;
    }
    const uint64_t end = offset + size;
    for (uint32_t i = 0U; i < slot->valid_range_count; ++i) {
        const sulfur_byte_range r = slot->valid_ranges[i];
        if (offset >= r.offset && end <= r.offset + r.size) {
            return true;
        }
    }
    return false;
}

static sulfur_status resident_slot_add_range(sulfur_resident_slot *slot,
                                             uint64_t offset, uint64_t size)
{
    if (slot == NULL || size == 0U || offset > slot->capacity ||
        size > slot->capacity - offset) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint64_t new_start = offset;
    uint64_t new_end = offset + size;
    uint32_t first_merge = 0U;
    while (first_merge < slot->valid_range_count &&
           slot->valid_ranges[first_merge].offset + slot->valid_ranges[first_merge].size <
               new_start) {
        ++first_merge;
    }
    uint32_t last_merge = first_merge;
    while (last_merge < slot->valid_range_count &&
           slot->valid_ranges[last_merge].offset <= new_end) {
        if (slot->valid_ranges[last_merge].offset < new_start) {
            new_start = slot->valid_ranges[last_merge].offset;
        }
        const uint64_t cand_end = slot->valid_ranges[last_merge].offset +
                                  slot->valid_ranges[last_merge].size;
        if (cand_end > new_end) {
            new_end = cand_end;
        }
        ++last_merge;
    }
    const uint32_t merged_removed = last_merge - first_merge;
    if (merged_removed == 0U) {
        if (slot->valid_range_count >= slot->valid_range_capacity) {
            const uint32_t next_cap = slot->valid_range_capacity == 0U
                ? 4U : slot->valid_range_capacity * 2U;
            sulfur_byte_range *grown = realloc(slot->valid_ranges,
                                               (size_t)next_cap * sizeof(*grown));
            if (grown == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            slot->valid_ranges = grown;
            slot->valid_range_capacity = next_cap;
        }
        if (first_merge < slot->valid_range_count) {
            memmove(&slot->valid_ranges[first_merge + 1U], &slot->valid_ranges[first_merge],
                    (size_t)(slot->valid_range_count - first_merge) * sizeof(*slot->valid_ranges));
        }
        slot->valid_ranges[first_merge] = (sulfur_byte_range){
            .offset = new_start,
            .size = new_end - new_start,
        };
        ++slot->valid_range_count;
    } else {
        slot->valid_ranges[first_merge] = (sulfur_byte_range){
            .offset = new_start,
            .size = new_end - new_start,
        };
        if (merged_removed > 1U && last_merge < slot->valid_range_count) {
            memmove(&slot->valid_ranges[first_merge + 1U], &slot->valid_ranges[last_merge],
                    (size_t)(slot->valid_range_count - last_merge) * sizeof(*slot->valid_ranges));
        }
        slot->valid_range_count -= (merged_removed - 1U);
    }
    return SULFUR_STATUS_SUCCESS;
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
        free(device->resident_slots[i].valid_ranges);
        device->resident_slots[i] = (sulfur_resident_slot){0};
    }
    sulfur_buffer_destroy(device->resident_upload_staging);
    sulfur_buffer_destroy(device->resident_readback_staging);
    device->resident_upload_staging = NULL;
    device->resident_readback_staging = NULL;
    device->resident_staging_capacity = 0U;
}

void sulfur_scheduler_evict_idle(sulfur_scheduler *scheduler, size_t device_index,
                                 bool evict_ordinary, bool evict_resident)
{
    if (scheduler == NULL || device_index >= scheduler->count) {
        return;
    }
    sulfur_scheduler_device *dev = &scheduler->devices[device_index];
    for (uint32_t i = 0U; i < dev->cached_count; ++i) {
        sulfur_buffer_destroy(dev->cached_buffers[i]);
    }
    free(dev->cached_buffers);
    dev->cached_buffers = NULL;
    dev->cached_count = 0U;
    dev->cached_elements = 0U;
    if (evict_ordinary) {
        for (uint32_t i = 0U; i < dev->buffer_count; ++i) {
            sulfur_buffer_destroy(dev->buffers[i]);
        }
        free(dev->buffers);
        dev->buffers = NULL;
        dev->buffer_count = 0U;
        dev->buffer_elements = 0U;
        sulfur_buffer_destroy(dev->upload_staging);
        sulfur_buffer_destroy(dev->readback_staging);
        dev->upload_staging = NULL;
        dev->readback_staging = NULL;
    }
    if (evict_resident) {
        for (uint32_t i = 0U; i < SULFUR_SCHEDULER_RESIDENT_SLOTS; ++i) {
            sulfur_buffer_destroy(dev->resident_slots[i].buffer);
            dev->resident_slots[i].buffer = NULL;
            dev->resident_slots[i].capacity = 0U;
            resident_slot_clear_ranges(&dev->resident_slots[i]);
        }
        sulfur_buffer_destroy(dev->resident_upload_staging);
        sulfur_buffer_destroy(dev->resident_readback_staging);
        dev->resident_upload_staging = NULL;
        dev->resident_readback_staging = NULL;
        dev->resident_staging_capacity = 0U;
    }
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
        if (created->count != 0U && created->devices == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (uint32_t h = 0U; status == SULFUR_STATUS_SUCCESS && h < SULFUR_SCHEDULER_HISTORY_MAX; ++h) {
            sulfur_scheduler_history *hist = &created->histories[h];
            hist->active_mask = calloc(created->count, sizeof(*hist->active_mask));
            hist->last_shares = calloc(created->count, sizeof(*hist->last_shares));
            hist->best_shares = calloc(created->count, sizeof(*hist->best_shares));
            if (created->count != 0U &&
                (hist->active_mask == NULL || hist->last_shares == NULL ||
                 hist->best_shares == NULL)) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
            } else {
                hist->device_count = created->count;
                hist->last_bottleneck = SIZE_MAX;
            }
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
    for (uint32_t h = 0U; h < SULFUR_SCHEDULER_HISTORY_MAX; ++h) {
        free(scheduler->histories[h].best_shares);
        free(scheduler->histories[h].last_shares);
        free(scheduler->histories[h].active_mask);
    }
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
        if (dev->resident_pipelines[i].program_id == program->id &&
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
    dev->resident_pipelines[slot].program_id = program->id;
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
        resident_slot_clear_ranges(&dev->resident_slots[i]);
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
        resident_slot_clear_ranges(slot);
        if (reuses != NULL) {
            ++(*reuses);
        }
        *buffer_out = slot->buffer;
        return SULFUR_STATUS_SUCCESS;
    }
    if (dev->memory_budget_override != 0U) {
        sulfur_memory_stats stats = {0};
        if (sulfur_device_memory_stats(dev->device, &stats) == SULFUR_STATUS_SUCCESS) {
            const uint64_t existing = slot->buffer != NULL ? slot->capacity : 0U;
            uint64_t projected = stats.allocated_bytes > existing
                ? stats.allocated_bytes - existing : 0U;
            if (projected > dev->memory_budget_override ||
                bytes > dev->memory_budget_override - projected) {
                sulfur_scheduler_evict_idle(scheduler, device_index, true, false);
                if (sulfur_device_memory_stats(dev->device, &stats) == SULFUR_STATUS_SUCCESS) {
                    projected = stats.allocated_bytes > existing
                        ? stats.allocated_bytes - existing : 0U;
                    if (projected > dev->memory_budget_override ||
                        bytes > dev->memory_budget_override - projected) {
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                }
            }
        }
    }
    const sulfur_buffer_desc desc = {
        .size = bytes,
        .usage = SULFUR_BUFFER_STORAGE | SULFUR_BUFFER_TRANSFER_SOURCE |
                 SULFUR_BUFFER_TRANSFER_DESTINATION,
        .preference = SULFUR_MEMORY_DEVICE,
    };
    sulfur_buffer *created = NULL;
    sulfur_status status = sulfur_buffer_create(dev->device, &desc, &created);
    if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
        sulfur_scheduler_evict_idle(scheduler, device_index, true, false);
        if (slot->buffer != NULL) {
            sulfur_buffer_destroy(slot->buffer);
            slot->buffer = NULL;
            slot->capacity = 0U;
            resident_slot_clear_ranges(slot);
        }
        status = sulfur_buffer_create(dev->device, &desc, &created);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_buffer_destroy(slot->buffer);
    slot->buffer = created;
    slot->capacity = bytes;
    resident_slot_clear_ranges(slot);
    ++slot->generation;
    if (allocations != NULL) {
        ++(*allocations);
    }
    *buffer_out = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resident_raw_upload(sulfur_scheduler_device *dev, sulfur_buffer *buffer,
                                         const void *src, uint64_t offset, uint64_t size)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_buffer_info binfo = {0};
    if (sulfur_buffer_get_info(buffer, &binfo) == SULFUR_STATUS_SUCCESS &&
        !binfo.memory.host_visible &&
        ensure_resident_staging(dev, size) == SULFUR_STATUS_SUCCESS) {
        uint64_t done = 0U;
        while (done < size && status == SULFUR_STATUS_SUCCESS) {
            const uint64_t chunk = (size - done) < dev->resident_staging_capacity
                ? (size - done) : dev->resident_staging_capacity;
            status = sulfur_buffer_write_staged(buffer, offset + done,
                                                (const char *)src + (size_t)done,
                                                chunk, dev->resident_upload_staging);
            done += chunk;
        }
    } else {
        status = sulfur_buffer_write(buffer, offset, src, size);
    }
    return status;
}

static sulfur_status resident_raw_readback(sulfur_scheduler_device *dev, sulfur_buffer *buffer,
                                           void *dst, uint64_t offset, uint64_t size)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_buffer_info binfo = {0};
    if (sulfur_buffer_get_info(buffer, &binfo) == SULFUR_STATUS_SUCCESS &&
        !binfo.memory.host_visible &&
        ensure_resident_staging(dev, size) == SULFUR_STATUS_SUCCESS) {
        uint64_t done = 0U;
        while (done < size && status == SULFUR_STATUS_SUCCESS) {
            const uint64_t chunk = (size - done) < dev->resident_staging_capacity
                ? (size - done) : dev->resident_staging_capacity;
            status = sulfur_buffer_read_staged(buffer, offset + done,
                                               (char *)dst + (size_t)done,
                                               chunk, dev->resident_readback_staging);
            done += chunk;
        }
    } else {
        status = sulfur_buffer_read(buffer, offset, dst, size);
    }
    return status;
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
    sulfur_status status = resident_raw_upload(dev, slot->buffer, src, offset, size);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = resident_slot_add_range(slot, offset, size);
        if (status == SULFUR_STATUS_SUCCESS) {
            slot->state = SULFUR_RESIDENT_VALID;
            ++slot->generation;
            if (elapsed_seconds != NULL) {
                *elapsed_seconds += scheduler_now() - t0;
            }
            if (bytes_transferred != NULL) {
                *bytes_transferred += size;
            }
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
    if (!resident_slot_range_valid(slot, offset, size)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double t0 = scheduler_now();
    const sulfur_status status = resident_raw_readback(dev, slot->buffer, dst, offset, size);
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
    slot->valid_range_count = 0U;
    const uint64_t clamped = valid_bytes <= slot->capacity ? valid_bytes : slot->capacity;
    if (clamped > 0U && resident_slot_add_range(slot, 0U, clamped) == SULFUR_STATUS_SUCCESS) {
        slot->state = SULFUR_RESIDENT_DIRTY;
    } else {
        slot->state = SULFUR_RESIDENT_UNINITIALIZED;
    }
    ++slot->generation;
}

sulfur_status sulfur_scheduler_resident_mark_range(sulfur_scheduler *scheduler,
                                                   size_t device_index,
                                                   uint32_t slot_index,
                                                   uint64_t offset,
                                                   uint64_t size)
{
    if (scheduler == NULL || device_index >= scheduler->count ||
        slot_index >= SULFUR_SCHEDULER_RESIDENT_SLOTS || size == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_resident_slot *slot = &scheduler->devices[device_index].resident_slots[slot_index];
    if (slot->buffer == NULL || offset > slot->capacity || size > slot->capacity - offset) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_status st = resident_slot_add_range(slot, offset, size);
    if (st == SULFUR_STATUS_SUCCESS) {
        slot->state = SULFUR_RESIDENT_DIRTY;
        ++slot->generation;
    }
    return st;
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
    sulfur_scheduler_device *src_dev = &scheduler->devices[src_device_index];
    sulfur_scheduler_device *dst_dev = &scheduler->devices[dst_device_index];
    sulfur_resident_slot *src = &src_dev->resident_slots[src_slot];
    sulfur_resident_slot *dst = &dst_dev->resident_slots[dst_slot];
    if (src->buffer == NULL || dst->buffer == NULL ||
        src->state == SULFUR_RESIDENT_UNINITIALIZED) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!resident_slot_range_valid(src, src_offset, size) ||
        dst_offset > dst->capacity || size > dst->capacity - dst_offset) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double t0 = scheduler_now();
    if (src_device_index == dst_device_index) {
        sulfur_status st = sulfur_buffer_copy(src->buffer, src_offset,
                                              dst->buffer, dst_offset, size);
        if (st == SULFUR_STATUS_SUCCESS) {
            st = resident_slot_add_range(dst, dst_offset, size);
            if (st == SULFUR_STATUS_SUCCESS) {
                dst->state = SULFUR_RESIDENT_VALID;
                ++dst->generation;
                if (elapsed_seconds != NULL) {
                    *elapsed_seconds += scheduler_now() - t0;
                }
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
        status = resident_raw_readback(src_dev, src->buffer, bounce, src_offset + done, chunk);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = resident_raw_upload(dst_dev, dst->buffer, bounce, dst_offset + done, chunk);
        }
        done += chunk;
    }
    free(bounce);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = resident_slot_add_range(dst, dst_offset, size);
        if (status == SULFUR_STATUS_SUCCESS) {
            dst->state = SULFUR_RESIDENT_VALID;
            ++dst->generation;
            if (elapsed_seconds != NULL) {
                *elapsed_seconds += scheduler_now() - t0;
            }
            if (cross_device_bytes != NULL) {
                *cross_device_bytes += size;
            }
        }
    }
    return status;
}

static double resident_device_estimate(const sulfur_scheduler_device *cand,
                                       const sulfur_compute_program *program,
                                       uint64_t profile_key,
                                       uint64_t element_count,
                                       uint64_t total_buffer_bytes)
{
    for (uint32_t p = 0U; p < cand->profile_count; ++p) {
        const sulfur_scheduler_profile *prof = &cand->profiles[p];
        if (prof->program_id == program->id && prof->profile_key == profile_key &&
            prof->layout == SULFUR_SCHEDULER_RESIDENT_LAYOUT && prof->samples != 0U) {
            const double bias = prof->bias_scale > 0.0 ? prof->bias_scale : 1.0;
            const double var = fmax(prof->variable_seconds_per_element,
                                    prof->seconds_per_element / 64.0);
            const double est = bias * (prof->fixed_seconds + var * (double)element_count);
            return est > 1.0e-6 ? est : 1.0e-6;
        }
    }
    for (uint32_t p = 0U; p < cand->profile_count; ++p) {
        const sulfur_scheduler_profile *prof = &cand->profiles[p];
        if (prof->program_id == program->id && prof->profile_key == profile_key &&
            prof->samples != 0U) {
            const double bias = prof->bias_scale > 0.0 ? prof->bias_scale : 1.0;
            const double var = fmax(prof->variable_seconds_per_element,
                                    prof->seconds_per_element / 64.0);
            const double est = bias * (prof->fixed_seconds + var * (double)element_count);
            return est > 1.0e-6 ? est : 1.0e-6;
        }
    }
    const double base_fixed = cand->info.type == SULFUR_DEVICE_TYPE_DISCRETE_GPU ? 0.0008
                            : cand->info.type == SULFUR_DEVICE_TYPE_INTEGRATED_GPU ? 0.0020
                            : 0.0150;
    const double bw = cand->info.type == SULFUR_DEVICE_TYPE_DISCRETE_GPU ? 32.0e9
                    : cand->info.type == SULFUR_DEVICE_TYPE_INTEGRATED_GPU ? 12.0e9
                    : 4.0e9;
    const double est = base_fixed + (double)total_buffer_bytes / bw;
    return est > 1.0e-6 ? est : 1.0e-6;
}

static uint64_t resident_reusable_bytes(const sulfur_scheduler_device *cand)
{
    uint64_t sum = 0U;
    for (uint32_t s = 0U; s < SULFUR_SCHEDULER_RESIDENT_SLOTS; ++s) {
        if (cand->resident_slots[s].buffer != NULL) {
            sum += cand->resident_slots[s].capacity;
        }
    }
    return sum;
}

sulfur_status sulfur_scheduler_select_devices(sulfur_scheduler *scheduler,
                                              const sulfur_compute_program *program,
                                              uint64_t profile_key,
                                              uint64_t element_count,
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
        out_count == NULL || max_devices == 0U || element_count == 0U ||
        largest_buffer_bytes == 0U || total_buffer_bytes < largest_buffer_bytes) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out_count = 0U;
    if (scheduler->count == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    size_t *eligible_idx = calloc(scheduler->count, sizeof(*eligible_idx));
    double *eligible_est = calloc(scheduler->count, sizeof(*eligible_est));
    if (eligible_idx == NULL || eligible_est == NULL) {
        free(eligible_idx);
        free(eligible_est);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_scheduler_workload workload = {
        .program = (sulfur_compute_program *)program,
        .element_count = element_count,
        .profile_key = profile_key,
    };
    size_t eligible_n = 0U;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        const sulfur_scheduler_device *cand = &scheduler->devices[i];
        if (!scheduler_supported(cand, &workload) ||
            cand->info.limits.max_storage_buffer_range < largest_buffer_bytes) {
            continue;
        }
        uint64_t available = sulfur_scheduler_device_available_bytes(cand, true);
        const uint64_t reusable = resident_reusable_bytes(cand);
        if (cand->memory_budget_override == 0U) {
            available = available > UINT64_MAX - reusable ? UINT64_MAX : available + reusable;
        } else {
            const uint64_t cap = cand->memory_budget_override;
            const uint64_t plus = available > UINT64_MAX - reusable
                ? UINT64_MAX : available + reusable;
            available = plus < cap ? plus : cap;
        }
        /* Account for resident buffers + staging headroom when device-local is not host-visible. */
        const uint64_t staging_need = largest_buffer_bytes < (64ULL * 1024ULL * 1024ULL)
            ? largest_buffer_bytes : (64ULL * 1024ULL * 1024ULL);
        const bool shared_physical = cand->info.type != SULFUR_DEVICE_TYPE_DISCRETE_GPU;
        const uint64_t required_bytes = shared_physical && total_buffer_bytes <= UINT64_MAX - staging_need
            ? total_buffer_bytes + staging_need : total_buffer_bytes;
        if (available < required_bytes) {
            continue;
        }
        eligible_idx[eligible_n] = i;
        eligible_est[eligible_n] = resident_device_estimate(cand, program, profile_key,
                                                            element_count, total_buffer_bytes);
        ++eligible_n;
    }
    if (eligible_n == 0U) {
        free(eligible_idx);
        free(eligible_est);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (size_t i = 0U; i < eligible_n; ++i) {
        for (size_t j = i + 1U; j < eligible_n; ++j) {
            if (eligible_est[j] < eligible_est[i]) {
                const double te = eligible_est[i];
                eligible_est[i] = eligible_est[j];
                eligible_est[j] = te;
                const size_t ti = eligible_idx[i];
                eligible_idx[i] = eligible_idx[j];
                eligible_idx[j] = ti;
            }
        }
    }
    const double best_single = eligible_est[0];
    size_t chosen = 1U;
    if (allow_heterogeneous && eligible_n >= 2U && max_devices >= 2U && element_count >= 2U) {
        const double comm_cost = (double)comm_bytes_per_step * (double)steps / 6.0e9 +
                                 0.00025 * (double)steps;
        double rate_sum = 1.0 / eligible_est[0];
        for (size_t k = 1U; k < eligible_n && k < max_devices && (k + 1U) <= element_count; ++k) {
            const double new_rate = rate_sum + 1.0 / eligible_est[k];
            const double candidate_share = (1.0 / eligible_est[k]) / new_rate;
            if ((uint64_t)llround((double)element_count * candidate_share) == 0U) {
                break;
            }
            const double hetero_time = (1.0 / new_rate) + comm_cost;
            if (hetero_time < best_single * 0.92) {
                rate_sum = new_rate;
                chosen = k + 1U;
            } else {
                break;
            }
        }
    }
    size_t opened = 0U;
    double total_rate = 0.0;
    for (size_t i = 0U; i < chosen; ++i) {
        const sulfur_status st = scheduler_ensure_device_open(scheduler, eligible_idx[i],
                                                              program->required_features);
        if (st != SULFUR_STATUS_SUCCESS) {
            if (opened == 0U && i + 1U == chosen) {
                free(eligible_idx);
                free(eligible_est);
                return st;
            }
            continue;
        }
        eligible_idx[opened] = eligible_idx[i];
        eligible_est[opened] = eligible_est[i];
        total_rate += 1.0 / eligible_est[opened];
        ++opened;
    }
    if (opened == 0U) {
        free(eligible_idx);
        free(eligible_est);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    /* Drop any trailing devices that would receive zero elements after rounding. */
    while (opened > 1U) {
        const double last_share = (1.0 / eligible_est[opened - 1U]) / total_rate;
        if ((uint64_t)llround((double)element_count * last_share) >= 1U) {
            break;
        }
        total_rate -= 1.0 / eligible_est[opened - 1U];
        --opened;
    }
    for (size_t i = 0U; i < opened; ++i) {
        out_indices[i] = eligible_idx[i];
        out_shares[i] = (1.0 / eligible_est[i]) / total_rate;
    }
    *out_count = opened;
    free(eligible_idx);
    free(eligible_est);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scheduler_resident_device(sulfur_scheduler *scheduler,
                                              const sulfur_compute_program *program,
                                              uint64_t profile_key,
                                              uint64_t element_count,
                                              uint64_t largest_buffer_bytes,
                                              uint64_t total_buffer_bytes,
                                              sulfur_device **device,
                                              size_t *index)
{
    if (scheduler == NULL || program == NULL || device == NULL || index == NULL ||
        element_count == 0U || largest_buffer_bytes == 0U ||
        total_buffer_bytes < largest_buffer_bytes) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *device = NULL;
    *index = SIZE_MAX;
    size_t selected_idx = SIZE_MAX;
    double share = 0.0;
    size_t count = 0U;
    const sulfur_status st = sulfur_scheduler_select_devices(
        scheduler, program, profile_key, element_count, largest_buffer_bytes,
        total_buffer_bytes, 0U, 1U, false, 1U, &selected_idx, &share, &count);
    if (st != SULFUR_STATUS_SUCCESS || count == 0U) {
        return st == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_UNSUPPORTED : st;
    }
    *device = scheduler->devices[selected_idx].device;
    *index = selected_idx;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scheduler_resident_observe(sulfur_scheduler *scheduler,
                                       size_t device_index,
                                       const sulfur_compute_program *program,
                                       uint64_t profile_key,
                                       uint64_t element_count,
                                       double upload_seconds,
                                       double compute_host_seconds,
                                       double compute_device_seconds,
                                       double readback_seconds,
                                       bool device_time_available)
{
    if (scheduler == NULL || program == NULL || device_index >= scheduler->count ||
        element_count == 0U) {
        return;
    }
    sulfur_scheduler_device *dev = &scheduler->devices[device_index];
    sulfur_scheduler_profile_load(dev, program, profile_key, SULFUR_SCHEDULER_RESIDENT_LAYOUT);
    sulfur_scheduler_observe(dev, element_count, upload_seconds, compute_host_seconds,
                             compute_device_seconds, readback_seconds, device_time_available);
    sulfur_scheduler_profile_store(dev, program, profile_key, SULFUR_SCHEDULER_RESIDENT_LAYOUT);
}

static void scheduler_dispatch_phase(sulfur_scheduler *scheduler,
                                     sulfur_scheduler_run *run,
                                     sulfur_scheduler_result *result,
                                     double *exec_seconds)
{
    size_t participants = 0U;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        run->workers[i].started = false;
        if (!result->devices[i].eligible || run->workers[i].target == 0U) {
            continue;
        }
        if (run->workers[i].reserved_count == 0U &&
            (run->exploring || run->next == run->workload->element_count)) {
            continue;
        }
        run->workers[i].run = run;
        run->workers[i].index = i;
        run->workers[i].started = true;
        ++participants;
    }
    if (participants == 0U) {
        return;
    }
    const double phase_started = scheduler_now();
    if (participants == 1U) {
        for (size_t i = 0U; i < scheduler->count; ++i) {
            if (run->workers[i].started) {
                (void)sulfur_scheduler_worker_run(&run->workers[i]);
                break;
            }
        }
    } else {
        pthread_mutex_lock(&scheduler->worker_mutex);
        for (size_t i = 0U; i < scheduler->count; ++i) {
            if (!run->workers[i].started || scheduler->threads[i].started) {
                continue;
            }
            sulfur_scheduler_thread *thread = &scheduler->threads[i];
            thread->scheduler = scheduler;
            thread->index = i;
            thread->seen_generation = scheduler->generation;
            if (pthread_create(&thread->handle, NULL, scheduler_thread_run, thread) != 0) {
                run->error = SULFUR_STATUS_INITIALIZATION_FAILED;
                break;
            }
            thread->started = true;
            ++result->worker_creations;
        }
        if (run->error == SULFUR_STATUS_SUCCESS) {
            scheduler->pending = participants;
            ++scheduler->generation;
            (void)pthread_cond_broadcast(&scheduler->worker_ready);
            while (scheduler->pending != 0U) {
                (void)pthread_cond_wait(&scheduler->worker_done, &scheduler->worker_mutex);
            }
        }
        pthread_mutex_unlock(&scheduler->worker_mutex);
    }
    *exec_seconds += scheduler_now() - phase_started;
}

static bool scheduler_allocate_assigned_buffers(sulfur_scheduler *scheduler,
                                                const sulfur_scheduler_workload *workload,
                                                sulfur_scheduler_worker *workers,
                                                sulfur_scheduler_result *result,
                                                uint64_t remaining_denominator,
                                                bool *capacity_changed)
{
    bool any_failed = false;
    *capacity_changed = false;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        if (!result->devices[i].eligible || workers[i].target == 0U ||
            workers[i].reserved_count == 0U) {
            continue;
        }
        sulfur_scheduler_device *device = &scheduler->devices[i];
        const double buffer_started = scheduler_now();
        uint64_t capacity = workers[i].capacity;
        uint64_t target_elements = workers[i].reserved_count;
        if (remaining_denominator > 0U && remaining_denominator < workload->element_count) {
            const double share = (double)workers[i].reserved_count / (double)remaining_denominator;
            const uint64_t projected = (uint64_t)ceil(share * (double)workload->element_count);
            if (projected > target_elements) {
                target_elements = projected < workload->element_count
                    ? projected : workload->element_count;
            }
        }
        uint64_t needed = target_elements < capacity ? target_elements : capacity;
        sulfur_status st = sulfur_scheduler_buffers(device, workload, needed, capacity,
                                                    &result->devices[i]);
        if (st == SULFUR_STATUS_ALLOCATION_FAILED) {
            sulfur_scheduler_evict_idle(scheduler, i, false, true);
            st = sulfur_scheduler_buffers(device, workload, needed, capacity, &result->devices[i]);
        }
        while (st == SULFUR_STATUS_ALLOCATION_FAILED && capacity > 1U) {
            capacity /= 2U;
            needed = workers[i].reserved_count < capacity ? workers[i].reserved_count : capacity;
            st = sulfur_scheduler_buffers(device, workload, needed, capacity, &result->devices[i]);
            *capacity_changed = true;
        }
        const double setup_dt = scheduler_now() - buffer_started;
        result->devices[i].buffer_setup_seconds += setup_dt;
        result->initialization_seconds += setup_dt;
        if (st != SULFUR_STATUS_SUCCESS) {
            result->devices[i].exclusion_reason = "partition allocation failed";
            workers[i].target = 0U;
            workers[i].reserved_count = 0U;
            any_failed = true;
        } else {
            workers[i].capacity = capacity;
            workers[i].target = capacity;
        }
    }
    return !any_failed;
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
        uint64_t preferred_cap = 0U;
        const uint64_t legal_cap = sulfur_scheduler_device_capacity(device, workload, &preferred_cap);
        if (legal_cap == 0U) {
            detail->exclusion_reason = "partition buffer or memory limits";
            continue;
        }
        workers[i].capacity = preferred_cap != 0U ? preferred_cap : legal_cap;
        sulfur_scheduler_profile_load(device, workload->program, workload->profile_key, layout);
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
        if (device->profile_program_id == workload->program->id &&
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
        if (device->program_id != workload->program->id && device->pipeline != NULL) {
            (void)sulfur_compute_pipeline_destroy(device->pipeline);
            device->pipeline = NULL;
            device->program_id = 0U;
        }
        if (device->device == NULL) {
            status = scheduler_ensure_device_open(scheduler, i,
                                                  workload->program->required_features);
        }
        if (status == SULFUR_STATUS_SUCCESS && device->pipeline == NULL) {
            status = sulfur_compute_prepare(workload->program, device->device, &device->pipeline);
            if (status == SULFUR_STATUS_SUCCESS) {
                device->program_id = workload->program->id;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            result->devices[i].exclusion_reason = "logical device or pipeline setup failed";
            workers[i].target = 0U;
            status = SULFUR_STATUS_SUCCESS;
            continue;
        }
        workers[i].target = workers[i].capacity;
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
    bool unprofiled = false;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        unprofiled |= workers[i].target != 0U &&
                      scheduler->devices[i].profile_samples == 0U;
    }
    const bool explored = active > 1U && unprofiled && workload->element_count >= 2U;
    double exec_seconds = 0.0;
    if (explored) {
        run.exploring = true;
        uint64_t probe_target = workload->element_count / (2U * active);
        if (probe_target == 0U) {
            probe_target = 1U;
        }
        if (probe_target > 4096U) {
            probe_target = 4096U;
        }
        for (size_t i = 0U; i < scheduler->count && run.next < workload->element_count; ++i) {
            if (workers[i].target == 0U) {
                continue;
            }
            uint64_t probe = probe_target;
            if (probe > workers[i].capacity) {
                probe = workers[i].capacity;
            }
            if (probe > workload->element_count - run.next) {
                probe = workload->element_count - run.next;
            }
            workers[i].reserved_first = run.next;
            workers[i].reserved_count = probe;
            run.next += probe;
            result->devices[i].assigned_elements += probe;
        }
        bool cap_changed = false;
        (void)scheduler_allocate_assigned_buffers(scheduler, workload, workers, result, 0U,
                                                  &cap_changed);
        /* Reconcile if any device failed probe buffer allocation before executing probes. */
        uint64_t assigned_probe = 0U;
        for (size_t i = 0U; i < scheduler->count; ++i) {
            if (workers[i].target == 0U) {
                workers[i].reserved_count = 0U;
                result->devices[i].assigned_elements = 0U;
            } else {
                workers[i].reserved_first = assigned_probe;
                assigned_probe += workers[i].reserved_count;
                result->devices[i].assigned_elements = workers[i].reserved_count;
            }
        }
        run.next = assigned_probe;
        if (assigned_probe == 0U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        scheduler_dispatch_phase(scheduler, &run, result, &exec_seconds);
        if (run.error == SULFUR_STATUS_SUCCESS && run.next < workload->element_count) {
            const uint64_t remaining = workload->element_count - run.next;
            run.exploring = false;
            sulfur_scheduler_plan(&run);
            if (!scheduler_allocate_assigned_buffers(scheduler, workload, workers, result,
                                                     remaining, &cap_changed)) {
                /* Re-plan remaining elements onto surviving devices if any device failed alloc. */
                run.next = assigned_probe;
                for (size_t i = 0U; i < scheduler->count; ++i) {
                    result->devices[i].assigned_elements = result->devices[i].completed_elements;
                }
                sulfur_scheduler_plan(&run);
                (void)scheduler_allocate_assigned_buffers(scheduler, workload, workers, result,
                                                          remaining, &cap_changed);
            }
            scheduler_dispatch_phase(scheduler, &run, result, &exec_seconds);
        }
    } else if (unprofiled) {
        for (size_t i = 0U; i < scheduler->count; ++i) {
            if (workers[i].target != 0U) {
                workers[i].reserved_first = 0U;
                workers[i].reserved_count = workers[i].capacity < workload->element_count
                    ? workers[i].capacity : workload->element_count;
                run.next = workers[i].reserved_count;
                result->devices[i].assigned_elements = workers[i].reserved_count;
                break;
            }
        }
        bool cap_changed = false;
        if (!scheduler_allocate_assigned_buffers(scheduler, workload, workers, result, 0U,
                                                 &cap_changed)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (cap_changed) {
            for (size_t i = 0U; i < scheduler->count; ++i) {
                if (workers[i].target != 0U && workers[i].reserved_count != 0U) {
                    workers[i].reserved_count = workers[i].capacity < workload->element_count
                        ? workers[i].capacity : workload->element_count;
                    run.next = workers[i].reserved_count;
                    result->devices[i].assigned_elements = workers[i].reserved_count;
                }
            }
        }
        scheduler_dispatch_phase(scheduler, &run, result, &exec_seconds);
    } else {
        sulfur_scheduler_plan(&run);
        bool cap_changed = false;
        if (!scheduler_allocate_assigned_buffers(scheduler, workload, workers, result, 0U,
                                                 &cap_changed)) {
            run.next = 0U;
            for (size_t i = 0U; i < scheduler->count; ++i) {
                result->devices[i].assigned_elements = 0U;
            }
            sulfur_scheduler_plan(&run);
            if (!scheduler_allocate_assigned_buffers(scheduler, workload, workers, result, 0U,
                                                     &cap_changed)) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
        }
        scheduler_dispatch_phase(scheduler, &run, result, &exec_seconds);
    }
    result->execution_seconds = exec_seconds;
    for (size_t i = 0U; i < scheduler->count; ++i) {
        sulfur_scheduler_device_result *detail = &result->devices[i];
        result->completed_elements += detail->completed_elements;
        result->partitions += detail->partitions;
        if (detail->partitions != 0U) {
            detail->participated = true;
            ++result->participating_devices;
            const double active_time = detail->upload_seconds + detail->compute_host_seconds +
                                       detail->readback_seconds;
            if (active_time > 0.0) {
                detail->observed_elements_per_second = detail->completed_elements / active_time;
            }
        }
        if (scheduler->devices[i].device != NULL) {
            sulfur_scheduler_device *device = &scheduler->devices[i];
            sulfur_buffer_info info;
            for (uint32_t j = 0U; j < device->buffer_count; ++j) {
                if (sulfur_buffer_get_info(device->buffers[j], &info) == SULFUR_STATUS_SUCCESS) {
                    detail->active_buffer_bytes += info.allocated_size;
                }
            }
            for (uint32_t j = 0U; j < SULFUR_SCHEDULER_RESIDENT_SLOTS; ++j) {
                if (device->resident_slots[j].buffer != NULL &&
                    sulfur_buffer_get_info(device->resident_slots[j].buffer, &info) ==
                        SULFUR_STATUS_SUCCESS) {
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
            if (device->resident_upload_staging != NULL &&
                sulfur_buffer_get_info(device->resident_upload_staging, &info) ==
                    SULFUR_STATUS_SUCCESS) {
                detail->staging_bytes += info.allocated_size;
            }
            if (device->resident_readback_staging != NULL &&
                sulfur_buffer_get_info(device->resident_readback_staging, &info) ==
                    SULFUR_STATUS_SUCCESS) {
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
};

typedef struct native_pool_worker_arg {
    sulfur_native_pool *pool;
    uint32_t index;
} native_pool_worker_arg;

static void native_pool_run_slice(sulfur_native_parallel_fn fn, void *user, uint64_t total,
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

sulfur_native_pool *sulfur_native_pool_create(uint32_t thread_count)
{
    if (thread_count == 0U) {
        const long online = sysconf(_SC_NPROCESSORS_ONLN);
        thread_count = (online > 0 && online <= 64) ? (uint32_t)online :
                       (online > 64 ? 64U : 1U);
    }
    if (thread_count > 64U) {
        thread_count = 64U;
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
    const uint64_t max_useful = (total_items + min_items_per_worker - 1U) / min_items_per_worker;
    if (max_useful < (uint64_t)workers) {
        workers = (uint32_t)max_useful;
    }
    if (workers <= 1U || pool == NULL || pool->thread_count <= 1U) {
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
    return workers;
}
