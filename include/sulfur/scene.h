#ifndef SULFUR_SCENE_H
#define SULFUR_SCENE_H

#include <sulfur/appearance.h>
#include <sulfur/mesh.h>
#include <sulfur/math/coordinate.h>
#include <sulfur/math/quaternion.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_animation_clip sulfur_animation_clip;
typedef struct sulfur_scene_skin sulfur_scene_skin;
typedef struct sulfur_scene_morph sulfur_scene_morph;
typedef struct sulfur_scene sulfur_scene;
typedef struct sulfur_scene_instance sulfur_scene_instance;
typedef struct sulfur_scene_particle_emitter sulfur_scene_particle_emitter;
typedef struct sulfur_scene_decal sulfur_scene_decal;

typedef enum sulfur_scene_decal_projection {
    SULFUR_SCENE_DECAL_ORTHOGRAPHIC,
    SULFUR_SCENE_DECAL_PERSPECTIVE,
} sulfur_scene_decal_projection;

typedef struct sulfur_scene_decal_description {
    sulfur_scene_decal_projection projection;
    double width, height;
    double near_distance, far_distance;
    sulfur_vec3d position;
    sulfur_quatd rotation;
    sulfur_vec3d scale;
    const sulfur_mesh_material *material;
    const sulfur_mesh_image *images;
    uint32_t image_count;
    sulfur_vec4f color;
    double angle_fade_start, angle_fade_end;
    double distance_fade_start, distance_fade_end;
    uint64_t receiver_include, receiver_exclude;
    int32_t order;
    bool active;
} sulfur_scene_decal_description;

typedef enum sulfur_scene_particle_space {
    SULFUR_SCENE_PARTICLE_LOCAL,
    SULFUR_SCENE_PARTICLE_WORLD,
} sulfur_scene_particle_space;

typedef enum sulfur_scene_particle_mode {
    SULFUR_SCENE_PARTICLE_BILLBOARD,
    SULFUR_SCENE_PARTICLE_AXIS_BILLBOARD,
    SULFUR_SCENE_PARTICLE_MESH,
} sulfur_scene_particle_mode;

typedef struct sulfur_scene_particle_key {
    float time, size;
    sulfur_vec4f color;
} sulfur_scene_particle_key;

typedef enum sulfur_scene_particle_interpolation {
    SULFUR_SCENE_PARTICLE_CONSTANT,
    SULFUR_SCENE_PARTICLE_LINEAR,
    SULFUR_SCENE_PARTICLE_SMOOTH,
    SULFUR_SCENE_PARTICLE_CUBIC,
} sulfur_scene_particle_interpolation;

typedef struct sulfur_scene_particle_curve_point {
    float time;
    sulfur_vec4f value, incoming, outgoing;
    sulfur_scene_particle_interpolation interpolation;
} sulfur_scene_particle_curve_point;

typedef struct sulfur_scene_particle_curve {
    const sulfur_scene_particle_curve_point *points;
    uint32_t count;
} sulfur_scene_particle_curve;

typedef struct sulfur_scene_particle_presentation {
    sulfur_scene_particle_mode mode;
    uint32_t mesh;
    sulfur_vec3d billboard_axis;
    uint32_t atlas_columns, atlas_rows;
    double atlas_frames_per_second;
    bool lit, align_velocity;
    /*
     * Soft particles: opacity fades with the view-axis distance to the opaque scene behind each
     * fragment, from zero at soft_min_distance to full at soft_max_distance (Scene units). The fade
     * distance is their difference. Both zero disables fading. Requires blended (transparent) coverage.
     */
    double soft_min_distance, soft_max_distance;
} sulfur_scene_particle_presentation;

typedef struct sulfur_scene_particle_emitter_description {
    sulfur_sample_shape shape;
    sulfur_vec3d dimensions;
    sulfur_scene_particle_space space;
    uint32_t max_particles;
    double emission_rate, lifetime, lifetime_variation;
    sulfur_vec3d velocity, velocity_variation, direction, gravity, acceleration;
    double speed, speed_variation, angular_spread;
    double size, size_variation, rotation, angular_velocity;
    sulfur_vec3d spin_axis;
    const sulfur_scene_particle_key *keys;
    uint32_t key_count;
    bool seeded;
    uint64_t seed;
    sulfur_scene_particle_presentation presentation;
    double damping, damping_variation, angular_damping, angular_damping_variation;
    double rotation_variation, angular_velocity_variation;
    double time_scale, step, warmup;
    uint32_t burst;
    bool planar;
    sulfur_scene_particle_curve size_curve, color_curve, velocity_curve, angular_velocity_curve;
    /* Speed change per second along each particle's current direction of
       motion: positive accelerates, negative decelerates. Deceleration stops a
       particle at zero speed without reversing it, and a stationary particle
       has no direction and is unaffected. Applied independently of damping. */
    double velocity_acceleration, velocity_acceleration_variation;
} sulfur_scene_particle_emitter_description;

typedef struct sulfur_scene_particle_sample {
    sulfur_mat4d placement;
    sulfur_vec3d velocity, spin_axis;
    double age, lifetime, size, rotation;
    sulfur_vec4f color;
} sulfur_scene_particle_sample;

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

typedef struct sulfur_scene_material_coverage {
    bool enabled;
    sulfur_coverage mode;
    float alpha_cutoff;
} sulfur_scene_material_coverage;

typedef enum sulfur_scene_camera_transition {
    SULFUR_SCENE_CAMERA_TELEPORT, SULFUR_SCENE_CAMERA_LINEAR, SULFUR_SCENE_CAMERA_SMOOTH,
} sulfur_scene_camera_transition;

typedef enum sulfur_scene_navigation_mode {
    SULFUR_SCENE_NAV_EXAMINE, SULFUR_SCENE_NAV_WALK, SULFUR_SCENE_NAV_FLY,
    SULFUR_SCENE_NAV_LOOKAT, SULFUR_SCENE_NAV_NONE, SULFUR_SCENE_NAV_ANY,
    SULFUR_SCENE_NAV_MODE_COUNT,
} sulfur_scene_navigation_mode;

typedef struct sulfur_scene_navigation {
    sulfur_scene_navigation_mode modes[SULFUR_SCENE_NAV_MODE_COUNT];
    uint32_t mode_count;
    double speed, radius, eye_height, step_height, visibility_limit, transition_time;
    sulfur_vec3d up;
    sulfur_scene_camera_transition transition;
    bool headlight;
} sulfur_scene_navigation;

typedef struct sulfur_scene_navigation_motion {
    double seconds, yaw, pitch, pan_x, pan_y, zoom;
    sulfur_vec3d movement;
} sulfur_scene_navigation_motion;

