#ifndef SULFUR_FORMAT_X3D_H
#define SULFUR_FORMAT_X3D_H

#include <stdbool.h>
#include <stdint.h>
#include <sulfur/format/asset.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SULFUR_X3D_NO_NODE UINT32_MAX

typedef struct sulfur_x3d_document sulfur_x3d_document;

typedef enum sulfur_x3d_field_type {
    SULFUR_X3D_RAW,
    SULFUR_X3D_SFBOOL,
    SULFUR_X3D_SFINT32,
    SULFUR_X3D_SFFLOAT,
    SULFUR_X3D_SFDOUBLE,
    SULFUR_X3D_SFSTRING,
    SULFUR_X3D_SFVEC2F,
    SULFUR_X3D_SFVEC3F,
    SULFUR_X3D_SFVEC3D,
    SULFUR_X3D_SFVEC4F,
    SULFUR_X3D_SFROTATION,
    SULFUR_X3D_SFCOLOR,
    SULFUR_X3D_SFCOLORRGBA,
    SULFUR_X3D_SFIMAGE,
    SULFUR_X3D_MFINT32,
    SULFUR_X3D_MFFLOAT,
    SULFUR_X3D_MFDOUBLE,
    SULFUR_X3D_MFSTRING,
    SULFUR_X3D_MFVEC2F,
    SULFUR_X3D_MFVEC3F,
    SULFUR_X3D_MFVEC3D,
    SULFUR_X3D_MFCOLOR,
    SULFUR_X3D_MFCOLORRGBA,
    SULFUR_X3D_MFROTATION,
    SULFUR_X3D_MFVEC2D,
    SULFUR_X3D_SFTIME,
    SULFUR_X3D_MFTIME,
    SULFUR_X3D_SFNODE,
    SULFUR_X3D_MFNODE,
    SULFUR_X3D_MFBOOL,
    SULFUR_X3D_SFVEC2D,
    SULFUR_X3D_SFVEC4D,
    SULFUR_X3D_MFVEC4F,
    SULFUR_X3D_MFVEC4D,
    SULFUR_X3D_SFMATRIX3F,
    SULFUR_X3D_SFMATRIX3D,
    SULFUR_X3D_SFMATRIX4F,
    SULFUR_X3D_SFMATRIX4D,
    SULFUR_X3D_MFMATRIX3F,
    SULFUR_X3D_MFMATRIX3D,
    SULFUR_X3D_MFMATRIX4F,
    SULFUR_X3D_MFMATRIX4D,
    SULFUR_X3D_MFIMAGE,
} sulfur_x3d_field_type;

typedef enum sulfur_x3d_field_access {
    SULFUR_X3D_INITIALIZE_ONLY,
    SULFUR_X3D_INPUT_ONLY,
    SULFUR_X3D_OUTPUT_ONLY,
    SULFUR_X3D_INPUT_OUTPUT,
} sulfur_x3d_field_access;

typedef struct sulfur_x3d_field_definition {
    const char *name;
    sulfur_x3d_field_type type;
    sulfur_x3d_field_access access;
    unsigned minimum_major;
} sulfur_x3d_field_definition;

const sulfur_x3d_field_definition *sulfur_x3d_find_field_definition(const char *node, const char *field,
    unsigned major);
const sulfur_x3d_field_definition *sulfur_x3d_get_field_definitions(const char *node, size_t *count);
const sulfur_x3d_field_definition *sulfur_x3d_resolve_event_field(const char *node, const char *field,
    unsigned major, bool output);

typedef struct sulfur_x3d_image_field {
    uint32_t width, height, components;
    const uint32_t *pixels;
} sulfur_x3d_image_field;

typedef struct sulfur_x3d_field {
    const char *name;
    const char *raw;
    sulfur_x3d_field_type type;
    sulfur_x3d_field_access access;
    size_t count;
    unsigned tuple_size;
    union {
        bool boolean;
        const bool *booleans;
        const int32_t *integers;
        const double *numbers;
        const char *const *strings;
        sulfur_x3d_image_field image;
        const sulfur_x3d_image_field *images;
    } value;
} sulfur_x3d_field;

typedef struct sulfur_x3d_node {
    const char *type, *container_field, *def, *use, *text;
    uint32_t id, parent, first_child, next_sibling, use_target, depth;
    size_t line, column, first_field, field_count;
    bool recognized;
} sulfur_x3d_node;

typedef enum sulfur_x3d_metadata_kind {
    SULFUR_X3D_META,
    SULFUR_X3D_COMPONENT,
    SULFUR_X3D_UNIT,
} sulfur_x3d_metadata_kind;

typedef struct sulfur_x3d_metadata {
    sulfur_x3d_metadata_kind kind;
    const char *name, *content, *category;
    int32_t level;
    double conversion_factor;
    size_t line, column, first_field, field_count;
} sulfur_x3d_metadata;

typedef struct sulfur_x3d_information {
    const char *version, *profile, *title, *source;
    const char *xml_version, *xml_encoding;
    int xml_standalone;
    uint32_t first_node, node_count, unsupported_nodes;
    size_t root_field_count, head_first_field, head_field_count, scene_first_field, scene_field_count;
    size_t metadata_count, unsupported_fields, resource_count, retained_bytes;
} sulfur_x3d_information;

