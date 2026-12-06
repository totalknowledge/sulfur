#ifndef SULFUR_MATH_CONVOLUTION_H
#define SULFUR_MATH_CONVOLUTION_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

sulfur_status sulfur_gaussian_kernel_f32(uint32_t radius, float sigma, float *weights);
sulfur_status sulfur_gaussian_kernel_f64(uint32_t radius, double sigma, double *weights);

sulfur_status sulfur_convolve_gaussian_2d_f32(sulfur_math_context *context,
                                              const float *in, float *out,
                                              uint32_t width, uint32_t height,
                                              uint32_t radius, float sigma, uint32_t passes);
sulfur_status sulfur_convolve_gaussian_2d_f64(sulfur_math_context *context,
                                              const double *in, double *out,
                                              uint32_t width, uint32_t height,
                                              uint32_t radius, double sigma, uint32_t passes);

sulfur_status sulfur_fir_lowpass_f32(uint32_t taps, float normalized_cutoff, float *coeffs);
sulfur_status sulfur_fir_lowpass_f64(uint32_t taps, double normalized_cutoff, double *coeffs);
sulfur_status sulfur_fir_highpass_f32(uint32_t taps, float normalized_cutoff, float *coeffs);
sulfur_status sulfur_fir_highpass_f64(uint32_t taps, double normalized_cutoff, double *coeffs);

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
