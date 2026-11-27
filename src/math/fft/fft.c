#define _POSIX_C_SOURCE 200809L

#include "sulfur/math/fft.h"
#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/fft/fft_fp32.inc"
#include "src/math/fft/fft_fp64.inc"

typedef struct fft_push_f32 {
    uint32_t half_length;
    uint32_t log2_half;
    uint32_t log2_length;
    uint32_t stage;
    uint32_t total_butterflies;
    uint32_t inverse;
    float scale;
    float pad;
} fft_push_f32;

typedef struct fft_push_f64 {
    uint32_t half_length;
    uint32_t log2_half;
    uint32_t log2_length;
    uint32_t stage;
    uint32_t total_butterflies;
    uint32_t inverse;
    double scale;
    double pad;
} fft_push_f64;

static uint32_t fft_log2_u64(uint64_t n)
{
    uint32_t bits = 0U;
    while (n > 1U) {
        n >>= 1U;
        ++bits;
    }
    return bits;
}

static void fft_native_one_f64(const sulfur_complexd *in, sulfur_complexd *out,
                               uint64_t n, uint32_t log2_n, bool inverse)
{
    if (in == out) {
        uint64_t j = 0U;
        for (uint64_t i = 0U; i < n; ++i) {
            if (i < j) {
                const sulfur_complexd tmp = out[i];
                out[i] = out[j];
                out[j] = tmp;
            }
            uint64_t bit = n >> 1U;
            while (bit > 0U && (j & bit) != 0U) {
                j ^= bit;
                bit >>= 1U;
            }
            j |= bit;
        }
    } else {
        uint64_t j = 0U;
        for (uint64_t i = 0U; i < n; ++i) {
            out[j] = in[i];
            uint64_t bit = n >> 1U;
            while (bit > 0U && (j & bit) != 0U) {
                j ^= bit;
                bit >>= 1U;
            }
            j |= bit;
        }
    }

    const double sign = inverse ? SULFUR_MATH_PI_F64 : -SULFUR_MATH_PI_F64;
    for (uint32_t s = 0U; s < log2_n; ++s) {
        const uint64_t m = 1ULL << s;
        const uint64_t step = m << 1U;
        const double angle_step = sign / (double)m;
        const double w_step_re = cos(angle_step);
        const double w_step_im = sin(angle_step);
        for (uint64_t base = 0U; base < n; base += step) {
            double w_re = 1.0;
            double w_im = 0.0;
            for (uint64_t k = 0U; k < m; ++k) {
                if ((k & 63U) == 0U && k != 0U) {
                    const double theta = angle_step * (double)k;
                    w_re = cos(theta);
                    w_im = sin(theta);
                }
                const sulfur_complexd u = out[base + k];
                const sulfur_complexd v = out[base + k + m];
                const double t_re = w_re * v.re - w_im * v.im;
                const double t_im = w_re * v.im + w_im * v.re;
                out[base + k] = (sulfur_complexd){u.re + t_re, u.im + t_im};
                out[base + k + m] = (sulfur_complexd){u.re - t_re, u.im - t_im};
                const double next_re = w_re * w_step_re - w_im * w_step_im;
                const double next_im = w_re * w_step_im + w_im * w_step_re;
                w_re = next_re;
                w_im = next_im;
            }
        }
    }

    if (inverse) {
        const double inv_n = 1.0 / (double)n;
        for (uint64_t i = 0U; i < n; ++i) {
            out[i].re *= inv_n;
            out[i].im *= inv_n;
        }
    }
}