typedef struct sulfur_scene_ray_hit {
    uint32_t occurrence;
    double distance;
    sulfur_vec3d normal;
} sulfur_scene_ray_hit;

typedef struct sulfur_scene_pick_hit {
    uint32_t occurrence, definition, mesh, section, triangle;
    double distance;
    sulfur_vec3d position, normal, barycentric;
    sulfur_vec2d texcoord;
    bool has_texcoord;
} sulfur_scene_pick_hit;

typedef struct sulfur_scene_viewport {
    double x, y, width, height;
} sulfur_scene_viewport;

typedef enum sulfur_scene_drag_mode {
    SULFUR_SCENE_DRAG_PLANE, SULFUR_SCENE_DRAG_CYLINDER, SULFUR_SCENE_DRAG_SPHERE,
} sulfur_scene_drag_mode;

typedef struct sulfur_scene_drag {
    sulfur_scene_drag_mode mode;
    sulfur_mat4d world_to_axis;
    sulfur_vec3d initial;
    double radius, previous_angle, angle;
    bool active, disk;
} sulfur_scene_drag;

typedef struct sulfur_scene_environment sulfur_scene_environment;

typedef struct sulfur_time_sensor_inputs {
    double cycle_interval, start_time, stop_time, pause_time, resume_time;
    bool enabled, loop;
} sulfur_time_sensor_inputs;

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
    sulfur_scene_material_coverage material_coverage;
    sulfur_mesh_map appearance_texture;
    const sulfur_texture_transform *appearance_texture_transform;
    float line_width;
    bool exclude_from_shadows;
    bool contain_lights;
    bool viewpoint_group, group_displayed, group_retain_camera_offset, separate_rotation;
    sulfur_vec3f group_center, group_size;
    bool billboard, lod, force_lod_transitions, switch_node;
    int32_t switch_choice;
    sulfur_vec3f billboard_axis, lod_center;
    const double *lod_ranges;
    uint32_t lod_range_count;
    bool collision_disabled, collision_proxy, collision_has_proxy;
    bool has_navigation;
    sulfur_scene_navigation navigation;
    const sulfur_scene_environment *background;
    sulfur_fog fog;
    bool has_fog, local_fog;
    const sulfur_time_sensor_inputs *time_sensor;
    const char *time_sensor_description;
    bool shared_time_sensor_source;
    const sulfur_texture_resource *const *background_texture_bindings;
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
    bool joints_are_definitions;
    bool relative_definitions;
    uint32_t binding_definition, skeleton_definition;
    bool allow_external_joints;
    bool translation_only_mesh_frame;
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
    bool joint_space;
    uint32_t joint;
    bool linear;
};

typedef struct sulfur_scene_morph_position_update {
    uint32_t definition, channel, shape, count;
    const sulfur_vec3f *positions;
} sulfur_scene_morph_position_update;

typedef struct sulfur_scene_mesh {
    const char *name;
    sulfur_mesh_asset geometry;
    const uint32_t *control_points;
    const uint32_t *material_slots;
    const sulfur_vec3f *tangents;
    const sulfur_scene_skin *skin;
    const sulfur_scene_morph *morphs;
    uint32_t morph_count;
    const uint32_t *shared_materials;
    const uint32_t *back_material_slots;
    const sulfur_mesh_mappings *source_mappings;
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
    bool minimum_fov;
    sulfur_vec2f orthographic_center;
    sulfur_vec3d center_of_rotation;
    bool automatic_near, automatic_far;
    bool retain_camera_offset, frame_on_bind, keep_camera_pose;
    bool has_navigation;
    sulfur_scene_navigation navigation;
    bool ignore_scale, orthographic_flip_x, orthographic_flip_y;
} sulfur_scene_camera;

typedef enum sulfur_scene_bindable_kind {
    SULFUR_SCENE_BIND_VIEWPOINT, SULFUR_SCENE_BIND_NAVIGATION, SULFUR_SCENE_BIND_BACKGROUND,
    SULFUR_SCENE_BIND_FOG, SULFUR_SCENE_BINDABLE_COUNT,
} sulfur_scene_bindable_kind;

typedef struct sulfur_scene_binding {
    uint32_t occurrence;
    double time;
} sulfur_scene_binding;

typedef struct sulfur_scene_camera_pose {
    sulfur_vec3d origin, pivot;
    sulfur_quatd orientation;
    sulfur_vec2f orthographic_center, orthographic_size;
    float vertical_fov, near_plane, far_plane;
    bool orthographic;
    float aspect;
    bool orthographic_flip_x, orthographic_flip_y;
} sulfur_scene_camera_pose;

typedef sulfur_light_type sulfur_scene_light_type;
#define SULFUR_SCENE_LIGHT_POINT SULFUR_LIGHT_POINT
#define SULFUR_SCENE_LIGHT_DIRECTIONAL SULFUR_LIGHT_DIRECTIONAL
#define SULFUR_SCENE_LIGHT_SPOT SULFUR_LIGHT_SPOT
#define SULFUR_SCENE_LIGHT_UNSUPPORTED SULFUR_LIGHT_UNSUPPORTED
#define SULFUR_SCENE_LIGHT_AMBIENT SULFUR_LIGHT_AMBIENT
#define SULFUR_SCENE_LIGHT_AREA SULFUR_LIGHT_AREA
#define SULFUR_SCENE_LIGHT_ENVIRONMENT SULFUR_LIGHT_ENVIRONMENT

typedef enum sulfur_scene_light_scope {
    SULFUR_SCENE_LIGHT_GLOBAL,
    SULFUR_SCENE_LIGHT_PARENT_SUBTREE,
    SULFUR_SCENE_LIGHT_OBJECT,
} sulfur_scene_light_scope;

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
    sulfur_vec3d position;
    sulfur_vec3f up;
    float minimum_distance;
    sulfur_light_area_shape area_shape;
    float width, height, radius;
    bool area_double_sided;
    sulfur_light_profile profile;
    double attenuation_unit_meters;
    sulfur_scene_light_scope scope;
    uint32_t scope_occurrence;
    sulfur_light_shadow shadow;
    bool range_limited;
    bool ignore_ancestor_light_boundaries;
    bool ignore_scale;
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

struct sulfur_scene_environment {
    const sulfur_environment_source *source;
    sulfur_environment_quality quality;
    sulfur_environment_settings settings;
    float exposure_ev;
    bool enabled;
    uint64_t source_revision;
};

typedef struct sulfur_scene_material_variant_binding {
    uint32_t mesh, section, material;
} sulfur_scene_material_variant_binding;

