#include <sulfur/math/arithmetic.h>
#include <sulfur/math/vector.h>

#include <math.h>
#include <stddef.h>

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

sulfur_vec2f sulfur_vec2f_multiply(sulfur_vec2f a, sulfur_vec2f b) { return (sulfur_vec2f){a.x * b.x, a.y * b.y}; }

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

sulfur_vec2d sulfur_vec2d_multiply(sulfur_vec2d a, sulfur_vec2d b) { return (sulfur_vec2d){a.x * b.x, a.y * b.y}; }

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

sulfur_vec3f sulfur_vec3f_multiply(sulfur_vec3f a, sulfur_vec3f b) { return (sulfur_vec3f){a.x * b.x, a.y * b.y, a.z * b.z}; }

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

sulfur_vec3d sulfur_vec3d_multiply(sulfur_vec3d a, sulfur_vec3d b) { return (sulfur_vec3d){a.x * b.x, a.y * b.y, a.z * b.z}; }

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

sulfur_vec4f sulfur_vec4f_multiply(sulfur_vec4f a, sulfur_vec4f b) { return (sulfur_vec4f){a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w}; }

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

sulfur_vec4d sulfur_vec4d_multiply(sulfur_vec4d a, sulfur_vec4d b) { return (sulfur_vec4d){a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w}; }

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
