#ifndef SULFUR_MATH_REDUCTION_H
#define SULFUR_MATH_REDUCTION_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

sulfur_status sulfur_reduce_sum_f32(sulfur_math_context *context, const float *values,
                                    uint64_t count, float *out);
sulfur_status sulfur_reduce_sum_f64(sulfur_math_context *context, const double *values,
                                    uint64_t count, double *out);
sulfur_status sulfur_reduce_product_f32(sulfur_math_context *context, const float *values,
                                        uint64_t count, float *out);
sulfur_status sulfur_reduce_product_f64(sulfur_math_context *context, const double *values,
                                        uint64_t count, double *out);
sulfur_status sulfur_reduce_min_f32(sulfur_math_context *context, const float *values,
                                    uint64_t count, float *out);
sulfur_status sulfur_reduce_min_f64(sulfur_math_context *context, const double *values,
                                    uint64_t count, double *out);
sulfur_status sulfur_reduce_max_f32(sulfur_math_context *context, const float *values,
                                    uint64_t count, float *out);
sulfur_status sulfur_reduce_max_f64(sulfur_math_context *context, const double *values,
                                    uint64_t count, double *out);
sulfur_status sulfur_reduce_mean_f32(sulfur_math_context *context, const float *values,
                                     uint64_t count, float *out);
sulfur_status sulfur_reduce_mean_f64(sulfur_math_context *context, const double *values,
                                     uint64_t count, double *out);
sulfur_status sulfur_reduce_dot_f32(sulfur_math_context *context, const float *a, const float *b,
                                    uint64_t count, float *out);
sulfur_status sulfur_reduce_dot_f64(sulfur_math_context *context, const double *a, const double *b,
                                    uint64_t count, double *out);

sulfur_status sulfur_reduce_sum_i32(sulfur_math_context *context, const int32_t *values,
                                    uint64_t count, int32_t *out);
sulfur_status sulfur_reduce_min_i32(sulfur_math_context *context, const int32_t *values,
                                    uint64_t count, int32_t *out);
sulfur_status sulfur_reduce_max_i32(sulfur_math_context *context, const int32_t *values,
                                    uint64_t count, int32_t *out);
sulfur_status sulfur_reduce_sum_u32(sulfur_math_context *context, const uint32_t *values,
                                    uint64_t count, uint32_t *out);
sulfur_status sulfur_reduce_min_u32(sulfur_math_context *context, const uint32_t *values,
                                    uint64_t count, uint32_t *out);
sulfur_status sulfur_reduce_max_u32(sulfur_math_context *context, const uint32_t *values,
                                    uint64_t count, uint32_t *out);
sulfur_status sulfur_reduce_sum_i64(sulfur_math_context *context, const int64_t *values,
                                    uint64_t count, int64_t *out);
sulfur_status sulfur_reduce_min_i64(sulfur_math_context *context, const int64_t *values,
                                    uint64_t count, int64_t *out);
sulfur_status sulfur_reduce_max_i64(sulfur_math_context *context, const int64_t *values,
                                    uint64_t count, int64_t *out);
sulfur_status sulfur_reduce_sum_u64(sulfur_math_context *context, const uint64_t *values,
                                    uint64_t count, uint64_t *out);
sulfur_status sulfur_reduce_min_u64(sulfur_math_context *context, const uint64_t *values,
                                    uint64_t count, uint64_t *out);
sulfur_status sulfur_reduce_max_u64(sulfur_math_context *context, const uint64_t *values,
                                    uint64_t count, uint64_t *out);

typedef enum sulfur_math_integrand {
    SULFUR_MATH_INTEGRAND_PI_RATIONAL = 0,
} sulfur_math_integrand;

sulfur_status sulfur_reduce_integrate_midpoint_f32(sulfur_math_context *context,
                                                   sulfur_math_integrand integrand,
                                                   float a, float b, uint64_t intervals,
                                                   float *out);
sulfur_status sulfur_reduce_integrate_midpoint_f64(sulfur_math_context *context,
                                                   sulfur_math_integrand integrand,
                                                   double a, double b, uint64_t intervals,
                                                   double *out);

#ifdef __cplusplus
}
#endif

#endif
