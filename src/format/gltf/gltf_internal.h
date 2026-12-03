#ifndef SULFUR_GLTF_INTERNAL_H
#define SULFUR_GLTF_INTERNAL_H

#include <sulfur/format/gltf.h>

#include <cgltf.h>
#include "../asset_io_internal.h"

enum { GLTF_MAX_DEPTH = 256, GLTF_MAX_NODES = 1048576 };

typedef struct gltf_buffer {
    sulfur_asset_resource resource;
    const char *resolved, *effective;
    char *local_location;
    size_t previous_external;
} gltf_buffer;

struct sulfur_gltf_document {
    cgltf_data *parsed;
    union parser_allocation *parser_allocations;
    sulfur_asset_resource source_bytes;
    gltf_buffer *buffers;
    sulfur_gltf_info info;
    sulfur_gltf_diagnostic warning;
    asset_budget budget;
    const char *source;
    char source_label[512];
    bool allocation_limit, interrupted, parsing;
};

sulfur_status gltf_failure(sulfur_gltf_diagnostic *diagnostic, sulfur_gltf_diagnostic_kind kind,
    size_t index, const char *property, sulfur_asset_failure failure, sulfur_status status, const char *reason);
sulfur_status gltf_checkpoint(const sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_load_buffers(sulfur_gltf_document *document, const sulfur_gltf_config *config,
    bool file, const uint8_t *bin, size_t bin_size, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_validate_structure(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_validate_layout(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_status gltf_validate_values(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic);
sulfur_gltf_component_type gltf_component(cgltf_component_type type);
sulfur_status gltf_node_transform(const cgltf_node *source, sulfur_scene_node *node);
void gltf_inspect(sulfur_gltf_document *document, sulfur_gltf_format format);

bool gltf_json_valid(const void *data, size_t size, const asset_deadline *deadline);

#endif
