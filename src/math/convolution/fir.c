#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/convolution/fir_fp32.inc"
#include "src/math/convolution/fir_fp64.inc"

static const double SULFUR_FIR_PI = 3.14159265358979323846264338327950288;

typedef struct fir_push {
    uint32_t out_len;
    uint32_t in_offset;
    uint32_t in_avail;
    uint32_t taps;
    uint32_t in_stride;
    uint32_t out_stride;
    uint32_t grid_x;
    uint32_t pad;
} fir_push;

typedef struct fir_part_state {
    uint32_t signal_length;
    uint32_t tap_count;
} fir_part_state;

static bool fir_compute_grid(uint32_t out_len, uint32_t max_wg_x, uint32_t max_wg_y,
                             uint32_t *grid_x_out, uint32_t *grid_y_out)
{
    if (out_len == 0U || max_wg_x == 0U || max_wg_y == 0U) {
        return false;
    }
    const uint32_t total_wg = (out_len - 1U) / 256U + 1U;
    const uint32_t cap_x = max_wg_x < 65535U ? max_wg_x : 65535U;
    uint32_t gx = total_wg;
    uint32_t gy = 1U;
    if (total_wg > cap_x) {
        gx = cap_x;
        gy = (total_wg - 1U) / cap_x + 1U;
    }
    if (gx > max_wg_x || gy > max_wg_y) {
        return false;
    }
    *grid_x_out = gx;
    *grid_y_out = gy;
    return true;
}

