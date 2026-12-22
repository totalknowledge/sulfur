#ifndef SULFUR_MATH_VECTOR_H
#define SULFUR_MATH_VECTOR_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_vec2f {
    float x;
    float y;
} sulfur_vec2f;

typedef struct sulfur_vec2d {
    double x;
    double y;
} sulfur_vec2d;

typedef struct sulfur_vec3f {
    float x;
    float y;
    float z;
} sulfur_vec3f;

typedef struct sulfur_vec3d {
    double x;
    double y;
    double z;
} sulfur_vec3d;

typedef struct sulfur_vec4f {
    float x;
    float y;
    float z;
    float w;
} sulfur_vec4f;

typedef struct sulfur_vec4d {
    double x;
    double y;
    double z;
    double w;
} sulfur_vec4d;

sulfur_vec2f sulfur_vec2f_make(float x, float y);
sulfur_vec2f sulfur_vec2f_add(sulfur_vec2f a, sulfur_vec2f b);
sulfur_vec2f sulfur_vec2f_sub(sulfur_vec2f a, sulfur_vec2f b);
sulfur_vec2f sulfur_vec2f_neg(sulfur_vec2f v);
sulfur_vec2f sulfur_vec2f_scale(sulfur_vec2f v, float s);
sulfur_status sulfur_vec2f_div_scalar(sulfur_vec2f v, float s, sulfur_vec2f *out);
sulfur_vec2f sulfur_vec2f_multiply(sulfur_vec2f a, sulfur_vec2f b);
sulfur_status sulfur_vec2f_div(sulfur_vec2f a, sulfur_vec2f b, sulfur_vec2f *out);
float sulfur_vec2f_dot(sulfur_vec2f a, sulfur_vec2f b);
float sulfur_vec2f_length_sq(sulfur_vec2f v);
float sulfur_vec2f_length(sulfur_vec2f v);
float sulfur_vec2f_distance_sq(sulfur_vec2f a, sulfur_vec2f b);
float sulfur_vec2f_distance(sulfur_vec2f a, sulfur_vec2f b);
sulfur_status sulfur_vec2f_normalize(sulfur_vec2f v, sulfur_vec2f *out);
sulfur_status sulfur_vec2f_project(sulfur_vec2f v, sulfur_vec2f onto, sulfur_vec2f *out);
sulfur_status sulfur_vec2f_reject(sulfur_vec2f v, sulfur_vec2f onto, sulfur_vec2f *out);
sulfur_vec2f sulfur_vec2f_lerp(sulfur_vec2f a, sulfur_vec2f b, float t);
sulfur_status sulfur_vec2f_angle(sulfur_vec2f a, sulfur_vec2f b, float *out);
bool sulfur_vec2f_approx_equal(sulfur_vec2f a, sulfur_vec2f b, float abs_tol, float rel_tol);

sulfur_vec2d sulfur_vec2d_make(double x, double y);
sulfur_vec2d sulfur_vec2d_add(sulfur_vec2d a, sulfur_vec2d b);
sulfur_vec2d sulfur_vec2d_sub(sulfur_vec2d a, sulfur_vec2d b);
sulfur_vec2d sulfur_vec2d_neg(sulfur_vec2d v);
sulfur_vec2d sulfur_vec2d_scale(sulfur_vec2d v, double s);
sulfur_status sulfur_vec2d_div_scalar(sulfur_vec2d v, double s, sulfur_vec2d *out);
sulfur_vec2d sulfur_vec2d_multiply(sulfur_vec2d a, sulfur_vec2d b);
sulfur_status sulfur_vec2d_div(sulfur_vec2d a, sulfur_vec2d b, sulfur_vec2d *out);
double sulfur_vec2d_dot(sulfur_vec2d a, sulfur_vec2d b);
double sulfur_vec2d_length_sq(sulfur_vec2d v);
double sulfur_vec2d_length(sulfur_vec2d v);
double sulfur_vec2d_distance_sq(sulfur_vec2d a, sulfur_vec2d b);
double sulfur_vec2d_distance(sulfur_vec2d a, sulfur_vec2d b);
sulfur_status sulfur_vec2d_normalize(sulfur_vec2d v, sulfur_vec2d *out);
sulfur_status sulfur_vec2d_project(sulfur_vec2d v, sulfur_vec2d onto, sulfur_vec2d *out);
sulfur_status sulfur_vec2d_reject(sulfur_vec2d v, sulfur_vec2d onto, sulfur_vec2d *out);
sulfur_vec2d sulfur_vec2d_lerp(sulfur_vec2d a, sulfur_vec2d b, double t);
sulfur_status sulfur_vec2d_angle(sulfur_vec2d a, sulfur_vec2d b, double *out);
bool sulfur_vec2d_approx_equal(sulfur_vec2d a, sulfur_vec2d b, double abs_tol, double rel_tol);

