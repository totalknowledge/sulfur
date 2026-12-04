#include <sulfur/math/fft.h>
#include "../native_internal.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

static bool mdct_length_valid(uint64_t length)
{
    return length >= 8U && (length & (length - 1U)) == 0U && length <= UINT32_MAX;
}

static sulfur_status mdct_validate(const float *in, const float *out, uint64_t length, uint64_t in_count,
                                   uint64_t out_count)
{
    if (in == NULL || out == NULL || !mdct_length_valid(length)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_math_ranges_overlap(in, in_count * sizeof(float), out, out_count * sizeof(float))
               ? SULFUR_STATUS_INVALID_ARGUMENT
               : SULFUR_STATUS_SUCCESS;
}

static sulfur_complexf twiddle(uint64_t index, uint64_t length)
{
    double angle = -2.0 * SULFUR_MATH_PI_F64 * ((double)index + 0.125) / (double)length;
    return (sulfur_complexf){(float)cos(angle), (float)sin(angle)};
}

static sulfur_complexf multiply(sulfur_complexf value, sulfur_complexf factor)
{
    return (sulfur_complexf){value.re * factor.re - value.im * factor.im, value.re * factor.im + value.im * factor.re};
}

static sulfur_complexf multiply_conjugate(sulfur_complexf value, sulfur_complexf factor)
{
    return (sulfur_complexf){value.re * factor.re + value.im * factor.im, value.im * factor.re - value.re * factor.im};
}

sulfur_status sulfur_imdct_native_f32(const float *in, float *out, uint64_t length)
{
    sulfur_status status = mdct_validate(in, out, length, length / 2U, length);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint64_t half = length / 2U;
    uint64_t quarter = length / 4U;
    uint64_t eighth = length / 8U;
    sulfur_complexf *z = malloc((size_t)quarter * sizeof(*z));
    if (z == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint64_t k = 0U; k < quarter; k++) {
        z[k] = multiply((sulfur_complexf){in[2U * k], in[half - 1U - 2U * k]}, twiddle(k, length));
    }
    sulfur_math_fft_kernel_f32(z, z, quarter, sulfur_math_fft_log2(quarter), false);
    for (uint64_t k = 0U; k < quarter; k++) {
        z[k] = multiply(z[k], twiddle(k, length));
    }
    for (uint64_t t = 0U; t < eighth; t++) {
        sulfur_complexf upper = z[eighth + t];
        sulfur_complexf lower = z[eighth - 1U - t];
        sulfur_complexf first = z[t];
        sulfur_complexf last = z[quarter - 1U - t];
        out[2U * t] = upper.re;
        out[2U * t + 1U] = -lower.im;
        out[quarter + 2U * t] = first.im;
        out[quarter + 2U * t + 1U] = -last.re;
        out[2U * quarter + 2U * t] = upper.im;
        out[2U * quarter + 2U * t + 1U] = -lower.re;
        out[3U * quarter + 2U * t] = -first.re;
        out[3U * quarter + 2U * t + 1U] = last.im;
    }
    free(z);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_mdct_native_f32(const float *in, float *out, uint64_t length)
{
    sulfur_status status = mdct_validate(in, out, length, length, length / 2U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint64_t half = length / 2U;
    uint64_t quarter = length / 4U;
    uint64_t eighth = length / 8U;
    sulfur_complexf *z = calloc((size_t)quarter, sizeof(*z));
    if (z == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint64_t t = 0U; t < eighth; t++) {
        sulfur_complexf *upper = &z[eighth + t];
        sulfur_complexf *lower = &z[eighth - 1U - t];
        sulfur_complexf *first = &z[t];
        sulfur_complexf *last = &z[quarter - 1U - t];
        upper->re += in[2U * t];
        lower->im -= in[2U * t + 1U];
        first->im += in[quarter + 2U * t];
        last->re -= in[quarter + 2U * t + 1U];
        upper->im += in[2U * quarter + 2U * t];
        lower->re -= in[2U * quarter + 2U * t + 1U];
        first->re -= in[3U * quarter + 2U * t];
        last->im += in[3U * quarter + 2U * t + 1U];
    }
    for (uint64_t k = 0U; k < quarter; k++) {
        sulfur_complexf conjugated = multiply_conjugate(z[k], twiddle(k, length));
        z[k] = (sulfur_complexf){conjugated.re, -conjugated.im};
    }
    sulfur_math_fft_kernel_f32(z, z, quarter, sulfur_math_fft_log2(quarter), false);
    for (uint64_t k = 0U; k < quarter; k++) {
        sulfur_complexf value = multiply_conjugate((sulfur_complexf){z[k].re, -z[k].im}, twiddle(k, length));
        out[2U * k] = value.re;
        out[half - 1U - 2U * k] = value.im;
    }
    free(z);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sine_window_f32(uint64_t length, float *window)
{
    if (window == NULL || length == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint64_t index = 0U; index < length; index++) {
        window[index] = (float)sin(SULFUR_MATH_PI_F64 * ((double)index + 0.5) / (double)length);
    }
    return SULFUR_STATUS_SUCCESS;
}

static double bessel_i0(double x)
{
    double sum = 1.0;
    double term = 1.0;
    double quarter_square = 0.25 * x * x;
    for (uint32_t k = 1U; k < 200U; k++) {
        term *= quarter_square / ((double)k * (double)k);
        sum += term;
        if (term < sum * 1e-17) {
            break;
        }
    }
    return sum;
}

sulfur_status sulfur_kbd_window_f32(uint64_t length, float alpha, float *window)
{
    if (window == NULL || length < 2U || (length & 1U) != 0U || !(alpha >= 0.0f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t half = length / 2U;
    double beta = SULFUR_MATH_PI_F64 * (double)alpha;
    double total = 0.0;
    for (uint64_t index = 0U; index <= half; index++) {
        double ratio = 2.0 * (double)index / (double)half - 1.0;
        total += bessel_i0(beta * sqrt(1.0 - ratio * ratio));
    }
    double running = 0.0;
    for (uint64_t index = 0U; index < half; index++) {
        double ratio = 2.0 * (double)index / (double)half - 1.0;
        running += bessel_i0(beta * sqrt(1.0 - ratio * ratio));
        float value = (float)sqrt(running / total);
        window[index] = value;
        window[length - 1U - index] = value;
    }
    return SULFUR_STATUS_SUCCESS;
}
