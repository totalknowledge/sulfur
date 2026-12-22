#ifndef SULFUR_ANIMATION_H
#define SULFUR_ANIMATION_H

#include <sulfur/scene.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_animation_target {
    SULFUR_ANIMATION_TRANSLATION,
    SULFUR_ANIMATION_ROTATION,
    SULFUR_ANIMATION_SCALE,
    SULFUR_ANIMATION_SCALAR,
    SULFUR_ANIMATION_MORPH,
    SULFUR_ANIMATION_APPEARANCE,
    SULFUR_ANIMATION_TEXTURE_TRANSFORM,
    SULFUR_ANIMATION_VISIBILITY,
} sulfur_animation_target;

typedef struct sulfur_animation_interpolator sulfur_animation_interpolator;

typedef enum sulfur_animation_interpolator_mode {
    SULFUR_ANIMATION_INTERPOLATE_LINEAR,
    SULFUR_ANIMATION_INTERPOLATE_ROTATION,
    SULFUR_ANIMATION_INTERPOLATE_COLOR,
    SULFUR_ANIMATION_INTERPOLATE_NORMALS,
    SULFUR_ANIMATION_INTERPOLATE_SPLINE,
    SULFUR_ANIMATION_INTERPOLATE_SQUAD,
    SULFUR_ANIMATION_INTERPOLATE_EASE,
} sulfur_animation_interpolator_mode;

typedef struct sulfur_animation_interpolator_description {
    sulfur_animation_interpolator_mode mode;
    const double *keys, *values, *velocities;
    uint32_t key_count, value_count, velocity_count;
    unsigned components;
    bool closed, normalize_velocity;
} sulfur_animation_interpolator_description;

sulfur_status sulfur_animation_interpolator_create(const sulfur_animation_interpolator_description *description,
    sulfur_animation_interpolator **out);
sulfur_status sulfur_animation_interpolator_create_axis_angle(const sulfur_animation_interpolator_description *description,
    double radians_per_unit, sulfur_animation_interpolator **out);
void sulfur_animation_interpolator_destroy(sulfur_animation_interpolator *interpolator);
size_t sulfur_animation_interpolator_output_size(const sulfur_animation_interpolator *interpolator);
sulfur_status sulfur_animation_interpolator_sample(const sulfur_animation_interpolator *interpolator,
    double fraction, float *result, size_t capacity);
sulfur_status sulfur_animation_interpolator_sample_axis_angle(const sulfur_animation_interpolator *interpolator,
    double fraction, double radians_per_unit, float result[4]);
sulfur_status sulfur_animation_rotation_axis_angle(sulfur_quatd rotation, double radians_per_unit, float result[4]);
sulfur_status sulfur_animation_sample_curve(const sulfur_nurbs_curve *curve, sulfur_vec2d domain, double parameter,
    const sulfur_vec3d *forward, sulfur_vec3d *position, sulfur_quatd *orientation);
sulfur_status sulfur_animation_sample_surface(const sulfur_nurbs_surface *surface, sulfur_vec2d lower,
    sulfur_vec2d upper, sulfur_vec2d parameter, sulfur_nurbs_surface_result *result);
sulfur_status sulfur_animation_rgb_to_hsv(sulfur_vec3d rgb, sulfur_vec3d *hsv);
sulfur_status sulfur_animation_hsv_to_rgb(sulfur_vec3d hsv, sulfur_vec3d *rgb);
sulfur_status sulfur_animation_direction_slerp(sulfur_vec3d a, sulfur_vec3d b, double fraction, sulfur_vec3d *out);
sulfur_status sulfur_animation_direction_rotation(sulfur_vec3d from, sulfur_vec3d to, sulfur_quatd *rotation);

typedef enum sulfur_animation_interpolation {
    SULFUR_ANIMATION_LINEAR,
    SULFUR_ANIMATION_STEP,
    SULFUR_ANIMATION_CUBIC,
} sulfur_animation_interpolation;

