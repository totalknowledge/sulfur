#include <sulfur/math/fft.h>
#include "../native_internal.h"

#include <math.h>
#include <stdint.h>

uint32_t sulfur_math_fft_log2(uint64_t n)
{
    uint32_t bits = 0U;
    while (n > 1U) {
        n >>= 1U;
        ++bits;
    }
    return bits;
}

void sulfur_math_fft_kernel_f64(const sulfur_complexd *in, sulfur_complexd *out,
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

void sulfur_math_fft_kernel_f32(const sulfur_complexf *in, sulfur_complexf *out,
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

static sulfur_status fft_native_validate(const void *in, const void *out, uint64_t length,
                                         uint64_t element_bytes, sulfur_fft_direction direction)
{
    if (in == NULL || out == NULL || length == 0U || (length & (length - 1U)) != 0U ||
        (direction != SULFUR_FFT_FORWARD && direction != SULFUR_FFT_INVERSE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(length, element_bytes, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return sulfur_math_ranges_partial_overlap(in, out, bytes) ? SULFUR_STATUS_INVALID_ARGUMENT
                                                              : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_fft_1d_native_f32(const sulfur_complexf *in, sulfur_complexf *out,
                                       uint64_t length, sulfur_fft_direction direction)
{
    const sulfur_status status = fft_native_validate(in, out, length, sizeof(*in), direction);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_math_fft_kernel_f32(in, out, length, sulfur_math_fft_log2(length),
                                   direction == SULFUR_FFT_INVERSE);
    }
    return status;
}

sulfur_status sulfur_fft_1d_native_f64(const sulfur_complexd *in, sulfur_complexd *out,
                                       uint64_t length, sulfur_fft_direction direction)
{
    const sulfur_status status = fft_native_validate(in, out, length, sizeof(*in), direction);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_math_fft_kernel_f64(in, out, length, sulfur_math_fft_log2(length),
                                   direction == SULFUR_FFT_INVERSE);
    }
    return status;
}
