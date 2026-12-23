#include <sulfur/math.h>

#include <float.h>
#include <math.h>

sulfur_status sulfur_transform_view_rotation_f64(sulfur_vec3d forward, sulfur_vec3d vertical, sulfur_quatd *rotation)
{
    sulfur_vec3d f, r;
    if (sulfur_vec3d_normalize(forward,&f) != SULFUR_STATUS_SUCCESS ||
        sulfur_vec3d_normalize(sulfur_vec3d_cross(f,vertical),&r) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_vec3d up = sulfur_vec3d_cross(r,f);
    const sulfur_mat3d axes = {{r.x,up.x,-f.x,r.y,up.y,-f.y,r.z,up.z,-f.z}};
    return sulfur_quatd_from_mat3(axes,rotation);
}

sulfur_mat4d sulfur_transform_face_f64(sulfur_mat4d transform, sulfur_vec3d axis, sulfur_vec3d facing, sulfur_vec3d up)
{
    sulfur_mat4d inverse;
    if (sulfur_transform_inverse_f64(transform, &inverse) != SULFUR_STATUS_SUCCESS) {
        return transform;
    }
    facing = sulfur_transform_direction_f64(inverse, facing);
    sulfur_quatd orientation;
    sulfur_status status;
    if (axis.x == 0 && axis.y == 0 && axis.z == 0) {
        status = sulfur_transform_view_rotation_f64(sulfur_vec3d_neg(facing),
            sulfur_transform_direction_f64(inverse, up), &orientation);
    } else {
        sulfur_vec3d unit;
        if (sulfur_vec3d_normalize(axis, &unit) != SULFUR_STATUS_SUCCESS) {
            return transform;
        }
        const sulfur_vec3d z = {0,0,1};
        const sulfur_vec3d from = sulfur_vec3d_sub(z, sulfur_vec3d_scale(unit, sulfur_vec3d_dot(z, unit)));
        const sulfur_vec3d to = sulfur_vec3d_sub(facing, sulfur_vec3d_scale(unit, sulfur_vec3d_dot(facing, unit)));
        const double angle = atan2(sulfur_vec3d_dot(unit, sulfur_vec3d_cross(from, to)), sulfur_vec3d_dot(from, to));
        status = sulfur_quatd_from_axis_angle(unit, angle, &orientation);
    }
    sulfur_mat4d rotation;
    if (status != SULFUR_STATUS_SUCCESS ||
        sulfur_transform_from_quat_f64(orientation, &rotation) != SULFUR_STATUS_SUCCESS) {
        return transform;
    }
    return sulfur_transform_compose_f64(transform, rotation);
}

sulfur_vec3d sulfur_kinematic_position_f64(sulfur_vec3d position, sulfur_vec3d velocity,
    sulfur_vec3d acceleration, double seconds)
{
    return sulfur_vec3d_add(position, sulfur_vec3d_scale(
        sulfur_vec3d_add(velocity, sulfur_vec3d_scale(acceleration, .5 * seconds)), seconds));
}

bool sulfur_transform_is_affine_f64(sulfur_mat4d transform)
{
    for (size_t i = 0U; i < 12U; ++i) {
        if (!isfinite(transform.m[i])) {
            return false;
        }
    }
    return transform.m[12] == 0.0 && transform.m[13] == 0.0 && transform.m[14] == 0.0 && transform.m[15] == 1.0;
}

bool sulfur_transform_is_affine_f32(sulfur_mat4f transform)
{
    for (size_t i = 0U; i < 12U; ++i) {
        if (!isfinite(transform.m[i])) {
            return false;
        }
    }
    return transform.m[12] == 0.f && transform.m[13] == 0.f && transform.m[14] == 0.f && transform.m[15] == 1.f;
}

sulfur_mat4d sulfur_transform_widen_f32(sulfur_mat4f transform)
{
    sulfur_mat4d result;
    for (size_t i = 0U; i < 16U; ++i) {
        result.m[i] = transform.m[i];
    }
    return result;
}

sulfur_status sulfur_transform_relative_f32(sulfur_mat4d transform, sulfur_vec3d origin, sulfur_mat4f *out)
{
    if (out == NULL || !sulfur_transform_is_affine_f64(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    transform.m[3] -= origin.x;
    transform.m[7] -= origin.y;
    transform.m[11] -= origin.z;
    sulfur_mat4f result;
    for (size_t i = 0U; i < 16U; ++i) {
        if (!isfinite(transform.m[i]) || fabs(transform.m[i]) > FLT_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        result.m[i] = (float)transform.m[i];
    }
    *out = result;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_transform_spatial_f64(const sulfur_spatial_transform *transform, sulfur_mat4d *out)
{
    if (transform == NULL || out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4d rotation, basis, inverse;
    sulfur_status status = sulfur_transform_from_quat_f64(transform->rotation, &rotation);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_from_quat_f64(transform->scale_orientation, &basis);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_inverse_f64(basis, &inverse);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat4d scale = sulfur_mat4d_multiply(basis, sulfur_mat4d_multiply(sulfur_transform_scale_f64(transform->scale), inverse));
    const sulfur_mat4d linear = sulfur_mat4d_multiply(rotation, scale);
    const sulfur_vec3d translation = sulfur_vec3d_add(transform->translation,
        sulfur_vec3d_sub(transform->center, sulfur_transform_direction_f64(linear, transform->center)));
    const sulfur_mat4d result = sulfur_mat4d_multiply(sulfur_transform_translation_f64(translation), linear);
    if (!sulfur_transform_is_affine_f64(result)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *out = result;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decompose_basis(sulfur_mat4d transform, double tolerance, sulfur_vec3d axis[3], double length[3])
{
    unsigned present = 0, count = 0;
    for (unsigned i = 0; i < 3; ++i) {
        axis[i] = (sulfur_vec3d){transform.m[i], transform.m[4 + i], transform.m[8 + i]};
        length[i] = hypot(hypot(axis[i].x, axis[i].y), axis[i].z);
        if (!isfinite(length[i])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (length[i] != 0.) {
            axis[i] = (sulfur_vec3d){axis[i].x / length[i], axis[i].y / length[i], axis[i].z / length[i]};
            present = i;
            ++count;
        }
    }
    for (unsigned i = 0; i < 3; ++i) {
        if (fabs(sulfur_vec3d_dot(axis[i], axis[(i + 1) % 3])) > tolerance) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (count == 0) {
        axis[0] = (sulfur_vec3d){1, 0, 0};
        axis[1] = (sulfur_vec3d){0, 1, 0};
        axis[2] = (sulfur_vec3d){0, 0, 1};
    } else if (count == 1) {
        const sulfur_vec3d reference = fabs(axis[present].x) < 0.8 ?
            (sulfur_vec3d){1, 0, 0} : (sulfur_vec3d){0, 1, 0};
        axis[(present + 1) % 3] = sulfur_vec3d_cross(reference, axis[present]);
        const sulfur_status status = sulfur_vec3d_normalize(axis[(present + 1) % 3], &axis[(present + 1) % 3]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        axis[(present + 2) % 3] = sulfur_vec3d_cross(axis[present], axis[(present + 1) % 3]);
    } else if (count == 2) {
        for (unsigned i = 0; i < 3; ++i) {
            if (length[i] == 0.) {
                axis[i] = sulfur_vec3d_cross(axis[(i + 1) % 3], axis[(i + 2) % 3]);
            }
        }
    } else if (sulfur_vec3d_dot(axis[0], sulfur_vec3d_cross(axis[1], axis[2])) < 0.) {
        axis[0] = sulfur_vec3d_scale(axis[0], -1.);
        length[0] = -length[0];
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_transform_decompose_trs_f64(sulfur_mat4d transform,
    sulfur_vec3d *translation, sulfur_quatd *rotation, sulfur_vec3d *scale)
{
    if (translation == NULL || rotation == NULL || scale == NULL || !sulfur_transform_is_affine_f64(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d axis[3];
    double length[3];
    sulfur_status status = decompose_basis(transform, 1e-12, axis, length);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat3d basis = {{axis[0].x, axis[1].x, axis[2].x,
        axis[0].y, axis[1].y, axis[2].y, axis[0].z, axis[1].z, axis[2].z}};
    status = sulfur_quatd_from_mat3(basis, rotation);
    if (status == SULFUR_STATUS_SUCCESS) {
        *translation = (sulfur_vec3d){transform.m[3], transform.m[7], transform.m[11]};
        *scale = (sulfur_vec3d){length[0], length[1], length[2]};
    }
    return status;
}

sulfur_status sulfur_transform_decompose_trs_f32(sulfur_mat4f transform,
    sulfur_vec3f *translation, sulfur_quatf *rotation, sulfur_vec3f *scale)
{
    if (translation == NULL || rotation == NULL || scale == NULL || !sulfur_transform_is_affine_f32(transform)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d axis[3];
    double length[3];
    sulfur_status status = decompose_basis(sulfur_transform_widen_f32(transform), 1e-5, axis, length);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat3f basis = {{(float)axis[0].x, (float)axis[1].x, (float)axis[2].x,
        (float)axis[0].y, (float)axis[1].y, (float)axis[2].y,
        (float)axis[0].z, (float)axis[1].z, (float)axis[2].z}};
    const sulfur_vec3f scales = {(float)length[0], (float)length[1], (float)length[2]};
    if (!isfinite(scales.x) || !isfinite(scales.y) || !isfinite(scales.z)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    status = sulfur_quatf_from_mat3(basis, rotation);
    if (status == SULFUR_STATUS_SUCCESS) {
        *translation = (sulfur_vec3f){transform.m[3], transform.m[7], transform.m[11]};
        *scale = scales;
    }
    return status;
}

sulfur_mat4f sulfur_transform_translation_f32(sulfur_vec3f offset)
{
    return (sulfur_mat4f){{
        1.0f, 0.0f, 0.0f, offset.x,
        0.0f, 1.0f, 0.0f, offset.y,
        0.0f, 0.0f, 1.0f, offset.z,
        0.0f, 0.0f, 0.0f, 1.0f,
    }};
}

sulfur_mat4f sulfur_transform_scale_f32(sulfur_vec3f factors)
{
    return (sulfur_mat4f){{
        factors.x, 0.0f,      0.0f,      0.0f,
        0.0f,      factors.y, 0.0f,      0.0f,
        0.0f,      0.0f,      factors.z, 0.0f,
        0.0f,      0.0f,      0.0f,      1.0f,
    }};
}

sulfur_status sulfur_transform_normal_matrix_f32(sulfur_mat4f transform, sulfur_mat3f *out)
{
    if (out == NULL || transform.m[12] != 0.0f || transform.m[13] != 0.0f ||
        transform.m[14] != 0.0f || transform.m[15] != 1.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < 12U; ++i) {
        if (!isfinite(transform.m[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_vec3d first = {transform.m[0], transform.m[4], transform.m[8]};
    const sulfur_vec3d second = {transform.m[1], transform.m[5], transform.m[9]};
    const sulfur_vec3d third = {transform.m[2], transform.m[6], transform.m[10]};
    const sulfur_vec3d first_cofactor = sulfur_vec3d_cross(second, third);
    const sulfur_vec3d second_cofactor = sulfur_vec3d_cross(third, first);
    const sulfur_vec3d third_cofactor = sulfur_vec3d_cross(first, second);
    const double determinant = sulfur_vec3d_dot(first, first_cofactor);
    const double scale = fabs(first.x * first_cofactor.x) + fabs(first.y * first_cofactor.y) +
                         fabs(first.z * first_cofactor.z);
    if (fabs(determinant) <= 8.0 * DBL_EPSILON * scale) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const double values[] = {
        first_cofactor.x, second_cofactor.x, third_cofactor.x,
        first_cofactor.y, second_cofactor.y, third_cofactor.y,
        first_cofactor.z, second_cofactor.z, third_cofactor.z,
    };
    sulfur_mat3f matrix;
    for (size_t i = 0U; i < 9U; ++i) {
        double component = values[i] / determinant;
        if (!isfinite(component) || fabs(component) > FLT_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        matrix.m[i] = (float)component;
    }
    *out = matrix;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_mat3d sulfur_transform_2d_translation_f64(double tx, double ty)
{
    return (sulfur_mat3d){{
        1.0, 0.0, tx,
        0.0, 1.0, ty,
        0.0, 0.0, 1.0,
    }};
}

sulfur_mat3d sulfur_transform_2d_scale_f64(double sx, double sy)
{
    return (sulfur_mat3d){{
        sx,  0.0, 0.0,
        0.0, sy,  0.0,
        0.0, 0.0, 1.0,
    }};
}

sulfur_mat3d sulfur_transform_2d_rotation_f64(double radians)
{
    const double c = cos(radians);
    const double s = sin(radians);
    return (sulfur_mat3d){{
        c,   -s,  0.0,
        s,   c,   0.0,
        0.0, 0.0, 1.0,
    }};
}

sulfur_mat3d sulfur_transform_2d_rotation_about_f64(double radians, double cx, double cy)
{
    return sulfur_mat3d_multiply(
        sulfur_transform_2d_translation_f64(cx, cy),
        sulfur_mat3d_multiply(
            sulfur_transform_2d_rotation_f64(radians),
            sulfur_transform_2d_translation_f64(-cx, -cy)));
}

sulfur_mat3d sulfur_transform_2d_skew_x_f64(double radians)
{
    return (sulfur_mat3d){{
        1.0, tan(radians), 0.0,
        0.0, 1.0,          0.0,
        0.0, 0.0,          1.0,
    }};
}

sulfur_mat3d sulfur_transform_2d_skew_y_f64(double radians)
{
    return (sulfur_mat3d){{
        1.0,          0.0, 0.0,
        tan(radians), 1.0, 0.0,
        0.0,          0.0, 1.0,
    }};
}

sulfur_mat3d sulfur_transform_2d_matrix_f64(double a, double b, double c,
                                            double d, double e, double f)
{
    return (sulfur_mat3d){{
        a,   c,   e,
        b,   d,   f,
        0.0, 0.0, 1.0,
    }};
}

sulfur_vec2d sulfur_transform_2d_point_f64(sulfur_mat3d transform, sulfur_vec2d point)
{
    return (sulfur_vec2d){
        transform.m[0] * point.x + transform.m[1] * point.y + transform.m[2],
        transform.m[3] * point.x + transform.m[4] * point.y + transform.m[5],
    };
}

sulfur_vec2d sulfur_transform_2d_direction_f64(sulfur_mat3d transform, sulfur_vec2d direction)
{
    return (sulfur_vec2d){
        transform.m[0] * direction.x + transform.m[1] * direction.y,
        transform.m[3] * direction.x + transform.m[4] * direction.y,
    };
}

void sulfur_transform_2d_bounds_f64(sulfur_mat3d transform,
                                    double min_x, double min_y,
                                    double max_x, double max_y,
                                    double *out_min_x, double *out_min_y,
                                    double *out_max_x, double *out_max_y)
{
    const sulfur_vec2d corners[4] = {
        sulfur_transform_2d_point_f64(transform, (sulfur_vec2d){min_x, min_y}),
        sulfur_transform_2d_point_f64(transform, (sulfur_vec2d){max_x, min_y}),
        sulfur_transform_2d_point_f64(transform, (sulfur_vec2d){min_x, max_y}),
        sulfur_transform_2d_point_f64(transform, (sulfur_vec2d){max_x, max_y}),
    };
    double bx0 = corners[0].x;
    double by0 = corners[0].y;
    double bx1 = corners[0].x;
    double by1 = corners[0].y;
    for (size_t i = 1U; i < 4U; ++i) {
        if (corners[i].x < bx0) {
            bx0 = corners[i].x;
        }
        if (corners[i].y < by0) {
            by0 = corners[i].y;
        }
        if (corners[i].x > bx1) {
            bx1 = corners[i].x;
        }
        if (corners[i].y > by1) {
            by1 = corners[i].y;
        }
    }
    if (out_min_x != NULL) {
        *out_min_x = bx0;
    }
    if (out_min_y != NULL) {
        *out_min_y = by0;
    }
    if (out_max_x != NULL) {
        *out_max_x = bx1;
    }
    if (out_max_y != NULL) {
        *out_max_y = by1;
    }
}

sulfur_mat4f sulfur_transform_2d_to_mat4f(sulfur_mat3d transform)
{
    return (sulfur_mat4f){{
        (float)transform.m[0], (float)transform.m[1], 0.0f, (float)transform.m[2],
        (float)transform.m[3], (float)transform.m[4], 0.0f, (float)transform.m[5],
        0.0f,                  0.0f,                  1.0f, 0.0f,
        0.0f,                  0.0f,                  0.0f, 1.0f,
    }};
}
sulfur_mat4d sulfur_transform_translation_f64(sulfur_vec3d offset)
{
    return (sulfur_mat4d){{
        1.0, 0.0, 0.0, offset.x,
        0.0, 1.0, 0.0, offset.y,
        0.0, 0.0, 1.0, offset.z,
        0.0, 0.0, 0.0, 1.0,
    }};
}

sulfur_mat4f sulfur_transform_scale_uniform_f32(float factor)
{
    return sulfur_transform_scale_f32((sulfur_vec3f){factor, factor, factor});
}

sulfur_mat4d sulfur_transform_scale_uniform_f64(double factor)
{
    return sulfur_transform_scale_f64((sulfur_vec3d){factor, factor, factor});
}

sulfur_mat4d sulfur_transform_scale_f64(sulfur_vec3d factors)
{
    return (sulfur_mat4d){{
        factors.x, 0.0,       0.0,       0.0,
        0.0,       factors.y, 0.0,       0.0,
        0.0,       0.0,       factors.z, 0.0,
        0.0,       0.0,       0.0,       1.0,
    }};
}

sulfur_mat4f sulfur_transform_rotate_x_f32(float radians)
{
    const float c = cosf(radians);
    const float s = sinf(radians);
    return (sulfur_mat4f){{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, c,    -s,   0.0f,
        0.0f, s,    c,    0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    }};
}

sulfur_mat4d sulfur_transform_rotate_x_f64(double radians)
{
    const double c = cos(radians);
    const double s = sin(radians);
    return (sulfur_mat4d){{
        1.0, 0.0, 0.0, 0.0,
        0.0, c,   -s,  0.0,
        0.0, s,   c,   0.0,
        0.0, 0.0, 0.0, 1.0,
    }};
}

sulfur_mat4f sulfur_transform_rotate_y_f32(float radians)
{
    const float c = cosf(radians);
    const float s = sinf(radians);
    return (sulfur_mat4f){{
        c,    0.0f, s,    0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        -s,   0.0f, c,    0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    }};
}

sulfur_mat4d sulfur_transform_rotate_y_f64(double radians)
{
    const double c = cos(radians);
    const double s = sin(radians);
    return (sulfur_mat4d){{
        c,   0.0, s,   0.0,
        0.0, 1.0, 0.0, 0.0,
        -s,  0.0, c,   0.0,
        0.0, 0.0, 0.0, 1.0,
    }};
}

sulfur_mat4f sulfur_transform_rotate_z_f32(float radians)
{
    const float c = cosf(radians);
    const float s = sinf(radians);
    return (sulfur_mat4f){{
        c,    -s,   0.0f, 0.0f,
        s,    c,    0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    }};
}

sulfur_mat4d sulfur_transform_rotate_z_f64(double radians)
{
    const double c = cos(radians);
    const double s = sin(radians);
    return (sulfur_mat4d){{
        c,   -s,  0.0, 0.0,
        s,   c,   0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0,
    }};
}

sulfur_status sulfur_transform_rotate_axis_f32(sulfur_vec3f axis, float radians, sulfur_mat4f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatf q;
    const sulfur_status status = sulfur_quatf_from_axis_angle(axis, radians, &q);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return sulfur_quatf_to_mat4(q, out);
}

sulfur_status sulfur_transform_rotate_axis_f64(sulfur_vec3d axis, double radians, sulfur_mat4d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_quatd q;
    const sulfur_status status = sulfur_quatd_from_axis_angle(axis, radians, &q);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return sulfur_quatd_to_mat4(q, out);
}

sulfur_status sulfur_transform_from_quat_f32(sulfur_quatf rotation, sulfur_mat4f *out)
{
    return sulfur_quatf_to_mat4(rotation, out);
}

sulfur_status sulfur_transform_from_quat_f64(sulfur_quatd rotation, sulfur_mat4d *out)
{
    return sulfur_quatd_to_mat4(rotation, out);
}

sulfur_status sulfur_transform_perspective_f32(float vertical_fov_radians,
                                               float aspect, float near_plane,
                                               float far_plane, sulfur_mat4f *out)
{
    if (out == NULL || !isfinite(vertical_fov_radians) ||
        !isfinite(aspect) || !isfinite(near_plane) || !(far_plane > near_plane) ||
        vertical_fov_radians <= 0.0f || vertical_fov_radians >= 3.14159265f ||
        aspect <= 0.0f || near_plane <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float focal = 1.0f / tanf(vertical_fov_radians * 0.5f);
    const float depth = isinf(far_plane) ? -1.0f : far_plane / (near_plane - far_plane);
    sulfur_mat4f projection = {{
        focal / aspect, 0.0f, 0.0f, 0.0f,
        0.0f, -focal, 0.0f, 0.0f,
        0.0f, 0.0f, depth, depth * near_plane,
        0.0f, 0.0f, -1.0f, 0.0f,
    }};
    for (size_t i = 0U; i < 16U; ++i) {
        if (!isfinite(projection.m[i])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    *out = projection;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_transform_orthographic_f32(float left, float right,
                                                float bottom, float top,
                                                float near_plane, float far_plane,
                                                sulfur_mat4f *out)
{
    if (out == NULL || !isfinite(left) || !isfinite(right) ||
        !isfinite(bottom) || !isfinite(top) || !isfinite(near_plane) ||
        !isfinite(far_plane) || left == right || bottom == top ||
        near_plane < 0.0f || far_plane <= near_plane) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4f projection = {{
        2.0f / (right - left), 0.0f, 0.0f, -(right + left) / (right - left),
        0.0f, -2.0f / (top - bottom), 0.0f, (top + bottom) / (top - bottom),
        0.0f, 0.0f, 1.0f / (near_plane - far_plane),
        near_plane / (near_plane - far_plane),
        0.0f, 0.0f, 0.0f, 1.0f,
    }};
    for (size_t i = 0U; i < 16U; ++i) {
        if (!isfinite(projection.m[i])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    *out = projection;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_mat4f sulfur_transform_compose_f32(sulfur_mat4f outer, sulfur_mat4f inner)
{
    return sulfur_mat4f_multiply(outer, inner);
}

sulfur_mat4d sulfur_transform_compose_f64(sulfur_mat4d outer, sulfur_mat4d inner)
{
    return sulfur_mat4d_multiply(outer, inner);
}

sulfur_status sulfur_transform_inverse_f32(sulfur_mat4f transform, sulfur_mat4f *out)
{
    return sulfur_mat4f_inverse(transform, out);
}

sulfur_status sulfur_transform_inverse_f64(sulfur_mat4d transform, sulfur_mat4d *out)
{
    return sulfur_mat4d_inverse(transform, out);
}

sulfur_status sulfur_transform_point_f32(sulfur_mat4f transform, sulfur_vec3f point,
                                         sulfur_vec3f *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_vec4f h = sulfur_mat4f_mul_vec(transform,
                                                (sulfur_vec4f){point.x, point.y, point.z, 1.0f});
    if (h.w == 0.0f || !isfinite(h.w)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (h.w == 1.0f) {
        *out = (sulfur_vec3f){h.x, h.y, h.z};
    } else {
        *out = (sulfur_vec3f){h.x / h.w, h.y / h.w, h.z / h.w};
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_transform_point_f64(sulfur_mat4d transform, sulfur_vec3d point,
                                         sulfur_vec3d *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_vec4d h = sulfur_mat4d_mul_vec(transform,
                                                (sulfur_vec4d){point.x, point.y, point.z, 1.0});
    if (h.w == 0.0 || !isfinite(h.w)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (h.w == 1.0) {
        *out = (sulfur_vec3d){h.x, h.y, h.z};
    } else {
        *out = (sulfur_vec3d){h.x / h.w, h.y / h.w, h.z / h.w};
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_vec3f sulfur_transform_direction_f32(sulfur_mat4f transform, sulfur_vec3f direction)
{
    return (sulfur_vec3f){
        transform.m[0] * direction.x + transform.m[1] * direction.y + transform.m[2] * direction.z,
        transform.m[4] * direction.x + transform.m[5] * direction.y + transform.m[6] * direction.z,
        transform.m[8] * direction.x + transform.m[9] * direction.y + transform.m[10] * direction.z,
    };
}

sulfur_vec3d sulfur_transform_direction_f64(sulfur_mat4d transform, sulfur_vec3d direction)
{
    return (sulfur_vec3d){
        transform.m[0] * direction.x + transform.m[1] * direction.y + transform.m[2] * direction.z,
        transform.m[4] * direction.x + transform.m[5] * direction.y + transform.m[6] * direction.z,
        transform.m[8] * direction.x + transform.m[9] * direction.y + transform.m[10] * direction.z,
    };
}