typedef enum sulfur_animation_target_scope {
    SULFUR_ANIMATION_OCCURRENCE,
    SULFUR_ANIMATION_DEFINITION,
} sulfur_animation_target_scope;

typedef enum sulfur_animation_appearance_target {
    SULFUR_ANIMATION_SHARED_LIGHT,
    SULFUR_ANIMATION_OCCURRENCE_LIGHT,
    SULFUR_ANIMATION_SHARED_MATERIAL,
    SULFUR_ANIMATION_OCCURRENCE_MATERIAL,
    SULFUR_ANIMATION_SHARED_CAMERA,
    SULFUR_ANIMATION_OCCURRENCE_CAMERA,
} sulfur_animation_appearance_target;

typedef enum sulfur_animation_appearance_property {
    SULFUR_ANIMATION_LIGHT_COLOR,
    SULFUR_ANIMATION_LIGHT_INTENSITY,
    SULFUR_ANIMATION_LIGHT_CONES,
    SULFUR_ANIMATION_LIGHT_ENABLED,
    SULFUR_ANIMATION_MATERIAL_COLOR,
    SULFUR_ANIMATION_MATERIAL_OPACITY,
    SULFUR_ANIMATION_MATERIAL_METALLIC,
    SULFUR_ANIMATION_MATERIAL_ROUGHNESS,
    SULFUR_ANIMATION_MATERIAL_EMISSIVE_INTENSITY,
    SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_OFFSET,
    SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_SCALE,
    SULFUR_ANIMATION_CAMERA_FOV,
    SULFUR_ANIMATION_CAMERA_NEAR_PLANE,
    SULFUR_ANIMATION_CAMERA_FAR_PLANE,
    SULFUR_ANIMATION_CAMERA_CLIP_PLANES,
    SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION,
    SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_X,
    SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_Y,
    SULFUR_ANIMATION_LIGHT_RANGE,
    SULFUR_ANIMATION_LIGHT_ATTENUATION,
    SULFUR_ANIMATION_LIGHT_DISTANCE_SCALE,
    SULFUR_ANIMATION_LIGHT_MINIMUM_DISTANCE,
    SULFUR_ANIMATION_MATERIAL_EMISSIVE_COLOR,
    SULFUR_ANIMATION_MATERIAL_SPECULAR_COLOR,
    SULFUR_ANIMATION_MATERIAL_SPECULAR_STRENGTH,
    SULFUR_ANIMATION_MATERIAL_IOR,
    SULFUR_ANIMATION_MATERIAL_CLEARCOAT,
    SULFUR_ANIMATION_MATERIAL_CLEARCOAT_ROUGHNESS,
    SULFUR_ANIMATION_MATERIAL_CLEARCOAT_NORMAL_STRENGTH,
    SULFUR_ANIMATION_MATERIAL_SHEEN_COLOR,
    SULFUR_ANIMATION_MATERIAL_SHEEN_ROUGHNESS,
    SULFUR_ANIMATION_MATERIAL_ANISOTROPY,
    SULFUR_ANIMATION_MATERIAL_ANISOTROPY_ROTATION,
    SULFUR_ANIMATION_MATERIAL_TRANSMISSION,
    SULFUR_ANIMATION_MATERIAL_THICKNESS,
    SULFUR_ANIMATION_MATERIAL_ATTENUATION_DISTANCE,
    SULFUR_ANIMATION_MATERIAL_ATTENUATION_COLOR,
    SULFUR_ANIMATION_MATERIAL_IRIDESCENCE,
    SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_IOR,
    SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MIN,
    SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MAX,
    SULFUR_ANIMATION_MATERIAL_DISPERSION,
    SULFUR_ANIMATION_MATERIAL_NORMAL_STRENGTH,
    SULFUR_ANIMATION_MATERIAL_OCCLUSION_STRENGTH,
    SULFUR_ANIMATION_MATERIAL_OCCLUSION,
    SULFUR_ANIMATION_MATERIAL_ALPHA_CUTOFF,
    SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_ROTATION,
    SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_CENTER,
    SULFUR_ANIMATION_CAMERA_ASPECT,
    SULFUR_ANIMATION_LIGHT_INNER_CONE,
    SULFUR_ANIMATION_LIGHT_OUTER_CONE,
    SULFUR_ANIMATION_MATERIAL_BASE_COLOR,
    SULFUR_ANIMATION_MATERIAL_NORMALIZED_SHININESS,
    SULFUR_ANIMATION_MATERIAL_AMBIENT_INTENSITY,
} sulfur_animation_appearance_property;