typedef struct sulfur_scene_material_variant {
    const char *name;
    const sulfur_scene_material_variant_binding *bindings;
    uint32_t binding_count;
} sulfur_scene_material_variant;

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
    sulfur_scene *native_scene;
    const sulfur_mesh_material *materials;
    uint32_t material_count;
    const sulfur_mesh_image *material_images;
    uint32_t material_image_count;
    const sulfur_scene_environment *environment;
    uint32_t initial_bindings[SULFUR_SCENE_BINDABLE_COUNT];
    const sulfur_scene_material_variant *material_variants;
    uint32_t material_variant_count;
} sulfur_scene_asset;

sulfur_status sulfur_scene_instance_create(const sulfur_scene_asset *asset, sulfur_scene_instance **instance);
void sulfur_scene_instance_destroy(sulfur_scene_instance *instance);
void sulfur_scene_instance_reset(sulfur_scene_instance *instance);
sulfur_scene_particle_emitter_description sulfur_scene_particle_emitter_default(void);
sulfur_status sulfur_scene_particle_emitter_create(sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_particle_emitter_description *description, sulfur_scene_particle_emitter **emitter);
sulfur_status sulfur_scene_particle_emitter_configure(sulfur_scene_particle_emitter *emitter,
    const sulfur_scene_particle_emitter_description *description);
void sulfur_scene_particle_emitter_start(sulfur_scene_particle_emitter *emitter);
void sulfur_scene_particle_emitter_stop(sulfur_scene_particle_emitter *emitter, bool clear);
void sulfur_scene_particle_emitter_pause(sulfur_scene_particle_emitter *emitter);
void sulfur_scene_particle_emitter_resume(sulfur_scene_particle_emitter *emitter);
sulfur_status sulfur_scene_particle_emitter_emit(sulfur_scene_particle_emitter *emitter, uint32_t count,
    uint32_t *emitted);
void sulfur_scene_particle_emitter_restart(sulfur_scene_particle_emitter *emitter);
void sulfur_scene_particle_emitter_clear(sulfur_scene_particle_emitter *emitter);
void sulfur_scene_particle_emitter_retire(sulfur_scene_particle_emitter *emitter);
void sulfur_scene_particle_emitter_destroy(sulfur_scene_particle_emitter *emitter);
sulfur_status sulfur_scene_instance_advance_particles(sulfur_scene_instance *instance, double seconds);
bool sulfur_scene_instance_particles_pending(const sulfur_scene_instance *instance);
const sulfur_scene_particle_emitter *sulfur_scene_instance_next_particle_emitter(const sulfur_scene_instance *instance,
    const sulfur_scene_particle_emitter *previous);
uint64_t sulfur_scene_instance_particle_resource_revision(const sulfur_scene_instance *instance);
uint32_t sulfur_scene_particle_emitter_occurrence(const sulfur_scene_particle_emitter *emitter);
sulfur_scene_particle_presentation sulfur_scene_particle_emitter_presentation(const sulfur_scene_particle_emitter *emitter);
uint32_t sulfur_scene_particle_emitter_count(const sulfur_scene_particle_emitter *emitter);
bool sulfur_scene_particle_emitter_visible(const sulfur_scene_particle_emitter *emitter);
sulfur_status sulfur_scene_particle_emitter_sample(const sulfur_scene_particle_emitter *emitter, uint32_t index,
    sulfur_scene_particle_sample *sample);
sulfur_scene_decal_description sulfur_scene_decal_default(void);
sulfur_status sulfur_scene_decal_create(sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_decal_description *description, sulfur_scene_decal **decal);
sulfur_status sulfur_scene_decal_configure(sulfur_scene_decal *decal, const sulfur_scene_decal_description *description);
void sulfur_scene_decal_set_active(sulfur_scene_decal *decal, bool active);
bool sulfur_scene_decal_is_active(const sulfur_scene_decal *decal);
void sulfur_scene_decal_destroy(sulfur_scene_decal *decal);
sulfur_status sulfur_scene_instance_set_decal_layers(sulfur_scene_instance *instance, uint32_t node, uint64_t layers);
sulfur_status sulfur_scene_instance_get_decal_layers(const sulfur_scene_instance *instance, uint32_t node,
    uint64_t *layers);
const sulfur_scene_decal *sulfur_scene_instance_next_decal(const sulfur_scene_instance *instance,
    const sulfur_scene_decal *previous);
uint64_t sulfur_scene_instance_decal_revision(const sulfur_scene_instance *instance);
uint32_t sulfur_scene_decal_occurrence(const sulfur_scene_decal *decal);
int32_t sulfur_scene_decal_order(const sulfur_scene_decal *decal);
uint64_t sulfur_scene_decal_sequence(const sulfur_scene_decal *decal);
uint64_t sulfur_scene_decal_material_revision(const sulfur_scene_decal *decal);
sulfur_status sulfur_scene_decal_geometry(const sulfur_scene_decal *decal, const sulfur_mesh_asset **geometry,
    sulfur_vec3d *origin, uint64_t *revision);
sulfur_status sulfur_scene_instance_set_root(sulfur_scene_instance *instance, sulfur_mat4f transform);
sulfur_status sulfur_scene_instance_set_axes(sulfur_scene_instance *instance, sulfur_scene_axes axes, double unit_meters);
sulfur_status sulfur_scene_instance_get_axes(const sulfur_scene_instance *instance, sulfur_scene_axes *axes,
    double *unit_meters);
sulfur_status sulfur_scene_instance_set_local(sulfur_scene_instance *instance, uint32_t node, sulfur_mat4f transform);
sulfur_status sulfur_scene_instance_update(sulfur_scene_instance *instance);
sulfur_status sulfur_scene_instance_get_node(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *local, sulfur_mat4f *world, sulfur_mat4f *geometry_world);
sulfur_status sulfur_scene_instance_get_shared_material(const sulfur_scene_instance *instance, uint32_t material,
    const sulfur_mesh_material **value);
sulfur_status sulfur_scene_instance_set_shared_material(sulfur_scene_instance *instance, uint32_t material,
    const sulfur_mesh_material *value);
sulfur_status sulfur_scene_instance_set_material_variant(sulfur_scene_instance *instance, uint32_t variant);
uint32_t sulfur_scene_instance_get_material_variant(const sulfur_scene_instance *instance);
sulfur_status sulfur_scene_instance_set_occurrence_material(sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, const sulfur_mesh_material *value);
sulfur_status sulfur_scene_instance_set_definitions_material(sulfur_scene_instance *instance,
    const uint32_t *definitions, uint32_t count, const sulfur_mesh_material *value);
