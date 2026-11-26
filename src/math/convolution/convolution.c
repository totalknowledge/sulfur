#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/convolution/gaussian_h_fp32.inc"
#include "src/math/convolution/gaussian_h_fp64.inc"
#include "src/math/convolution/gaussian_v_fp32.inc"
#include "src/math/convolution/gaussian_v_fp64.inc"
#include "src/math/convolution/gaussian_fused_fp32.inc"
#include "src/math/convolution/gaussian_fused_fp64.inc"

typedef struct gauss_h_push {
    uint32_t width;
    uint32_t rows;
    uint32_t radius;
    uint32_t pad;
} gauss_h_push;

typedef struct gauss_v_push {
    uint32_t width;
    uint32_t rows;
    uint32_t radius;
    uint32_t row_offset;
    uint32_t avail_rows;
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
} gauss_v_push;

typedef struct gauss_state {
    uint32_t width;
    uint32_t height;
    uint32_t radius;
} gauss_state;

static sulfur_status gauss_h_partition(void *user, uint64_t first, uint32_t count,
                                       void *push, uint32_t size, uint32_t workgroups[3])
{
    const gauss_state *state = user;
    (void)first;
    if (size != sizeof(gauss_h_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    gauss_h_push *p = push;
    p->width = state->width;
    p->rows = count;
    p->radius = state->radius;
    p->pad = 0U;
    workgroups[0] = (state->width - 1U) / 16U + 1U;
    workgroups[1] = (count - 1U) / 16U + 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status gauss_v_partition(void *user, uint64_t first, uint32_t count,
                                       void *push, uint32_t size, uint32_t workgroups[3])
{
    const gauss_state *state = user;
    if (size != sizeof(gauss_v_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t first_halo = first > state->radius ? first - state->radius : 0U;
    const uint64_t tail = state->height - (first + count);
    const uint64_t end_halo = state->radius < tail
        ? first + count + state->radius : state->height;
    gauss_v_push *p = push;
    p->width = state->width;
    p->rows = count;
    p->radius = state->radius;
    p->row_offset = (uint32_t)(first - first_halo);
    p->avail_rows = (uint32_t)(end_halo - first_halo);
    p->pad0 = 0U;
    p->pad1 = 0U;
    p->pad2 = 0U;
    workgroups[0] = (state->width - 1U) / 16U + 1U;
    workgroups[1] = (count - 1U) / 16U + 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gaussian_kernel_f64(uint32_t radius, double sigma, double *weights)
{
    if (weights == NULL || !isfinite(sigma) || sigma <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t taps = 2U * radius + 1U;
    const double inv_2s2 = 1.0 / (2.0 * sigma * sigma);
    double sum = 0.0;
    for (uint32_t k = 0U; k < taps; ++k) {
        const double d = (double)k - (double)radius;
        const double w = exp(-(d * d) * inv_2s2);
        weights[k] = w;
        sum += w;
    }
    if (!(sum > 0.0) || !isfinite(sum)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t k = 0U; k < taps; ++k) {
        weights[k] /= sum;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_gaussian_kernel_f32(uint32_t radius, float sigma, float *weights)
{
    if (weights == NULL || !isfinite(sigma) || sigma <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t taps = 2U * radius + 1U;
    double *tmp = malloc((size_t)taps * sizeof(double));
    if (tmp == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_gaussian_kernel_f64(radius, (double)sigma, tmp);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t k = 0U; k < taps; ++k) {
            weights[k] = (float)tmp[k];
        }
    }
    free(tmp);
    return status;
}

static sulfur_status convolve_execute_resident(sulfur_math_context *context, bool fp64, bool fused,
                                               sulfur_compute_program *prog_a,
                                               sulfur_compute_program *prog_b,
                                               const void *in, void *out,
                                               const void *weights, uint64_t image_bytes,
                                               uint64_t kernel_bytes, uint32_t width,
                                               uint32_t height, uint32_t radius, uint32_t passes,
                                               double pass_ops, double operation_started)
{
    if (context == NULL || context->scheduler_unavailable || passes == 0U ||
        passes > 4096U) {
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
    const uint64_t total_device_bytes = image_bytes * 2U + kernel_bytes;
    const uint64_t conv_elements = (uint64_t)width * (uint64_t)height * (uint64_t)passes;
    const uint64_t conv_profile_key = ((uint64_t)fp64 << 48U) ^
                                      ((fused ? 1102ULL : 1100ULL) << 32U) ^
                                      ((uint64_t)radius << 12U) ^ passes;
    size_t dev_idx = SIZE_MAX;
    double dev_share = 0.0;
    size_t dev_count = 0U;
    sulfur_status status = sulfur_scheduler_select_devices(
        context->scheduler, prog_a, conv_profile_key, conv_elements, image_bytes,
        total_device_bytes, 0U, passes, false, 1U, &dev_idx, &dev_share, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint32_t wg_x = (width - 1U) / 16U + 1U;
    const uint32_t wg_y = (height - 1U) / 16U + 1U;
    const sulfur_device_info *dinfo = &context->scheduler->devices[dev_idx].info;
    if (wg_x > dinfo->limits.max_workgroup_count[0] ||
        wg_y > dinfo->limits.max_workgroup_count[1]) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const double setup_started = sulfur_math_now();
    sulfur_compute_pipeline *pipe_a = NULL;
    sulfur_compute_pipeline *pipe_b = NULL;
    status = sulfur_scheduler_resident_pipeline(context->scheduler, dev_idx, prog_a, &pipe_a);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!fused) {
        status = sulfur_scheduler_resident_pipeline(context->scheduler, dev_idx, prog_b, &pipe_b);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }

    sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
    sulfur_buffer *buf_a = NULL;
    sulfur_buffer *buf_b = NULL;
    sulfur_buffer *buf_w = NULL;
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, image_bytes,
                                               &buf_a, &allocs, &reuses);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, image_bytes,
                                                   &buf_b, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, kernel_bytes,
                                                   &buf_w, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
        sulfur_math_evict_idle(context, dev_idx);
        sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, image_bytes,
                                                   &buf_a, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, image_bytes,
                                                       &buf_b, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, kernel_bytes,
                                                       &buf_w, &allocs, &reuses);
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
                                              image_bytes, &upload_seconds, &upload_bytes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 2U, weights, 0U,
                                                  kernel_bytes, &upload_seconds, &upload_bytes);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const uint32_t stage_count = fused ? passes : (passes * 2U);
    sulfur_compute_stage stack_stages[32];
    sulfur_compute_buffer_binding stack_bindings[32][3];
    gauss_v_push stack_v_push[32];
    gauss_h_push stack_h_push[32];

    sulfur_compute_stage *stages = stack_stages;
    sulfur_compute_buffer_binding (*bindings)[3] = stack_bindings;
    gauss_v_push *v_pushes = stack_v_push;
    gauss_h_push *h_pushes = stack_h_push;
    if (stage_count > 32U) {
        stages = calloc(stage_count, sizeof(*stages));
        bindings = calloc(stage_count, sizeof(*bindings));
        v_pushes = calloc(stage_count, sizeof(*v_pushes));
        h_pushes = calloc(stage_count, sizeof(*h_pushes));
        if (stages == NULL || bindings == NULL || v_pushes == NULL || h_pushes == NULL) {
            free(stages);
            free(bindings);
            free(v_pushes);
            free(h_pushes);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }

    uint32_t out_slot = 0U;
    if (fused) {
        for (uint32_t p = 0U; p < passes; ++p) {
            sulfur_buffer *src_buf = ((p & 1U) == 0U) ? buf_a : buf_b;
            sulfur_buffer *dst_buf = ((p & 1U) == 0U) ? buf_b : buf_a;
            out_slot = ((p & 1U) == 0U) ? 1U : 0U;
            bindings[p][0] = (sulfur_compute_buffer_binding){
                .binding = 0U, .buffer = src_buf, .size = image_bytes,
            };
            bindings[p][1] = (sulfur_compute_buffer_binding){
                .binding = 1U, .buffer = buf_w, .size = kernel_bytes,
            };
            bindings[p][2] = (sulfur_compute_buffer_binding){
                .binding = 2U, .buffer = dst_buf, .size = image_bytes,
            };
            v_pushes[p] = (gauss_v_push){
                .width = width, .rows = height, .radius = radius,
                .row_offset = 0U, .avail_rows = height,
            };
            stages[p] = (sulfur_compute_stage){
                .pipeline = pipe_a,
                .dispatch = {
                    .bindings = bindings[p],
                    .binding_count = 3U,
                    .push_constants = &v_pushes[p],
                    .push_constant_size = sizeof(gauss_v_push),
                    .workgroups = {wg_x, wg_y, 1U},
                },
                .dependencies = p == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                                        : (SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE |
                                           SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ),
            };
        }
    } else {
        for (uint32_t p = 0U; p < passes; ++p) {
            const uint32_t h_idx = p * 2U;
            const uint32_t v_idx = h_idx + 1U;
            bindings[h_idx][0] = (sulfur_compute_buffer_binding){
                .binding = 0U, .buffer = buf_a, .size = image_bytes,
            };
            bindings[h_idx][1] = (sulfur_compute_buffer_binding){
                .binding = 1U, .buffer = buf_w, .size = kernel_bytes,
            };
            bindings[h_idx][2] = (sulfur_compute_buffer_binding){
                .binding = 2U, .buffer = buf_b, .size = image_bytes,
            };
            h_pushes[h_idx] = (gauss_h_push){
                .width = width, .rows = height, .radius = radius, .pad = 0U,
            };
            stages[h_idx] = (sulfur_compute_stage){
                .pipeline = pipe_a,
                .dispatch = {
                    .bindings = bindings[h_idx],
                    .binding_count = 3U,
                    .push_constants = &h_pushes[h_idx],
                    .push_constant_size = sizeof(gauss_h_push),
                    .workgroups = {wg_x, wg_y, 1U},
                },
                .dependencies = h_idx == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                                            : (SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE |
                                               SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ),
            };

            bindings[v_idx][0] = (sulfur_compute_buffer_binding){
                .binding = 0U, .buffer = buf_b, .size = image_bytes,
            };
            bindings[v_idx][1] = (sulfur_compute_buffer_binding){
                .binding = 1U, .buffer = buf_w, .size = kernel_bytes,
            };
            bindings[v_idx][2] = (sulfur_compute_buffer_binding){
                .binding = 2U, .buffer = buf_a, .size = image_bytes,
            };
            v_pushes[v_idx] = (gauss_v_push){
                .width = width, .rows = height, .radius = radius,
                .row_offset = 0U, .avail_rows = height,
            };
            stages[v_idx] = (sulfur_compute_stage){
                .pipeline = pipe_b,
                .dispatch = {
                    .bindings = bindings[v_idx],
                    .binding_count = 3U,
                    .push_constants = &v_pushes[v_idx],
                    .push_constant_size = sizeof(gauss_v_push),
                    .workgroups = {wg_x, wg_y, 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE |
                                SULFUR_COMPUTE_DEPENDENCY_WRITE_AFTER_READ,
            };
            out_slot = 0U;
        }
    }

    const sulfur_compute_batch batch = {
        .stages = stages,
        .stage_count = stage_count,
        .measure_stages = false,
    };
    sulfur_compute_timing timing = {0};
    status = sulfur_compute_execute_batch(&batch, &timing);
    if (stage_count > 32U) {
        free(stages);
        free(bindings);
        free(v_pushes);
        free(h_pushes);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, out_slot, image_bytes);

    double readback_seconds = 0.0;
    uint64_t readback_bytes = 0U;
    status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, out_slot, out, 0U,
                                                image_bytes, &readback_seconds, &readback_bytes);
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
        .scheduled_stages = stage_count,
        .buffer_allocations = allocs,
        .buffer_reuses = reuses,
        .peak_allocated_bytes = memory.peak_allocated_bytes,
        .retained_allocated_bytes = memory.allocated_bytes,
        .active_buffer_bytes = total_device_bytes,
        .staging_bytes = staging_bytes,
        .buffer_setup_seconds = setup_seconds,
        .queue_submissions = 1U,
        .dispatches = stage_count,
        .memory_barriers = timing.barrier_count,
        .upload_bytes = upload_bytes,
        .readback_bytes = readback_bytes,
        .device_resident = true,
    };
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
             "%s", fused ? "batched-resident-conv-fused" : "batched-resident-conv-sep");

    sulfur_scheduler_resident_observe(context->scheduler, dev_idx, prog_a, conv_profile_key,
                                      conv_elements, upload_seconds, timing.complete_host_seconds,
                                      timing.device_seconds, readback_seconds,
                                      timing.device_time_available);
    const double total_ops = pass_ops * 2.0 * (double)passes;
    const double total_xfer = (double)(upload_bytes + readback_bytes);
    if (total_ops > 0.0 && total_xfer > 0.0 && isfinite(recurring_elapsed)) {
        sulfur_math_class_profile *profile =
            &context->profiles[SULFUR_MATH_CLASS_CONVOLUTION][fp64 ? 1U : 0U];
        const double xfer_s = upload_seconds + readback_seconds;
        const double fixed_s = (timing.device_time_available &&
                                timing.complete_host_seconds > timing.device_seconds)
            ? (timing.complete_host_seconds - timing.device_seconds) : 0.0;
        const double comp_s = recurring_elapsed > (xfer_s + fixed_s)
            ? (recurring_elapsed - xfer_s - fixed_s) : 0.0;
        const double obs_op = comp_s / total_ops;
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
        if (total_ops > profile->max_scheduled_work_ops) {
            profile->max_scheduled_work_ops = total_ops;
        }
        ++profile->scheduled_samples;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status convolve_gaussian_run(sulfur_math_context *context, bool fp64,
                                           const void *in, void *out,
                                           uint32_t width, uint32_t height,
                                           uint32_t radius, double sigma, uint32_t passes)
{
    if (in == NULL || out == NULL || width == 0U || height == 0U || passes == 0U ||
        !isfinite(sigma) || sigma <= 0.0 || radius > 1024U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double operation_started = sulfur_math_now();
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t pixels = 0U;
    uint64_t image_bytes = 0U;
    if (!sulfur_math_mul_u64(width, height, &pixels) ||
        !sulfur_math_mul_u64(pixels, elem, &image_bytes) || image_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(in, out, image_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool in_place = in == out;
    const uint32_t taps = 2U * radius + 1U;
    const uint64_t kernel_bytes = (uint64_t)taps * elem;
    void *weights = malloc((size_t)kernel_bytes);
    if (weights == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status kstat = fp64
        ? sulfur_gaussian_kernel_f64(radius, sigma, weights)
        : sulfur_gaussian_kernel_f32(radius, (float)sigma, weights);
    if (kstat != SULFUR_STATUS_SUCCESS) {
        free(weights);
        return kstat;
    }

    const bool fused_eligible = radius <= 16U;
    const double pass_ops = (double)pixels * (double)taps * 2.0;
    const uint64_t pass_xfer = image_bytes * 2U + kernel_bytes;
    const uint64_t row_bytes = (uint64_t)width * elem;
    void *temp = NULL;

    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_CONVOLUTION, fp64,
                                    pass_ops * 2.0 * (double)passes, pass_xfer)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc h_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_gaussian_h_fp64_spirv :
                            (const void *)sulfur_math_gaussian_h_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_gaussian_h_fp64_spirv) :
                                 sizeof(sulfur_math_gaussian_h_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(gauss_h_push),
            .local_size = {16U, 16U, 1U},
            .required_features = {.float_64 = fp64},
        };
        const sulfur_compute_program_desc v_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_gaussian_v_fp64_spirv :
                            (const void *)sulfur_math_gaussian_v_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_gaussian_v_fp64_spirv) :
                                 sizeof(sulfur_math_gaussian_v_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(gauss_v_push),
            .local_size = {16U, 16U, 1U},
            .required_features = {.float_64 = fp64},
        };
        const sulfur_compute_program_desc fused_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_gaussian_fused_fp64_spirv :
                            (const void *)sulfur_math_gaussian_fused_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_gaussian_fused_fp64_spirv) :
                                 sizeof(sulfur_math_gaussian_fused_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(gauss_v_push),
            .local_size = {16U, 16U, 1U},
            .shared_memory_bytes = 48U * 16U * (uint32_t)elem,
            .required_features = {.float_64 = fp64},
        };
        const uint64_t size_bucket = pixels < 262144U ? 0U :
                                     pixels < 2097152U ? 1U :
                                     pixels < 16777216U ? 2U : 3U;
        const uint64_t rad_bucket = radius <= 4U ? 0U : radius <= 10U ? 1U :
                                    radius <= 16U ? 2U : 3U;
        const uint64_t variant_key = (0xB00ULL << 32U) | ((uint64_t)fp64 << 24U) |
                                     ((uint64_t)(passes > 1U) << 16U) | (rad_bucket << 8U) |
                                     size_bucket;
        /* 0 = resident-separable, 1 = resident-fused (r<=16), 2 = partitioned-separable */
        uint32_t cands[3] = {0U, 1U, 2U};
        uint32_t cand_count = fused_eligible ? 3U : 2U;
        if (!fused_eligible) {
            cands[1] = 2U;
        }
        const sulfur_math_program_id id_h = fp64 ? SULFUR_MATH_PROG_GAUSS_H_F64 :
                                                   SULFUR_MATH_PROG_GAUSS_H_F32;
        const sulfur_math_program_id id_v = fp64 ? SULFUR_MATH_PROG_GAUSS_V_F64 :
                                                   SULFUR_MATH_PROG_GAUSS_V_F32;
        const sulfur_math_program_id id_f = fp64 ? SULFUR_MATH_PROG_GAUSS_FUSED_F64 :
                                                   SULFUR_MATH_PROG_GAUSS_FUSED_F32;
        for (uint32_t attempt = 0U; attempt < cand_count; ++attempt) {
            const uint32_t chosen = sulfur_math_variant_choose(context, variant_key,
                                                               cands, cand_count);
            if (chosen == 1U && fused_eligible) {
                sulfur_compute_program *program = NULL;
                if (sulfur_math_get_program(context, id_f, &fused_desc, &program) ==
                    SULFUR_STATUS_SUCCESS) {
                    const sulfur_status res_stat = convolve_execute_resident(
                        context, fp64, true, program, NULL, in, out, weights, image_bytes,
                        kernel_bytes, width, height, radius, passes, pass_ops, operation_started);
                    if (res_stat == SULFUR_STATUS_SUCCESS) {
                        const double rec = context->last_diagnostics.upload_seconds +
                                           context->last_diagnostics.compute_host_seconds +
                                           context->last_diagnostics.readback_seconds;
                        const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.01;
                        sulfur_math_variant_observe_ex(
                            context, variant_key, 1U,
                            rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                        free(weights);
                        free(temp);
                        return SULFUR_STATUS_SUCCESS;
                    }
                    if (res_stat != SULFUR_STATUS_UNSUPPORTED) {
                        free(weights);
                        free(temp);
                        return res_stat;
                    }
                }
                sulfur_math_variant_mark_unavailable(context, variant_key, 1U);
            } else if (chosen == 0U) {
                sulfur_compute_program *prog_h = NULL;
                sulfur_compute_program *prog_v = NULL;
                if (sulfur_math_get_program(context, id_h, &h_desc, &prog_h) ==
                        SULFUR_STATUS_SUCCESS &&
                    sulfur_math_get_program(context, id_v, &v_desc, &prog_v) ==
                        SULFUR_STATUS_SUCCESS) {
                    const sulfur_status res_stat = convolve_execute_resident(
                        context, fp64, false, prog_h, prog_v, in, out, weights, image_bytes,
                        kernel_bytes, width, height, radius, passes, pass_ops, operation_started);
                    if (res_stat == SULFUR_STATUS_SUCCESS) {
                        const double rec = context->last_diagnostics.upload_seconds +
                                           context->last_diagnostics.compute_host_seconds +
                                           context->last_diagnostics.readback_seconds;
                        const bool cold = context->last_diagnostics.buffer_allocations > 0U ||
                                          context->last_diagnostics.initialization_seconds > 0.01;
                        sulfur_math_variant_observe_ex(
                            context, variant_key, 0U,
                            rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds, cold);
                        free(weights);
                        free(temp);
                        return SULFUR_STATUS_SUCCESS;
                    }
                    if (res_stat != SULFUR_STATUS_UNSUPPORTED) {
                        free(weights);
                        free(temp);
                        return res_stat;
                    }
                }
                sulfur_math_variant_mark_unavailable(context, variant_key, 0U);
            } else {
                sulfur_compute_program *prog_h = NULL;
                sulfur_compute_program *prog_v = NULL;
                if (sulfur_math_get_program(context, id_h, &h_desc, &prog_h) ==
                        SULFUR_STATUS_SUCCESS &&
                    sulfur_math_get_program(context, id_v, &v_desc, &prog_v) ==
                        SULFUR_STATUS_SUCCESS) {
                    if (temp == NULL) {
                        temp = malloc((size_t)image_bytes);
                        if (temp == NULL) {
                            free(weights);
                            return SULFUR_STATUS_ALLOCATION_FAILED;
                        }
                    }
                    sulfur_math_begin_operation(context);
                    gauss_state state = {.width = width, .height = height, .radius = radius};
                    sulfur_status sched = SULFUR_STATUS_SUCCESS;
                    for (uint32_t p = 0U; p < passes; ++p) {
                        const void *src_img = (p == 0U) ? in : out;
                        const sulfur_scheduler_binding h_bindings[3] = {
                            {.binding = 0U, .input = src_img, .bytes_per_element = row_bytes},
                            {.binding = 1U, .input = weights, .shared_bytes = kernel_bytes},
                            {.binding = 2U, .output = temp, .bytes_per_element = row_bytes},
                        };
                        const sulfur_scheduler_workload h_work = {
                            .program = prog_h,
                            .element_count = height,
                            .bindings = h_bindings,
                            .binding_count = 3U,
                            .partition = gauss_h_partition,
                            .user = &state,
                            .profile_key = ((uint64_t)fp64 << 48U) ^ (1100ULL << 32U) ^
                                           ((uint64_t)width << 12U) ^ radius,
                        };
                        sched = sulfur_math_execute_scheduled(
                            context, SULFUR_MATH_CLASS_CONVOLUTION, fp64, pass_ops, pass_xfer,
                            &h_work);
                        if (sched != SULFUR_STATUS_SUCCESS) {
                            break;
                        }
                        const sulfur_scheduler_binding v_bindings[3] = {
                            {.binding = 0U, .input = temp, .bytes_per_element = row_bytes,
                             .halo_elements = radius},
                            {.binding = 1U, .input = weights, .shared_bytes = kernel_bytes},
                            {.binding = 2U, .output = out, .bytes_per_element = row_bytes},
                        };
                        const sulfur_scheduler_workload v_work = {
                            .program = prog_v,
                            .element_count = height,
                            .bindings = v_bindings,
                            .binding_count = 3U,
                            .partition = gauss_v_partition,
                            .user = &state,
                            .profile_key = ((uint64_t)fp64 << 48U) ^ (1101ULL << 32U) ^
                                           ((uint64_t)width << 12U) ^ radius,
                        };
                        sched = sulfur_math_execute_scheduled(
                            context, SULFUR_MATH_CLASS_CONVOLUTION, fp64, pass_ops, pass_xfer,
                            &v_work);
                        if (sched != SULFUR_STATUS_SUCCESS) {
                            break;
                        }
                    }
                    sulfur_math_end_operation(context, operation_started);
                    if (sched == SULFUR_STATUS_SUCCESS) {
                        const double rec = context->last_diagnostics.upload_seconds +
                                           context->last_diagnostics.compute_host_seconds +
                                           context->last_diagnostics.readback_seconds;
                        sulfur_math_variant_observe(context, variant_key, 2U,
                                                    rec > 0.0 ? rec : context->last_diagnostics.elapsed_seconds);
                        snprintf(context->last_diagnostics.variant,
                                 sizeof(context->last_diagnostics.variant),
                                 "partitioned-conv-sep");
                        free(weights);
                        free(temp);
                        return SULFUR_STATUS_SUCCESS;
                    }
                    if (sched != SULFUR_STATUS_UNSUPPORTED) {
                        free(weights);
                        free(temp);
                        return sched;
                    }
                }
                sulfur_math_variant_mark_unavailable(context, variant_key, 2U);
            }
        }
    }
    (void)in_place;

    if (temp == NULL) {
        temp = malloc((size_t)image_bytes);
        if (temp == NULL) {
            free(weights);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    const double started = sulfur_math_now();
    const int r = (int)radius;
    const int w = (int)width;
    const int h = (int)height;
    for (uint32_t p = 0U; p < passes; ++p) {
        if (fp64) {
            const double *src = (p == 0U) ? (const double *)in : (const double *)out;
            const double *kw = weights;
            double *tmp = temp;
            double *dst = out;
            for (int y = 0; y < h; ++y) {
                const size_t row = (size_t)y * (size_t)width;
                for (int x = 0; x < w; ++x) {
                    double acc = 0.0;
                    for (int k = -r; k <= r; ++k) {
                        int sx = x + k;
                        if (sx < 0) {
                            sx = 0;
                        } else if (sx >= w) {
                            sx = w - 1;
                        }
                        acc += src[row + (size_t)sx] * kw[k + r];
                    }
                    tmp[row + (size_t)x] = acc;
                }
            }
            for (int y = 0; y < h; ++y) {
                const size_t dst_row = (size_t)y * (size_t)width;
                memset(&dst[dst_row], 0, (size_t)row_bytes);
                for (int k = -r; k <= r; ++k) {
                    int sy = y + k;
                    if (sy < 0) {
                        sy = 0;
                    } else if (sy >= h) {
                        sy = h - 1;
                    }
                    const double wk = kw[k + r];
                    const double *src_row = &tmp[(size_t)sy * (size_t)width];
                    double *out_row = &dst[dst_row];
                    for (uint32_t x = 0U; x < width; ++x) {
                        out_row[x] += src_row[x] * wk;
                    }
                }
            }
        } else {
            const float *src = (p == 0U) ? (const float *)in : (const float *)out;
            const float *kw = weights;
            float *tmp = temp;
            float *dst = out;
            for (int y = 0; y < h; ++y) {
                const size_t row = (size_t)y * (size_t)width;
                for (int x = 0; x < w; ++x) {
                    float acc = 0.0f;
                    for (int k = -r; k <= r; ++k) {
                        int sx = x + k;
                        if (sx < 0) {
                            sx = 0;
                        } else if (sx >= w) {
                            sx = w - 1;
                        }
                        acc += src[row + (size_t)sx] * kw[k + r];
                    }
                    tmp[row + (size_t)x] = acc;
                }
            }
            for (int y = 0; y < h; ++y) {
                const size_t dst_row = (size_t)y * (size_t)width;
                memset(&dst[dst_row], 0, (size_t)row_bytes);
                for (int k = -r; k <= r; ++k) {
                    int sy = y + k;
                    if (sy < 0) {
                        sy = 0;
                    } else if (sy >= h) {
                        sy = h - 1;
                    }
                    const float wk = kw[k + r];
                    const float *src_row = &tmp[(size_t)sy * (size_t)width];
                    float *out_row = &dst[dst_row];
                    for (uint32_t x = 0U; x < width; ++x) {
                        out_row[x] += src_row[x] * wk;
                    }
                }
            }
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_CONVOLUTION, fp64,
                              pass_ops * 2.0 * (double)passes, pass_xfer * 2U * passes,
                              sulfur_math_now() - started);
    free(weights);
    free(temp);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_convolve_gaussian_2d_f32(sulfur_math_context *context,
                                              const float *in, float *out,
                                              uint32_t width, uint32_t height,
                                              uint32_t radius, float sigma, uint32_t passes)
{
    return convolve_gaussian_run(context, false, in, out, width, height,
                                 radius, (double)sigma, passes);
}

sulfur_status sulfur_convolve_gaussian_2d_f64(sulfur_math_context *context,
                                              const double *in, double *out,
                                              uint32_t width, uint32_t height,
                                              uint32_t radius, double sigma, uint32_t passes)
{
    return convolve_gaussian_run(context, true, in, out, width, height,
                                 radius, sigma, passes);
}