sulfur_status sulfur_animation_apply_material_value(sulfur_mesh_material *material,
    sulfur_animation_appearance_property property, sulfur_vec4f value);

typedef enum sulfur_animation_texture_binding {
    SULFUR_ANIMATION_TEXTURE_DIFFUSE,
    SULFUR_ANIMATION_TEXTURE_OPACITY,
    SULFUR_ANIMATION_TEXTURE_BUMP,
    SULFUR_ANIMATION_TEXTURE_AMBIENT,
    SULFUR_ANIMATION_TEXTURE_SPECULAR,
    SULFUR_ANIMATION_TEXTURE_SHININESS,
    SULFUR_ANIMATION_TEXTURE_EMISSIVE,
    SULFUR_ANIMATION_TEXTURE_NORMAL,
    SULFUR_ANIMATION_TEXTURE_DISPLACEMENT,
    SULFUR_ANIMATION_TEXTURE_METALLIC,
    SULFUR_ANIMATION_TEXTURE_ROUGHNESS,
    SULFUR_ANIMATION_TEXTURE_OCCLUSION,
    SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_STRENGTH,
    SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_COLOR,
    SULFUR_ANIMATION_TEXTURE_CLEARCOAT,
    SULFUR_ANIMATION_TEXTURE_CLEARCOAT_ROUGHNESS,
    SULFUR_ANIMATION_TEXTURE_CLEARCOAT_NORMAL,
    SULFUR_ANIMATION_TEXTURE_SHEEN_COLOR,
    SULFUR_ANIMATION_TEXTURE_SHEEN_ROUGHNESS,
    SULFUR_ANIMATION_TEXTURE_ANISOTROPY,
    SULFUR_ANIMATION_TEXTURE_TRANSMISSION,
    SULFUR_ANIMATION_TEXTURE_THICKNESS,
    SULFUR_ANIMATION_TEXTURE_IRIDESCENCE,
    SULFUR_ANIMATION_TEXTURE_IRIDESCENCE_THICKNESS,
    SULFUR_ANIMATION_TEXTURE_DIFFUSE_TRANSMISSION,
    SULFUR_ANIMATION_TEXTURE_DIFFUSE_TRANSMISSION_COLOR,
    SULFUR_ANIMATION_TEXTURE_REFLECTION_SPHERE,
    SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_RIGHT,
    SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_LEFT,
    SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_TOP,
    SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_BOTTOM,
    SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_FRONT,
    SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_BACK,
} sulfur_animation_texture_binding;

typedef enum sulfur_animation_texture_property {
    SULFUR_ANIMATION_TEXTURE_OFFSET,
    SULFUR_ANIMATION_TEXTURE_SCALE,
    SULFUR_ANIMATION_TEXTURE_ROTATION,
    SULFUR_ANIMATION_TEXTURE_CENTER,
} sulfur_animation_texture_property;

typedef struct sulfur_animation_key {
    double time;
    sulfur_vec4f value;
    sulfur_vec4f incoming;
    sulfur_vec4f outgoing;
    sulfur_animation_interpolation interpolation;
} sulfur_animation_key;

typedef struct sulfur_animation_track {
    sulfur_animation_target target;
    uint32_t index;
    uint32_t channel;
    const char *property;
    const sulfur_animation_key *keys;
    uint32_t key_count;
    sulfur_animation_target_scope scope;
    sulfur_animation_appearance_target appearance_target;
    sulfur_animation_appearance_property appearance_property;
    sulfur_animation_texture_binding texture_binding;
    sulfur_animation_texture_property texture_property;
} sulfur_animation_track;

