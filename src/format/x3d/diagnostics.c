#define _GNU_SOURCE
#include "x3d_internal.h"

void x3d_internal_conversion_diagnostic(sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d_diagnostic_kind kind,
    const sulfur_x3d_node *node, const char *field, const char *reason)
{
    if (diagnostic == NULL) {
        return;
    }
    *diagnostic = (sulfur_x3d_document_diagnostic){.kind = kind, .occurrences = kind != SULFUR_X3D_DIAGNOSTIC_NONE};
    if (node != NULL) {
        diagnostic->line = node->line;
        diagnostic->column = node->column;
        snprintf(diagnostic->node, sizeof(diagnostic->node), "%s", node->type);
        if (node->def != NULL) snprintf(diagnostic->def, sizeof(diagnostic->def), "%s", node->def);
    }
    if (field != NULL) {
        snprintf(diagnostic->field, sizeof(diagnostic->field), "%s", field);
    }
    snprintf(diagnostic->reason, sizeof(diagnostic->reason), "%s", reason);
}

void x3d_internal_diagnostic_source_at(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_x3d_document *document,
    const sulfur_x3d_node *node)
{
    const char *source = node != NULL ? x3d_document_node_source(document, node->id) : sulfur_x3d_get_information(document)->source;
    if (diagnostic != NULL && source != NULL) {
        if (diagnostic->source[0] == '\0') snprintf(diagnostic->source, sizeof(diagnostic->source), "%s", source);
        if (diagnostic->effective_url[0] == '\0' && (strncmp(source, "https://", 8) == 0 || strncmp(source, "http://", 7) == 0))
            snprintf(diagnostic->effective_url, sizeof(diagnostic->effective_url), "%s", source);
    }
}

void x3d_internal_diagnostic_source(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_x3d_document *document)
{
    if (diagnostic != NULL && diagnostic->source[0] == '\0') x3d_internal_diagnostic_source_at(diagnostic, document, NULL);
}

static bool accumulate_diagnostic(sulfur_x3d_document_diagnostic *list, size_t count,
    const sulfur_x3d_document_diagnostic *diagnostic)
{
    for (size_t i = 0; i < count; ++i) {
        sulfur_x3d_document_diagnostic *entry = &list[i];
        if (entry->kind == diagnostic->kind && entry->recovered == diagnostic->recovered &&
            entry->line == diagnostic->line && entry->column == diagnostic->column &&
            strcmp(entry->source, diagnostic->source) == 0 && strcmp(entry->effective_url, diagnostic->effective_url) == 0 &&
            strcmp(entry->node, diagnostic->node) == 0 && strcmp(entry->def, diagnostic->def) == 0 &&
            strcmp(entry->field, diagnostic->field) == 0 && strcmp(entry->reason, diagnostic->reason) == 0 &&
            strcmp(entry->callback,diagnostic->callback) == 0 && strcmp(entry->stack,diagnostic->stack) == 0) {
            entry->occurrences = diagnostic->occurrences > SIZE_MAX-entry->occurrences ?
                SIZE_MAX : entry->occurrences+diagnostic->occurrences;
            if (diagnostic->has_timestamp) entry->timestamp = diagnostic->timestamp;
            return true;
        }
    }
    return false;
}

void x3d_internal_retain_diagnostic(sulfur_x3d *model, const sulfur_x3d_document_diagnostic *diagnostic)
{
    enum { MAX_DIAGNOSTICS = 512 };
    sulfur_x3d_scene_information *info = &model->info;
    sulfur_x3d_document_diagnostic *list = (sulfur_x3d_document_diagnostic *)info->diagnostics;
    if (accumulate_diagnostic(list,info->diagnostic_count,diagnostic)) return;
    if (info->diagnostic_count < MAX_DIAGNOSTICS && info->diagnostic_count == model->diagnostic_capacity) {
        const size_t capacity = model->diagnostic_capacity == 0 ? 8 : model->diagnostic_capacity * 2;
        sulfur_x3d_document_diagnostic *entries = realloc(list, capacity * sizeof(*entries));
        if (entries != NULL) {
            info->diagnostics = list = entries;
            model->diagnostic_capacity = capacity;
        } else model->diagnostic_allocation_failed = true;
    }
    if (info->diagnostic_count < model->diagnostic_capacity) list[info->diagnostic_count++] = *diagnostic;
    else info->dropped_diagnostic_count += diagnostic->occurrences;
}