static sulfur_status fir_partition_1d(void *user, uint64_t first, uint32_t count,
                                      void *push, uint32_t size, uint32_t workgroups[3])
{
    const fir_part_state *state = user;
    if (size != sizeof(fir_push) || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t halo = (uint64_t)(state->tap_count - 1U);
    const uint64_t start_elem = first > halo ? first - halo : 0U;
    const uint64_t in_offset_64 = first - start_elem;
    if (in_offset_64 > UINT32_MAX - (uint64_t)count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t gx = 0U;
    uint32_t gy = 0U;
    if (!fir_compute_grid(count, 65535U, 65535U, &gx, &gy)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    fir_push *p = push;
    p->out_len = count;
    p->in_offset = (uint32_t)in_offset_64;
    p->in_avail = (uint32_t)in_offset_64 + count;
    p->taps = state->tap_count;
    p->in_stride = 0U;
    p->out_stride = 0U;
    p->grid_x = gx;
    p->pad = 0U;
    workgroups[0] = gx;
    workgroups[1] = gy;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status fir_partition_batched(void *user, uint64_t first, uint32_t count,
                                           void *push, uint32_t size, uint32_t workgroups[3])
{
    const fir_part_state *state = user;
    (void)first;
    if (size != sizeof(fir_push) || count == 0U || count > 65535U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t gx = 0U;
    uint32_t gy = 0U;
    if (!fir_compute_grid(state->signal_length, 65535U, 65535U, &gx, &gy)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    fir_push *p = push;
    p->out_len = state->signal_length;
    p->in_offset = 0U;
    p->in_avail = state->signal_length;
    p->taps = state->tap_count;
    p->in_stride = state->signal_length;
    p->out_stride = state->signal_length;
    p->grid_x = gx;
    p->pad = 0U;
    workgroups[0] = gx;
    workgroups[1] = gy;
    workgroups[2] = count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_fir_lowpass_f64(uint32_t taps, double normalized_cutoff, double *coeffs)
{
    if (coeffs == NULL || taps == 0U || !isfinite(normalized_cutoff) ||
        normalized_cutoff <= 0.0 || normalized_cutoff >= 0.5) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (taps == 1U) {
        coeffs[0] = 1.0;
        return SULFUR_STATUS_SUCCESS;
    }
    const double center = 0.5 * (double)(taps - 1U);
    const double inv_span = 1.0 / (double)(taps - 1U);
    double sum = 0.0;
    for (uint32_t k = 0U; k < taps; ++k) {
        const double n = (double)k - center;
        double h = 0.0;
        if (fabs(n) < 1.0e-15) {
            h = 2.0 * normalized_cutoff;
        } else {
            h = sin(2.0 * SULFUR_FIR_PI * normalized_cutoff * n) / (SULFUR_FIR_PI * n);
        }
        const double w = 0.54 - 0.46 * cos(2.0 * SULFUR_FIR_PI * (double)k * inv_span);
        const double v = h * w;
        coeffs[k] = v;
        sum += v;
    }
    if (!isfinite(sum) || fabs(sum) < 1.0e-15) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t k = 0U; k < taps; ++k) {
        coeffs[k] /= sum;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_fir_lowpass_f32(uint32_t taps, float normalized_cutoff, float *coeffs)
{
    if (coeffs == NULL || taps == 0U || !isfinite(normalized_cutoff) ||
        normalized_cutoff <= 0.0f || normalized_cutoff >= 0.5f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double *tmp = malloc((size_t)taps * sizeof(double));
    if (tmp == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_fir_lowpass_f64(taps, (double)normalized_cutoff, tmp);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t k = 0U; k < taps; ++k) {
            coeffs[k] = (float)tmp[k];
        }
    }
    free(tmp);
    return status;
}

sulfur_status sulfur_fir_highpass_f64(uint32_t taps, double normalized_cutoff, double *coeffs)
{
    if (coeffs == NULL || taps < 2U || !isfinite(normalized_cutoff) ||
        normalized_cutoff <= 0.0 || normalized_cutoff >= 0.5) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((taps & 1U) != 0U) {
        const sulfur_status status = sulfur_fir_lowpass_f64(taps, normalized_cutoff, coeffs);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (uint32_t k = 0U; k < taps; ++k) {
            coeffs[k] = -coeffs[k];
        }
        coeffs[taps / 2U] += 1.0;
        return SULFUR_STATUS_SUCCESS;
    }
    const double complement_cutoff = 0.5 - normalized_cutoff;
    const sulfur_status status = sulfur_fir_lowpass_f64(taps, complement_cutoff, coeffs);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (uint32_t k = 1U; k < taps; k += 2U) {
        coeffs[k] = -coeffs[k];
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_fir_highpass_f32(uint32_t taps, float normalized_cutoff, float *coeffs)
{
    if (coeffs == NULL || taps < 2U || !isfinite(normalized_cutoff) ||
        normalized_cutoff <= 0.0f || normalized_cutoff >= 0.5f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double *tmp = malloc((size_t)taps * sizeof(double));
    if (tmp == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_fir_highpass_f64(taps, (double)normalized_cutoff, tmp);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t k = 0U; k < taps; ++k) {
            coeffs[k] = (float)tmp[k];
        }
    }
    free(tmp);
    return status;
}

static sulfur_status fir_execute_resident(sulfur_math_context *context, bool fp64,
                                          sulfur_compute_program *program,
                                          const void *in, void *out, const void *coeffs,
                                          uint64_t signal_length, uint32_t batch_count,
                                          uint32_t tap_count, uint64_t signal_bytes,
                                          uint64_t coeff_bytes, double work_ops,
                                          double operation_started)
{
    if (context == NULL || context->scheduler_unavailable ||
        signal_length > UINT32_MAX ||
        (uint64_t)batch_count * signal_length > UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (context->scheduler == NULL) {
        const sulfur_status s = sulfur_scheduler_create(&context->scheduler);
        if (s == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION || s == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
            context->scheduler_unavailable = true;
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (s != SULFUR_STATUS_SUCCESS) {
            return s;
        }
    }
    const uint64_t total_samples = signal_length * (uint64_t)batch_count;
    const uint64_t total_device_bytes = signal_bytes * 2U + coeff_bytes;
    const uint64_t largest_buffer = signal_bytes > coeff_bytes ? signal_bytes : coeff_bytes;
    const uint64_t profile_key = ((uint64_t)fp64 << 48U) ^ (0xF140ULL << 32U) ^
                                 ((uint64_t)tap_count << 12U) ^ batch_count;
    size_t dev_idx = SIZE_MAX;
    double dev_share = 0.0;
    size_t dev_count = 0U;
    sulfur_status status = sulfur_scheduler_select_devices(
        context->scheduler, program, profile_key, total_samples, largest_buffer,
        total_device_bytes, 0U, 1U, false, 1U, &dev_idx, &dev_share, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_device_info *dinfo = &context->scheduler->devices[dev_idx].info;
    uint32_t gx = 0U;
    uint32_t gy = 0U;
    if (batch_count > dinfo->limits.max_workgroup_count[2] ||
        !fir_compute_grid((uint32_t)signal_length, dinfo->limits.max_workgroup_count[0],
                          dinfo->limits.max_workgroup_count[1], &gx, &gy)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const double setup_started = sulfur_math_now();
    sulfur_compute_pipeline *pipeline = NULL;
    status = sulfur_scheduler_resident_pipeline(context->scheduler, dev_idx, program, &pipeline);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
    sulfur_buffer *buf_in = NULL;
    sulfur_buffer *buf_coeffs = NULL;
    sulfur_buffer *buf_out = NULL;
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, signal_bytes,
                                               &buf_in, &allocs, &reuses);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, coeff_bytes,
                                                   &buf_coeffs, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, signal_bytes,
                                                   &buf_out, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
        sulfur_math_evict_idle(context, dev_idx);
        sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, signal_bytes,
                                                   &buf_in, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, coeff_bytes,
                                                       &buf_coeffs, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, signal_bytes,
                                                       &buf_out, &allocs, &reuses);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
    }
    const double setup_seconds = sulfur_math_now() - setup_started;

    const double recurring_started = sulfur_math_now();
    double upload_seconds = 0.0;
    uint64_t upload_bytes = 0U;
    status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 0U, in, 0U,
                                              signal_bytes, &upload_seconds, &upload_bytes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 1U, coeffs, 0U,
                                                  coeff_bytes, &upload_seconds, &upload_bytes);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const sulfur_compute_buffer_binding bindings[3] = {
        {.binding = 0U, .buffer = buf_in, .size = signal_bytes},
        {.binding = 1U, .buffer = buf_coeffs, .size = coeff_bytes},
        {.binding = 2U, .buffer = buf_out, .size = signal_bytes},
    };
    const fir_push push = {
        .out_len = (uint32_t)signal_length,
        .in_offset = 0U,
        .in_avail = (uint32_t)signal_length,
        .taps = tap_count,
        .in_stride = (uint32_t)signal_length,
        .out_stride = (uint32_t)signal_length,
        .grid_x = gx,
        .pad = 0U,
    };
    const sulfur_compute_stage stage = {
        .pipeline = pipeline,
        .dispatch = {
            .bindings = bindings,
            .binding_count = 3U,
            .push_constants = &push,
            .push_constant_size = sizeof(push),
            .workgroups = {gx, gy, batch_count},
        },
        .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
    };
    const sulfur_compute_batch batch = {
        .stages = &stage,
        .stage_count = 1U,
        .measure_stages = false,
    };
    sulfur_compute_timing timing = {0};
    status = sulfur_compute_execute_batch(&batch, &timing);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 2U, signal_bytes);

    double readback_seconds = 0.0;
    uint64_t readback_bytes = 0U;
    status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 2U, out, 0U,
                                                signal_bytes, &readback_seconds, &readback_bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    if (context->scheduler->devices[dev_idx].buffer_count > 0U) {
        sulfur_scheduler_evict_idle(context->scheduler, dev_idx, true, false);
    }
    sulfur_memory_stats memory = {0};
    (void)sulfur_device_memory_stats(context->scheduler->devices[dev_idx].device, &memory);
    const double recurring_elapsed = sulfur_math_now() - recurring_started;
    const uint64_t staging_bytes =
        context->scheduler->devices[dev_idx].resident_staging_capacity * 2U;

    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_SCHEDULED,
        .elapsed_seconds = sulfur_math_now() - operation_started,
        .initialization_seconds = setup_seconds,
        .upload_seconds = upload_seconds,
        .compute_host_seconds = timing.complete_host_seconds,
        .compute_device_seconds = timing.device_time_available ? timing.device_seconds : 0.0,
        .readback_seconds = readback_seconds,
        .discovered_devices = context->scheduler->count,
        .eligible_devices = 1U,
        .participating_devices = 1U,
        .partitions = 1U,
        .scheduled_stages = 1U,
        .buffer_allocations = allocs,
        .buffer_reuses = reuses,
        .peak_allocated_bytes = memory.peak_allocated_bytes,
        .retained_allocated_bytes = memory.allocated_bytes,
        .active_buffer_bytes = total_device_bytes,
        .staging_bytes = staging_bytes,
        .buffer_setup_seconds = setup_seconds,
        .queue_submissions = 1U,
        .dispatches = 1U,
        .memory_barriers = timing.barrier_count,
        .upload_bytes = upload_bytes,
        .readback_bytes = readback_bytes,
        .device_resident = true,
    };
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
             "resident-fir");

    sulfur_scheduler_resident_observe(context->scheduler, dev_idx, program, profile_key,
                                      total_samples, upload_seconds, timing.complete_host_seconds,
                                      timing.device_seconds, readback_seconds,
                                      timing.device_time_available);

    const double total_xfer = (double)(upload_bytes + readback_bytes);
    if (work_ops > 0.0 && total_xfer > 0.0 && isfinite(recurring_elapsed)) {
        sulfur_math_class_profile *profile =
            &context->profiles[SULFUR_MATH_CLASS_FIR][fp64 ? 1U : 0U];
        const double xfer_s = upload_seconds + readback_seconds;
        const double fixed_s = (timing.device_time_available &&
                                timing.complete_host_seconds > timing.device_seconds)
            ? (timing.complete_host_seconds - timing.device_seconds) : 0.0;
        const double comp_s = recurring_elapsed > (xfer_s + fixed_s)
            ? (recurring_elapsed - xfer_s - fixed_s) : 0.0;
        const double obs_op = comp_s / work_ops;
        const double obs_byte = xfer_s / total_xfer;
        if (profile->scheduled_samples == 0U) {
            profile->scheduled_fixed_seconds = fixed_s;
            profile->scheduled_seconds_per_op = obs_op;
            profile->scheduled_seconds_per_byte = obs_byte;
        } else {
            const double alpha = profile->scheduled_samples < 4U ? 0.35 : 0.15;
            profile->scheduled_fixed_seconds =
                (1.0 - alpha) * profile->scheduled_fixed_seconds + alpha * fixed_s;
            profile->scheduled_seconds_per_op =
                (1.0 - alpha) * profile->scheduled_seconds_per_op + alpha * obs_op;
            profile->scheduled_seconds_per_byte =
                (1.0 - alpha) * profile->scheduled_seconds_per_byte + alpha * obs_byte;
        }
        if (work_ops > profile->max_scheduled_work_ops) {
            profile->max_scheduled_work_ops = work_ops;
        }
        ++profile->scheduled_samples;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status fir_execute_partitioned(sulfur_math_context *context, bool fp64,
                                             sulfur_compute_program *program,
                                             const void *in, void *out, const void *coeffs,
                                             uint64_t signal_length, uint32_t batch_count,
                                             uint32_t tap_count, uint64_t elem,
                                             uint64_t signal_bytes, uint64_t coeff_bytes,
                                             double work_ops, uint64_t transfer_bytes,
                                             double operation_started)
{
    const uint64_t single_bytes = signal_length * elem;
    if (batch_count > 1U && signal_length <= UINT32_MAX && batch_count <= 65535U) {
        fir_part_state state = {
            .signal_length = (uint32_t)signal_length,
            .tap_count = tap_count,
        };
        const sulfur_scheduler_binding bindings[3] = {
            {.binding = 0U, .input = in, .bytes_per_element = single_bytes},
            {.binding = 1U, .input = coeffs, .shared_bytes = coeff_bytes},
            {.binding = 2U, .output = out, .bytes_per_element = single_bytes},
        };
        const sulfur_scheduler_workload workload = {
            .program = program,
            .element_count = batch_count,
            .bindings = bindings,
            .binding_count = 3U,
            .partition = fir_partition_batched,
            .user = &state,
            .profile_key = ((uint64_t)fp64 << 48U) ^ (0xF141ULL << 32U) ^
                           ((uint64_t)tap_count << 12U) ^ (signal_length & 0xFFFU),
        };
        sulfur_math_begin_operation(context);
        const sulfur_status sched = sulfur_math_execute_scheduled(
            context, SULFUR_MATH_CLASS_FIR, fp64, work_ops, transfer_bytes, &workload);
        sulfur_math_end_operation(context, operation_started);
        if (sched == SULFUR_STATUS_SUCCESS) {
            snprintf(context->last_diagnostics.variant,
                     sizeof(context->last_diagnostics.variant),
                     "partitioned-fir-batched");
            return SULFUR_STATUS_SUCCESS;
        }
        if (sched != SULFUR_STATUS_UNSUPPORTED) {
            return sched;
        }
    }

    void *in_copy = NULL;
    const void *src_base = in;
    if (in == out && tap_count > 1U) {
        in_copy = malloc((size_t)signal_bytes);
        if (in_copy == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(in_copy, in, (size_t)signal_bytes);
        src_base = in_copy;
    }

    const double batch_ops = work_ops / (double)batch_count;
    const uint64_t batch_xfer = single_bytes * 2U + coeff_bytes;
    fir_part_state state = {
        .signal_length = 0U,
        .tap_count = tap_count,
    };
    sulfur_math_begin_operation(context);
    sulfur_status sched = SULFUR_STATUS_SUCCESS;
    for (uint32_t b = 0U; b < batch_count; ++b) {
        const char *batch_in = (const char *)src_base + (size_t)((uint64_t)b * single_bytes);
        char *batch_out = (char *)out + (size_t)((uint64_t)b * single_bytes);
        const sulfur_scheduler_binding bindings[3] = {
            {.binding = 0U, .input = batch_in, .bytes_per_element = elem,
             .halo_elements = (uint64_t)(tap_count - 1U)},
            {.binding = 1U, .input = coeffs, .shared_bytes = coeff_bytes},
            {.binding = 2U, .output = batch_out, .bytes_per_element = elem},
        };
        const sulfur_scheduler_workload workload = {
            .program = program,
            .element_count = signal_length,
            .bindings = bindings,
            .binding_count = 3U,
            .partition = fir_partition_1d,
            .user = &state,
            .profile_key = ((uint64_t)fp64 << 48U) ^ (0xF142ULL << 32U) ^ tap_count,
        };
        sched = sulfur_math_execute_scheduled(
            context, SULFUR_MATH_CLASS_FIR, fp64, batch_ops, batch_xfer, &workload);
        if (sched != SULFUR_STATUS_SUCCESS) {
            break;
        }
    }
    sulfur_math_end_operation(context, operation_started);
    free(in_copy);
    if (sched == SULFUR_STATUS_SUCCESS) {
        snprintf(context->last_diagnostics.variant,
                 sizeof(context->last_diagnostics.variant),
                 "partitioned-fir-1d");
    }
    return sched;
}

typedef struct fir_native_ctx {
    const void *in;
    void *out;
    const void *coeffs;
    uint64_t signal_length;
    uint32_t tap_count;
    bool fp64;
} fir_native_ctx;

static void fir_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const fir_native_ctx *c = user;
    const uint64_t slen = c->signal_length;
    const uint32_t taps = c->tap_count;
    if (c->fp64) {
        const double *in = c->in;
        double *out = c->out;
        const double *k = c->coeffs;
        for (uint64_t g = begin; g < end; ++g) {
            const uint64_t b = g / slen;
            const uint64_t n = g % slen;
            const double *src = in + (size_t)(b * slen);
            double acc = 0.0;
            if (n + 1U >= (uint64_t)taps) {
                for (uint32_t t = 0U; t < taps; ++t) {
                    acc += src[n - t] * k[t];
                }
            } else {
                for (uint32_t t = 0U; t <= (uint32_t)n; ++t) {
                    acc += src[n - t] * k[t];
                }
            }
            out[g] = acc;
        }
    } else {
        const float *in = c->in;
        float *out = c->out;
        const float *k = c->coeffs;
        for (uint64_t g = begin; g < end; ++g) {
            const uint64_t b = g / slen;
            const uint64_t n = g % slen;
            const float *src = in + (size_t)(b * slen);
            float acc = 0.0f;
            if (n + 1U >= (uint64_t)taps) {
                for (uint32_t t = 0U; t < taps; ++t) {
                    acc += src[n - t] * k[t];
                }
            } else {
                for (uint32_t t = 0U; t <= (uint32_t)n; ++t) {
                    acc += src[n - t] * k[t];
                }
            }
            out[g] = acc;
        }
    }
}

static sulfur_status fir_filter_run(sulfur_math_context *context, bool fp64,
                                    const void *in, void *out,
                                    uint64_t signal_length, uint32_t batch_count,
                                    const void *coeffs, uint32_t tap_count)
{
    if (in == NULL || out == NULL || coeffs == NULL ||
        signal_length == 0U || batch_count == 0U || tap_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double operation_started = sulfur_math_now();
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t total_samples = 0U;
    uint64_t signal_bytes = 0U;
    uint64_t coeff_bytes = 0U;
    if (!sulfur_math_mul_u64(signal_length, batch_count, &total_samples) ||
        !sulfur_math_mul_u64(total_samples, elem, &signal_bytes) ||
        !sulfur_math_mul_u64(tap_count, elem, &coeff_bytes) ||
        signal_bytes > SIZE_MAX || coeff_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(in, out, signal_bytes) ||
        sulfur_math_ranges_overlap(coeffs, coeff_bytes, out, signal_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (fp64) {
        const double *c = coeffs;
        for (uint32_t k = 0U; k < tap_count; ++k) {
            if (!isfinite(c[k])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    } else {
        const float *c = coeffs;
        for (uint32_t k = 0U; k < tap_count; ++k) {
            if (!isfinite(c[k])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }

    const double work_ops = 2.0 * (double)total_samples * (double)tap_count;
    const uint64_t transfer_bytes = signal_bytes * 2U + coeff_bytes;
    const bool in_place = in == out;
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_FIR, in_place ? 1U : 0U, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        total_samples, tap_count);
    char reason[128] = {0};
    const bool allow_mt = !in_place && total_samples >= 4096U;
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer_bytes, allow_mt, true, reason, sizeof(reason));
    const char *excl = NULL;

    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_fir_fp64_spirv
                          : (const void *)sulfur_math_fir_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_fir_fp64_spirv)
                               : sizeof(sulfur_math_fir_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(fir_push),
            .local_size = {256U, 1U, 1U},
            .shared_memory_bytes = (768U + 512U) * (uint32_t)elem,
            .required_features = {.float_64 = fp64},
        };
        const sulfur_math_program_id prog_id = fp64 ? SULFUR_MATH_PROG_FIR_F64
                                                    : SULFUR_MATH_PROG_FIR_F32;
        sulfur_compute_program *program = NULL;
        if (sulfur_math_get_program(context, prog_id, &prog_desc, &program) ==
            SULFUR_STATUS_SUCCESS) {
            const uint64_t size_bucket = total_samples < 262144U ? 0U :
                                         total_samples < 4194304U ? 1U :
                                         total_samples < 33554432U ? 2U : 3U;
            const uint64_t tap_bucket = tap_count <= 32U ? 0U :
                                        tap_count <= 128U ? 1U :
                                        tap_count <= 512U ? 2U : 3U;
            const uint64_t variant_key = (0xF14ULL << 32U) | ((uint64_t)fp64 << 24U) |
                                         ((uint64_t)(batch_count > 1U) << 16U) |
                                         (tap_bucket << 8U) | size_bucket;
            const uint32_t cands[2] = {0U, 1U};
            for (uint32_t attempt = 0U; attempt < 2U; ++attempt) {
                const uint32_t chosen = sulfur_math_variant_choose(context, variant_key,
                                                                   cands, 2U);
                if (chosen == 0U) {
                    const sulfur_status st = fir_execute_resident(
                        context, fp64, program, in, out, coeffs, signal_length, batch_count,
                        tap_count, signal_bytes, coeff_bytes, work_ops, operation_started);
                    if (st == SULFUR_STATUS_SUCCESS) {
                        const double rec = context->last_diagnostics.upload_seconds +
                                           context->last_diagnostics.compute_host_seconds +
                                           context->last_diagnostics.readback_seconds;
                        const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.01;
                        sulfur_math_variant_observe_ex(
                            context, variant_key, 0U,
                            rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                        sulfur_math_observe_strategy(
                            context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                            rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                        snprintf(context->last_diagnostics.selection_reason,
                                 sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                        return SULFUR_STATUS_SUCCESS;
                    }
                    if (st != SULFUR_STATUS_UNSUPPORTED) {
                        return st;
                    }
                    sulfur_math_variant_mark_unavailable(context, variant_key, 0U);
                } else {
                    const sulfur_status st = fir_execute_partitioned(
                        context, fp64, program, in, out, coeffs, signal_length, batch_count,
                        tap_count, elem, signal_bytes, coeff_bytes, work_ops, transfer_bytes,
                        operation_started);
                    if (st == SULFUR_STATUS_SUCCESS) {
                        const double rec = context->last_diagnostics.upload_seconds +
                                           context->last_diagnostics.compute_host_seconds +
                                           context->last_diagnostics.readback_seconds;
                        const bool was_cold = context->last_diagnostics.buffer_allocations > 0U ||
                                              context->last_diagnostics.initialization_seconds > 0.005 ||
                                              context->last_diagnostics.partitions >
                                                  context->last_diagnostics.participating_devices;
                        sulfur_math_variant_observe_ex(
                            context, variant_key, 1U,
                            rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, was_cold);
                        sulfur_math_observe_strategy(
                            context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED,
                            rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, was_cold);
                        snprintf(context->last_diagnostics.selection_reason,
                                 sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                        return SULFUR_STATUS_SUCCESS;
                    }
                    if (st != SULFUR_STATUS_UNSUPPORTED) {
                        return st;
                    }
                    sulfur_math_variant_mark_unavailable(context, variant_key, 1U);
                }
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled FIR execution unsupported";
    }

    const double started = sulfur_math_now();
    uint32_t workers = 1U;
    if (allow_mt && (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
                     strat == SULFUR_MATH_STRATEGY_SCHEDULED)) {
        fir_native_ctx nctx = {in, out, coeffs, signal_length, tap_count, fp64};
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), total_samples, 2048U, fir_native_slice, &nctx);
    } else if (fp64) {
        const double *c = coeffs;
        for (uint32_t b = 0U; b < batch_count; ++b) {
            const double *src = (const double *)in + (size_t)((uint64_t)b * signal_length);
            double *dst = (double *)out + (size_t)((uint64_t)b * signal_length);
            if (in_place) {
                for (uint64_t n = signal_length; n > 0U; --n) {
                    const uint64_t idx = n - 1U;
                    const uint32_t max_k = idx < (uint64_t)(tap_count - 1U)
                        ? (uint32_t)idx : (tap_count - 1U);
                    double acc = 0.0;
                    for (uint32_t k = 0U; k <= max_k; ++k) {
                        acc += src[idx - k] * c[k];
                    }
                    dst[idx] = acc;
                }
            } else {
                const uint64_t boundary = signal_length < (uint64_t)tap_count
                    ? signal_length : (uint64_t)tap_count;
                for (uint64_t n = 0U; n < boundary; ++n) {
                    double acc = 0.0;
                    for (uint32_t k = 0U; k <= (uint32_t)n; ++k) {
                        acc += src[n - k] * c[k];
                    }
                    dst[n] = acc;
                }
                for (uint64_t n = boundary; n < signal_length; ++n) {
                    double acc = 0.0;
                    for (uint32_t k = 0U; k < tap_count; ++k) {
                        acc += src[n - k] * c[k];
                    }
                    dst[n] = acc;
                }
            }
        }
    } else {
        const float *c = coeffs;
        for (uint32_t b = 0U; b < batch_count; ++b) {
            const float *src = (const float *)in + (size_t)((uint64_t)b * signal_length);
            float *dst = (float *)out + (size_t)((uint64_t)b * signal_length);
            if (in_place) {
                for (uint64_t n = signal_length; n > 0U; --n) {
                    const uint64_t idx = n - 1U;
                    const uint32_t max_k = idx < (uint64_t)(tap_count - 1U)
                        ? (uint32_t)idx : (tap_count - 1U);
                    float acc = 0.0f;
                    for (uint32_t k = 0U; k <= max_k; ++k) {
                        acc += src[idx - k] * c[k];
                    }
                    dst[idx] = acc;
                }
            } else {
                const uint64_t boundary = signal_length < (uint64_t)tap_count
                    ? signal_length : (uint64_t)tap_count;
                for (uint64_t n = 0U; n < boundary; ++n) {
                    float acc = 0.0f;
                    for (uint32_t k = 0U; k <= (uint32_t)n; ++k) {
                        acc += src[n - k] * c[k];
                    }
                    dst[n] = acc;
                }
                for (uint64_t n = boundary; n < signal_length; ++n) {
                    float acc = 0.0f;
                    for (uint32_t k = 0U; k < tap_count; ++k) {
                        acc += src[n - k] * c[k];
                    }
                    dst[n] = acc;
                }
            }
        }
    }
    const double elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_FIR, fp64, work_ops,
                                 transfer_bytes, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_fir_filter_f32(sulfur_math_context *context,
                                    const float *in, float *out,
                                    uint64_t signal_length, uint32_t batch_count,
                                    const float *coeffs, uint32_t tap_count)
{
    return fir_filter_run(context, false, in, out, signal_length, batch_count,
                          coeffs, tap_count);
}

sulfur_status sulfur_fir_filter_f64(sulfur_math_context *context,
                                    const double *in, double *out,
                                    uint64_t signal_length, uint32_t batch_count,
                                    const double *coeffs, uint32_t tap_count)
{
    return fir_filter_run(context, true, in, out, signal_length, batch_count,
                          coeffs, tap_count);
}
