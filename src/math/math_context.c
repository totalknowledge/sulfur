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

bool sulfur_math_mul_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a != 0U && b > UINT64_MAX / a) {
        return false;
    }
    *out = a * b;
    return true;
}

bool sulfur_math_ranges_partial_overlap(const void *a, const void *b, uint64_t bytes)
{
    if (a == b || bytes == 0U || a == NULL || b == NULL) {
        return false;
    }
    const uintptr_t pa = (uintptr_t)a;
    const uintptr_t pb = (uintptr_t)b;
    if (bytes > UINTPTR_MAX - pa || bytes > UINTPTR_MAX - pb) {
        return true;
    }
    return pa < pb + bytes && pb < pa + bytes;
}

bool sulfur_math_ranges_overlap(const void *a, uint64_t a_bytes,
                                const void *b, uint64_t b_bytes)
{
    if (a == NULL || b == NULL || a_bytes == 0U || b_bytes == 0U) {
        return false;
    }
    const uintptr_t pa = (uintptr_t)a;
    const uintptr_t pb = (uintptr_t)b;
    if (a_bytes > UINTPTR_MAX - pa || b_bytes > UINTPTR_MAX - pb) {
        return true;
    }
    return pa < pb + b_bytes && pb < pa + a_bytes;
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
    *context = created;
    return SULFUR_STATUS_SUCCESS;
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
    sulfur_native_pool_destroy(context->native_pool);
    context->native_pool = NULL;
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

bool sulfur_math_should_schedule(sulfur_math_context *context,
                                 sulfur_math_op_class op_class,
                                 bool fp64,
                                 double work_ops,
                                 uint64_t transfer_bytes)
{
    if (context == NULL || context->scheduler_unavailable || !(work_ops > 0.0)) {
        return false;
    }
    const size_t precision = fp64 ? 1U : 0U;
    const sulfur_math_class_profile *profile = &context->profiles[op_class][precision];
    const double native_rate = op_class == SULFUR_MATH_CLASS_SORT
        ? (fp64 ? 1.0e9 : 2.0e9) :
        op_class == SULFUR_MATH_CLASS_GEOMETRY ? 1.5e9 :
        (fp64 ? 4.0e9 : 8.0e9);
    const double native_bw = 25.0e9;
    double est_native = work_ops / native_rate + (double)transfer_bytes / native_bw;
    if (profile->native_samples > 0U && profile->native_seconds_per_op > 0.0) {
        est_native = profile->native_seconds_per_op * work_ops;
    }
    double est_scheduled = 0.0010 + (double)transfer_bytes / 12.0e9 +
                           work_ops / (fp64 ? 2.5e10 : 1.5e11);
    if (profile->scheduled_samples > 0U) {
        est_scheduled = profile->scheduled_fixed_seconds +
                        profile->scheduled_seconds_per_op * work_ops +
                        profile->scheduled_seconds_per_byte * (double)transfer_bytes;
    }
    if (profile->scheduled_samples == 0U) {
        return est_native >= 0.0010 && est_scheduled < est_native * 1.15;
    }
    if (profile->scheduled_cold_only) {
        return true;
    }
    if (work_ops >= profile->max_scheduled_work_ops * 2.0 && est_native >= 0.0010) {
        return true;
    }
    return est_scheduled < est_native * 1.05;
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
    const sulfur_status status = sulfur_scheduler_execute(context->scheduler, workload, &result);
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
        .queue_submissions = result.partitions,
        .dispatches = result.partitions,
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
    if (work_ops > 0.0 && result.elapsed_seconds > 0.0) {
        const size_t precision = fp64 ? 1U : 0U;
        sulfur_math_class_profile *profile = &context->profiles[op_class][precision];
        const bool was_cold = stage.buffer_allocations > 0U ||
                              result.initialization_seconds > 0.005 ||
                              result.partitions > result.participating_devices;
        const double comp_time = compute_device > 0.0 ? compute_device : compute_host;
        const double fixed_obs = fmax(0.0002, compute_host - comp_time);
        const double op_rate = comp_time / work_ops;
        const double byte_rate = transfer_bytes > 0U
            ? (upload + readback) / (double)transfer_bytes : 0.0;
        if (profile->scheduled_samples == 0U || (profile->scheduled_cold_only && !was_cold)) {
            profile->scheduled_fixed_seconds = fmin(fixed_obs, 0.002);
            profile->scheduled_seconds_per_op = op_rate;
            profile->scheduled_seconds_per_byte = byte_rate;
            profile->scheduled_cold_only = was_cold;
        } else {
            const double alpha = profile->scheduled_samples < 4U ? 0.40 : 0.15;
            profile->scheduled_fixed_seconds = (1.0 - alpha) * profile->scheduled_fixed_seconds +
                                               alpha * fixed_obs;
            profile->scheduled_seconds_per_op = (1.0 - alpha) * profile->scheduled_seconds_per_op +
                                                alpha * op_rate;
            profile->scheduled_seconds_per_byte =
                (1.0 - alpha) * profile->scheduled_seconds_per_byte + alpha * byte_rate;
            if (!was_cold) {
                profile->scheduled_cold_only = false;
            }
        }
        if (work_ops > profile->max_scheduled_work_ops) {
            profile->max_scheduled_work_ops = work_ops;
        }
        ++profile->scheduled_samples;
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
    if (work_ops > 0.0 && elapsed_seconds > 0.0) {
        const size_t precision = fp64 ? 1U : 0U;
        sulfur_math_class_profile *profile = &context->profiles[op_class][precision];
        const double rate = elapsed_seconds / work_ops;
        if (profile->native_samples == 0U) {
            profile->native_seconds_per_op = rate;
        } else {
            const double alpha = profile->native_samples < 4U ? 0.35 : 0.15;
            profile->native_seconds_per_op = (1.0 - alpha) * profile->native_seconds_per_op +
                                             alpha * rate;
        }
        ++profile->native_samples;
    }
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

struct sulfur_native_pool *sulfur_math_get_native_pool(sulfur_math_context *context)
{
    if (context == NULL) {
        return NULL;
    }
    if (context->native_pool == NULL) {
        context->native_pool = sulfur_native_pool_create(0U);
    }
    return context->native_pool;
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

sulfur_math_strategy sulfur_math_choose_strategy(sulfur_math_context *context,
                                                 uint64_t key,
                                                 double work_ops,
                                                 uint64_t transfer_bytes,
                                                 bool allow_native_multi,
                                                 bool allow_scheduled,
                                                 char *reason_out,
                                                 size_t reason_size)
{
    if (context == NULL) {
        if (reason_out != NULL && reason_size > 0U) {
            snprintf(reason_out, reason_size, "null context: native single-threaded");
        }
        return SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }
    if (work_ops < 16384.0 && transfer_bytes < 65536U) {
        if (reason_out != NULL && reason_size > 0U) {
            snprintf(reason_out, reason_size, "trivial workload: avoided thread/device overhead");
        }
        return SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }
    uint32_t cands[3];
    uint32_t count = 0U;
    const bool include_single = (!allow_native_multi && !allow_scheduled) ||
                                (work_ops < 4.0e6 && transfer_bytes < 512ULL * 1024ULL);
    if (allow_native_multi) {
        cands[count++] = (uint32_t)SULFUR_MATH_STRATEGY_NATIVE_MULTI;
    }
    if (allow_scheduled && !context->scheduler_unavailable) {
        cands[count++] = (uint32_t)SULFUR_MATH_STRATEGY_SCHEDULED;
    }
    if (include_single || count == 0U) {
        cands[count++] = (uint32_t)SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }
    const sulfur_math_strategy chosen =
        (sulfur_math_strategy)sulfur_math_variant_choose(context, key, cands, count);
    if (reason_out != NULL && reason_size > 0U) {
        const char *label = chosen == SULFUR_MATH_STRATEGY_SCHEDULED ? "scheduled"
                          : chosen == SULFUR_MATH_STRATEGY_NATIVE_MULTI ? "native-multi"
                          : "native-single";
        uint32_t winner = 0U;
        if (sulfur_math_variant_has_winner(context, key, &winner) &&
            winner == (uint32_t)chosen) {
            snprintf(reason_out, reason_size, "measured fastest strategy: %s", label);
        } else {
            snprintf(reason_out, reason_size, "bounded exploration: evaluating %s", label);
        }
    }
    return chosen;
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

static sulfur_math_variant_entry *variant_find_or_create(sulfur_math_context *context,
                                                         uint64_t key)
{
    if (context == NULL) {
        return NULL;
    }
    for (uint32_t i = 0U; i < context->variant_count; ++i) {
        if (context->variants[i].used && context->variants[i].key == key) {
            return &context->variants[i];
        }
    }
    uint32_t slot = 0U;
    if (context->variant_count < SULFUR_MATH_VARIANT_SLOTS) {
        slot = context->variant_count++;
    } else {
        slot = context->variant_next++;
        if (context->variant_next >= SULFUR_MATH_VARIANT_SLOTS) {
            context->variant_next = 0U;
        }
    }
    context->variants[slot] = (sulfur_math_variant_entry){
        .key = key,
        .used = true,
    };
    return &context->variants[slot];
}

static sulfur_math_variant_candidate *variant_get_candidate(sulfur_math_variant_entry *entry,
                                                            uint32_t candidate_id,
                                                            bool create)
{
    if (entry == NULL) {
        return NULL;
    }
    for (uint32_t i = 0U; i < entry->candidate_count; ++i) {
        if (entry->candidates[i].id == candidate_id) {
            return &entry->candidates[i];
        }
    }
    if (!create || entry->candidate_count >= SULFUR_MATH_VARIANT_CANDIDATES) {
        return NULL;
    }
    sulfur_math_variant_candidate *c = &entry->candidates[entry->candidate_count++];
    *c = (sulfur_math_variant_candidate){.id = candidate_id};
    return c;
}

uint32_t sulfur_math_variant_choose(sulfur_math_context *context, uint64_t key,
                                    const uint32_t *candidate_ids, uint32_t candidate_count)
{
    if (candidate_ids == NULL || candidate_count == 0U) {
        return 0U;
    }
    if (context == NULL || candidate_count == 1U) {
        return candidate_ids[0];
    }
    sulfur_math_variant_entry *entry = variant_find_or_create(context, key);
    if (entry == NULL) {
        return candidate_ids[0];
    }
    /* Bounded exploration: measure each eligible candidate once before selecting lowest cost. */
    for (uint32_t i = 0U; i < candidate_count; ++i) {
        sulfur_math_variant_candidate *cand = variant_get_candidate(entry, candidate_ids[i], true);
        if (cand != NULL && !cand->unavailable && cand->samples == 0U) {
            return candidate_ids[i];
        }
    }
    uint32_t best_id = candidate_ids[0];
    double best_cost = INFINITY;
    for (uint32_t i = 0U; i < candidate_count; ++i) {
        const sulfur_math_variant_candidate *cand =
            variant_get_candidate(entry, candidate_ids[i], false);
        if (cand == NULL || cand->unavailable || cand->samples == 0U) {
            continue;
        }
        if (cand->ema_seconds < best_cost) {
            best_cost = cand->ema_seconds;
            best_id = candidate_ids[i];
        }
    }
    /* Re-measure a candidate once warm if its sole sample had cold-start allocation/clock bias. */
    for (uint32_t i = 0U; i < candidate_count; ++i) {
        const sulfur_math_variant_candidate *cand =
            variant_get_candidate(entry, candidate_ids[i], false);
        if (cand != NULL && !cand->unavailable && cand->cold_only &&
            cand->ema_seconds <= best_cost * 4.0) {
            return candidate_ids[i];
        }
    }
    return best_id;
}

void sulfur_math_variant_observe_ex(sulfur_math_context *context, uint64_t key,
                                    uint32_t candidate_id, double recurring_seconds,
                                    bool was_cold)
{
    if (context == NULL || !isfinite(recurring_seconds) || recurring_seconds <= 0.0) {
        return;
    }
    sulfur_math_variant_entry *entry = variant_find_or_create(context, key);
    sulfur_math_variant_candidate *cand = variant_get_candidate(entry, candidate_id, true);
    if (cand == NULL) {
        return;
    }
    if (cand->samples == 0U) {
        cand->ema_seconds = recurring_seconds;
        cand->cold_only = was_cold;
    } else if (cand->cold_only && !was_cold) {
        cand->ema_seconds = recurring_seconds;
        cand->cold_only = false;
    } else {
        const double alpha = cand->samples < 3U ? 0.45 : 0.25;
        cand->ema_seconds = (1.0 - alpha) * cand->ema_seconds + alpha * recurring_seconds;
        if (!was_cold) {
            cand->cold_only = false;
        }
    }
    ++cand->samples;
}

void sulfur_math_variant_observe(sulfur_math_context *context, uint64_t key,
                                 uint32_t candidate_id, double recurring_seconds)
{
    sulfur_math_variant_observe_ex(context, key, candidate_id, recurring_seconds, false);
}

void sulfur_math_variant_mark_unavailable(sulfur_math_context *context, uint64_t key,
                                          uint32_t candidate_id)
{
    if (context == NULL) {
        return;
    }
    sulfur_math_variant_entry *entry = variant_find_or_create(context, key);
    sulfur_math_variant_candidate *cand = variant_get_candidate(entry, candidate_id, true);
    if (cand != NULL) {
        cand->unavailable = true;
    }
}

bool sulfur_math_variant_has_winner(const sulfur_math_context *context, uint64_t key,
                                    uint32_t *winner_id_out)
{
    if (context == NULL) {
        return false;
    }
    for (uint32_t i = 0U; i < context->variant_count; ++i) {
        const sulfur_math_variant_entry *entry = &context->variants[i];
        if (!entry->used || entry->key != key) {
            continue;
        }
        uint32_t best_id = 0U;
        double best_cost = INFINITY;
        bool found = false;
        for (uint32_t c = 0U; c < entry->candidate_count; ++c) {
            if (!entry->candidates[c].unavailable && entry->candidates[c].samples > 0U &&
                entry->candidates[c].ema_seconds < best_cost) {
                best_cost = entry->candidates[c].ema_seconds;
                best_id = entry->candidates[c].id;
                found = true;
            }
        }
        if (found && winner_id_out != NULL) {
            *winner_id_out = best_id;
        }
        return found;
    }
    return false;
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