void x3d_internal_record_diagnostic(sulfur_x3d *model, const sulfur_x3d_document_diagnostic *diagnostic)
{
    if (!diagnostic->recovered) {
        switch (diagnostic->kind) {
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED:
        case SULFUR_X3D_DIAGNOSTIC_VERSION:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NODE:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_FIELD:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_VALUE:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RENDERING:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RUNTIME:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NAVIGATION:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_COLLISION:
        case SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE:
        case SULFUR_X3D_DIAGNOSTIC_SCRIPT_BINDING:
            if (model->info.unsupported_count == 0) {
                model->info.first_unsupported = *diagnostic;
            }
            model->info.unsupported_count += diagnostic->occurrences;
            break;
        default:
            break;
        }
    }
    x3d_internal_retain_diagnostic(model, diagnostic);
}

void x3d_internal_conversion_warning(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason, sulfur_x3d_diagnostic_kind kind, bool recovered)
{
    const char *prototype = node != NULL ? x3d_document_proto_failure(conversion->document,node->id) : NULL;
    if (prototype != NULL) {
        kind = SULFUR_X3D_DIAGNOSTIC_PROTOTYPE;
        field = "name";
        reason = prototype;
    }
    sulfur_x3d_document_diagnostic diagnostic;
    x3d_internal_conversion_diagnostic(&diagnostic, kind, node, field, reason);
    x3d_internal_diagnostic_source_at(&diagnostic, conversion->document, node);
    sulfur_x3d_scene_information *info = &conversion->model->info;
    diagnostic.recovered = recovered;
    size_t count = 0, omitted = 0;
    const sulfur_x3d_document_diagnostic *attempts = prototype != NULL ?
        x3d_document_proto_diagnostics(conversion->document,node->id,&count,&omitted) : NULL;
    x3d_internal_record_diagnostic(conversion->model, &diagnostic);
    for (size_t i = 0; i < count; ++i) {
        sulfur_x3d_document_diagnostic entry = attempts[i];
        if (entry.line == 0) {
            entry.line = diagnostic.line;
            entry.column = diagnostic.column;
        }
        if (entry.node[0] == '\0') snprintf(entry.node,sizeof(entry.node),"%s",diagnostic.node);
        if (entry.def[0] == '\0') snprintf(entry.def,sizeof(entry.def),"%s",diagnostic.def);
        x3d_internal_diagnostic_source_at(&entry,conversion->document,node);
        x3d_internal_record_diagnostic(conversion->model,&entry);
    }
    info->dropped_diagnostic_count += omitted;
}

bool x3d_internal_deferred_node(const sulfur_x3d_node *node)
{
    return node != NULL && x3d_internal_token_in("Script ComposedShader PackagedShader ProgramShader ShaderPart ShaderProgram", node->type);
}

bool x3d_internal_metadata_node(const sulfur_x3d_node *node)
{
    return x3d_internal_token_in("MetadataBoolean MetadataDouble MetadataFloat MetadataInteger MetadataSet MetadataString", node->type) &&
        (node->container_field == NULL || strcmp(node->container_field, "metadata") == 0);
}

void x3d_internal_unsupported(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason)
{
    if (node != NULL && field == NULL && x3d_internal_metadata_node(node)) return;
    if (node != NULL && field == NULL && strcmp(node->type,"Script") == 0) {
        if (conversion->composition->config->enable_scripts) return;
        const sulfur_x3d_field *url = sulfur_x3d_find_field(conversion->document,node->id,"url");
        if ((url != NULL && url->count != 0) || (node->text != NULL && *node->text != '\0')) {
            x3d_internal_conversion_warning(conversion,node,NULL,"Document Script execution is disabled",
                SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION, false);
            return;
        }
    }
    const bool executable = x3d_internal_deferred_node(node);
    x3d_internal_conversion_warning(conversion, node, field, executable ? "Document-supplied execution is deferred" : reason,
        executable ? (strcmp(node->type, "Script") == 0 ? SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION :
            SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RENDERING) :
        field == NULL ? SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NODE : SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_FIELD, false);
}

sulfur_status x3d_internal_invalid_field(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason)
{
    x3d_internal_conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node, field, reason);
    x3d_internal_diagnostic_source_at(conversion->diagnostic, conversion->document, node);
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

void x3d_internal_inspect_fields(struct conversion *conversion, const sulfur_x3d_node *node, const char *supported)
{
    for (size_t i = 0; i < node->field_count; ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_get_field(conversion->document, node->first_field + i);
        if (!x3d_internal_token_in("DEF USE class id style containerField", field->name) && !x3d_internal_token_in(supported, field->name)) {
            x3d_internal_unsupported(conversion, node, field->name, "Unsupported field in static scene conversion");
        }
    }
}