sulfur_vec3f sulfur_vec3f_make(float x, float y, float z);
sulfur_vec3f sulfur_vec3f_add(sulfur_vec3f a, sulfur_vec3f b);
sulfur_vec3f sulfur_vec3f_sub(sulfur_vec3f a, sulfur_vec3f b);
sulfur_vec3f sulfur_vec3f_neg(sulfur_vec3f v);
sulfur_vec3f sulfur_vec3f_scale(sulfur_vec3f v, float s);
sulfur_status sulfur_vec3f_div_scalar(sulfur_vec3f v, float s, sulfur_vec3f *out);
sulfur_vec3f sulfur_vec3f_multiply(sulfur_vec3f a, sulfur_vec3f b);
sulfur_status sulfur_vec3f_div(sulfur_vec3f a, sulfur_vec3f b, sulfur_vec3f *out);
float sulfur_vec3f_dot(sulfur_vec3f a, sulfur_vec3f b);
sulfur_vec3f sulfur_vec3f_cross(sulfur_vec3f a, sulfur_vec3f b);
float sulfur_vec3f_length_sq(sulfur_vec3f v);
float sulfur_vec3f_length(sulfur_vec3f v);
float sulfur_vec3f_distance_sq(sulfur_vec3f a, sulfur_vec3f b);
float sulfur_vec3f_distance(sulfur_vec3f a, sulfur_vec3f b);
sulfur_status sulfur_vec3f_normalize(sulfur_vec3f v, sulfur_vec3f *out);
sulfur_status sulfur_vec3f_project(sulfur_vec3f v, sulfur_vec3f onto, sulfur_vec3f *out);
sulfur_status sulfur_vec3f_reject(sulfur_vec3f v, sulfur_vec3f onto, sulfur_vec3f *out);
sulfur_vec3f sulfur_vec3f_lerp(sulfur_vec3f a, sulfur_vec3f b, float t);
sulfur_status sulfur_vec3f_angle(sulfur_vec3f a, sulfur_vec3f b, float *out);
bool sulfur_vec3f_approx_equal(sulfur_vec3f a, sulfur_vec3f b, float abs_tol, float rel_tol);

sulfur_vec3d sulfur_vec3d_make(double x, double y, double z);
sulfur_vec3d sulfur_vec3d_add(sulfur_vec3d a, sulfur_vec3d b);
sulfur_vec3d sulfur_vec3d_sub(sulfur_vec3d a, sulfur_vec3d b);
sulfur_vec3d sulfur_vec3d_neg(sulfur_vec3d v);
sulfur_vec3d sulfur_vec3d_scale(sulfur_vec3d v, double s);
sulfur_status sulfur_vec3d_div_scalar(sulfur_vec3d v, double s, sulfur_vec3d *out);
sulfur_vec3d sulfur_vec3d_multiply(sulfur_vec3d a, sulfur_vec3d b);
sulfur_status sulfur_vec3d_div(sulfur_vec3d a, sulfur_vec3d b, sulfur_vec3d *out);
double sulfur_vec3d_dot(sulfur_vec3d a, sulfur_vec3d b);
sulfur_vec3d sulfur_vec3d_cross(sulfur_vec3d a, sulfur_vec3d b);
double sulfur_vec3d_length_sq(sulfur_vec3d v);
double sulfur_vec3d_length(sulfur_vec3d v);
double sulfur_vec3d_distance_sq(sulfur_vec3d a, sulfur_vec3d b);
double sulfur_vec3d_distance(sulfur_vec3d a, sulfur_vec3d b);
sulfur_status sulfur_vec3d_normalize(sulfur_vec3d v, sulfur_vec3d *out);
sulfur_status sulfur_vec3d_project(sulfur_vec3d v, sulfur_vec3d onto, sulfur_vec3d *out);
sulfur_status sulfur_vec3d_reject(sulfur_vec3d v, sulfur_vec3d onto, sulfur_vec3d *out);
sulfur_vec3d sulfur_vec3d_lerp(sulfur_vec3d a, sulfur_vec3d b, double t);
sulfur_status sulfur_vec3d_angle(sulfur_vec3d a, sulfur_vec3d b, double *out);
bool sulfur_vec3d_approx_equal(sulfur_vec3d a, sulfur_vec3d b, double abs_tol, double rel_tol);

