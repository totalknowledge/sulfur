#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/matrix/chol_ops_fp32.inc"
#include "src/math/matrix/chol_ops_fp64.inc"

#define CHOL_CPU_BLOCK 64U
#define CHOL_GPU_BLOCK 32U

typedef struct chol_push {
    uint32_t n;
    uint32_t k0;
    uint32_t bs;
    uint32_t mode;
} chol_push;

static uint64_t chol_elem_size(sulfur_math_type type)
{
    if (type == SULFUR_MATH_F32) {
        return sizeof(float);
    }
    if (type == SULFUR_MATH_F64) {
        return sizeof(double);
    }
    return 0U;
}

static bool chol_matrix_valid(const sulfur_matrix *m, uint64_t *bytes_out)
{
    if (m == NULL || m->data == NULL || m->rows == 0U || m->cols == 0U) {
        return false;
    }
    const uint64_t elem = chol_elem_size(m->type);
    if (elem == 0U) {
        return false;
    }
    uint64_t count = 0U;
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(m->rows, m->cols, &count) ||
        !sulfur_math_mul_u64(count, elem, &bytes) || bytes > SIZE_MAX) {
        return false;
    }
    if (bytes_out != NULL) {
        *bytes_out = bytes;
    }
    return true;
}

static void chol_record_class_profile(sulfur_math_context *context, bool fp64,
                                      double work_ops, double total_xfer,
                                      double recurring_elapsed, double upload_seconds,
                                      double readback_seconds, double compute_host_seconds,
                                      double compute_device_seconds, bool has_dev_time)
{
    if (context == NULL || !(work_ops > 0.0) || !(total_xfer > 0.0) ||
        !isfinite(recurring_elapsed) || !(recurring_elapsed > 0.0)) {
        return;
    }
    sulfur_math_class_profile *profile =
        &context->profiles[SULFUR_MATH_CLASS_CHOLESKY][fp64 ? 1U : 0U];
    const double xfer_s = upload_seconds + readback_seconds;
    const double fixed_s = (has_dev_time && compute_host_seconds > compute_device_seconds)
        ? (compute_host_seconds - compute_device_seconds) : 0.0;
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

static sulfur_status cholesky_cpu_f32(const float *a, float *l, uint64_t n)
{
    const float sym_tol = 1.0e-5f;
    for (uint64_t r = 0U; r < n; ++r) {
        const float dr = a[r * n + r];
        if (!isfinite(dr) || !(dr > 0.0f)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const float abs_dr = fabsf(dr);
        for (uint64_t c = 0U; c < r; ++c) {
            const float arc = a[r * n + c];
            const float acr = a[c * n + r];
            if (!isfinite(arc) || !isfinite(acr)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            const float abs_dc = fabsf(a[c * n + c]);
            float local_scale = fabsf(arc);
            if (fabsf(acr) > local_scale) {
                local_scale = fabsf(acr);
            }
            if (abs_dr > local_scale) {
                local_scale = abs_dr;
            }
            if (abs_dc > local_scale) {
                local_scale = abs_dc;
            }
            if (fabsf(arc - acr) > sym_tol * local_scale) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
    }

    if (l != a) {
        for (uint64_t r = 0U; r < n; ++r) {
            memcpy(&l[r * n], &a[r * n], (size_t)((r + 1U) * sizeof(float)));
        }
    }

    for (uint64_t k0 = 0U; k0 < n; k0 += CHOL_CPU_BLOCK) {
        const uint64_t bs = (n - k0) < CHOL_CPU_BLOCK ? (n - k0) : CHOL_CPU_BLOCK;
        const uint64_t k_end = k0 + bs;

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t kj = k0 + j;
            const float diag = l[kj * n + kj];
            if (!isfinite(diag) || !(diag > 0.0f)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            const float d = sqrtf(diag);
            l[kj * n + kj] = d;
            const float inv_d = 1.0f / d;
            for (uint64_t r = j + 1U; r < bs; ++r) {
                l[(k0 + r) * n + kj] *= inv_d;
            }
            for (uint64_t r = j + 1U; r < bs; ++r) {
                float *row_r = &l[(k0 + r) * n];
                const float lrj = row_r[kj];
                for (uint64_t c = j + 1U; c <= r; ++c) {
                    row_r[k0 + c] -= lrj * l[(k0 + c) * n + kj];
                }
            }
        }

        if (k_end < n) {
            for (uint64_t r = k_end; r < n; ++r) {
                float *row_r = &l[r * n + k0];
                for (uint64_t c = 0U; c < bs; ++c) {
                    const float *row_c = &l[(k0 + c) * n + k0];
                    float sum = row_r[c];
                    for (uint64_t p = 0U; p < c; ++p) {
                        sum -= row_r[p] * row_c[p];
                    }
                    row_r[c] = sum / row_c[c];
                }
            }
            for (uint64_t r = k_end; r < n; ++r) {
                const float *lr = &l[r * n + k0];
                float *ar = &l[r * n];
                for (uint64_t c = k_end; c <= r; ++c) {
                    const float *lc = &l[c * n + k0];
                    float sum = 0.0f;
                    for (uint64_t p = 0U; p < bs; ++p) {
                        sum += lr[p] * lc[p];
                    }
                    ar[c] -= sum;
                }
            }
        }
    }

    for (uint64_t r = 0U; r < n; ++r) {
        if (r + 1U < n) {
            memset(&l[r * n + r + 1U], 0, (size_t)((n - 1U - r) * sizeof(float)));
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status cholesky_cpu_f64(const double *a, double *l, uint64_t n)
{
    const double sym_tol = 1.0e-12;
    for (uint64_t r = 0U; r < n; ++r) {
        const double dr = a[r * n + r];
        if (!isfinite(dr) || !(dr > 0.0)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const double abs_dr = fabs(dr);
        for (uint64_t c = 0U; c < r; ++c) {
            const double arc = a[r * n + c];
            const double acr = a[c * n + r];
            if (!isfinite(arc) || !isfinite(acr)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            const double abs_dc = fabs(a[c * n + c]);
            double local_scale = fabs(arc);
            if (fabs(acr) > local_scale) {
                local_scale = fabs(acr);
            }
            if (abs_dr > local_scale) {
                local_scale = abs_dr;
            }
            if (abs_dc > local_scale) {
                local_scale = abs_dc;
            }
            if (fabs(arc - acr) > sym_tol * local_scale) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
    }

    if (l != a) {
        for (uint64_t r = 0U; r < n; ++r) {
            memcpy(&l[r * n], &a[r * n], (size_t)((r + 1U) * sizeof(double)));
        }
    }

    for (uint64_t k0 = 0U; k0 < n; k0 += CHOL_CPU_BLOCK) {
        const uint64_t bs = (n - k0) < CHOL_CPU_BLOCK ? (n - k0) : CHOL_CPU_BLOCK;
        const uint64_t k_end = k0 + bs;

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t kj = k0 + j;
            const double diag = l[kj * n + kj];
            if (!isfinite(diag) || !(diag > 0.0)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            const double d = sqrt(diag);
            l[kj * n + kj] = d;
            const double inv_d = 1.0 / d;
            for (uint64_t r = j + 1U; r < bs; ++r) {
                l[(k0 + r) * n + kj] *= inv_d;
            }
            for (uint64_t r = j + 1U; r < bs; ++r) {
                double *row_r = &l[(k0 + r) * n];
                const double lrj = row_r[kj];
                for (uint64_t c = j + 1U; c <= r; ++c) {
                    row_r[k0 + c] -= lrj * l[(k0 + c) * n + kj];
                }
            }
        }

        if (k_end < n) {
            for (uint64_t r = k_end; r < n; ++r) {
                double *row_r = &l[r * n + k0];
                for (uint64_t c = 0U; c < bs; ++c) {
                    const double *row_c = &l[(k0 + c) * n + k0];
                    double sum = row_r[c];
                    for (uint64_t p = 0U; p < c; ++p) {
                        sum -= row_r[p] * row_c[p];
                    }
                    row_r[c] = sum / row_c[c];
                }
            }
            for (uint64_t r = k_end; r < n; ++r) {
                const double *lr = &l[r * n + k0];
                double *ar = &l[r * n];
                for (uint64_t c = k_end; c <= r; ++c) {
                    const double *lc = &l[c * n + k0];
                    double sum = 0.0;
                    for (uint64_t p = 0U; p < bs; ++p) {
                        sum += lr[p] * lc[p];
                    }
                    ar[c] -= sum;
                }
            }
        }
    }

    for (uint64_t r = 0U; r < n; ++r) {
        if (r + 1U < n) {
            memset(&l[r * n + r + 1U], 0, (size_t)((n - 1U - r) * sizeof(double)));
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status cholesky_execute_resident(sulfur_math_context *context, bool fp64,
                                               const void *a_in, void *l_out, uint64_t n,
                                               uint64_t a_bytes, double work_ops,
                                               double operation_started)
{
    if (context == NULL || context->scheduler_unavailable || n > UINT32_MAX) {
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

    const uint64_t elem = fp64 ? sizeof(double) : sizeof(float);
    const sulfur_compute_binding_desc descs[2] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
    };
    const uint32_t smem = (uint32_t)((32U * 33U + 16U * 33U) * elem);
    const sulfur_compute_program_desc prog_desc = {
        .spirv = fp64 ? (const void *)sulfur_math_chol_ops_fp64_spirv
                      : (const void *)sulfur_math_chol_ops_fp32_spirv,
        .spirv_size = fp64 ? sizeof(sulfur_math_chol_ops_fp64_spirv)
                           : sizeof(sulfur_math_chol_ops_fp32_spirv),
        .entry_point = "main",
        .bindings = descs,
        .binding_count = 2U,
        .push_constant_size = sizeof(chol_push),
        .local_size = {16U, 16U, 1U},
        .shared_memory_bytes = smem,
        .required_features = {.float_64 = fp64},
    };
    const sulfur_math_program_id prog_id = fp64 ? SULFUR_MATH_PROG_CHOL_F64 : SULFUR_MATH_PROG_CHOL_F32;
    sulfur_compute_program *program = NULL;
    sulfur_status status = sulfur_math_get_program(context, prog_id, &prog_desc, &program);
    if (status != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const uint64_t status_bytes = sizeof(uint32_t);
    const uint64_t total_buf = a_bytes + status_bytes;
    const uint64_t profile_key = ((uint64_t)fp64 << 48U) ^ (0x520ULL << 32U) ^ n;

    size_t dev_idx = SIZE_MAX;
    double dev_share = 0.0;
    size_t dev_count = 0U;
    status = sulfur_scheduler_select_devices(
        context->scheduler, program, profile_key, n * n,
        a_bytes, total_buf, 0U, 1U, false, 1U, &dev_idx, &dev_share, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const sulfur_device_info *dinfo = &context->scheduler->devices[dev_idx].info;
    const uint64_t sym_wg = (n - 1U) / 16U + 1U;
    if (sym_wg > dinfo->limits.max_workgroup_count[0] ||
        sym_wg > dinfo->limits.max_workgroup_count[1]) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const double setup_started = sulfur_math_now();
    sulfur_compute_pipeline *pipe = NULL;
    status = sulfur_scheduler_resident_pipeline(context->scheduler, dev_idx, program, &pipe);
    if (status != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
    sulfur_buffer *buf_a = NULL;
    sulfur_buffer *buf_status = NULL;
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, a_bytes,
                                               &buf_a, &allocs, &reuses);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, status_bytes,
                                                   &buf_status, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
        sulfur_math_evict_idle(context, dev_idx);
        sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, a_bytes,
                                                   &buf_a, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, status_bytes,
                                                       &buf_status, &allocs, &reuses);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
    }

    const uint32_t n32 = (uint32_t)n;
    const uint32_t num_blocks = (n32 - 1U) / CHOL_GPU_BLOCK + 1U;
    const uint32_t max_stages = 1U + num_blocks * 3U;
    sulfur_compute_stage *stages = calloc(max_stages, sizeof(*stages));
    chol_push *pushes = calloc(max_stages, sizeof(*pushes));
    if (stages == NULL || pushes == NULL) {
        free(stages);
        free(pushes);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }

    const sulfur_compute_buffer_binding bindings[2] = {
        {.binding = 0U, .buffer = buf_a, .size = a_bytes},
        {.binding = 1U, .buffer = buf_status, .size = status_bytes},
    };
    uint32_t sc = 0U;

    pushes[sc] = (chol_push){.n = n32, .k0 = 0U, .bs = 0U, .mode = 3U};
    stages[sc] = (sulfur_compute_stage){
        .pipeline = pipe,
        .dispatch = {
            .bindings = bindings,
            .binding_count = 2U,
            .push_constants = &pushes[sc],
            .push_constant_size = sizeof(chol_push),
            .workgroups = {(uint32_t)sym_wg, (uint32_t)sym_wg, 1U},
        },
        .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
    };
    ++sc;

    for (uint32_t k0 = 0U; k0 < n32; k0 += CHOL_GPU_BLOCK) {
        const uint32_t bs = (n32 - k0) < CHOL_GPU_BLOCK ? (n32 - k0) : CHOL_GPU_BLOCK;
        const uint32_t rem = n32 - (k0 + bs);

        pushes[sc] = (chol_push){.n = n32, .k0 = k0, .bs = bs, .mode = 0U};
        stages[sc] = (sulfur_compute_stage){
            .pipeline = pipe,
            .dispatch = {
                .bindings = bindings,
                .binding_count = 2U,
                .push_constants = &pushes[sc],
                .push_constant_size = sizeof(chol_push),
                .workgroups = {1U, 1U, 1U},
            },
            .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
        };
        ++sc;

        if (rem > 0U) {
            pushes[sc] = (chol_push){.n = n32, .k0 = k0, .bs = bs, .mode = 1U};
            stages[sc] = (sulfur_compute_stage){
                .pipeline = pipe,
                .dispatch = {
                    .bindings = bindings,
                    .binding_count = 2U,
                    .push_constants = &pushes[sc],
                    .push_constant_size = sizeof(chol_push),
                    .workgroups = {(rem - 1U) / 16U + 1U, 1U, 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
            };
            ++sc;

            const uint32_t tiles = (rem - 1U) / 32U + 1U;
            pushes[sc] = (chol_push){.n = n32, .k0 = k0, .bs = bs, .mode = 2U};
            stages[sc] = (sulfur_compute_stage){
                .pipeline = pipe,
                .dispatch = {
                    .bindings = bindings,
                    .binding_count = 2U,
                    .push_constants = &pushes[sc],
                    .push_constant_size = sizeof(chol_push),
                    .workgroups = {tiles, tiles, 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
            };
            ++sc;
        }
    }

    const double setup_seconds = sulfur_math_now() - setup_started;
    const double recurring_started = sulfur_math_now();

    double upload_seconds = 0.0;
    uint64_t upload_bytes = 0U;
    const uint32_t zero_flag = 0U;
    status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 0U, a_in, 0U, a_bytes,
                                              &upload_seconds, &upload_bytes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 1U, &zero_flag, 0U,
                                                  status_bytes, &upload_seconds, &upload_bytes);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(stages);
        free(pushes);
        return status;
    }

    const sulfur_compute_batch batch = {.stages = stages, .stage_count = sc};
    sulfur_compute_timing timing = {0};
    status = sulfur_compute_execute_batch(&batch, &timing);
    free(stages);
    free(pushes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 0U, a_bytes);
    sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 1U, status_bytes);

    double readback_seconds = 0.0;
    uint64_t readback_bytes = 0U;
    uint32_t flag_out = 0U;
    status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 1U, &flag_out, 0U,
                                                status_bytes, &readback_seconds, &readback_bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (flag_out != 0U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 0U, l_out, 0U,
                                                a_bytes, &readback_seconds, &readback_bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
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
        .scheduled_stages = sc,
        .buffer_allocations = allocs,
        .buffer_reuses = reuses,
        .peak_allocated_bytes = memory.peak_allocated_bytes,
        .retained_allocated_bytes = memory.allocated_bytes,
        .active_buffer_bytes = total_buf,
        .staging_bytes = staging_bytes,
        .buffer_setup_seconds = setup_seconds,
        .queue_submissions = 1U,
        .dispatches = sc,
        .memory_barriers = timing.barrier_count,
        .upload_bytes = upload_bytes,
        .readback_bytes = readback_bytes,
        .device_resident = true,
    };
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
             "resident-blocked-cholesky");

    sulfur_scheduler_resident_observe(context->scheduler, dev_idx, program, profile_key,
                                      n * n, upload_seconds, timing.complete_host_seconds,
                                      timing.device_seconds, readback_seconds,
                                      timing.device_time_available);
    chol_record_class_profile(context, fp64, work_ops, (double)(upload_bytes + readback_bytes),
                              recurring_elapsed, upload_seconds, readback_seconds,
                              timing.complete_host_seconds, timing.device_seconds,
                              timing.device_time_available);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_cholesky(sulfur_math_context *context, const sulfur_matrix *a,
                                     sulfur_matrix *l)
{
    uint64_t a_bytes = 0U;
    uint64_t l_bytes = 0U;
    if (!chol_matrix_valid(a, &a_bytes) || !chol_matrix_valid(l, &l_bytes) ||
        a->rows != a->cols || l->rows != a->rows || l->cols != a->cols || a->type != l->type) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (a->data != l->data && sulfur_math_ranges_overlap(a->data, a_bytes, l->data, l_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const double operation_started = sulfur_math_now();
    const bool fp64 = a->type == SULFUR_MATH_F64;
    const uint64_t n = a->rows;
    const double work_ops = (1.0 / 3.0) * (double)n * (double)n * (double)n;
    const uint64_t xfer = a_bytes * 2U;

    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_CHOLESKY, fp64, work_ops, xfer)) {
        const sulfur_status gpu = cholesky_execute_resident(
            context, fp64, a->data, l->data, n, a_bytes, work_ops, operation_started);
        if (gpu == SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (gpu != SULFUR_STATUS_UNSUPPORTED) {
            return gpu;
        }
    }

    const double started = sulfur_math_now();
    const sulfur_status st = fp64
        ? cholesky_cpu_f64(a->data, l->data, n)
        : cholesky_cpu_f32(a->data, l->data, n);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_CHOLESKY, fp64,
                              work_ops, xfer, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}