static void fft_native_one_f32(const sulfur_complexf *in, sulfur_complexf *out,
                               uint64_t n, uint32_t log2_n, bool inverse)
{
    if (in == out) {
        uint64_t j = 0U;
        for (uint64_t i = 0U; i < n; ++i) {
            if (i < j) {
                const sulfur_complexf tmp = out[i];
                out[i] = out[j];
                out[j] = tmp;
            }
            uint64_t bit = n >> 1U;
            while (bit > 0U && (j & bit) != 0U) {
                j ^= bit;
                bit >>= 1U;
            }
            j |= bit;
        }
    } else {
        uint64_t j = 0U;
        for (uint64_t i = 0U; i < n; ++i) {
            out[j] = in[i];
            uint64_t bit = n >> 1U;
            while (bit > 0U && (j & bit) != 0U) {
                j ^= bit;
                bit >>= 1U;
            }
            j |= bit;
        }
    }

    const double sign = inverse ? SULFUR_MATH_PI_F64 : -SULFUR_MATH_PI_F64;
    for (uint32_t s = 0U; s < log2_n; ++s) {
        const uint64_t m = 1ULL << s;
        const uint64_t step = m << 1U;
        const double angle_step = sign / (double)m;
        const double w_step_re = cos(angle_step);
        const double w_step_im = sin(angle_step);
        for (uint64_t base = 0U; base < n; base += step) {
            double w_re = 1.0;
            double w_im = 0.0;
            for (uint64_t k = 0U; k < m; ++k) {
                if ((k & 63U) == 0U && k != 0U) {
                    const double theta = angle_step * (double)k;
                    w_re = cos(theta);
                    w_im = sin(theta);
                }
                const float wr = (float)w_re;
                const float wi = (float)w_im;
                const sulfur_complexf u = out[base + k];
                const sulfur_complexf v = out[base + k + m];
                const float t_re = wr * v.re - wi * v.im;
                const float t_im = wr * v.im + wi * v.re;
                out[base + k] = (sulfur_complexf){u.re + t_re, u.im + t_im};
                out[base + k + m] = (sulfur_complexf){u.re - t_re, u.im - t_im};
                const double next_re = w_re * w_step_re - w_im * w_step_im;
                const double next_im = w_re * w_step_im + w_im * w_step_re;
                w_re = next_re;
                w_im = next_im;
            }
        }
    }

    if (inverse) {
        const float inv_n = 1.0f / (float)n;
        for (uint64_t i = 0U; i < n; ++i) {
            out[i].re *= inv_n;
            out[i].im *= inv_n;
        }
    }
}

typedef struct fft_device_worker {
    sulfur_scheduler *scheduler;
    sulfur_compute_pipeline *pipe;
    size_t device_index;
    const void *in;
    void *out;
    uint64_t length;
    uint32_t log2_n;
    uint64_t first_batch;
    uint64_t batch_count;
    uint64_t elem_bytes;
    bool fp64;
    bool inverse;
    sulfur_status status;
    uint64_t allocs;
    uint64_t reuses;
    uint64_t submissions;
    uint64_t dispatches;
    uint64_t barriers;
    uint64_t upload_bytes;
    uint64_t readback_bytes;
    uint64_t active_bytes;
    double setup_s;
    double upload_s;
    double compute_host_s;
    double compute_dev_s;
    double readback_s;
    bool has_dev_time;
} fft_device_worker;