sulfur_vec4f sulfur_vec4f_make(float x, float y, float z, float w);
sulfur_vec4f sulfur_vec4f_add(sulfur_vec4f a, sulfur_vec4f b);
sulfur_vec4f sulfur_vec4f_sub(sulfur_vec4f a, sulfur_vec4f b);
sulfur_vec4f sulfur_vec4f_neg(sulfur_vec4f v);
sulfur_vec4f sulfur_vec4f_scale(sulfur_vec4f v, float s);
sulfur_status sulfur_vec4f_div_scalar(sulfur_vec4f v, float s, sulfur_vec4f *out);
sulfur_vec4f sulfur_vec4f_multiply(sulfur_vec4f a, sulfur_vec4f b);
sulfur_status sulfur_vec4f_div(sulfur_vec4f a, sulfur_vec4f b, sulfur_vec4f *out);
float sulfur_vec4f_dot(sulfur_vec4f a, sulfur_vec4f b);
float sulfur_vec4f_length_sq(sulfur_vec4f v);
float sulfur_vec4f_length(sulfur_vec4f v);
float sulfur_vec4f_distance_sq(sulfur_vec4f a, sulfur_vec4f b);
float sulfur_vec4f_distance(sulfur_vec4f a, sulfur_vec4f b);
sulfur_status sulfur_vec4f_normalize(sulfur_vec4f v, sulfur_vec4f *out);
sulfur_status sulfur_vec4f_project(sulfur_vec4f v, sulfur_vec4f onto, sulfur_vec4f *out);
sulfur_status sulfur_vec4f_reject(sulfur_vec4f v, sulfur_vec4f onto, sulfur_vec4f *out);
sulfur_vec4f sulfur_vec4f_lerp(sulfur_vec4f a, sulfur_vec4f b, float t);
sulfur_status sulfur_vec4f_angle(sulfur_vec4f a, sulfur_vec4f b, float *out);
bool sulfur_vec4f_approx_equal(sulfur_vec4f a, sulfur_vec4f b, float abs_tol, float rel_tol);

sulfur_vec4d sulfur_vec4d_make(double x, double y, double z, double w);
sulfur_vec4d sulfur_vec4d_add(sulfur_vec4d a, sulfur_vec4d b);
sulfur_vec4d sulfur_vec4d_sub(sulfur_vec4d a, sulfur_vec4d b);
sulfur_vec4d sulfur_vec4d_neg(sulfur_vec4d v);
sulfur_vec4d sulfur_vec4d_scale(sulfur_vec4d v, double s);
sulfur_status sulfur_vec4d_div_scalar(sulfur_vec4d v, double s, sulfur_vec4d *out);
sulfur_vec4d sulfur_vec4d_multiply(sulfur_vec4d a, sulfur_vec4d b);
sulfur_status sulfur_vec4d_div(sulfur_vec4d a, sulfur_vec4d b, sulfur_vec4d *out);
double sulfur_vec4d_dot(sulfur_vec4d a, sulfur_vec4d b);
double sulfur_vec4d_length_sq(sulfur_vec4d v);
double sulfur_vec4d_length(sulfur_vec4d v);
double sulfur_vec4d_distance_sq(sulfur_vec4d a, sulfur_vec4d b);
double sulfur_vec4d_distance(sulfur_vec4d a, sulfur_vec4d b);
sulfur_status sulfur_vec4d_normalize(sulfur_vec4d v, sulfur_vec4d *out);
sulfur_status sulfur_vec4d_project(sulfur_vec4d v, sulfur_vec4d onto, sulfur_vec4d *out);
sulfur_status sulfur_vec4d_reject(sulfur_vec4d v, sulfur_vec4d onto, sulfur_vec4d *out);
sulfur_vec4d sulfur_vec4d_lerp(sulfur_vec4d a, sulfur_vec4d b, double t);
sulfur_status sulfur_vec4d_angle(sulfur_vec4d a, sulfur_vec4d b, double *out);
bool sulfur_vec4d_approx_equal(sulfur_vec4d a, sulfur_vec4d b, double abs_tol, double rel_tol);

