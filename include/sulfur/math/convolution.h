#ifndef SULFUR_MATH_CONVOLUTION_H
#define SULFUR_MATH_CONVOLUTION_H

#include <sulfur/math.h>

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

#ifdef __cplusplus
}
#endif

#endif