typedef struct sulfur_x3d_document_limits {
    size_t max_bytes, max_parser_bytes, max_parser_allocations, max_retained_bytes;
    uint32_t max_depth, max_nodes;
    size_t max_attributes, max_attribute_bytes, max_field_values;
} sulfur_x3d_document_limits;

typedef struct sulfur_x3d_composition_limits {
    uint32_t max_inline_depth, max_documents, max_requests, max_nodes, max_definitions, max_occurrences;
    size_t max_transfer_bytes, max_image_bytes, max_geometry_bytes;
    uint32_t max_duration_ms;
} sulfur_x3d_composition_limits;

typedef struct sulfur_x3d_configuration {
    sulfur_x3d_document_limits limits;
    sulfur_asset_resolve_function resolve;
    void *resolve_user;
    sulfur_asset_resolve_relative_function resolve_relative;
    bool (*cancelled)(void *user);
    void *cancel_user;
    sulfur_x3d_composition_limits composition;
    bool skip_invalid_polygon_faces, skip_invalid_interpolators, recover_malformed_assets, suppress_headlight, enable_scripts;
    bool allow_nonplanar_polygons, frame_default_viewpoint;
} sulfur_x3d_configuration;

typedef enum sulfur_x3d_diagnostic_kind {
    SULFUR_X3D_DIAGNOSTIC_NONE,
    SULFUR_X3D_DIAGNOSTIC_IO,
    SULFUR_X3D_DIAGNOSTIC_XML,
    SULFUR_X3D_DIAGNOSTIC_STRUCTURE,
    SULFUR_X3D_DIAGNOSTIC_FIELD,
    SULFUR_X3D_DIAGNOSTIC_REFERENCE,
    SULFUR_X3D_DIAGNOSTIC_LIMIT,
    SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED,
    SULFUR_X3D_DIAGNOSTIC_VERSION,
    SULFUR_X3D_DIAGNOSTIC_CONVERSION,
    SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION,
    SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NODE,
    SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_FIELD,
    SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_VALUE,
    SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RENDERING,
    SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RUNTIME,
    SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NAVIGATION,
    SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_COLLISION,
    SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE,
    SULFUR_X3D_DIAGNOSTIC_SCRIPT_BINDING,
    SULFUR_X3D_DIAGNOSTIC_SCRIPT_COMPILATION,
    SULFUR_X3D_DIAGNOSTIC_SCRIPT_EXECUTION,
    SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION,
    SULFUR_X3D_DIAGNOSTIC_ROUTE,
    SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,
    SULFUR_X3D_DIAGNOSTIC_PROTOTYPE,
    SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING,
    SULFUR_X3D_DIAGNOSTIC_RENDERING,
    SULFUR_X3D_DIAGNOSTIC_DEPENDENCY,
} sulfur_x3d_diagnostic_kind;

typedef struct sulfur_x3d_document_diagnostic {
    sulfur_x3d_diagnostic_kind kind;
    size_t line, column;
    char node[80], field[80], reason[192];
    char source[512];
    char def[80], effective_url[512];
    size_t occurrences;
    char callback[80], stack[512];
    double timestamp;
    bool has_timestamp, recovered;
} sulfur_x3d_document_diagnostic;

void sulfur_x3d_configuration_default(sulfur_x3d_configuration *config);
sulfur_status sulfur_x3d_document_load_memory(const void *data, size_t size, const char *source,
    const sulfur_x3d_configuration *config, sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d_document **document);
sulfur_status sulfur_x3d_document_load_file(const char *path, const sulfur_x3d_configuration *config,
    sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d_document **document);
const sulfur_x3d_information *sulfur_x3d_get_information(const sulfur_x3d_document *document);
const sulfur_x3d_configuration *sulfur_x3d_get_configuration(const sulfur_x3d_document *document);
const sulfur_x3d_node *sulfur_x3d_get_node(const sulfur_x3d_document *document, uint32_t id);
const sulfur_x3d_node *sulfur_x3d_find_def(const sulfur_x3d_document *document, const char *name);
const sulfur_x3d_metadata *sulfur_x3d_get_metadata(const sulfur_x3d_document *document, size_t index);
const sulfur_x3d_field *sulfur_x3d_get_field(const sulfur_x3d_document *document, size_t index);
const sulfur_x3d_field *sulfur_x3d_find_field(const sulfur_x3d_document *document, uint32_t node, const char *name);
const sulfur_x3d_field_definition *sulfur_x3d_get_script_fields(const sulfur_x3d_document *document,
    uint32_t node, size_t *count);
sulfur_status sulfur_x3d_resolve_resource(const sulfur_x3d_document *document, uint32_t node, size_t url_index,
    size_t max_bytes, sulfur_asset_resource *resource);
sulfur_status sulfur_x3d_resolve_resource_at(const sulfur_x3d_document *document, uint32_t node, size_t url_index,
    size_t max_bytes, sulfur_asset_resource *resource, sulfur_asset_location *location);
sulfur_status sulfur_x3d_field_parse(sulfur_x3d_field_type type, const char *raw,
    size_t max_values, sulfur_x3d_field **field);
void sulfur_x3d_field_destroy(sulfur_x3d_field *field);
void sulfur_x3d_document_destroy(sulfur_x3d_document *document);

#ifdef __cplusplus
}
#endif

#endif
