#define _POSIX_C_SOURCE 200809L

#include "math_internal.h"

#include <math.h>
#include <stdlib.h>
#include <time.h>

double sulfur_math_now(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0.0;
    }
    return (double)now.tv_sec + (double)now.tv_nsec / 1.0e9;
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
    sulfur_scheduler_destroy(context->scheduler);
    context->scheduler = NULL;
    for (size_t i = 0U; i < SULFUR_MATH_PROG_COUNT; ++i) {
        if (context->programs[i] != NULL) {
            (void)sulfur_compute_program_destroy(context->programs[i]);
            context->programs[i] = NULL;
        }
    }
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
    const double native_rate = fp64 ? 4.0e9 : 8.0e9;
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
    if (profile->scheduled_samples == 1U && work_ops >= profile->max_scheduled_work_ops * 1.5) {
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
    context->last_diagnostics = (sulfur_math_diagnostics){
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
    };
    if (work_ops > 0.0 && result.elapsed_seconds > 0.0) {
        const size_t precision = fp64 ? 1U : 0U;
        sulfur_math_class_profile *profile = &context->profiles[op_class][precision];
        const double comp_time = compute_device > 0.0 ? compute_device : compute_host;
        const double fixed_obs = fmax(0.0002, compute_host - comp_time);
        const double op_rate = comp_time / work_ops;
        const double byte_rate = transfer_bytes > 0U
            ? (upload + readback) / (double)transfer_bytes : 0.0;
        if (profile->scheduled_samples == 0U) {
            profile->scheduled_fixed_seconds = fmin(fixed_obs, 0.002);
            profile->scheduled_seconds_per_op = op_rate;
            profile->scheduled_seconds_per_byte = byte_rate;
        } else {
            const double alpha = profile->scheduled_samples < 4U ? 0.40 : 0.15;
            profile->scheduled_fixed_seconds = (1.0 - alpha) * profile->scheduled_fixed_seconds +
                                               alpha * fixed_obs;
            profile->scheduled_seconds_per_op = (1.0 - alpha) * profile->scheduled_seconds_per_op +
                                                alpha * op_rate;
            profile->scheduled_seconds_per_byte =
                (1.0 - alpha) * profile->scheduled_seconds_per_byte + alpha * byte_rate;
        }
        if (work_ops > profile->max_scheduled_work_ops) {
            profile->max_scheduled_work_ops = work_ops;
        }
        ++profile->scheduled_samples;
    }
    sulfur_scheduler_result_destroy(&result);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_math_record_native(sulfur_math_context *context,
                               sulfur_math_op_class op_class,
                               bool fp64,
                               double work_ops,
                               uint64_t transfer_bytes,
                               double elapsed_seconds)
{
    if (context == NULL) {
        return;
    }
    (void)transfer_bytes;
    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_NATIVE,
        .elapsed_seconds = elapsed_seconds,
    };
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
