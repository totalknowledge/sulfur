#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "src/math/convolution/dct_fp32.inc"
#include "src/math/convolution/dct_fp64.inc"

static const double SULFUR_DCT_PI = 3.14159265358979323846264338327950288;

typedef struct dct_push {
    uint32_t width;
    uint32_t block_size;
    uint32_t blocks_x;
    uint32_t blocks_y;
} dct_push;

typedef struct dct_part_state {
    uint32_t width;
    uint32_t block_size;
    uint32_t blocks_x;
} dct_part_state;

static void dct_build_matrix_f64(uint32_t block_size, sulfur_dct_direction direction,
                                 double *mat_t)
{
    const double inv_n = 1.0 / (double)block_size;
    const double alpha0 = sqrt(inv_n);
    const double alpha_k = sqrt(2.0 * inv_n);
    const double scale = SULFUR_DCT_PI / (2.0 * (double)block_size);
    for (uint32_t k = 0U; k < block_size; ++k) {
        const double a = (k == 0U) ? alpha0 : alpha_k;
        for (uint32_t n = 0U; n < block_size; ++n) {
            const double val = a * cos(scale * (double)(2U * n + 1U) * (double)k);
            if (direction == SULFUR_DCT_FORWARD) {
                mat_t[n * block_size + k] = val;
            } else {
                mat_t[k * block_size + n] = val;
            }
        }
    }
}

static void dct_build_matrix_f32(uint32_t block_size, sulfur_dct_direction direction,
                                 float *mat_t)
{
    double tmp[1024];
    dct_build_matrix_f64(block_size, direction, tmp);
    const uint32_t nn = block_size * block_size;
    for (uint32_t i = 0U; i < nn; ++i) {
        mat_t[i] = (float)tmp[i];
    }
}