sulfur_status sulfur_scene_instance_resolve_material(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, uint32_t *shared, const sulfur_mesh_material **value);
sulfur_status sulfur_scene_instance_resolve_material_at_revision(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, uint32_t *shared, const sulfur_mesh_material **value, uint64_t *revision);
sulfur_status sulfur_scene_instance_set_occurrence_back_material(sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t section, const sulfur_mesh_material *value);
sulfur_status sulfur_scene_instance_resolve_back_material_at_revision(const sulfur_scene_instance *instance,
    uint32_t occurrence, uint32_t section, uint32_t *shared, const sulfur_mesh_material **value, uint64_t *revision);
sulfur_status sulfur_scene_instance_get_material_coverage(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_scene_material_coverage *coverage);
sulfur_status sulfur_scene_instance_set_material(sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t material);
sulfur_status sulfur_scene_instance_get_material(const sulfur_scene_instance *instance, uint32_t node,
    uint32_t section, uint32_t *material);
const sulfur_scene_asset *sulfur_scene_instance_get_asset(const sulfur_scene_instance *instance);

sulfur_scene_node sulfur_scene_node_default(void);
sulfur_status sulfur_scene_create(const sulfur_coordinate_system *coordinates, sulfur_scene **scene);
sulfur_status sulfur_scene_retain(const sulfur_scene *scene, sulfur_scene **reference);
void sulfur_scene_destroy(sulfur_scene *scene);
sulfur_status sulfur_scene_set_material_variants(sulfur_scene *scene,
    const sulfur_scene_material_variant *variants, uint32_t count);

typedef struct sulfur_scene_limits {
    uint32_t max_depth;
    uint32_t max_occurrences;
} sulfur_scene_limits;

sulfur_status sulfur_scene_set_axes(sulfur_scene *scene, sulfur_scene_axes axes, double unit_meters);
sulfur_status sulfur_scene_set_limits(sulfur_scene *scene, const sulfur_scene_limits *limits);

sulfur_status sulfur_scene_add_definition(sulfur_scene *scene, const sulfur_scene_node *node, uint32_t *definition);
const sulfur_scene_node *sulfur_scene_get_definition(const sulfur_scene *scene, uint32_t definition);
sulfur_status sulfur_scene_set_definition(sulfur_scene *scene, uint32_t definition, const sulfur_scene_node *node);
sulfur_status sulfur_scene_copy_definition(sulfur_scene *scene, uint32_t definition, bool descendants, uint32_t *copy);
sulfur_status sulfur_scene_instantiate(sulfur_scene *scene, uint32_t definition, uint32_t parent, uint32_t *occurrence);
sulfur_status sulfur_scene_get_occurrence_definition(const sulfur_scene_asset *asset, uint32_t occurrence,
    uint32_t *definition);
sulfur_status sulfur_scene_remove_occurrence(sulfur_scene *scene, uint32_t occurrence);
sulfur_status sulfur_scene_remove_definition(sulfur_scene *scene, uint32_t definition);
sulfur_status sulfur_scene_set_definition_children(sulfur_scene *scene, uint32_t definition,
    const uint32_t *children, uint32_t count);
sulfur_status sulfur_scene_add_definition_child(sulfur_scene *scene, uint32_t parent, uint32_t child, uint32_t *edge);
sulfur_status sulfur_scene_remove_definition_child(sulfur_scene *scene, uint32_t parent, uint32_t edge);
const uint32_t *sulfur_scene_get_definition_children(const sulfur_scene *scene, uint32_t definition,
    uint32_t *slots);
bool sulfur_scene_occurrence_exists(const sulfur_scene_asset *asset, uint32_t occurrence);
uint32_t sulfur_scene_definition_slots(const sulfur_scene_asset *asset);
uint32_t sulfur_scene_next_occurrence(const sulfur_scene_asset *asset, uint32_t definition, uint32_t previous);
uint32_t sulfur_scene_next_child(const sulfur_scene_asset *asset, uint32_t parent, uint32_t previous);
const sulfur_scene_asset *sulfur_scene_instance_get_source_asset(const sulfur_scene_instance *instance);
uint64_t sulfur_scene_instance_structure_revision(const sulfur_scene_instance *instance);

typedef struct sulfur_scene_subscene_mapping {
    uint32_t definition, mesh, camera, light;
} sulfur_scene_subscene_mapping;

typedef struct sulfur_scene_resource_offsets {
    uint32_t mesh, material, camera, light;
} sulfur_scene_resource_offsets;

sulfur_status sulfur_scene_append_resources(sulfur_scene *scene, const sulfur_scene_asset *source,
    const sulfur_mesh_image *shared_images, uint32_t shared_image_count, sulfur_scene_resource_offsets *offsets);

sulfur_status sulfur_scene_instance_replace_subscene(sulfur_scene_instance *instance, uint32_t parent,
    const sulfur_scene_asset *child, double scale, void (*release)(void *), void *owner, sulfur_scene_subscene_mapping *mapping);
sulfur_status sulfur_scene_get_subscene(const sulfur_scene_asset *asset, uint32_t parent,
    const sulfur_scene_asset **child, sulfur_scene_subscene_mapping *mapping);
sulfur_status sulfur_scene_instance_add_definition(sulfur_scene_instance *instance,
    const sulfur_scene_node *node, uint32_t *definition);
sulfur_status sulfur_scene_instance_instantiate(sulfur_scene_instance *instance,
    uint32_t definition, uint32_t parent, uint32_t *occurrence);
sulfur_status sulfur_scene_instance_remove_occurrence(sulfur_scene_instance *instance, uint32_t occurrence);
sulfur_status sulfur_scene_instance_remove_definition(sulfur_scene_instance *instance, uint32_t definition);
sulfur_status sulfur_scene_instance_add_definition_children(sulfur_scene_instance *instance,
    uint32_t parent, const uint32_t *children, uint32_t count);
sulfur_status sulfur_scene_instance_remove_definition_children(sulfur_scene_instance *instance,
    uint32_t parent, const uint32_t *children, uint32_t count);
typedef enum sulfur_scene_child_edit {
    SULFUR_SCENE_CHILD_REPLACE,
    SULFUR_SCENE_CHILD_ADD,
    SULFUR_SCENE_CHILD_REMOVE,
} sulfur_scene_child_edit;

sulfur_status sulfur_scene_instance_edit_child_set(sulfur_scene_instance *instance, uint32_t parent,
    sulfur_scene_child_edit edit, const uint32_t *children, uint32_t count, uint32_t *result,
    uint32_t capacity, uint32_t *result_count, bool *changed);

