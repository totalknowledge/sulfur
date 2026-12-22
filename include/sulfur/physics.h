#ifndef SULFUR_PHYSICS_H
#define SULFUR_PHYSICS_H

#include <sulfur/event.h>
#include <sulfur/math/geometry.h>
#include <sulfur/math/quaternion.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_physics_context sulfur_physics_context;
typedef struct sulfur_physics_world sulfur_physics_world;
typedef uint64_t sulfur_physics_body;
typedef uint64_t sulfur_physics_joint;

typedef enum sulfur_physics_dimension {
    SULFUR_PHYSICS_3D,
    SULFUR_PHYSICS_2D,
} sulfur_physics_dimension;

typedef enum sulfur_physics_precision {
    SULFUR_PHYSICS_FLOAT64,
    SULFUR_PHYSICS_FLOAT32,
} sulfur_physics_precision;

typedef struct sulfur_physics_pose {
    sulfur_vec3d position;
    sulfur_quatd rotation;
} sulfur_physics_pose;

typedef struct sulfur_physics_world_configuration {
    sulfur_physics_dimension dimension;
    sulfur_physics_precision precision;
    sulfur_vec3d gravity;
    int axes[3];
    double meters_per_unit, kilograms_per_unit, seconds_per_unit;
    double fixed_step, contact_tolerance, sleep_time, sleep_linear_speed, sleep_angular_speed;
    uint32_t max_steps, substeps, solver_iterations, ccd_iterations;
} sulfur_physics_world_configuration;

typedef enum sulfur_physics_shape_kind {
    SULFUR_PHYSICS_SPHERE,
    SULFUR_PHYSICS_CIRCLE,
    SULFUR_PHYSICS_BOX,
    SULFUR_PHYSICS_CAPSULE,
    SULFUR_PHYSICS_PLANE,
    SULFUR_PHYSICS_CONVEX_HULL,
    SULFUR_PHYSICS_TRIANGLE_MESH,
} sulfur_physics_shape_kind;

typedef struct sulfur_physics_shape {
    sulfur_physics_shape_kind kind;
    sulfur_physics_pose local;
    union {
        double radius;
        sulfur_vec3d half_extents;
        struct { double radius, half_length; } capsule;
        struct { sulfur_vec3d normal; double offset; } plane;
        struct { const sulfur_vec3d *vertices; uint32_t vertex_count; } hull;
        struct {
            const sulfur_vec3d *vertices;
            const uint32_t *indices;
            uint32_t vertex_count, index_count;
        } mesh;
    };
} sulfur_physics_shape;

typedef enum sulfur_physics_motion {
    SULFUR_PHYSICS_STATIC,
    SULFUR_PHYSICS_DYNAMIC,
    SULFUR_PHYSICS_KINEMATIC,
} sulfur_physics_motion;

typedef struct sulfur_physics_material {
    double friction, restitution, linear_damping, angular_damping;
} sulfur_physics_material;

typedef struct sulfur_physics_body_description {
    sulfur_physics_motion motion;
    sulfur_physics_pose pose;
    sulfur_vec3d linear_velocity, angular_velocity;
    double mass;
    sulfur_vec3d inertia;
    sulfur_physics_material material;
    const sulfur_physics_shape *shapes;
    uint32_t shape_count;
    uint64_t layers, mask;
    bool trigger, continuous, allow_sleep;
} sulfur_physics_body_description;

typedef struct sulfur_physics_body_state {
    sulfur_physics_motion motion;
    sulfur_physics_pose pose;
    sulfur_vec3d linear_velocity, angular_velocity, linear_acceleration, angular_acceleration;
    bool sleeping;
} sulfur_physics_body_state;

typedef struct sulfur_physics_contact {
    sulfur_vec3d point, normal;
    double penetration, normal_impulse;
    uint32_t shape_a, shape_b;
} sulfur_physics_contact;

enum { SULFUR_PHYSICS_MAX_CONTACTS = 4 };

typedef struct sulfur_physics_manifold {
    sulfur_physics_body a, b;
    sulfur_physics_contact contacts[SULFUR_PHYSICS_MAX_CONTACTS];
    uint32_t count;
    bool trigger;
} sulfur_physics_manifold;

typedef enum sulfur_physics_phase {
    SULFUR_PHYSICS_BEGIN,
    SULFUR_PHYSICS_PERSIST,
    SULFUR_PHYSICS_END,
} sulfur_physics_phase;

typedef struct sulfur_physics_event {
    uint64_t world_id;
    double time;
    sulfur_physics_phase phase;
    sulfur_physics_manifold manifold;
} sulfur_physics_event;

typedef enum sulfur_physics_joint_kind {
    SULFUR_PHYSICS_DISTANCE,
    SULFUR_PHYSICS_SPRING,
    SULFUR_PHYSICS_FIXED,
    SULFUR_PHYSICS_HINGE,
    SULFUR_PHYSICS_SLIDER,
} sulfur_physics_joint_kind;

typedef struct sulfur_physics_joint_description {
    sulfur_physics_joint_kind kind;
    sulfur_physics_body a, b;
    sulfur_vec3d anchor_a, anchor_b, axis_a, axis_b;
    double distance, stiffness, damping;
} sulfur_physics_joint_description;

typedef struct sulfur_physics_query_filter {
    uint64_t layers, mask;
    sulfur_physics_body ignore;
    bool include_triggers;
} sulfur_physics_query_filter;

