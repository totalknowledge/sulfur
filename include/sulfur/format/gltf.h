#ifndef SULFUR_FORMAT_GLTF_H
#define SULFUR_FORMAT_GLTF_H

#include <sulfur/format/asset.h>
#include <sulfur/scene.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SULFUR_GLTF_NO_INDEX SIZE_MAX

typedef struct sulfur_gltf_document sulfur_gltf_document;

typedef enum sulfur_gltf_format {
    SULFUR_GLTF_AUTO,
    SULFUR_GLTF_JSON,
    SULFUR_GLTF_GLB,
} sulfur_gltf_format;

typedef enum sulfur_gltf_object_kind {
    SULFUR_GLTF_SCENE,
    SULFUR_GLTF_NODE,
    SULFUR_GLTF_MESH,
    SULFUR_GLTF_MATERIAL,
    SULFUR_GLTF_TEXTURE,
    SULFUR_GLTF_IMAGE,
    SULFUR_GLTF_SAMPLER,
    SULFUR_GLTF_CAMERA,
    SULFUR_GLTF_SKIN,
    SULFUR_GLTF_ANIMATION,
    SULFUR_GLTF_BUFFER,
    SULFUR_GLTF_BUFFER_VIEW,
    SULFUR_GLTF_ACCESSOR,
    SULFUR_GLTF_MATERIAL_VARIANT,
    SULFUR_GLTF_OBJECT_COUNT,
} sulfur_gltf_object_kind;

typedef enum sulfur_gltf_component_type {
    SULFUR_GLTF_I8 = 5120,
    SULFUR_GLTF_U8 = 5121,
    SULFUR_GLTF_I16 = 5122,
    SULFUR_GLTF_U16 = 5123,
    SULFUR_GLTF_U32 = 5125,
    SULFUR_GLTF_F32 = 5126,
} sulfur_gltf_component_type;

typedef enum sulfur_gltf_element_type {
    SULFUR_GLTF_SCALAR,
    SULFUR_GLTF_VEC2,
    SULFUR_GLTF_VEC3,
    SULFUR_GLTF_VEC4,
    SULFUR_GLTF_MAT2,
    SULFUR_GLTF_MAT3,
    SULFUR_GLTF_MAT4,
} sulfur_gltf_element_type;

typedef enum sulfur_gltf_buffer_target {
    SULFUR_GLTF_BUFFER_GENERIC,
    SULFUR_GLTF_BUFFER_ATTRIBUTES = 34962,
    SULFUR_GLTF_BUFFER_INDICES = 34963,
} sulfur_gltf_buffer_target;

typedef enum sulfur_gltf_diagnostic_kind {
    SULFUR_GLTF_DIAGNOSTIC_NONE,
    SULFUR_GLTF_DIAGNOSTIC_JSON,
    SULFUR_GLTF_DIAGNOSTIC_CONTAINER,
    SULFUR_GLTF_DIAGNOSTIC_VERSION,
    SULFUR_GLTF_DIAGNOSTIC_STRUCTURE,
    SULFUR_GLTF_DIAGNOSTIC_RESOURCE,
    SULFUR_GLTF_DIAGNOSTIC_BUFFER_VIEW,
    SULFUR_GLTF_DIAGNOSTIC_ACCESSOR,
    SULFUR_GLTF_DIAGNOSTIC_EXTENSION,
    SULFUR_GLTF_DIAGNOSTIC_CONVERSION,
} sulfur_gltf_diagnostic_kind;

typedef struct sulfur_gltf_diagnostic {
    sulfur_gltf_diagnostic_kind kind;
    size_t index;
    char property[48];
    sulfur_asset_diagnostic asset;
} sulfur_gltf_diagnostic;

typedef struct sulfur_gltf_configuration {
    sulfur_gltf_format format;
    sulfur_asset_limits limits;
    const char *asset_root;
    sulfur_asset_resolve_relative_function resolve_relative;
    sulfur_asset_resolve_function resolve;
    void *resolve_user;
    bool (*cancelled)(void *user);
    void *cancel_user;
    size_t max_images, max_image_source_bytes, max_image_decoded_bytes, max_decoded_image_bytes;
    uint32_t max_image_dimension;
} sulfur_gltf_configuration;

typedef struct sulfur_gltf_information {
    sulfur_gltf_format format;
    const char *version, *min_version, *generator, *copyright, *extras, *asset_extras;
    size_t counts[SULFUR_GLTF_OBJECT_COUNT];
    size_t default_scene, extensions_used_count, extensions_required_count;
} sulfur_gltf_information;

typedef struct sulfur_gltf_image_information {
    const char *name, *uri, *mime_type, *resolved, *effective;
    size_t buffer_view;
    const sulfur_image *image;
} sulfur_gltf_image_information;

typedef struct sulfur_gltf_object_information {
    const char *name, *extras;
    size_t child_count;
} sulfur_gltf_object_information;

typedef struct sulfur_gltf_primitive_information {
    unsigned mode;
    size_t indices, material, attribute_count, morph_target_count;
    const char *extras;
} sulfur_gltf_primitive_information;

typedef struct sulfur_gltf_node_links {
    size_t mesh, camera, skin;
} sulfur_gltf_node_links;

typedef enum sulfur_gltf_animation_path {
    SULFUR_GLTF_TRANSLATION,
    SULFUR_GLTF_ROTATION,
    SULFUR_GLTF_SCALE,
    SULFUR_GLTF_WEIGHTS,
    SULFUR_GLTF_POINTER,
} sulfur_gltf_animation_path;

