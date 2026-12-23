#include <sulfur/math/arithmetic.h>
#include <sulfur/math/matrix.h>
#include "../native_internal.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

static inline sulfur_status invert_augmented_f64(double *aug, size_t n, double pivot_tolerance)
{
    const size_t stride = 2U * n;
    for (size_t col = 0U; col < n; ++col) {
        double *pivot = aug + col * stride;
        double *best = pivot;
        double max_val = fabs(pivot[col]);
        for (size_t r = col + 1U; r < n; ++r) {
            double *row = aug + r * stride;
            const double candidate = fabs(row[col]);
            if (candidate > max_val) {
                max_val = candidate;
                best = row;
            }
        }
        if (!(max_val > pivot_tolerance) || !isfinite(max_val)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (best != pivot) {
            for (size_t c = 0U; c < stride; ++c) {
                const double tmp = pivot[c];
                pivot[c] = best[c];
                best[c] = tmp;
            }
        }
        const double inv_pivot = 1.0 / pivot[col];
        for (size_t c = 0U; c < stride; ++c) {
            pivot[c] *= inv_pivot;
        }
        for (size_t r = 0U; r < n; ++r) {
            if (r == col) {
                continue;
            }
            double *row = aug + r * stride;
            const double factor = row[col];
            if (factor == 0.0) {
                continue;
            }
            for (size_t c = 0U; c < stride; ++c) {
                row[c] -= factor * pivot[c];
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status invert_small_f64(const double *src, double *dst, size_t n)
{
    double aug[16 * 2];
    for (size_t r = 0U; r < n; ++r) {
        for (size_t c = 0U; c < n; ++c) {
            aug[r * (2U * n) + c] = src[r * n + c];
            aug[r * (2U * n) + n + c] = r == c ? 1.0 : 0.0;
        }
    }
    const sulfur_status status = invert_augmented_f64(aug, n, 1.0e-12);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (size_t r = 0U; r < n; ++r) {
        for (size_t c = 0U; c < n; ++c) {
            dst[r * n + c] = aug[r * (2U * n) + n + c];
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static inline sulfur_status determinant_f64(double *lu, size_t n, bool finite_pivots, double *out)
{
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
            *out = 0.0;
            return SULFUR_STATUS_SUCCESS;
        }
        if (finite_pivots && !isfinite(max_val)) {
            *out = NAN;
            return SULFUR_STATUS_INVALID_ARGUMENT;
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
    *out = det;
    return SULFUR_STATUS_SUCCESS;
}

static double det_small_f64(const double *src, size_t n)
{
    double lu[16];
    double det;
    memcpy(lu, src, n * n * sizeof(double));
    (void)determinant_f64(lu, n, false, &det);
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

sulfur_mat2f sulfur_mat2f_component_multiply(sulfur_mat2f a, sulfur_mat2f b)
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

sulfur_mat2f sulfur_mat2f_multiply(sulfur_mat2f a, sulfur_mat2f b)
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

sulfur_mat2d sulfur_mat2d_component_multiply(sulfur_mat2d a, sulfur_mat2d b)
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

sulfur_mat2d sulfur_mat2d_multiply(sulfur_mat2d a, sulfur_mat2d b)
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

sulfur_mat3f sulfur_mat3f_component_multiply(sulfur_mat3f a, sulfur_mat3f b)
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

sulfur_mat3f sulfur_mat3f_multiply(sulfur_mat3f a, sulfur_mat3f b)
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

sulfur_mat3d sulfur_mat3d_component_multiply(sulfur_mat3d a, sulfur_mat3d b)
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

sulfur_mat3d sulfur_mat3d_multiply(sulfur_mat3d a, sulfur_mat3d b)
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

sulfur_mat4f sulfur_mat4f_component_multiply(sulfur_mat4f a, sulfur_mat4f b)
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

sulfur_mat4f sulfur_mat4f_multiply(sulfur_mat4f a, sulfur_mat4f b)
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

sulfur_mat4d sulfur_mat4d_component_multiply(sulfur_mat4d a, sulfur_mat4d b)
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

sulfur_mat4d sulfur_mat4d_multiply(sulfur_mat4d a, sulfur_mat4d b)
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

uint64_t sulfur_math_matrix_element_size(sulfur_math_type type)
{
    if (type == SULFUR_MATH_F32) {
        return sizeof(float);
    }
    if (type == SULFUR_MATH_F64) {
        return sizeof(double);
    }
    return 0U;
}

bool sulfur_math_matrix_valid(const sulfur_matrix *m, uint64_t *elements_out, uint64_t *bytes_out)
{
    if (m == NULL || m->data == NULL || m->rows == 0U || m->cols == 0U) {
        return false;
    }
    const uint64_t elem = sulfur_math_matrix_element_size(m->type);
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
    const uint64_t elem = sulfur_math_matrix_element_size(type);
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
    const uint64_t elem = sulfur_math_matrix_element_size(type);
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
    if (!sulfur_math_matrix_valid(matrix, NULL, &bytes) || matrix->rows != matrix->cols) {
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

sulfur_status sulfur_matrix_transpose(const sulfur_matrix *a, sulfur_matrix *out)
{
    uint64_t a_bytes = 0U;
    uint64_t out_bytes = 0U;
    if (!sulfur_math_matrix_valid(a, NULL, &a_bytes) || !sulfur_math_matrix_valid(out, NULL, &out_bytes) ||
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
    if (!sulfur_math_matrix_valid(a, NULL, NULL) || vec == NULL || out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t elem = sulfur_math_matrix_element_size(a->type);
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

sulfur_status sulfur_matrix_determinant(const sulfur_matrix *a, double *out)
{
    uint64_t count = 0U;
    if (out == NULL || !sulfur_math_matrix_valid(a, &count, NULL) || a->rows != a->cols) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count > SIZE_MAX / sizeof(double)) {
        return SULFUR_STATUS_INVALID_RANGE;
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
    const sulfur_status status = determinant_f64(lu, n, true, out);
    free(lu);
    return status;
}

sulfur_status sulfur_matrix_trace(const sulfur_matrix *a, double *out)
{
    if (out == NULL || !sulfur_math_matrix_valid(a, NULL, NULL) || a->rows != a->cols) {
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
    if (!sulfur_math_matrix_valid(a, &count, &a_bytes) || !sulfur_math_matrix_valid(out, NULL, &out_bytes) ||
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
    const sulfur_status status = invert_augmented_f64(aug, n, pivot_tol);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(aug);
        return status;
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
    if (!sulfur_math_matrix_valid(a, &count, NULL) || !sulfur_math_matrix_valid(b, NULL, NULL) ||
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