sulfur_status sulfur_scene_instance_set_definition_children(sulfur_scene_instance *instance,
    uint32_t parent, const uint32_t *children, uint32_t count);
sulfur_status sulfur_scene_add_node(sulfur_scene *scene, const sulfur_scene_node *node, uint32_t *index);
sulfur_status sulfur_scene_add_occurrence(sulfur_scene *scene, const sulfur_scene_node *definition,
    uint32_t parent, uint32_t *index);
sulfur_status sulfur_scene_own_resource(sulfur_scene *scene, void *resource, void (*release)(void *));
sulfur_status sulfur_scene_share_animations(sulfur_scene *scene, const sulfur_animation_clip *clips, uint32_t count);
sulfur_status sulfur_scene_add_mesh(sulfur_scene *scene, const sulfur_scene_mesh *mesh, uint32_t *index);
sulfur_status sulfur_scene_add_camera(sulfur_scene *scene, const sulfur_scene_camera *camera, uint32_t *index);
sulfur_status sulfur_scene_camera_validate(const sulfur_scene_camera *camera);
sulfur_status sulfur_scene_instance_get_camera(const sulfur_scene_instance *instance, uint32_t camera,
    const sulfur_scene_camera **value);
sulfur_status sulfur_scene_instance_set_camera(sulfur_scene_instance *instance, uint32_t camera,
    const sulfur_scene_camera *value);
sulfur_status sulfur_scene_instance_get_occurrence_camera(const sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_camera **value);
sulfur_status sulfur_scene_instance_set_occurrence_camera(sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_camera *value);
sulfur_status sulfur_scene_instance_bind(sulfur_scene_instance *instance, sulfur_scene_bindable_kind kind,
    uint32_t occurrence, bool bind, double time);
sulfur_status sulfur_scene_set_initial_binding(sulfur_scene *scene, sulfur_scene_bindable_kind kind,
    uint32_t occurrence);
sulfur_status sulfur_scene_instance_background(const sulfur_scene_instance *instance, sulfur_scene_environment *background);
sulfur_status sulfur_scene_instance_fog(const sulfur_scene_instance *instance, uint32_t recipient,
    const sulfur_fog **fog, sulfur_mat4d *world_to_fog);
sulfur_scene_binding sulfur_scene_instance_binding(const sulfur_scene_instance *instance, sulfur_scene_bindable_kind kind);
sulfur_status sulfur_scene_instance_camera_pose(const sulfur_scene_instance *instance, uint32_t occurrence,
    float aspect, sulfur_scene_camera_pose *pose);
sulfur_status sulfur_scene_instance_set_camera_pose(sulfur_scene_instance *instance, uint32_t occurrence,
    float aspect, const sulfur_scene_camera_pose *pose);
sulfur_status sulfur_scene_instance_add_default_viewpoint(sulfur_scene_instance *instance, uint32_t *occurrence);
sulfur_status sulfur_scene_camera_frame(sulfur_scene_camera_pose *pose, sulfur_aabbd bounds, float aspect);
sulfur_scene_navigation sulfur_scene_navigation_default(void);
bool sulfur_scene_navigation_allows(const sulfur_scene_navigation *navigation, sulfur_scene_navigation_mode mode);
sulfur_scene_navigation sulfur_scene_instance_navigation(const sulfur_scene_instance *instance, uint32_t camera);
sulfur_status sulfur_scene_instance_evaluate_camera(sulfur_scene_instance *instance, const sulfur_scene_camera_pose *pose);
sulfur_status sulfur_scene_instance_evaluate_camera_at(sulfur_scene_instance *instance,
    const sulfur_scene_camera_pose *pose, double time);
typedef sulfur_status (*sulfur_scene_pick_deform)(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_vec3f *positions, sulfur_vec3f *normals, uint32_t vertex_count, void *user);

sulfur_status sulfur_scene_instance_pick(const sulfur_scene_instance *instance, sulfur_rayd ray,
    double maximum_distance, sulfur_scene_pick_deform deform, void *user, sulfur_scene_pick_hit *hits,
    size_t capacity, size_t *count);
uint32_t sulfur_scene_instance_parent(const sulfur_scene_instance *instance, uint32_t occurrence);
sulfur_status sulfur_scene_instance_find_occurrence(const sulfur_scene_instance *instance, uint32_t scope,
    const char *name, uint32_t *occurrence);
sulfur_status sulfur_scene_instance_get_world_rotation(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_quatd *rotation);
sulfur_status sulfur_scene_camera_projection(const sulfur_scene_camera_pose *pose, float aspect, sulfur_mat4f *projection);
sulfur_status sulfur_scene_camera_pointer_ray(const sulfur_scene_camera_pose *pose,
    sulfur_scene_viewport viewport, sulfur_vec2d pointer, sulfur_rayd *ray, double *distance);
sulfur_status sulfur_scene_instance_pick_viewport(const sulfur_scene_instance *instance,
    const sulfur_scene_camera_pose *pose, sulfur_scene_viewport viewport, sulfur_vec2d position,
    bool enabled, sulfur_scene_pick_deform deform, void *user, sulfur_rayd *ray, sulfur_scene_pick_hit *hit, bool *found);

typedef struct sulfur_scene_region_pose {
    sulfur_vec3d position, pivot;
    sulfur_quatd orientation;
} sulfur_scene_region_pose;

typedef struct sulfur_scene_region_sample {
    sulfur_scene_region_pose previous;
    bool sampled;
} sulfur_scene_region_sample;

typedef struct sulfur_scene_region_span {
    double enter, exit;
    uint32_t occurrence;
    sulfur_scene_region_pose first, last, current;
} sulfur_scene_region_span;

typedef enum sulfur_scene_region_change {
    SULFUR_SCENE_REGION_ENTER,
    SULFUR_SCENE_REGION_MOVE,
    SULFUR_SCENE_REGION_EXIT,
} sulfur_scene_region_change;

typedef void (*sulfur_scene_region_emit)(uint32_t occurrence, double time,
    sulfur_scene_region_change change, sulfur_scene_region_pose pose, void *user);

bool sulfur_scene_region_track(sulfur_vec3d center, sulfur_vec3d size, sulfur_mat4d world,
    sulfur_mat4d tracked, const sulfur_vec3d *world_pivot, bool interpolate, sulfur_scene_region_sample *sample,
    sulfur_scene_region_span *span);
void sulfur_scene_region_transitions(sulfur_scene_region_span *spans, uint32_t count, double previous, double now,
    bool active, uint32_t occurrence, sulfur_scene_region_pose pose, bool report_motion,
    sulfur_scene_region_emit emit, void *user);

