#ifdef SULFUR_CURVES_ONLY
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/vector.h>
#include <math.h>
#include <stddef.h>
#else
#include "math/math_internal.h"

#include <math.h>
#include <stddef.h>

#include "src/math/vector/vector_op_fp32.inc"
#include "src/math/vector/vector_op_fp64.inc"

enum {
    VEC3_OP_ADD = 0U,
    VEC3_OP_SUB = 1U,
    VEC3_OP_SCALE = 2U,
    VEC3_OP_NORMALIZE = 3U,
    VEC3_OP_DOT = 4U,
    VEC3_OP_CROSS = 5U,
    VEC3_OP_LENGTH = 6U,
    VEC3_OP_LERP = 7U,
};

typedef struct vector_push_f32 {
    uint32_t count;
    uint32_t opcode;
    float param;
    float pad;
} vector_push_f32;

typedef struct vector_push_f64 {
    uint32_t count;
    uint32_t opcode;
    double param;
    double pad;
} vector_push_f64;

typedef struct vector_dispatch_state {
    uint32_t opcode;
    bool fp64;
    double param;
} vector_dispatch_state;
#endif

#ifdef SULFUR_CURVES_ONLY
sulfur_vec2f sulfur_vec2f_make(float x, float y) { return (sulfur_vec2f){x, y}; }
sulfur_vec2f sulfur_vec2f_add(sulfur_vec2f a, sulfur_vec2f b) { return (sulfur_vec2f){a.x + b.x, a.y + b.y}; }
sulfur_vec2f sulfur_vec2f_sub(sulfur_vec2f a, sulfur_vec2f b) { return (sulfur_vec2f){a.x - b.x, a.y - b.y}; }
sulfur_vec2f sulfur_vec2f_neg(sulfur_vec2f v) { return (sulfur_vec2f){-v.x, -v.y}; }
sulfur_vec2f sulfur_vec2f_scale(sulfur_vec2f v, float s) { return (sulfur_vec2f){v.x * s, v.y * s}; }