static void *fft_device_worker_run(void *raw)
{
    fft_device_worker *w = raw;
    w->status = SULFUR_STATUS_SUCCESS;
    w->has_dev_time = true;

    const sulfur_scheduler_device *dev = &w->scheduler->devices[w->device_index];
    const sulfur_device_info *dinfo = &dev->info;
    const uint64_t single_batch_bytes = w->length * w->elem_bytes;
    const uint64_t half_length = w->length >> 1U;

    uint64_t max_batches = w->batch_count;
    const uint64_t range_cap = dinfo->limits.max_storage_buffer_range / single_batch_bytes;
    if (range_cap < max_batches) {
        max_batches = range_cap;
    }
    const uint64_t idx_cap = (uint64_t)UINT32_MAX / w->length;
    if (idx_cap < max_batches) {
        max_batches = idx_cap;
    }
    const uint32_t max_wg_x = dinfo->limits.max_workgroup_count[0] > 0U
        ? dinfo->limits.max_workgroup_count[0] : 65535U;
    const uint32_t max_wg_y = dinfo->limits.max_workgroup_count[1] > 0U
        ? dinfo->limits.max_workgroup_count[1] : 65535U;
    uint64_t max_groups = (uint64_t)max_wg_x * (uint64_t)max_wg_y;
    if (max_groups > ((uint64_t)UINT32_MAX / 256U)) {
        max_groups = (uint64_t)UINT32_MAX / 256U;
    }
    const uint64_t max_butterflies = max_groups * 256U;
    const uint64_t wg_batch_cap = max_butterflies / half_length;
    if (wg_batch_cap < max_batches) {
        max_batches = wg_batch_cap;
    }
    if (max_batches == 0U) {
        w->status = SULFUR_STATUS_UNSUPPORTED;
        return NULL;
    }

    const uint64_t first_chunk_bytes = max_batches * single_batch_bytes;
    const double setup_t0 = sulfur_math_now();
    sulfur_scheduler_resident_begin(w->scheduler, w->device_index);
    sulfur_buffer *buf_a = NULL;
    sulfur_buffer *buf_b = NULL;
    sulfur_status st = sulfur_scheduler_resident_acquire(
        w->scheduler, w->device_index, 0U, first_chunk_bytes, &buf_a, &w->allocs, &w->reuses);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_scheduler_resident_acquire(
            w->scheduler, w->device_index, 1U, first_chunk_bytes, &buf_b, &w->allocs, &w->reuses);
    }
    if (st == SULFUR_STATUS_ALLOCATION_FAILED) {
        sulfur_scheduler_evict_idle(w->scheduler, w->device_index, true, true);
        sulfur_scheduler_resident_begin(w->scheduler, w->device_index);
        st = sulfur_scheduler_resident_acquire(
            w->scheduler, w->device_index, 0U, first_chunk_bytes, &buf_a, &w->allocs, &w->reuses);
        if (st == SULFUR_STATUS_SUCCESS) {
            st = sulfur_scheduler_resident_acquire(
                w->scheduler, w->device_index, 1U, first_chunk_bytes, &buf_b, &w->allocs, &w->reuses);
        }
    }
    w->setup_s = sulfur_math_now() - setup_t0;
    if (st != SULFUR_STATUS_SUCCESS) {
        w->status = st == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : st;
        return NULL;
    }
    w->active_bytes = first_chunk_bytes * 2U;

    sulfur_compute_stage stages[32];
    sulfur_compute_buffer_binding bindings[32][2];
    fft_push_f32 pushes_f32[32];
    fft_push_f64 pushes_f64[32];

    uint64_t done_batches = 0U;
    while (done_batches < w->batch_count && st == SULFUR_STATUS_SUCCESS) {
        const uint64_t chunk_batches = (w->batch_count - done_batches) < max_batches
            ? (w->batch_count - done_batches) : max_batches;
        const uint64_t chunk_bytes = chunk_batches * single_batch_bytes;
        const uint64_t host_offset = (w->first_batch + done_batches) * single_batch_bytes;

        st = sulfur_scheduler_resident_upload(
            w->scheduler, w->device_index, 0U,
            (const char *)w->in + (size_t)host_offset, 0U, chunk_bytes,
            &w->upload_s, &w->upload_bytes);
        if (st != SULFUR_STATUS_SUCCESS) {
            break;
        }

        const uint32_t total_butterflies = (uint32_t)(chunk_batches * half_length);
        const uint32_t groups = (total_butterflies - 1U) / 256U + 1U;
        const uint32_t wg_x = groups > max_wg_x ? max_wg_x : groups;
        const uint32_t wg_y = (groups - 1U) / wg_x + 1U;

        for (uint32_t s = 0U; s < w->log2_n; ++s) {
            const bool even = (s & 1U) == 0U;
            const bool apply_scale = w->inverse && (s + 1U == w->log2_n);
            const double scale = apply_scale ? (1.0 / (double)w->length) : 1.0;

            bindings[s][0] = (sulfur_compute_buffer_binding){
                .binding = 0U,
                .buffer = even ? buf_a : buf_b,
                .offset = 0U,
                .size = chunk_bytes,
            };
            bindings[s][1] = (sulfur_compute_buffer_binding){
                .binding = 1U,
                .buffer = even ? buf_b : buf_a,
                .offset = 0U,
                .size = chunk_bytes,
            };

            const void *push_ptr = NULL;
            uint32_t push_size = 0U;
            if (w->fp64) {
                pushes_f64[s] = (fft_push_f64){
                    .half_length = (uint32_t)half_length,
                    .log2_half = w->log2_n - 1U,
                    .log2_length = w->log2_n,
                    .stage = s,
                    .total_butterflies = total_butterflies,
                    .inverse = w->inverse ? 1U : 0U,
                    .scale = scale,
                    .pad = 0.0,
                };
                push_ptr = &pushes_f64[s];
                push_size = (uint32_t)sizeof(pushes_f64[s]);
            } else {
                pushes_f32[s] = (fft_push_f32){
                    .half_length = (uint32_t)half_length,
                    .log2_half = w->log2_n - 1U,
                    .log2_length = w->log2_n,
                    .stage = s,
                    .total_butterflies = total_butterflies,
                    .inverse = w->inverse ? 1U : 0U,
                    .scale = (float)scale,
                    .pad = 0.0f,
                };
                push_ptr = &pushes_f32[s];
                push_size = (uint32_t)sizeof(pushes_f32[s]);
            }

            stages[s] = (sulfur_compute_stage){
                .pipeline = w->pipe,
                .dispatch = {
                    .bindings = bindings[s],
                    .binding_count = 2U,
                    .push_constants = push_ptr,
                    .push_constant_size = push_size,
                    .workgroups = {wg_x, wg_y, 1U},
                },
                .dependencies = s == 0U
                    ? SULFUR_COMPUTE_DEPENDENCY_NONE
                    : (SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE |
                       SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ),
            };
        }

        const sulfur_compute_batch batch = {
            .stages = stages,
            .stage_count = w->log2_n,
            .measure_stages = false,
        };
        sulfur_compute_timing timing = {0};
        st = sulfur_compute_execute_batch(&batch, &timing);
        if (st != SULFUR_STATUS_SUCCESS) {
            break;
        }

        w->compute_host_s += timing.complete_host_seconds;
        if (timing.device_time_available) {
            w->compute_dev_s += timing.device_seconds;
        } else {
            w->has_dev_time = false;
        }
        w->submissions += 1U;
        w->dispatches += w->log2_n;
        w->barriers += timing.barrier_count;

        const uint32_t out_slot = (w->log2_n & 1U) != 0U ? 1U : 0U;
        sulfur_scheduler_resident_mark_written(w->scheduler, w->device_index, out_slot, chunk_bytes);
        st = sulfur_scheduler_resident_readback(
            w->scheduler, w->device_index, out_slot,
            (char *)w->out + (size_t)host_offset, 0U, chunk_bytes,
            &w->readback_s, &w->readback_bytes);

        done_batches += chunk_batches;
    }

    w->status = st;
    return NULL;
}