bool sulfur_scene_region_clip(sulfur_vec3d center, sulfur_vec3d size, sulfur_vec3d from, sulfur_vec3d to,
    double *enter, double *exit);
bool sulfur_scene_region_visible(sulfur_vec3d center, sulfur_vec3d size, sulfur_mat4d world,
    const sulfur_scene_camera_pose *pose, double aspect);
sulfur_status sulfur_scene_drag_begin(sulfur_scene_drag *drag, sulfur_scene_drag_mode mode,
    sulfur_mat4d world_to_axis, sulfur_rayd ray, sulfur_vec3d hit, double disk_angle);
bool sulfur_scene_drag_move(sulfur_scene_drag *drag, sulfur_rayd ray, sulfur_vec3d *track,
    sulfur_vec3d *translation, sulfur_quatd *rotation);
typedef struct sulfur_scene_drag_constraints {
    sulfur_vec3d offset;
    sulfur_vec2d minimum, maximum;
    double angle, minimum_angle, maximum_angle;
    sulfur_quatd orientation;
} sulfur_scene_drag_constraints;

typedef struct sulfur_scene_drag_result {
    sulfur_vec3d track, translation, axis;
    sulfur_quatd rotation;
    double angle;
} sulfur_scene_drag_result;

sulfur_status sulfur_scene_drag_begin_oriented(sulfur_scene_drag *drag, sulfur_scene_drag_mode mode,
    sulfur_mat4d world, sulfur_quatd axis, sulfur_rayd ray, sulfur_vec3d hit, double disk_angle);
bool sulfur_scene_drag_move_constrained(sulfur_scene_drag *drag, sulfur_rayd ray, sulfur_quatd axis,
    const sulfur_scene_drag_constraints *constraints, sulfur_scene_drag_result *result);
bool sulfur_scene_instance_within(const sulfur_scene_instance *instance, uint32_t occurrence, uint32_t ancestor);
sulfur_status sulfur_scene_instance_local_hit(const sulfur_scene_instance *instance, uint32_t frame,
    const sulfur_scene_pick_hit *world_hit, sulfur_vec3d *point, sulfur_vec3d *normal);

void sulfur_scene_drag_end(sulfur_scene_drag *drag);
sulfur_status sulfur_scene_instance_ray_cast(const sulfur_scene_instance *instance, sulfur_rayd ray,
    double maximum_distance, bool navigation_collision, sulfur_scene_ray_hit *hit);
sulfur_status sulfur_scene_instance_intersect(const sulfur_scene_instance *instance, sulfur_rayd ray,
    double maximum_distance, sulfur_scene_pick_hit *hits, size_t capacity, size_t *count);
sulfur_status sulfur_scene_instance_set_collision_enabled(sulfur_scene_instance *instance, uint32_t definition, bool enabled);
sulfur_status sulfur_scene_camera_navigate_hit(const sulfur_scene_instance *instance, sulfur_scene_camera_pose *pose,
    const sulfur_scene_navigation *navigation, sulfur_scene_navigation_mode mode, sulfur_scene_navigation_motion motion,
    uint32_t *collision);
sulfur_status sulfur_scene_camera_navigate(const sulfur_scene_instance *instance, sulfur_scene_camera_pose *pose,
    const sulfur_scene_navigation *navigation, sulfur_scene_navigation_mode mode, sulfur_scene_navigation_motion motion);
sulfur_status sulfur_scene_camera_focus(const sulfur_scene_instance *instance, sulfur_scene_camera_pose *pose,
    sulfur_rayd ray, float aspect, bool *found);
sulfur_status sulfur_scene_instance_bind_viewpoint(sulfur_scene_instance *instance, uint32_t occurrence, float aspect,
    sulfur_scene_camera_transition transition, double time, double duration);
sulfur_status sulfur_scene_instance_advance_camera(sulfur_scene_instance *instance, float aspect, double time, bool *active);
bool sulfur_scene_instance_viewpoint_available(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_vec3d viewer);
sulfur_status sulfur_scene_set_unit_meters(sulfur_scene *scene, double unit_meters);
sulfur_status sulfur_scene_share_materials(sulfur_scene *scene, const sulfur_mesh_material *materials,
    uint32_t material_count, const sulfur_mesh_image *images, uint32_t image_count,
    void *resource, void (*release)(void *));
sulfur_status sulfur_scene_add_material(sulfur_scene *scene, const sulfur_mesh_material *material,
    const sulfur_mesh_image *images, uint32_t image_count, uint32_t *index);
sulfur_scene_environment sulfur_scene_environment_default(const sulfur_environment_source *source);
sulfur_status sulfur_scene_environment_validate(const sulfur_scene_environment *environment);
sulfur_status sulfur_scene_set_environment(sulfur_scene *scene, const sulfur_scene_environment *environment);
sulfur_status sulfur_scene_instance_set_environment(sulfur_scene_instance *instance,
    const sulfur_scene_environment *environment);
const sulfur_scene_environment *sulfur_scene_instance_get_environment(const sulfur_scene_instance *instance);
sulfur_status sulfur_scene_add_light(sulfur_scene *scene, const sulfur_scene_light *light, uint32_t *index);
sulfur_scene_light sulfur_scene_light_default(sulfur_light_type type);
sulfur_status sulfur_scene_light_validate(const sulfur_scene_light *light);
sulfur_status sulfur_scene_instance_set_light(sulfur_scene_instance *instance, uint32_t light,
    const sulfur_scene_light *value);
sulfur_status sulfur_scene_instance_set_occurrence_light(sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_light *value);
sulfur_status sulfur_scene_instance_get_light(const sulfur_scene_instance *instance, uint32_t light,
    const sulfur_scene_light **value);
sulfur_status sulfur_scene_instance_get_occurrence_light_description(const sulfur_scene_instance *instance,
    uint32_t occurrence, const sulfur_scene_light **value);
sulfur_status sulfur_scene_instance_get_occurrence_light(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t recipient, const sulfur_scene_light **value);
const sulfur_scene_asset *sulfur_scene_get_asset(sulfur_scene *scene);

sulfur_status sulfur_scene_instance_set_definition_local(sulfur_scene_instance *instance, uint32_t definition,
    sulfur_mat4f transform);
sulfur_status sulfur_scene_instance_set_definition_local_f64(sulfur_scene_instance *instance, uint32_t definition,
    sulfur_mat4d transform);
sulfur_status sulfur_scene_instance_set_definition_placement(sulfur_scene_instance *instance, uint32_t definition,
    const sulfur_scene_placement *placement);
