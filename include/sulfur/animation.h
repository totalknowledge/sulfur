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
} sulfur_animation_target;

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
} sulfur_animation_appearance_property;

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

typedef struct sulfur_animation_sample {
    const sulfur_animation_clip *clip;
    double time;
    const uint32_t *node_mapping;
    uint32_t mapping_count;
    const uint32_t *definition_mapping;
    uint32_t definition_mapping_count;
} sulfur_animation_sample;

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

typedef sulfur_status (*sulfur_animation_coordinate_fn)(sulfur_vec3d first, sulfur_vec3d second,
    double fraction, sulfur_vec3d *result, void *user);

sulfur_status sulfur_animation_interpolate_position(const sulfur_coordinate_system *system,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_fn custom, void *user, sulfur_vec3d *result);

sulfur_status sulfur_animation_apply_position(sulfur_scene_instance *instance, uint32_t node,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_fn custom, void *user);
sulfur_status sulfur_animation_apply_definition_position(sulfur_scene_instance *instance, uint32_t definition,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_fn custom, void *user);

sulfur_status sulfur_animation_track_sample(const sulfur_animation_track *track, double time, sulfur_vec4f *value);
sulfur_status sulfur_animation_apply_appearance(sulfur_scene_instance *instance,
    sulfur_animation_appearance_target target, uint32_t index, uint32_t section,
    sulfur_animation_appearance_property property, const sulfur_animation_track *track, double time);
sulfur_status sulfur_animation_playback_advance(const sulfur_animation_clip *clip, double elapsed,
    sulfur_animation_playback *playback);
sulfur_status sulfur_animation_bind(const sulfur_scene_asset *source, const sulfur_animation_clip *clip,
    const sulfur_scene_asset *target, const uint32_t *explicit_map, uint32_t *mapping, uint32_t mapping_count);
sulfur_status sulfur_animation_bind_with_diagnostic(const sulfur_scene_asset *source, const sulfur_animation_clip *clip,
    const sulfur_scene_asset *target, const uint32_t *explicit_map, uint32_t *mapping, uint32_t mapping_count,
    sulfur_animation_binding_diagnostic *diagnostic);
sulfur_status sulfur_animation_apply(sulfur_scene_instance *instance, const sulfur_animation_sample *first,
    const sulfur_animation_sample *second, float blend);
sulfur_status sulfur_morph_sample(const sulfur_scene_morph *morph, float weight, uint32_t indices[2], float factors[2]);
sulfur_status sulfur_scene_skin_palette(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *positions, sulfur_mat3f *normals, uint32_t capacity);
sulfur_status sulfur_scene_deform_cpu(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents, uint32_t capacity);

#ifdef __cplusplus
}
#endif

#endif