sulfur_status sulfur_vec2f_div_scalar(sulfur_vec2f v, float s, sulfur_vec2f *out)
{
    if (out == NULL || s == 0.0f || !isfinite(s)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec2f){v.x / s, v.y / s};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec2f sulfur_vec2f_mul(sulfur_vec2f a, sulfur_vec2f b) { return (sulfur_vec2f){a.x * b.x, a.y * b.y}; }

sulfur_status sulfur_vec2f_div(sulfur_vec2f a, sulfur_vec2f b, sulfur_vec2f *out)
{
    if (out == NULL || b.x == 0.0f || b.y == 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec2f){a.x / b.x, a.y / b.y};
    return SULFUR_STATUS_SUCCESS;
}

float sulfur_vec2f_dot(sulfur_vec2f a, sulfur_vec2f b) { return a.x * b.x + a.y * b.y; }
float sulfur_vec2f_length_sq(sulfur_vec2f v) { return v.x * v.x + v.y * v.y; }
float sulfur_vec2f_length(sulfur_vec2f v) { return sqrtf(v.x * v.x + v.y * v.y); }
float sulfur_vec2f_distance_sq(sulfur_vec2f a, sulfur_vec2f b) { return sulfur_vec2f_length_sq(sulfur_vec2f_sub(a, b)); }
float sulfur_vec2f_distance(sulfur_vec2f a, sulfur_vec2f b) { return sulfur_vec2f_length(sulfur_vec2f_sub(a, b)); }

sulfur_status sulfur_vec2f_normalize(sulfur_vec2f v, sulfur_vec2f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float len = sulfur_vec2f_length(v);
    if (!(len > 0.0f) || !isfinite(len)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec2f){v.x / len, v.y / len};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec2f_project(sulfur_vec2f v, sulfur_vec2f onto, sulfur_vec2f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float denom = sulfur_vec2f_length_sq(onto);
    if (!(denom > 0.0f) || !isfinite(denom)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = sulfur_vec2f_scale(onto, sulfur_vec2f_dot(v, onto) / denom);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec2f_reject(sulfur_vec2f v, sulfur_vec2f onto, sulfur_vec2f *out)
{
    sulfur_vec2f proj;
    const sulfur_status status = sulfur_vec2f_project(v, onto, &proj);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *out = sulfur_vec2f_sub(v, proj);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec2f sulfur_vec2f_lerp(sulfur_vec2f a, sulfur_vec2f b, float t)
{
    return (sulfur_vec2f){a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}

sulfur_status sulfur_vec2f_angle(sulfur_vec2f a, sulfur_vec2f b, float *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float la = sulfur_vec2f_length(a);
    const float lb = sulfur_vec2f_length(b);
    if (!(la > 0.0f) || !(lb > 0.0f) || !isfinite(la) || !isfinite(lb)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float cos_val = sulfur_math_clamp_f32(sulfur_vec2f_dot(a, b) / (la * lb), -1.0f, 1.0f);
    *out = acosf(cos_val);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_vec2f_approx_equal(sulfur_vec2f a, sulfur_vec2f b, float abs_tol, float rel_tol)
{
    return sulfur_math_approx_equal_f32(a.x, b.x, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f32(a.y, b.y, abs_tol, rel_tol);
}

sulfur_vec2d sulfur_vec2d_make(double x, double y) { return (sulfur_vec2d){x, y}; }
sulfur_vec2d sulfur_vec2d_add(sulfur_vec2d a, sulfur_vec2d b) { return (sulfur_vec2d){a.x + b.x, a.y + b.y}; }
sulfur_vec2d sulfur_vec2d_sub(sulfur_vec2d a, sulfur_vec2d b) { return (sulfur_vec2d){a.x - b.x, a.y - b.y}; }
sulfur_vec2d sulfur_vec2d_neg(sulfur_vec2d v) { return (sulfur_vec2d){-v.x, -v.y}; }
sulfur_vec2d sulfur_vec2d_scale(sulfur_vec2d v, double s) { return (sulfur_vec2d){v.x * s, v.y * s}; }

sulfur_status sulfur_vec2d_div_scalar(sulfur_vec2d v, double s, sulfur_vec2d *out)
{
    if (out == NULL || s == 0.0 || !isfinite(s)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec2d){v.x / s, v.y / s};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec2d sulfur_vec2d_mul(sulfur_vec2d a, sulfur_vec2d b) { return (sulfur_vec2d){a.x * b.x, a.y * b.y}; }

sulfur_status sulfur_vec2d_div(sulfur_vec2d a, sulfur_vec2d b, sulfur_vec2d *out)
{
    if (out == NULL || b.x == 0.0 || b.y == 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec2d){a.x / b.x, a.y / b.y};
    return SULFUR_STATUS_SUCCESS;
}

double sulfur_vec2d_dot(sulfur_vec2d a, sulfur_vec2d b) { return a.x * b.x + a.y * b.y; }
double sulfur_vec2d_length_sq(sulfur_vec2d v) { return v.x * v.x + v.y * v.y; }
double sulfur_vec2d_length(sulfur_vec2d v) { return sqrt(v.x * v.x + v.y * v.y); }
double sulfur_vec2d_distance_sq(sulfur_vec2d a, sulfur_vec2d b) { return sulfur_vec2d_length_sq(sulfur_vec2d_sub(a, b)); }
double sulfur_vec2d_distance(sulfur_vec2d a, sulfur_vec2d b) { return sulfur_vec2d_length(sulfur_vec2d_sub(a, b)); }

sulfur_status sulfur_vec2d_normalize(sulfur_vec2d v, sulfur_vec2d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double len = sulfur_vec2d_length(v);
    if (!(len > 0.0) || !isfinite(len)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec2d){v.x / len, v.y / len};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec2d_project(sulfur_vec2d v, sulfur_vec2d onto, sulfur_vec2d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double denom = sulfur_vec2d_length_sq(onto);
    if (!(denom > 0.0) || !isfinite(denom)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = sulfur_vec2d_scale(onto, sulfur_vec2d_dot(v, onto) / denom);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec2d_reject(sulfur_vec2d v, sulfur_vec2d onto, sulfur_vec2d *out)
{
    sulfur_vec2d proj;
    const sulfur_status status = sulfur_vec2d_project(v, onto, &proj);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *out = sulfur_vec2d_sub(v, proj);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec2d sulfur_vec2d_lerp(sulfur_vec2d a, sulfur_vec2d b, double t)
{
    return (sulfur_vec2d){a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}

sulfur_status sulfur_vec2d_angle(sulfur_vec2d a, sulfur_vec2d b, double *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double la = sulfur_vec2d_length(a);
    const double lb = sulfur_vec2d_length(b);
    if (!(la > 0.0) || !(lb > 0.0) || !isfinite(la) || !isfinite(lb)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double cos_val = sulfur_math_clamp_f64(sulfur_vec2d_dot(a, b) / (la * lb), -1.0, 1.0);
    *out = acos(cos_val);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_vec2d_approx_equal(sulfur_vec2d a, sulfur_vec2d b, double abs_tol, double rel_tol)
{
    return sulfur_math_approx_equal_f64(a.x, b.x, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f64(a.y, b.y, abs_tol, rel_tol);
}

sulfur_vec3f sulfur_vec3f_make(float x, float y, float z) { return (sulfur_vec3f){x, y, z}; }
sulfur_vec3f sulfur_vec3f_add(sulfur_vec3f a, sulfur_vec3f b) { return (sulfur_vec3f){a.x + b.x, a.y + b.y, a.z + b.z}; }
sulfur_vec3f sulfur_vec3f_sub(sulfur_vec3f a, sulfur_vec3f b) { return (sulfur_vec3f){a.x - b.x, a.y - b.y, a.z - b.z}; }
sulfur_vec3f sulfur_vec3f_neg(sulfur_vec3f v) { return (sulfur_vec3f){-v.x, -v.y, -v.z}; }
sulfur_vec3f sulfur_vec3f_scale(sulfur_vec3f v, float s) { return (sulfur_vec3f){v.x * s, v.y * s, v.z * s}; }

sulfur_status sulfur_vec3f_div_scalar(sulfur_vec3f v, float s, sulfur_vec3f *out)
{
    if (out == NULL || s == 0.0f || !isfinite(s)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec3f){v.x / s, v.y / s, v.z / s};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec3f sulfur_vec3f_mul(sulfur_vec3f a, sulfur_vec3f b) { return (sulfur_vec3f){a.x * b.x, a.y * b.y, a.z * b.z}; }

sulfur_status sulfur_vec3f_div(sulfur_vec3f a, sulfur_vec3f b, sulfur_vec3f *out)
{
    if (out == NULL || b.x == 0.0f || b.y == 0.0f || b.z == 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec3f){a.x / b.x, a.y / b.y, a.z / b.z};
    return SULFUR_STATUS_SUCCESS;
}

float sulfur_vec3f_dot(sulfur_vec3f a, sulfur_vec3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

sulfur_vec3f sulfur_vec3f_cross(sulfur_vec3f a, sulfur_vec3f b)
{
    return (sulfur_vec3f){
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

float sulfur_vec3f_length_sq(sulfur_vec3f v) { return v.x * v.x + v.y * v.y + v.z * v.z; }
float sulfur_vec3f_length(sulfur_vec3f v) { return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z); }
float sulfur_vec3f_distance_sq(sulfur_vec3f a, sulfur_vec3f b) { return sulfur_vec3f_length_sq(sulfur_vec3f_sub(a, b)); }
float sulfur_vec3f_distance(sulfur_vec3f a, sulfur_vec3f b) { return sulfur_vec3f_length(sulfur_vec3f_sub(a, b)); }

sulfur_status sulfur_vec3f_normalize(sulfur_vec3f v, sulfur_vec3f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float len = sulfur_vec3f_length(v);
    if (!(len > 0.0f) || !isfinite(len)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec3f){v.x / len, v.y / len, v.z / len};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec3f_project(sulfur_vec3f v, sulfur_vec3f onto, sulfur_vec3f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float denom = sulfur_vec3f_length_sq(onto);
    if (!(denom > 0.0f) || !isfinite(denom)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = sulfur_vec3f_scale(onto, sulfur_vec3f_dot(v, onto) / denom);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec3f_reject(sulfur_vec3f v, sulfur_vec3f onto, sulfur_vec3f *out)
{
    sulfur_vec3f proj;
    const sulfur_status status = sulfur_vec3f_project(v, onto, &proj);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *out = sulfur_vec3f_sub(v, proj);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec3f sulfur_vec3f_lerp(sulfur_vec3f a, sulfur_vec3f b, float t)
{
    return (sulfur_vec3f){
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
    };
}

sulfur_status sulfur_vec3f_angle(sulfur_vec3f a, sulfur_vec3f b, float *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float la = sulfur_vec3f_length(a);
    const float lb = sulfur_vec3f_length(b);
    if (!(la > 0.0f) || !(lb > 0.0f) || !isfinite(la) || !isfinite(lb)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float cos_val = sulfur_math_clamp_f32(sulfur_vec3f_dot(a, b) / (la * lb), -1.0f, 1.0f);
    *out = acosf(cos_val);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_vec3f_approx_equal(sulfur_vec3f a, sulfur_vec3f b, float abs_tol, float rel_tol)
{
    return sulfur_math_approx_equal_f32(a.x, b.x, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f32(a.y, b.y, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f32(a.z, b.z, abs_tol, rel_tol);
}

sulfur_vec3d sulfur_vec3d_make(double x, double y, double z) { return (sulfur_vec3d){x, y, z}; }
sulfur_vec3d sulfur_vec3d_add(sulfur_vec3d a, sulfur_vec3d b) { return (sulfur_vec3d){a.x + b.x, a.y + b.y, a.z + b.z}; }
sulfur_vec3d sulfur_vec3d_sub(sulfur_vec3d a, sulfur_vec3d b) { return (sulfur_vec3d){a.x - b.x, a.y - b.y, a.z - b.z}; }
sulfur_vec3d sulfur_vec3d_neg(sulfur_vec3d v) { return (sulfur_vec3d){-v.x, -v.y, -v.z}; }
sulfur_vec3d sulfur_vec3d_scale(sulfur_vec3d v, double s) { return (sulfur_vec3d){v.x * s, v.y * s, v.z * s}; }

sulfur_status sulfur_vec3d_div_scalar(sulfur_vec3d v, double s, sulfur_vec3d *out)
{
    if (out == NULL || s == 0.0 || !isfinite(s)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec3d){v.x / s, v.y / s, v.z / s};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec3d sulfur_vec3d_mul(sulfur_vec3d a, sulfur_vec3d b) { return (sulfur_vec3d){a.x * b.x, a.y * b.y, a.z * b.z}; }

sulfur_status sulfur_vec3d_div(sulfur_vec3d a, sulfur_vec3d b, sulfur_vec3d *out)
{
    if (out == NULL || b.x == 0.0 || b.y == 0.0 || b.z == 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec3d){a.x / b.x, a.y / b.y, a.z / b.z};
    return SULFUR_STATUS_SUCCESS;
}

double sulfur_vec3d_dot(sulfur_vec3d a, sulfur_vec3d b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

sulfur_vec3d sulfur_vec3d_cross(sulfur_vec3d a, sulfur_vec3d b)
{
    return (sulfur_vec3d){
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

double sulfur_vec3d_length_sq(sulfur_vec3d v) { return v.x * v.x + v.y * v.y + v.z * v.z; }
double sulfur_vec3d_length(sulfur_vec3d v) { return sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
double sulfur_vec3d_distance_sq(sulfur_vec3d a, sulfur_vec3d b) { return sulfur_vec3d_length_sq(sulfur_vec3d_sub(a, b)); }
double sulfur_vec3d_distance(sulfur_vec3d a, sulfur_vec3d b) { return sulfur_vec3d_length(sulfur_vec3d_sub(a, b)); }

sulfur_status sulfur_vec3d_normalize(sulfur_vec3d v, sulfur_vec3d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double len = sulfur_vec3d_length(v);
    if (!(len > 0.0) || !isfinite(len)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec3d){v.x / len, v.y / len, v.z / len};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec3d_project(sulfur_vec3d v, sulfur_vec3d onto, sulfur_vec3d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double denom = sulfur_vec3d_length_sq(onto);
    if (!(denom > 0.0) || !isfinite(denom)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = sulfur_vec3d_scale(onto, sulfur_vec3d_dot(v, onto) / denom);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec3d_reject(sulfur_vec3d v, sulfur_vec3d onto, sulfur_vec3d *out)
{
    sulfur_vec3d proj;
    const sulfur_status status = sulfur_vec3d_project(v, onto, &proj);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *out = sulfur_vec3d_sub(v, proj);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec3d sulfur_vec3d_lerp(sulfur_vec3d a, sulfur_vec3d b, double t)
{
    return (sulfur_vec3d){
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
    };
}

sulfur_status sulfur_vec3d_angle(sulfur_vec3d a, sulfur_vec3d b, double *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double la = sulfur_vec3d_length(a);
    const double lb = sulfur_vec3d_length(b);
    if (!(la > 0.0) || !(lb > 0.0) || !isfinite(la) || !isfinite(lb)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double cos_val = sulfur_math_clamp_f64(sulfur_vec3d_dot(a, b) / (la * lb), -1.0, 1.0);
    *out = acos(cos_val);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_vec3d_approx_equal(sulfur_vec3d a, sulfur_vec3d b, double abs_tol, double rel_tol)
{
    return sulfur_math_approx_equal_f64(a.x, b.x, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f64(a.y, b.y, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f64(a.z, b.z, abs_tol, rel_tol);
}

sulfur_vec4f sulfur_vec4f_make(float x, float y, float z, float w) { return (sulfur_vec4f){x, y, z, w}; }
sulfur_vec4f sulfur_vec4f_add(sulfur_vec4f a, sulfur_vec4f b) { return (sulfur_vec4f){a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
sulfur_vec4f sulfur_vec4f_sub(sulfur_vec4f a, sulfur_vec4f b) { return (sulfur_vec4f){a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
sulfur_vec4f sulfur_vec4f_neg(sulfur_vec4f v) { return (sulfur_vec4f){-v.x, -v.y, -v.z, -v.w}; }
sulfur_vec4f sulfur_vec4f_scale(sulfur_vec4f v, float s) { return (sulfur_vec4f){v.x * s, v.y * s, v.z * s, v.w * s}; }

sulfur_status sulfur_vec4f_div_scalar(sulfur_vec4f v, float s, sulfur_vec4f *out)
{
    if (out == NULL || s == 0.0f || !isfinite(s)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec4f){v.x / s, v.y / s, v.z / s, v.w / s};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec4f sulfur_vec4f_mul(sulfur_vec4f a, sulfur_vec4f b) { return (sulfur_vec4f){a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w}; }

sulfur_status sulfur_vec4f_div(sulfur_vec4f a, sulfur_vec4f b, sulfur_vec4f *out)
{
    if (out == NULL || b.x == 0.0f || b.y == 0.0f || b.z == 0.0f || b.w == 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec4f){a.x / b.x, a.y / b.y, a.z / b.z, a.w / b.w};
    return SULFUR_STATUS_SUCCESS;
}

float sulfur_vec4f_dot(sulfur_vec4f a, sulfur_vec4f b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
float sulfur_vec4f_length_sq(sulfur_vec4f v) { return v.x * v.x + v.y * v.y + v.z * v.z + v.w * v.w; }
float sulfur_vec4f_length(sulfur_vec4f v) { return sqrtf(sulfur_vec4f_length_sq(v)); }
float sulfur_vec4f_distance_sq(sulfur_vec4f a, sulfur_vec4f b) { return sulfur_vec4f_length_sq(sulfur_vec4f_sub(a, b)); }
float sulfur_vec4f_distance(sulfur_vec4f a, sulfur_vec4f b) { return sulfur_vec4f_length(sulfur_vec4f_sub(a, b)); }

sulfur_status sulfur_vec4f_normalize(sulfur_vec4f v, sulfur_vec4f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float len = sulfur_vec4f_length(v);
    if (!(len > 0.0f) || !isfinite(len)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec4f){v.x / len, v.y / len, v.z / len, v.w / len};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec4f_project(sulfur_vec4f v, sulfur_vec4f onto, sulfur_vec4f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float denom = sulfur_vec4f_length_sq(onto);
    if (!(denom > 0.0f) || !isfinite(denom)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = sulfur_vec4f_scale(onto, sulfur_vec4f_dot(v, onto) / denom);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec4f_reject(sulfur_vec4f v, sulfur_vec4f onto, sulfur_vec4f *out)
{
    sulfur_vec4f proj;
    const sulfur_status status = sulfur_vec4f_project(v, onto, &proj);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *out = sulfur_vec4f_sub(v, proj);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec4f sulfur_vec4f_lerp(sulfur_vec4f a, sulfur_vec4f b, float t)
{
    return (sulfur_vec4f){
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
        a.w + (b.w - a.w) * t,
    };
}

sulfur_status sulfur_vec4f_angle(sulfur_vec4f a, sulfur_vec4f b, float *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float la = sulfur_vec4f_length(a);
    const float lb = sulfur_vec4f_length(b);
    if (!(la > 0.0f) || !(lb > 0.0f) || !isfinite(la) || !isfinite(lb)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float cos_val = sulfur_math_clamp_f32(sulfur_vec4f_dot(a, b) / (la * lb), -1.0f, 1.0f);
    *out = acosf(cos_val);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_vec4f_approx_equal(sulfur_vec4f a, sulfur_vec4f b, float abs_tol, float rel_tol)
{
    return sulfur_math_approx_equal_f32(a.x, b.x, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f32(a.y, b.y, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f32(a.z, b.z, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f32(a.w, b.w, abs_tol, rel_tol);
}

sulfur_vec4d sulfur_vec4d_make(double x, double y, double z, double w) { return (sulfur_vec4d){x, y, z, w}; }
sulfur_vec4d sulfur_vec4d_add(sulfur_vec4d a, sulfur_vec4d b) { return (sulfur_vec4d){a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
sulfur_vec4d sulfur_vec4d_sub(sulfur_vec4d a, sulfur_vec4d b) { return (sulfur_vec4d){a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
sulfur_vec4d sulfur_vec4d_neg(sulfur_vec4d v) { return (sulfur_vec4d){-v.x, -v.y, -v.z, -v.w}; }
sulfur_vec4d sulfur_vec4d_scale(sulfur_vec4d v, double s) { return (sulfur_vec4d){v.x * s, v.y * s, v.z * s, v.w * s}; }

sulfur_status sulfur_vec4d_div_scalar(sulfur_vec4d v, double s, sulfur_vec4d *out)
{
    if (out == NULL || s == 0.0 || !isfinite(s)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec4d){v.x / s, v.y / s, v.z / s, v.w / s};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec4d sulfur_vec4d_mul(sulfur_vec4d a, sulfur_vec4d b) { return (sulfur_vec4d){a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w}; }

sulfur_status sulfur_vec4d_div(sulfur_vec4d a, sulfur_vec4d b, sulfur_vec4d *out)
{
    if (out == NULL || b.x == 0.0 || b.y == 0.0 || b.z == 0.0 || b.w == 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec4d){a.x / b.x, a.y / b.y, a.z / b.z, a.w / b.w};
    return SULFUR_STATUS_SUCCESS;
}

double sulfur_vec4d_dot(sulfur_vec4d a, sulfur_vec4d b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
double sulfur_vec4d_length_sq(sulfur_vec4d v) { return v.x * v.x + v.y * v.y + v.z * v.z + v.w * v.w; }
double sulfur_vec4d_length(sulfur_vec4d v) { return sqrt(sulfur_vec4d_length_sq(v)); }
double sulfur_vec4d_distance_sq(sulfur_vec4d a, sulfur_vec4d b) { return sulfur_vec4d_length_sq(sulfur_vec4d_sub(a, b)); }
double sulfur_vec4d_distance(sulfur_vec4d a, sulfur_vec4d b) { return sulfur_vec4d_length(sulfur_vec4d_sub(a, b)); }

sulfur_status sulfur_vec4d_normalize(sulfur_vec4d v, sulfur_vec4d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double len = sulfur_vec4d_length(v);
    if (!(len > 0.0) || !isfinite(len)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_vec4d){v.x / len, v.y / len, v.z / len, v.w / len};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec4d_project(sulfur_vec4d v, sulfur_vec4d onto, sulfur_vec4d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double denom = sulfur_vec4d_length_sq(onto);
    if (!(denom > 0.0) || !isfinite(denom)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = sulfur_vec4d_scale(onto, sulfur_vec4d_dot(v, onto) / denom);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec4d_reject(sulfur_vec4d v, sulfur_vec4d onto, sulfur_vec4d *out)
{
    sulfur_vec4d proj;
    const sulfur_status status = sulfur_vec4d_project(v, onto, &proj);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *out = sulfur_vec4d_sub(v, proj);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec4d sulfur_vec4d_lerp(sulfur_vec4d a, sulfur_vec4d b, double t)
{
    return (sulfur_vec4d){
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
        a.w + (b.w - a.w) * t,
    };
}

sulfur_status sulfur_vec4d_angle(sulfur_vec4d a, sulfur_vec4d b, double *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double la = sulfur_vec4d_length(a);
    const double lb = sulfur_vec4d_length(b);
    if (!(la > 0.0) || !(lb > 0.0) || !isfinite(la) || !isfinite(lb)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double cos_val = sulfur_math_clamp_f64(sulfur_vec4d_dot(a, b) / (la * lb), -1.0, 1.0);
    *out = acos(cos_val);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_vec4d_approx_equal(sulfur_vec4d a, sulfur_vec4d b, double abs_tol, double rel_tol)
{
    return sulfur_math_approx_equal_f64(a.x, b.x, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f64(a.y, b.y, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f64(a.z, b.z, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f64(a.w, b.w, abs_tol, rel_tol);
}
#endif

#ifndef SULFUR_CURVES_ONLY
static sulfur_status vector_partition(void *user, uint64_t first, uint32_t count,
                                      void *push, uint32_t size, uint32_t workgroups[3])
{
    const vector_dispatch_state *state = user;
    (void)first;
    if (state->fp64) {
        if (size != sizeof(vector_push_f64)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        vector_push_f64 *params = push;
        params->count = count;
        params->opcode = state->opcode;
        params->param = state->param;
        params->pad = 0.0;
    } else {
        if (size != sizeof(vector_push_f32)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        vector_push_f32 *params = push;
        params->count = count;
        params->opcode = state->opcode;
        params->param = (float)state->param;
        params->pad = 0.0f;
    }
    workgroups[0] = (count - 1U) / 256U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status vec3_array_run(sulfur_math_context *context, uint32_t opcode, bool fp64,
                                    const void *a, const void *b, void *out, uint64_t count,
                                    double param)
{
    const bool binary = opcode == VEC3_OP_ADD || opcode == VEC3_OP_SUB ||
                        opcode == VEC3_OP_DOT || opcode == VEC3_OP_CROSS ||
                        opcode == VEC3_OP_LERP;
    const bool scalar_out = opcode == VEC3_OP_DOT || opcode == VEC3_OP_LENGTH;
    if (a == NULL || (binary && b == NULL) || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t vec_stride = fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f);
    const uint64_t out_stride = scalar_out ? (fp64 ? sizeof(double) : sizeof(float)) : vec_stride;
    uint64_t in_bytes = 0U;
    uint64_t out_bytes = 0U;
    if (!sulfur_math_mul_u64(count, vec_stride, &in_bytes) ||
        !sulfur_math_mul_u64(count, out_stride, &out_bytes) ||
        in_bytes > SIZE_MAX || out_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (scalar_out) {
        if (sulfur_math_ranges_overlap(a, in_bytes, out, out_bytes) ||
            (binary && sulfur_math_ranges_overlap(b, in_bytes, out, out_bytes))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } else if (sulfur_math_ranges_partial_overlap(a, out, in_bytes) ||
               (binary && sulfur_math_ranges_partial_overlap(b, out, in_bytes))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double ops_per = opcode == VEC3_OP_NORMALIZE ? 12.0 :
                           opcode == VEC3_OP_CROSS ? 9.0 :
                           opcode == VEC3_OP_LERP ? 9.0 : 6.0;
    const double work_ops = (double)count * ops_per;
    const uint64_t xfer = in_bytes * (binary ? 2U : 1U) + out_bytes;
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_VECTOR, fp64, work_ops, xfer)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_vector_op_fp64_spirv :
                            (const void *)sulfur_math_vector_op_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_vector_op_fp64_spirv) :
                                 sizeof(sulfur_math_vector_op_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = fp64 ? sizeof(vector_push_f64) : sizeof(vector_push_f32),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_VECTOR_F64 :
                                                 SULFUR_MATH_PROG_VECTOR_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            static const double dummy = 0.0;
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = a, .bytes_per_element = vec_stride},
                {.binding = 1U, .input = binary ? b : &dummy,
                 .bytes_per_element = binary ? vec_stride : 0U,
                 .shared_bytes = binary ? 0U : sizeof(dummy)},
                {.binding = 2U, .output = out, .bytes_per_element = out_stride},
            };
            vector_dispatch_state state = {.opcode = opcode, .fp64 = fp64, .param = param};
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = vector_partition,
                .user = &state,
                .profile_key = ((uint64_t)fp64 << 32U) | (64U + opcode),
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_VECTOR, fp64, work_ops, xfer, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }
    const double started = sulfur_math_now();
    if (fp64) {
        const sulfur_vec3d *va = a;
        const sulfur_vec3d *vb = b;
        sulfur_vec3d *vo = out;
        double *so = out;
        for (uint64_t i = 0U; i < count; ++i) {
            switch (opcode) {
                case VEC3_OP_ADD: vo[i] = sulfur_vec3d_add(va[i], vb[i]); break;
                case VEC3_OP_SUB: vo[i] = sulfur_vec3d_sub(va[i], vb[i]); break;
                case VEC3_OP_SCALE: vo[i] = sulfur_vec3d_scale(va[i], param); break;
                case VEC3_OP_NORMALIZE: {
                    const double len = sulfur_vec3d_length(va[i]);
                    vo[i] = len > 0.0 ? sulfur_vec3d_scale(va[i], 1.0 / len) :
                            (sulfur_vec3d){0.0, 0.0, 0.0};
                    break;
                }
                case VEC3_OP_DOT: so[i] = sulfur_vec3d_dot(va[i], vb[i]); break;
                case VEC3_OP_CROSS: vo[i] = sulfur_vec3d_cross(va[i], vb[i]); break;
                case VEC3_OP_LENGTH: so[i] = sulfur_vec3d_length(va[i]); break;
                case VEC3_OP_LERP: vo[i] = sulfur_vec3d_lerp(va[i], vb[i], param); break;
                default: break;
            }
        }
    } else {
        const sulfur_vec3f *va = a;
        const sulfur_vec3f *vb = b;
        sulfur_vec3f *vo = out;
        float *so = out;
        const float fp = (float)param;
        for (uint64_t i = 0U; i < count; ++i) {
            switch (opcode) {
                case VEC3_OP_ADD: vo[i] = sulfur_vec3f_add(va[i], vb[i]); break;
                case VEC3_OP_SUB: vo[i] = sulfur_vec3f_sub(va[i], vb[i]); break;
                case VEC3_OP_SCALE: vo[i] = sulfur_vec3f_scale(va[i], fp); break;
                case VEC3_OP_NORMALIZE: {
                    const float len = sulfur_vec3f_length(va[i]);
                    vo[i] = len > 0.0f ? sulfur_vec3f_scale(va[i], 1.0f / len) :
                            (sulfur_vec3f){0.0f, 0.0f, 0.0f};
                    break;
                }
                case VEC3_OP_DOT: so[i] = sulfur_vec3f_dot(va[i], vb[i]); break;
                case VEC3_OP_CROSS: vo[i] = sulfur_vec3f_cross(va[i], vb[i]); break;
                case VEC3_OP_LENGTH: so[i] = sulfur_vec3f_length(va[i]); break;
                case VEC3_OP_LERP: vo[i] = sulfur_vec3f_lerp(va[i], vb[i], fp); break;
                default: break;
            }
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_VECTOR, fp64,
                              work_ops, xfer, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_vec3f_array_add(sulfur_math_context *context, const sulfur_vec3f *a,
                                     const sulfur_vec3f *b, sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_ADD, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_add(sulfur_math_context *context, const sulfur_vec3d *a,
                                     const sulfur_vec3d *b, sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_ADD, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_sub(sulfur_math_context *context, const sulfur_vec3f *a,
                                     const sulfur_vec3f *b, sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_SUB, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_sub(sulfur_math_context *context, const sulfur_vec3d *a,
                                     const sulfur_vec3d *b, sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_SUB, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_scale(sulfur_math_context *context, const sulfur_vec3f *in,
                                       float scalar, sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_SCALE, false, in, NULL, out, count, scalar);
}

sulfur_status sulfur_vec3d_array_scale(sulfur_math_context *context, const sulfur_vec3d *in,
                                       double scalar, sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_SCALE, true, in, NULL, out, count, scalar);
}

sulfur_status sulfur_vec3f_array_normalize(sulfur_math_context *context, const sulfur_vec3f *in,
                                           sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_NORMALIZE, false, in, NULL, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_normalize(sulfur_math_context *context, const sulfur_vec3d *in,
                                           sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_NORMALIZE, true, in, NULL, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_dot(sulfur_math_context *context, const sulfur_vec3f *a,
                                     const sulfur_vec3f *b, float *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_DOT, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_dot(sulfur_math_context *context, const sulfur_vec3d *a,
                                     const sulfur_vec3d *b, double *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_DOT, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_cross(sulfur_math_context *context, const sulfur_vec3f *a,
                                       const sulfur_vec3f *b, sulfur_vec3f *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_CROSS, false, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_cross(sulfur_math_context *context, const sulfur_vec3d *a,
                                       const sulfur_vec3d *b, sulfur_vec3d *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_CROSS, true, a, b, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_length(sulfur_math_context *context, const sulfur_vec3f *in,
                                        float *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_LENGTH, false, in, NULL, out, count, 0.0);
}

sulfur_status sulfur_vec3d_array_length(sulfur_math_context *context, const sulfur_vec3d *in,
                                        double *out, uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_LENGTH, true, in, NULL, out, count, 0.0);
}

sulfur_status sulfur_vec3f_array_lerp(sulfur_math_context *context, const sulfur_vec3f *a,
                                      const sulfur_vec3f *b, float t, sulfur_vec3f *out,
                                      uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_LERP, false, a, b, out, count, t);
}

sulfur_status sulfur_vec3d_array_lerp(sulfur_math_context *context, const sulfur_vec3d *a,
                                      const sulfur_vec3d *b, double t, sulfur_vec3d *out,
                                      uint64_t count)
{
    return vec3_array_run(context, VEC3_OP_LERP, true, a, b, out, count, t);
}
#endif