sulfur_status sulfur_scene_instance_get_definition_placement(const sulfur_scene_instance *instance, uint32_t definition,
    sulfur_scene_placement *placement);
sulfur_status sulfur_scene_instance_set_definition_visible(sulfur_scene_instance *instance, uint32_t definition,
    bool visible);
sulfur_status sulfur_scene_instance_set_definition_material(sulfur_scene_instance *instance, uint32_t definition,
    uint32_t section, uint32_t material);
sulfur_status sulfur_scene_instance_set_definition_mesh(sulfur_scene_instance *instance, uint32_t definition,
    uint32_t mesh);
sulfur_status sulfur_scene_instance_set_definition_associations(sulfur_scene_instance *instance, uint32_t definition,
    uint32_t camera, uint32_t light);
sulfur_status sulfur_scene_instance_get_associations(const sulfur_scene_instance *instance, uint32_t occurrence,
    uint32_t *mesh, uint32_t *camera, uint32_t *light);
sulfur_status sulfur_scene_instance_set_switch(sulfur_scene_instance *instance, uint32_t definition, int32_t choice);
sulfur_status sulfur_scene_instance_lod_level(const sulfur_scene_instance *instance, uint32_t definition,
    uint32_t *level);
sulfur_status sulfur_scene_instance_set_billboard_axis(sulfur_scene_instance *instance,uint32_t definition,sulfur_vec3f axis);
typedef struct sulfur_scene_texture_image {
    const sulfur_image *image;
    bool has_transparency, replaces_color, replaces_alpha;
} sulfur_scene_texture_image;

sulfur_status sulfur_scene_instance_set_definition_texture_image(sulfur_scene_instance *instance,
    const uint32_t *definitions, uint32_t count, const sulfur_texture_resource *binding,
    sulfur_scene_texture_image image, void *owner, void (*release)(void *));
const sulfur_scene_texture_image *sulfur_scene_instance_texture_image(const sulfur_scene_instance *instance,
    uint32_t occurrence, const sulfur_texture_resource *binding, uint64_t *revision);
uint64_t sulfur_scene_instance_texture_revision(const sulfur_scene_instance *instance, uint32_t occurrence);
sulfur_status sulfur_scene_instance_set_definition_texture_transform(sulfur_scene_instance *instance,
    uint32_t definition, const sulfur_texture_transform *transform);
const sulfur_texture_transform *sulfur_scene_instance_texture_transform(const sulfur_scene_instance *instance, uint32_t occurrence);
sulfur_status sulfur_scene_instance_set_definition_camera_fov(sulfur_scene_instance *instance, uint32_t definition, float radians);
sulfur_status sulfur_scene_instance_set_definition_navigation(sulfur_scene_instance *instance,
    uint32_t definition, const sulfur_scene_navigation *navigation);
sulfur_status sulfur_scene_instance_set_definition_fog(sulfur_scene_instance *instance, uint32_t definition, const sulfur_fog *fog);
sulfur_status sulfur_scene_instance_set_definition_background_transparency(sulfur_scene_instance *instance,
    uint32_t definition, float transparency);
sulfur_status sulfur_scene_instance_set_mesh_attributes(sulfur_scene_instance *instance, uint32_t mesh,
    const sulfur_vec3f *positions, const sulfur_vec3f *normals, uint32_t count);
const sulfur_scene_mesh *sulfur_scene_instance_mesh_resource(const sulfur_scene_instance *instance, uint32_t mesh,
    uint64_t *revision);
sulfur_status sulfur_scene_instance_replace_primitive(sulfur_scene_instance *instance, uint32_t mesh,
    sulfur_primitive_mesh **owned_primitive, uint32_t material, bool solid, bool retain_sources,
    bool allow_section_changes, size_t retained_overhead, size_t byte_limit);
bool sulfur_scene_instance_mesh_geometry_replaced(const sulfur_scene_instance *instance, uint32_t mesh);
uint64_t sulfur_scene_instance_mesh_geometry_revision(const sulfur_scene_instance *instance, uint32_t mesh);
const sulfur_scene_mesh *sulfur_scene_node_mesh(const sulfur_scene_instance *instance, uint32_t occurrence);
sulfur_status sulfur_scene_instance_get_bounds(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_aabbd *bounds);

sulfur_status sulfur_scene_instance_set_placement(sulfur_scene_instance *instance, uint32_t node,
    const sulfur_scene_placement *placement);
sulfur_status sulfur_scene_instance_get_placement(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_scene_placement *placement);
sulfur_status sulfur_scene_instance_set_local_f64(sulfur_scene_instance *instance, uint32_t node, sulfur_mat4d transform);
sulfur_status sulfur_scene_instance_get_local_f64(const sulfur_scene_instance *instance, uint32_t node, sulfur_mat4d *local);
sulfur_status sulfur_scene_instance_set_external_world(sulfur_scene_instance *instance, uint32_t occurrence,
    const void *authority, const sulfur_mat4d *transform);
sulfur_status sulfur_scene_instance_set_root_f64(sulfur_scene_instance *instance, sulfur_mat4d transform);
sulfur_status sulfur_scene_instance_get_root_f64(const sulfur_scene_instance *instance, sulfur_mat4d *transform);
sulfur_status sulfur_scene_instance_set_parent(sulfur_scene_instance *instance, uint32_t node, uint32_t parent);
sulfur_status sulfur_scene_instance_set_visible(sulfur_scene_instance *instance, uint32_t node, bool visible);
sulfur_status sulfur_scene_instance_set_hidden(sulfur_scene_instance *instance, uint32_t node, bool hidden);
sulfur_status sulfur_scene_instance_get_visible(const sulfur_scene_instance *instance, uint32_t node, bool *visible);
sulfur_status sulfur_scene_instance_set_cast_shadow(sulfur_scene_instance *instance, uint32_t node, bool cast_shadow);
sulfur_status sulfur_scene_instance_get_cast_shadow(const sulfur_scene_instance *instance, uint32_t node, bool *cast_shadow);

/* Definition-scope runtime state. Each *_overridden flag reports whether the
   instance explicitly configured the value; otherwise the value is the
   authored definition value. Camera field of view, fog and background
   transparency resolve through the existing camera, fog and background
   evaluation APIs; this reports only their configured definition overrides. */
typedef struct sulfur_scene_definition_state {
    bool visible;
    bool visible_overridden;
    bool switch_node;
    int32_t switch_choice;
    bool switch_overridden;
    bool collision_enabled;
    bool collision_overridden;
    bool billboard;
    sulfur_vec3f billboard_axis;
    bool billboard_axis_overridden;
    bool camera_fov_overridden;
    float camera_fov;
    bool navigation_overridden;
    bool fog_overridden;
    bool background_transparency_overridden;
    float background_transparency;
} sulfur_scene_definition_state;

