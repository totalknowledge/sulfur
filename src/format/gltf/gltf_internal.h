#ifndef SULFUR_GLTF_INTERNAL_H
#define SULFUR_GLTF_INTERNAL_H

#include <sulfur/animation.h>
#include <sulfur/format/gltf.h>

#include <cgltf.h>
#include <stdatomic.h>
#include "../asset_io_internal.h"

enum { GLTF_MAX_DEPTH = 256, GLTF_MAX_NODES = 1048576 };

typedef struct gltf_buffer {
    sulfur_asset_resource resource;
    const char *resolved, *effective;
    char *local_location;
    size_t previous_external;
} gltf_buffer;

typedef struct gltf_decoded_accessor {
    uint8_t *data;
    bool unavailable;
} gltf_decoded_accessor;

typedef struct gltf_image_location {
    char *resolved, *effective;
    uint32_t index;
} gltf_image_location;

typedef struct gltf_images {
    atomic_size_t references;
    uint32_t count;
    sulfur_texture_resource *textures;
    sulfur_mesh_material *materials;
    uint32_t material_count;
    gltf_image_location *locations;
    size_t source_count;
    sulfur_mesh_image entries[];
} gltf_images;

struct sulfur_gltf_document {
    cgltf_data *parsed;
    union parser_allocation *parser_allocations;
    sulfur_asset_resource source_bytes;
    gltf_buffer *buffers;
    gltf_decoded_accessor *decoded_accessors;
    gltf_images *images;
    sulfur_gltf_information info;
    sulfur_gltf_diagnostic warning;
    asset_budget budget;
    const char *source;
    char source_label[512];
    bool allocation_limit, interrupted, parsing, load_deadline_started;
};

sulfur_status gltf_failure(sulfur_gltf_diagnostic *diagnostic, sulfur_gltf_diagnostic_kind kind,
    size_t index, const char *property, sulfur_asset_failure failure, sulfur_status status, const char *reason);
sulfur_status gltf_checkpoint(const sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_load_buffers(sulfur_gltf_document *document, const sulfur_gltf_configuration *config,
    bool file, const uint8_t *bin, size_t bin_size, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_decode_meshopt(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_decode_draco(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_load_images(sulfur_gltf_document *document, const sulfur_gltf_configuration *config,
    bool file, sulfur_gltf_diagnostic *diagnostic);
void gltf_release_images(void *resource);
sulfur_status gltf_load_textures(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_load_materials(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_build_geometry(const sulfur_gltf_document *document, size_t index,
    const sulfur_mesh_limits *limits, sulfur_gltf_diagnostic *diagnostic, sulfur_mesh **out);
void gltf_assign_materials(const sulfur_gltf_document *document, sulfur_mesh *mesh);
sulfur_status gltf_validate_primitive_textures(const cgltf_primitive *primitive);
sulfur_status gltf_validate_material_variants(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
int gltf_texcoord(const cgltf_texture_view *view);
sulfur_status gltf_validate_structure(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_validate_layout(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_validate_values(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_gltf_component_type gltf_component(cgltf_component_type type);
sulfur_status gltf_node_transform(const cgltf_node *source, sulfur_scene_node *node);
sulfur_status gltf_node_visibility(const cgltf_node *node, bool *visible);
sulfur_status gltf_material_scatter(const cgltf_material *material, bool *present, float *strength,
    sulfur_vec3f *color, float *anisotropy);
void gltf_inspect(sulfur_gltf_document *document, sulfur_gltf_format format);

typedef enum gltf_pointer_kind {
    GLTF_POINTER_NONE,
    GLTF_POINTER_NODE_TRANSLATION,
    GLTF_POINTER_NODE_ROTATION,
    GLTF_POINTER_NODE_SCALE,
    GLTF_POINTER_NODE_WEIGHTS,
    GLTF_POINTER_NODE_VISIBILITY,
    GLTF_POINTER_CAMERA_PROPERTY,
    GLTF_POINTER_LIGHT_PROPERTY,
    GLTF_POINTER_MATERIAL_PROPERTY,
    GLTF_POINTER_TEXTURE_TRANSFORM,
} gltf_pointer_kind;

typedef struct gltf_pointer_target {
    gltf_pointer_kind kind;
    size_t index;
    cgltf_type expected_type;
    sulfur_animation_appearance_property appearance_property;
    sulfur_animation_texture_binding texture_binding;
    sulfur_animation_texture_binding secondary_texture_binding;
    bool has_secondary_texture;
    sulfur_animation_texture_property texture_property;
} gltf_pointer_target;

bool gltf_channel_has_pointer_extension(const cgltf_animation_channel *channel);
sulfur_status gltf_resolve_animation_pointer(const cgltf_data *data, const cgltf_animation_channel *channel,
    gltf_pointer_target *target);
bool gltf_json_valid(const void *data, size_t size, const asset_deadline *deadline);

#endif
