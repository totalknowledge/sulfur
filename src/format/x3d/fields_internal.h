#ifndef SULFUR_X3D_FIELDS_INTERNAL_H
#define SULFUR_X3D_FIELDS_INTERNAL_H

#include "platform/platform_internal.h"
#include <locale.h>
#include <sulfur/format/x3d.h>

unsigned x3d_numeric_field_shape(sulfur_x3d_field_type type, bool *multiple, bool *integer, bool *color);
const char *x3d_field_type_name(sulfur_x3d_field_type type);

sulfur_status x3d_field_decode(sulfur_x3d_field *field, size_t max_values, locale_t locale,
    void *(*allocate)(void *, size_t), void *user);
bool x3d_node_types(const char *name, const char **container);
sulfur_x3d_field_type x3d_attribute_type(const char *node, const char *field);
bool x3d_number(const char *text, const char **end, locale_t locale, double *number);

typedef struct x3d_proto_connection {
    uint32_t interface_node, node;
    const char *interface_field, *node_field;
    bool input, output;
} x3d_proto_connection;

typedef sulfur_status (*x3d_proto_resolver)(const sulfur_x3d_document *document,uint32_t declaration,
    const char *reference,void *user,sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d_document **resolved);

sulfur_x3d_document *x3d_document_retain(const sulfur_x3d_document *document);
const sulfur_x3d_node *x3d_document_find_def(const sulfur_x3d_document *document,uint32_t id,const char *name);
sulfur_status x3d_document_expand_prototypes(const sulfur_x3d_document *source,
    uint32_t dependency_depth,x3d_proto_resolver resolve,void *user,
    sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d_document **expanded);
const sulfur_x3d_field_definition *x3d_document_proto_fields(const sulfur_x3d_document *document,uint32_t node,size_t *count);
const x3d_proto_connection *x3d_document_proto_connections(const sulfur_x3d_document *document,size_t *count);
bool x3d_document_behavior_node(const sulfur_x3d_document *document,uint32_t id);
uint32_t x3d_document_route_source(const sulfur_x3d_document *document,uint32_t id);
uint32_t x3d_document_name_scope(const sulfur_x3d_document *document,uint32_t id);
uint32_t x3d_document_proto_root(const sulfur_x3d_document *document,uint32_t id);
uint32_t x3d_document_original_node(const sulfur_x3d_document *document,uint32_t id);
const char *x3d_document_node_source(const sulfur_x3d_document *document,uint32_t id);
const char *x3d_document_url_source(const sulfur_x3d_document *document, uint32_t id, const char *field,
    sulfur_x3d_document_diagnostic *diagnostic);
uint32_t x3d_document_dependency_depth(const sulfur_x3d_document *document,uint32_t id);
const char *x3d_document_proto_failure(const sulfur_x3d_document *document,uint32_t id);
const sulfur_x3d_document_diagnostic *x3d_document_proto_diagnostics(const sulfur_x3d_document *document,uint32_t id,
    size_t *count,size_t *omitted);
sulfur_status x3d_document_resolve_reference(const sulfur_x3d_document *document,uint32_t id,const char *reference,
    size_t max_bytes,sulfur_asset_resource *resource,sulfur_asset_location *location);

#ifdef SULFUR_X3D_SCENE_DOCUMENT
#include <sulfur/format/x3d_static_scene.h>

typedef struct sulfur_x3d_scene_document_api {
    typeof(sulfur_x3d_configuration_default) *config_default;
    typeof(sulfur_x3d_destroy) *destroy;
    typeof(sulfur_x3d_document_convert) *document_convert;
    typeof(sulfur_x3d_document_destroy) *document_destroy;
    typeof(sulfur_x3d_document_load_file) *document_load_file;
    typeof(sulfur_x3d_document_load_memory) *document_load_memory;
    typeof(sulfur_x3d_get_configuration) *get_config;
    typeof(sulfur_x3d_get_scene) *get_scene;
    typeof(sulfur_x3d_get_scene_information) *get_scene_info;
    typeof(sulfur_x3d_inline_job_cancel) *inline_job_cancel;
    typeof(sulfur_x3d_inline_job_destroy) *inline_job_destroy;
    typeof(sulfur_x3d_inline_job_load) *inline_job_load;
    typeof(sulfur_x3d_route_count) *route_count;
    typeof(sulfur_x3d_runtime_cancel_input) *runtime_cancel_input;
    typeof(sulfur_x3d_runtime_complete_inline) *runtime_complete_inline;
    typeof(sulfur_x3d_runtime_create) *runtime_create;
    typeof(sulfur_x3d_runtime_destroy) *runtime_destroy;
    typeof(sulfur_x3d_runtime_diagnostics) *runtime_diagnostics;
    typeof(sulfur_x3d_runtime_enable_audio) *runtime_enable_audio;
    typeof(sulfur_x3d_runtime_enable_scripts_with_permission) *runtime_enable_scripts_with_permission;
    typeof(sulfur_x3d_runtime_inline_deadline) *runtime_inline_deadline;
    typeof(sulfur_x3d_runtime_key_input) *runtime_key_input;
    typeof(sulfur_x3d_runtime_pointer) *runtime_pointer;
    typeof(sulfur_x3d_runtime_shutdown_scripts) *runtime_shutdown_scripts;
    typeof(sulfur_x3d_runtime_step) *runtime_step;
    typeof(sulfur_x3d_runtime_take_inline) *runtime_take_inline;
    typeof(sulfur_x3d_select_viewpoint_at) *select_viewpoint_at;
    sulfur_status (*visit_physics)(const sulfur_x3d *model,
        const sulfur_scene_document_physics_visitor *visitor, sulfur_x3d_document_diagnostic *diagnostic);
    sulfur_status (*runtime_disable_audio)(sulfur_x3d_runtime *runtime);
    void (*runtime_services)(const sulfur_x3d_runtime *runtime, double sample_period,
        sulfur_scene_document_runtime_state *state);
    bool (*runtime_evaluated_at)(const sulfur_x3d_runtime *runtime, double time);
    sulfur_status (*runtime_capture_state)(const sulfur_x3d_runtime *runtime, sulfur_scene_state *state);
    sulfur_status (*runtime_restore_state)(sulfur_x3d_runtime *runtime, const sulfur_scene_state *state);
} sulfur_x3d_scene_document_api;

const sulfur_x3d_scene_document_api *sulfur_x3d_scene_document_adapter(void);
#endif

#endif
