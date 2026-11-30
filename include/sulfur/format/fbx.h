#ifndef SULFUR_FORMAT_FBX_H
#define SULFUR_FORMAT_FBX_H

#include <sulfur/format/scene.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_fbx sulfur_fbx;

typedef struct sulfur_asset_resource {
    const void *data;
    size_t size;
    void (*release)(const void *data, void *user);
    void *user;
} sulfur_asset_resource;

typedef sulfur_status (*sulfur_asset_resolve_fn)(const char *path, size_t max_bytes,
    void *user, sulfur_asset_resource *resource);

typedef enum sulfur_fbx_axis {
    SULFUR_FBX_AXIS_SOURCE,
    SULFUR_FBX_AXIS_POSITIVE_X,
    SULFUR_FBX_AXIS_NEGATIVE_X,
    SULFUR_FBX_AXIS_POSITIVE_Y,
    SULFUR_FBX_AXIS_NEGATIVE_Y,
    SULFUR_FBX_AXIS_POSITIVE_Z,
    SULFUR_FBX_AXIS_NEGATIVE_Z,
} sulfur_fbx_axis;

typedef struct sulfur_fbx_axes {
    sulfur_fbx_axis right;
    sulfur_fbx_axis up;
    sulfur_fbx_axis front;
} sulfur_fbx_axes;

typedef enum sulfur_fbx_diagnostic_kind {
    SULFUR_FBX_DIAGNOSTIC_NONE,
    SULFUR_FBX_DIAGNOSTIC_PARSER,
    SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED,
    SULFUR_FBX_DIAGNOSTIC_RESOURCE,
    SULFUR_FBX_DIAGNOSTIC_GEOMETRY,
    SULFUR_FBX_DIAGNOSTIC_SKELETON,
    SULFUR_FBX_DIAGNOSTIC_ANIMATION,
    SULFUR_FBX_DIAGNOSTIC_LIMIT,
} sulfur_fbx_diagnostic_kind;

typedef struct sulfur_fbx_diagnostic {
    char file[512];
    char reason[256];
    sulfur_fbx_diagnostic_kind kind;
    uint32_t warning_count;
} sulfur_fbx_diagnostic;

typedef struct sulfur_fbx_profile {
    double file_seconds;
    double parse_seconds;
    double convert_seconds;
    double geometry_seconds;
    double triangulate_seconds;
    double deduplicate_seconds;
    double bake_seconds;
    double texture_seconds;
    size_t parser_bytes;
    size_t retained_bytes;
} sulfur_fbx_profile;

typedef struct sulfur_fbx_config {
    size_t max_source_bytes;
    size_t max_parser_bytes;
    size_t max_retained_bytes;
    size_t max_external_bytes;
    size_t max_embedded_bytes;
    size_t max_decoded_bytes;
    size_t max_parser_allocations;
    size_t max_bake_samples;
    uint32_t max_nodes;
    uint32_t max_depth;
    uint32_t max_meshes;
    uint32_t max_vertices;
    uint32_t max_indices;
    uint32_t max_polygon_vertices;
    uint32_t max_materials;
    uint32_t max_textures;
    uint32_t max_image_dimension;
    uint32_t max_external_resources;
    uint32_t max_joints;
    uint32_t max_influences;
    uint32_t max_clips;
    uint32_t max_tracks;
    uint32_t max_keyframes;
    uint32_t max_morph_targets;
    double bake_rate;
    double target_unit_meters;
    sulfur_fbx_axes target_axes;
    bool load_geometry;
    bool load_materials;
    bool load_textures;
    bool load_skeletons;
    bool load_animation;
    bool load_cameras;
    bool load_lights;
    bool load_morphs;
    const char *asset_root;
    sulfur_asset_resolve_fn resolve;
    void *resolve_user;
    sulfur_fbx_profile *profile;
} sulfur_fbx_config;

void sulfur_fbx_config_default(sulfur_fbx_config *config);
sulfur_status sulfur_fbx_load_file(const char *path, const sulfur_fbx_config *config,
    sulfur_fbx_diagnostic *diagnostic, sulfur_fbx **fbx);
sulfur_status sulfur_fbx_load_memory(const void *data, size_t size, const char *source_name,
    const sulfur_fbx_config *config, sulfur_fbx_diagnostic *diagnostic, sulfur_fbx **fbx);
const sulfur_scene_asset *sulfur_fbx_get_scene(const sulfur_fbx *fbx);
void sulfur_fbx_destroy(sulfur_fbx *fbx);

#ifdef __cplusplus
}
#endif

#endif