struct sulfur_animation_clip {
    const char *name;
    double start;
    double end;
    const sulfur_animation_track *tracks;
    uint32_t track_count;
};

typedef struct sulfur_animation_playback {
    double time;
    double speed;
    bool loop;
    bool paused;
} sulfur_animation_playback;

#define SULFUR_TIME_SENSOR_MAX_COUNT 1024U

typedef enum sulfur_time_sensor_input {
    SULFUR_TIME_CYCLE_INTERVAL, SULFUR_TIME_START, SULFUR_TIME_STOP,
    SULFUR_TIME_PAUSE, SULFUR_TIME_RESUME, SULFUR_TIME_ENABLED, SULFUR_TIME_LOOP,
} sulfur_time_sensor_input;

typedef enum sulfur_time_sensor_output {
    SULFUR_TIME_FRACTION, SULFUR_TIME_ABSOLUTE, SULFUR_TIME_CYCLE,
    SULFUR_TIME_ELAPSED, SULFUR_TIME_IS_ACTIVE, SULFUR_TIME_IS_PAUSED,
} sulfur_time_sensor_output;

typedef union sulfur_time_sensor_value {
    double seconds;
    float fraction;
    bool boolean;
} sulfur_time_sensor_value;

typedef struct sulfur_time_sensor_event {
    uint32_t sensor;
    sulfur_time_sensor_output output;
    double timestamp;
    sulfur_time_sensor_value value;
} sulfur_time_sensor_event;

typedef void (*sulfur_time_sensor_emit)(const sulfur_time_sensor_event *event, void *user);

typedef struct sulfur_time_sensor_state {
    sulfur_time_sensor_inputs inputs;
    const char *name, *description;
    uint64_t source_id;
    uint32_t occurrence;
    double elapsed, cycle_time, time;
    float fraction;
    bool active, paused;
} sulfur_time_sensor_state;

sulfur_time_sensor_inputs sulfur_time_sensor_default_inputs(void);
sulfur_status sulfur_time_sensors_prepare(sulfur_scene_instance *instance, uint32_t *count);
sulfur_status sulfur_time_sensors_step(sulfur_scene_instance *instance, double simulation_time,
    sulfur_time_sensor_emit emit, void *user);
sulfur_status sulfur_time_sensor_find(const sulfur_scene_instance *instance, uint32_t occurrence, uint32_t *sensor);
sulfur_status sulfur_time_sensor_get(const sulfur_scene_instance *instance, uint32_t sensor, sulfur_time_sensor_state *state);
sulfur_status sulfur_time_sensor_set(sulfur_scene_instance *instance, uint32_t sensor, sulfur_time_sensor_input input,
    sulfur_time_sensor_value value, sulfur_time_sensor_emit emit, void *user, bool *accepted);
double sulfur_time_sensors_deadline(const sulfur_scene_instance *instance, double sample_period);
/*
 * Captures and restores every time sensor's inputs, activity, pause and cycle timing so
 * a restored sensor resumes its cycle without restarting or emitting events again.
 */
sulfur_status sulfur_time_sensors_capture_state(const sulfur_scene_instance *instance, sulfur_scene_state *state);
sulfur_status sulfur_time_sensors_restore_state(sulfur_scene_instance *instance, const sulfur_scene_state *state);

typedef struct sulfur_animation_sample {
    const sulfur_animation_clip *clip;
    double time;
    const uint32_t *node_mapping;
    uint32_t mapping_count;
    const uint32_t *definition_mapping;
    uint32_t definition_mapping_count;
} sulfur_animation_sample;

typedef struct sulfur_animation_layer {
    sulfur_animation_sample sample;
    float weight;
} sulfur_animation_layer;

typedef enum sulfur_animation_binding_issue {
    SULFUR_ANIMATION_BINDING_NONE,
    SULFUR_ANIMATION_BINDING_COORDINATES,
    SULFUR_ANIMATION_BINDING_MISSING_NODE,
    SULFUR_ANIMATION_BINDING_AMBIGUOUS_NODE,
    SULFUR_ANIMATION_BINDING_HIERARCHY,
    SULFUR_ANIMATION_BINDING_REST_POSE,
    SULFUR_ANIMATION_BINDING_PROPERTY,
} sulfur_animation_binding_issue;