typedef struct sulfur_physics_hit {
    sulfur_physics_body body;
    uint32_t shape;
    sulfur_vec3d point, normal;
    double fraction;
} sulfur_physics_hit;

sulfur_physics_world_configuration sulfur_physics_world_defaults(sulfur_physics_dimension dimension);
sulfur_status sulfur_physics_context_create(sulfur_physics_context **context);
void sulfur_physics_context_destroy(sulfur_physics_context *context);
sulfur_status sulfur_physics_world_create(sulfur_physics_context *context,
    const sulfur_physics_world_configuration *config, sulfur_physics_world **world);
void sulfur_physics_world_destroy(sulfur_physics_world *world);
uint64_t sulfur_physics_world_id(const sulfur_physics_world *world);
sulfur_status sulfur_physics_world_get_configuration(const sulfur_physics_world *world,
    sulfur_physics_world_configuration *config);
sulfur_status sulfur_physics_world_set_gravity(sulfur_physics_world *world, sulfur_vec3d gravity);
sulfur_event_context *sulfur_physics_world_events(sulfur_physics_world *world);
const sulfur_event_type *sulfur_physics_collision_event_type(void);
const sulfur_event_type *sulfur_physics_contact_event_type(void);
const sulfur_event_type *sulfur_physics_trigger_event_type(void);
sulfur_status sulfur_physics_world_step(sulfur_physics_world *world, double elapsed, uint32_t *steps);
sulfur_status sulfur_physics_world_step_seconds(sulfur_physics_world *world, double elapsed_seconds, uint32_t *steps);
sulfur_status sulfur_physics_world_get_contacts(const sulfur_physics_world *world,
    const sulfur_physics_manifold **manifolds, size_t *count);

sulfur_physics_body_description sulfur_physics_body_defaults(sulfur_physics_motion motion);
sulfur_status sulfur_physics_body_add(sulfur_physics_world *world,
    const sulfur_physics_body_description *desc, sulfur_physics_body *body);
sulfur_status sulfur_physics_body_remove(sulfur_physics_world *world, sulfur_physics_body body);
sulfur_status sulfur_physics_body_get(const sulfur_physics_world *world, sulfur_physics_body body,
    sulfur_physics_body_state *state);
sulfur_status sulfur_physics_body_set_mass(sulfur_physics_world *world, sulfur_physics_body body,
    double mass, sulfur_vec3d inertia);
sulfur_status sulfur_physics_body_set_motion(sulfur_physics_world *world, sulfur_physics_body body,
    sulfur_physics_motion motion);
sulfur_status sulfur_physics_body_set_material(sulfur_physics_world *world, sulfur_physics_body body,
    sulfur_physics_material material);
sulfur_status sulfur_physics_body_set_collision(sulfur_physics_world *world, sulfur_physics_body body,
    uint64_t layers, uint64_t mask, bool trigger);
sulfur_status sulfur_physics_body_set_shapes(sulfur_physics_world *world, sulfur_physics_body body,
    const sulfur_physics_shape *shapes, uint32_t shape_count);
sulfur_status sulfur_physics_body_set_pose(sulfur_physics_world *world, sulfur_physics_body body,
    sulfur_physics_pose pose);
sulfur_status sulfur_physics_body_set_kinematic_target(sulfur_physics_world *world,
    sulfur_physics_body body, sulfur_physics_pose target, double duration);
sulfur_status sulfur_physics_body_set_velocity(sulfur_physics_world *world, sulfur_physics_body body,
    sulfur_vec3d linear, sulfur_vec3d angular);
sulfur_status sulfur_physics_body_add_force(sulfur_physics_world *world, sulfur_physics_body body,
    sulfur_vec3d force, sulfur_vec3d world_point);
sulfur_status sulfur_physics_body_add_torque(sulfur_physics_world *world, sulfur_physics_body body,
    sulfur_vec3d torque);
sulfur_status sulfur_physics_body_add_impulse(sulfur_physics_world *world, sulfur_physics_body body,
    sulfur_vec3d impulse, sulfur_vec3d world_point);
sulfur_status sulfur_physics_body_add_angular_impulse(sulfur_physics_world *world,
    sulfur_physics_body body, sulfur_vec3d impulse);
sulfur_status sulfur_physics_body_set_sleeping(sulfur_physics_world *world, sulfur_physics_body body,
    bool sleeping);

sulfur_status sulfur_physics_joint_add(sulfur_physics_world *world,
    const sulfur_physics_joint_description *desc, sulfur_physics_joint *joint);
sulfur_status sulfur_physics_joint_remove(sulfur_physics_world *world, sulfur_physics_joint joint);

sulfur_status sulfur_physics_world_raycast(const sulfur_physics_world *world, sulfur_vec3d origin,
    sulfur_vec3d displacement, const sulfur_physics_query_filter *filter, sulfur_physics_hit *hit);
sulfur_status sulfur_physics_world_overlap(const sulfur_physics_world *world,
    const sulfur_physics_shape *shape, sulfur_physics_pose pose, const sulfur_physics_query_filter *filter,
    sulfur_physics_body *bodies, size_t capacity, size_t *count);
sulfur_status sulfur_physics_world_sweep(const sulfur_physics_world *world,
    const sulfur_physics_shape *shape, sulfur_physics_pose pose, sulfur_vec3d displacement,
    const sulfur_physics_query_filter *filter, sulfur_physics_hit *hit);

#ifdef __cplusplus
}
#endif

#endif
