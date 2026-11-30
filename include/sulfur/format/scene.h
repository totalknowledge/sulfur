#ifndef SULFUR_FORMAT_SCENE_H
#define SULFUR_FORMAT_SCENE_H

#include <sulfur/format/mesh.h>
#include <sulfur/math/quaternion.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_animation_clip sulfur_animation_clip;
typedef struct sulfur_scene_skin sulfur_scene_skin;
typedef struct sulfur_scene_morph sulfur_scene_morph;
typedef struct sulfur_scene_instance sulfur_scene_instance;

typedef struct sulfur_scene_transform {
    sulfur_vec3f translation;
    sulfur_quatf rotation;
    sulfur_vec3f scale;
} sulfur_scene_transform;

typedef struct sulfur_scene_node {
    const char *name;
    uint64_t id;
    uint32_t parent;
    uint32_t mesh;
    uint32_t camera;
    uint32_t light;
    bool joint;
    bool visible;
    sulfur_scene_transform rest;
    sulfur_mat4f local;
    sulfur_mat4f geometry_to_node;
    const uint32_t *materials;
    uint32_t material_count;
} sulfur_scene_node;

typedef struct sulfur_scene_mesh {
    const char *name;
    sulfur_mesh_asset geometry;
    const uint32_t *control_points;
    const uint32_t *material_slots;
    const sulfur_vec3f *tangents;
    const sulfur_scene_skin *skin;
    const sulfur_scene_morph *morphs;
    uint32_t morph_count;
} sulfur_scene_mesh;

typedef struct sulfur_scene_camera {
    const char *name;
    bool orthographic;
    float vertical_fov;
    float aspect;
    float near_plane;
    float far_plane;
    sulfur_vec2f orthographic_size;
    sulfur_vec3f forward;
    sulfur_vec3f up;
} sulfur_scene_camera;

typedef enum sulfur_scene_light_type {
    SULFUR_SCENE_LIGHT_POINT,
    SULFUR_SCENE_LIGHT_DIRECTIONAL,
    SULFUR_SCENE_LIGHT_SPOT,
    SULFUR_SCENE_LIGHT_UNSUPPORTED,
} sulfur_scene_light_type;

typedef struct sulfur_scene_light {
    const char *name;
    sulfur_scene_light_type type;
    sulfur_vec3f color;
    sulfur_vec3f direction;
    float intensity;
    float range;
    float inner_cone;
    float outer_cone;
    unsigned decay;
    bool enabled;
} sulfur_scene_light;

typedef enum sulfur_scene_axis {
    SULFUR_SCENE_AXIS_UNKNOWN,
    SULFUR_SCENE_AXIS_POSITIVE_X,
    SULFUR_SCENE_AXIS_NEGATIVE_X,
    SULFUR_SCENE_AXIS_POSITIVE_Y,
    SULFUR_SCENE_AXIS_NEGATIVE_Y,
    SULFUR_SCENE_AXIS_POSITIVE_Z,
    SULFUR_SCENE_AXIS_NEGATIVE_Z,
} sulfur_scene_axis;

typedef struct sulfur_scene_axes {
    sulfur_scene_axis right;
    sulfur_scene_axis up;
    sulfur_scene_axis front;
} sulfur_scene_axes;

typedef struct sulfur_scene_asset {
    const sulfur_scene_node *nodes;
    uint32_t node_count;
    const sulfur_scene_mesh *meshes;
    uint32_t mesh_count;
    const sulfur_scene_camera *cameras;
    uint32_t camera_count;
    const sulfur_scene_light *lights;
    uint32_t light_count;
    const sulfur_animation_clip *clips;
    uint32_t clip_count;
    double unit_meters;
    sulfur_scene_axes axes;
} sulfur_scene_asset;

sulfur_status sulfur_scene_instance_create(const sulfur_scene_asset *asset, sulfur_scene_instance **instance);
void sulfur_scene_instance_destroy(sulfur_scene_instance *instance);
void sulfur_scene_instance_reset(sulfur_scene_instance *instance);
sulfur_status sulfur_scene_instance_set_root(sulfur_scene_instance *instance, sulfur_mat4f transform);
sulfur_status sulfur_scene_instance_set_local(sulfur_scene_instance *instance, uint32_t node, sulfur_mat4f transform);
sulfur_status sulfur_scene_instance_update(sulfur_scene_instance *instance);
sulfur_status sulfur_scene_instance_get_node(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *local, sulfur_mat4f *world, sulfur_mat4f *geometry_world);
sulfur_status sulfur_scene_instance_set_material(sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t material);
sulfur_status sulfur_scene_instance_get_material(const sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t *material);
const sulfur_scene_asset *sulfur_scene_instance_get_asset(const sulfur_scene_instance *instance);

#ifdef __cplusplus
}
#endif

#endif
