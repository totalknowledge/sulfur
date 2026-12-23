#define _GNU_SOURCE
#include "x3d_internal.h"

static sulfur_status load_xml_dependency(const sulfur_asset_resource *resource, const char *source,
    const sulfur_x3d_configuration *config, sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d_document **out)
{
    sulfur_scene_document_format format;
    if (sulfur_scene_document_identify(resource->data, resource->size, source, &format) != SULFUR_STATUS_SUCCESS ||
        format != SULFUR_SCENE_DOCUMENT_X3D) {
        x3d_internal_conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED, NULL, "url",
            "Unsupported dependency encoding (expected X3D XML)");
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return sulfur_x3d_document_load_memory(resource->data, resource->size, source, config, diagnostic, out);
}

sulfur_status x3d_internal_resolve_prototype_document(const sulfur_x3d_document *document,uint32_t declaration,
    const char *reference,void *user,sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d_document **out)
{
    struct composition *composition = user;
    const sulfur_x3d_configuration *config = composition->config;
    const sulfur_x3d_composition_limits *limits = &config->composition;
    const sulfur_x3d_node *node = sulfur_x3d_get_node(document,declaration);
    sulfur_status status = x3d_internal_composition_status(composition);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (composition->documents >= limits->max_documents || composition->transfer.used.requests >= limits->max_requests ||
        composition->nodes >= limits->max_nodes || composition->parsed_bytes >= config->limits.max_retained_bytes ||
        composition->transfer.used.bytes >= limits->max_transfer_bytes) {
        x3d_internal_conversion_diagnostic(diagnostic,SULFUR_X3D_DIAGNOSTIC_LIMIT,node,"url","External prototype exceeded a composition limit");
        if (diagnostic != NULL) snprintf(diagnostic->effective_url,sizeof(diagnostic->effective_url),"%s",reference);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_asset_resource resource = {0};
    sulfur_asset_location location = {0};
    size_t max_bytes;
    status = sulfur_asset_transfer_scope_begin(&composition->transfer,config->limits.max_bytes,&max_bytes);
    if (status == SULFUR_STATUS_SUCCESS)
        status = x3d_document_resolve_reference(document,declaration,reference,max_bytes,&resource,&location);
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)sulfur_asset_transfer_scope_charge(&composition->transfer,resource.size);
        status = x3d_internal_composition_status(composition);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const char *source = location.effective != NULL ? location.effective :
            location.resolved != NULL ? location.resolved : reference;
        char *canonical = strndup(source,strcspn(source,"#"));
        sulfur_x3d_configuration nested = *config;
        nested.limits.max_retained_bytes -= composition->parsed_bytes;
        const uint32_t nodes = limits->max_nodes-composition->nodes;
        if (nested.limits.max_nodes > nodes) nested.limits.max_nodes = nodes;
        status = canonical != NULL ? load_xml_dependency(&resource,canonical,&nested,diagnostic,out) :
            SULFUR_STATUS_ALLOCATION_FAILED;
        free(canonical);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_x3d_information *info = sulfur_x3d_get_information(*out);
            composition->parsed_bytes += info->retained_bytes;
            composition->nodes += info->node_count;
            ++composition->documents;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS && diagnostic != NULL) {
        if (diagnostic->kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            x3d_internal_conversion_diagnostic(diagnostic,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                SULFUR_X3D_DIAGNOSTIC_IO,node,"url",
                location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
        }
        x3d_internal_resource_diagnostic_url(diagnostic,&location,reference);
        x3d_internal_diagnostic_source_at(diagnostic,document,node);
    }
    if (resource.release != NULL) resource.release(resource.data,resource.user);
    return status;
}

