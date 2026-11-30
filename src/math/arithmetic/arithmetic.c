#include <sulfur/math/arithmetic.h>
#include "../native_internal.h"

#include <limits.h>
#include <math.h>

float sulfur_math_abs_f32(float value)
{
    return fabsf(value);
}

double sulfur_math_abs_f64(double value)
{
    return fabs(value);
}

float sulfur_math_min_f32(float a, float b)
{
    return fminf(a, b);
}

double sulfur_math_min_f64(double a, double b)
{
    return fmin(a, b);
}

float sulfur_math_max_f32(float a, float b)
{
    return fmaxf(a, b);
}

double sulfur_math_max_f64(double a, double b)
{
    return fmax(a, b);
}

float sulfur_math_clamp_f32(float value, float low, float high)
{
    if (isnan(value) || isnan(low) || isnan(high)) {
        return NAN;
    }
    if (low > high) {
        return NAN;
    }
    return value < low ? low : (value > high ? high : value);
}

double sulfur_math_clamp_f64(double value, double low, double high)
{
    if (isnan(value) || isnan(low) || isnan(high)) {
        return NAN;
    }
    if (low > high) {
        return NAN;
    }
    return value < low ? low : (value > high ? high : value);
}

float sulfur_math_lerp_f32(float a, float b, float t)
{
    return a + (b - a) * t;
}

double sulfur_math_lerp_f64(double a, double b, double t)
{
    return a + (b - a) * t;
}

bool sulfur_math_approx_equal_f32(float a, float b, float abs_tol, float rel_tol)
{
    if (isnan(a) || isnan(b) || abs_tol < 0.0f || rel_tol < 0.0f) {
        return false;
    }
    if (isinf(a) || isinf(b)) {
        return a == b;
    }
    const float diff = fabsf(a - b);
    const float scale = fmaxf(fabsf(a), fabsf(b));
    return diff <= abs_tol + rel_tol * scale;
}

bool sulfur_math_approx_equal_f64(double a, double b, double abs_tol, double rel_tol)
{
    if (isnan(a) || isnan(b) || abs_tol < 0.0 || rel_tol < 0.0) {
        return false;
    }
    if (isinf(a) || isinf(b)) {
        return a == b;
    }
    const double diff = fabs(a - b);
    const double scale = fmax(fabs(a), fabs(b));
    return diff <= abs_tol + rel_tol * scale;
}

float sulfur_math_deg_to_rad_f32(float degrees)
{
    return degrees * (SULFUR_MATH_PI_F32 / 180.0f);
}

double sulfur_math_deg_to_rad_f64(double degrees)
{
    return degrees * (SULFUR_MATH_PI_F64 / 180.0);
}

float sulfur_math_rad_to_deg_f32(float radians)
{
    return radians * (180.0f / SULFUR_MATH_PI_F32);
}

double sulfur_math_rad_to_deg_f64(double radians)
{
    return radians * (180.0 / SULFUR_MATH_PI_F64);
}

float sulfur_math_wrap_angle_f32(float radians)
{
    if (!isfinite(radians)) {
        return NAN;
    }
    const float two_pi = 2.0f * SULFUR_MATH_PI_F32;
    float wrapped = fmodf(radians + SULFUR_MATH_PI_F32, two_pi);
    if (wrapped < 0.0f) {
        wrapped += two_pi;
    }
    return wrapped - SULFUR_MATH_PI_F32;
}

double sulfur_math_wrap_angle_f64(double radians)
{
    if (!isfinite(radians)) {
        return NAN;
    }
    const double two_pi = 2.0 * SULFUR_MATH_PI_F64;
    double wrapped = fmod(radians + SULFUR_MATH_PI_F64, two_pi);
    if (wrapped < 0.0) {
        wrapped += two_pi;
    }
    return wrapped - SULFUR_MATH_PI_F64;
}

int32_t sulfur_math_min_i32(int32_t a, int32_t b)
{
    return a < b ? a : b;
}

int32_t sulfur_math_max_i32(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

int32_t sulfur_math_clamp_i32(int32_t value, int32_t low, int32_t high)
{
    return value < low ? low : (value > high ? high : value);
}

sulfur_status sulfur_math_abs_i32(int32_t value, int32_t *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value == INT32_MIN) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *out = value < 0 ? -value : value;
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_math_min_u32(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

uint32_t sulfur_math_max_u32(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

uint32_t sulfur_math_clamp_u32(uint32_t value, uint32_t low, uint32_t high)
{
    return value < low ? low : (value > high ? high : value);
}

int64_t sulfur_math_min_i64(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

int64_t sulfur_math_max_i64(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

int64_t sulfur_math_clamp_i64(int64_t value, int64_t low, int64_t high)
{
    return value < low ? low : (value > high ? high : value);
}

sulfur_status sulfur_math_abs_i64(int64_t value, int64_t *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value == INT64_MIN) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *out = value < 0 ? -value : value;
    return SULFUR_STATUS_SUCCESS;
}

uint64_t sulfur_math_min_u64(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

uint64_t sulfur_math_max_u64(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

uint64_t sulfur_math_clamp_u64(uint64_t value, uint64_t low, uint64_t high)
{
    return value < low ? low : (value > high ? high : value);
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
    return a != b && sulfur_math_ranges_overlap(a, bytes, b, bytes);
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