typedef struct sulfur_animation_binding_diagnostic {
    sulfur_animation_binding_issue issue;
    uint32_t node;
    const char *property;
} sulfur_animation_binding_diagnostic;

typedef enum sulfur_animation_coordinates {
    SULFUR_ANIMATION_COORDINATES_NATIVE,
    SULFUR_ANIMATION_COORDINATES_CARTESIAN,
    SULFUR_ANIMATION_COORDINATES_PERIODIC,
    SULFUR_ANIMATION_COORDINATES_SPHERICAL_DIRECTION,
    SULFUR_ANIMATION_COORDINATES_CUSTOM,
} sulfur_animation_coordinates;

typedef sulfur_status (*sulfur_animation_coordinate_function)(sulfur_vec3d first, sulfur_vec3d second,
    double fraction, sulfur_vec3d *result, void *user);

sulfur_status sulfur_animation_interpolate_position(const sulfur_coordinate_system *system,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_function custom, void *user, sulfur_vec3d *result);

sulfur_status sulfur_animation_apply_position(sulfur_scene_instance *instance, uint32_t node,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_function custom, void *user);
sulfur_status sulfur_animation_apply_definition_position(sulfur_scene_instance *instance, uint32_t definition,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_function custom, void *user);

sulfur_status sulfur_animation_track_sample(const sulfur_animation_track *track, double time, sulfur_vec4f *value);
sulfur_status sulfur_animation_apply_appearance(sulfur_scene_instance *instance,
    sulfur_animation_appearance_target target, uint32_t index, uint32_t section,
    sulfur_animation_appearance_property property, const sulfur_animation_track *track, double time);
sulfur_status sulfur_animation_apply_texture_transform(sulfur_scene_instance *instance,
    sulfur_animation_appearance_target target, uint32_t index, uint32_t section,
    sulfur_animation_texture_binding binding, sulfur_animation_texture_property property,
    const sulfur_animation_track *track, double time);
sulfur_status sulfur_animation_playback_advance(const sulfur_animation_clip *clip, double elapsed,
    sulfur_animation_playback *playback);
sulfur_status sulfur_animation_bind(const sulfur_scene_asset *source, const sulfur_animation_clip *clip,
    const sulfur_scene_asset *target, const uint32_t *explicit_map, uint32_t *mapping, uint32_t mapping_count);
sulfur_status sulfur_animation_bind_with_diagnostic(const sulfur_scene_asset *source, const sulfur_animation_clip *clip,
    const sulfur_scene_asset *target, const uint32_t *explicit_map, uint32_t *mapping, uint32_t mapping_count,
    sulfur_animation_binding_diagnostic *diagnostic);
sulfur_status sulfur_animation_apply(sulfur_scene_instance *instance, const sulfur_animation_sample *first,
    const sulfur_animation_sample *second, float blend);
sulfur_status sulfur_animation_apply_layers(sulfur_scene_instance *instance,
    const sulfur_animation_layer *layers, size_t count);
sulfur_status sulfur_morph_sample(const sulfur_scene_morph *morph, float weight, uint32_t indices[2], float factors[2]);
typedef struct sulfur_skin_joint_weights {
    const int32_t *vertices;
    const double *weights;
    size_t count;
} sulfur_skin_joint_weights;

typedef struct sulfur_skin_weights {
    uint32_t *offsets;
    sulfur_skin_influence *influences;
    uint32_t vertex_count, influence_count;
} sulfur_skin_weights;

sulfur_status sulfur_skin_weights_from_joints(const sulfur_skin_joint_weights *groups, uint32_t joint_count,
    uint32_t vertex_count, uint32_t max_influences, sulfur_skin_weights *weights, uint32_t *invalid_joint);
