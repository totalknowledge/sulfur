#ifndef SULFUR_MATH_FFT_H
#define SULFUR_MATH_FFT_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_complexf {
    float re;
    float im;
} sulfur_complexf;

typedef struct sulfur_complexd {
    double re;
    double im;
} sulfur_complexd;

typedef enum sulfur_fft_direction {
    SULFUR_FFT_FORWARD = 0,
    SULFUR_FFT_INVERSE = 1,
} sulfur_fft_direction;

/* Batched 1D power-of-two complex FFT (length >= 1, power of two; batch_count >= 1).
 * Forward computes X[k] = sum_{j=0}^{N-1} x[j] * exp(-2*pi*i*j*k/N).
 * Inverse computes x[j] = (1/N) * sum_{k=0}^{N-1} X[k] * exp(+2*pi*i*j*k/N).
 * In-place execution (in == out) is permitted; partial overlaps are rejected. */
sulfur_status sulfur_fft_1d_f32(sulfur_math_context *context,
                                const sulfur_complexf *in,
                                sulfur_complexf *out,
                                uint64_t length,
                                uint64_t batch_count,
                                sulfur_fft_direction direction);

sulfur_status sulfur_fft_1d_f64(sulfur_math_context *context,
                                const sulfur_complexd *in,
                                sulfur_complexd *out,
                                uint64_t length,
                                uint64_t batch_count,
                                sulfur_fft_direction direction);

sulfur_status sulfur_fft_1d_native_f32(const sulfur_complexf *in,
                                       sulfur_complexf *out,
                                       uint64_t length,
                                       sulfur_fft_direction direction);

sulfur_status sulfur_fft_1d_native_f64(const sulfur_complexd *in,
                                       sulfur_complexd *out,
                                       uint64_t length,
                                       sulfur_fft_direction direction);

sulfur_status sulfur_mdct_native_f32(const float *in, float *out, uint64_t length);
sulfur_status sulfur_imdct_native_f32(const float *in, float *out, uint64_t length);
sulfur_status sulfur_sine_window_f32(uint64_t length, float *window);
sulfur_status sulfur_kbd_window_f32(uint64_t length, float alpha, float *window);

#ifdef __cplusplus
}
#endif

#endif
