#include "math/math_internal.h"

#include <math.h>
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
        out->m[i] = (float)dst[i];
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

static sulfur_status gemm_partition(void *user, uint64_t first, uint32_t count,
                                    void *push, uint32_t size, uint32_t workgroups[3])
{
    const gemm_state *state = user;
    (void)first;
    if (size != sizeof(gemm_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    gemm_push *params = push;
    params->rows = count;
    params->cols = state->cols;
    params->inner = state->inner;
    params->pad = state->accumulate;
    workgroups[0] = (state->cols - 1U) / 16U + 1U;
    workgroups[1] = (count - 1U) / 16U + 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_matrix_multiply(sulfur_math_context *context, const sulfur_matrix *a,
                                     const sulfur_matrix *b, sulfur_matrix *out)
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
    const bool fp64 = a->type == SULFUR_MATH_F64;
    const uint64_t elem = matrix_elem_size(a->type);
    const double work_ops = 2.0 * (double)a->rows * (double)a->cols * (double)b->cols;
    const uint64_t xfer = a_bytes + b_bytes + out_bytes;
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_MATRIX_GEMM, fp64, work_ops, xfer)) {
        if (b_bytes > (256ULL * 1024ULL * 1024ULL) &&
                a->rows <= UINT32_MAX && a->cols <= UINT32_MAX && b->cols <= UINT32_MAX) {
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
                    .entry_point = "main", .bindings = descs, .binding_count = 3U,
                    .push_constant_size = sizeof(gemm_push), .local_size = {16U, 16U, 1U},
                    .shared_memory_bytes = (uint32_t)(2U * 256U * elem),
                    .required_features = {.float_64 = fp64},
                };
                const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_MATRIX_GEMM_F64 :
                                                         SULFUR_MATH_PROG_MATRIX_GEMM_F32;
                sulfur_compute_program *program = NULL;
                if (context != NULL &&
                    sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
                    bool complete = true;
                    for (uint64_t m0 = 0U; complete && m0 < a->rows; m0 += 256U) {
                        const uint64_t mr = a->rows - m0 < 256U ? a->rows - m0 : 256U;
                        for (uint64_t n0 = 0U; complete && n0 < b->cols; n0 += 256U) {
                            const uint64_t nr = b->cols - n0 < 256U ? b->cols - n0 : 256U;
                            if (mr > SIZE_MAX / nr || mr * nr > SIZE_MAX / elem) {
                                return SULFUR_STATUS_INVALID_ARGUMENT;
                            }
                            void *c_tile = calloc((size_t)(mr * nr), elem);
                            if (c_tile == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                            for (uint64_t k0 = 0U; complete && k0 < a->cols; k0 += 256U) {
                                const uint64_t kr = a->cols - k0 < 256U ? a->cols - k0 : 256U;
                                if (mr > SIZE_MAX / kr || mr * kr > SIZE_MAX / elem ||
                                    kr > SIZE_MAX / nr || kr * nr > SIZE_MAX / elem) {
                                    free(c_tile); return SULFUR_STATUS_INVALID_ARGUMENT;
                                }
                                const uint64_t ab = mr * kr * elem;
                                const uint64_t bb = kr * nr * elem;
                                void *a_tile = malloc((size_t)ab);
                                void *b_tile = malloc((size_t)bb);
                                if (a_tile == NULL || b_tile == NULL) {
                                    free(a_tile); free(b_tile); free(c_tile);
                                    return SULFUR_STATUS_ALLOCATION_FAILED;
                                }
                                for (uint64_t r = 0U; r < mr; ++r) {
                                    memcpy((char *)a_tile + r * kr * elem,
                                           (const char *)a->data + (m0 + r) * a->cols * elem + k0 * elem,
                                           (size_t)(kr * elem));
                                }
                                for (uint64_t r = 0U; r < kr; ++r) {
                                    memcpy((char *)b_tile + r * nr * elem,
                                           (const char *)b->data + (k0 + r) * b->cols * elem + n0 * elem,
                                           (size_t)(nr * elem));
                                }
                                const sulfur_scheduler_binding bindings[3] = {
                                    {.binding = 0U, .input = a_tile, .bytes_per_element = kr * elem},
                                    {.binding = 1U, .input = b_tile, .shared_bytes = bb},
                                    {.binding = 2U, .input = c_tile, .output = c_tile,
                                     .bytes_per_element = nr * elem},
                                };
                                gemm_state state = {.cols = (uint32_t)nr, .inner = (uint32_t)kr,
                                                    .accumulate = k0 != 0U};
                                const sulfur_scheduler_workload workload = {
                                    .program = program, .element_count = mr,
                                    .bindings = bindings, .binding_count = 3U,
                                    .partition = gemm_partition, .user = &state,
                                    .profile_key = ((uint64_t)fp64 << 48U) ^
                                                   (kr << 32U) ^ (nr << 16U) ^ mr,
                                };
                                const sulfur_status sched = sulfur_math_execute_scheduled(
                                    context, SULFUR_MATH_CLASS_MATRIX_GEMM, fp64,
                                    2.0 * (double)mr * (double)kr * (double)nr,
                                    ab + bb + mr * nr * elem, &workload);
                                free(a_tile); free(b_tile);
                                if (sched != SULFUR_STATUS_SUCCESS) {
                                    complete = false;
                                    if (sched != SULFUR_STATUS_UNSUPPORTED) {
                                        free(c_tile); return sched;
                                    }
                                }
                            }
                            if (complete) {
                                for (uint64_t r = 0U; r < mr; ++r) {
                                    memcpy((char *)out->data + (m0 + r) * out->cols * elem + n0 * elem,
                                           (const char *)c_tile + r * nr * elem,
                                           (size_t)(nr * elem));
                                }
                            }
                            free(c_tile);
                        }
                    }
                    if (complete) return SULFUR_STATUS_SUCCESS;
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