typedef struct sulfur_gltf_animation_channel {
    size_t node, input_accessor, output_accessor;
    sulfur_gltf_animation_path path;
} sulfur_gltf_animation_channel;

typedef struct sulfur_gltf_scene_source_node {
    size_t node;
    sulfur_gltf_node_links links;
} sulfur_gltf_scene_source_node;

typedef struct sulfur_gltf_scene_source_channel {
    size_t animation, channel;
    sulfur_gltf_animation_channel target;
} sulfur_gltf_scene_source_channel;

typedef struct sulfur_gltf_scene_sources {
    size_t scene;
    const sulfur_gltf_scene_source_node *nodes;
    size_t node_count;
    const sulfur_gltf_scene_source_channel *channels;
    size_t channel_count;
    size_t accounted_bytes;
} sulfur_gltf_scene_sources;

typedef struct sulfur_gltf_buffer_information {
    const char *name, *uri;
    const void *data;
    size_t size;
    const char *resolved, *effective;
} sulfur_gltf_buffer_information;

typedef struct sulfur_gltf_buffer_view_information {
    const char *name;
    size_t buffer, offset, size, stride;
    sulfur_gltf_buffer_target target;
    bool compressed;
} sulfur_gltf_buffer_view_information;

typedef struct sulfur_gltf_accessor_information {
    const char *name;
    sulfur_gltf_component_type component_type;
    sulfur_gltf_element_type element_type;
    size_t view, offset, count, components, stride, sparse_count;
    bool normalized;
} sulfur_gltf_accessor_information;

void sulfur_gltf_configuration_default(sulfur_gltf_configuration *config);
sulfur_status sulfur_gltf_document_load_file(const char *path, const sulfur_gltf_configuration *config,
    sulfur_gltf_diagnostic *diagnostic, sulfur_gltf_document **document);
sulfur_status sulfur_gltf_document_load_memory(const void *data, size_t size, const char *source,
    const sulfur_gltf_configuration *config, sulfur_gltf_diagnostic *diagnostic, sulfur_gltf_document **document);

sulfur_status sulfur_gltf_document_validate(const sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
const sulfur_gltf_diagnostic *sulfur_gltf_get_diagnostic(const sulfur_gltf_document *document);

const sulfur_gltf_information *sulfur_gltf_get_information(const sulfur_gltf_document *document);
const char *sulfur_gltf_get_json(const sulfur_gltf_document *document, size_t *size);
const char *sulfur_gltf_get_extension(const sulfur_gltf_document *document, bool required, size_t index);
sulfur_status sulfur_gltf_get_object(const sulfur_gltf_document *document, sulfur_gltf_object_kind kind,
    size_t index, sulfur_gltf_object_information *info);
sulfur_status sulfur_gltf_get_node_links(const sulfur_gltf_document *document, size_t node,
    sulfur_gltf_node_links *links);
sulfur_status sulfur_gltf_get_animation_channel(const sulfur_gltf_document *document, size_t animation,
    size_t channel, sulfur_gltf_animation_channel *target);
sulfur_status sulfur_gltf_get_primitive(const sulfur_gltf_document *document, size_t mesh, size_t primitive,
    sulfur_gltf_primitive_information *info);
sulfur_status sulfur_gltf_get_attribute(const sulfur_gltf_document *document, size_t mesh, size_t primitive,
    size_t attribute, const char **semantic, size_t *accessor);
sulfur_status sulfur_gltf_get_morph_attribute(const sulfur_gltf_document *document, size_t mesh, size_t primitive,
    size_t target, size_t attribute, const char **semantic, size_t *accessor);
sulfur_status sulfur_gltf_get_image(const sulfur_gltf_document *document, size_t index, sulfur_gltf_image_information *info);
sulfur_status sulfur_gltf_get_buffer(const sulfur_gltf_document *document, size_t index, sulfur_gltf_buffer_information *info);
sulfur_status sulfur_gltf_get_buffer_view(const sulfur_gltf_document *document, size_t index,
    sulfur_gltf_buffer_view_information *info);
sulfur_status sulfur_gltf_get_accessor(const sulfur_gltf_document *document, size_t index,
    sulfur_gltf_accessor_information *info);

sulfur_status sulfur_gltf_accessor_read_f32(const sulfur_gltf_document *document, size_t accessor,
    size_t first, size_t count, float *output, size_t capacity);
sulfur_status sulfur_gltf_accessor_read_u32(const sulfur_gltf_document *document, size_t accessor,
    size_t first, size_t count, uint32_t *output, size_t capacity);
sulfur_status sulfur_gltf_accessor_read_raw(const sulfur_gltf_document *document, size_t accessor,
    size_t first, size_t count, double *output, size_t capacity);
sulfur_status sulfur_gltf_build_mesh(const sulfur_gltf_document *document, size_t index,
    const sulfur_mesh_limits *limits, sulfur_gltf_diagnostic *diagnostic, sulfur_mesh **mesh);
sulfur_status sulfur_gltf_build_scene(const sulfur_gltf_document *document, size_t selection,
    sulfur_gltf_diagnostic *diagnostic, sulfur_scene **scene);
sulfur_status sulfur_gltf_build_scene_with_sources(const sulfur_gltf_document *document, size_t selection,
    sulfur_gltf_diagnostic *diagnostic, sulfur_scene **scene, const sulfur_gltf_scene_sources **sources);
void sulfur_gltf_document_destroy(sulfur_gltf_document *document);

#ifdef __cplusplus
}
#endif

#endif
