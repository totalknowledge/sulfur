#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/matrix/lu_ops_fp32.inc"
#include "src/math/matrix/lu_ops_fp64.inc"

#define LU_CPU_BLOCK 64U
#define LU_GPU_BLOCK 32U

typedef struct lu_push {
    uint32_t n;
    uint32_t nrhs;
    uint32_t k0;
    uint32_t bs;
    uint32_t mode;
    uint32_t pad0;
    uint32_t pad1;
    uint32_t pad2;
} lu_push;

static uint64_t lu_elem_size(sulfur_math_type type)
{
    if (type == SULFUR_MATH_F32) {
        return sizeof(float);
    }
    if (type == SULFUR_MATH_F64) {
        return sizeof(double);
    }
    return 0U;
}

static bool lu_matrix_valid(const sulfur_matrix *m, uint64_t *bytes_out)
{
    if (m == NULL || m->data == NULL || m->rows == 0U || m->cols == 0U) {
        return false;
    }
    const uint64_t elem = lu_elem_size(m->type);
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

static void lu_record_class_profile(sulfur_math_context *context, bool fp64,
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
        &context->profiles[SULFUR_MATH_CLASS_LINEAR_SOLVE][fp64 ? 1U : 0U];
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

static sulfur_status lu_factor_cpu_f32(const float *a, float *lu, uint64_t n,
                                       uint32_t *pivots, int32_t *sign)
{
    float max_abs = 0.0f;
    const uint64_t total = n * n;
    for (uint64_t i = 0U; i < total; ++i) {
        const float v = fabsf(a[i]);
        if (!isfinite(v)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (v > max_abs) {
            max_abs = v;
        }
    }
    if (max_abs == 0.0f) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (lu != a) {
        memcpy(lu, a, (size_t)(total * sizeof(float)));
    }
    const float piv_tol = 1.0e-6f * max_abs;
    uint32_t swap_count = 0U;

    for (uint64_t k0 = 0U; k0 < n; k0 += LU_CPU_BLOCK) {
        const uint64_t bs = (n - k0) < LU_CPU_BLOCK ? (n - k0) : LU_CPU_BLOCK;
        const uint64_t k_end = k0 + bs;

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t k = k0 + j;
            uint64_t piv_row = k;
            float best = fabsf(lu[k * n + k]);
            for (uint64_t r = k + 1U; r < n; ++r) {
                const float v = fabsf(lu[r * n + k]);
                if (v > best) {
                    best = v;
                    piv_row = r;
                }
            }
            if (!isfinite(best) || !(best > piv_tol)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            pivots[k] = (uint32_t)piv_row;
            if (piv_row != k) {
                ++swap_count;
                float *rk = &lu[k * n];
                float *rp = &lu[piv_row * n];
                for (uint64_t c = k0; c < k_end; ++c) {
                    const float tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
            }
            const float inv_diag = 1.0f / lu[k * n + k];
            const float *uk_row = &lu[k * n];
            for (uint64_t r = k + 1U; r < n; ++r) {
                float *r_row = &lu[r * n];
                const float lik = r_row[k] * inv_diag;
                r_row[k] = lik;
                for (uint64_t c = k + 1U; c < k_end; ++c) {
                    r_row[c] -= lik * uk_row[c];
                }
            }
        }

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t k = k0 + j;
            const uint64_t p = pivots[k];
            if (p != k) {
                float *rk = &lu[k * n];
                float *rp = &lu[p * n];
                for (uint64_t c = 0U; c < k0; ++c) {
                    const float tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
                for (uint64_t c = k_end; c < n; ++c) {
                    const float tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
            }
        }

        if (k_end < n) {
            for (uint64_t i = 0U; i < bs; ++i) {
                const float *ui_row = &lu[(k0 + i) * n];
                for (uint64_t r = i + 1U; r < bs; ++r) {
                    float *ur_row = &lu[(k0 + r) * n];
                    const float lri = ur_row[k0 + i];
                    for (uint64_t c = k_end; c < n; ++c) {
                        ur_row[c] -= lri * ui_row[c];
                    }
                }
            }
            for (uint64_t r = k_end; r < n; ++r) {
                float *r_row = &lu[r * n];
                for (uint64_t p = 0U; p < bs; ++p) {
                    const float lrp = r_row[k0 + p];
                    const float *up_row = &lu[(k0 + p) * n];
                    for (uint64_t c = k_end; c < n; ++c) {
                        r_row[c] -= lrp * up_row[c];
                    }
                }
            }
        }
    }

    if (sign != NULL) {
        *sign = (swap_count & 1U) != 0U ? -1 : 1;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status lu_factor_cpu_f64(const double *a, double *lu, uint64_t n,
                                       uint32_t *pivots, int32_t *sign)
{
    double max_abs = 0.0;
    const uint64_t total = n * n;
    for (uint64_t i = 0U; i < total; ++i) {
        const double v = fabs(a[i]);
        if (!isfinite(v)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (v > max_abs) {
            max_abs = v;
        }
    }
    if (max_abs == 0.0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (lu != a) {
        memcpy(lu, a, (size_t)(total * sizeof(double)));
    }
    const double piv_tol = 1.0e-13 * max_abs;
    uint32_t swap_count = 0U;

    for (uint64_t k0 = 0U; k0 < n; k0 += LU_CPU_BLOCK) {
        const uint64_t bs = (n - k0) < LU_CPU_BLOCK ? (n - k0) : LU_CPU_BLOCK;
        const uint64_t k_end = k0 + bs;

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t k = k0 + j;
            uint64_t piv_row = k;
            double best = fabs(lu[k * n + k]);
            for (uint64_t r = k + 1U; r < n; ++r) {
                const double v = fabs(lu[r * n + k]);
                if (v > best) {
                    best = v;
                    piv_row = r;
                }
            }
            if (!isfinite(best) || !(best > piv_tol)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            pivots[k] = (uint32_t)piv_row;
            if (piv_row != k) {
                ++swap_count;
                double *rk = &lu[k * n];
                double *rp = &lu[piv_row * n];
                for (uint64_t c = k0; c < k_end; ++c) {
                    const double tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
            }
            const double inv_diag = 1.0 / lu[k * n + k];
            const double *uk_row = &lu[k * n];
            for (uint64_t r = k + 1U; r < n; ++r) {
                double *r_row = &lu[r * n];
                const double lik = r_row[k] * inv_diag;
                r_row[k] = lik;
                for (uint64_t c = k + 1U; c < k_end; ++c) {
                    r_row[c] -= lik * uk_row[c];
                }
            }
        }

        for (uint64_t j = 0U; j < bs; ++j) {
            const uint64_t k = k0 + j;
            const uint64_t p = pivots[k];
            if (p != k) {
                double *rk = &lu[k * n];
                double *rp = &lu[p * n];
                for (uint64_t c = 0U; c < k0; ++c) {
                    const double tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
                for (uint64_t c = k_end; c < n; ++c) {
                    const double tmp = rk[c];
                    rk[c] = rp[c];
                    rp[c] = tmp;
                }
            }
        }

        if (k_end < n) {
            for (uint64_t i = 0U; i < bs; ++i) {
                const double *ui_row = &lu[(k0 + i) * n];
                for (uint64_t r = i + 1U; r < bs; ++r) {
                    double *ur_row = &lu[(k0 + r) * n];
                    const double lri = ur_row[k0 + i];
                    for (uint64_t c = k_end; c < n; ++c) {
                        ur_row[c] -= lri * ui_row[c];
                    }
                }
            }
            for (uint64_t r = k_end; r < n; ++r) {
                double *r_row = &lu[r * n];
                for (uint64_t p = 0U; p < bs; ++p) {
                    const double lrp = r_row[k0 + p];
                    const double *up_row = &lu[(k0 + p) * n];
                    for (uint64_t c = k_end; c < n; ++c) {
                        r_row[c] -= lrp * up_row[c];
                    }
                }
            }
        }
    }

    if (sign != NULL) {
        *sign = (swap_count & 1U) != 0U ? -1 : 1;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status lu_solve_cpu_f32(const float *lu, const uint32_t *pivots,
                                      const float *b, float *x, uint64_t n, uint64_t nrhs)
{
    for (uint64_t k = 0U; k < n; ++k) {
        const float d = lu[k * n + k];
        if (d == 0.0f || !isfinite(d)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (x != b) {
        memcpy(x, b, (size_t)(n * nrhs * sizeof(float)));
    }
    for (uint64_t k = 0U; k < n; ++k) {
        const uint64_t p = pivots[k];
        if (p != k) {
            float *rk = &x[k * nrhs];
            float *rp = &x[p * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                const float tmp = rk[c];
                rk[c] = rp[c];
                rp[c] = tmp;
            }
        }
    }
    for (uint64_t i = 0U; i < n; ++i) {
        const float *xi = &x[i * nrhs];
        for (uint64_t r = i + 1U; r < n; ++r) {
            const float lri = lu[r * n + i];
            float *xr = &x[r * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                xr[c] -= lri * xi[c];
            }
        }
    }
    for (uint64_t step = 0U; step < n; ++step) {
        const uint64_t i = n - 1U - step;
        const float inv_d = 1.0f / lu[i * n + i];
        float *xi = &x[i * nrhs];
        for (uint64_t c = 0U; c < nrhs; ++c) {
            xi[c] *= inv_d;
        }
        for (uint64_t r = 0U; r < i; ++r) {
            const float uri = lu[r * n + i];
            float *xr = &x[r * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                xr[c] -= uri * xi[c];
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status lu_solve_cpu_f64(const double *lu, const uint32_t *pivots,
                                      const double *b, double *x, uint64_t n, uint64_t nrhs)
{
    for (uint64_t k = 0U; k < n; ++k) {
        const double d = lu[k * n + k];
        if (d == 0.0 || !isfinite(d)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (x != b) {
        memcpy(x, b, (size_t)(n * nrhs * sizeof(double)));
    }
    for (uint64_t k = 0U; k < n; ++k) {
        const uint64_t p = pivots[k];
        if (p != k) {
            double *rk = &x[k * nrhs];
            double *rp = &x[p * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                const double tmp = rk[c];
                rk[c] = rp[c];
                rp[c] = tmp;
            }
        }
    }
    for (uint64_t i = 0U; i < n; ++i) {
        const double *xi = &x[i * nrhs];
        for (uint64_t r = i + 1U; r < n; ++r) {
            const double lri = lu[r * n + i];
            double *xr = &x[r * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                xr[c] -= lri * xi[c];
            }
        }
    }
    for (uint64_t step = 0U; step < n; ++step) {
        const uint64_t i = n - 1U - step;
        const double inv_d = 1.0 / lu[i * n + i];
        double *xi = &x[i * nrhs];
        for (uint64_t c = 0U; c < nrhs; ++c) {
            xi[c] *= inv_d;
        }
        for (uint64_t r = 0U; r < i; ++r) {
            const double uri = lu[r * n + i];
            double *xr = &x[r * nrhs];
            for (uint64_t c = 0U; c < nrhs; ++c) {
                xr[c] -= uri * xi[c];
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

typedef enum lu_gpu_op {
    LU_GPU_FACTOR = 0,
    LU_GPU_SOLVE_ONLY,
    LU_GPU_FACTOR_AND_SOLVE,
} lu_gpu_op;

static sulfur_status lu_execute_resident(sulfur_math_context *context, bool fp64, lu_gpu_op op,
                                         const void *a_in, void *lu_out,
                                         const uint32_t *piv_in, uint32_t *piv_out, int32_t *sign,
                                         const void *b_in, void *x_out,
                                         uint64_t n, uint64_t nrhs, double work_ops,
                                         double operation_started)
{
    if (context == NULL || context->scheduler_unavailable || n > UINT32_MAX || nrhs > UINT32_MAX) {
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
    const sulfur_compute_binding_desc descs[4] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
        {.binding = 3U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ_WRITE},
    };
    const uint32_t smem = (uint32_t)((32U * 33U + 32U * 17U) * elem + 256U * sizeof(uint32_t));
    const sulfur_compute_program_desc prog_desc = {
        .spirv = fp64 ? (const void *)sulfur_math_lu_ops_fp64_spirv
                      : (const void *)sulfur_math_lu_ops_fp32_spirv,
        .spirv_size = fp64 ? sizeof(sulfur_math_lu_ops_fp64_spirv)
                           : sizeof(sulfur_math_lu_ops_fp32_spirv),
        .entry_point = "main",
        .bindings = descs,
        .binding_count = 4U,
        .push_constant_size = sizeof(lu_push),
        .local_size = {16U, 16U, 1U},
        .shared_memory_bytes = smem,
        .required_features = {.float_64 = fp64},
    };
    const sulfur_math_program_id prog_id = fp64 ? SULFUR_MATH_PROG_LU_F64 : SULFUR_MATH_PROG_LU_F32;
    sulfur_compute_program *program = NULL;
    sulfur_status status = sulfur_math_get_program(context, prog_id, &prog_desc, &program);
    if (status != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const uint64_t a_bytes = n * n * elem;
    const uint64_t x_bytes = op == LU_GPU_FACTOR ? elem : n * nrhs * elem;
    const uint64_t piv_bytes = n * sizeof(uint32_t);
    const uint64_t status_bytes = 4U * sizeof(uint32_t);
    uint64_t largest = a_bytes > x_bytes ? a_bytes : x_bytes;
    if (piv_bytes > largest) {
        largest = piv_bytes;
    }
    const uint64_t total_buf = a_bytes + x_bytes + piv_bytes + status_bytes;
    const uint64_t profile_key = ((uint64_t)fp64 << 48U) ^ (0x510ULL << 32U) ^ ((uint64_t)op << 24U) ^ n;

    size_t dev_idx = SIZE_MAX;
    double dev_share = 0.0;
    size_t dev_count = 0U;
    status = sulfur_scheduler_select_devices(
        context->scheduler, program, profile_key, n * n,
        largest, total_buf, 0U, 1U, false, 1U, &dev_idx, &dev_share, &dev_count);
    if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const sulfur_device_info *dinfo = &context->scheduler->devices[dev_idx].info;
    const uint64_t max_wg_x = (n - 1U) / 16U + 1U;
    const uint64_t max_wg_y = (n - 1U) / 32U + 1U;
    const uint64_t rhs_wg_x = op == LU_GPU_FACTOR ? 1U : ((nrhs - 1U) / 16U + 1U);
    if (max_wg_x > dinfo->limits.max_workgroup_count[0] ||
        rhs_wg_x > dinfo->limits.max_workgroup_count[0] ||
        max_wg_y > dinfo->limits.max_workgroup_count[1]) {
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
    sulfur_buffer *buf_x = NULL;
    sulfur_buffer *buf_piv = NULL;
    sulfur_buffer *buf_status = NULL;
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, a_bytes,
                                               &buf_a, &allocs, &reuses);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, x_bytes,
                                                   &buf_x, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, piv_bytes,
                                                   &buf_piv, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 3U, status_bytes,
                                                   &buf_status, &allocs, &reuses);
    }
    if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
        sulfur_math_evict_idle(context, dev_idx);
        sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, a_bytes,
                                                   &buf_a, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, x_bytes,
                                                       &buf_x, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, piv_bytes,
                                                       &buf_piv, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 3U, status_bytes,
                                                       &buf_status, &allocs, &reuses);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status == SULFUR_STATUS_ALLOCATION_FAILED ? SULFUR_STATUS_UNSUPPORTED : status;
    }

    const uint32_t num_blocks = (uint32_t)((n - 1U) / LU_GPU_BLOCK + 1U);
    const uint32_t max_stages = 4U + num_blocks * 8U;
    sulfur_compute_stage *stages = calloc(max_stages, sizeof(*stages));
    lu_push *pushes = calloc(max_stages, sizeof(*pushes));
    if (stages == NULL || pushes == NULL) {
        free(stages);
        free(pushes);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }

    const sulfur_compute_buffer_binding bindings[4] = {
        {.binding = 0U, .buffer = buf_a, .size = a_bytes},
        {.binding = 1U, .buffer = buf_x, .size = x_bytes},
        {.binding = 2U, .buffer = buf_piv, .size = piv_bytes},
        {.binding = 3U, .buffer = buf_status, .size = status_bytes},
    };
    const uint32_t n32 = (uint32_t)n;
    const uint32_t nrhs32 = op == LU_GPU_FACTOR ? 1U : (uint32_t)nrhs;
    uint32_t sc = 0U;

    if (op == LU_GPU_FACTOR || op == LU_GPU_FACTOR_AND_SOLVE) {
        pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = 0U, .bs = 0U, .mode = 9U};
        stages[sc] = (sulfur_compute_stage){
            .pipeline = pipe,
            .dispatch = {
                .bindings = bindings,
                .binding_count = 4U,
                .push_constants = &pushes[sc],
                .push_constant_size = sizeof(lu_push),
                .workgroups = {n32 < 256U ? n32 : 256U, 1U, 1U},
            },
            .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
        };
        ++sc;

        for (uint32_t k0 = 0U; k0 < n32; k0 += LU_GPU_BLOCK) {
            const uint32_t bs = (n32 - k0) < LU_GPU_BLOCK ? (n32 - k0) : LU_GPU_BLOCK;
            const uint32_t rem = n32 - (k0 + bs);

            pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = k0, .bs = bs, .mode = 0U};
            stages[sc] = (sulfur_compute_stage){
                .pipeline = pipe,
                .dispatch = {
                    .bindings = bindings,
                    .binding_count = 4U,
                    .push_constants = &pushes[sc],
                    .push_constant_size = sizeof(lu_push),
                    .workgroups = {1U, 1U, 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
            };
            ++sc;

            if (n32 > bs) {
                pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = k0, .bs = bs, .mode = 1U};
                stages[sc] = (sulfur_compute_stage){
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = bindings,
                        .binding_count = 4U,
                        .push_constants = &pushes[sc],
                        .push_constant_size = sizeof(lu_push),
                        .workgroups = {(n32 - 1U) / 256U + 1U, 1U, 1U},
                    },
                    .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
                };
                ++sc;
            }

            if (rem > 0U) {
                pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = k0, .bs = bs, .mode = 2U};
                stages[sc] = (sulfur_compute_stage){
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = bindings,
                        .binding_count = 4U,
                        .push_constants = &pushes[sc],
                        .push_constant_size = sizeof(lu_push),
                        .workgroups = {(rem - 1U) / 16U + 1U, 1U, 1U},
                    },
                    .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
                };
                ++sc;

                pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = k0, .bs = bs, .mode = 3U};
                stages[sc] = (sulfur_compute_stage){
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = bindings,
                        .binding_count = 4U,
                        .push_constants = &pushes[sc],
                        .push_constant_size = sizeof(lu_push),
                        .workgroups = {(rem - 1U) / 32U + 1U, (rem - 1U) / 32U + 1U, 1U},
                    },
                    .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
                };
                ++sc;
            }
        }
    }

    if (op == LU_GPU_SOLVE_ONLY || op == LU_GPU_FACTOR_AND_SOLVE) {
        pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = 0U, .bs = 0U, .mode = 4U};
        stages[sc] = (sulfur_compute_stage){
            .pipeline = pipe,
            .dispatch = {
                .bindings = bindings,
                .binding_count = 4U,
                .push_constants = &pushes[sc],
                .push_constant_size = sizeof(lu_push),
                .workgroups = {(nrhs32 - 1U) / 256U + 1U, 1U, 1U},
            },
            .dependencies = sc == 0U ? SULFUR_COMPUTE_DEPENDENCY_NONE
                                     : SULFUR_COMPUTE_DEPENDENCY_ALL,
        };
        ++sc;

        const uint32_t rhs_tiles = (nrhs32 - 1U) / 16U + 1U;
        for (uint32_t k0 = 0U; k0 < n32; k0 += LU_GPU_BLOCK) {
            const uint32_t bs = (n32 - k0) < LU_GPU_BLOCK ? (n32 - k0) : LU_GPU_BLOCK;
            const uint32_t rem = n32 - (k0 + bs);

            pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = k0, .bs = bs, .mode = 5U};
            stages[sc] = (sulfur_compute_stage){
                .pipeline = pipe,
                .dispatch = {
                    .bindings = bindings,
                    .binding_count = 4U,
                    .push_constants = &pushes[sc],
                    .push_constant_size = sizeof(lu_push),
                    .workgroups = {rhs_tiles, 1U, 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
            };
            ++sc;

            if (rem > 0U) {
                pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = k0, .bs = bs, .mode = 6U};
                stages[sc] = (sulfur_compute_stage){
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = bindings,
                        .binding_count = 4U,
                        .push_constants = &pushes[sc],
                        .push_constant_size = sizeof(lu_push),
                        .workgroups = {rhs_tiles, (rem - 1U) / 32U + 1U, 1U},
                    },
                    .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
                };
                ++sc;
            }
        }

        for (uint32_t b_idx = num_blocks; b_idx > 0U; --b_idx) {
            const uint32_t k0 = (b_idx - 1U) * LU_GPU_BLOCK;
            const uint32_t bs = (n32 - k0) < LU_GPU_BLOCK ? (n32 - k0) : LU_GPU_BLOCK;

            pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = k0, .bs = bs, .mode = 7U};
            stages[sc] = (sulfur_compute_stage){
                .pipeline = pipe,
                .dispatch = {
                    .bindings = bindings,
                    .binding_count = 4U,
                    .push_constants = &pushes[sc],
                    .push_constant_size = sizeof(lu_push),
                    .workgroups = {rhs_tiles, 1U, 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
            };
            ++sc;

            if (k0 > 0U) {
                pushes[sc] = (lu_push){.n = n32, .nrhs = nrhs32, .k0 = k0, .bs = bs, .mode = 8U};
                stages[sc] = (sulfur_compute_stage){
                    .pipeline = pipe,
                    .dispatch = {
                        .bindings = bindings,
                        .binding_count = 4U,
                        .push_constants = &pushes[sc],
                        .push_constant_size = sizeof(lu_push),
                        .workgroups = {rhs_tiles, (k0 - 1U) / 32U + 1U, 1U},
                    },
                    .dependencies = SULFUR_COMPUTE_DEPENDENCY_ALL,
                };
                ++sc;
            }
        }
    }

    const double setup_seconds = sulfur_math_now() - setup_started;
    const double recurring_started = sulfur_math_now();

    double upload_seconds = 0.0;
    uint64_t upload_bytes = 0U;
    const uint32_t zero_status[4] = {0U, 0U, 0U, 0U};

    status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 0U, a_in, 0U, a_bytes,
                                              &upload_seconds, &upload_bytes);
    if (status == SULFUR_STATUS_SUCCESS && op != LU_GPU_FACTOR) {
        status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 1U, b_in, 0U,
                                                  x_bytes, &upload_seconds, &upload_bytes);
    }
    if (status == SULFUR_STATUS_SUCCESS && op == LU_GPU_SOLVE_ONLY) {
        status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 2U, piv_in, 0U,
                                                  piv_bytes, &upload_seconds, &upload_bytes);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 3U, zero_status, 0U,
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

    if (op == LU_GPU_FACTOR) {
        sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 0U, a_bytes);
        sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 2U, piv_bytes);
    } else {
        sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 1U, x_bytes);
    }
    sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 3U, status_bytes);

    double readback_seconds = 0.0;
    uint64_t readback_bytes = 0U;
    uint32_t status_out[4] = {0U, 0U, 0U, 0U};
    status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 3U, status_out, 0U,
                                                status_bytes, &readback_seconds, &readback_bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (status_out[0] != 0U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    if (op == LU_GPU_FACTOR) {
        status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 0U, lu_out, 0U,
                                                    a_bytes, &readback_seconds, &readback_bytes);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 2U, piv_out,
                                                        0U, piv_bytes, &readback_seconds,
                                                        &readback_bytes);
        }
        if (status == SULFUR_STATUS_SUCCESS && sign != NULL) {
            *sign = (status_out[1] & 1U) != 0U ? -1 : 1;
        }
    } else {
        status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 1U, x_out, 0U,
                                                    x_bytes, &readback_seconds, &readback_bytes);
    }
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
    const char *variant_name = op == LU_GPU_FACTOR ? "resident-blocked-lu"
                             : op == LU_GPU_SOLVE_ONLY ? "resident-lu-solve"
                             : "resident-blocked-linear-solve";
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
             "%s", variant_name);

    sulfur_scheduler_resident_observe(context->scheduler, dev_idx, program, profile_key,
                                      n * n, upload_seconds, timing.complete_host_seconds,
                                      timing.device_seconds, readback_seconds,
                                      timing.device_time_available);
    lu_record_class_profile(context, fp64, work_ops, (double)(upload_bytes + readback_bytes),
                            recurring_elapsed, upload_seconds, readback_seconds,
                            timing.complete_host_seconds, timing.device_seconds,
                            timing.device_time_available);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_lu_factor(sulfur_math_context *context, const sulfur_matrix *a,
                                      sulfur_matrix *lu, uint32_t *pivots, int32_t *sign)
{
    uint64_t a_bytes = 0U;
    uint64_t lu_bytes = 0U;
    if (pivots == NULL || !lu_matrix_valid(a, &a_bytes) || !lu_matrix_valid(lu, &lu_bytes) ||
        a->rows != a->cols || lu->rows != a->rows || lu->cols != a->cols || a->type != lu->type) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (a->rows > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t n = a->rows;
    const uint64_t piv_bytes = n * sizeof(uint32_t);
    if ((a->data != lu->data && sulfur_math_ranges_overlap(a->data, a_bytes, lu->data, lu_bytes)) ||
        sulfur_math_ranges_overlap(pivots, piv_bytes, a->data, a_bytes) ||
        sulfur_math_ranges_overlap(pivots, piv_bytes, lu->data, lu_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const double operation_started = sulfur_math_now();
    const bool fp64 = a->type == SULFUR_MATH_F64;
    const double work_ops = (2.0 / 3.0) * (double)n * (double)n * (double)n;
    const uint64_t xfer = a_bytes * 2U + piv_bytes;

    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_LINEAR_SOLVE, fp64, work_ops, xfer)) {
        const sulfur_status gpu = lu_execute_resident(
            context, fp64, LU_GPU_FACTOR, a->data, lu->data, NULL, pivots, sign,
            NULL, NULL, n, 1U, work_ops, operation_started);
        if (gpu == SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (gpu != SULFUR_STATUS_UNSUPPORTED) {
            return gpu;
        }
    }

    const double started = sulfur_math_now();
    const sulfur_status st = fp64
        ? lu_factor_cpu_f64(a->data, lu->data, n, pivots, sign)
        : lu_factor_cpu_f32(a->data, lu->data, n, pivots, sign);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_LINEAR_SOLVE, fp64,
                              work_ops, xfer, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_lu_solve(sulfur_math_context *context, const sulfur_matrix *lu,
                                     const uint32_t *pivots, const sulfur_matrix *b,
                                     sulfur_matrix *x)
{
    uint64_t lu_bytes = 0U;
    uint64_t b_bytes = 0U;
    uint64_t x_bytes = 0U;
    if (pivots == NULL || !lu_matrix_valid(lu, &lu_bytes) || !lu_matrix_valid(b, &b_bytes) ||
        !lu_matrix_valid(x, &x_bytes) || lu->rows != lu->cols || b->rows != lu->rows ||
        x->rows != b->rows || x->cols != b->cols || lu->type != b->type || lu->type != x->type) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (lu->rows > UINT32_MAX || b->cols > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t n = lu->rows;
    const uint64_t nrhs = b->cols;
    const uint64_t piv_bytes = n * sizeof(uint32_t);
    if ((b->data != x->data && sulfur_math_ranges_overlap(b->data, b_bytes, x->data, x_bytes)) ||
        sulfur_math_ranges_overlap(lu->data, lu_bytes, x->data, x_bytes) ||
        sulfur_math_ranges_overlap(pivots, piv_bytes, x->data, x_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint64_t k = 0U; k < n; ++k) {
        if (pivots[k] >= n) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }

    const double operation_started = sulfur_math_now();
    const bool fp64 = lu->type == SULFUR_MATH_F64;
    const double work_ops = 2.0 * (double)n * (double)n * (double)nrhs;
    const uint64_t xfer = lu_bytes + piv_bytes + b_bytes + x_bytes;

    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_LINEAR_SOLVE, fp64, work_ops, xfer)) {
        const sulfur_status gpu = lu_execute_resident(
            context, fp64, LU_GPU_SOLVE_ONLY, lu->data, NULL, pivots, NULL, NULL,
            b->data, x->data, n, nrhs, work_ops, operation_started);
        if (gpu == SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (gpu != SULFUR_STATUS_UNSUPPORTED) {
            return gpu;
        }
    }

    const double started = sulfur_math_now();
    const sulfur_status st = fp64
        ? lu_solve_cpu_f64(lu->data, pivots, b->data, x->data, n, nrhs)
        : lu_solve_cpu_f32(lu->data, pivots, b->data, x->data, n, nrhs);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_LINEAR_SOLVE, fp64,
                              work_ops, xfer, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_solve(sulfur_math_context *context, const sulfur_matrix *a,
                                  const sulfur_matrix *b, sulfur_matrix *x)
{
    uint64_t a_bytes = 0U;
    uint64_t b_bytes = 0U;
    uint64_t x_bytes = 0U;
    if (!lu_matrix_valid(a, &a_bytes) || !lu_matrix_valid(b, &b_bytes) ||
        !lu_matrix_valid(x, &x_bytes) || a->rows != a->cols || b->rows != a->rows ||
        x->rows != b->rows || x->cols != b->cols || a->type != b->type || a->type != x->type) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (a->rows > UINT32_MAX || b->cols > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if ((b->data != x->data && sulfur_math_ranges_overlap(b->data, b_bytes, x->data, x_bytes)) ||
        sulfur_math_ranges_overlap(a->data, a_bytes, x->data, x_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }

    const double operation_started = sulfur_math_now();
    const bool fp64 = a->type == SULFUR_MATH_F64;
    const uint64_t n = a->rows;
    const uint64_t nrhs = b->cols;
    const double work_ops =
        (2.0 / 3.0) * (double)n * (double)n * (double)n + 2.0 * (double)n * (double)n * (double)nrhs;
    const uint64_t xfer = a_bytes + b_bytes + x_bytes;

    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_LINEAR_SOLVE, fp64, work_ops, xfer)) {
        const sulfur_status gpu = lu_execute_resident(
            context, fp64, LU_GPU_FACTOR_AND_SOLVE, a->data, NULL, NULL, NULL, NULL,
            b->data, x->data, n, nrhs, work_ops, operation_started);
        if (gpu == SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (gpu != SULFUR_STATUS_UNSUPPORTED) {
            return gpu;
        }
    }

    const double started = sulfur_math_now();
    void *lu_tmp = malloc((size_t)a_bytes);
    uint32_t *piv_tmp = malloc((size_t)(n * sizeof(uint32_t)));
    if (lu_tmp == NULL || piv_tmp == NULL) {
        free(lu_tmp);
        free(piv_tmp);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status st = fp64
        ? lu_factor_cpu_f64(a->data, lu_tmp, n, piv_tmp, NULL)
        : lu_factor_cpu_f32(a->data, lu_tmp, n, piv_tmp, NULL);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = fp64
            ? lu_solve_cpu_f64(lu_tmp, piv_tmp, b->data, x->data, n, nrhs)
            : lu_solve_cpu_f32(lu_tmp, piv_tmp, b->data, x->data, n, nrhs);
    }
    free(lu_tmp);
    free(piv_tmp);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_LINEAR_SOLVE, fp64,
                              work_ops, xfer, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}