/* Occurrence-scope runtime state. visible and hidden are the values configured
   on this occurrence, or inherited from its definition when the occurrence has
   no explicit visibility override. effective_visible applies hierarchy,
   switch, level-of-detail and hidden state, as resolved by the last update.
   collision_enabled is configured on the occurrence's definition;
   effective_collision additionally requires every ancestor to be enabled,
   visible and selected by switch and level-of-detail groups. switch_selected
   reports whether a switch parent currently selects this occurrence. */
typedef struct sulfur_scene_occurrence_state {
    uint32_t definition;
    bool visible;
    bool visibility_overridden;
    bool hidden;
    bool effective_visible;
    bool cast_shadow;
    bool collision_enabled;
    bool effective_collision;
    bool switch_selected;
} sulfur_scene_occurrence_state;

sulfur_status sulfur_scene_instance_get_definition_state(const sulfur_scene_instance *instance, uint32_t definition,
    sulfur_scene_definition_state *state);
sulfur_status sulfur_scene_instance_get_definition_navigation(const sulfur_scene_instance *instance,
    uint32_t definition, sulfur_scene_navigation *navigation, bool *overridden);
sulfur_status sulfur_scene_instance_get_occurrence_state(const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_scene_occurrence_state *state);
sulfur_status sulfur_scene_instance_invalidate(sulfur_scene_instance *instance, uint32_t node);
sulfur_status sulfur_scene_instance_update_at(sulfur_scene_instance *instance, double time);
sulfur_status sulfur_scene_instance_get_world_f64(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4d *world, sulfur_mat4d *geometry_world);
sulfur_status sulfur_scene_instance_get_render_transform(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_vec3d origin, sulfur_mat4f *geometry);
bool sulfur_scene_instance_is_evaluated(const sulfur_scene_instance *instance);
sulfur_status sulfur_scene_instance_visible_bounds(const sulfur_scene_instance *instance, sulfur_aabbd *bounds,
    bool *found);
uint64_t sulfur_scene_instance_revision(const sulfur_scene_instance *instance);
uint64_t sulfur_scene_instance_material_revision(const sulfur_scene_instance *instance);
uint64_t sulfur_scene_instance_lighting_revision(const sulfur_scene_instance *instance);
uint32_t sulfur_scene_instance_updated_nodes(const sulfur_scene_instance *instance);
typedef struct sulfur_scene_stats {
    uint32_t definitions, occurrences, mesh_resources;
    size_t owned_asset_bytes, owned_instance_bytes;
} sulfur_scene_stats;

sulfur_status sulfur_scene_instance_get_stats(const sulfur_scene_instance *instance, sulfur_scene_stats *stats);
sulfur_status sulfur_scene_instance_set_morph(sulfur_scene_instance *instance, uint32_t node, uint32_t channel, float weight);
sulfur_status sulfur_scene_instance_get_morph(const sulfur_scene_instance *instance, uint32_t node, uint32_t channel, float *weight);
sulfur_status sulfur_scene_instance_set_definition_morph(sulfur_scene_instance *instance, uint32_t definition,
    uint32_t channel, float weight);
sulfur_status sulfur_scene_instance_set_morph_positions(sulfur_scene_instance *instance,
    const sulfur_scene_morph_position_update *updates, uint32_t count);
const sulfur_vec3f *sulfur_scene_instance_morph_positions(const sulfur_scene_instance *instance, uint32_t node,
    uint32_t channel, uint32_t shape);
uint64_t sulfur_scene_instance_morph_position_revision(const sulfur_scene_instance *instance, uint32_t node);

/*
 * Versioned runtime state. Subsystems capture their mutable runtime state into tagged
 * sections of one container and restore it from them; applications decide when to
 * capture and where to store the serialized bytes. A serialized state is accepted only
 * by the same SULFUR_SCENE_STATE_VERSION and host byte order, and its checksum and every
 * section's compatibility data are validated before anything is restored. State that a
 * subsystem cannot capture is never dropped silently: it is listed as unsupported.
 * The container owns its sections; sulfur_scene_state_serialize returns bytes owned by
 * the state that stay valid until the state changes or is destroyed.
 */
#define SULFUR_SCENE_STATE_VERSION 1U
#define SULFUR_SCENE_STATE_TAG(a, b, c, d) \
    ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << 8) | ((uint32_t)(uint8_t)(c) << 16) | ((uint32_t)(uint8_t)(d) << 24))

typedef struct sulfur_scene_state sulfur_scene_state;

sulfur_status sulfur_scene_state_create(sulfur_scene_state **state);
void sulfur_scene_state_destroy(sulfur_scene_state *state);
sulfur_status sulfur_scene_state_serialize(sulfur_scene_state *state, const void **data, size_t *size);
sulfur_status sulfur_scene_state_deserialize(const void *data, size_t size, sulfur_scene_state **state);
sulfur_status sulfur_scene_state_set_section(sulfur_scene_state *state, uint32_t tag, uint32_t version,
    const void *data, size_t size);
/* Returns SULFUR_STATUS_UNSUPPORTED when the state holds no section with this tag. */
sulfur_status sulfur_scene_state_get_section(const sulfur_scene_state *state, uint32_t tag, uint32_t *version,
    const void **data, size_t *size);
sulfur_status sulfur_scene_state_add_unsupported(sulfur_scene_state *state, const char *description);
size_t sulfur_scene_state_unsupported_count(const sulfur_scene_state *state);
const char *sulfur_scene_state_unsupported(const sulfur_scene_state *state, size_t index);

/*
 * Captures and restores the instance's mutable state: time, local and placement overrides,
 * visibility, switch choices and other definition edits, bindable stacks (active viewpoint,
 * navigation, background, fog), morph weights, material assignments and material, light
 * and camera edits, camera offsets and camera transitions. Restoring requires an instance
 * of the same scene structure and replaces all of those edits; it returns
 * SULFUR_STATUS_INVALID_ARGUMENT for an incompatible state without changing the instance.
 * Mesh attribute, morph position, texture image, background and environment edits, live
 * particles and decals are reported as unsupported.
 */
sulfur_status sulfur_scene_instance_capture_state(const sulfur_scene_instance *instance, sulfur_scene_state *state);
sulfur_status sulfur_scene_instance_restore_state(sulfur_scene_instance *instance, const sulfur_scene_state *state);

#ifdef __cplusplus
}
#endif

#endif
