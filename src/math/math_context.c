#define _POSIX_C_SOURCE 200809L

#include "math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

double sulfur_math_now(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0.0;
    }
    return (double)now.tv_sec + (double)now.tv_nsec / 1.0e9;
}

void sulfur_math_begin_operation(sulfur_math_context *context)
{
    if (context == NULL) {
        return;
    }
    context->operation_active = true;
    context->last_diagnostics = (sulfur_math_diagnostics){0};
    if (context->operation_devices != NULL) {
        memset(context->operation_devices, 0, context->operation_device_count * sizeof(bool));
    }
}

void sulfur_math_end_operation(sulfur_math_context *context, double started)
{
    if (context == NULL) {
        return;
    }
    context->operation_active = false;
    if (context->last_diagnostics.path != SULFUR_MATH_EXECUTION_NONE) {
        context->last_diagnostics.elapsed_seconds = sulfur_math_now() - started;
    }
}

sulfur_status sulfur_math_context_create(sulfur_math_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    sulfur_math_context *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->policy = sulfur_scheduler_policy_create();
    if (created->policy == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->executor = (sulfur_math_executor){
        .context = created,
        .matrix_multiply = sulfur_matrix_multiply,
        .fft_f32 = sulfur_fft_1d_f32,
        .intersect_triangles_f64 = sulfur_ray_intersect_triangles_f64,
    };
    *context = created;
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_math_executor *sulfur_math_context_executor(sulfur_math_context *context)
{
    return context != NULL ? &context->executor : NULL;
}

void sulfur_math_context_destroy(sulfur_math_context *context)
{
    if (context == NULL) {
        return;
    }
    for (size_t i = 0U; i < 4U; ++i) {
        sulfur_buffer_destroy(context->sort_buffers[i]);
        sulfur_buffer_destroy(context->sort_scan_buffers[i]);
    }
    sulfur_buffer_destroy(context->sort_upload_staging);
    sulfur_buffer_destroy(context->sort_readback_staging);
    sulfur_buffer_destroy(context->sort_flag_buffer);
    for (size_t i = 0U; i < 8U; ++i) {
        if (context->sort_pipelines[i] != NULL) {
            (void)sulfur_compute_pipeline_destroy(context->sort_pipelines[i]);
        }
    }
    sulfur_ray_query_cache_destroy(context);
    sulfur_scheduler_policy_destroy(context->policy);
    sulfur_scheduler_destroy(context->scheduler);
    context->scheduler = NULL;
    for (size_t i = 0U; i < SULFUR_MATH_PROG_COUNT; ++i) {
        if (context->programs[i] != NULL) {
            (void)sulfur_compute_program_destroy(context->programs[i]);
            context->programs[i] = NULL;
        }
    }
    free(context->operation_devices);
    free(context);
}

sulfur_status sulfur_math_last_diagnostics(const sulfur_math_context *context,
                                           sulfur_math_diagnostics *diagnostics)
{
    if (context == NULL || diagnostics == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *diagnostics = context->last_diagnostics;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_math_last_sort_diagnostics(const sulfur_math_context *context,
                                                sulfur_sort_diagnostics *diagnostics)
{
    if (context == NULL || diagnostics == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *diagnostics = context->last_sort_diagnostics;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_math_get_program(sulfur_math_context *context,
                                      sulfur_math_program_id id,
                                      const sulfur_compute_program_desc *desc,
                                      sulfur_compute_program **program)
{
    if (context == NULL || desc == NULL || program == NULL || id >= SULFUR_MATH_PROG_COUNT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->programs[id] == NULL) {
        const sulfur_status status = sulfur_compute_program_create(desc, &context->programs[id]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    *program = context->programs[id];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_math_execute_scheduled(sulfur_math_context *context,
                                            sulfur_math_op_class op_class,
                                            bool fp64,
                                            double work_ops,
                                            uint64_t transfer_bytes,
                                            const sulfur_scheduler_workload *workload)
{
    if (context == NULL || workload == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->scheduler_unavailable) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (context->scheduler == NULL) {
        const sulfur_status created = sulfur_scheduler_create(&context->scheduler);
        if (created == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
            created == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
            context->scheduler_unavailable = true;
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (created != SULFUR_STATUS_SUCCESS) {
            return created;
        }
    }
    sulfur_scheduler_result result = {0};
    const sulfur_status status = sulfur_scheduler_execute_adaptive(context->scheduler, context->policy,
        op_class, fp64, work_ops, transfer_bytes, workload, &result);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_scheduler_result_destroy(&result);
        return status;
    }
    double upload = 0.0;
    double compute_host = 0.0;
    double compute_device = 0.0;
    double readback = 0.0;
    for (size_t i = 0U; i < result.device_result_count; ++i) {
        if (!result.devices[i].participated) {
            continue;
        }
        if (result.devices[i].upload_seconds > upload) {
            upload = result.devices[i].upload_seconds;
        }
        if (result.devices[i].compute_host_seconds > compute_host) {
            compute_host = result.devices[i].compute_host_seconds;
        }
        if (result.devices[i].compute_device_seconds > compute_device) {
            compute_device = result.devices[i].compute_device_seconds;
        }
        if (result.devices[i].readback_seconds > readback) {
            readback = result.devices[i].readback_seconds;
        }
    }
    sulfur_math_diagnostics stage = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_SCHEDULED,
        .elapsed_seconds = result.elapsed_seconds,
        .initialization_seconds = result.initialization_seconds,
        .upload_seconds = upload,
        .compute_host_seconds = compute_host,
        .compute_device_seconds = compute_device,
        .readback_seconds = readback,
        .discovered_devices = result.discovered_devices,
        .eligible_devices = result.eligible_devices,
        .participating_devices = result.participating_devices,
        .partitions = result.partitions,
        .scheduled_stages = 1U,
        .worker_creations = result.worker_creations,
        .queue_submissions = result.partitions - result.native_workers,
        .dispatches = result.partitions - result.native_workers,
        .native_workers = result.native_workers,
        .upload_bytes = transfer_bytes,
    };
    for (size_t i = 0U; i < result.device_result_count; ++i) {
        const sulfur_scheduler_device_result *device = &result.devices[i];
        stage.buffer_allocations += device->buffer_allocations;
        stage.buffer_reuses += device->buffer_reuses;
        stage.buffer_setup_seconds += device->buffer_setup_seconds;
        stage.peak_allocated_bytes += device->peak_allocated_bytes;
        stage.retained_allocated_bytes += device->retained_allocated_bytes;
        stage.active_buffer_bytes += device->active_buffer_bytes;
        stage.cached_buffer_bytes += device->cached_buffer_bytes;
        stage.staging_bytes += device->staging_bytes;
    }
    if (context->operation_active) {
        sulfur_math_diagnostics *aggregate = &context->last_diagnostics;
        aggregate->path = SULFUR_MATH_EXECUTION_SCHEDULED;
        aggregate->elapsed_seconds += stage.elapsed_seconds;
        aggregate->initialization_seconds += stage.initialization_seconds;
        aggregate->upload_seconds += stage.upload_seconds;
        aggregate->compute_host_seconds += stage.compute_host_seconds;
        aggregate->compute_device_seconds += stage.compute_device_seconds;
        aggregate->readback_seconds += stage.readback_seconds;
        aggregate->partitions += stage.partitions;
        aggregate->scheduled_stages += 1U;
        aggregate->native_workers = aggregate->native_workers > stage.native_workers
            ? aggregate->native_workers : stage.native_workers;
        aggregate->queue_submissions += stage.queue_submissions;
        aggregate->dispatches += stage.dispatches;
        aggregate->upload_bytes += stage.upload_bytes;
        aggregate->readback_bytes += stage.readback_bytes;
        aggregate->buffer_allocations += stage.buffer_allocations;
        aggregate->buffer_reuses += stage.buffer_reuses;
        aggregate->worker_creations += stage.worker_creations;
        aggregate->buffer_setup_seconds += stage.buffer_setup_seconds;
        aggregate->retained_allocated_bytes = stage.retained_allocated_bytes;
        aggregate->active_buffer_bytes = stage.active_buffer_bytes;
        aggregate->cached_buffer_bytes = stage.cached_buffer_bytes;
        aggregate->staging_bytes = stage.staging_bytes;
        if (stage.peak_allocated_bytes > aggregate->peak_allocated_bytes) {
            aggregate->peak_allocated_bytes = stage.peak_allocated_bytes;
        }
        if (stage.discovered_devices > aggregate->discovered_devices) {
            aggregate->discovered_devices = stage.discovered_devices;
        }
        if (stage.eligible_devices > aggregate->eligible_devices) {
            aggregate->eligible_devices = stage.eligible_devices;
        }
        if (result.device_result_count > context->operation_device_count) {
            bool *devices = realloc(context->operation_devices,
                                    result.device_result_count * sizeof(*devices));
            if (devices != NULL) {
                memset(devices + context->operation_device_count, 0,
                       (result.device_result_count - context->operation_device_count) *
                       sizeof(*devices));
                context->operation_devices = devices;
                context->operation_device_count = result.device_result_count;
            }
        }
        if (context->operation_device_count >= result.device_result_count) {
            for (size_t i = 0U; i < result.device_result_count; ++i) {
                if (result.devices[i].participated && !context->operation_devices[i]) {
                    context->operation_devices[i] = true;
                    ++aggregate->participating_devices;
                }
            }
        } else if (stage.participating_devices > aggregate->participating_devices) {
            aggregate->participating_devices = stage.participating_devices;
        }
    } else {
        context->last_diagnostics = stage;
    }
    if (result.native_workers == 0U) {
        sulfur_scheduler_observe_device(context->policy, op_class, fp64, work_ops, transfer_bytes,
            compute_device, compute_host, upload + readback, result.elapsed_seconds,
            stage.buffer_allocations > 0U || result.initialization_seconds > .005 ||
                result.partitions > result.participating_devices);
    }
    sulfur_scheduler_result_destroy(&result);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_math_record_native_ex(sulfur_math_context *context,
                                  sulfur_math_op_class op_class,
                                  bool fp64,
                                  double work_ops,
                                  uint64_t transfer_bytes,
                                  double elapsed_seconds,
                                  uint32_t native_workers,
                                  const char *variant,
                                  const char *selection_reason,
                                  const char *exclusion_reason)
{
    if (context == NULL) {
        return;
    }
    (void)transfer_bytes;
    char saved_exclusion[128] = {0};
    if (exclusion_reason != NULL && exclusion_reason[0] != '\0') {
        snprintf(saved_exclusion, sizeof(saved_exclusion), "%s", exclusion_reason);
    } else if (context->last_diagnostics.exclusion_reason[0] != '\0') {
        snprintf(saved_exclusion, sizeof(saved_exclusion), "%s",
                 context->last_diagnostics.exclusion_reason);
    }
    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_NATIVE,
        .elapsed_seconds = elapsed_seconds,
        .native_workers = native_workers > 0U ? native_workers : 1U,
    };
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant), "%s",
             (variant != NULL && variant[0] != '\0')
                 ? variant
                 : (native_workers > 1U ? "native-multi" : "native-single"));
    if (selection_reason != NULL && selection_reason[0] != '\0') {
        snprintf(context->last_diagnostics.selection_reason,
                 sizeof(context->last_diagnostics.selection_reason), "%s", selection_reason);
    } else {
        snprintf(context->last_diagnostics.selection_reason,
                 sizeof(context->last_diagnostics.selection_reason), "%s",
                 native_workers > 1U ? "selected native multithreaded execution"
                                     : "selected native single-threaded execution");
    }
    if (saved_exclusion[0] != '\0') {
        snprintf(context->last_diagnostics.exclusion_reason,
                 sizeof(context->last_diagnostics.exclusion_reason), "%s", saved_exclusion);
    }
    sulfur_scheduler_observe_native(context->policy, op_class, fp64, work_ops, elapsed_seconds, native_workers);
}

void sulfur_math_record_native(sulfur_math_context *context,
                               sulfur_math_op_class op_class,
                               bool fp64,
                               double work_ops,
                               uint64_t transfer_bytes,
                               double elapsed_seconds)
{
    sulfur_math_record_native_ex(context, op_class, fp64, work_ops, transfer_bytes,
                                 elapsed_seconds, 1U, "native-single", NULL, NULL);
}

static uint64_t math_log2_bucket(uint64_t v)
{
    uint64_t b = 0U;
    while (v > 1U) {
        v >>= 1U;
        ++b;
    }
    return b;
}

uint64_t sulfur_math_workload_key(sulfur_math_op_class op_class,
                                  uint32_t sub_op,
                                  sulfur_math_type type,
                                  uint64_t elements,
                                  uint64_t aux_dim)
{
    const uint64_t eb = math_log2_bucket(elements);
    const uint64_t ab = math_log2_bucket(aux_dim);
    uint64_t k = 0x5354524154ULL; /* "STRAT" namespace distinct from module variant keys */
    k = (k * 1099511628211ULL) ^ (uint64_t)op_class;
    k = (k * 1099511628211ULL) ^ (uint64_t)sub_op;
    k = (k * 1099511628211ULL) ^ (uint64_t)type;
    k = (k * 1099511628211ULL) ^ eb;
    k = (k * 1099511628211ULL) ^ ab;
    return k | (1ULL << 63U);
}

bool sulfur_math_should_schedule(sulfur_math_context *context, sulfur_math_op_class op_class, bool fp64,
    double work_ops, uint64_t transfer_bytes)
{
    return context != NULL && !context->scheduler_unavailable &&
        sulfur_scheduler_prefer_device(context->policy, op_class, fp64, work_ops, transfer_bytes);
}

struct sulfur_native_pool *sulfur_math_get_native_pool(sulfur_math_context *context)
{
    return sulfur_scheduler_native_pool(context != NULL ? context->policy : NULL);
}

sulfur_math_strategy sulfur_math_choose_strategy(sulfur_math_context *context, uint64_t key, double work_ops,
    uint64_t transfer_bytes, bool allow_native_multi, bool allow_scheduled, char *reason, size_t reason_size)
{
    return (sulfur_math_strategy)sulfur_scheduler_choose_strategy(context != NULL ? context->policy : NULL, key,
        work_ops, transfer_bytes, allow_native_multi, allow_scheduled && context != NULL &&
            !context->scheduler_unavailable, reason, reason_size);
}

uint32_t sulfur_math_variant_choose(sulfur_math_context *context, uint64_t key,
    const uint32_t *candidates, uint32_t count)
{
    return sulfur_scheduler_variant_choose(context != NULL ? context->policy : NULL, key, candidates, count);
}

void sulfur_math_variant_observe_ex(sulfur_math_context *context, uint64_t key,
    uint32_t candidate, double seconds, bool cold)
{
    sulfur_scheduler_variant_observe_ex(context != NULL ? context->policy : NULL, key, candidate, seconds, cold);
}

void sulfur_math_variant_observe(sulfur_math_context *context, uint64_t key, uint32_t candidate, double seconds)
{
    sulfur_math_variant_observe_ex(context, key, candidate, seconds, false);
}

void sulfur_math_variant_mark_unavailable(sulfur_math_context *context, uint64_t key, uint32_t candidate)
{
    sulfur_scheduler_variant_mark_unavailable(context != NULL ? context->policy : NULL, key, candidate);
}

bool sulfur_math_variant_has_winner(const sulfur_math_context *context, uint64_t key, uint32_t *winner)
{
    return sulfur_scheduler_variant_has_winner(context != NULL ? context->policy : NULL, key, winner);
}

void sulfur_math_observe_strategy(sulfur_math_context *context,
                                  uint64_t key,
                                  sulfur_math_strategy strategy,
                                  double recurring_seconds,
                                  bool was_cold)
{
    sulfur_math_variant_observe_ex(context, key, (uint32_t)strategy, recurring_seconds, was_cold);
}

void sulfur_math_mark_strategy_unavailable(sulfur_math_context *context,
                                           uint64_t key,
                                           sulfur_math_strategy strategy)
{
    sulfur_math_variant_mark_unavailable(context, key, (uint32_t)strategy);
}

void sulfur_math_evict_idle(sulfur_math_context *context, size_t device_index)
{
    if (context == NULL) {
        return;
    }
    sulfur_ray_query_cache_destroy(context);
    for (size_t i = 0U; i < 4U; ++i) {
        sulfur_buffer_destroy(context->sort_buffers[i]);
        sulfur_buffer_destroy(context->sort_scan_buffers[i]);
        context->sort_buffers[i] = NULL;
        context->sort_scan_buffers[i] = NULL;
    }
    sulfur_buffer_destroy(context->sort_upload_staging);
    sulfur_buffer_destroy(context->sort_readback_staging);
    sulfur_buffer_destroy(context->sort_flag_buffer);
    context->sort_upload_staging = NULL;
    context->sort_readback_staging = NULL;
    context->sort_flag_buffer = NULL;
    context->sort_data_capacity = 0U;
    context->sort_histogram_capacity = 0U;
    context->sort_scan_capacity[0] = 0U;
    context->sort_scan_capacity[1] = 0U;
    context->sort_staging_capacity = 0U;
    if (context->scheduler != NULL) {
        if (device_index < context->scheduler->count) {
            sulfur_scheduler_evict_idle(context->scheduler, device_index, true, true);
        } else {
            for (size_t i = 0U; i < context->scheduler->count; ++i) {
                sulfur_scheduler_evict_idle(context->scheduler, i, true, true);
            }
        }
    }
}

void sulfur_math_test_set_memory_budget(sulfur_math_context *context, uint64_t bytes)
{
    if (context == NULL) {
        return;
    }
    if (context->scheduler == NULL && !context->scheduler_unavailable) {
        if (sulfur_scheduler_create(&context->scheduler) != SULFUR_STATUS_SUCCESS) {
            return;
        }
    }
    if (context->scheduler == NULL) {
        return;
    }
    for (size_t i = 0U; i < context->scheduler->count; ++i) {
        context->scheduler->devices[i].memory_budget_override = bytes;
    }
}
