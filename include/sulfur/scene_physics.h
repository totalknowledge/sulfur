#ifndef SULFUR_SCENE_PHYSICS_H
#define SULFUR_SCENE_PHYSICS_H

#include <sulfur/physics.h>
#include <sulfur/scene.h>
#include <sulfur/math/coordinate.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_scene_physics sulfur_scene_physics;
typedef sulfur_status (*sulfur_scene_physics_evaluate_function)(void *user, sulfur_scene_instance *instance, double scene_time);

typedef enum sulfur_scene_physics_authority {
    SULFUR_SCENE_PHYSICS_BODY_DRIVES_OCCURRENCE,
    SULFUR_SCENE_PHYSICS_OCCURRENCE_DRIVES_KINEMATIC,
} sulfur_scene_physics_authority;

typedef enum sulfur_scene_physics_geometry {
    SULFUR_SCENE_PHYSICS_EXPLICIT_SHAPES,
    SULFUR_SCENE_PHYSICS_MESH_HULL,
    SULFUR_SCENE_PHYSICS_MESH_TRIANGLES,
} sulfur_scene_physics_geometry;

typedef enum sulfur_scene_physics_direction {
    SULFUR_SCENE_PHYSICS_TO_PHYSICS,
    SULFUR_SCENE_PHYSICS_TO_SCENE,
} sulfur_scene_physics_direction;
sulfur_status sulfur_scene_physics_create(sulfur_physics_world *world, sulfur_scene_physics **bridge);
void sulfur_scene_physics_destroy(sulfur_scene_physics *bridge);
sulfur_status sulfur_scene_physics_body_add(sulfur_scene_physics *bridge, sulfur_scene_instance *instance,
    uint32_t occurrence, const sulfur_physics_body_description *desc, sulfur_scene_physics_geometry geometry,
    sulfur_physics_body *body);
sulfur_status sulfur_scene_physics_bind(sulfur_scene_physics *bridge, sulfur_scene_instance *instance,
    uint32_t occurrence, sulfur_physics_body body, sulfur_scene_physics_authority authority);
sulfur_status sulfur_scene_physics_bind_instance(sulfur_scene_physics *bridge, sulfur_scene_instance *instance,
    sulfur_physics_body body, sulfur_scene_physics_authority authority);
sulfur_status sulfur_scene_physics_unbind(sulfur_scene_physics *bridge, sulfur_physics_body body);
sulfur_status sulfur_scene_physics_pull(sulfur_scene_physics *bridge, double scene_time, double duration);
sulfur_status sulfur_scene_physics_pull_evaluated(sulfur_scene_physics *bridge, double scene_time, double duration,
    sulfur_scene_physics_evaluate_function evaluate, void *user);
sulfur_status sulfur_scene_physics_push(sulfur_scene_physics *bridge);
sulfur_status sulfur_scene_physics_body_add_authored(sulfur_scene_physics *bridge, sulfur_scene_instance *instance,
    const sulfur_physics_body_description *desc, sulfur_physics_body *body);
sulfur_status sulfur_scene_physics_joint_add(sulfur_scene_physics *bridge, const sulfur_scene_instance *instance,
    const sulfur_physics_joint_description *desc, sulfur_physics_joint *joint);
sulfur_status sulfur_scene_physics_convert_point(const sulfur_scene_physics *bridge,
    const sulfur_scene_instance *instance, sulfur_scene_physics_direction direction, sulfur_vec3d point,
    sulfur_vec3d *result);
sulfur_status sulfur_scene_physics_convert_vector(const sulfur_scene_physics *bridge,
    const sulfur_scene_instance *instance, sulfur_scene_physics_direction direction,
    sulfur_coordinate_quantity quantity, sulfur_vec3d vector, sulfur_vec3d *result);
sulfur_status sulfur_scene_physics_convert_pose(const sulfur_scene_physics *bridge,
    const sulfur_scene_instance *instance, sulfur_scene_physics_direction direction, sulfur_physics_pose pose,
    sulfur_physics_pose *result);
sulfur_status sulfur_scene_physics_raycast(const sulfur_scene_physics *bridge, const sulfur_scene_instance *instance,
    sulfur_vec3d origin, sulfur_vec3d displacement, const sulfur_physics_query_filter *filter, sulfur_physics_hit *hit);

#ifdef __cplusplus
}
#endif

#endif
