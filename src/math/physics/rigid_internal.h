#ifndef SULFUR_RIGID_INTERNAL_H
#define SULFUR_RIGID_INTERNAL_H

#include <sulfur/physics.h>

typedef struct rigid_shape {
    sulfur_physics_shape description;
    sulfur_vec3d *vertices;
    uint32_t *indices;
    double radius;
} rigid_shape;

typedef struct rigid_proxy {
    const sulfur_physics_shape *shape;
    sulfur_physics_pose pose;
    const sulfur_vec3d *triangle;
    unsigned dimensions;
} rigid_proxy;

typedef struct rigid_motion {
    sulfur_vec3d translation, angular, pivot;
    double radius;
} rigid_motion;

typedef struct rigid_body {
    sulfur_physics_body id;
    sulfur_physics_body_state state;
    rigid_shape *shapes;
    uint32_t shape_count;
    sulfur_physics_material material;
    sulfur_vec3d inverse_inertia, inertia, specified_inertia, force, torque;
    sulfur_physics_pose target;
    double mass, inverse_mass, radius, quiet_time, target_remaining;
    uint64_t layers, mask;
    bool trigger, continuous, allow_sleep;
} rigid_body;

typedef struct rigid_joint {
    sulfur_physics_joint id;
    sulfur_physics_joint_description description;
    sulfur_quatd relative_rotation;
} rigid_joint;

typedef struct rigid_buffer {
    void *data;
    size_t capacity;
} rigid_buffer;

bool sulfur_rigid_finite(sulfur_vec3d vector);
sulfur_vec3d sulfur_rigid_rotate(sulfur_quatd rotation, sulfur_vec3d vector);
sulfur_vec3d sulfur_rigid_unit(sulfur_vec3d vector, sulfur_vec3d fallback);
sulfur_status sulfur_rigid_pose(sulfur_physics_pose *pose, unsigned dimensions);
sulfur_status sulfur_rigid_shape_copy(const sulfur_physics_shape *shape,
    unsigned dimensions, sulfur_physics_motion motion, rigid_shape *owned);
sulfur_status sulfur_rigid_shape_validate(sulfur_physics_shape *shape,
    unsigned dimensions, sulfur_physics_motion motion);
rigid_proxy sulfur_rigid_proxy(const sulfur_physics_shape *shape, sulfur_physics_pose pose,
    unsigned dimensions);
sulfur_aabbd sulfur_rigid_bounds(rigid_proxy proxy);
sulfur_aabbd sulfur_rigid_bounds_merge(sulfur_aabbd a, sulfur_aabbd b);
void sulfur_rigid_contacts(rigid_proxy a, rigid_proxy b, double tolerance, uint32_t shape_a,
    uint32_t shape_b, sulfur_physics_manifold *manifold);
bool sulfur_rigid_cast(rigid_proxy a, rigid_proxy b, rigid_motion motion_a,
    rigid_motion motion_b, double tolerance, uint32_t iterations, bool initial,
    sulfur_convex_proximity_f64 *proximity, double *fraction);

#endif
