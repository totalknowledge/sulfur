#ifndef SULFUR_MATH_TRANSFORM_H
#define SULFUR_MATH_TRANSFORM_H

#include <sulfur/math/types.h>
#include <sulfur/math/matrix.h>
#include <sulfur/math/quaternion.h>
#include <sulfur/math/vector.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_spatial_transform {
    sulfur_vec3d translation, center, scale;
    sulfur_quatd rotation, scale_orientation;
} sulfur_spatial_transform;

bool sulfur_transform_is_affine_f32(sulfur_mat4f transform);
bool sulfur_transform_is_affine_f64(sulfur_mat4d transform);
sulfur_mat4d sulfur_transform_widen_f32(sulfur_mat4f transform);
sulfur_status sulfur_transform_view_rotation_f64(sulfur_vec3d forward, sulfur_vec3d up, sulfur_quatd *rotation);
sulfur_mat4d sulfur_transform_face_f64(sulfur_mat4d transform, sulfur_vec3d axis, sulfur_vec3d facing, sulfur_vec3d up);
sulfur_vec3d sulfur_kinematic_position_f64(sulfur_vec3d position, sulfur_vec3d velocity,
    sulfur_vec3d acceleration, double seconds);
sulfur_status sulfur_transform_relative_f32(sulfur_mat4d transform, sulfur_vec3d origin, sulfur_mat4f *out);
sulfur_status sulfur_transform_spatial_f64(const sulfur_spatial_transform *transform, sulfur_mat4d *out);

sulfur_status sulfur_transform_decompose_trs_f32(sulfur_mat4f transform,
    sulfur_vec3f *translation, sulfur_quatf *rotation, sulfur_vec3f *scale);
sulfur_status sulfur_transform_decompose_trs_f64(sulfur_mat4d transform,
    sulfur_vec3d *translation, sulfur_quatd *rotation, sulfur_vec3d *scale);

sulfur_mat4f sulfur_transform_translation_f32(sulfur_vec3f offset);
sulfur_mat4d sulfur_transform_translation_f64(sulfur_vec3d offset);
sulfur_mat4f sulfur_transform_scale_uniform_f32(float factor);
sulfur_mat4d sulfur_transform_scale_uniform_f64(double factor);
sulfur_mat4f sulfur_transform_scale_f32(sulfur_vec3f factors);
sulfur_mat4d sulfur_transform_scale_f64(sulfur_vec3d factors);
sulfur_mat4f sulfur_transform_rotate_x_f32(float radians);
sulfur_mat4d sulfur_transform_rotate_x_f64(double radians);
sulfur_mat4f sulfur_transform_rotate_y_f32(float radians);
sulfur_mat4d sulfur_transform_rotate_y_f64(double radians);
sulfur_mat4f sulfur_transform_rotate_z_f32(float radians);
sulfur_mat4d sulfur_transform_rotate_z_f64(double radians);
sulfur_status sulfur_transform_rotate_axis_f32(sulfur_vec3f axis, float radians, sulfur_mat4f *out);
sulfur_status sulfur_transform_rotate_axis_f64(sulfur_vec3d axis, double radians,
                                               sulfur_mat4d *out);
sulfur_status sulfur_transform_from_quat_f32(sulfur_quatf rotation, sulfur_mat4f *out);
sulfur_status sulfur_transform_from_quat_f64(sulfur_quatd rotation, sulfur_mat4d *out);
sulfur_mat4f sulfur_transform_compose_f32(sulfur_mat4f outer, sulfur_mat4f inner);
sulfur_status sulfur_transform_perspective_f32(float vertical_fov_radians,
                                               float aspect, float near_plane,
                                               float far_plane, sulfur_mat4f *out);
sulfur_status sulfur_transform_orthographic_f32(float left, float right,
                                                float bottom, float top,
                                                float near_plane, float far_plane,
                                                sulfur_mat4f *out);
sulfur_mat4d sulfur_transform_compose_f64(sulfur_mat4d outer, sulfur_mat4d inner);
sulfur_status sulfur_transform_inverse_f32(sulfur_mat4f transform, sulfur_mat4f *out);
sulfur_status sulfur_transform_inverse_f64(sulfur_mat4d transform, sulfur_mat4d *out);
sulfur_status sulfur_transform_point_f32(sulfur_mat4f transform, sulfur_vec3f point,
                                         sulfur_vec3f *out);
sulfur_status sulfur_transform_point_f64(sulfur_mat4d transform, sulfur_vec3d point,
                                         sulfur_vec3d *out);
sulfur_vec3f sulfur_transform_direction_f32(sulfur_mat4f transform, sulfur_vec3f direction);
sulfur_vec3d sulfur_transform_direction_f64(sulfur_mat4d transform, sulfur_vec3d direction);
sulfur_status sulfur_transform_normal_matrix_f32(sulfur_mat4f transform, sulfur_mat3f *out);

sulfur_mat3d sulfur_transform_2d_translation_f64(double tx, double ty);
sulfur_mat3d sulfur_transform_2d_scale_f64(double sx, double sy);
sulfur_mat3d sulfur_transform_2d_rotation_f64(double radians);
sulfur_mat3d sulfur_transform_2d_rotation_about_f64(double radians, double cx, double cy);
sulfur_mat3d sulfur_transform_2d_skew_x_f64(double radians);
sulfur_mat3d sulfur_transform_2d_skew_y_f64(double radians);
sulfur_mat3d sulfur_transform_2d_matrix_f64(double a, double b, double c,
                                            double d, double e, double f);
sulfur_vec2d sulfur_transform_2d_point_f64(sulfur_mat3d transform, sulfur_vec2d point);
sulfur_vec2d sulfur_transform_2d_direction_f64(sulfur_mat3d transform, sulfur_vec2d direction);
void sulfur_transform_2d_bounds_f64(sulfur_mat3d transform,
                                    double min_x, double min_y,
                                    double max_x, double max_y,
                                    double *out_min_x, double *out_min_y,
                                    double *out_max_x, double *out_max_y);
sulfur_mat4f sulfur_transform_2d_to_mat4f(sulfur_mat3d transform);

sulfur_status sulfur_transform_points_f32(sulfur_math_context *context, sulfur_mat4f transform,
                                          const sulfur_vec3f *points, sulfur_vec3f *out,
                                          uint64_t count);
sulfur_status sulfur_transform_points_f64(sulfur_math_context *context, sulfur_mat4d transform,
                                          const sulfur_vec3d *points, sulfur_vec3d *out,
                                          uint64_t count);
sulfur_status sulfur_transform_directions_f32(sulfur_math_context *context, sulfur_mat4f transform,
                                              const sulfur_vec3f *directions, sulfur_vec3f *out,
                                              uint64_t count);
sulfur_status sulfur_transform_directions_f64(sulfur_math_context *context, sulfur_mat4d transform,
                                              const sulfur_vec3d *directions, sulfur_vec3d *out,
                                              uint64_t count);
sulfur_status sulfur_transform_rotate_mat3_batch_f32(sulfur_math_context *context,
                                                     sulfur_mat3f rotation, uint32_t iterations,
                                                     const sulfur_mat3f *in, sulfur_mat3f *out,
                                                     uint64_t count);
sulfur_status sulfur_transform_rotate_mat3_batch_f64(sulfur_math_context *context,
                                                     sulfur_mat3d rotation, uint32_t iterations,
                                                     const sulfur_mat3d *in, sulfur_mat3d *out,
                                                     uint64_t count);

#ifdef __cplusplus
}
#endif

#endif
