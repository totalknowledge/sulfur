#ifndef SULFUR_SCENE_H
#define SULFUR_SCENE_H

#include <sulfur/mesh.h>
#include <sulfur/math/coordinate.h>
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

typedef struct sulfur_scene_placement {
    bool enabled;
    sulfur_vec3d position;
    const sulfur_coordinate_system *coordinates;
    const sulfur_reference_frame *frame;
    uint64_t revision;
} sulfur_scene_placement;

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
    sulfur_scene_placement placement;
    const struct sulfur_scene_node *definition;
} sulfur_scene_node;

typedef struct sulfur_skin_joint {
    uint32_t node;
    sulfur_mat4f bind_world;
    sulfur_mat4f inverse_bind;
    sulfur_mat4f geometry_to_joint;
} sulfur_skin_joint;

typedef struct sulfur_skin_influence {
    uint32_t joint;
    float weight;
} sulfur_skin_influence;

struct sulfur_scene_skin {
    const sulfur_skin_joint *joints;
    uint32_t joint_count;
    const uint32_t *first_influence;
    const sulfur_skin_influence *influences;
    uint32_t influence_count;
};

typedef struct sulfur_morph_shape {
    const char *name;
    float weight;
    const sulfur_vec3f *positions;
    const sulfur_vec3f *normals;
    const sulfur_vec3f *tangents;
} sulfur_morph_shape;

struct sulfur_scene_morph {
    const char *name;
    uint64_t id;
    const sulfur_morph_shape *shapes;
    uint32_t shape_count;
    float default_weight;
    float min_weight;
    float max_weight;
};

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
    const sulfur_coordinate_system *coordinates;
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

typedef struct sulfur_scene sulfur_scene;

sulfur_scene_node sulfur_scene_node_default(void);
sulfur_status sulfur_scene_create(const sulfur_coordinate_system *coordinates, sulfur_scene **scene);
void sulfur_scene_destroy(sulfur_scene *scene);
sulfur_status sulfur_scene_add_node(sulfur_scene *scene, const sulfur_scene_node *node, uint32_t *index);
sulfur_status sulfur_scene_add_occurrence(sulfur_scene *scene, const sulfur_scene_node *definition,
    uint32_t parent, uint32_t *index);
sulfur_status sulfur_scene_add_mesh(sulfur_scene *scene, const sulfur_scene_mesh *mesh, uint32_t *index);
sulfur_status sulfur_scene_add_camera(sulfur_scene *scene, const sulfur_scene_camera *camera, uint32_t *index);
sulfur_status sulfur_scene_add_light(sulfur_scene *scene, const sulfur_scene_light *light, uint32_t *index);
const sulfur_scene_asset *sulfur_scene_get_asset(sulfur_scene *scene);

sulfur_status sulfur_scene_instance_set_placement(sulfur_scene_instance *instance, uint32_t node,
    const sulfur_scene_placement *placement);
sulfur_status sulfur_scene_instance_get_placement(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_scene_placement *placement);
sulfur_status sulfur_scene_instance_set_local_f64(sulfur_scene_instance *instance, uint32_t node, sulfur_mat4d transform);
sulfur_status sulfur_scene_instance_get_local_f64(const sulfur_scene_instance *instance, uint32_t node, sulfur_mat4d *local);
sulfur_status sulfur_scene_instance_set_root_f64(sulfur_scene_instance *instance, sulfur_mat4d transform);
sulfur_status sulfur_scene_instance_set_parent(sulfur_scene_instance *instance, uint32_t node, uint32_t parent);
sulfur_status sulfur_scene_instance_set_visible(sulfur_scene_instance *instance, uint32_t node, bool visible);
sulfur_status sulfur_scene_instance_get_visible(const sulfur_scene_instance *instance, uint32_t node, bool *visible);
sulfur_status sulfur_scene_instance_invalidate(sulfur_scene_instance *instance, uint32_t node);
sulfur_status sulfur_scene_instance_update_at(sulfur_scene_instance *instance, double time);
sulfur_status sulfur_scene_instance_get_world_f64(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4d *world, sulfur_mat4d *geometry_world);
sulfur_status sulfur_scene_instance_get_render_transform(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_vec3d origin, sulfur_mat4f *geometry);
uint64_t sulfur_scene_instance_revision(const sulfur_scene_instance *instance);
uint32_t sulfur_scene_instance_updated_nodes(const sulfur_scene_instance *instance);
sulfur_status sulfur_scene_instance_set_morph(sulfur_scene_instance *instance, uint32_t node, uint32_t channel, float weight);
sulfur_status sulfur_scene_instance_get_morph(const sulfur_scene_instance *instance, uint32_t node, uint32_t channel, float *weight);

#ifdef __cplusplus
}
#endif

#endif