static sulfur_status dct_partition(void *user, uint64_t first, uint32_t count,
                                   void *push, uint32_t size, uint32_t workgroups[3])
{
    const dct_part_state *state = user;
    (void)first;
    if (size != sizeof(dct_push) || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t part_pixels = (uint64_t)count * (uint64_t)state->block_size *
                                 (uint64_t)state->width;
    if (part_pixels > UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    dct_push *p = push;
    p->width = state->width;
    p->block_size = state->block_size;
    p->blocks_x = state->blocks_x;
    p->blocks_y = count;
    workgroups[0] = state->blocks_x;
    workgroups[1] = count;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status dct_execute_resident(sulfur_math_context *context, bool fp64,
                                          sulfur_compute_program *program,
                                          const void *in, void *out, const void *mat_t,
                                          uint32_t width, uint32_t height, uint32_t block_size,
                                          sulfur_dct_direction direction, uint64_t image_bytes,
                                          uint64_t mat_bytes, double work_ops,
                                          double operation_started)
{
    const uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (context == NULL || context->scheduler_unavailable || pixels > UINT32_MAX) {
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
    const uint32_t blocks_x = width / block_size;
    const uint32_t blocks_y = height / block_size;
    const uint64_t total_device_bytes = image_bytes * 2U + mat_bytes;
    const uint64_t largest_buffer = image_bytes > mat_bytes ? image_bytes : mat_bytes;
    const uint64_t profile_key = ((uint64_t)fp64 << 48U) ^ (0xDC70ULL << 32U) ^
                                 ((uint64_t)block_size << 8U) ^ (uint64_t)direction;
    size_t dev_idx = SIZE_MAX;
    double dev_share = 0.0;
    size_t dev_count = 0U;
    sulfur_status status = sulfur_scheduler_select_devices(
        context->scheduler, program, profile_key, pixels, largest_buffer,
        total_device_bytes, 0U, 1U, false, 1U, &dev_idx, &dev_share, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_device_info *dinfo = &context->scheduler->devices[dev_idx].info;
    if (blocks_x > dinfo->limits.max_workgroup_count[0] ||
        blocks_y > dinfo->limits.max_workgroup_count[1]) {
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
    sulfur_buffer *buf_mat = NULL;
    sulfur_buffer *buf_out = NULL;
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, image_bytes,
                                               &buf_in, &allocs, &reuses);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, mat_bytes,
                                                   &buf_mat, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, image_bytes,
                                                   &buf_out, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
        sulfur_math_evict_idle(context, dev_idx);
        sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, image_bytes,
                                                   &buf_in, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, mat_bytes,
                                                       &buf_mat, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, image_bytes,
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
                                              image_bytes, &upload_seconds, &upload_bytes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 1U, mat_t, 0U,
                                                  mat_bytes, &upload_seconds, &upload_bytes);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const sulfur_compute_buffer_binding bindings[3] = {
        {.binding = 0U, .buffer = buf_in, .size = image_bytes},
        {.binding = 1U, .buffer = buf_mat, .size = mat_bytes},
        {.binding = 2U, .buffer = buf_out, .size = image_bytes},
    };
    const dct_push push = {
        .width = width,
        .block_size = block_size,
        .blocks_x = blocks_x,
        .blocks_y = blocks_y,
    };
    const sulfur_compute_stage stage = {
        .pipeline = pipeline,
        .dispatch = {
            .bindings = bindings,
            .binding_count = 3U,
            .push_constants = &push,
            .push_constant_size = sizeof(push),
            .workgroups = {blocks_x, blocks_y, 1U},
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
    sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 2U, image_bytes);

    double readback_seconds = 0.0;
    uint64_t readback_bytes = 0U;
    status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 2U, out, 0U,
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
             "resident-dct");

    sulfur_scheduler_resident_observe(context->scheduler, dev_idx, program, profile_key,
                                      pixels, upload_seconds, timing.complete_host_seconds,
                                      timing.device_seconds, readback_seconds,
                                      timing.device_time_available);

    const double total_xfer = (double)(upload_bytes + readback_bytes);
    if (work_ops > 0.0 && total_xfer > 0.0 && isfinite(recurring_elapsed)) {
        sulfur_math_class_profile *profile =
            &context->profiles[SULFUR_MATH_CLASS_DCT][fp64 ? 1U : 0U];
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

typedef struct dct_native_ctx {
    const void *in;
    void *out;
    const double *mat_f64;
    const float *mat_f32;
    uint32_t width;
    uint32_t blocks_x;
    uint32_t block_size;
    bool fp64;
} dct_native_ctx;

static void dct_native_slice(void *user, uint64_t begin, uint64_t end, uint32_t worker_idx)
{
    (void)worker_idx;
    const dct_native_ctx *c = user;
    const uint32_t n = c->block_size;
    const uint32_t width = c->width;
    const uint32_t blocks_x = c->blocks_x;
    if (c->fp64) {
        const double *src = c->in;
        double *dst = c->out;
        const double *mat = c->mat_f64;
        double tile[1024];
        double temp[1024];
        for (uint64_t by = begin; by < end; ++by) {
            const uint32_t base_y = (uint32_t)by * n;
            for (uint32_t bx = 0U; bx < blocks_x; ++bx) {
                const uint32_t base_x = bx * n;
                for (uint32_t r = 0U; r < n; ++r) {
                    const size_t srow = (size_t)(base_y + r) * (size_t)width + (size_t)base_x;
                    for (uint32_t col = 0U; col < n; ++col) {
                        tile[r * n + col] = src[srow + col];
                    }
                }
                for (uint32_t r = 0U; r < n; ++r) {
                    const double *trow = &tile[r * n];
                    double *drow = &temp[r * n];
                    for (uint32_t u = 0U; u < n; ++u) {
                        double acc = 0.0;
                        for (uint32_t col = 0U; col < n; ++col) {
                            acc += trow[col] * mat[col * n + u];
                        }
                        drow[u] = acc;
                    }
                }
                for (uint32_t v = 0U; v < n; ++v) {
                    double *orow = &dst[(size_t)(base_y + v) * (size_t)width + (size_t)base_x];
                    for (uint32_t u = 0U; u < n; ++u) {
                        double acc = 0.0;
                        for (uint32_t r = 0U; r < n; ++r) {
                            acc += mat[r * n + v] * temp[r * n + u];
                        }
                        orow[u] = acc;
                    }
                }
            }
        }
    } else {
        const float *src = c->in;
        float *dst = c->out;
        const float *mat = c->mat_f32;
        float tile[1024];
        float temp[1024];
        for (uint64_t by = begin; by < end; ++by) {
            const uint32_t base_y = (uint32_t)by * n;
            for (uint32_t bx = 0U; bx < blocks_x; ++bx) {
                const uint32_t base_x = bx * n;
                for (uint32_t r = 0U; r < n; ++r) {
                    const size_t srow = (size_t)(base_y + r) * (size_t)width + (size_t)base_x;
                    for (uint32_t col = 0U; col < n; ++col) {
                        tile[r * n + col] = src[srow + col];
                    }
                }
                for (uint32_t r = 0U; r < n; ++r) {
                    const float *trow = &tile[r * n];
                    float *drow = &temp[r * n];
                    for (uint32_t u = 0U; u < n; ++u) {
                        float acc = 0.0f;
                        for (uint32_t col = 0U; col < n; ++col) {
                            acc += trow[col] * mat[col * n + u];
                        }
                        drow[u] = acc;
                    }
                }
                for (uint32_t v = 0U; v < n; ++v) {
                    float *orow = &dst[(size_t)(base_y + v) * (size_t)width + (size_t)base_x];
                    for (uint32_t u = 0U; u < n; ++u) {
                        float acc = 0.0f;
                        for (uint32_t r = 0U; r < n; ++r) {
                            acc += mat[r * n + v] * temp[r * n + u];
                        }
                        orow[u] = acc;
                    }
                }
            }
        }
    }
}

static sulfur_status dct2d_block_run(sulfur_math_context *context, bool fp64,
                                     const void *in, void *out,
                                     uint32_t width, uint32_t height,
                                     uint32_t block_size, sulfur_dct_direction direction)
{
    if (in == NULL || out == NULL ||
        (block_size != 8U && block_size != 16U && block_size != 32U) ||
        width == 0U || height == 0U ||
        (width % block_size) != 0U || (height % block_size) != 0U ||
        (direction != SULFUR_DCT_FORWARD && direction != SULFUR_DCT_INVERSE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double operation_started = sulfur_math_now();
    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    uint64_t pixels = 0U;
    uint64_t image_bytes = 0U;
    if (!sulfur_math_mul_u64(width, height, &pixels) ||
        !sulfur_math_mul_u64(pixels, elem, &image_bytes) ||
        image_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(in, out, image_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    double mat_f64[1024];
    float mat_f32[1024];
    const void *mat_ptr = NULL;
    const uint64_t mat_bytes = (uint64_t)block_size * (uint64_t)block_size * elem;
    if (fp64) {
        dct_build_matrix_f64(block_size, direction, mat_f64);
        mat_ptr = mat_f64;
    } else {
        dct_build_matrix_f32(block_size, direction, mat_f32);
        mat_ptr = mat_f32;
    }

    const uint32_t blocks_x = width / block_size;
    const uint32_t blocks_y = height / block_size;
    const double work_ops = 2.0 * (double)pixels * (2.0 * (double)block_size);
    const uint64_t transfer_bytes = image_bytes * 2U + mat_bytes;

    const uint64_t strat_key = sulfur_math_workload_key(
        SULFUR_MATH_CLASS_DCT, (uint32_t)direction, fp64 ? SULFUR_MATH_F64 : SULFUR_MATH_F32,
        pixels, block_size);
    char reason[128] = {0};
    const sulfur_math_strategy strat = sulfur_math_choose_strategy(
        context, strat_key, work_ops, transfer_bytes, blocks_y >= 2U, true,
        reason, sizeof(reason));
    const char *excl = NULL;

    if (strat == SULFUR_MATH_STRATEGY_SCHEDULED) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_dct_fp64_spirv
                          : (const void *)sulfur_math_dct_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_dct_fp64_spirv)
                               : sizeof(sulfur_math_dct_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(dct_push),
            .local_size = {64U, 1U, 1U},
            .shared_memory_bytes = 2048U * (uint32_t)elem,
            .required_features = {.float_64 = fp64},
        };
        const sulfur_math_program_id prog_id = fp64 ? SULFUR_MATH_PROG_DCT_F64
                                                    : SULFUR_MATH_PROG_DCT_F32;
        sulfur_compute_program *program = NULL;
        if (sulfur_math_get_program(context, prog_id, &prog_desc, &program) ==
            SULFUR_STATUS_SUCCESS) {
            const uint64_t size_bucket = pixels < 262144U ? 0U :
                                         pixels < 4194304U ? 1U :
                                         pixels < 33554432U ? 2U : 3U;
            const uint64_t variant_key = (0xDC7ULL << 32U) | ((uint64_t)fp64 << 24U) |
                                         ((uint64_t)block_size << 8U) | size_bucket;
            const uint32_t cands[2] = {0U, 1U};
            for (uint32_t attempt = 0U; attempt < 2U; ++attempt) {
                const uint32_t chosen = sulfur_math_variant_choose(context, variant_key,
                                                                   cands, 2U);
                if (chosen == 0U) {
                    const sulfur_status st = dct_execute_resident(
                        context, fp64, program, in, out, mat_ptr, width, height, block_size,
                        direction, image_bytes, mat_bytes, work_ops, operation_started);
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
                    const uint64_t block_row_bytes = (uint64_t)width * (uint64_t)block_size * elem;
                    dct_part_state state = {
                        .width = width,
                        .block_size = block_size,
                        .blocks_x = blocks_x,
                    };
                    const sulfur_scheduler_binding bindings[3] = {
                        {.binding = 0U, .input = in, .bytes_per_element = block_row_bytes},
                        {.binding = 1U, .input = mat_ptr, .shared_bytes = mat_bytes},
                        {.binding = 2U, .output = out, .bytes_per_element = block_row_bytes},
                    };
                    const sulfur_scheduler_workload workload = {
                        .program = program,
                        .element_count = blocks_y,
                        .bindings = bindings,
                        .binding_count = 3U,
                        .partition = dct_partition,
                        .user = &state,
                        .profile_key = ((uint64_t)fp64 << 48U) ^ (0xDC71ULL << 32U) ^
                                       ((uint64_t)width << 8U) ^ block_size,
                    };
                    sulfur_math_begin_operation(context);
                    const sulfur_status sched = sulfur_math_execute_scheduled(
                        context, SULFUR_MATH_CLASS_DCT, fp64, work_ops, transfer_bytes, &workload);
                    sulfur_math_end_operation(context, operation_started);
                    if (sched == SULFUR_STATUS_SUCCESS) {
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
                        snprintf(context->last_diagnostics.variant,
                                 sizeof(context->last_diagnostics.variant),
                                 "partitioned-dct");
                        snprintf(context->last_diagnostics.selection_reason,
                                 sizeof(context->last_diagnostics.selection_reason), "%s", reason);
                        return SULFUR_STATUS_SUCCESS;
                    }
                    if (sched != SULFUR_STATUS_UNSUPPORTED) {
                        return sched;
                    }
                    sulfur_math_variant_mark_unavailable(context, variant_key, 1U);
                }
            }
        }
        sulfur_math_mark_strategy_unavailable(context, strat_key, SULFUR_MATH_STRATEGY_SCHEDULED);
        excl = "scheduled DCT execution unsupported";
    }

    const double started = sulfur_math_now();
    dct_native_ctx nctx = {
        .in = in, .out = out, .mat_f64 = mat_f64, .mat_f32 = mat_f32,
        .width = width, .blocks_x = blocks_x, .block_size = block_size, .fp64 = fp64,
    };
    uint32_t workers = 1U;
    if (strat == SULFUR_MATH_STRATEGY_NATIVE_MULTI ||
        (strat == SULFUR_MATH_STRATEGY_SCHEDULED && blocks_y >= 2U)) {
        workers = sulfur_native_pool_parallel_for(
            sulfur_math_get_native_pool(context), blocks_y, 1U, dct_native_slice, &nctx);
    } else {
        dct_native_slice(&nctx, 0U, blocks_y, 0U);
    }
    const double elapsed = sulfur_math_now() - started;
    const sulfur_math_strategy actual = workers > 1U ? SULFUR_MATH_STRATEGY_NATIVE_MULTI
                                                     : SULFUR_MATH_STRATEGY_NATIVE_SINGLE;
    sulfur_math_observe_strategy(context, strat_key, actual, elapsed, false);
    sulfur_math_record_native_ex(context, SULFUR_MATH_CLASS_DCT, fp64, work_ops,
                                 transfer_bytes, elapsed, workers,
                                 workers > 1U ? "native-multi" : "native-single", reason, excl);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_dct2d_block_f32(sulfur_math_context *context,
                                     const float *in, float *out,
                                     uint32_t width, uint32_t height,
                                     uint32_t block_size,
                                     sulfur_dct_direction direction)
{
    return dct2d_block_run(context, false, in, out, width, height, block_size, direction);
}

sulfur_status sulfur_dct2d_block_f64(sulfur_math_context *context,
                                     const double *in, double *out,
                                     uint32_t width, uint32_t height,
                                     uint32_t block_size,
                                     sulfur_dct_direction direction)
{
    return dct2d_block_run(context, true, in, out, width, height, block_size, direction);
}
