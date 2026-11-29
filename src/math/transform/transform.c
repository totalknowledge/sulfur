#ifdef SULFUR_CURVES_ONLY
#include <sulfur/math/transform.h>
#include <math.h>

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
    return sulfur_mat3d_mul(
        sulfur_transform_2d_translation_f64(cx, cy),
        sulfur_mat3d_mul(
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
#else
#include "math/math_internal.h"

#include <float.h>
#include <math.h>

#include "src/math/transform/transform_op_fp32.inc"
#include "src/math/transform/transform_op_fp64.inc"

enum {
    TRANSFORM_OP_POINTS = 0U,
    TRANSFORM_OP_DIRECTIONS = 1U,
    TRANSFORM_OP_ROTATE_MAT3 = 2U,
};

typedef struct transform_push {
    uint32_t count;
    uint32_t opcode;
    uint32_t iterations;
    uint32_t pad;
} transform_push;

typedef struct transform_state {
    uint32_t opcode;
    uint32_t iterations;
} transform_state;

sulfur_mat4f sulfur_transform_translation_f32(sulfur_vec3f offset)
{
    return (sulfur_mat4f){{
        1.0f, 0.0f, 0.0f, offset.x,
        0.0f, 1.0f, 0.0f, offset.y,
        0.0f, 0.0f, 1.0f, offset.z,
        0.0f, 0.0f, 0.0f, 1.0f,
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

sulfur_mat4f sulfur_transform_scale_f32(sulfur_vec3f factors)
{
    return (sulfur_mat4f){{
        factors.x, 0.0f,      0.0f,      0.0f,
        0.0f,      factors.y, 0.0f,      0.0f,
        0.0f,      0.0f,      factors.z, 0.0f,
        0.0f,      0.0f,      0.0f,      1.0f,
    }};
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
        !isfinite(aspect) || !isfinite(near_plane) || !isfinite(far_plane) ||
        vertical_fov_radians <= 0.0f || vertical_fov_radians >= 3.14159265f ||
        aspect <= 0.0f || near_plane <= 0.0f || far_plane <= near_plane) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float focal = 1.0f / tanf(vertical_fov_radians * 0.5f);
    sulfur_mat4f projection = {{
        focal / aspect, 0.0f, 0.0f, 0.0f,
        0.0f, -focal, 0.0f, 0.0f,
        0.0f, 0.0f, far_plane / (near_plane - far_plane),
        far_plane * near_plane / (near_plane - far_plane),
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
        near_plane <= 0.0f || far_plane <= near_plane) {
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
    return sulfur_mat4f_mul(outer, inner);
}

sulfur_mat4d sulfur_transform_compose_f64(sulfur_mat4d outer, sulfur_mat4d inner)
{
    return sulfur_mat4d_mul(outer, inner);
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

sulfur_vec3d sulfur_transform_direction_f64(sulfur_mat4d transform, sulfur_vec3d direction)
{
    return (sulfur_vec3d){
        transform.m[0] * direction.x + transform.m[1] * direction.y + transform.m[2] * direction.z,
        transform.m[4] * direction.x + transform.m[5] * direction.y + transform.m[6] * direction.z,
        transform.m[8] * direction.x + transform.m[9] * direction.y + transform.m[10] * direction.z,
    };
}

static sulfur_status transform_partition(void *user, uint64_t first, uint32_t count,
                                         void *push, uint32_t size, uint32_t workgroups[3])
{
    const transform_state *state = user;
    (void)first;
    if (size != sizeof(transform_push)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    transform_push *params = push;
    params->count = count;
    params->opcode = state->opcode;
    params->iterations = state->iterations;
    params->pad = 0U;
    workgroups[0] = (count - 1U) / 256U + 1U;
    workgroups[1] = 1U;
    workgroups[2] = 1U;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status transform_bulk_run(sulfur_math_context *context, uint32_t opcode, bool fp64,
                                        const void *matrix_data, uint64_t matrix_bytes,
                                        uint32_t iterations, const void *in, void *out,
                                        uint64_t count)
{
    if (matrix_data == NULL || in == NULL || out == NULL || count == 0U ||
        (opcode == TRANSFORM_OP_ROTATE_MAT3 && iterations == 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t stride = opcode == TRANSFORM_OP_ROTATE_MAT3
        ? (fp64 ? sizeof(sulfur_mat3d) : sizeof(sulfur_mat3f))
        : (fp64 ? sizeof(sulfur_vec3d) : sizeof(sulfur_vec3f));
    uint64_t bytes = 0U;
    if (!sulfur_math_mul_u64(count, stride, &bytes) || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (sulfur_math_ranges_partial_overlap(in, out, bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double work_ops = opcode == TRANSFORM_OP_ROTATE_MAT3
        ? (double)count * (double)iterations * 45.0
        : (double)count * (opcode == TRANSFORM_OP_POINTS ? 24.0 : 15.0);
    if (sulfur_math_should_schedule(context, SULFUR_MATH_CLASS_TRANSFORM, fp64,
                                    work_ops, bytes * 2U + matrix_bytes)) {
        const sulfur_compute_binding_desc descs[3] = {
            {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 1U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
            {.binding = 2U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_desc prog_desc = {
            .spirv = fp64 ? (const void *)sulfur_math_transform_op_fp64_spirv :
                            (const void *)sulfur_math_transform_op_fp32_spirv,
            .spirv_size = fp64 ? sizeof(sulfur_math_transform_op_fp64_spirv) :
                                 sizeof(sulfur_math_transform_op_fp32_spirv),
            .entry_point = "main",
            .bindings = descs,
            .binding_count = 3U,
            .push_constant_size = sizeof(transform_push),
            .local_size = {256U, 1U, 1U},
            .required_features = {.float_64 = fp64},
        };
        sulfur_compute_program *program = NULL;
        const sulfur_math_program_id id = fp64 ? SULFUR_MATH_PROG_TRANSFORM_F64 :
                                                 SULFUR_MATH_PROG_TRANSFORM_F32;
        if (sulfur_math_get_program(context, id, &prog_desc, &program) == SULFUR_STATUS_SUCCESS) {
            const sulfur_scheduler_binding bindings[3] = {
                {.binding = 0U, .input = in, .bytes_per_element = stride},
                {.binding = 1U, .input = matrix_data, .shared_bytes = matrix_bytes},
                {.binding = 2U, .output = out, .bytes_per_element = stride},
            };
            transform_state state = {.opcode = opcode, .iterations = iterations};
            const sulfur_scheduler_workload workload = {
                .program = program,
                .element_count = count,
                .bindings = bindings,
                .binding_count = 3U,
                .partition = transform_partition,
                .user = &state,
                .profile_key = ((uint64_t)fp64 << 48U) | ((uint64_t)opcode << 32U) | iterations,
            };
            const sulfur_status sched = sulfur_math_execute_scheduled(
                context, SULFUR_MATH_CLASS_TRANSFORM, fp64, work_ops,
                bytes * 2U + matrix_bytes, &workload);
            if (sched == SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_SUCCESS;
            }
            if (sched != SULFUR_STATUS_UNSUPPORTED) {
                return sched;
            }
        }
    }
    const double started = sulfur_math_now();
    if (opcode == TRANSFORM_OP_POINTS && !fp64) {
        const sulfur_mat4f m = *(const sulfur_mat4f *)matrix_data;
        const sulfur_vec3f *src = in;
        sulfur_vec3f *dst = out;
        for (uint64_t i = 0U; i < count; ++i) {
            const sulfur_status st = sulfur_transform_point_f32(m, src[i], &dst[i]);
            if (st != SULFUR_STATUS_SUCCESS) {
                return st;
            }
        }
    } else if (opcode == TRANSFORM_OP_POINTS) {
        const sulfur_mat4d m = *(const sulfur_mat4d *)matrix_data;
        const sulfur_vec3d *src = in;
        sulfur_vec3d *dst = out;
        for (uint64_t i = 0U; i < count; ++i) {
            const sulfur_status st = sulfur_transform_point_f64(m, src[i], &dst[i]);
            if (st != SULFUR_STATUS_SUCCESS) {
                return st;
            }
        }
    } else if (opcode == TRANSFORM_OP_DIRECTIONS && !fp64) {
        const sulfur_mat4f m = *(const sulfur_mat4f *)matrix_data;
        const sulfur_vec3f *src = in;
        sulfur_vec3f *dst = out;
        for (uint64_t i = 0U; i < count; ++i) {
            dst[i] = sulfur_transform_direction_f32(m, src[i]);
        }
    } else if (opcode == TRANSFORM_OP_DIRECTIONS) {
        const sulfur_mat4d m = *(const sulfur_mat4d *)matrix_data;
        const sulfur_vec3d *src = in;
        sulfur_vec3d *dst = out;
        for (uint64_t i = 0U; i < count; ++i) {
            dst[i] = sulfur_transform_direction_f64(m, src[i]);
        }
    } else if (!fp64) {
        const sulfur_mat3f r = *(const sulfur_mat3f *)matrix_data;
        const sulfur_mat3f *src = in;
        sulfur_mat3f *dst = out;
        for (uint64_t i = 0U; i < count; ++i) {
            sulfur_mat3f cur = src[i];
            for (uint32_t it = 0U; it < iterations; ++it) {
                cur = sulfur_mat3f_mul(r, cur);
            }
            dst[i] = cur;
        }
    } else {
        const sulfur_mat3d r = *(const sulfur_mat3d *)matrix_data;
        const sulfur_mat3d *src = in;
        sulfur_mat3d *dst = out;
        for (uint64_t i = 0U; i < count; ++i) {
            sulfur_mat3d cur = src[i];
            for (uint32_t it = 0U; it < iterations; ++it) {
                cur = sulfur_mat3d_mul(r, cur);
            }
            dst[i] = cur;
        }
    }
    sulfur_math_record_native(context, SULFUR_MATH_CLASS_TRANSFORM, fp64,
                              work_ops, bytes * 2U + matrix_bytes, sulfur_math_now() - started);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_transform_points_f32(sulfur_math_context *context, sulfur_mat4f transform,
                                          const sulfur_vec3f *points, sulfur_vec3f *out,
                                          uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_POINTS, false, &transform,
                              sizeof(transform), 1U, points, out, count);
}

sulfur_status sulfur_transform_points_f64(sulfur_math_context *context, sulfur_mat4d transform,
                                          const sulfur_vec3d *points, sulfur_vec3d *out,
                                          uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_POINTS, true, &transform,
                              sizeof(transform), 1U, points, out, count);
}

sulfur_status sulfur_transform_directions_f32(sulfur_math_context *context, sulfur_mat4f transform,
                                              const sulfur_vec3f *directions, sulfur_vec3f *out,
                                              uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_DIRECTIONS, false, &transform,
                              sizeof(transform), 1U, directions, out, count);
}

sulfur_status sulfur_transform_directions_f64(sulfur_math_context *context, sulfur_mat4d transform,
                                              const sulfur_vec3d *directions, sulfur_vec3d *out,
                                              uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_DIRECTIONS, true, &transform,
                              sizeof(transform), 1U, directions, out, count);
}

sulfur_status sulfur_transform_rotate_mat3_batch_f32(sulfur_math_context *context,
                                                     sulfur_mat3f rotation, uint32_t iterations,
                                                     const sulfur_mat3f *in, sulfur_mat3f *out,
                                                     uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_ROTATE_MAT3, false, &rotation,
                              sizeof(rotation), iterations, in, out, count);
}

sulfur_status sulfur_transform_rotate_mat3_batch_f64(sulfur_math_context *context,
                                                     sulfur_mat3d rotation, uint32_t iterations,
                                                     const sulfur_mat3d *in, sulfur_mat3d *out,
                                                     uint64_t count)
{
    return transform_bulk_run(context, TRANSFORM_OP_ROTATE_MAT3, true, &rotation,
                              sizeof(rotation), iterations, in, out, count);
}
#endif
