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
    if (selected->device == NULL) {
        sulfur_compute_capabilities open_features = program->required_features;
        open_features.float_64 |= selected->info.capabilities.float_64;
        open_features.integer_64 |= selected->info.capabilities.integer_64;
        open_features.storage_buffer_float_64 |= selected->info.capabilities.storage_buffer_float_64;
        open_features.storage_buffer_integer_64 |= selected->info.capabilities.storage_buffer_integer_64;
        sulfur_status status = sulfur_device_open(scheduler->context, preferred,
                                                  &open_features, &selected->device);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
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
            sulfur_compute_capabilities open_features = workload->program->required_features;
            open_features.float_64 |= device->info.capabilities.float_64;
            open_features.integer_64 |= device->info.capabilities.integer_64;
            open_features.storage_buffer_float_64 |= device->info.capabilities.storage_buffer_float_64;
            open_features.storage_buffer_integer_64 |= device->info.capabilities.storage_buffer_integer_64;
            status = sulfur_device_open(scheduler->context, i,
                                        &open_features, &device->device);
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