sulfur_status x3d_internal_prepare_names(struct conversion *conversion,const struct inline_instance *scope)
{
    sulfur_x3d *root = conversion->composition->root;
    const sulfur_x3d_document *document = scope->document;
    const uint32_t nodes = sulfur_x3d_get_information(document)->node_count;
    for (uint32_t i = 0; i < nodes; ++i) {
        const sulfur_x3d_node *statement = sulfur_x3d_get_node(document,i);
        const bool imported = strcmp(statement->type,"IMPORT") == 0;
        if (!imported && strcmp(statement->type,"EXPORT") != 0) continue;
        if (root->name_count == X3D_ROUTE_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
        struct x3d_name_binding *grown = x3d_internal_grow_routes(root->names,root->name_count,&root->name_capacity,sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        root->names = grown;
        const char *field = imported ? "importedDEF" : "localDEF";
        const sulfur_x3d_field *local = sulfur_x3d_find_field(document,i,field);
        const sulfur_x3d_field *legacy = imported ? sulfur_x3d_find_field(document,i,"exportedDEF") : NULL;
        const sulfur_x3d_field *inline_field = imported ? sulfur_x3d_find_field(document,i,"inlineDEF") : NULL;
        const sulfur_x3d_field *alias = sulfur_x3d_find_field(document,i,"AS");
        const char *node_name = local != NULL ? local->raw : legacy != NULL ? legacy->raw : "";
        const char *name = alias != NULL ? alias->raw : node_name;
        const uint32_t name_scope = x3d_document_name_scope(document,i);
        const uint32_t previous = x3d_internal_find_name(root,scope->scope,name_scope,name,imported);
        struct x3d_name_binding *binding = &root->names[root->name_count++];
        *binding = (struct x3d_name_binding){.info = {.scope = scope->scope,.source_node = i,
            .status = SULFUR_X3D_NAME_INVALID,.target = {UINT32_MAX,UINT32_MAX}},.node = UINT32_MAX,.name_scope = name_scope};
        sulfur_x3d_name_information *info = &binding->info;
        info->node_name = strdup(node_name);
        info->name = strdup(name);
        if (imported) info->inline_name = strdup(inline_field != NULL ? inline_field->raw : "");
        if (info->node_name == NULL || info->name == NULL || (imported && info->inline_name == NULL)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        const sulfur_x3d_node *target = x3d_document_find_def(document,i,imported ? info->inline_name : node_name);
        const char *reason = NULL;
        if (!x3d_internal_scene_statement(document,statement) || (!imported && name_scope != 0)) reason = imported ?
            "IMPORT outside a supported ROUTE scope" : "EXPORT is prohibited inside prototypes and Script";
        else if (*node_name == '\0' || (local != NULL && legacy != NULL)) reason = "Declaration requires one node name";
        else if (previous != UINT32_MAX) reason = imported ? "Duplicate IMPORT name" : "Duplicate EXPORT name";
        else if (imported && x3d_document_find_def(document,i,name) != NULL) reason = "IMPORT name conflicts with a local DEF";
        else if (imported && (target == NULL || (name_scope == 0 && target->id >= i) || strcmp(target->type,"Inline") != 0 ||
            scope->model->bindings[target->id].published.definition == UINT32_MAX)) {
            field = "inlineDEF";
            reason = "IMPORT requires a preceding local Inline DEF";
        } else if (!imported && (target == NULL || !x3d_internal_scene_statement(document,target))) {
            reason = "EXPORT requires a local DEF and cannot re-export an imported node";
        }
        if (reason != NULL) {
            x3d_internal_conversion_diagnostic(&info->diagnostic,SULFUR_X3D_DIAGNOSTIC_REFERENCE,statement,field,reason);
            x3d_internal_diagnostic_source(&info->diagnostic,document);
            x3d_internal_conversion_warning(conversion,statement,field,reason,SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
            continue;
        }
        const enum x3d_route_node_kind kind = x3d_internal_route_node_kind(target);
        sulfur_status status = x3d_internal_prepare_route_field(conversion,scope,target,kind,NULL,&binding->node);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        info->status = imported ? SULFUR_X3D_NAME_PENDING : SULFUR_X3D_NAME_RESOLVED;
        if (!imported) info->target = (sulfur_x3d_node_ref){scope->scope,x3d_document_route_source(document,target->id)};
        x3d_internal_conversion_diagnostic(&info->diagnostic,SULFUR_X3D_DIAGNOSTIC_NONE,statement,NULL,"");
        x3d_internal_diagnostic_source(&info->diagnostic,document);
        size_t field_count;
        const sulfur_x3d_field_definition *fields = kind == ROUTE_PROTOTYPE ?
            x3d_document_proto_fields(document,target->id,&field_count) : sulfur_x3d_get_field_definitions(target->type,&field_count);
        const unsigned major = root->route_nodes[binding->node].major;
        for (size_t f = 0; !imported && f < field_count && status == SULFUR_STATUS_SUCCESS; ++f) {
            const sulfur_x3d_field_definition *definition = &fields[f];
            uint32_t index;
            if (definition->access != SULFUR_X3D_INITIALIZE_ONLY && major >= definition->minimum_major &&
                x3d_internal_route_field_supported(kind,definition)) {
                status = x3d_internal_prepare_route_field(conversion,scope,target,kind,definition,&index);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_receive_prototype_output(const sulfur_event_delivery *delivery,void *owner)
{
    const struct x3d_runtime_field *field = owner;
    const sulfur_x3d_runtime *runtime = field->runtime;
    const uint32_t node = runtime->model->route_fields[field->index].node;
    if (field->output == 0 || !x3d_internal_active_scope(runtime,runtime->model->route_nodes[node].scope)) return SULFUR_STATUS_SUCCESS;
    return sulfur_event_publish(runtime->events,field->output,delivery->timestamp,delivery->payload);
}

static const struct x3d_runtime_inline *inline_for_definition(const sulfur_x3d_runtime *runtime,uint32_t definition,
    uint32_t *scope)
{
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const uint32_t node = runtime->inline_nodes[i];
        if (runtime->model->route_nodes[node].definition == definition) {
            *scope = runtime->model->route_nodes[node].scope;
            return runtime->nodes[node].inline_state;
        }
    }
    return NULL;
}

bool x3d_internal_active_scope(const sulfur_x3d_runtime *runtime,uint32_t scope)
{
    while (scope != 0) {
        const uint32_t definition = runtime->model->scope_inlines[scope]+runtime->mapping.definition;
        const struct x3d_runtime_inline *state = inline_for_definition(runtime,definition,&scope);
        if (state == NULL || !state->loaded || state->mounted != NULL) return false;
    }
    return true;
}

static const struct x3d_name_binding *resolve_import(const sulfur_x3d_runtime *runtime,uint32_t index,
    const sulfur_x3d_runtime **target,sulfur_x3d_name_information *info)
{
    const struct x3d_name_binding *entry = &runtime->model->names[index];
    *info = entry->info;
    info->scope += runtime->scope_base;
    *target = runtime;
    if (info->status == SULFUR_X3D_NAME_INVALID) return NULL;
    if (info->inline_name == NULL) {
        if (!x3d_internal_active_scope(runtime,info->scope-runtime->scope_base)) {
            info->status = SULFUR_X3D_NAME_PENDING;
            info->target = (sulfur_x3d_node_ref){UINT32_MAX,UINT32_MAX};
            return NULL;
        }
        info->target.scope += runtime->scope_base;
        return entry;
    }
    uint32_t scope = UINT32_MAX;
    const struct x3d_route_node *inline_node = &runtime->model->route_nodes[entry->node];
    const struct x3d_runtime_node *state = &runtime->nodes[entry->node];
    const struct x3d_runtime_inline *inline_state = state->inline_state;
    if (inline_state == NULL || !x3d_internal_active_scope(runtime,inline_node->scope)) return NULL;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    if (sulfur_scene_get_definition(asset->native_scene,inline_node->definition) == NULL) {
        info->status = SULFUR_X3D_NAME_INVALID;
        info->diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_REFERENCE;
        snprintf(info->diagnostic.reason,sizeof(info->diagnostic.reason),"Inline definition was removed");
        return NULL;
    }
    if (inline_state->loaded) {
        if (inline_state->mounted != NULL) {
            *target = inline_state->mounted;
            scope = 0;
        } else {
            const uint32_t local = inline_node->definition-runtime->mapping.definition;
            for (uint32_t i = 1; i < runtime->model->route_scope_count; ++i) {
                if (runtime->model->scope_inlines[i] == local) {
                    scope = i;
                    break;
                }
            }
        }
        const sulfur_x3d *model = (*target)->model;
        const uint32_t export_index = x3d_internal_find_name(model,scope,0,info->node_name,false);
        if (export_index != UINT32_MAX && model->names[export_index].info.status == SULFUR_X3D_NAME_RESOLVED) {
            const struct x3d_name_binding *exported = &model->names[export_index];
            const uint32_t definition = model->route_nodes[exported->node].definition;
            if (definition == UINT32_MAX || sulfur_scene_get_definition(asset->native_scene,definition) != NULL) {
                info->status = SULFUR_X3D_NAME_RESOLVED;
                info->target = exported->info.target;
                info->target.scope += (*target)->scope_base;
                return exported;
            }
        }
        info->status = SULFUR_X3D_NAME_INVALID;
        info->diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_REFERENCE;
        snprintf(info->diagnostic.reason,sizeof(info->diagnostic.reason),"Inline has no available export named %.80s",info->node_name);
    } else if (inline_state->load && inline_state->status != SULFUR_STATUS_SUCCESS && inline_state->job == NULL) {
        info->status = SULFUR_X3D_NAME_INVALID;
        info->diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_REFERENCE;
        snprintf(info->diagnostic.reason,sizeof(info->diagnostic.reason),"Inline load failed");
    }
    return NULL;
}

static bool route_references(sulfur_x3d_runtime *runtime,sulfur_event_connection connection)
{
    for (uint32_t i = 0; i < runtime->model->route_count; ++i) {
        if (runtime->routes[i].connection == connection) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL && route_references(mounted,connection)) return true;
    }
    return false;
}

sulfur_status x3d_internal_refresh_import_routes(sulfur_x3d_runtime *runtime)
{
    for (uint32_t i = 0; i < runtime->model->route_count; ++i) {
        const struct x3d_route *route = &runtime->model->routes[i];
        if (route->info.status != SULFUR_X3D_ROUTE_PENDING) continue;
        struct x3d_runtime_route *live = &runtime->routes[i];
        const uint32_t imports[] = {route->from_import,route->to_import};
        const char *names[] = {route->info.from_field,route->info.to_field};
        uint32_t fields[] = {route->from,route->to};
        sulfur_event_endpoint ends[] = {0,0};
        sulfur_x3d_runtime *owners[] = {runtime,runtime};
        bool pending = !x3d_internal_active_scope(runtime,route->info.scope);
        const char *reason = NULL;
        for (unsigned end = 0; end < 2 && !pending && reason == NULL; ++end) {
            if (imports[end] == UINT32_MAX) continue;
            const sulfur_x3d_runtime *owner;
            sulfur_x3d_name_information imported;
            const struct x3d_name_binding *exported = resolve_import(runtime,imports[end],&owner,&imported);
            if (exported == NULL) {
                pending = imported.status == SULFUR_X3D_NAME_PENDING;
                if (!pending) reason = "ROUTE target is unavailable through IMPORT";
                continue;
            }
            owners[end] = (sulfur_x3d_runtime *)owner;
            fields[end] = x3d_internal_runtime_route_field(owner,&owner->model->route_nodes[exported->node],names[end],end == 0);
            if (fields[end] == UINT32_MAX) reason = "Imported ROUTE field is unavailable or has incompatible access";
        }
        sulfur_x3d_field_type type = SULFUR_X3D_RAW;
        if (!pending && reason == NULL) {
            type = owners[0]->model->route_fields[fields[0]].definition->type;
            if (type != owners[1]->model->route_fields[fields[1]].definition->type) reason = "ROUTE requires identical X3D field types";
        }
        if (!pending && reason == NULL) {
            for (unsigned end = 0; end < 2; ++end) {
                const sulfur_status status = x3d_internal_route_endpoint(owners[end],fields[end],end == 0,&ends[end]);
                if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
                    reason = "ROUTE endpoint has been removed";
                    ends[0] = ends[1] = 0;
                    break;
                }
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
        }
        if (live->from != ends[0] || live->to != ends[1]) {
            const sulfur_event_connection old = live->connection;
            live->connection = 0;
            if (old != 0 && !route_references(runtime->root,old)) (void)sulfur_event_disconnect(runtime->events,old);
            live->from = ends[0];
            live->to = ends[1];
        }
        if (ends[0] != 0 && live->connection == 0) {
            sulfur_event_connection connection;
            const sulfur_status status = sulfur_event_connect(runtime->events,ends[0],ends[1],&connection);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (route_references(runtime->root,connection)) live->info.status = SULFUR_X3D_ROUTE_DUPLICATE;
            else live->info.status = SULFUR_X3D_ROUTE_ACTIVE;
            live->connection = connection;
        } else if (ends[0] == 0) live->info.status = pending ? SULFUR_X3D_ROUTE_PENDING : SULFUR_X3D_ROUTE_INVALID;
        live->info.type = type;
        if (reason != NULL && (live->info.diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_NONE ||
            strcmp(live->info.diagnostic.reason,reason) != 0)) {
            sulfur_x3d_document_diagnostic diagnostic = route->info.diagnostic;
            diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_ROUTE;
            snprintf(diagnostic.reason,sizeof(diagnostic.reason),"%s",reason);
            x3d_internal_record_runtime_diagnostic(runtime->root,&diagnostic);
        }
        live->info.diagnostic.kind = reason == NULL ? SULFUR_X3D_DIAGNOSTIC_NONE : SULFUR_X3D_DIAGNOSTIC_ROUTE;
        snprintf(live->info.diagnostic.reason,sizeof(live->info.diagnostic.reason),"%s",reason != NULL ? reason : "");
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted == NULL) continue;
        const sulfur_status status = x3d_internal_refresh_import_routes(mounted);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_x3d_runtime_name_count(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return 0;
    uint32_t count = runtime->model->name_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        count += sulfur_x3d_runtime_name_count(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted);
    return count;
}

sulfur_status sulfur_x3d_runtime_get_name(const sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_name_information *info)
{
    if (runtime == NULL || info == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (index < runtime->model->name_count) {
        const sulfur_x3d_runtime *owner;
        (void)resolve_import(runtime,index,&owner,info);
        return SULFUR_STATUS_SUCCESS;
    }
    index -= runtime->model->name_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        const uint32_t count = sulfur_x3d_runtime_name_count(mounted);
        if (index < count) return sulfur_x3d_runtime_get_name(mounted,index,info);
        index -= count;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status x3d_internal_prepare_proto_routes(struct conversion *conversion, const struct inline_instance *scope,
    unsigned version)
{
    sulfur_x3d *root = conversion->model;
    size_t connections;
    const x3d_proto_connection *proto = x3d_document_proto_connections(scope->document,&connections);
    for (size_t i = 0; i < connections; ++i) {
        const x3d_proto_connection *edge = &proto[i];
        const sulfur_x3d_node *interface = sulfur_x3d_get_node(scope->document,edge->interface_node);
        const sulfur_x3d_node *body = sulfur_x3d_get_node(scope->document,edge->node);
        const enum x3d_route_node_kind kind = x3d_internal_route_node_kind(body);
        const sulfur_x3d_field_definition *outer = x3d_internal_resolve_route_field(scope->document,interface,edge->interface_field,
            version,!edge->input);
        const sulfur_x3d_field_definition *inner = x3d_internal_resolve_route_field(scope->document,body,edge->node_field,
            version,!edge->input);
        if (outer == NULL || inner == NULL || !x3d_internal_route_field_supported(kind,inner)) {
            x3d_internal_unsupported(conversion,body,edge->node_field,"Prototype initialization is supported but this connected field has no runtime behavior");
            continue;
        }
        if (root->proto_route_count >= X3D_ROUTE_LIMIT-root->route_count) return SULFUR_STATUS_INVALID_RANGE;
        struct x3d_proto_route *grown = x3d_internal_grow_routes(root->proto_routes,root->proto_route_count,
            &root->proto_route_capacity,sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        root->proto_routes = grown;
        struct x3d_proto_route *route = &grown[root->proto_route_count++];
        *route = (struct x3d_proto_route){.input = edge->input,.output = edge->output};
        sulfur_status status = x3d_internal_prepare_route_field(conversion,scope,interface,ROUTE_PROTOTYPE,outer,&route->interface);
        if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_prepare_route_field(conversion,scope,body,kind,inner,&route->body);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}