void x3d_internal_inspect_children(struct conversion *conversion, const sulfur_x3d_node *node)
{
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document, node->first_child);
         child != NULL; child = sulfur_x3d_get_node(conversion->document, child->next_sibling)) {
        if (!x3d_internal_metadata_node(child)) x3d_internal_unsupported(conversion, child, NULL, "Unsupported child in static scene conversion");
    }
}

void x3d_internal_inline_diagnostic(struct composition *composition, const struct inline_instance *instance,
    const sulfur_x3d_node *node, const char *reason, sulfur_x3d_diagnostic_kind kind, bool record)
{
    sulfur_x3d_scene_information *info = &composition->root->info;
    sulfur_x3d_document_diagnostic diagnostic;
    x3d_internal_conversion_diagnostic(&diagnostic, kind, node, "url", reason);
    x3d_internal_diagnostic_source_at(&diagnostic, instance->document, node);
    if (info->inline_failure_count++ == 0) info->first_inline_failure = diagnostic;
    if (record) x3d_internal_record_diagnostic(composition->root, &diagnostic);
}

void x3d_internal_resource_diagnostic_url(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_asset_location *location,
    const char *reference)
{
    const char *url = location->failure_url[0] != '\0' ? location->failure_url :
        location->effective != NULL ? location->effective : location->resolved != NULL ? location->resolved : reference;
    snprintf(diagnostic->effective_url,sizeof(diagnostic->effective_url),"%s",url);
}

void x3d_internal_record_runtime_diagnostic(sulfur_x3d_runtime *root,const sulfur_x3d_document_diagnostic *diagnostic)
{
    enum { MAX_RUNTIME_DIAGNOSTICS = 64 };
    ++root->diagnostic_revision;
    if (root->runtime_diagnostics == NULL)
        root->runtime_diagnostics = calloc(MAX_RUNTIME_DIAGNOSTICS,sizeof(*root->runtime_diagnostics));
    if (accumulate_diagnostic(root->runtime_diagnostics,root->runtime_diagnostic_count,diagnostic)) return;
    if (root->runtime_diagnostics != NULL && root->runtime_diagnostic_count < MAX_RUNTIME_DIAGNOSTICS)
        root->runtime_diagnostics[root->runtime_diagnostic_count++] = *diagnostic;
    else root->runtime_diagnostic_omitted += diagnostic->occurrences > SIZE_MAX - root->runtime_diagnostic_omitted ?
        SIZE_MAX - root->runtime_diagnostic_omitted : diagnostic->occurrences;
}

sulfur_x3d_document_diagnostic x3d_internal_runtime_diagnostic_value(const sulfur_x3d_runtime *runtime,uint32_t index,
    sulfur_x3d_diagnostic_kind kind,const char *field,const char *effective,const char *reason)
{
    const struct x3d_route_node *route = &runtime->model->route_nodes[index];
    const sulfur_x3d_node *node = sulfur_x3d_get_node(route->document,route->document_node);
    sulfur_x3d_document_diagnostic diagnostic;
    x3d_internal_conversion_diagnostic(&diagnostic,kind,node,field,reason);
    x3d_internal_diagnostic_source_at(&diagnostic,route->document,node);
    if (effective != NULL) snprintf(diagnostic.effective_url,sizeof(diagnostic.effective_url),"%s",effective);
    return diagnostic;
}

void x3d_internal_runtime_diagnostic(sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_diagnostic_kind kind,
    const char *field,const char *effective,const char *reason)
{
    const sulfur_x3d_document_diagnostic diagnostic = x3d_internal_runtime_diagnostic_value(runtime,index,kind,field,effective,reason);
    x3d_internal_record_runtime_diagnostic(runtime->root,&diagnostic);
}

const sulfur_x3d_document_diagnostic *sulfur_x3d_runtime_diagnostics(const sulfur_x3d_runtime *runtime,
    size_t *count,size_t *omitted,uint64_t *revision)
{
    const sulfur_x3d_runtime *root = runtime != NULL ? runtime->root : NULL;
    if (count != NULL) *count = root != NULL ? root->runtime_diagnostic_count : 0;
    if (omitted != NULL) *omitted = root != NULL ? root->runtime_diagnostic_omitted : 0;
    if (revision != NULL) *revision = root != NULL ? root->diagnostic_revision : 0;
    return root != NULL ? root->runtime_diagnostics : NULL;
}
