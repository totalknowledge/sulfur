#ifdef SULFUR_CURVES_ONLY
#include <sulfur/math.h>
#else
#include "math/math_internal.h"
#endif

#include <math.h>

#ifndef SULFUR_CURVES_ONLY
#include "src/math/quaternion/quat_op_fp32.inc"
#include "src/math/quaternion/quat_op_fp64.inc"

enum {
    QUAT_OP_MUL = 0U,
    QUAT_OP_ROTATE_VEC3 = 1U,
};

typedef struct quat_push {
    uint32_t count;
    uint32_t opcode;
} quat_push;
#endif

#ifdef SULFUR_CURVES_ONLY
sulfur_quatf sulfur_quatf_make(float x, float y, float z, float w) { return (sulfur_quatf){x, y, z, w}; }
sulfur_quatf sulfur_quatf_identity(void) { return (sulfur_quatf){0.0f, 0.0f, 0.0f, 1.0f}; }
sulfur_quatf sulfur_quatf_add(sulfur_quatf a, sulfur_quatf b) { return (sulfur_quatf){a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
sulfur_quatf sulfur_quatf_sub(sulfur_quatf a, sulfur_quatf b) { return (sulfur_quatf){a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
sulfur_quatf sulfur_quatf_scale(sulfur_quatf q, float s) { return (sulfur_quatf){q.x * s, q.y * s, q.z * s, q.w * s}; }

sulfur_quatf sulfur_quatf_mul(sulfur_quatf a, sulfur_quatf b)
{
    return (sulfur_quatf){
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

float sulfur_quatf_length_sq(sulfur_quatf q) { return q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w; }
float sulfur_quatf_length(sulfur_quatf q) { return sqrtf(sulfur_quatf_length_sq(q)); }

sulfur_status sulfur_quatf_normalize(sulfur_quatf q, sulfur_quatf *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float len = sulfur_quatf_length(q);
    if (!(len > 0.0f) || !isfinite(len)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_quatf){q.x / len, q.y / len, q.z / len, q.w / len};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_quatf sulfur_quatf_conjugate(sulfur_quatf q) { return (sulfur_quatf){-q.x, -q.y, -q.z, q.w}; }

sulfur_status sulfur_quatf_inverse(sulfur_quatf q, sulfur_quatf *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float len_sq = sulfur_quatf_length_sq(q);
    if (!(len_sq > 0.0f) || !isfinite(len_sq)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_quatf){-q.x / len_sq, -q.y / len_sq, -q.z / len_sq, q.w / len_sq};
    return SULFUR_STATUS_SUCCESS;
}

float sulfur_quatf_dot(sulfur_quatf a, sulfur_quatf b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

sulfur_status sulfur_quatf_from_axis_angle(sulfur_vec3f axis, float radians, sulfur_quatf *out)
{
    if (out == NULL || !isfinite(radians)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3f unit;
    const sulfur_status status = sulfur_vec3f_normalize(axis, &unit);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const float half = 0.5f * radians;
    const float s = sinf(half);
    *out = (sulfur_quatf){unit.x * s, unit.y * s, unit.z * s, cosf(half)};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatf_to_axis_angle(sulfur_quatf q, sulfur_vec3f *axis, float *radians)
{
    if (axis == NULL || radians == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatf u;
    const sulfur_status status = sulfur_quatf_normalize(q, &u);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (u.w < 0.0f) {
        u = sulfur_quatf_scale(u, -1.0f);
    }
    const float sin_half = sqrtf(u.x * u.x + u.y * u.y + u.z * u.z);
    *radians = 2.0f * atan2f(sin_half, u.w);
    if (sin_half > 1.0e-6f) {
        *axis = (sulfur_vec3f){u.x / sin_half, u.y / sin_half, u.z / sin_half};
    } else {
        *axis = (sulfur_vec3f){1.0f, 0.0f, 0.0f};
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatf_to_mat3(sulfur_quatf q, sulfur_mat3f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatf u;
    const sulfur_status status = sulfur_quatf_normalize(q, &u);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const float xx = u.x * u.x;
    const float yy = u.y * u.y;
    const float zz = u.z * u.z;
    const float xy = u.x * u.y;
    const float xz = u.x * u.z;
    const float yz = u.y * u.z;
    const float wx = u.w * u.x;
    const float wy = u.w * u.y;
    const float wz = u.w * u.z;
    *out = (sulfur_mat3f){{
        1.0f - 2.0f * (yy + zz), 2.0f * (xy - wz),        2.0f * (xz + wy),
        2.0f * (xy + wz),        1.0f - 2.0f * (xx + zz), 2.0f * (yz - wx),
        2.0f * (xz - wy),        2.0f * (yz + wx),        1.0f - 2.0f * (xx + yy),
    }};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatf_to_mat4(sulfur_quatf q, sulfur_mat4f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat3f r;
    const sulfur_status status = sulfur_quatf_to_mat3(q, &r);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *out = (sulfur_mat4f){{
        r.m[0], r.m[1], r.m[2], 0.0f,
        r.m[3], r.m[4], r.m[5], 0.0f,
        r.m[6], r.m[7], r.m[8], 0.0f,
        0.0f,   0.0f,   0.0f,   1.0f,
    }};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatf_from_mat3(sulfur_mat3f m, sulfur_quatf *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float trace = m.m[0] + m.m[4] + m.m[8];
    sulfur_quatf q;
    if (trace > 0.0f) {
        const float s = sqrtf(trace + 1.0f) * 2.0f;
        q.w = 0.25f * s;
        q.x = (m.m[7] - m.m[5]) / s;
        q.y = (m.m[2] - m.m[6]) / s;
        q.z = (m.m[3] - m.m[1]) / s;
    } else if (m.m[0] > m.m[4] && m.m[0] > m.m[8]) {
        const float s = sqrtf(1.0f + m.m[0] - m.m[4] - m.m[8]) * 2.0f;
        q.w = (m.m[7] - m.m[5]) / s;
        q.x = 0.25f * s;
        q.y = (m.m[1] + m.m[3]) / s;
        q.z = (m.m[2] + m.m[6]) / s;
    } else if (m.m[4] > m.m[8]) {
        const float s = sqrtf(1.0f + m.m[4] - m.m[0] - m.m[8]) * 2.0f;
        q.w = (m.m[2] - m.m[6]) / s;
        q.x = (m.m[1] + m.m[3]) / s;
        q.y = 0.25f * s;
        q.z = (m.m[5] + m.m[7]) / s;
    } else {
        const float s = sqrtf(1.0f + m.m[8] - m.m[0] - m.m[4]) * 2.0f;
        q.w = (m.m[3] - m.m[1]) / s;
        q.x = (m.m[2] + m.m[6]) / s;
        q.y = (m.m[5] + m.m[7]) / s;
        q.z = 0.25f * s;
    }
    return sulfur_quatf_normalize(q, out);
}

sulfur_status sulfur_quatf_rotate_vec3(sulfur_quatf q, sulfur_vec3f v, sulfur_vec3f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatf u;
    const sulfur_status status = sulfur_quatf_normalize(q, &u);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_vec3f qv = {u.x, u.y, u.z};
    const sulfur_vec3f t = sulfur_vec3f_scale(sulfur_vec3f_cross(qv, v), 2.0f);
    *out = sulfur_vec3f_add(sulfur_vec3f_add(v, sulfur_vec3f_scale(t, u.w)),
                            sulfur_vec3f_cross(qv, t));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatf_nlerp(sulfur_quatf a, sulfur_quatf b, float t, sulfur_quatf *out)
{
    if (out == NULL || !isfinite(t)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatf ua;
    sulfur_quatf ub;
    sulfur_status status = sulfur_quatf_normalize(a, &ua);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_quatf_normalize(b, &ub);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (sulfur_quatf_dot(ua, ub) < 0.0f) {
        ub = sulfur_quatf_scale(ub, -1.0f);
    }
    const sulfur_quatf blended = {
        ua.x + (ub.x - ua.x) * t,
        ua.y + (ub.y - ua.y) * t,
        ua.z + (ub.z - ua.z) * t,
        ua.w + (ub.w - ua.w) * t,
    };
    return sulfur_quatf_normalize(blended, out);
}

sulfur_status sulfur_quatf_slerp(sulfur_quatf a, sulfur_quatf b, float t, sulfur_quatf *out)
{
    if (out == NULL || !isfinite(t)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatf ua;
    sulfur_quatf ub;
    sulfur_status status = sulfur_quatf_normalize(a, &ua);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_quatf_normalize(b, &ub);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float dot = sulfur_quatf_dot(ua, ub);
    if (dot < 0.0f) {
        ub = sulfur_quatf_scale(ub, -1.0f);
        dot = -dot;
    }
    if (dot > 0.9995f) {
        return sulfur_quatf_nlerp(ua, ub, t, out);
    }
    const float theta = acosf(sulfur_math_clamp_f32(dot, -1.0f, 1.0f));
    const float sin_theta = sinf(theta);
    const float w0 = sinf((1.0f - t) * theta) / sin_theta;
    const float w1 = sinf(t * theta) / sin_theta;
    const sulfur_quatf blended = sulfur_quatf_add(sulfur_quatf_scale(ua, w0),
                                                  sulfur_quatf_scale(ub, w1));
    return sulfur_quatf_normalize(blended, out);
}

bool sulfur_quatf_approx_equal(sulfur_quatf a, sulfur_quatf b, float abs_tol, float rel_tol)
{
    return sulfur_math_approx_equal_f32(a.x, b.x, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f32(a.y, b.y, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f32(a.z, b.z, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f32(a.w, b.w, abs_tol, rel_tol);
}

sulfur_quatd sulfur_quatd_make(double x, double y, double z, double w) { return (sulfur_quatd){x, y, z, w}; }
sulfur_quatd sulfur_quatd_identity(void) { return (sulfur_quatd){0.0, 0.0, 0.0, 1.0}; }
sulfur_quatd sulfur_quatd_add(sulfur_quatd a, sulfur_quatd b) { return (sulfur_quatd){a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
sulfur_quatd sulfur_quatd_sub(sulfur_quatd a, sulfur_quatd b) { return (sulfur_quatd){a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
sulfur_quatd sulfur_quatd_scale(sulfur_quatd q, double s) { return (sulfur_quatd){q.x * s, q.y * s, q.z * s, q.w * s}; }

sulfur_quatd sulfur_quatd_mul(sulfur_quatd a, sulfur_quatd b)
{
    return (sulfur_quatd){
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

double sulfur_quatd_length_sq(sulfur_quatd q) { return q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w; }
double sulfur_quatd_length(sulfur_quatd q) { return sqrt(sulfur_quatd_length_sq(q)); }

sulfur_status sulfur_quatd_normalize(sulfur_quatd q, sulfur_quatd *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double len = sulfur_quatd_length(q);
    if (!(len > 0.0) || !isfinite(len)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_quatd){q.x / len, q.y / len, q.z / len, q.w / len};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_quatd sulfur_quatd_conjugate(sulfur_quatd q) { return (sulfur_quatd){-q.x, -q.y, -q.z, q.w}; }

sulfur_status sulfur_quatd_inverse(sulfur_quatd q, sulfur_quatd *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double len_sq = sulfur_quatd_length_sq(q);
    if (!(len_sq > 0.0) || !isfinite(len_sq)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_quatd){-q.x / len_sq, -q.y / len_sq, -q.z / len_sq, q.w / len_sq};
    return SULFUR_STATUS_SUCCESS;
}

double sulfur_quatd_dot(sulfur_quatd a, sulfur_quatd b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

sulfur_status sulfur_quatd_from_axis_angle(sulfur_vec3d axis, double radians, sulfur_quatd *out)
{
    if (out == NULL || !isfinite(radians)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d unit;
    const sulfur_status status = sulfur_vec3d_normalize(axis, &unit);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const double half = 0.5 * radians;
    const double s = sin(half);
    *out = (sulfur_quatd){unit.x * s, unit.y * s, unit.z * s, cos(half)};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatd_to_axis_angle(sulfur_quatd q, sulfur_vec3d *axis, double *radians)
{
    if (axis == NULL || radians == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatd u;
    const sulfur_status status = sulfur_quatd_normalize(q, &u);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (u.w < 0.0) {
        u = sulfur_quatd_scale(u, -1.0);
    }
    const double sin_half = sqrt(u.x * u.x + u.y * u.y + u.z * u.z);
    *radians = 2.0 * atan2(sin_half, u.w);
    if (sin_half > 1.0e-12) {
        *axis = (sulfur_vec3d){u.x / sin_half, u.y / sin_half, u.z / sin_half};
    } else {
        *axis = (sulfur_vec3d){1.0, 0.0, 0.0};
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatd_to_mat3(sulfur_quatd q, sulfur_mat3d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatd u;
    const sulfur_status status = sulfur_quatd_normalize(q, &u);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const double xx = u.x * u.x;
    const double yy = u.y * u.y;
    const double zz = u.z * u.z;
    const double xy = u.x * u.y;
    const double xz = u.x * u.z;
    const double yz = u.y * u.z;
    const double wx = u.w * u.x;
    const double wy = u.w * u.y;
    const double wz = u.w * u.z;
    *out = (sulfur_mat3d){{
        1.0 - 2.0 * (yy + zz), 2.0 * (xy - wz),       2.0 * (xz + wy),
        2.0 * (xy + wz),       1.0 - 2.0 * (xx + zz), 2.0 * (yz - wx),
        2.0 * (xz - wy),       2.0 * (yz + wx),       1.0 - 2.0 * (xx + yy),
    }};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatd_to_mat4(sulfur_quatd q, sulfur_mat4d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat3d r;
    const sulfur_status status = sulfur_quatd_to_mat3(q, &r);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *out = (sulfur_mat4d){{
        r.m[0], r.m[1], r.m[2], 0.0,
        r.m[3], r.m[4], r.m[5], 0.0,
        r.m[6], r.m[7], r.m[8], 0.0,
        0.0,    0.0,    0.0,    1.0,
    }};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatd_from_mat3(sulfur_mat3d m, sulfur_quatd *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double trace = m.m[0] + m.m[4] + m.m[8];
    sulfur_quatd q;
    if (trace > 0.0) {
        const double s = sqrt(trace + 1.0) * 2.0;
        q.w = 0.25 * s;
        q.x = (m.m[7] - m.m[5]) / s;
        q.y = (m.m[2] - m.m[6]) / s;
        q.z = (m.m[3] - m.m[1]) / s;
    } else if (m.m[0] > m.m[4] && m.m[0] > m.m[8]) {
        const double s = sqrt(1.0 + m.m[0] - m.m[4] - m.m[8]) * 2.0;
        q.w = (m.m[7] - m.m[5]) / s;
        q.x = 0.25 * s;
        q.y = (m.m[1] + m.m[3]) / s;
        q.z = (m.m[2] + m.m[6]) / s;
    } else if (m.m[4] > m.m[8]) {
        const double s = sqrt(1.0 + m.m[4] - m.m[0] - m.m[8]) * 2.0;
        q.w = (m.m[2] - m.m[6]) / s;
        q.x = (m.m[1] + m.m[3]) / s;
        q.y = 0.25 * s;
        q.z = (m.m[5] + m.m[7]) / s;
    } else {
        const double s = sqrt(1.0 + m.m[8] - m.m[0] - m.m[4]) * 2.0;
        q.w = (m.m[3] - m.m[1]) / s;
        q.x = (m.m[2] + m.m[6]) / s;
        q.y = (m.m[5] + m.m[7]) / s;
        q.z = 0.25 * s;
    }
    return sulfur_quatd_normalize(q, out);
}

sulfur_status sulfur_quatd_rotate_vec3(sulfur_quatd q, sulfur_vec3d v, sulfur_vec3d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatd u;
    const sulfur_status status = sulfur_quatd_normalize(q, &u);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_vec3d qv = {u.x, u.y, u.z};
    const sulfur_vec3d t = sulfur_vec3d_scale(sulfur_vec3d_cross(qv, v), 2.0);
    *out = sulfur_vec3d_add(sulfur_vec3d_add(v, sulfur_vec3d_scale(t, u.w)),
                            sulfur_vec3d_cross(qv, t));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatd_nlerp(sulfur_quatd a, sulfur_quatd b, double t, sulfur_quatd *out)
{
    if (out == NULL || !isfinite(t)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatd ua;
    sulfur_quatd ub;
    sulfur_status status = sulfur_quatd_normalize(a, &ua);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_quatd_normalize(b, &ub);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (sulfur_quatd_dot(ua, ub) < 0.0) {
        ub = sulfur_quatd_scale(ub, -1.0);
    }
    const sulfur_quatd blended = {
        ua.x + (ub.x - ua.x) * t,
        ua.y + (ub.y - ua.y) * t,
        ua.z + (ub.z - ua.z) * t,
        ua.w + (ub.w - ua.w) * t,
    };
    return sulfur_quatd_normalize(blended, out);
}

sulfur_status sulfur_quatd_slerp(sulfur_quatd a, sulfur_quatd b, double t, sulfur_quatd *out)
{
    if (out == NULL || !isfinite(t)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatd ua;
    sulfur_quatd ub;
    sulfur_status status = sulfur_quatd_normalize(a, &ua);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_quatd_normalize(b, &ub);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    double dot = sulfur_quatd_dot(ua, ub);
    if (dot < 0.0) {
        ub = sulfur_quatd_scale(ub, -1.0);
        dot = -dot;
    }
    if (dot > 0.999999) {
        return sulfur_quatd_nlerp(ua, ub, t, out);
    }
    const double theta = acos(sulfur_math_clamp_f64(dot, -1.0, 1.0));
    const double sin_theta = sin(theta);
    const double w0 = sin((1.0 - t) * theta) / sin_theta;
    const double w1 = sin(t * theta) / sin_theta;
    const sulfur_quatd blended = sulfur_quatd_add(sulfur_quatd_scale(ua, w0),
                                                  sulfur_quatd_scale(ub, w1));
    return sulfur_quatd_normalize(blended, out);
}

bool sulfur_quatd_approx_equal(sulfur_quatd a, sulfur_quatd b, double abs_tol, double rel_tol)
{
    return sulfur_math_approx_equal_f64(a.x, b.x, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f64(a.y, b.y, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f64(a.z, b.z, abs_tol, rel_tol) &&
           sulfur_math_approx_equal_f64(a.w, b.w, abs_tol, rel_tol);
}

#else
static sulfur_status quat_partition(void *user, uint64_t first, uint32_t count,
                                    void *push, uint32_t size, uint32_t workgroups[3])
{
    const uint32_t opcode = *(const uint32_t *)user;
    (void)first;
    if (size != sizeof(quat_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    quat_push *params = push;
    params->count = count;
    params->opcode = opcode;
    workgroups[0] = (count - 1U) / 256U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status quat_batch_run(sulfur_math_context *context, uint32_t opcode, bool fp64,
                                    const void *a, const void *b, void *out, uint64_t count)
{
    if (a == NULL || b == NULL || out == NULL || count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t q_stride = fp64 ? sizeof(sulfur_quatd) : sizeof(sulfur_quatf);
    const uint64_t b_stride = opcode == QUAT_OP_MUL ? q_stride :
                              (fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f));
    uint64_t a_bytes = 0U;
    uint64_t b_bytes = 0U;
    if (!sulfur_math_mul_u64(count, q_stride, &a_bytes) ||
        !sulfur_math_mul_u64(count, b_stride, &b_bytes) ||
        a_bytes > SIZE_MAX || b_bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (opcode == QUAT_OP_MUL) {
        if (sulfur_math_ranges_partial_overlap(a, out, a_bytes) ||
            sulfur_math_ranges_partial_overlap(b, out, b_bytes)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    } else if (sulfur_math_ranges_overlap(a, a_bytes, out, b_bytes) ||
               sulfur_math_ranges_partial_overlap(b, out, b_bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double work_ops = (double)count * (opcode == QUAT_OP_MUL ? 28.0 : 32.0);
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_QUATERNION, fp64,
                                    work_ops, a_bytes + b_bytes * 2U)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_quat_op_fp64_spirv :
                            (const void *)sulfur_math_quat_op_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_quat_op_fp64_spirv) :
                                 sizeof(sulfur_math_quat_op_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(quat_push),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_QUAT_F64 :
                                                 SULFUR_MATH_PROG_QUAT_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = a, .bytes_per_element = q_stride},
                {.binding = 1U, .input = b, .bytes_per_element = b_stride},
                {.binding = 2U, .output = out, .bytes_per_element = b_stride},
            };
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = quat_partition,
                .user = &opcode,
                .profile_key = ((uint64_t)fp64 << 32U) | (256U + opcode),
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_QUATERNION, fp64, work_ops,
                a_bytes + b_bytes * 2U, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }
    const double started = sulfur_math_now();
    if (opcode == QUAT_OP_MUL && !fp64) {
        const sulfur_quatf *qa = a;
        const sulfur_quatf *qb = b;
        sulfur_quatf *qo = out;
        for (uint64_t i = 0U; i < count; ++i) {
            qo[i] = sulfur_quatf_mul(qa[i], qb[i]);
        }
    } else if (opcode == QUAT_OP_MUL) {
        const sulfur_quatd *qa = a;
        const sulfur_quatd *qb = b;
        sulfur_quatd *qo = out;
        for (uint64_t i = 0U; i < count; ++i) {
            qo[i] = sulfur_quatd_mul(qa[i], qb[i]);
        }
    } else if (!fp64) {
        const sulfur_quatf *qa = a;
        const sulfur_vec3f *vb = b;
        sulfur_vec3f *vo = out;
        for (uint64_t i = 0U; i < count; ++i) {
            if (sulfur_quatf_rotate_vec3(qa[i], vb[i], &vo[i]) != SULFUR_STATUS_SUCCESS) {
                vo[i] = (sulfur_vec3f){0.0f, 0.0f, 0.0f};
            }
        }
    } else {
        const sulfur_quatd *qa = a;
        const sulfur_vec3d *vb = b;
        sulfur_vec3d *vo = out;
        for (uint64_t i = 0U; i < count; ++i) {
            if (sulfur_quatd_rotate_vec3(qa[i], vb[i], &vo[i]) != SULFUR_STATUS_SUCCESS) {
                vo[i] = (sulfur_vec3d){0.0, 0.0, 0.0};
            }
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_QUATERNION, fp64,
                              work_ops, a_bytes + b_bytes * 2U, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_quatf_batch_mul(sulfur_math_context *context, const sulfur_quatf *a,
                                     const sulfur_quatf *b, sulfur_quatf *out, uint64_t count)
{
    return quat_batch_run(context, QUAT_OP_MUL, false, a, b, out, count);
}

sulfur_status sulfur_quatd_batch_mul(sulfur_math_context *context, const sulfur_quatd *a,
                                     const sulfur_quatd *b, sulfur_quatd *out, uint64_t count)
{
    return quat_batch_run(context, QUAT_OP_MUL, true, a, b, out, count);
}

sulfur_status sulfur_quatf_batch_rotate_vec3(sulfur_math_context *context, const sulfur_quatf *q,
                                             const sulfur_vec3f *v, sulfur_vec3f *out,
                                             uint64_t count)
{
    return quat_batch_run(context, QUAT_OP_ROTATE_VEC3, false, q, v, out, count);
}

sulfur_status sulfur_quatd_batch_rotate_vec3(sulfur_math_context *context, const sulfur_quatd *q,
                                             const sulfur_vec3d *v, sulfur_vec3d *out,
                                             uint64_t count)
{
    return quat_batch_run(context, QUAT_OP_ROTATE_VEC3, true, q, v, out, count);
}
#endif
