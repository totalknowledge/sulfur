#ifndef SULFUR_MATH_COORDINATE_H
#define SULFUR_MATH_COORDINATE_H

#include <sulfur/math/transform.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_coordinate_kind {
    SULFUR_COORDINATE_CARTESIAN_3D,
    SULFUR_COORDINATE_CARTESIAN_2D,
    SULFUR_COORDINATE_POLAR,
    SULFUR_COORDINATE_CYLINDRICAL,
    SULFUR_COORDINATE_SPHERICAL,
    SULFUR_COORDINATE_GEODETIC,
    SULFUR_COORDINATE_CUSTOM,
} sulfur_coordinate_kind;

typedef enum sulfur_coordinate_operation {
    SULFUR_COORDINATE_FORWARD,
    SULFUR_COORDINATE_INVERSE,
    SULFUR_COORDINATE_NORMALIZE,
    SULFUR_COORDINATE_JACOBIAN,
    SULFUR_COORDINATE_INVERSE_JACOBIAN,
    SULFUR_COORDINATE_METRIC,
} sulfur_coordinate_operation;

typedef sulfur_status (*sulfur_coordinate_map_function)(const double *input, double *output, void *user);
typedef sulfur_status (*sulfur_coordinate_validate_function)(const double *point, void *user);
typedef bool (*sulfur_coordinate_singular_function)(const double *point, void *user);

typedef struct sulfur_coordinate_custom {
    size_t dimensions, embedding_dimensions;
    sulfur_coordinate_map_function forward, inverse, normalize;
    sulfur_coordinate_map_function jacobian, inverse_jacobian, metric;
    sulfur_coordinate_validate_function validate;
    sulfur_coordinate_singular_function singular;
    const double *periods;
    void *user;
    bool thread_safe;
} sulfur_coordinate_custom;

typedef struct sulfur_coordinate_system {
    sulfur_coordinate_kind kind;
    double equatorial_radius, polar_radius;
    const sulfur_coordinate_custom *custom;
} sulfur_coordinate_system;

size_t sulfur_coordinate_dimensions(const sulfur_coordinate_system *system);
size_t sulfur_coordinate_embedding_dimensions(const sulfur_coordinate_system *system);
bool sulfur_coordinate_supports(const sulfur_coordinate_system *system, sulfur_coordinate_operation operation);
sulfur_status sulfur_coordinate_validate_f64(const sulfur_coordinate_system *system, const double *point);
sulfur_status sulfur_coordinate_period(const sulfur_coordinate_system *system, size_t component, double *period);
sulfur_status sulfur_coordinate_is_singular(const sulfur_coordinate_system *system, const double *point, bool *singular);
sulfur_status sulfur_coordinate_evaluate_f64(const sulfur_coordinate_system *system,
    sulfur_coordinate_operation operation, const double *input, double *output);
sulfur_status sulfur_coordinate_convert_f64(const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const double *input, double *output);
sulfur_status sulfur_coordinate_adm_to_polar_f64(const double xyz[3], double azimuth_elevation_distance[3]);
sulfur_status sulfur_coordinate_convert_bulk_f64(const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const double *input, double *output, size_t count);
sulfur_status sulfur_coordinate_convert_f32(const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const float *input, float *output);
sulfur_status sulfur_coordinate_convert_bulk_f32(const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const float *input, float *output, size_t count);

sulfur_status sulfur_coordinate_convert_scheduled_f64(sulfur_math_context *context,
    const sulfur_coordinate_system *from, const sulfur_coordinate_system *to,
    const double *input, double *output, size_t count);

typedef enum sulfur_coordinate_quantity {
    SULFUR_COORDINATE_DISPLACEMENT,
    SULFUR_COORDINATE_DIRECTION,
    SULFUR_COORDINATE_VELOCITY,
    SULFUR_COORDINATE_NORMAL,
    SULFUR_COORDINATE_ACCELERATION,
    SULFUR_COORDINATE_FORCE,
    SULFUR_COORDINATE_ANGULAR_VELOCITY,
    SULFUR_COORDINATE_TORQUE,
} sulfur_coordinate_quantity;

sulfur_status sulfur_coordinate_vector_f64(const sulfur_coordinate_system *system, sulfur_vec3d point,
    sulfur_coordinate_quantity quantity, sulfur_vec3d native, sulfur_vec3d *cartesian);
sulfur_status sulfur_coordinate_measure_f64(const sulfur_coordinate_system *system, sulfur_vec3d point,
    unsigned dimension, const sulfur_vec3d *directions, double *measure);

sulfur_status sulfur_coordinate_axes_transform_f64(const int from[3], const int to[3],
    double scale, sulfur_mat4d *transform);
sulfur_status sulfur_coordinate_transform_vector_f64(sulfur_mat4d transform, sulfur_coordinate_quantity quantity,
    sulfur_vec3d vector, sulfur_vec3d *result);

typedef struct sulfur_reference_frame sulfur_reference_frame;
typedef sulfur_status (*sulfur_reference_motion_function)(double time, sulfur_mat4d *offset, void *user);
typedef sulfur_status (*sulfur_reference_derivatives_function)(double time, sulfur_mat4d *first,
    sulfur_mat4d *second, void *user);

struct sulfur_reference_frame {
    const sulfur_reference_frame *parent;
    const sulfur_coordinate_system *coordinates;
    sulfur_vec3d origin;
    sulfur_quatd orientation;
    double units;
    sulfur_reference_motion_function motion;
    void *user;
    uint64_t revision;
    sulfur_reference_derivatives_function derivatives;
};

sulfur_status sulfur_reference_frame_resolve(const sulfur_reference_frame *frame, double time, sulfur_mat4d *world);
sulfur_status sulfur_reference_frame_convert(const sulfur_reference_frame *from, const sulfur_reference_frame *to,
    double time, sulfur_vec3d point, sulfur_vec3d *result);
typedef struct sulfur_spatial_kinematics {
    sulfur_vec3d position, velocity, acceleration;
} sulfur_spatial_kinematics;

sulfur_status sulfur_reference_frame_kinematics(const sulfur_reference_frame *frame, double time,
    const sulfur_spatial_kinematics *native, bool acceleration, sulfur_spatial_kinematics *world);
sulfur_status sulfur_reference_frame_information(const sulfur_reference_frame *frame, uint64_t *revision, bool *moving);

#ifdef __cplusplus
}
#endif
#endif
