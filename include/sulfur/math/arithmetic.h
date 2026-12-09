#ifndef SULFUR_MATH_ARITHMETIC_H
#define SULFUR_MATH_ARITHMETIC_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SULFUR_MATH_PI_F32 3.14159265358979323846f
#define SULFUR_MATH_PI_F64 3.14159265358979323846

double sulfur_random_uniform_f64(uint64_t *state);

float sulfur_math_abs_f32(float value);
double sulfur_math_abs_f64(double value);
float sulfur_math_min_f32(float a, float b);
double sulfur_math_min_f64(double a, double b);
float sulfur_math_max_f32(float a, float b);
double sulfur_math_max_f64(double a, double b);
float sulfur_math_clamp_f32(float value, float low, float high);
double sulfur_math_clamp_f64(double value, double low, double high);
float sulfur_math_lerp_f32(float a, float b, float t);
double sulfur_math_lerp_f64(double a, double b, double t);
void sulfur_math_hermite_weights_f64(double t, double weights[4]);
bool sulfur_math_approx_equal_f32(float a, float b, float abs_tol, float rel_tol);
bool sulfur_math_approx_equal_f64(double a, double b, double abs_tol, double rel_tol);
float sulfur_math_deg_to_rad_f32(float degrees);
double sulfur_math_deg_to_rad_f64(double degrees);
float sulfur_math_rad_to_deg_f32(float radians);
double sulfur_math_rad_to_deg_f64(double radians);
float sulfur_math_wrap_angle_f32(float radians);
double sulfur_math_wrap_angle_f64(double radians);

int32_t sulfur_math_min_i32(int32_t a, int32_t b);
int32_t sulfur_math_max_i32(int32_t a, int32_t b);
int32_t sulfur_math_clamp_i32(int32_t value, int32_t low, int32_t high);
sulfur_status sulfur_math_abs_i32(int32_t value, int32_t *out);

uint32_t sulfur_math_min_u32(uint32_t a, uint32_t b);
uint32_t sulfur_math_max_u32(uint32_t a, uint32_t b);
uint32_t sulfur_math_clamp_u32(uint32_t value, uint32_t low, uint32_t high);

int64_t sulfur_math_min_i64(int64_t a, int64_t b);
int64_t sulfur_math_max_i64(int64_t a, int64_t b);
int64_t sulfur_math_clamp_i64(int64_t value, int64_t low, int64_t high);
sulfur_status sulfur_math_abs_i64(int64_t value, int64_t *out);

uint64_t sulfur_math_min_u64(uint64_t a, uint64_t b);
uint64_t sulfur_math_max_u64(uint64_t a, uint64_t b);
uint64_t sulfur_math_clamp_u64(uint64_t value, uint64_t low, uint64_t high);

sulfur_status sulfur_array_add_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count);
sulfur_status sulfur_array_add_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count);
sulfur_status sulfur_array_sub_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count);
sulfur_status sulfur_array_sub_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count);
sulfur_status sulfur_array_mul_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count);
sulfur_status sulfur_array_mul_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count);
sulfur_status sulfur_array_div_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count);
sulfur_status sulfur_array_div_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count);
sulfur_status sulfur_array_neg_f32(sulfur_math_context *context, const float *in, float *out,
                                   uint64_t count);
sulfur_status sulfur_array_neg_f64(sulfur_math_context *context, const double *in, double *out,
                                   uint64_t count);
sulfur_status sulfur_array_abs_f32(sulfur_math_context *context, const float *in, float *out,
                                   uint64_t count);
sulfur_status sulfur_array_abs_f64(sulfur_math_context *context, const double *in, double *out,
                                   uint64_t count);
sulfur_status sulfur_array_min_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count);
sulfur_status sulfur_array_min_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count);
sulfur_status sulfur_array_max_f32(sulfur_math_context *context, const float *a, const float *b,
                                   float *out, uint64_t count);
sulfur_status sulfur_array_max_f64(sulfur_math_context *context, const double *a, const double *b,
                                   double *out, uint64_t count);
sulfur_status sulfur_array_scale_f32(sulfur_math_context *context, const float *in, float scalar,
                                     float *out, uint64_t count);
sulfur_status sulfur_array_scale_f64(sulfur_math_context *context, const double *in, double scalar,
                                     double *out, uint64_t count);
sulfur_status sulfur_array_add_scalar_f32(sulfur_math_context *context, const float *in,
                                          float scalar, float *out, uint64_t count);
sulfur_status sulfur_array_add_scalar_f64(sulfur_math_context *context, const double *in,
                                          double scalar, double *out, uint64_t count);
sulfur_status sulfur_array_scalar_div_f32(sulfur_math_context *context, float scalar,
                                          const float *in, float *out, uint64_t count);
sulfur_status sulfur_array_scalar_div_f64(sulfur_math_context *context, double scalar,
                                          const double *in, double *out, uint64_t count);
sulfur_status sulfur_array_clamp_f32(sulfur_math_context *context, const float *in, float low,
                                     float high, float *out, uint64_t count);
sulfur_status sulfur_array_clamp_f64(sulfur_math_context *context, const double *in, double low,
                                     double high, double *out, uint64_t count);
sulfur_status sulfur_array_lerp_f32(sulfur_math_context *context, const float *a, const float *b,
                                    float t, float *out, uint64_t count);
sulfur_status sulfur_array_lerp_f64(sulfur_math_context *context, const double *a, const double *b,
                                    double t, double *out, uint64_t count);

sulfur_status sulfur_array_add_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count);
sulfur_status sulfur_array_sub_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count);
sulfur_status sulfur_array_mul_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count);
sulfur_status sulfur_array_div_i32(sulfur_math_context *context, const int32_t *a, const int32_t *b,
                                   int32_t *out, uint64_t count);
sulfur_status sulfur_array_add_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count);
sulfur_status sulfur_array_sub_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count);
sulfur_status sulfur_array_mul_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count);
sulfur_status sulfur_array_div_u32(sulfur_math_context *context, const uint32_t *a,
                                   const uint32_t *b, uint32_t *out, uint64_t count);
sulfur_status sulfur_array_add_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count);
sulfur_status sulfur_array_sub_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count);
sulfur_status sulfur_array_mul_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count);
sulfur_status sulfur_array_div_i64(sulfur_math_context *context, const int64_t *a, const int64_t *b,
                                   int64_t *out, uint64_t count);
sulfur_status sulfur_array_add_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count);
sulfur_status sulfur_array_sub_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count);
sulfur_status sulfur_array_mul_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count);
sulfur_status sulfur_array_div_u64(sulfur_math_context *context, const uint64_t *a,
                                   const uint64_t *b, uint64_t *out, uint64_t count);

#ifdef __cplusplus
}
#endif

#endif