static void record_fft_profile(sulfur_math_context *context, bool fp64,
                               double work_ops, uint64_t xfer_bytes,
                               double elapsed_s, double upload_s, double readback_s,
                               double compute_host_s, double compute_dev_s,
                               bool has_dev_time)
{
    if (context == NULL || !(work_ops > 0.0) || !(elapsed_s > 0.0)) {
        return;
    }
    sulfur_math_class_profile *profile =
        &context->profiles[SULFUR_MATH_CLASS_FFT][fp64 ? 1U : 0U];
    const double xfer_s = upload_s + readback_s;
    const double fixed_s = (has_dev_time && compute_host_s > compute_dev_s)
        ? (compute_host_s - compute_dev_s) : 0.0;
    const double comp_s = elapsed_s > (xfer_s + fixed_s) ? (elapsed_s - xfer_s - fixed_s) : 0.0;
    const double obs_op = comp_s / work_ops;
    const double obs_byte = xfer_bytes > 0U ? (xfer_s / (double)xfer_bytes) : 0.0;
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

static sulfur_status fft_execute_gpu(sulfur_math_context *context, bool fp64,
                                     const void *in, void *out,
                                     uint64_t length, uint32_t log2_n,
                                     uint64_t batch_count, bool inverse,
                                     double work_ops, double operation_started)
{
    if (context == NULL || context->scheduler_unavailable || log2_n == 0U || log2_n > 30U) {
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

    const sulfur_compute_binding_desc bindings[2] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    const sulfur_compute_program_desc desc = {
        .spirv = fp64 ? (const void *)sulfur_math_fft_fp64_spirv
                      : (const void *)sulfur_math_fft_fp32_spirv,
        .spirv_size = fp64 ? sizeof(sulfur_math_fft_fp64_spirv)
                           : sizeof(sulfur_math_fft_fp32_spirv),
        .entry_point = "main",
        .bindings = bindings,
        .binding_count = 2U,
        .push_constant_size = fp64 ? (uint32_t)sizeof(fft_push_f64)
                                   : (uint32_t)sizeof(fft_push_f32),
        .local_size = {256U, 1U, 1U},
        .required_features = {.float_64 = fp64},
    };
    sulfur_compute_program *program = NULL;
    const sulfur_math_program_id prog_id = fp64 ? SULFUR_MATH_PROG_FFT_F64
                                                : SULFUR_MATH_PROG_FFT_F32;
    sulfur_status status = sulfur_math_get_program(context, prog_id, &desc, &program);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const uint64_t elem_bytes = fp64 ? sizeof(sulfur_complexd) : sizeof(sulfur_complexf);
    const uint64_t single_batch_bytes = length * elem_bytes;
    const uint64_t total_bytes = single_batch_bytes * batch_count;
    const uint64_t profile_key = ((uint64_t)fp64 << 48U) ^ (0x464654ULL << 24U) ^
                                 ((uint64_t)log2_n << 8U) ^ (uint64_t)(inverse ? 1U : 0U);

    size_t dev_indices[4] = {0};
    double dev_shares[4] = {0.0};
    size_t dev_count = 0U;
    const bool allow_hetero = batch_count >= 2U;
    const size_t max_devs = allow_hetero ? 4U : 1U;

    status = sulfur_scheduler_select_devices(
        context->scheduler, program, profile_key, batch_count,
        total_bytes, total_bytes * 2U, 0U, 1U, allow_hetero, max_devs,
        dev_indices, dev_shares, &dev_count);
    if ((status == SULFUR_STATUS_UNSUPPORTED || dev_count == 0U) && batch_count >= 2U) {
        status = sulfur_scheduler_select_devices(
            context->scheduler, program, profile_key, batch_count,
            single_batch_bytes, single_batch_bytes * 2U, 0U, 1U, allow_hetero, max_devs,
            dev_indices, dev_shares, &dev_count);
    }
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_UNSUPPORTED : status;
    }

    fft_device_worker workers[4];
    memset(workers, 0, sizeof(workers));
    uint64_t assigned = 0U;
    for (size_t i = 0U; i < dev_count; ++i) {
        uint64_t slice = 0U;
        if (i + 1U == dev_count) {
            slice = batch_count - assigned;
        } else {
            slice = (uint64_t)llround((double)batch_count * dev_shares[i]);
            if (slice == 0U) {
                slice = 1U;
            }
            if (assigned + slice >= batch_count) {
                slice = batch_count - assigned - (dev_count - 1U - i);
            }
        }
        sulfur_compute_pipeline *pipe = NULL;
        status = sulfur_scheduler_resident_pipeline(context->scheduler, dev_indices[i],
                                                    program, &pipe);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        workers[i] = (fft_device_worker){
            .scheduler = context->scheduler,
            .pipe = pipe,
            .device_index = dev_indices[i],
            .in = in,
            .out = out,
            .length = length,
            .log2_n = log2_n,
            .first_batch = assigned,
            .batch_count = slice,
            .elem_bytes = elem_bytes,
            .fp64 = fp64,
            .inverse = inverse,
        };
        assigned += slice;
    }

    const double run_started = sulfur_math_now();
    if (dev_count == 1U) {
        (void)fft_device_worker_run(&workers[0]);
    } else {
        pthread_t threads[4];
        bool spawned[4] = {false, false, false, false};
        for (size_t i = 1U; i < dev_count; ++i) {
            if (pthread_create(&threads[i], NULL, fft_device_worker_run, &workers[i]) == 0) {
                spawned[i] = true;
            }
        }
        (void)fft_device_worker_run(&workers[0]);
        for (size_t i = 1U; i < dev_count; ++i) {
            if (spawned[i]) {
                (void)pthread_join(threads[i], NULL);
            } else {
                (void)fft_device_worker_run(&workers[i]);
            }
        }
    }

    for (size_t i = 0U; i < dev_count; ++i) {
        if (workers[i].status != SULFUR_STATUS_SUCCESS) {
            return workers[i].status;
        }
    }

    const double total_elapsed = sulfur_math_now() - operation_started;
    const double recurring_s = sulfur_math_now() - run_started;

    double setup_s = 0.0;
    double upload_s = 0.0;
    double compute_host_s = 0.0;
    double compute_dev_s = 0.0;
    double readback_s = 0.0;
    bool has_dev_time = true;
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    uint64_t submissions = 0U;
    uint64_t dispatches = 0U;
    uint64_t barriers = 0U;
    uint64_t up_bytes = 0U;
    uint64_t dn_bytes = 0U;
    uint64_t peak = 0U;
    uint64_t retained = 0U;
    uint64_t active_bytes = 0U;
    uint64_t stg_bytes = 0U;

    for (size_t i = 0U; i < dev_count; ++i) {
        const fft_device_worker *w = &workers[i];
        if (w->setup_s > setup_s) {
            setup_s = w->setup_s;
        }
        if (w->upload_s > upload_s) {
            upload_s = w->upload_s;
        }
        if (w->compute_host_s > compute_host_s) {
            compute_host_s = w->compute_host_s;
        }
        if (w->compute_dev_s > compute_dev_s) {
            compute_dev_s = w->compute_dev_s;
        }
        if (w->readback_s > readback_s) {
            readback_s = w->readback_s;
        }
        has_dev_time &= w->has_dev_time;
        allocs += w->allocs;
        reuses += w->reuses;
        submissions += w->submissions;
        dispatches += w->dispatches;
        barriers += w->barriers;
        up_bytes += w->upload_bytes;
        dn_bytes += w->readback_bytes;
        active_bytes += w->active_bytes;

        sulfur_memory_stats mem = {0};
        (void)sulfur_device_memory_stats(context->scheduler->devices[w->device_index].device, &mem);
        peak += mem.peak_allocated_bytes;
        retained += mem.allocated_bytes;
        stg_bytes += context->scheduler->devices[w->device_index].resident_staging_capacity * 2U;

        sulfur_scheduler_resident_observe(
            context->scheduler, w->device_index, program, profile_key,
            w->batch_count, w->upload_s, w->compute_host_s, w->compute_dev_s,
            w->readback_s, w->has_dev_time);
    }

    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_SCHEDULED,
        .elapsed_seconds = total_elapsed,
        .initialization_seconds = setup_s,
        .upload_seconds = upload_s,
        .compute_host_seconds = compute_host_s,
        .compute_device_seconds = has_dev_time ? compute_dev_s : 0.0,
        .readback_seconds = readback_s,
        .discovered_devices = context->scheduler->count,
        .eligible_devices = dev_count,
        .participating_devices = dev_count,
        .partitions = dev_count,
        .scheduled_stages = log2_n,
        .buffer_allocations = allocs,
        .buffer_reuses = reuses,
        .peak_allocated_bytes = peak,
        .retained_allocated_bytes = retained,
        .active_buffer_bytes = active_bytes,
        .staging_bytes = stg_bytes,
        .buffer_setup_seconds = setup_s,
        .queue_submissions = submissions,
        .dispatches = dispatches,
        .memory_barriers = barriers,
        .upload_bytes = up_bytes,
        .readback_bytes = dn_bytes,
        .cross_device_bytes = 0U,
        .device_resident = true,
    };
    snprintf(context->last_diagnostics.variant,
             sizeof(context->last_diagnostics.variant),
             dev_count > 1U ? "hetero-stockham-fft" : "batched-stockham-fft");

    record_fft_profile(context, fp64, work_ops, up_bytes + dn_bytes, recurring_s,
                       upload_s, readback_s, compute_host_s, compute_dev_s, has_dev_time);
    return SULFUR_STATUS_SUCCESS;
}

