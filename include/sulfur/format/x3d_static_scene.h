#ifndef SULFUR_FORMAT_X3D_STATIC_SCENE_H
#define SULFUR_FORMAT_X3D_STATIC_SCENE_H

#include <sulfur/format/x3d.h>
#include <sulfur/format/mesh.h>
#include <sulfur/scene.h>
#include <sulfur/text.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_x3d sulfur_x3d;

typedef struct sulfur_x3d_limits {
    size_t max_bytes;
    uint32_t max_elements;
    uint32_t max_depth;
    uint32_t max_occurrences;
} sulfur_x3d_limits;

typedef struct sulfur_x3d_diagnostic {
    size_t line, column;
    char reason[192];
} sulfur_x3d_diagnostic;

typedef struct sulfur_x3d_scene_info {
    const char *title;
    sulfur_vec3f background;
    uint32_t viewpoint_count, authored_viewpoint_count;
    size_t unsupported_count;
    sulfur_x3d_document_diagnostic first_unsupported;
    size_t mapping_fallback_count;
    sulfur_x3d_document_diagnostic first_mapping_fallback;
    uint32_t initial_viewpoint, document_count;
    size_t inline_failure_count;
    sulfur_x3d_document_diagnostic first_inline_failure;
} sulfur_x3d_scene_info;

typedef struct sulfur_x3d_binding {
    uint32_t source_node, definition, mesh, appearance, material;
    uint32_t coord, normal, color, texcoord;
    bool has_bounds;
    sulfur_vec3f bounds_center, bounds_size;
    uint32_t back_material;
    sulfur_scene_material_coverage coverage;
    uint32_t texture, image, texture_transform;
    uint32_t font_style;
    uint32_t light;
} sulfur_x3d_binding;

typedef struct sulfur_x3d_material_texture {
    const char *field;
    const char *mapping;
    uint32_t texture_node;
} sulfur_x3d_material_texture;

sulfur_status sulfur_x3d_get_binding(const sulfur_x3d *model, uint32_t source_node, sulfur_x3d_binding *binding);
/* Reports Scene resource indices and the definition from the first authored instance. */
sulfur_status sulfur_x3d_get_document_binding(const sulfur_x3d *model, uint32_t document_index,
    uint32_t source_node, sulfur_x3d_binding *binding);
const sulfur_mesh *sulfur_x3d_get_explicit_mesh(const sulfur_x3d *model, uint32_t source_node);
const sulfur_spatial_text *sulfur_x3d_get_text(const sulfur_x3d *model, uint32_t source_node);
const char *sulfur_x3d_get_font_language(const sulfur_x3d *model, uint32_t source_node);
/* Borrowed until the model is destroyed. A mapping without a texture has texture_node == UINT32_MAX. */
const sulfur_x3d_material_texture *sulfur_x3d_get_material_texture(
    const sulfur_x3d *model, uint32_t material_node, const char *field);
sulfur_status sulfur_x3d_document_convert(const sulfur_x3d_document *document,
    sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d **model);
const sulfur_x3d_scene_info *sulfur_x3d_get_scene_info(const sulfur_x3d *model);
/* Scene node IDs combine the source document index (high 32 bits) and node ID.
 * The returned source location is borrowed until the model is destroyed. */
const char *sulfur_x3d_get_document_source(const sulfur_x3d *model, uint32_t document_index);
sulfur_status sulfur_x3d_get_viewpoint(const sulfur_x3d *model, uint32_t index, uint32_t *occurrence);
sulfur_status sulfur_x3d_select_viewpoint(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index);

sulfur_status sulfur_x3d_load_memory(const void *data, size_t size, const sulfur_x3d_limits *limits,
    sulfur_x3d_diagnostic *diagnostic, sulfur_x3d **document);
sulfur_status sulfur_x3d_load_file(const char *path, const sulfur_x3d_limits *limits,
    sulfur_x3d_diagnostic *diagnostic, sulfur_x3d **document);
/* The asset and its mesh data are borrowed until sulfur_x3d_destroy. Destroy
 * any instances and renderers using the asset before destroying the document. */
const sulfur_scene_asset *sulfur_x3d_get_scene(const sulfur_x3d *document);
void sulfur_x3d_destroy(sulfur_x3d *document);

#ifdef __cplusplus
}
#endif

#endif
