#ifndef SULFUR_MATH_QUATERNION_H
#define SULFUR_MATH_QUATERNION_H

#include <sulfur/math/types.h>
#include <sulfur/math/matrix.h>
#include <sulfur/math/vector.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_quatf {
    float x;
    float y;
    float z;
    float w;
} sulfur_quatf;

typedef struct sulfur_quatd {
    double x;
    double y;
    double z;
    double w;
} sulfur_quatd;

sulfur_quatf sulfur_quatf_make(float x, float y, float z, float w);
sulfur_quatf sulfur_quatf_identity(void);
sulfur_quatf sulfur_quatf_add(sulfur_quatf a, sulfur_quatf b);
sulfur_quatf sulfur_quatf_sub(sulfur_quatf a, sulfur_quatf b);
sulfur_quatf sulfur_quatf_scale(sulfur_quatf q, float s);
sulfur_quatf sulfur_quatf_multiply(sulfur_quatf a, sulfur_quatf b);
float sulfur_quatf_length_sq(sulfur_quatf q);
float sulfur_quatf_length(sulfur_quatf q);
sulfur_status sulfur_quatf_normalize(sulfur_quatf q, sulfur_quatf *out);
sulfur_quatf sulfur_quatf_conjugate(sulfur_quatf q);
sulfur_status sulfur_quatf_inverse(sulfur_quatf q, sulfur_quatf *out);
float sulfur_quatf_dot(sulfur_quatf a, sulfur_quatf b);
sulfur_status sulfur_quatf_from_axis_angle(sulfur_vec3f axis, float radians, sulfur_quatf *out);
sulfur_status sulfur_quatf_to_axis_angle(sulfur_quatf q, sulfur_vec3f *axis, float *radians);
sulfur_status sulfur_quatf_to_mat3(sulfur_quatf q, sulfur_mat3f *out);
sulfur_status sulfur_quatf_to_mat4(sulfur_quatf q, sulfur_mat4f *out);
sulfur_status sulfur_quatf_from_mat3(sulfur_mat3f m, sulfur_quatf *out);
sulfur_status sulfur_quatf_rotate_vec3(sulfur_quatf q, sulfur_vec3f v, sulfur_vec3f *out);
sulfur_status sulfur_quatf_nlerp(sulfur_quatf a, sulfur_quatf b, float t, sulfur_quatf *out);
sulfur_status sulfur_quatf_slerp(sulfur_quatf a, sulfur_quatf b, float t, sulfur_quatf *out);
bool sulfur_quatf_approx_equal(sulfur_quatf a, sulfur_quatf b, float abs_tol, float rel_tol);

sulfur_quatd sulfur_quatd_make(double x, double y, double z, double w);
sulfur_quatd sulfur_quatd_identity(void);
sulfur_quatd sulfur_quatd_add(sulfur_quatd a, sulfur_quatd b);
sulfur_quatd sulfur_quatd_sub(sulfur_quatd a, sulfur_quatd b);
sulfur_quatd sulfur_quatd_scale(sulfur_quatd q, double s);
sulfur_quatd sulfur_quatd_multiply(sulfur_quatd a, sulfur_quatd b);
double sulfur_quatd_length_sq(sulfur_quatd q);
double sulfur_quatd_length(sulfur_quatd q);
sulfur_status sulfur_quatd_normalize(sulfur_quatd q, sulfur_quatd *out);
sulfur_quatd sulfur_quatd_conjugate(sulfur_quatd q);
sulfur_status sulfur_quatd_inverse(sulfur_quatd q, sulfur_quatd *out);
double sulfur_quatd_dot(sulfur_quatd a, sulfur_quatd b);
sulfur_status sulfur_quatd_from_axis_angle(sulfur_vec3d axis, double radians, sulfur_quatd *out);
sulfur_status sulfur_quatd_from_directions(sulfur_vec3d from, sulfur_vec3d to, sulfur_quatd *out);
sulfur_status sulfur_quatd_to_axis_angle(sulfur_quatd q, sulfur_vec3d *axis, double *radians);
sulfur_status sulfur_quatd_to_mat3(sulfur_quatd q, sulfur_mat3d *out);
sulfur_status sulfur_quatd_to_mat4(sulfur_quatd q, sulfur_mat4d *out);
sulfur_status sulfur_quatd_from_mat3(sulfur_mat3d m, sulfur_quatd *out);
sulfur_status sulfur_quatd_rotate_vec3(sulfur_quatd q, sulfur_vec3d v, sulfur_vec3d *out);
sulfur_status sulfur_quatd_nlerp(sulfur_quatd a, sulfur_quatd b, double t, sulfur_quatd *out);
sulfur_status sulfur_quatd_slerp(sulfur_quatd a, sulfur_quatd b, double t, sulfur_quatd *out);
bool sulfur_quatd_approx_equal(sulfur_quatd a, sulfur_quatd b, double abs_tol, double rel_tol);

sulfur_status sulfur_quatf_batch_multiply(sulfur_math_context *context, const sulfur_quatf *a,
                                     const sulfur_quatf *b, sulfur_quatf *out, uint64_t count);
sulfur_status sulfur_quatd_batch_multiply(sulfur_math_context *context, const sulfur_quatd *a,
                                     const sulfur_quatd *b, sulfur_quatd *out, uint64_t count);
sulfur_status sulfur_quatf_batch_rotate_vec3(sulfur_math_context *context, const sulfur_quatf *q,
                                             const sulfur_vec3f *v, sulfur_vec3f *out,
                                             uint64_t count);
sulfur_status sulfur_quatd_batch_rotate_vec3(sulfur_math_context *context, const sulfur_quatd *q,
                                             const sulfur_vec3d *v, sulfur_vec3d *out,
                                             uint64_t count);

#ifdef __cplusplus
}
#endif

#endif
