#ifndef SULFUR_MATH_CONVOLUTION_H
#define SULFUR_MATH_CONVOLUTION_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

sulfur_status sulfur_gaussian_kernel_f32(uint32_t radius, float sigma, float *weights);
sulfur_status sulfur_gaussian_kernel_f64(uint32_t radius, double sigma, double *weights);

/*
 * 2D separable Gaussian convolution with clamp-to-edge boundary handling.
 *
 * Buffer aliasing contract:
 * - Distinct non-overlapping input and output buffers are supported directly.
 * - Identical input and output buffers (in == out) are supported safely; each
 *   pass reads from the complete immutable state of the previous pass.
 * - Partially overlapping input and output buffers (in != out with overlapping
 *   byte ranges) are rejected with SULFUR_STATUS_INVALID_ARGUMENT.
 */
sulfur_status sulfur_convolve_gaussian_2d_f32(sulfur_math_context *context,
                                              const float *in, float *out,
                                              uint32_t width, uint32_t height,
                                              uint32_t radius, float sigma, uint32_t passes);
sulfur_status sulfur_convolve_gaussian_2d_f64(sulfur_math_context *context,
                                              const double *in, double *out,
                                              uint32_t width, uint32_t height,
                                              uint32_t radius, double sigma, uint32_t passes);

/*
 * Windowed-sinc (Hamming window) FIR filter kernel design helpers.
 * normalized_cutoff must satisfy 0 < normalized_cutoff < 0.5 (cycles/sample).
 * Low-pass kernels are normalized to unit DC gain (taps >= 1).
 * High-pass kernels require taps >= 2 and use spectral inversion for odd taps
 * and spectral reversal for even taps, yielding zero DC gain and unit passband
 * gain at Nyquist.
 */
sulfur_status sulfur_fir_lowpass_f32(uint32_t taps, float normalized_cutoff, float *coeffs);
sulfur_status sulfur_fir_lowpass_f64(uint32_t taps, double normalized_cutoff, double *coeffs);
sulfur_status sulfur_fir_highpass_f32(uint32_t taps, float normalized_cutoff, float *coeffs);
sulfur_status sulfur_fir_highpass_f64(uint32_t taps, double normalized_cutoff, double *coeffs);

/*
 * Batched 1D causal FIR filter with zero-padding for n - k < 0:
 *   y[b, n] = sum_{k=0..tap_count-1, k<=n} coeffs[k] * x[b, n - k]
 *
 * Identical input and output buffers (in == out) are supported safely.
 * Partially overlapping in/out buffers or coeffs overlapping out are rejected
 * with SULFUR_STATUS_INVALID_ARGUMENT.
 */
sulfur_status sulfur_fir_filter_f32(sulfur_math_context *context,
                                    const float *in, float *out,
                                    uint64_t signal_length, uint32_t batch_count,
                                    const float *coeffs, uint32_t tap_count);
sulfur_status sulfur_fir_filter_f64(sulfur_math_context *context,
                                    const double *in, double *out,
                                    uint64_t signal_length, uint32_t batch_count,
                                    const double *coeffs, uint32_t tap_count);

typedef enum sulfur_dct_direction {
    SULFUR_DCT_FORWARD = 0,
    SULFUR_DCT_INVERSE = 1,
} sulfur_dct_direction;

/*
 * Orthonormal separable 2D block DCT-II (SULFUR_DCT_FORWARD) and DCT-III
 * (SULFUR_DCT_INVERSE) for block_size in {8, 16, 32}.
 * width and height must be positive multiples of block_size.
 * Identical input and output buffers (in == out) are supported safely;
 * partial overlaps are rejected with SULFUR_STATUS_INVALID_ARGUMENT.
 */
sulfur_status sulfur_dct2d_block_f32(sulfur_math_context *context,
                                     const float *in, float *out,
                                     uint32_t width, uint32_t height,
                                     uint32_t block_size,
                                     sulfur_dct_direction direction);
sulfur_status sulfur_dct2d_block_f64(sulfur_math_context *context,
                                     const double *in, double *out,
                                     uint32_t width, uint32_t height,
                                     uint32_t block_size,
                                     sulfur_dct_direction direction);

#ifdef __cplusplus
}
#endif

#endif