typedef struct fft_mt_batch_args {
    bool fp64;
    const void *in;
    void *out;
    uint64_t length;
    uint32_t log2_n;
    bool inverse;
} fft_mt_batch_args;

static void fft_mt_batch_fn(void *raw, uint64_t start, uint64_t end, uint32_t worker_index)
{
    (void)worker_index;
    const fft_mt_batch_args *a = raw;
    if (a->fp64) {
        const sulfur_complexd *src = a->in;
        sulfur_complexd *dst = a->out;
        for (uint64_t b = start; b < end; ++b) {
            fft_native_one_f64(src + b * a->length, dst + b * a->length,
                               a->length, a->log2_n, a->inverse);
        }
    } else {
        const sulfur_complexf *src = a->in;
        sulfur_complexf *dst = a->out;
        for (uint64_t b = start; b < end; ++b) {
            fft_native_one_f32(src + b * a->length, dst + b * a->length,
                               a->length, a->log2_n, a->inverse);
        }
    }
}

static sulfur_status fft_run(sulfur_math_context *context, bool fp64,
                             const void *in, void *out,
                             uint64_t length, uint64_t batch_count,
                             sulfur_fft_direction direction)
{
    if (in == NULL || out == NULL || length == 0U || batch_count == 0U ||
        (length & (length - 1U)) != 0U ||
        (direction != SULFUR_FFT_FORWARD && direction != SULFUR_FFT_INVERSE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const uint64_t elem_bytes = fp64 ? sizeof(sulfur_complexd) : sizeof(sulfur_complexf);
    uint64_t total_elements = 0U;
    uint64_t total_bytes = 0U;
    if (!sulfur_math_mul_u64(length, batch_count, &total_elements) ||
        !sulfur_math_mul_u64(total_elements, elem_bytes, &total_bytes) ||
        total_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(in, out, total_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const double started = sulfur_math_now();
    const uint64_t transfer_bytes = total_bytes <= UINT64_MAX / 2U ? total_bytes * 2U : UINT64_MAX;
    if (length == 1U) {
        if (in != out) {
            memcpy(out, in, (size_t)total_bytes);
        }
        sulfur_math_record_native(context, SULFUR_MATH_CLASS_FFT, fp64,
                                  (double)batch_count, transfer_bytes,
                                  sulfur_math_now() - started);
        return SULFUR_STATUS_SUCCESS;
    }

    const uint32_t log2_n = fft_log2_u64(length);
    const bool inverse = direction == SULFUR_FFT_INVERSE;
    const double work_ops = 5.0 * (double)batch_count * (double)length * (double)log2_n;
    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_FFT, inverse ? 1U : 0U, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        total_elements, batch_count);
    const bool allow_multi = batch_count >= 2U && work_ops >= 2.0e5;
    const bool allow_sched = context != NULL && !context->scheduler_unavailable && log2_n <= 30U;
    char reason[128] = {0};
    sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer_bytes, allow_multi, allow_sched,
        reason, sizeof(reason));
    const char *exclusion = "";

    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED && allow_sched) {
        const sulfur_status st = fft_execute_gpu(context, fp64, in, out, length, log2_n,
                                                 batch_count, inverse, work_ops, started);
        if (st == SULFUR_STATUS_SUCCESS) {
            const double rec = context->last_diagnostics.upload_seconds +
                               context->last_diagnostics.compute_host_seconds +
                               context->last_diagnostics.readback_seconds;
            const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                              context->last_diagnostics.initialization_seconds > 0.0005;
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
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        exclusion = "scheduled-fft-unsupported";
        strat = allow_multi ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                            : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    }

    const double native_started = sulfur_math_now();
    uint32_t workers_used = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI && allow_multi) {
        sulfur_native_pool *pool = sulfur_math_get_native_pool(context);
        if (pool != NULL && sulfur_native_pool_size(pool) > 1U) {
            fft_mt_batch_args args = {
                .fp64 = fp64,
                .in = in,
                .out = out,
                .length = length,
                .log2_n = log2_n,
                .inverse = inverse,
            };
            workers_used = sulfur_native_pool_parallel_for(
                pool, batch_count, 1U, fft_mt_batch_fn, &args);
        }
    }
    if (workers_used <= 1U) {
        if (fp64) {
            const sulfur_complexd *src = in;
            sulfur_complexd *dst = out;
            for (uint64_t b = 0U; b < batch_count; ++b) {
                fft_native_one_f64(src + b * length, dst + b * length, length, log2_n, inverse);
            }
        } else {
            const sulfur_complexf *src = in;
            sulfur_complexf *dst = out;
            for (uint64_t b = 0U; b < batch_count; ++b) {
                fft_native_one_f32(src + b * length, dst + b * length, length, log2_n, inverse);
            }
        }
    }
    const double native_elapsed = sulfur_math_now() - native_started;
    const sulfur_math_strategy actual_strat = workers_used > 1U
        ? SULFUR_MATH_STRATEGY_NATIVE_MULTI : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual_strat, native_elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_FFT, fp64,
                                 work_ops, transfer_bytes, native_elapsed, workers_used,
                                 workers_used > 1U ? "native-multi-fft" : "native-single-fft",
                                 reason, exclusion);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_fft_1d_f32(sulfur_math_context *context,
                                const sulfur_complexf *in,
                                sulfur_complexf *out,
                                uint64_t length,
                                uint64_t batch_count,
                                sulfur_fft_direction direction)
{
    return fft_run(context, false, in, out, length, batch_count, direction);
}

sulfur_status sulfur_fft_1d_f64(sulfur_math_context *context,
                                const sulfur_complexd *in,
                                sulfur_complexd *out,
                                uint64_t length,
                                uint64_t batch_count,
                                sulfur_fft_direction direction)
{
    return fft_run(context, true, in, out, length, batch_count, direction);
}