sulfur_status sulfur_skin_weights_remap(const sulfur_skin_weights *source, const sulfur_mesh_mappings *mappings,
    uint32_t max_influences, size_t max_bytes, sulfur_skin_weights *weights);
void sulfur_skin_weights_destroy(sulfur_skin_weights *weights);

sulfur_status sulfur_scene_skin_palette(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *positions, sulfur_mat3f *normals, uint32_t capacity);
sulfur_status sulfur_scene_morph_joint_transform(const sulfur_scene_instance *instance, uint32_t node,
    uint32_t joint, sulfur_mat3f *transform);
sulfur_status sulfur_scene_deform_cpu(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents, uint32_t capacity);
sulfur_status sulfur_scene_deformed_bounds(const sulfur_scene_instance *instance, uint32_t node, sulfur_aabbd *bounds);
sulfur_status sulfur_scene_deformed_visible_bounds(const sulfur_scene_instance *instance, sulfur_aabbd *bounds, bool *found);
typedef struct sulfur_animation_frames {
    const double *values;
    uint32_t frame_count, channel_count;
} sulfur_animation_frames;

const double *sulfur_animation_frame_values(sulfur_animation_frames frames,uint32_t frame);
uint32_t sulfur_animation_frame_advance(uint32_t frame, uint32_t first, uint32_t last,
    int32_t increment, bool wrap, bool *crossed);

typedef enum sulfur_animation_transform_component {
    SULFUR_ANIMATION_TRANSLATE_X, SULFUR_ANIMATION_TRANSLATE_Y, SULFUR_ANIMATION_TRANSLATE_Z,
    SULFUR_ANIMATION_ROTATE_X, SULFUR_ANIMATION_ROTATE_Y, SULFUR_ANIMATION_ROTATE_Z,
    SULFUR_ANIMATION_SCALE_X, SULFUR_ANIMATION_SCALE_Y, SULFUR_ANIMATION_SCALE_Z,
} sulfur_animation_transform_component;

sulfur_status sulfur_animation_validate_transform_frames(sulfur_animation_frames frames, uint32_t first_channel,
    const uint8_t *components, size_t count, double maximum_magnitude, bool require_positive_scale);

sulfur_status sulfur_animation_frame_transform(sulfur_animation_frames frames, uint32_t frame,
    uint32_t first_channel, const uint8_t *components, size_t count, const bool *enabled, size_t enabled_count,
    double angle_turn, sulfur_quatd rotation_baseline, sulfur_spatial_transform *transform, bool *changed);

typedef enum sulfur_animation_sequence_action {
    SULFUR_ANIMATION_SEQUENCE_SEEK,
    SULFUR_ANIMATION_SEQUENCE_NEXT,
    SULFUR_ANIMATION_SEQUENCE_PREVIOUS,
} sulfur_animation_sequence_action;

sulfur_status sulfur_animation_validate_integer_sequence(const double *values, size_t count, bool keys);
bool sulfur_animation_step_sequence(const double *keys, size_t count, sulfur_animation_sequence_action action,
    double time, size_t *index, bool *sampled);

typedef struct sulfur_animation_frame_player {
    double duration, deadline, started, elapsed;
    uint32_t first, last, frame, selected_frame;
    int32_t increment;
    bool running, loop, seek_pending;
} sulfur_animation_frame_player;

typedef enum sulfur_animation_frame_event {
    SULFUR_ANIMATION_FRAME_IDLE,
    SULFUR_ANIMATION_FRAME_STARTED,
    SULFUR_ANIMATION_FRAME_SAMPLED,
    SULFUR_ANIMATION_FRAME_LOOPED,
} sulfur_animation_frame_event;

void sulfur_animation_frame_player_reschedule(sulfur_animation_frame_player *player, double time);
bool sulfur_animation_frame_player_seek(sulfur_animation_frame_player *player, uint32_t frame, uint32_t frame_count);
sulfur_animation_frame_event sulfur_animation_frame_player_step(sulfur_animation_frame_player *player,
    uint32_t frame_count, double time);

#ifdef __cplusplus
}
#endif

#endif