sulfur_status sulfur_vec3f_array_add(sulfur_math_context *context, const sulfur_vec3f *a,
                                     const sulfur_vec3f *b, sulfur_vec3f *out, uint64_t count);
sulfur_status sulfur_vec3d_array_add(sulfur_math_context *context, const sulfur_vec3d *a,
                                     const sulfur_vec3d *b, sulfur_vec3d *out, uint64_t count);
sulfur_status sulfur_vec3f_array_sub(sulfur_math_context *context, const sulfur_vec3f *a,
                                     const sulfur_vec3f *b, sulfur_vec3f *out, uint64_t count);
sulfur_status sulfur_vec3d_array_sub(sulfur_math_context *context, const sulfur_vec3d *a,
                                     const sulfur_vec3d *b, sulfur_vec3d *out, uint64_t count);
sulfur_status sulfur_vec3f_array_scale(sulfur_math_context *context, const sulfur_vec3f *in,
                                       float scalar, sulfur_vec3f *out, uint64_t count);
sulfur_status sulfur_vec3d_array_scale(sulfur_math_context *context, const sulfur_vec3d *in,
                                       double scalar, sulfur_vec3d *out, uint64_t count);
sulfur_status sulfur_vec3f_array_normalize(sulfur_math_context *context, const sulfur_vec3f *in,
                                           sulfur_vec3f *out, uint64_t count);
sulfur_status sulfur_vec3d_array_normalize(sulfur_math_context *context, const sulfur_vec3d *in,
                                           sulfur_vec3d *out, uint64_t count);
sulfur_status sulfur_vec3f_array_dot(sulfur_math_context *context, const sulfur_vec3f *a,
                                     const sulfur_vec3f *b, float *out, uint64_t count);
sulfur_status sulfur_vec3d_array_dot(sulfur_math_context *context, const sulfur_vec3d *a,
                                     const sulfur_vec3d *b, double *out, uint64_t count);
sulfur_status sulfur_vec3f_array_cross(sulfur_math_context *context, const sulfur_vec3f *a,
                                       const sulfur_vec3f *b, sulfur_vec3f *out, uint64_t count);
sulfur_status sulfur_vec3d_array_cross(sulfur_math_context *context, const sulfur_vec3d *a,
                                       const sulfur_vec3d *b, sulfur_vec3d *out, uint64_t count);
sulfur_status sulfur_vec3f_array_length(sulfur_math_context *context, const sulfur_vec3f *in,
                                        float *out, uint64_t count);
sulfur_status sulfur_vec3d_array_length(sulfur_math_context *context, const sulfur_vec3d *in,
                                        double *out, uint64_t count);
sulfur_status sulfur_vec3f_array_lerp(sulfur_math_context *context, const sulfur_vec3f *a,
                                      const sulfur_vec3f *b, float t, sulfur_vec3f *out,
                                      uint64_t count);
sulfur_status sulfur_vec3d_array_lerp(sulfur_math_context *context, const sulfur_vec3d *a,
                                      const sulfur_vec3d *b, double t, sulfur_vec3d *out,
                                      uint64_t count);

#ifdef __cplusplus
}
#endif

#endif
