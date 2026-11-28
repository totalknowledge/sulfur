#ifdef SULFUR_CURVES_ONLY
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/matrix.h>
#include <math.h>
#include <stddef.h>
#include <string.h>
#else
#include "math/math_internal.h"
#include "scheduler/scheduler_internal.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/math/matrix/matrix_batch_mul_fp32.inc"
#include "src/math/matrix/matrix_batch_mul_fp64.inc"
#include "src/math/matrix/matrix_gemm_fp32.inc"
#include "src/math/matrix/matrix_gemm_fp64.inc"

typedef struct gemm_push {
    uint32_t rows;
    uint32_t cols;
    uint32_t inner;
    uint32_t pad;
} gemm_push;

typedef struct gemm_state {
    uint32_t cols;
    uint32_t inner;
    uint32_t accumulate;
} gemm_state;

typedef struct batch_mul_push {
    uint32_t count;
    uint32_t dim;
} batch_mul_push;
#endif

#ifdef SULFUR_CURVES_ONLY
static sulfur_status invert_small_f64(const double *src, double *dst, size_t n)
{
    double aug[16 * 2];
    for (size_t r = 0U; r < n; ++r) {
        for (size_t c = 0U; c < n; ++c) {
            aug[r * (2U * n) + c] = src[r * n + c];
            aug[r * (2U * n) + n + c] = r == c ? 1.0 : 0.0;
        }
    }
    for (size_t col = 0U; col < n; ++col) {
        size_t pivot_row = col;
        double max_val = fabs(aug[col * (2U * n) + col]);
        for (size_t r = col + 1U; r < n; ++r) {
            const double candidate = fabs(aug[r * (2U * n) + col]);
            if (candidate > max_val) {
                max_val = candidate;
                pivot_row = r;
            }
        }
        if (!(max_val > 1.0e-12) || !isfinite(max_val)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (pivot_row != col) {
            for (size_t c = 0U; c < 2U * n; ++c) {
                const double tmp = aug[col * (2U * n) + c];
                aug[col * (2U * n) + c] = aug[pivot_row * (2U * n) + c];
                aug[pivot_row * (2U * n) + c] = tmp;
            }
        }
        const double inv_pivot = 1.0 / aug[col * (2U * n) + col];
        for (size_t c = 0U; c < 2U * n; ++c) {
            aug[col * (2U * n) + c] *= inv_pivot;
        }
        for (size_t r = 0U; r < n; ++r) {
            if (r == col) {
                continue;
            }
            const double factor = aug[r * (2U * n) + col];
            if (factor == 0.0) {
                continue;
            }
            for (size_t c = 0U; c < 2U * n; ++c) {
                aug[r * (2U * n) + c] -= factor * aug[col * (2U * n) + c];
            }
        }
    }
    for (size_t r = 0U; r < n; ++r) {
        for (size_t c = 0U; c < n; ++c) {
            dst[r * n + c] = aug[r * (2U * n) + n + c];
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static double det_small_f64(const double *src, size_t n)
{
    double lu[16];
    memcpy(lu, src, n * n * sizeof(double));
    double det = 1.0;
    for (size_t col = 0U; col < n; ++col) {
        size_t pivot_row = col;
        double max_val = fabs(lu[col * n + col]);
        for (size_t r = col + 1U; r < n; ++r) {
            const double candidate = fabs(lu[r * n + col]);
            if (candidate > max_val) {
                max_val = candidate;
                pivot_row = r;
            }
        }
        if (max_val == 0.0) {
            return 0.0;
        }
        if (pivot_row != col) {
            for (size_t c = col; c < n; ++c) {
                const double tmp = lu[col * n + c];
                lu[col * n + c] = lu[pivot_row * n + c];
                lu[pivot_row * n + c] = tmp;
            }
            det = -det;
        }
        const double pivot = lu[col * n + col];
        det *= pivot;
        for (size_t r = col + 1U; r < n; ++r) {
            const double factor = lu[r * n + col] / pivot;
            for (size_t c = col + 1U; c < n; ++c) {
                lu[r * n + c] -= factor * lu[col * n + c];
            }
        }
    }
    return det;
}

sulfur_mat2f sulfur_mat2f_identity(void)
{
    return (sulfur_mat2f){{1.0f, 0.0f, 0.0f, 1.0f}};
}

sulfur_mat2f sulfur_mat2f_add(sulfur_mat2f a, sulfur_mat2f b)
{
    sulfur_mat2f out;
    for (size_t i = 0U; i < 4U; ++i) {
        out.m[i] = a.m[i] + b.m[i];
    }
    return out;
}

sulfur_mat2f sulfur_mat2f_sub(sulfur_mat2f a, sulfur_mat2f b)
{
    sulfur_mat2f out;
    for (size_t i = 0U; i < 4U; ++i) {
        out.m[i] = a.m[i] - b.m[i];
    }
    return out;
}

sulfur_mat2f sulfur_mat2f_scale(sulfur_mat2f a, float s)
{
    sulfur_mat2f out;
    for (size_t i = 0U; i < 4U; ++i) {
        out.m[i] = a.m[i] * s;
    }
    return out;
}

sulfur_mat2f sulfur_mat2f_component_mul(sulfur_mat2f a, sulfur_mat2f b)
{
    sulfur_mat2f out;
    for (size_t i = 0U; i < 4U; ++i) {
        out.m[i] = a.m[i] * b.m[i];
    }
    return out;
}

sulfur_mat2f sulfur_mat2f_transpose(sulfur_mat2f a)
{
    return (sulfur_mat2f){{a.m[0], a.m[2], a.m[1], a.m[3]}};
}

sulfur_vec2f sulfur_mat2f_mul_vec(sulfur_mat2f a, sulfur_vec2f v)
{
    return (sulfur_vec2f){
        a.m[0] * v.x + a.m[1] * v.y,
        a.m[2] * v.x + a.m[3] * v.y,
    };
}

sulfur_mat2f sulfur_mat2f_mul(sulfur_mat2f a, sulfur_mat2f b)
{
    sulfur_mat2f out = {0};
    for (size_t r = 0U; r < 2U; ++r) {
        for (size_t c = 0U; c < 2U; ++c) {
            out.m[r * 2U + c] = a.m[r * 2U + 0U] * b.m[0U * 2U + c] +
                                a.m[r * 2U + 1U] * b.m[1U * 2U + c];
        }
    }
    return out;
}

float sulfur_mat2f_determinant(sulfur_mat2f a)
{
    return a.m[0] * a.m[3] - a.m[1] * a.m[2];
}

float sulfur_mat2f_trace(sulfur_mat2f a)
{
    return a.m[0] + a.m[3];
}

sulfur_status sulfur_mat2f_inverse(sulfur_mat2f a, sulfur_mat2f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double det = (double)a.m[0] * (double)a.m[3] - (double)a.m[1] * (double)a.m[2];
    if (!(fabs(det) > 1.0e-7) || !isfinite(det)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double inv = 1.0 / det;
    *out = (sulfur_mat2f){{
        (float)((double)a.m[3] * inv),
        (float)(-(double)a.m[1] * inv),
        (float)(-(double)a.m[2] * inv),
        (float)((double)a.m[0] * inv),
    }};
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_mat2f_approx_equal(sulfur_mat2f a, sulfur_mat2f b, float abs_tol, float rel_tol)
{
    for (size_t i = 0U; i < 4U; ++i) {
        if (!sulfur_math_approx_equal_f32(a.m[i], b.m[i], abs_tol, rel_tol)) {
            return false;
        }
    }
    return true;
}

sulfur_mat2d sulfur_mat2d_identity(void)
{
    return (sulfur_mat2d){{1.0, 0.0, 0.0, 1.0}};
}

sulfur_mat2d sulfur_mat2d_add(sulfur_mat2d a, sulfur_mat2d b)
{
    sulfur_mat2d out;
    for (size_t i = 0U; i < 4U; ++i) {
        out.m[i] = a.m[i] + b.m[i];
    }
    return out;
}

sulfur_mat2d sulfur_mat2d_sub(sulfur_mat2d a, sulfur_mat2d b)
{
    sulfur_mat2d out;
    for (size_t i = 0U; i < 4U; ++i) {
        out.m[i] = a.m[i] - b.m[i];
    }
    return out;
}

sulfur_mat2d sulfur_mat2d_scale(sulfur_mat2d a, double s)
{
    sulfur_mat2d out;
    for (size_t i = 0U; i < 4U; ++i) {
        out.m[i] = a.m[i] * s;
    }
    return out;
}

sulfur_mat2d sulfur_mat2d_component_mul(sulfur_mat2d a, sulfur_mat2d b)
{
    sulfur_mat2d out;
    for (size_t i = 0U; i < 4U; ++i) {
        out.m[i] = a.m[i] * b.m[i];
    }
    return out;
}

sulfur_mat2d sulfur_mat2d_transpose(sulfur_mat2d a)
{
    return (sulfur_mat2d){{a.m[0], a.m[2], a.m[1], a.m[3]}};
}

sulfur_vec2d sulfur_mat2d_mul_vec(sulfur_mat2d a, sulfur_vec2d v)
{
    return (sulfur_vec2d){
        a.m[0] * v.x + a.m[1] * v.y,
        a.m[2] * v.x + a.m[3] * v.y,
    };
}

sulfur_mat2d sulfur_mat2d_mul(sulfur_mat2d a, sulfur_mat2d b)
{
    sulfur_mat2d out = {0};
    for (size_t r = 0U; r < 2U; ++r) {
        for (size_t c = 0U; c < 2U; ++c) {
            out.m[r * 2U + c] = a.m[r * 2U + 0U] * b.m[0U * 2U + c] +
                                a.m[r * 2U + 1U] * b.m[1U * 2U + c];
        }
    }
    return out;
}

double sulfur_mat2d_determinant(sulfur_mat2d a)
{
    return a.m[0] * a.m[3] - a.m[1] * a.m[2];
}

double sulfur_mat2d_trace(sulfur_mat2d a)
{
    return a.m[0] + a.m[3];
}

sulfur_status sulfur_mat2d_inverse(sulfur_mat2d a, sulfur_mat2d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double det = a.m[0] * a.m[3] - a.m[1] * a.m[2];
    if (!(fabs(det) > 1.0e-12) || !isfinite(det)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double inv = 1.0 / det;
    *out = (sulfur_mat2d){{a.m[3] * inv, -a.m[1] * inv, -a.m[2] * inv, a.m[0] * inv}};
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_mat2d_approx_equal(sulfur_mat2d a, sulfur_mat2d b, double abs_tol, double rel_tol)
{
    for (size_t i = 0U; i < 4U; ++i) {
        if (!sulfur_math_approx_equal_f64(a.m[i], b.m[i], abs_tol, rel_tol)) {
            return false;
        }
    }
    return true;
}

sulfur_mat3f sulfur_mat3f_identity(void)
{
    return (sulfur_mat3f){{
        1.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 1.0f,
    }};
}

sulfur_mat3f sulfur_mat3f_add(sulfur_mat3f a, sulfur_mat3f b)
{
    sulfur_mat3f out;
    for (size_t i = 0U; i < 9U; ++i) {
        out.m[i] = a.m[i] + b.m[i];
    }
    return out;
}

sulfur_mat3f sulfur_mat3f_sub(sulfur_mat3f a, sulfur_mat3f b)
{
    sulfur_mat3f out;
    for (size_t i = 0U; i < 9U; ++i) {
        out.m[i] = a.m[i] - b.m[i];
    }
    return out;
}

sulfur_mat3f sulfur_mat3f_scale(sulfur_mat3f a, float s)
{
    sulfur_mat3f out;
    for (size_t i = 0U; i < 9U; ++i) {
        out.m[i] = a.m[i] * s;
    }
    return out;
}

sulfur_mat3f sulfur_mat3f_component_mul(sulfur_mat3f a, sulfur_mat3f b)
{
    sulfur_mat3f out;
    for (size_t i = 0U; i < 9U; ++i) {
        out.m[i] = a.m[i] * b.m[i];
    }
    return out;
}

sulfur_mat3f sulfur_mat3f_transpose(sulfur_mat3f a)
{
    sulfur_mat3f out;
    for (size_t r = 0U; r < 3U; ++r) {
        for (size_t c = 0U; c < 3U; ++c) {
            out.m[c * 3U + r] = a.m[r * 3U + c];
        }
    }
    return out;
}

sulfur_vec3f sulfur_mat3f_mul_vec(sulfur_mat3f a, sulfur_vec3f v)
{
    return (sulfur_vec3f){
        a.m[0] * v.x + a.m[1] * v.y + a.m[2] * v.z,
        a.m[3] * v.x + a.m[4] * v.y + a.m[5] * v.z,
        a.m[6] * v.x + a.m[7] * v.y + a.m[8] * v.z,
    };
}

sulfur_mat3f sulfur_mat3f_mul(sulfur_mat3f a, sulfur_mat3f b)
{
    sulfur_mat3f out = {0};
    for (size_t r = 0U; r < 3U; ++r) {
        for (size_t c = 0U; c < 3U; ++c) {
            out.m[r * 3U + c] = a.m[r * 3U + 0U] * b.m[0U * 3U + c] +
                                a.m[r * 3U + 1U] * b.m[1U * 3U + c] +
                                a.m[r * 3U + 2U] * b.m[2U * 3U + c];
        }
    }
    return out;
}

float sulfur_mat3f_determinant(sulfur_mat3f a)
{
    double d[9];
    for (size_t i = 0U; i < 9U; ++i) {
        d[i] = a.m[i];
    }
    return (float)det_small_f64(d, 3U);
}

float sulfur_mat3f_trace(sulfur_mat3f a)
{
    return a.m[0] + a.m[4] + a.m[8];
}

sulfur_status sulfur_mat3f_inverse(sulfur_mat3f a, sulfur_mat3f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double src[9];
    double dst[9];
    for (size_t i = 0U; i < 9U; ++i) {
        src[i] = a.m[i];
    }
    const sulfur_status status = invert_small_f64(src, dst, 3U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (size_t i = 0U; i < 9U; ++i) {
        out->m[i] = (float)dst[i];
    }
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_mat3f_approx_equal(sulfur_mat3f a, sulfur_mat3f b, float abs_tol, float rel_tol)
{
    for (size_t i = 0U; i < 9U; ++i) {
        if (!sulfur_math_approx_equal_f32(a.m[i], b.m[i], abs_tol, rel_tol)) {
            return false;
        }
    }
    return true;
}

sulfur_mat3d sulfur_mat3d_identity(void)
{
    return (sulfur_mat3d){{
        1.0, 0.0, 0.0,
        0.0, 1.0, 0.0,
        0.0, 0.0, 1.0,
    }};
}

sulfur_mat3d sulfur_mat3d_add(sulfur_mat3d a, sulfur_mat3d b)
{
    sulfur_mat3d out;
    for (size_t i = 0U; i < 9U; ++i) {
        out.m[i] = a.m[i] + b.m[i];
    }
    return out;
}

sulfur_mat3d sulfur_mat3d_sub(sulfur_mat3d a, sulfur_mat3d b)
{
    sulfur_mat3d out;
    for (size_t i = 0U; i < 9U; ++i) {
        out.m[i] = a.m[i] - b.m[i];
    }
    return out;
}

sulfur_mat3d sulfur_mat3d_scale(sulfur_mat3d a, double s)
{
    sulfur_mat3d out;
    for (size_t i = 0U; i < 9U; ++i) {
        out.m[i] = a.m[i] * s;
    }
    return out;
}

sulfur_mat3d sulfur_mat3d_component_mul(sulfur_mat3d a, sulfur_mat3d b)
{
    sulfur_mat3d out;
    for (size_t i = 0U; i < 9U; ++i) {
        out.m[i] = a.m[i] * b.m[i];
    }
    return out;
}

sulfur_mat3d sulfur_mat3d_transpose(sulfur_mat3d a)
{
    sulfur_mat3d out;
    for (size_t r = 0U; r < 3U; ++r) {
        for (size_t c = 0U; c < 3U; ++c) {
            out.m[c * 3U + r] = a.m[r * 3U + c];
        }
    }
    return out;
}

sulfur_vec3d sulfur_mat3d_mul_vec(sulfur_mat3d a, sulfur_vec3d v)
{
    return (sulfur_vec3d){
        a.m[0] * v.x + a.m[1] * v.y + a.m[2] * v.z,
        a.m[3] * v.x + a.m[4] * v.y + a.m[5] * v.z,
        a.m[6] * v.x + a.m[7] * v.y + a.m[8] * v.z,
    };
}

sulfur_mat3d sulfur_mat3d_mul(sulfur_mat3d a, sulfur_mat3d b)
{
    sulfur_mat3d out = {0};
    for (size_t r = 0U; r < 3U; ++r) {
        for (size_t c = 0U; c < 3U; ++c) {
            out.m[r * 3U + c] = a.m[r * 3U + 0U] * b.m[0U * 3U + c] +
                                a.m[r * 3U + 1U] * b.m[1U * 3U + c] +
                                a.m[r * 3U + 2U] * b.m[2U * 3U + c];
        }
    }
    return out;
}

double sulfur_mat3d_determinant(sulfur_mat3d a)
{
    return det_small_f64(a.m, 3U);
}

double sulfur_mat3d_trace(sulfur_mat3d a)
{
    return a.m[0] + a.m[4] + a.m[8];
}

sulfur_status sulfur_mat3d_inverse(sulfur_mat3d a, sulfur_mat3d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double src[9];
    double dst[9];
    for (size_t i = 0U; i < 9U; ++i) {
        src[i] = a.m[i];
    }
    const sulfur_status status = invert_small_f64(src, dst, 3U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (size_t i = 0U; i < 9U; ++i) {
        out->m[i] = dst[i];
    }
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_mat3d_approx_equal(sulfur_mat3d a, sulfur_mat3d b, double abs_tol, double rel_tol)
{
    for (size_t i = 0U; i < 9U; ++i) {
        if (!sulfur_math_approx_equal_f64(a.m[i], b.m[i], abs_tol, rel_tol)) {
            return false;
        }
    }
    return true;
}

sulfur_mat4f sulfur_mat4f_identity(void)
{
    return (sulfur_mat4f){{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    }};
}

sulfur_mat4f sulfur_mat4f_add(sulfur_mat4f a, sulfur_mat4f b)
{
    sulfur_mat4f out;
    for (size_t i = 0U; i < 16U; ++i) {
        out.m[i] = a.m[i] + b.m[i];
    }
    return out;
}

sulfur_mat4f sulfur_mat4f_sub(sulfur_mat4f a, sulfur_mat4f b)
{
    sulfur_mat4f out;
    for (size_t i = 0U; i < 16U; ++i) {
        out.m[i] = a.m[i] - b.m[i];
    }
    return out;
}

sulfur_mat4f sulfur_mat4f_scale(sulfur_mat4f a, float s)
{
    sulfur_mat4f out;
    for (size_t i = 0U; i < 16U; ++i) {
        out.m[i] = a.m[i] * s;
    }
    return out;
}

sulfur_mat4f sulfur_mat4f_component_mul(sulfur_mat4f a, sulfur_mat4f b)
{
    sulfur_mat4f out;
    for (size_t i = 0U; i < 16U; ++i) {
        out.m[i] = a.m[i] * b.m[i];
    }
    return out;
}

sulfur_mat4f sulfur_mat4f_transpose(sulfur_mat4f a)
{
    sulfur_mat4f out;
    for (size_t r = 0U; r < 4U; ++r) {
        for (size_t c = 0U; c < 4U; ++c) {
            out.m[c * 4U + r] = a.m[r * 4U + c];
        }
    }
    return out;
}

sulfur_vec4f sulfur_mat4f_mul_vec(sulfur_mat4f a, sulfur_vec4f v)
{
    return (sulfur_vec4f){
        a.m[0] * v.x + a.m[1] * v.y + a.m[2] * v.z + a.m[3] * v.w,
        a.m[4] * v.x + a.m[5] * v.y + a.m[6] * v.z + a.m[7] * v.w,
        a.m[8] * v.x + a.m[9] * v.y + a.m[10] * v.z + a.m[11] * v.w,
        a.m[12] * v.x + a.m[13] * v.y + a.m[14] * v.z + a.m[15] * v.w,
    };
}

sulfur_mat4f sulfur_mat4f_mul(sulfur_mat4f a, sulfur_mat4f b)
{
    sulfur_mat4f out = {0};
    for (size_t r = 0U; r < 4U; ++r) {
        for (size_t c = 0U; c < 4U; ++c) {
            out.m[r * 4U + c] = a.m[r * 4U + 0U] * b.m[0U * 4U + c] +
                                a.m[r * 4U + 1U] * b.m[1U * 4U + c] +
                                a.m[r * 4U + 2U] * b.m[2U * 4U + c] +
                                a.m[r * 4U + 3U] * b.m[3U * 4U + c];
        }
    }
    return out;
}

float sulfur_mat4f_determinant(sulfur_mat4f a)
{
    double d[16];
    for (size_t i = 0U; i < 16U; ++i) {
        d[i] = a.m[i];
    }
    return (float)det_small_f64(d, 4U);
}

float sulfur_mat4f_trace(sulfur_mat4f a)
{
    return a.m[0] + a.m[5] + a.m[10] + a.m[15];
}

sulfur_status sulfur_mat4f_inverse(sulfur_mat4f a, sulfur_mat4f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double src[16];
    double dst[16];
    for (size_t i = 0U; i < 16U; ++i) {
        src[i] = a.m[i];
    }
    const sulfur_status status = invert_small_f64(src, dst, 4U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (size_t i = 0U; i < 16U; ++i) {
        out->m[i] = (float)dst[i];
    }
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_mat4f_approx_equal(sulfur_mat4f a, sulfur_mat4f b, float abs_tol, float rel_tol)
{
    for (size_t i = 0U; i < 16U; ++i) {
        if (!sulfur_math_approx_equal_f32(a.m[i], b.m[i], abs_tol, rel_tol)) {
            return false;
        }
    }
    return true;
}

sulfur_mat4d sulfur_mat4d_identity(void)
{
    return (sulfur_mat4d){{
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    }};
}

sulfur_mat4d sulfur_mat4d_add(sulfur_mat4d a, sulfur_mat4d b)
{
    sulfur_mat4d out;
    for (size_t i = 0U; i < 16U; ++i) {
        out.m[i] = a.m[i] + b.m[i];
    }
    return out;
}

sulfur_mat4d sulfur_mat4d_sub(sulfur_mat4d a, sulfur_mat4d b)
{
    sulfur_mat4d out;
    for (size_t i = 0U; i < 16U; ++i) {
        out.m[i] = a.m[i] - b.m[i];
    }
    return out;
}

sulfur_mat4d sulfur_mat4d_scale(sulfur_mat4d a, double s)
{
    sulfur_mat4d out;
    for (size_t i = 0U; i < 16U; ++i) {
        out.m[i] = a.m[i] * s;
    }
    return out;
}

sulfur_mat4d sulfur_mat4d_component_mul(sulfur_mat4d a, sulfur_mat4d b)
{
    sulfur_mat4d out;
    for (size_t i = 0U; i < 16U; ++i) {
        out.m[i] = a.m[i] * b.m[i];
    }
    return out;
}

sulfur_mat4d sulfur_mat4d_transpose(sulfur_mat4d a)
{
    sulfur_mat4d out;
    for (size_t r = 0U; r < 4U; ++r) {
        for (size_t c = 0U; c < 4U; ++c) {
            out.m[c * 4U + r] = a.m[r * 4U + c];
        }
    }
    return out;
}

sulfur_vec4d sulfur_mat4d_mul_vec(sulfur_mat4d a, sulfur_vec4d v)
{
    return (sulfur_vec4d){
        a.m[0] * v.x + a.m[1] * v.y + a.m[2] * v.z + a.m[3] * v.w,
        a.m[4] * v.x + a.m[5] * v.y + a.m[6] * v.z + a.m[7] * v.w,
        a.m[8] * v.x + a.m[9] * v.y + a.m[10] * v.z + a.m[11] * v.w,
        a.m[12] * v.x + a.m[13] * v.y + a.m[14] * v.z + a.m[15] * v.w,
    };
}

sulfur_mat4d sulfur_mat4d_mul(sulfur_mat4d a, sulfur_mat4d b)
{
    sulfur_mat4d out = {0};
    for (size_t r = 0U; r < 4U; ++r) {
        for (size_t c = 0U; c < 4U; ++c) {
            out.m[r * 4U + c] = a.m[r * 4U + 0U] * b.m[0U * 4U + c] +
                                a.m[r * 4U + 1U] * b.m[1U * 4U + c] +
                                a.m[r * 4U + 2U] * b.m[2U * 4U + c] +
                                a.m[r * 4U + 3U] * b.m[3U * 4U + c];
        }
    }
    return out;
}

double sulfur_mat4d_determinant(sulfur_mat4d a)
{
    return det_small_f64(a.m, 4U);
}

double sulfur_mat4d_trace(sulfur_mat4d a)
{
    return a.m[0] + a.m[5] + a.m[10] + a.m[15];
}

sulfur_status sulfur_mat4d_inverse(sulfur_mat4d a, sulfur_mat4d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return invert_small_f64(a.m, out->m, 4U);
}

bool sulfur_mat4d_approx_equal(sulfur_mat4d a, sulfur_mat4d b, double abs_tol, double rel_tol)
{
    for (size_t i = 0U; i < 16U; ++i) {
        if (!sulfur_math_approx_equal_f64(a.m[i], b.m[i], abs_tol, rel_tol)) {
            return false;
        }
    }
    return true;
}
#endif

#ifndef SULFUR_CURVES_ONLY
static uint64_t matrix_elem_size(sulfur_math_type type)
{
    if (type == SULFUR_MATH_F32) {
        return sizeof(float);
    }
    if (type == SULFUR_MATH_F64) {
        return sizeof(double);
    }
    return 0U;
}

static bool matrix_valid(const sulfur_matrix *m, uint64_t *elements_out, uint64_t *bytes_out)
{
    if (m == NULL || m->data == NULL || m->rows == 0U || m->cols == 0U) {
        return false;
    }
    const uint64_t elem = matrix_elem_size(m->type);
    if (elem == 0U) {
        return false;
    }
    uint64_t count = 0U;
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(m->rows, m->cols, &count) ||
        !sulfur_math_mul_u64(count, elem, &bytes) || bytes > SIZE_MAX) {
        return false;
    }
    if (elements_out != NULL) {
        *elements_out = count;
    }
    if (bytes_out != NULL) {
        *bytes_out = bytes;
    }
    return true;
}

sulfur_status sulfur_matrix_create(uint64_t rows, uint64_t cols, sulfur_math_type type,
                                   sulfur_matrix *matrix)
{
    if (matrix == NULL || rows == 0U || cols == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t elem = matrix_elem_size(type);
    if (elem == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint64_t count = 0U;
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(rows, cols, &count) ||
        !sulfur_math_mul_u64(count, elem, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *storage = calloc(1U, (size_t)bytes);
    if (storage == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *matrix = (sulfur_matrix){
        .rows = rows,
        .cols = cols,
        .type = type,
        .data = storage,
        .owned = true,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_view(uint64_t rows, uint64_t cols, sulfur_math_type type,
                                 void *data, sulfur_matrix *matrix)
{
    if (matrix == NULL || data == NULL || rows == 0U || cols == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t elem = matrix_elem_size(type);
    if (elem == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint64_t count = 0U;
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(rows, cols, &count) ||
        !sulfur_math_mul_u64(count, elem, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *matrix = (sulfur_matrix){
        .rows = rows,
        .cols = cols,
        .type = type,
        .data = data,
        .owned = false,
    };
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_matrix_destroy(sulfur_matrix *matrix)
{
    if (matrix == NULL) {
        return;
    }
    if (matrix->owned) {
        free(matrix->data);
    }
    *matrix = (sulfur_matrix){0};
}

sulfur_status sulfur_matrix_set_identity(sulfur_matrix *matrix)
{
    uint64_t bytes = 0U;
    if (!matrix_valid(matrix, NULL, &bytes) || matrix->rows != matrix->cols) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    memset(matrix->data, 0, (size_t)bytes);
    if (matrix->type == SULFUR_MATH_F64) {
        double *d = matrix->data;
        for (uint64_t i = 0U; i < matrix->rows; ++i) {
            d[i * matrix->cols + i] = 1.0;
        }
    } else {
        float *f = matrix->data;
        for (uint64_t i = 0U; i < matrix->rows; ++i) {
            f[i * matrix->cols + i] = 1.0f;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_add(sulfur_math_context *context, const sulfur_matrix *a,
                                const sulfur_matrix *b, sulfur_matrix *out)
{
    uint64_t count = 0U;
    if (!matrix_valid(a, &count, NULL) || !matrix_valid(b, NULL, NULL) ||
        !matrix_valid(out, NULL, NULL) || a->type != b->type || a->type != out->type ||
        a->rows != b->rows || a->cols != b->cols ||
        a->rows != out->rows || a->cols != out->cols) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return a->type == SULFUR_MATH_F64
        ? sulfur_array_add_f64(context, a->data, b->data, out->data, count)
        : sulfur_array_add_f32(context, a->data, b->data, out->data, count);
}

sulfur_status sulfur_matrix_sub(sulfur_math_context *context, const sulfur_matrix *a,
                                const sulfur_matrix *b, sulfur_matrix *out)
{
    uint64_t count = 0U;
    if (!matrix_valid(a, &count, NULL) || !matrix_valid(b, NULL, NULL) ||
        !matrix_valid(out, NULL, NULL) || a->type != b->type || a->type != out->type ||
        a->rows != b->rows || a->cols != b->cols ||
        a->rows != out->rows || a->cols != out->cols) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return a->type == SULFUR_MATH_F64
        ? sulfur_array_sub_f64(context, a->data, b->data, out->data, count)
        : sulfur_array_sub_f32(context, a->data, b->data, out->data, count);
}

sulfur_status sulfur_matrix_scale(sulfur_math_context *context, const sulfur_matrix *a,
                                  double scalar, sulfur_matrix *out)
{
    uint64_t count = 0U;
    if (!matrix_valid(a, &count, NULL) || !matrix_valid(out, NULL, NULL) ||
        a->type != out->type || a->rows != out->rows || a->cols != out->cols) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return a->type == SULFUR_MATH_F64
        ? sulfur_array_scale_f64(context, a->data, scalar, out->data, count)
        : sulfur_array_scale_f32(context, a->data, (float)scalar, out->data, count);
}

sulfur_status sulfur_matrix_component_mul(sulfur_math_context *context, const sulfur_matrix *a,
                                          const sulfur_matrix *b, sulfur_matrix *out)
{
    uint64_t count = 0U;
    if (!matrix_valid(a, &count, NULL) || !matrix_valid(b, NULL, NULL) ||
        !matrix_valid(out, NULL, NULL) || a->type != b->type || a->type != out->type ||
        a->rows != b->rows || a->cols != b->cols ||
        a->rows != out->rows || a->cols != out->cols) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return a->type == SULFUR_MATH_F64
        ? sulfur_array_mul_f64(context, a->data, b->data, out->data, count)
        : sulfur_array_mul_f32(context, a->data, b->data, out->data, count);
}

sulfur_status sulfur_matrix_transpose(const sulfur_matrix *a, sulfur_matrix *out)
{
    uint64_t a_bytes = 0U;
    uint64_t out_bytes = 0U;
    if (!matrix_valid(a, NULL, &a_bytes) || !matrix_valid(out, NULL, &out_bytes) ||
        a->type != out->type || a->rows != out->cols || a->cols != out->rows) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (a->data == out->data) {
        if (a->rows != a->cols) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (a->type == SULFUR_MATH_F64) {
            double *d = out->data;
            for (uint64_t r = 0U; r < a->rows; ++r) {
                for (uint64_t c = r + 1U; c < a->cols; ++c) {
                    const double tmp = d[r * a->cols + c];
                    d[r * a->cols + c] = d[c * a->cols + r];
                    d[c * a->cols + r] = tmp;
                }
            }
        } else {
            float *f = out->data;
            for (uint64_t r = 0U; r < a->rows; ++r) {
                for (uint64_t c = r + 1U; c < a->cols; ++c) {
                    const float tmp = f[r * a->cols + c];
                    f[r * a->cols + c] = f[c * a->cols + r];
                    f[c * a->cols + r] = tmp;
                }
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (sulfur_math_ranges_overlap(a->data, a_bytes, out->data, out_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (a->type == SULFUR_MATH_F64) {
        const double *src = a->data;
        double *dst = out->data;
        for (uint64_t r = 0U; r < a->rows; ++r) {
            for (uint64_t c = 0U; c < a->cols; ++c) {
                dst[c * out->cols + r] = src[r * a->cols + c];
            }
        }
    } else {
        const float *src = a->data;
        float *dst = out->data;
        for (uint64_t r = 0U; r < a->rows; ++r) {
            for (uint64_t c = 0U; c < a->cols; ++c) {
                dst[c * out->cols + r] = src[r * a->cols + c];
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_mul_vec(const sulfur_matrix *a, const void *vec, void *out)
{
    if (!matrix_valid(a, NULL, NULL) || vec == NULL || out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t elem = matrix_elem_size(a->type);
    if (sulfur_math_ranges_overlap(vec, a->cols * elem, out, a->rows * elem)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (a->type == SULFUR_MATH_F64) {
        const double *m = a->data;
        const double *x = vec;
        double *y = out;
        for (uint64_t r = 0U; r < a->rows; ++r) {
            double sum = 0.0;
            for (uint64_t c = 0U; c < a->cols; ++c) {
                sum += m[r * a->cols + c] * x[c];
            }
            y[r] = sum;
        }
    } else {
        const float *m = a->data;
        const float *x = vec;
        float *y = out;
        for (uint64_t r = 0U; r < a->rows; ++r) {
            float sum = 0.0f;
            for (uint64_t c = 0U; c < a->cols; ++c) {
                sum += m[r * a->cols + c] * x[c];
            }
            y[r] = sum;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void gemm_record_class_profile(sulfur_math_context *context, bool fp64,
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
        &context->profiles[SULFUR_MATH_CLASS_MATRIX_GEMM][fp64 ? 1U : 0U];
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

static uint64_t gemm_align_down_16(uint64_t v)
{
    if (v <= 16U) {
        return v > 0U ? v : 16U;
    }
    return (v / 16U) * 16U;
}

static void gemm_choose_tile_dims(const sulfur_scheduler_device *dev,
                                  uint64_t rows, uint64_t cols, uint64_t inner,
                                  uint64_t elem, uint64_t forced_tile_dim,
                                  uint64_t *mt_out, uint64_t *nt_out, uint64_t *kt_out)
{
    const sulfur_device_info *info = &dev->info;
    uint64_t max_wg_n = (uint64_t)info->limits.max_workgroup_count[0] * 16U;
    uint64_t max_wg_m = (uint64_t)info->limits.max_workgroup_count[1] * 16U;
    if (max_wg_n == 0U) {
        max_wg_n = UINT32_MAX;
    }
    if (max_wg_m == 0U) {
        max_wg_m = UINT32_MAX;
    }
    const uint64_t max_range_elems = info->limits.max_storage_buffer_range / elem;
    const uint64_t avail = sulfur_scheduler_device_available_bytes(dev, true);
    /* Allow up to half of live available bytes for the 3 active tile buffers (+ staging). */
    const uint64_t budget_bytes = dev->memory_budget_override != 0U
        ? (dev->memory_budget_override / 2U)
        : (avail / 2U);
    const uint64_t per_buf_budget = budget_bytes >= 3U * elem ? (budget_bytes / (3U * elem)) : 256U;
    const uint64_t max_buf_elems = per_buf_budget < max_range_elems
        ? per_buf_budget : max_range_elems;

    uint64_t target = (uint64_t)floor(sqrt((double)max_buf_elems));
    if (forced_tile_dim > 0U) {
        target = forced_tile_dim;
    } else if (target > 2048U) {
        target = 2048U;
    }
    if (target < 16U) {
        target = 16U;
    }
    uint64_t mt = rows < target ? rows : gemm_align_down_16(target);
    uint64_t nt = cols < target ? cols : gemm_align_down_16(target);
    uint64_t kt = inner < target ? inner : gemm_align_down_16(target);
    if (forced_tile_dim == 0U && mt == rows && nt == cols && kt == inner) {
        /* When explicitly comparing tiled against direct, partition the largest dim in half. */
        if (rows >= cols && rows >= inner && rows > 32U) {
            mt = gemm_align_down_16((rows + 1U) / 2U);
        } else if (cols >= inner && cols > 32U) {
            nt = gemm_align_down_16((cols + 1U) / 2U);
        } else if (inner > 32U) {
            kt = gemm_align_down_16((inner + 1U) / 2U);
        }
    }
    if (mt > max_wg_m) {
        mt = gemm_align_down_16(max_wg_m);
    }
    if (nt > max_wg_n) {
        nt = gemm_align_down_16(max_wg_n);
    }
    while ((mt * kt > max_range_elems || kt * nt > max_range_elems || mt * nt > max_range_elems) &&
           (mt > 16U || nt > 16U || kt > 16U)) {
        if (mt >= nt && mt >= kt && mt > 16U) {
            mt = gemm_align_down_16(mt / 2U);
        } else if (nt >= kt && nt > 16U) {
            nt = gemm_align_down_16(nt / 2U);
        } else if (kt > 16U) {
            kt = gemm_align_down_16(kt / 2U);
        }
    }
    *mt_out = mt > 0U ? mt : 1U;
    *nt_out = nt > 0U ? nt : 1U;
    *kt_out = kt > 0U ? kt : 1U;
}

typedef struct gemm_tile_worker {
    sulfur_scheduler *scheduler;
    size_t dev_idx;
    sulfur_compute_pipeline *pipe;
    sulfur_buffer *buf_a;
    sulfur_buffer *buf_b;
    sulfur_buffer *buf_c;
    const sulfur_matrix *a;
    const sulfur_matrix *b;
    sulfur_matrix *out;
    uint64_t elem;
    uint64_t mt;
    uint64_t nt;
    uint64_t kt;
    uint64_t tile_n_count;
    uint64_t tile_start;
    uint64_t tile_end;
    double upload_seconds;
    double compute_host_seconds;
    double compute_device_seconds;
    double readback_seconds;
    uint64_t upload_bytes;
    uint64_t readback_bytes;
    uint64_t submissions;
    uint64_t dispatches;
    uint64_t barriers;
    uint64_t elements_done;
    bool has_dev_time;
    sulfur_status status;
} gemm_tile_worker;

static void *gemm_tiled_worker_run(void *arg)
{
    gemm_tile_worker *w = arg;
    w->status = SULFUR_STATUS_SUCCESS;
    w->has_dev_time = true;
    const uint64_t elem = w->elem;
    void *a_tile = malloc((size_t)(w->mt * w->kt * elem));
    void *b_tile = malloc((size_t)(w->kt * w->nt * elem));
    void *c_tile = malloc((size_t)(w->mt * w->nt * elem));
    if (a_tile == NULL || b_tile == NULL || c_tile == NULL) {
        free(a_tile);
        free(b_tile);
        free(c_tile);
        w->status = SULFUR_STATUS_ALLOCATION_FAILED;
        return NULL;
    }
    for (uint64_t tid = w->tile_start; tid < w->tile_end; ++tid) {
        const uint64_t tm = tid / w->tile_n_count;
        const uint64_t tn = tid % w->tile_n_count;
        const uint64_t m0 = tm * w->mt;
        const uint64_t n0 = tn * w->nt;
        const uint64_t mr = (w->a->rows - m0) < w->mt ? (w->a->rows - m0) : w->mt;
        const uint64_t nr = (w->b->cols - n0) < w->nt ? (w->b->cols - n0) : w->nt;
        const uint64_t cb = mr * nr * elem;
        w->elements_done += mr * nr;
        for (uint64_t k0 = 0U; k0 < w->a->cols; k0 += w->kt) {
            const uint64_t kr = (w->a->cols - k0) < w->kt ? (w->a->cols - k0) : w->kt;
            const uint64_t ab = mr * kr * elem;
            const uint64_t bb = kr * nr * elem;
            for (uint64_t r = 0U; r < mr; ++r) {
                memcpy((char *)a_tile + r * kr * elem,
                       (const char *)w->a->data + (m0 + r) * w->a->cols * elem + k0 * elem,
                       (size_t)(kr * elem));
            }
            for (uint64_t r = 0U; r < kr; ++r) {
                memcpy((char *)b_tile + r * nr * elem,
                       (const char *)w->b->data + (k0 + r) * w->b->cols * elem + n0 * elem,
                       (size_t)(nr * elem));
            }
            w->status = sulfur_scheduler_resident_upload(w->scheduler, w->dev_idx, 0U,
                                                         a_tile, 0U, ab,
                                                         &w->upload_seconds, &w->upload_bytes);
            if (w->status == SULFUR_STATUS_SUCCESS) {
                w->status = sulfur_scheduler_resident_upload(w->scheduler, w->dev_idx, 1U,
                                                             b_tile, 0U, bb,
                                                             &w->upload_seconds, &w->upload_bytes);
            }
            if (w->status != SULFUR_STATUS_SUCCESS) {
                free(a_tile);
                free(b_tile);
                free(c_tile);
                return NULL;
            }
            const sulfur_compute_buffer_binding bindings[3] = {
                {.binding = 0U, .buffer = w->buf_a, .size = ab},
                {.binding = 1U, .buffer = w->buf_b, .size = bb},
                {.binding = 2U, .buffer = w->buf_c, .size = cb},
            };
            const gemm_push push = {
                .rows = (uint32_t)mr,
                .cols = (uint32_t)nr,
                .inner = (uint32_t)kr,
                .pad = k0 != 0U ? 1U : 0U,
            };
            const sulfur_compute_stage stage = {
                .pipeline = w->pipe,
                .dispatch = {
                    .bindings = bindings,
                    .binding_count = 3U,
                    .push_constants = &push,
                    .push_constant_size = sizeof(push),
                    .workgroups = {(uint32_t)((nr - 1U) / 16U + 1U),
                                   (uint32_t)((mr - 1U) / 16U + 1U), 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
            };
            const sulfur_compute_batch batch = {.stages = &stage, .stage_count = 1U};
            sulfur_compute_timing timing;
            w->status = sulfur_compute_execute_batch(&batch, &timing);
            if (w->status != SULFUR_STATUS_SUCCESS) {
                free(a_tile);
                free(b_tile);
                free(c_tile);
                return NULL;
            }
            w->compute_host_seconds += timing.complete_host_seconds;
            if (timing.device_time_available) {
                w->compute_device_seconds += timing.device_seconds;
            } else {
                w->has_dev_time = false;
            }
            ++w->submissions;
            ++w->dispatches;
            w->barriers += timing.barrier_count;
        }
        sulfur_scheduler_resident_mark_written(w->scheduler, w->dev_idx, 2U, cb);
        w->status = sulfur_scheduler_resident_readback(w->scheduler, w->dev_idx, 2U,
                                                       c_tile, 0U, cb,
                                                       &w->readback_seconds, &w->readback_bytes);
        if (w->status != SULFUR_STATUS_SUCCESS) {
            free(a_tile);
            free(b_tile);
            free(c_tile);
            return NULL;
        }
        for (uint64_t r = 0U; r < mr; ++r) {
            memcpy((char *)w->out->data + (m0 + r) * w->out->cols * elem + n0 * elem,
                   (const char *)c_tile + r * nr * elem,
                   (size_t)(nr * elem));
        }
    }
    free(a_tile);
    free(b_tile);
    free(c_tile);
    return NULL;
}

static sulfur_status gemm_execute_resident(sulfur_math_context *context, bool fp64,
                                           sulfur_compute_program *program,
                                           const sulfur_matrix *a, const sulfur_matrix *b,
                                           sulfur_matrix *out, uint64_t a_bytes, uint64_t b_bytes,
                                           uint64_t out_bytes, double work_ops,
                                           uint64_t forced_tile_dim, double operation_started)
{
    if (context == NULL || context->scheduler_unavailable ||
        a->rows > UINT32_MAX || a->cols > UINT32_MAX || b->cols > UINT32_MAX) {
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

    const uint64_t elem = matrix_elem_size(a->type);
    const uint64_t full_total = a_bytes + b_bytes + out_bytes;
    uint64_t full_largest = a_bytes > b_bytes ? a_bytes : b_bytes;
    if (out_bytes > full_largest) {
        full_largest = out_bytes;
    }

    const uint64_t gemm_elements = a->rows * b->cols;
    const uint64_t gemm_profile_key = ((uint64_t)fp64 << 48U) ^ (400ULL << 32U) ^ a->cols;
    const uint64_t size_bucket = gemm_elements < 65536U ? 0U :
                                 gemm_elements < 1048576U ? 1U :
                                 gemm_elements < 4194304U ? 2U : 3U;
    const uint64_t variant_key = (0x400ULL << 32U) | ((uint64_t)fp64 << 16U) | size_bucket;
    size_t dev_idx = SIZE_MAX;
    double dev_share = 0.0;
    size_t dev_count = 0U;
    bool direct_eligible = forced_tile_dim == 0U;
    sulfur_status status = SULFUR_STATUS_UNSUPPORTED;
    if (direct_eligible) {
        status = sulfur_scheduler_select_devices(
            context->scheduler, program, gemm_profile_key, gemm_elements,
            full_largest, full_total, 0U, 1U, false, 1U, &dev_idx, &dev_share, &dev_count);
        if (status == SULFUR_STATUS_SUCCESS && dev_count > 0U) {
            const sulfur_device_info *dinfo = &context->scheduler->devices[dev_idx].info;
            const uint32_t wg_x = (uint32_t)((b->cols - 1U) / 16U + 1U);
            const uint32_t wg_y = (uint32_t)((a->rows - 1U) / 16U + 1U);
            if (wg_x > dinfo->limits.max_workgroup_count[0] ||
                wg_y > dinfo->limits.max_workgroup_count[1]) {
                direct_eligible = false;
            }
        } else {
            direct_eligible = false;
        }
    }

    bool use_tiled = !direct_eligible;
    bool compare_variants = forced_tile_dim == 0U && direct_eligible &&
                            (a->rows > 32U || b->cols > 32U || a->cols > 32U);
    if (compare_variants) {
        const uint32_t cands[2] = {0U, 1U}; /* 0 = direct, 1 = tiled */
        use_tiled = sulfur_math_variant_choose(context, variant_key, cands, 2U) == 1U;
    }

    if (!use_tiled) {
        const double setup_started = sulfur_math_now();
        sulfur_compute_pipeline *pipe = NULL;
        status = sulfur_scheduler_resident_pipeline(context->scheduler, dev_idx, program, &pipe);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
        sulfur_buffer *buf_a = NULL;
        sulfur_buffer *buf_b = NULL;
        sulfur_buffer *buf_c = NULL;
        uint64_t allocs = 0U;
        uint64_t reuses = 0U;
        status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, a_bytes,
                                                   &buf_a, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, b_bytes,
                                                       &buf_b, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, out_bytes,
                                                       &buf_c, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
            sulfur_math_evict_idle(context, dev_idx);
            sulfur_scheduler_resident_begin(context->scheduler, dev_idx);
            status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 0U, a_bytes,
                                                       &buf_a, &allocs, &reuses);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 1U, b_bytes,
                                                           &buf_b, &allocs, &reuses);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scheduler_resident_acquire(context->scheduler, dev_idx, 2U, out_bytes,
                                                           &buf_c, &allocs, &reuses);
            }
        }
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
            /* Direct residency cannot be allocated under current memory limits: retry tiled. */
            use_tiled = true;
            compare_variants = false;
        } else if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        } else {
            const double setup_seconds = sulfur_math_now() - setup_started;
            const double recurring_started = sulfur_math_now();
            double upload_seconds = 0.0;
            uint64_t upload_bytes = 0U;
            status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 0U, a->data, 0U,
                                                      a_bytes, &upload_seconds, &upload_bytes);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scheduler_resident_upload(context->scheduler, dev_idx, 1U, b->data, 0U,
                                                          b_bytes, &upload_seconds, &upload_bytes);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }

            const sulfur_compute_buffer_binding bindings[3] = {
                {.binding = 0U, .buffer = buf_a, .size = a_bytes},
                {.binding = 1U, .buffer = buf_b, .size = b_bytes},
                {.binding = 2U, .buffer = buf_c, .size = out_bytes},
            };
            const gemm_push push = {
                .rows = (uint32_t)a->rows,
                .cols = (uint32_t)b->cols,
                .inner = (uint32_t)a->cols,
                .pad = 0U,
            };
            const sulfur_compute_stage stage = {
                .pipeline = pipe,
                .dispatch = {
                    .bindings = bindings,
                    .binding_count = 3U,
                    .push_constants = &push,
                    .push_constant_size = sizeof(push),
                    .workgroups = {(uint32_t)((b->cols - 1U) / 16U + 1U),
                                   (uint32_t)((a->rows - 1U) / 16U + 1U), 1U},
                },
                .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE,
            };
            const sulfur_compute_batch batch = {.stages = &stage, .stage_count = 1U};
            sulfur_compute_timing timing;
            status = sulfur_compute_execute_batch(&batch, &timing);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            sulfur_scheduler_resident_mark_written(context->scheduler, dev_idx, 2U, out_bytes);

            double readback_seconds = 0.0;
            uint64_t readback_bytes = 0U;
            status = sulfur_scheduler_resident_readback(context->scheduler, dev_idx, 2U, out->data, 0U,
                                                        out_bytes, &readback_seconds, &readback_bytes);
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
                .scheduled_stages = 1U,
                .buffer_allocations = allocs,
                .buffer_reuses = reuses,
                .peak_allocated_bytes = memory.peak_allocated_bytes,
                .retained_allocated_bytes = memory.allocated_bytes,
                .active_buffer_bytes = full_total,
                .staging_bytes = staging_bytes,
                .buffer_setup_seconds = setup_seconds,
                .queue_submissions = 1U,
                .dispatches = 1U,
                .memory_barriers = timing.barrier_count,
                .upload_bytes = upload_bytes,
                .readback_bytes = readback_bytes,
                .device_resident = true,
            };
            const sulfur_device_info *dinfo = &context->scheduler->devices[dev_idx].info;
            const sulfur_coop_matrix_type want = fp64 ? SULFUR_COOP_TYPE_F64 : SULFUR_COOP_TYPE_F32;
            bool has_exact_coop = false;
            for (uint32_t m = 0U; m < dinfo->specialized.coop_matrix_mode_count; ++m) {
                const sulfur_coop_matrix_mode *cm = &dinfo->specialized.coop_matrix_modes[m];
                if (cm->subgroup_scope && cm->a_type == want && cm->b_type == want &&
                    cm->c_type == want && cm->result_type == want) {
                    has_exact_coop = true;
                    break;
                }
            }
            snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
                     "resident-gemm");
            if (!dinfo->capabilities.cooperative_matrix) {
                snprintf(context->last_diagnostics.exclusion_reason,
                         sizeof(context->last_diagnostics.exclusion_reason),
                         "cooperative_matrix unsupported on device");
            } else if (!has_exact_coop) {
                snprintf(context->last_diagnostics.exclusion_reason,
                         sizeof(context->last_diagnostics.exclusion_reason),
                         "cooperative_matrix has no full-precision %s mode (f16/i8 only)",
                         fp64 ? "f64" : "f32");
            }

            sulfur_scheduler_resident_observe(context->scheduler, dev_idx, program, gemm_profile_key,
                                              gemm_elements, upload_seconds,
                                              timing.complete_host_seconds, timing.device_seconds,
                                              readback_seconds, timing.device_time_available);
            gemm_record_class_profile(context, fp64, work_ops,
                                      (double)(upload_bytes + readback_bytes), recurring_elapsed,
                                      upload_seconds, readback_seconds,
                                      timing.complete_host_seconds, timing.device_seconds,
                                      timing.device_time_available);
            if (compare_variants) {
                sulfur_math_variant_observe(context, variant_key, 0U, recurring_elapsed);
            }
            return SULFUR_STATUS_SUCCESS;
        }
    }

    /* Tiled device-resident K-accumulation: C_tile stays resident across all K slices,
     * and independent (m0, n0) output tiles can execute across multiple devices concurrently. */
    size_t primary_idx = dev_idx;
    if (primary_idx >= context->scheduler->count) {
        const uint64_t min_tile = 16U * 16U * elem;
        status = sulfur_scheduler_select_devices(
            context->scheduler, program, gemm_profile_key ^ 1U, gemm_elements,
            min_tile, min_tile * 3U, 0U, 1U, false, 1U, &primary_idx, &dev_share, &dev_count);
        if (status != SULFUR_STATUS_SUCCESS || dev_count == 0U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    uint64_t mt = 16U, nt = 16U, kt = 16U;
    gemm_choose_tile_dims(&context->scheduler->devices[primary_idx],
                          a->rows, b->cols, a->cols, elem, forced_tile_dim, &mt, &nt, &kt);

    const uint64_t tile_m_count = (a->rows - 1U) / mt + 1U;
    const uint64_t tile_n_count = (b->cols - 1U) / nt + 1U;
    const uint64_t total_tiles = tile_m_count * tile_n_count;
    uint64_t max_tile_buf = mt * kt * elem;
    if (kt * nt * elem > max_tile_buf) {
        max_tile_buf = kt * nt * elem;
    }
    if (mt * nt * elem > max_tile_buf) {
        max_tile_buf = mt * nt * elem;
    }
    uint64_t total_tile_buf = (mt * kt + kt * nt + mt * nt) * elem;

    size_t max_devs = context->scheduler->count < total_tiles
        ? context->scheduler->count : (size_t)total_tiles;
    if (max_devs == 0U) {
        max_devs = 1U;
    }
    size_t *sel_idx = calloc(max_devs, sizeof(*sel_idx));
    double *sel_shares = calloc(max_devs, sizeof(*sel_shares));
    if (sel_idx == NULL || sel_shares == NULL) {
        free(sel_idx);
        free(sel_shares);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t sel_count = 0U;
    status = sulfur_scheduler_select_devices(
        context->scheduler, program, gemm_profile_key ^ 1U, total_tiles,
        max_tile_buf, total_tile_buf, 0U, 1U, total_tiles >= 2U, max_devs,
        sel_idx, sel_shares, &sel_count);
    while ((status != SULFUR_STATUS_SUCCESS || sel_count == 0U) &&
           (mt > 16U || nt > 16U || kt > 16U)) {
        if (mt >= nt && mt >= kt && mt > 16U) {
            mt = gemm_align_down_16(mt / 2U);
        } else if (nt >= kt && nt > 16U) {
            nt = gemm_align_down_16(nt / 2U);
        } else if (kt > 16U) {
            kt = gemm_align_down_16(kt / 2U);
        }
        max_tile_buf = mt * kt * elem;
        if (kt * nt * elem > max_tile_buf) {
            max_tile_buf = kt * nt * elem;
        }
        if (mt * nt * elem > max_tile_buf) {
            max_tile_buf = mt * nt * elem;
        }
        total_tile_buf = (mt * kt + kt * nt + mt * nt) * elem;
        const uint64_t tm_c = (a->rows - 1U) / mt + 1U;
        const uint64_t tn_c = (b->cols - 1U) / nt + 1U;
        const uint64_t tot_c = tm_c * tn_c;
        status = sulfur_scheduler_select_devices(
            context->scheduler, program, gemm_profile_key ^ 1U, tot_c,
            max_tile_buf, total_tile_buf, 0U, 1U, tot_c >= 2U, max_devs,
            sel_idx, sel_shares, &sel_count);
    }
    if (status != SULFUR_STATUS_SUCCESS || sel_count == 0U) {
        free(sel_idx);
        free(sel_shares);
        return SULFUR_STATUS_UNSUPPORTED;
    }

    const uint64_t final_tm = (a->rows - 1U) / mt + 1U;
    const uint64_t final_tn = (b->cols - 1U) / nt + 1U;
    const uint64_t final_total_tiles = final_tm * final_tn;

    gemm_tile_worker *workers = calloc(sel_count, sizeof(*workers));
    pthread_t *threads = calloc(sel_count, sizeof(*threads));
    if (workers == NULL || threads == NULL) {
        free(workers);
        free(threads);
        free(sel_idx);
        free(sel_shares);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }

    const double setup_started = sulfur_math_now();
    uint64_t allocs = 0U;
    uint64_t reuses = 0U;
    size_t ready = 0U;
    for (size_t d = 0U; d < sel_count; ++d) {
        const size_t idx = sel_idx[d];
        sulfur_compute_pipeline *pipe = NULL;
        status = sulfur_scheduler_resident_pipeline(context->scheduler, idx, program, &pipe);
        if (status != SULFUR_STATUS_SUCCESS) {
            continue;
        }
        sulfur_scheduler_resident_begin(context->scheduler, idx);
        sulfur_buffer *ba = NULL, *bb = NULL, *bc = NULL;
        status = sulfur_scheduler_resident_acquire(context->scheduler, idx, 0U, mt * kt * elem,
                                                   &ba, &allocs, &reuses);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, idx, 1U, kt * nt * elem,
                                                       &bb, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scheduler_resident_acquire(context->scheduler, idx, 2U, mt * nt * elem,
                                                       &bc, &allocs, &reuses);
        }
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) {
            sulfur_math_evict_idle(context, idx);
            sulfur_scheduler_resident_begin(context->scheduler, idx);
            status = sulfur_scheduler_resident_acquire(context->scheduler, idx, 0U, mt * kt * elem,
                                                       &ba, &allocs, &reuses);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scheduler_resident_acquire(context->scheduler, idx, 1U, kt * nt * elem,
                                                           &bb, &allocs, &reuses);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scheduler_resident_acquire(context->scheduler, idx, 2U, mt * nt * elem,
                                                           &bc, &allocs, &reuses);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            continue;
        }
        workers[ready] = (gemm_tile_worker){
            .scheduler = context->scheduler,
            .dev_idx = idx,
            .pipe = pipe,
            .buf_a = ba,
            .buf_b = bb,
            .buf_c = bc,
            .a = a,
            .b = b,
            .out = out,
            .elem = elem,
            .mt = mt,
            .nt = nt,
            .kt = kt,
            .tile_n_count = final_tn,
        };
        sel_shares[ready] = sel_shares[d];
        ++ready;
    }
    if (ready == 0U) {
        free(workers);
        free(threads);
        free(sel_idx);
        free(sel_shares);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    double share_sum = 0.0;
    for (size_t d = 0U; d < ready; ++d) {
        share_sum += sel_shares[d];
    }
    uint64_t next_tile = 0U;
    size_t active_workers = 0U;
    for (size_t d = 0U; d < ready && next_tile < final_total_tiles; ++d) {
        uint64_t count = 0U;
        if (d + 1U == ready) {
            count = final_total_tiles - next_tile;
        } else {
            const double norm = share_sum > 0.0 ? sel_shares[d] / share_sum
                                                : 1.0 / (double)ready;
            count = (uint64_t)llround((double)final_total_tiles * norm);
            if (count == 0U) {
                count = 1U;
            }
            const uint64_t max_here = final_total_tiles - next_tile - (ready - 1U - d);
            if (count > max_here) {
                count = max_here;
            }
        }
        if (count > 0U) {
            workers[active_workers] = workers[d];
            workers[active_workers].tile_start = next_tile;
            workers[active_workers].tile_end = next_tile + count;
            next_tile += count;
            ++active_workers;
        }
    }
    const double setup_seconds = sulfur_math_now() - setup_started;

    const double recurring_started = sulfur_math_now();
    if (active_workers == 1U) {
        (void)gemm_tiled_worker_run(&workers[0]);
    } else {
        for (size_t d = 0U; d < active_workers; ++d) {
            if (pthread_create(&threads[d], NULL, gemm_tiled_worker_run, &workers[d]) != 0) {
                workers[d].status = SULFUR_STATUS_INITIALIZATION_FAILED;
                for (size_t j = 0U; j < d; ++j) {
                    (void)pthread_join(threads[j], NULL);
                }
                free(workers);
                free(threads);
                free(sel_idx);
                free(sel_shares);
                return SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
        for (size_t d = 0U; d < active_workers; ++d) {
            (void)pthread_join(threads[d], NULL);
        }
    }
    const double recurring_elapsed = sulfur_math_now() - recurring_started;

    status = SULFUR_STATUS_SUCCESS;
    double upload_seconds = 0.0;
    double compute_host_seconds = 0.0;
    double compute_device_seconds = 0.0;
    double readback_seconds = 0.0;
    uint64_t upload_bytes = 0U;
    uint64_t readback_bytes = 0U;
    uint64_t submissions = 0U;
    uint64_t dispatches = 0U;
    uint64_t barriers = 0U;
    uint64_t peak = 0U;
    uint64_t retained = 0U;
    uint64_t staging_bytes = 0U;
    bool all_have_dev_time = true;
    for (size_t d = 0U; d < active_workers; ++d) {
        if (workers[d].status != SULFUR_STATUS_SUCCESS && status == SULFUR_STATUS_SUCCESS) {
            status = workers[d].status;
        }
        if (workers[d].upload_seconds > upload_seconds) {
            upload_seconds = workers[d].upload_seconds;
        }
        if (workers[d].compute_host_seconds > compute_host_seconds) {
            compute_host_seconds = workers[d].compute_host_seconds;
        }
        if (workers[d].compute_device_seconds > compute_device_seconds) {
            compute_device_seconds = workers[d].compute_device_seconds;
        }
        if (workers[d].readback_seconds > readback_seconds) {
            readback_seconds = workers[d].readback_seconds;
        }
        all_have_dev_time &= workers[d].has_dev_time;
        upload_bytes += workers[d].upload_bytes;
        readback_bytes += workers[d].readback_bytes;
        submissions += workers[d].submissions;
        dispatches += workers[d].dispatches;
        barriers += workers[d].barriers;
        sulfur_memory_stats memory = {0};
        (void)sulfur_device_memory_stats(context->scheduler->devices[workers[d].dev_idx].device,
                                         &memory);
        peak += memory.peak_allocated_bytes;
        retained += memory.allocated_bytes;
        staging_bytes += context->scheduler->devices[workers[d].dev_idx].resident_staging_capacity * 2U;
        if (workers[d].status == SULFUR_STATUS_SUCCESS &&
            workers[d].tile_end > workers[d].tile_start) {
            sulfur_scheduler_resident_observe(
                context->scheduler, workers[d].dev_idx, program, gemm_profile_key ^ 1U,
                workers[d].tile_end - workers[d].tile_start,
                workers[d].upload_seconds, workers[d].compute_host_seconds,
                workers[d].compute_device_seconds, workers[d].readback_seconds,
                workers[d].has_dev_time);
        }
    }
    free(workers);
    free(threads);
    free(sel_idx);
    free(sel_shares);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    context->last_diagnostics = (sulfur_math_diagnostics){
        .path = SULFUR_MATH_EXECUTION_SCHEDULED,
        .elapsed_seconds = sulfur_math_now() - operation_started,
        .initialization_seconds = setup_seconds,
        .upload_seconds = upload_seconds,
        .compute_host_seconds = compute_host_seconds,
        .compute_device_seconds = all_have_dev_time ? compute_device_seconds : 0.0,
        .readback_seconds = readback_seconds,
        .discovered_devices = context->scheduler->count,
        .eligible_devices = sel_count,
        .participating_devices = active_workers,
        .partitions = final_total_tiles,
        .scheduled_stages = dispatches,
        .buffer_allocations = allocs,
        .buffer_reuses = reuses,
        .peak_allocated_bytes = peak,
        .retained_allocated_bytes = retained,
        .active_buffer_bytes = total_tile_buf * active_workers,
        .staging_bytes = staging_bytes,
        .buffer_setup_seconds = setup_seconds,
        .queue_submissions = submissions,
        .dispatches = dispatches,
        .memory_barriers = barriers,
        .upload_bytes = upload_bytes,
        .readback_bytes = readback_bytes,
        .device_resident = true,
    };
    snprintf(context->last_diagnostics.variant, sizeof(context->last_diagnostics.variant),
             "tiled-resident-gemm");
    gemm_record_class_profile(context, fp64, work_ops,
                              (double)(upload_bytes + readback_bytes), recurring_elapsed,
                              upload_seconds, readback_seconds, compute_host_seconds,
                              compute_device_seconds, all_have_dev_time);
    if (compare_variants) {
        sulfur_math_variant_observe(context, variant_key, 1U, recurring_elapsed);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status matrix_multiply_impl(sulfur_math_context *context, const sulfur_matrix *a,
                                          const sulfur_matrix *b, sulfur_matrix *out,
                                          uint64_t forced_tile_dim)
{
    uint64_t a_bytes = 0U;
    uint64_t b_bytes = 0U;
    uint64_t out_bytes = 0U;
    if (!matrix_valid(a, NULL, &a_bytes) || !matrix_valid(b, NULL, &b_bytes) ||
        !matrix_valid(out, NULL, &out_bytes) || a->type != b->type || a->type != out->type ||
        a->cols != b->rows || out->rows != a->rows || out->cols != b->cols) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_math_ranges_overlap(a->data, a_bytes, out->data, out_bytes) ||
        sulfur_math_ranges_overlap(b->data, b_bytes, out->data, out_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double operation_started = sulfur_math_now();
    const bool fp64 = a->type == SULFUR_MATH_F64;
    const uint64_t elem = matrix_elem_size(a->type);
    const double work_ops = 2.0 * (double)a->rows * (double)a->cols * (double)b->cols;
    const uint64_t xfer = a_bytes + b_bytes + out_bytes;
    if (forced_tile_dim > 0U ||
        sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_MATRIX_GEMM, fp64, work_ops, xfer)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
             .access = SULFUR_COMPUTE_READ | SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_matrix_gemm_fp64_spirv :
                            (const void *)sulfur_math_matrix_gemm_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_matrix_gemm_fp64_spirv) :
                                 sizeof(sulfur_math_matrix_gemm_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(gemm_push),
            .local_size = {16U, 16U, 1U},
            .shared_memory_bytes = (uint32_t)(2U * 256U * elem),
            .required_features = {.float_64 = fp64},
        };
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_MATRIX_GEMM_F64 :
                                                 SULFUR_MATH_PROG_MATRIX_GEMM_F32;
        sulfur_compute_program *program = NULL;
        if (context != NULL &&
            sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_status res_stat = gemm_execute_resident(
                context, fp64, program, a, b, out, a_bytes, b_bytes, out_bytes,
                work_ops, forced_tile_dim, operation_started);
            if (res_stat == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (res_stat != SULFUR_STATUS_UNSUPPORTED) {
                return res_stat;
            }
        }
    }
    const double started = sulfur_math_now();
    memset(out->data, 0, (size_t)out_bytes);
    const uint64_t m = a->rows;
    const uint64_t k_dim = a->cols;
    const uint64_t n = b->cols;
    if (fp64) {
        const double *ma = a->data;
        const double *mb = b->data;
        double *mc = out->data;
        for (uint64_t i = 0U; i < m; ++i) {
            double *c_row = mc + i * n;
            const double *a_row = ma + i * k_dim;
            for (uint64_t k = 0U; k < k_dim; ++k) {
                const double aik = a_row[k];
                const double *b_row = mb + k * n;
                for (uint64_t j = 0U; j < n; ++j) {
                    c_row[j] += aik * b_row[j];
                }
            }
        }
    } else {
        const float *ma = a->data;
        const float *mb = b->data;
        float *mc = out->data;
        for (uint64_t i = 0U; i < m; ++i) {
            float *c_row = mc + i * n;
            const float *a_row = ma + i * k_dim;
            for (uint64_t k = 0U; k < k_dim; ++k) {
                const float aik = a_row[k];
                const float *b_row = mb + k * n;
                for (uint64_t j = 0U; j < n; ++j) {
                    c_row[j] += aik * b_row[j];
                }
            }
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_MATRIX_GEMM, fp64,
                              work_ops, xfer, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_multiply_tiled_resident(sulfur_math_context *context,
                                                    const sulfur_matrix *a,
                                                    const sulfur_matrix *b,
                                                    sulfur_matrix *out,
                                                    uint64_t tile_dim)
{
    return matrix_multiply_impl(context, a, b, out, tile_dim > 0U ? tile_dim : 64U);
}

sulfur_status sulfur_matrix_multiply(sulfur_math_context *context, const sulfur_matrix *a,
                                     const sulfur_matrix *b, sulfur_matrix *out)
{
    return matrix_multiply_impl(context, a, b, out, 0U);
}

sulfur_status sulfur_matrix_determinant(const sulfur_matrix *a, double *out)
{
    uint64_t count = 0U;
    if (out == NULL || !matrix_valid(a, &count, NULL) || a->rows != a->cols) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t n = (size_t)a->rows;
    double *lu = malloc(count * sizeof(*lu));
    if (lu == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (a->type == SULFUR_MATH_F64) {
        memcpy(lu, a->data, count * sizeof(*lu));
    } else {
        const float *f = a->data;
        for (uint64_t i = 0U; i < count; ++i) {
            lu[i] = f[i];
        }
    }
    double det = 1.0;
    for (size_t col = 0U; col < n; ++col) {
        size_t pivot_row = col;
        double max_val = fabs(lu[col * n + col]);
        for (size_t r = col + 1U; r < n; ++r) {
            const double candidate = fabs(lu[r * n + col]);
            if (candidate > max_val) {
                max_val = candidate;
                pivot_row = r;
            }
        }
        if (max_val == 0.0 || !isfinite(max_val)) {
            free(lu);
            *out = isfinite(max_val) ? 0.0 : NAN;
            return isfinite(max_val) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (pivot_row != col) {
            for (size_t c = col; c < n; ++c) {
                const double tmp = lu[col * n + c];
                lu[col * n + c] = lu[pivot_row * n + c];
                lu[pivot_row * n + c] = tmp;
            }
            det = -det;
        }
        const double pivot = lu[col * n + col];
        det *= pivot;
        for (size_t r = col + 1U; r < n; ++r) {
            const double factor = lu[r * n + col] / pivot;
            for (size_t c = col + 1U; c < n; ++c) {
                lu[r * n + c] -= factor * lu[col * n + c];
            }
        }
    }
    free(lu);
    *out = det;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_trace(const sulfur_matrix *a, double *out)
{
    if (out == NULL || !matrix_valid(a, NULL, NULL) || a->rows != a->cols) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double sum = 0.0;
    if (a->type == SULFUR_MATH_F64) {
        const double *d = a->data;
        for (uint64_t i = 0U; i < a->rows; ++i) {
            sum += d[i * a->cols + i];
        }
    } else {
        const float *f = a->data;
        for (uint64_t i = 0U; i < a->rows; ++i) {
            sum += f[i * a->cols + i];
        }
    }
    *out = sum;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_inverse(const sulfur_matrix *a, sulfur_matrix *out)
{
    uint64_t count = 0U;
    uint64_t a_bytes = 0U;
    uint64_t out_bytes = 0U;
    if (!matrix_valid(a, &count, &a_bytes) || !matrix_valid(out, NULL, &out_bytes) ||
        a->rows != a->cols || out->rows != a->rows || out->cols != a->cols ||
        a->type != out->type) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (a->data != out->data &&
        sulfur_math_ranges_overlap(a->data, a_bytes, out->data, out_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t n = (size_t)a->rows;
    if (count > SIZE_MAX / (2U * sizeof(double))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    double *aug = calloc(2U * count, sizeof(*aug));
    if (aug == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t r = 0U; r < n; ++r) {
        for (size_t c = 0U; c < n; ++c) {
            aug[r * (2U * n) + c] = a->type == SULFUR_MATH_F64
                ? ((const double *)a->data)[r * n + c]
                : (double)((const float *)a->data)[r * n + c];
            aug[r * (2U * n) + n + c] = r == c ? 1.0 : 0.0;
        }
    }
    const double pivot_tol = a->type == SULFUR_MATH_F64 ? 1.0e-12 : 1.0e-7;
    for (size_t col = 0U; col < n; ++col) {
        size_t pivot_row = col;
        double max_val = fabs(aug[col * (2U * n) + col]);
        for (size_t r = col + 1U; r < n; ++r) {
            const double candidate = fabs(aug[r * (2U * n) + col]);
            if (candidate > max_val) {
                max_val = candidate;
                pivot_row = r;
            }
        }
        if (!(max_val > pivot_tol) || !isfinite(max_val)) {
            free(aug);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (pivot_row != col) {
            for (size_t c = 0U; c < 2U * n; ++c) {
                const double tmp = aug[col * (2U * n) + c];
                aug[col * (2U * n) + c] = aug[pivot_row * (2U * n) + c];
                aug[pivot_row * (2U * n) + c] = tmp;
            }
        }
        const double inv_pivot = 1.0 / aug[col * (2U * n) + col];
        for (size_t c = 0U; c < 2U * n; ++c) {
            aug[col * (2U * n) + c] *= inv_pivot;
        }
        for (size_t r = 0U; r < n; ++r) {
            if (r == col) {
                continue;
            }
            const double factor = aug[r * (2U * n) + col];
            if (factor == 0.0) {
                continue;
            }
            for (size_t c = 0U; c < 2U * n; ++c) {
                aug[r * (2U * n) + c] -= factor * aug[col * (2U * n) + c];
            }
        }
    }
    for (size_t r = 0U; r < n; ++r) {
        for (size_t c = 0U; c < n; ++c) {
            const double val = aug[r * (2U * n) + n + c];
            if (out->type == SULFUR_MATH_F64) {
                ((double *)out->data)[r * n + c] = val;
            } else {
                ((float *)out->data)[r * n + c] = (float)val;
            }
        }
    }
    free(aug);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_matrix_approx_equal(const sulfur_matrix *a, const sulfur_matrix *b,
                                double abs_tol, double rel_tol)
{
    uint64_t count = 0U;
    if (!matrix_valid(a, &count, NULL) || !matrix_valid(b, NULL, NULL) ||
        a->type != b->type || a->rows != b->rows || a->cols != b->cols) {
        return false;
    }
    if (a->type == SULFUR_MATH_F64) {
        const double *da = a->data;
        const double *db = b->data;
        for (uint64_t i = 0U; i < count; ++i) {
            if (!sulfur_math_approx_equal_f64(da[i], db[i], abs_tol, rel_tol)) {
                return false;
            }
        }
    } else {
        const float *fa = a->data;
        const float *fb = b->data;
        for (uint64_t i = 0U; i < count; ++i) {
            if (!sulfur_math_approx_equal_f32(fa[i], fb[i], (float)abs_tol, (float)rel_tol)) {
                return false;
            }
        }
    }
    return true;
}

static sulfur_status batch_mul_partition(void *user, uint64_t first, uint32_t count,
                                         void *push, uint32_t size, uint32_t workgroups[3])
{
    const uint32_t dim = *(const uint32_t *)user;
    (void)first;
    if (size != sizeof(batch_mul_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    batch_mul_push *params = push;
    params->count = count;
    params->dim = dim;
    workgroups[0] = (count - 1U) / 128U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status matrix_batch_mul_run(sulfur_math_context *context, uint32_t dim, bool fp64,
                                          const void *a, const void *b, void *out, uint64_t count)
{
    if (a == NULL || b == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t stride = (uint64_t)dim * (uint64_t)dim * (fp64 ? sizeof(double) : sizeof(float));
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, stride, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(a, out, bytes) ||
        sulfur_math_ranges_partial_overlap(b, out, bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double work_ops = (double)count * 2.0 * (double)dim * (double)dim * (double)dim;
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_MATRIX_BATCH, fp64,
                                    work_ops, bytes * 3U)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_matrix_batch_mul_fp64_spirv :
                            (const void *)sulfur_math_matrix_batch_mul_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_matrix_batch_mul_fp64_spirv) :
                                 sizeof(sulfur_math_matrix_batch_mul_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(batch_mul_push),
            .local_size = {128U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_MATRIX_BATCH_F64 :
                                                 SULFUR_MATH_PROG_MATRIX_BATCH_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = a, .bytes_per_element = stride},
                {.binding = 1U, .input = b, .bytes_per_element = stride},
                {.binding = 2U, .output = out, .bytes_per_element = stride},
            };
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = batch_mul_partition,
                .user = &dim,
                .profile_key = ((uint64_t)fp64 << 32U) | (128U + dim),
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_MATRIX_BATCH, fp64, work_ops, bytes * 3U, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }
    const double started = sulfur_math_now();
    if (dim == 3U && !fp64) {
        const sulfur_mat3f *ma = a;
        const sulfur_mat3f *mb = b;
        sulfur_mat3f *mo = out;
        for (uint64_t i = 0U; i < count; ++i) {
            mo[i] = sulfur_mat3f_mul(ma[i], mb[i]);
        }
    } else if (dim == 3U) {
        const sulfur_mat3d *ma = a;
        const sulfur_mat3d *mb = b;
        sulfur_mat3d *mo = out;
        for (uint64_t i = 0U; i < count; ++i) {
            mo[i] = sulfur_mat3d_mul(ma[i], mb[i]);
        }
    } else if (!fp64) {
        const sulfur_mat4f *ma = a;
        const sulfur_mat4f *mb = b;
        sulfur_mat4f *mo = out;
        for (uint64_t i = 0U; i < count; ++i) {
            mo[i] = sulfur_mat4f_mul(ma[i], mb[i]);
        }
    } else {
        const sulfur_mat4d *ma = a;
        const sulfur_mat4d *mb = b;
        sulfur_mat4d *mo = out;
        for (uint64_t i = 0U; i < count; ++i) {
            mo[i] = sulfur_mat4d_mul(ma[i], mb[i]);
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_MATRIX_BATCH, fp64,
                              work_ops, bytes * 3U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mat3f_batch_mul(sulfur_math_context *context, const sulfur_mat3f *a,
                                                                         const sulfur_mat3f *b, sulfur_mat3f *out, uint64_t count)
{
    return matrix_batch_mul_run(context, 3U, false, a, b, out, count);
}

sulfur_status sulfur_mat3d_batch_mul(sulfur_math_context *context, const sulfur_mat3d *a,
                                     const sulfur_mat3d *b, sulfur_mat3d *out, uint64_t count)
{
    return matrix_batch_mul_run(context, 3U, true, a, b, out, count);
}

sulfur_status sulfur_mat4f_batch_mul(sulfur_math_context *context, const sulfur_mat4f *a,
                                     const sulfur_mat4f *b, sulfur_mat4f *out, uint64_t count)
{
    return matrix_batch_mul_run(context, 4U, false, a, b, out, count);
}

sulfur_status sulfur_mat4d_batch_mul(sulfur_math_context *context, const sulfur_mat4d *a,
                                     const sulfur_mat4d *b, sulfur_mat4d *out, uint64_t count)
{
    return matrix_batch_mul_run(context, 4U, true, a, b, out, count);
}
#endif
