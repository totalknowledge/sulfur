#define _GNU_SOURCE
#include "x3d_internal.h"

#include "src/scene/scene_internal.h"

void x3d_internal_release_inline_instance(struct inline_instance *instance)
{
    if (instance->children != NULL) {
        for (uint32_t i = 0; i < instance->model->binding_count; ++i) {
            if (instance->children[i] != NULL) {
                x3d_internal_release_inline_instance(instance->children[i]);
                free(instance->children[i]);
            }
        }
    }
    free(instance->children);
    free(instance->definitions);
    free(instance->mesh_copies);
}

void x3d_internal_discard_images(struct composition *composition, uint32_t count, size_t bytes)
{
    while (composition->image_count > count) {
        sulfur_mesh_image *image = &composition->images[--composition->image_count];
        free((void *)image->path);
        sulfur_image_destroy((sulfur_image *)image->image);
    }
    composition->image_bytes = bytes;
}

static sulfur_status resolve_composed_model_asset(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    struct composition *composition = user;
    const sulfur_x3d_configuration *config = composition->config;
    sulfur_status status = x3d_internal_composition_status(composition);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_asset_transfer_scope_begin(&composition->transfer,limit,&limit);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = asset_resolve(source,reference,limit,false,config->resolve_relative,config->resolve,
        config->resolve_user,resource,location,NULL);
    if (status == SULFUR_STATUS_SUCCESS) (void)sulfur_asset_transfer_scope_charge(&composition->transfer,resource->size);
    return status;
}

static bool composed_model_cancelled(void *user)
{
    return x3d_internal_composition_status(user) != SULFUR_STATUS_SUCCESS;
}

uint32_t x3d_internal_inline_definition_slots(const sulfur_scene_asset *asset)
{
    return asset->native_scene != NULL ? sulfur_scene_definition_slots(asset) : asset->node_count;
}

static sulfur_status prepare_model_inline(const sulfur_asset_resource *resource, const char *source,
    sulfur_scene_document_format format, const sulfur_x3d_configuration *config, size_t retained_limit,
    sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d **out)
{
    if (retained_limit == 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_x3d_configuration defaults;
    sulfur_x3d_configuration_default(&defaults);
    const size_t source_limit = config->limits.max_bytes != 0 ?
        config->limits.max_bytes : defaults.limits.max_bytes;
    const size_t transfer_limit = config->composition.max_transfer_bytes != 0 ?
        config->composition.max_transfer_bytes : defaults.composition.max_transfer_bytes;
    const size_t image_limit = config->composition.max_image_bytes != 0 ?
        config->composition.max_image_bytes : defaults.composition.max_image_bytes;
    const uint32_t request_limit = config->composition.max_requests != 0 ?
        config->composition.max_requests : defaults.composition.max_requests;
    sulfur_gltf_configuration gltf;
    sulfur_gltf_configuration_default(&gltf);
    gltf.limits.max_retained_bytes = retained_limit;
    gltf.limits.max_source_bytes = source_limit;
    gltf.limits.max_duration_ms = config->composition.max_duration_ms;
    gltf.limits.max_external_bytes = transfer_limit;
    gltf.limits.max_external_requests = request_limit;
    gltf.max_decoded_image_bytes = image_limit;
    sulfur_obj_configuration obj;
    sulfur_obj_configuration_default(&obj);
    sulfur_obj_profile obj_profile = {0};
    obj.profile = &obj_profile;
    obj.max_retained_bytes = retained_limit;
    obj.max_source_bytes = source_limit;
    obj.max_external_bytes = transfer_limit;
    obj.max_references = request_limit;
    obj.max_decoded_bytes = image_limit;
    sulfur_fbx_configuration fbx;
    sulfur_fbx_configuration_default(&fbx);
    sulfur_fbx_profile fbx_profile = {0};
    fbx.profile = &fbx_profile;
    fbx.max_retained_bytes = retained_limit;
    fbx.max_source_bytes = source_limit;
    fbx.max_nodes = config->composition.max_nodes != 0 ? config->composition.max_nodes : defaults.composition.max_nodes;
    fbx.max_external_bytes = transfer_limit;
    fbx.max_external_resources = request_limit;
    fbx.max_decoded_bytes = image_limit;
    const sulfur_model_configuration adapters = {.gltf = &gltf, .obj = &obj, .fbx = &fbx};
    const sulfur_scene_document_configuration options = {
        .format = format, .model = &adapters,
        .resolver = {.relative = config->resolve_relative, .path = config->resolve, .user = config->resolve_user},
        .cancelled = config->cancelled, .cancel_user = config->cancel_user,
    };
    sulfur_scene_document_diagnostic details = {0};
    sulfur_scene_document *asset = NULL;
    sulfur_status status = sulfur_scene_document_load_memory(resource->data, resource->size, source, &options,
        &details, &asset);
    if (status != SULFUR_STATUS_SUCCESS) {
        x3d_internal_conversion_diagnostic(diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            status == SULFUR_STATUS_UNSUPPORTED ? SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED : SULFUR_X3D_DIAGNOSTIC_CONVERSION,
            NULL, "url", details.reason[0] != '\0' ? details.reason : sulfur_status_string(status));
        return status;
    }
    sulfur_x3d *model = calloc(1, sizeof(*model));
    if (model != NULL) {
        atomic_init(&model->references, 1);
        model->external_model = asset;
        model->source = strdup(source);
    }
    if (model == NULL || model->source == NULL) {
        if (model != NULL) {
            sulfur_x3d_destroy(model);
        } else {
            sulfur_scene_document_destroy(asset);
        }
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    model->asset = sulfur_scene_document_get_scene(asset);
    model->route_scope_count = 1;
    model->composed_nodes = model->asset->node_count;
    const sulfur_gltf_scene_sources *sources = sulfur_model_get_gltf_sources(sulfur_scene_document_get_model(asset));
    model->geometry_bytes = sources != NULL ? sources->accounted_bytes :
        obj_profile.retained_bytes + fbx_profile.retained_bytes;
    model->retained_bytes[0] = model->geometry_bytes;
    *out = model;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_x3d_diagnostic_kind inline_encoding_diagnostic(const sulfur_asset_resource *resource)
{
    if ((resource->size >= 5 && memcmp(resource->data, "#X3D ", 5) == 0) ||
        (resource->size >= 6 && memcmp(resource->data, "#VRML ", 6) == 0) ||
        (resource->size >= 4 && memcmp(resource->data, "\xe0\0\0\1", 4) == 0))
        return SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED;
    return SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING;
}

static sulfur_status prepare_inline_candidate(struct conversion *conversion, const struct inline_instance *parent,
    const sulfur_asset_resource *resource, const sulfur_asset_location *location, const char *reference,
    uint32_t dependency_depth,sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out)
{
    struct composition *composition = conversion->composition;
    const sulfur_x3d_composition_limits *limits = &composition->config->composition;
    const char *identity = location->effective != NULL ? location->effective : location->resolved;
    if (identity == NULL && composition->config->resolve_relative == NULL) {
        identity = reference;
    }
    const char *source = identity != NULL ? identity : reference;
    *out = NULL;
    if (identity != NULL) {
        for (const struct inline_instance *ancestor = parent; ancestor != NULL; ancestor = ancestor->parent) {
            const char *active = ancestor->model->source;
            if (ancestor->model->canonical_source &&
                sulfur_asset_location_matches(location,identity,active)) {
                x3d_internal_conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_REFERENCE, NULL, NULL, "Recursive Inline inclusion");
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        for (sulfur_x3d *loaded = composition->root->next_document; loaded != NULL; loaded = loaded->next_document) {
            if (loaded->canonical_source && loaded->source != NULL && strcmp(identity,loaded->source) == 0) {
                *out = loaded;
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }
    if (composition->documents >= limits->max_documents || composition->nodes >= limits->max_nodes ||
        composition->definitions >= limits->max_definitions ||
        composition->parsed_bytes >= composition->config->limits.max_retained_bytes) {
        x3d_internal_conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL, NULL,
            "Composed document, node, definition or parser memory limit exceeded");
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_scene_document_format format;
    sulfur_status status = sulfur_scene_document_identify(resource->data, resource->size, source, &format);
    if (status != SULFUR_STATUS_SUCCESS) {
        const sulfur_x3d_diagnostic_kind kind = inline_encoding_diagnostic(resource);
        x3d_internal_conversion_diagnostic(diagnostic, kind, NULL, "url", kind == SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED ?
            "Unsupported Inline encoding" : "Unrecognized Inline scene data");
        return status;
    }
    sulfur_x3d_configuration config = *composition->config;
    if (format != SULFUR_SCENE_DOCUMENT_X3D) {
        config.resolve_relative = resolve_composed_model_asset;
        config.resolve_user = composition;
        config.cancelled = composed_model_cancelled;
        config.cancel_user = composition;
        sulfur_x3d *model = NULL;
        status = prepare_model_inline(resource, source, format, &config,
            limits->max_geometry_bytes - composition->geometry_bytes, diagnostic, &model);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (model->composed_nodes > limits->max_nodes - composition->nodes) {
            sulfur_x3d_destroy(model);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        ++composition->documents;
        composition->nodes += model->composed_nodes;
        composition->geometry_bytes += model->geometry_bytes;
        model->canonical_source = identity != NULL;
        model->document_index = composition->root->info.document_count++;
        composition->last->next_document = model;
        composition->last = model;
        *out = model;
        return SULFUR_STATUS_SUCCESS;
    }
    config.limits.max_retained_bytes -= composition->parsed_bytes;
    const uint32_t available_nodes = limits->max_nodes - composition->nodes;
    if (config.limits.max_nodes > available_nodes) {
        config.limits.max_nodes = available_nodes;
    }
    sulfur_x3d_document *parsed = NULL;
    status = sulfur_x3d_document_load_memory(resource->data, resource->size, source, &config, diagnostic, &parsed);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    ++composition->documents;
    const sulfur_x3d_information *parsed_info = sulfur_x3d_get_information(parsed);
    composition->nodes += parsed_info->node_count;
    composition->parsed_bytes += parsed_info->retained_bytes;
    const uint32_t image_count = composition->image_count;
    const size_t image_bytes = composition->image_bytes;
    sulfur_x3d *model = NULL;
    status = x3d_internal_prepare_document(parsed,composition,false,dependency_depth,diagnostic,&model);
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_scene_definition_slots(model->asset) > limits->max_definitions - composition->definitions) {
        x3d_internal_conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL, NULL, "Composed definition limit exceeded");
        status = SULFUR_STATUS_INVALID_RANGE;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const double ratio = model->asset->unit_meters / parent->model->asset->unit_meters;
        const double world_ratio = model->asset->unit_meters / composition->root->asset->unit_meters;
        if (!(ratio >= FLT_MIN && ratio <= FLT_MAX && world_ratio >= FLT_MIN && world_ratio <= FLT_MAX / 1000)) {
            x3d_internal_conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL, NULL,
                "Inline units exceed the Scene transform range");
            status = SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_x3d_destroy(model);
        x3d_internal_discard_images(composition, image_count, image_bytes);
        sulfur_x3d_document_destroy(parsed);
        return status;
    }
    model->imported_document = parsed;
    model->canonical_source = identity != NULL;
    model->document_index = composition->root->info.document_count++;
    composition->last->next_document = model;
    composition->last = model;
    composition->geometry_bytes += model->geometry_bytes;
    composition->interpolator_bytes += model->interpolator_bytes;
    composition->interpolator_count += model->interpolator_count;
    if (composition->root->info.unsupported_count == 0 && model->info.unsupported_count != 0) {
        composition->root->info.first_unsupported = model->info.first_unsupported;
    }
    composition->root->info.unsupported_count += model->info.unsupported_count;
    for (size_t i = 0; i < model->info.diagnostic_count; ++i) x3d_internal_retain_diagnostic(composition->root, &model->info.diagnostics[i]);
    composition->root->info.dropped_diagnostic_count += model->info.dropped_diagnostic_count;
    free((void *)model->info.diagnostics);
    model->info.diagnostics = NULL;
    model->info.diagnostic_count = model->diagnostic_capacity = 0;
    if (composition->root->info.mapping_fallback_count == 0 && model->info.mapping_fallback_count != 0) {
        composition->root->info.first_mapping_fallback = model->info.first_mapping_fallback;
    }
    composition->root->info.mapping_fallback_count += model->info.mapping_fallback_count;
    *out = model;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_discover_inline(struct composition *composition, struct inline_instance *instance)
{
    sulfur_x3d *model = instance->model;
    if (model->inline_count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    instance->children = calloc(model->binding_count, sizeof(*instance->children));
    if (instance->children == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_x3d_composition_limits *limits = &composition->config->composition;
    struct conversion conversion = {.document = instance->document, .model = model, .composition = composition};
    for (uint32_t i = 0; i < model->binding_count; ++i) {
        if (!model->bindings[i].inline_node) {
            continue;
        }
        sulfur_status status = x3d_internal_composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_x3d_node *node = sulfur_x3d_get_node(instance->document, i);
        const sulfur_x3d_field *urls = sulfur_x3d_find_field(instance->document, i, "url");
        if (urls == NULL || urls->count == 0 || !x3d_internal_document_boolean(&conversion, node, "load")) {
            continue;
        }
        const uint32_t dependency_depth = instance->depth+x3d_document_dependency_depth(instance->document,node->id);
        if (dependency_depth+composition->inherited_depth >= limits->max_inline_depth ||
            dependency_depth >= X3D_SCENE_DEPTH-1) {
            x3d_internal_inline_diagnostic(composition, instance, node, "Inline depth limit exceeded", SULFUR_X3D_DIAGNOSTIC_LIMIT, true);
            continue;
        }
        sulfur_x3d *imported = NULL;
        size_t selected = 0;
        char failures[192] = {0};
        size_t used = 0;
        sulfur_x3d_diagnostic_kind kind = SULFUR_X3D_DIAGNOSTIC_REFERENCE;
        enum { MAX_ATTEMPTS_RETAINED = 8 };
        sulfur_x3d_document_diagnostic *attempts = NULL;
        size_t attempt_count = 0, omitted = 0;
        for (size_t candidate = 0; candidate < urls->count; ++candidate) {
            const char *reference = urls->value.strings[candidate];
            sulfur_x3d_document_diagnostic diagnostic = {0};
            sulfur_asset_resource resource;
            sulfur_asset_location location;
            status = x3d_internal_composition_resource(&conversion, node, candidate, composition->config->limits.max_bytes,
                &resource, &location);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = prepare_inline_candidate(&conversion,instance,&resource,&location,reference,dependency_depth+1,&diagnostic,
                    &imported);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                if (diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
                    x3d_internal_conversion_diagnostic(&diagnostic,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                        SULFUR_X3D_DIAGNOSTIC_IO,node,"url",
                        location.failure_reason[0] != '\0' ? location.failure_reason :
                        status == SULFUR_STATUS_INVALID_RANGE ? "resource or composition limit exceeded" : sulfur_status_string(status));
                }
                x3d_internal_resource_diagnostic_url(&diagnostic,&location,reference);
                if (diagnostic.source[0] == '\0') {
                    const char *source = x3d_document_url_source(instance->document,node->id,"url",&diagnostic);
                    if (source != NULL) snprintf(diagnostic.source,sizeof(diagnostic.source),"%s",source);
                }
            }
            if (resource.release != NULL) {
                resource.release(resource.data, resource.user);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                const uint32_t definitions = x3d_internal_inline_definition_slots(imported->asset) + (imported->external_model != NULL);
                const double ratio = imported->asset->unit_meters / model->asset->unit_meters;
                const double world_ratio = imported->asset->unit_meters / composition->root->asset->unit_meters;
                if (definitions <= limits->max_definitions - composition->definitions &&
                    ratio >= FLT_MIN && ratio <= FLT_MAX && world_ratio >= FLT_MIN && world_ratio <= FLT_MAX / 1000) {
                    composition->definitions += definitions;
                    selected = candidate;
                    break;
                }
                imported = NULL;
                status = SULFUR_STATUS_INVALID_RANGE;
            }
            if (status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_RESOURCE_BUSY) {
                free(attempts);
                return status;
            }
            if (diagnostic.kind != SULFUR_X3D_DIAGNOSTIC_NONE) {
                if (attempts == NULL) {
                    attempts = malloc(MAX_ATTEMPTS_RETAINED*sizeof(*attempts));
                    if (attempts == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                if (attempt_count < MAX_ATTEMPTS_RETAINED) attempts[attempt_count++] = diagnostic;
                else ++omitted;
            }
            if (diagnostic.kind != SULFUR_X3D_DIAGNOSTIC_NONE) {
                kind = diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_IO ? SULFUR_X3D_DIAGNOSTIC_REFERENCE : diagnostic.kind;
            } else if (status == SULFUR_STATUS_INVALID_RANGE) {
                kind = SULFUR_X3D_DIAGNOSTIC_LIMIT;
            }
            if (used < sizeof(failures) - 1) {
                const int written = snprintf(failures + used, sizeof(failures) - used, "%s%.35s: %.78s",
                    used == 0 ? "" : "; ", reference,
                    diagnostic.reason[0] != '\0' ? diagnostic.reason :
                    status == SULFUR_STATUS_INVALID_RANGE ? "resource or composition limit exceeded" :
                        sulfur_status_string(status));
                if (written > 0) {
                    const size_t remaining = sizeof(failures) - used - 1;
                    used += (size_t)written < remaining ? (size_t)written : remaining;
                }
            }
            if (composition->transfer.used.requests >= limits->max_requests || composition->transfer.used.bytes >= limits->max_transfer_bytes) {
                break;
            }
        }
        if (imported == NULL) {
            x3d_internal_inline_diagnostic(composition, instance, node, failures, kind, attempt_count == 0);
            for (size_t i = 0; i < attempt_count; ++i) x3d_internal_record_diagnostic(composition->root,&attempts[i]);
            composition->root->info.dropped_diagnostic_count += omitted;
            free(attempts);
            continue;
        }
        for (size_t i = 0; i < attempt_count; ++i) {
            attempts[i].recovered = true;
            x3d_internal_record_diagnostic(composition->root,&attempts[i]);
        }
        composition->root->info.dropped_diagnostic_count += omitted;
        free(attempts);
        struct inline_instance *child = calloc(1, sizeof(*child));
        if (child == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *child = (struct inline_instance){.parent = instance, .model = imported,
            .document = imported->expanded_document != NULL ? imported->expanded_document : imported->imported_document,
            .depth = dependency_depth+1,.candidate = selected};
        instance->children[i] = child;
        status = x3d_internal_discover_inline(composition, child);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

void x3d_internal_cancel_inline_job(struct x3d_runtime_inline *inline_state)
{
    if (inline_state->job != NULL) {
        sulfur_x3d_inline_job_cancel(inline_state->job);
        sulfur_x3d_inline_job_destroy(inline_state->job);
        inline_state->job = NULL;
    }
}

void x3d_internal_release_inline_budget(struct x3d_inline_budget *budget)
{
    if (budget != NULL && atomic_fetch_sub_explicit(&budget->references,1,memory_order_acq_rel) == 1) {
        sulfur_asset_transfer_budget_destroy(budget->transfer);
        free(budget);
    }
}

static void retire_inline_runtime(struct x3d_runtime_inline *state,double time)
{
    if (state->mounted == NULL) return;
    x3d_internal_shutdown_scripts(state->mounted,time,true);
    if (sulfur_x3d_runtime_scripts_pending(state->mounted)) state->retiring = state->mounted;
    else sulfur_x3d_runtime_destroy(state->mounted);
    state->mounted = NULL;
}

sulfur_status x3d_internal_update_inline_input(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,
    const struct x3d_event_value *value,bool *accepted)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_inline *state = runtime->nodes[index].inline_state;
    if (state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (strcmp(field,"autoRefresh") == 0 || strcmp(field,"autoRefreshTimeLimit") == 0) {
        const double interval = value->scalar[0];
        if (interval < 0) return SULFUR_STATUS_INVALID_RANGE;
        if (strcmp(field,"autoRefresh") == 0) {
            state->interval = interval;
            state->deadline = interval > 0 && state->loaded ? time+interval : INFINITY;
        } else state->limit = interval;
        return SULFUR_STATUS_SUCCESS;
    }
    const bool url = strcmp(field,"url") == 0;
    const bool load = url ? state->load : value->scalar[0] != 0;
    if (!url && load == state->load && (state->loaded || state->pending || state->job != NULL || !load)) {
        *accepted = false;
        return SULFUR_STATUS_SUCCESS;
    }
    char *copy = NULL;
    if (url && value->bytes != 0) {
        if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
        copy = malloc(value->bytes);
        if (copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(copy,value->strings,value->bytes);
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if ((url || !load) && state->loaded) {
        status = sulfur_scene_instance_set_definition_children(runtime->instance,node->definition,NULL,0);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(copy);
        return status;
    }
    x3d_internal_cancel_inline_job(state);
    retire_inline_runtime(state,time);
    if (url) {
        free(state->urls);
        state->urls = copy;
        state->url_count = value->count;
        state->bytes = value->bytes;
    }
    state->load = load;
    state->loaded = false;
    state->pending = load && state->url_count != 0;
    state->deadline = INFINITY;
    state->started = time;
    state->preferred = 0;
    state->status = SULFUR_STATUS_SUCCESS;
    return x3d_internal_refresh_import_routes(runtime->root);
}

static bool inline_refresh_due(const struct x3d_runtime_inline *state,double time)
{
    return state->loaded && state->interval > 0 && state->deadline <= time &&
        (state->limit == 0 || state->deadline-state->started <= state->limit);
}

void x3d_internal_initialize_inline_refresh(sulfur_x3d_runtime *runtime,double time)
{
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        struct x3d_runtime_inline *state = runtime->nodes[runtime->inline_nodes[i]].inline_state;
        if (!isfinite(state->started)) {
            state->started = time;
            if (state->loaded && state->interval > 0) state->deadline = time+state->interval;
        }
        if (state->mounted != NULL) x3d_internal_initialize_inline_refresh(state->mounted,time);
    }
}

sulfur_x3d_runtime *x3d_internal_runtime_in_scope(sulfur_x3d_runtime *runtime,uint32_t scope)
{
    if (runtime == NULL) return NULL;
    if (scope-runtime->scope_base < runtime->model->route_scope_count) return runtime;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        sulfur_x3d_runtime *found = x3d_internal_runtime_in_scope(mounted,scope);
        if (found != NULL) return found;
    }
    return NULL;
}

uint32_t sulfur_x3d_runtime_inline_count(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return 0;
    uint32_t count = runtime->inline_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        count += sulfur_x3d_runtime_inline_count(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted);
    return count;
}

sulfur_status sulfur_x3d_runtime_get_inline(const sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_inline_information *out)
{
    if (out == NULL || runtime == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (index >= runtime->inline_count) {
        index -= runtime->inline_count;
        for (uint32_t i = 0; i < runtime->inline_count; ++i) {
            const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
            const uint32_t count = sulfur_x3d_runtime_inline_count(mounted);
            if (index < count) return sulfur_x3d_runtime_get_inline(mounted,index,out);
            index -= count;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t id = runtime->inline_nodes[index];
    const struct x3d_route_node *node = &runtime->model->route_nodes[id];
    const struct x3d_runtime_inline *state = runtime->nodes[id].inline_state;
    *out = (sulfur_x3d_inline_information){.node = {runtime->scope_base+node->scope,node->source},.load = state->load,.loaded = state->loaded,
        .loading = state->job != NULL,
        .pending = state->pending || state->job != NULL,.status = state->status};
    if (state->mounted != NULL && state->mounted->model->info.unsupported_count != 0)
        out->diagnostic = &state->mounted->model->info.first_unsupported;
    return SULFUR_STATUS_SUCCESS;
}

double sulfur_x3d_runtime_inline_deadline(const sulfur_x3d_runtime *runtime)
{
    double next = INFINITY;
    if (runtime == NULL) return next;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i)
        if (runtime->nodes[i].script_job_ready || runtime->nodes[i].texture_job_ready) return runtime->root->time;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const struct x3d_runtime_node *node = &runtime->nodes[runtime->inline_nodes[i]];
        const struct x3d_runtime_inline *state = node->inline_state;
        next = fmin(next,sulfur_x3d_runtime_inline_deadline(state->mounted));
        if (node->occurrence == UINT32_MAX || !state->load || state->job != NULL || state->retiring != NULL) continue;
        if (state->pending) return runtime->root->time;
        if (inline_refresh_due(state,INFINITY)) next = fmin(next,state->deadline);
    }
    return next;
}

void sulfur_x3d_inline_job_cancel(sulfur_x3d_inline_job *job)
{
    if (job != NULL) atomic_store_explicit(&job->cancelled,true,memory_order_release);
}

bool sulfur_x3d_inline_job_cancelled(const sulfur_x3d_inline_job *job)
{
    return job == NULL || atomic_load_explicit(&job->cancelled,memory_order_acquire);
}

bool sulfur_x3d_inline_job_is_script(const sulfur_x3d_inline_job *job)
{
    return job != NULL && job->script;
}

bool sulfur_x3d_inline_job_is_image(const sulfur_x3d_inline_job *job)
{
    return job != NULL && job->texture;
}

void sulfur_x3d_inline_job_destroy(sulfur_x3d_inline_job *job)
{
    if (job == NULL || atomic_fetch_sub_explicit(&job->references,1,memory_order_acq_rel) != 1) return;
    free(job->base);
    free(job->ancestors);
    free(job->urls);
    free(job->alternatives);
    x3d_internal_release_script_sources(job->scripts);
    if (job->script) atomic_fetch_sub_explicit(&job->budget->script_jobs,1,memory_order_relaxed);
    x3d_internal_release_replacement_image(job->replacement);
    if (job->image_work_bytes != 0)
        atomic_fetch_sub_explicit(&job->budget->image_bytes,job->image_work_bytes,memory_order_relaxed);
    x3d_internal_release_inline_budget(job->budget);
    sulfur_x3d_destroy(job->model);
    free(job);
}

sulfur_status sulfur_x3d_runtime_take_inline(sulfur_x3d_runtime *runtime,double time,sulfur_x3d_inline_job **out)
{
    if (runtime == NULL || out == NULL || !isfinite(time) || runtime->stepping) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        struct x3d_runtime_node *node = &runtime->nodes[i];
        if (!node->script_job_ready) continue;
        node->script_job_ready = false;
        atomic_fetch_add_explicit(&node->script_job->references,1,memory_order_relaxed);
        *out = node->script_job;
        return SULFUR_STATUS_SUCCESS;
    }
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        struct x3d_runtime_node *node = &runtime->nodes[i];
        if (!node->texture_job_ready) continue;
        node->texture_job_ready = false;
        atomic_fetch_add_explicit(&node->texture_job->references,1,memory_order_relaxed);
        *out = node->texture_job;
        return SULFUR_STATUS_SUCCESS;
    }
    x3d_internal_initialize_inline_refresh(runtime,time);
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const uint32_t index = runtime->inline_nodes[i];
        struct x3d_runtime_inline *state = runtime->nodes[index].inline_state;
        if (!state->load || state->job != NULL || state->retiring != NULL || state->url_count == 0 ||
            (!state->pending && !inline_refresh_due(state,time))) continue;
        const struct x3d_route_node *node = &runtime->model->route_nodes[index];
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
        if (sulfur_scene_next_occurrence(asset,node->definition,UINT32_MAX) == UINT32_MAX) continue;
        sulfur_x3d_runtime *root = runtime->root;
        struct x3d_inline_budget *budget = root->inline_budget;
        const uint32_t depth = runtime->inline_depth+node->inline_depth+1;
        if (depth > root->model->composition_limits.max_inline_depth ||
            sulfur_asset_transfer_remaining(budget->transfer).requests == 0 ||
            node->inline_ancestor_bytes > X3D_URL_BYTES-runtime->inline_ancestor_bytes) {
            state->status = SULFUR_STATUS_INVALID_RANGE;
            state->pending = false;
            state->deadline = INFINITY;
            continue;
        }
        sulfur_x3d_inline_job *job = calloc(1,sizeof(*job));
        if (job == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        atomic_init(&job->references,1);
        atomic_init(&job->cancelled,false);
        job->base = strdup(node->inline_source);
        job->urls = malloc(state->bytes);
        job->ancestor_bytes = runtime->inline_ancestor_bytes+node->inline_ancestor_bytes;
        if (job->ancestor_bytes != 0) job->ancestors = malloc(job->ancestor_bytes);
        if (job->base == NULL || job->urls == NULL || (job->ancestor_bytes != 0 && job->ancestors == NULL)) {
            sulfur_x3d_inline_job_destroy(job);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(job->urls,state->urls,state->bytes);
        if (runtime->inline_ancestor_bytes != 0) memcpy(job->ancestors,runtime->inline_ancestors,runtime->inline_ancestor_bytes);
        if (node->inline_ancestor_bytes != 0)
            memcpy(job->ancestors+runtime->inline_ancestor_bytes,node->inline_ancestors,node->inline_ancestor_bytes);
        job->count = state->url_count;
        job->index = index;
        job->scope_base = runtime->scope_base;
        job->depth = depth;
        job->max_dependency_depth = root->model->composition_limits.max_inline_depth;
        job->budget = budget;
        atomic_fetch_add_explicit(&budget->references,1,memory_order_relaxed);
        job->preferred = state->loaded ? state->preferred : 0;
        job->status = SULFUR_STATUS_RESOURCE_BUSY;
        state->pending = false;
        state->job = job;
        atomic_fetch_add_explicit(&job->references,1,memory_order_relaxed);
        *out = job;
        return SULFUR_STATUS_SUCCESS;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted == NULL) continue;
        const sulfur_status status = sulfur_x3d_runtime_take_inline(mounted,time,out);
        if (status != SULFUR_STATUS_RESOURCE_BUSY) return status;
    }
    return SULFUR_STATUS_RESOURCE_BUSY;
}

bool x3d_internal_runtime_inline_cancelled(void *data)
{
    struct runtime_inline_resolution *resolution = data;
    return sulfur_x3d_inline_job_cancelled(resolution->job) ||
        (resolution->host.cancelled != NULL && resolution->host.cancelled(resolution->host.cancel_user));
}

sulfur_status x3d_internal_resolve_runtime_inline(const char *source,const char *reference,size_t limit,void *data,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    struct runtime_inline_resolution *resolution = data;
    if (x3d_internal_runtime_inline_cancelled(resolution)) return SULFUR_STATUS_RESOURCE_BUSY;
    const sulfur_x3d_configuration *host = &resolution->host;
    const sulfur_asset_resolver resolver = {host->resolve_relative,host->resolve,host->resolve_user};
    sulfur_status status = sulfur_asset_transfer_resolve(resolution->job->budget->transfer,&resolution->transfer,
        &resolver,source,reference,limit,true,resource,location);
    const sulfur_x3d_inline_job *job = resolution->job;
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_asset_location_in_ancestry(location,reference,job->ancestors,job->ancestor_bytes)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (resource->release != NULL) resource->release(resource->data,resource->user);
        *resource = (sulfur_asset_resource){0};
        location->resolved = location->effective = NULL;
    }
    return status;
}

void x3d_internal_retain_job_diagnostic(sulfur_x3d_inline_job *job)
{
    enum { MAX_ALTERNATIVES = 8 };
    if (job->alternatives == NULL)
        job->alternatives = malloc(MAX_ALTERNATIVES * sizeof(*job->alternatives));
    if (job->alternatives != NULL && job->alternative_count < MAX_ALTERNATIVES)
        job->alternatives[job->alternative_count++] = job->diagnostic;
    else
        ++job->alternative_omitted;
}

void x3d_internal_report_job_diagnostics(sulfur_x3d_runtime *runtime, sulfur_x3d_inline_job *job, bool recovered)
{
    sulfur_x3d_runtime *root = runtime->root;
    const struct x3d_route_node *node = &runtime->model->route_nodes[job->index];
    for (size_t i = 0; i < job->alternative_count; ++i) {
        const sulfur_x3d_document_diagnostic *attempt = &job->alternatives[i];
        sulfur_x3d_document_diagnostic diagnostic = *attempt;
        if (diagnostic.source[0] == '\0') {
            diagnostic = x3d_internal_runtime_diagnostic_value(runtime, job->index, attempt->kind, "url",
                attempt->effective_url, attempt->reason);
            const char *source = x3d_document_url_source(node->document, node->document_node, "url", &diagnostic);
            if (source != NULL) snprintf(diagnostic.source, sizeof(diagnostic.source), "%s", source);
        }
        diagnostic.recovered = recovered;
        x3d_internal_record_runtime_diagnostic(root, &diagnostic);
    }
    root->runtime_diagnostic_omitted += job->alternative_omitted;
    if (job->alternative_omitted != 0) ++root->diagnostic_revision;
}

sulfur_status sulfur_x3d_inline_job_load(sulfur_x3d_inline_job *job,const sulfur_x3d_configuration *config)
{
    if (job == NULL || config == NULL || job->finished) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct runtime_inline_resolution resolution = {.job = job,.host = *config,.transfer.limit = {
        config->composition.max_requests != 0 ? config->composition.max_requests : job->budget->max_requests,
        config->composition.max_transfer_bytes != 0 ? config->composition.max_transfer_bytes : job->budget->max_transfer}};
    sulfur_x3d_configuration effective = *config;
    effective.resolve_relative = x3d_internal_resolve_runtime_inline;
    effective.resolve_user = &resolution;
    effective.cancelled = x3d_internal_runtime_inline_cancelled;
    effective.cancel_user = &resolution;
    effective.suppress_headlight = true;
    if (effective.composition.max_inline_depth == 0 || effective.composition.max_inline_depth > job->max_dependency_depth)
        effective.composition.max_inline_depth = job->max_dependency_depth;
    const asset_deadline deadline = asset_deadline_start(effective.composition.max_duration_ms,
        x3d_internal_runtime_inline_cancelled, &resolution);
    const char *origin = job->ancestor_bytes != 0 ? job->ancestors : job->base;
    char *root = origin != NULL && *origin == '/' && config->resolve_relative == asset_resolve_location ?
        asset_parent_directory(origin) : NULL;
    asset_load_scope scope = {.root = root, .deadline = &deadline};
    const bool owner = asset_scope_begin(&scope);
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    const char *urls[X3D_URL_COUNT], *cursor = job->urls;
    for (size_t i = 0; i < job->count; ++i) {
        urls[i] = cursor;
        cursor += strlen(cursor)+1;
    }
    if (job->texture) {
        status = x3d_internal_load_texture_urls(&resolution,urls);
        job->status = x3d_internal_runtime_inline_cancelled(&resolution) ? SULFUR_STATUS_RESOURCE_BUSY : status;
        job->finished = true;
        asset_scope_end(&scope, owner);
        free(root);
        return job->status;
    }
    if (job->script) {
        status = x3d_internal_load_script_urls(&resolution,urls);
        job->status = x3d_internal_runtime_inline_cancelled(&resolution) ? SULFUR_STATUS_RESOURCE_BUSY : status;
        job->finished = true;
        asset_scope_end(&scope, owner);
        free(root);
        return job->status;
    }
    const size_t limit = config->limits.max_bytes != 0 ? config->limits.max_bytes : 16U << 20;
    for (size_t attempt = 0, index; !x3d_internal_runtime_inline_cancelled(&resolution) &&
        sulfur_asset_next_alternative(urls,job->count,job->preferred,&attempt,&index);) {
        sulfur_asset_resource resource = {0};
        sulfur_asset_location location = {0};
        job->diagnostic = (sulfur_x3d_document_diagnostic){0};
        status = x3d_internal_resolve_runtime_inline(job->base,urls[index],limit,&resolution,&resource,&location);
        if (status == SULFUR_STATUS_SUCCESS) {
            const char *source = location.effective != NULL ? location.effective :
                location.resolved != NULL ? location.resolved : urls[index];
            sulfur_scene_document_format format;
            status = sulfur_scene_document_identify(resource.data, resource.size, source, &format);
            if (status == SULFUR_STATUS_SUCCESS && format == SULFUR_SCENE_DOCUMENT_X3D) {
                sulfur_x3d_document *document = NULL;
                status = sulfur_x3d_document_load_memory(resource.data, resource.size, source, &effective,
                    &job->diagnostic, &document);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = x3d_internal_convert_document(document,job->depth,&job->diagnostic,&job->model);
                }
                sulfur_x3d_document_destroy(document);
            } else if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_x3d_configuration defaults;
                sulfur_x3d_configuration_default(&defaults);
                const size_t retained = effective.composition.max_geometry_bytes != 0 ?
                    effective.composition.max_geometry_bytes : defaults.composition.max_geometry_bytes;
                status = prepare_model_inline(&resource, source, format, &effective, retained, &job->diagnostic, &job->model);
            }
            if (status == SULFUR_STATUS_UNSUPPORTED && job->diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
                const sulfur_x3d_diagnostic_kind kind = inline_encoding_diagnostic(&resource);
                x3d_internal_conversion_diagnostic(&job->diagnostic, kind, NULL, "url", kind == SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED ?
                    "Unsupported Inline encoding" : "Unrecognized Inline scene data");
            }
        }
        if (status != SULFUR_STATUS_SUCCESS && job->diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            x3d_internal_conversion_diagnostic(&job->diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                SULFUR_X3D_DIAGNOSTIC_IO, NULL, "url",
                location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
        }
        if (status != SULFUR_STATUS_SUCCESS)
            x3d_internal_resource_diagnostic_url(&job->diagnostic,&location,urls[index]);
        if (resource.release != NULL) resource.release(resource.data,resource.user);
        if (status == SULFUR_STATUS_SUCCESS) {
            job->preferred = index;
            break;
        }
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) break;
        x3d_internal_retain_job_diagnostic(job);
    }
    if (x3d_internal_runtime_inline_cancelled(&resolution)) status = SULFUR_STATUS_RESOURCE_BUSY;
    job->status = status;
    job->finished = true;
    asset_scope_end(&scope, owner);
    free(root);
    return status;
}

void x3d_internal_release_inline_subscene(void *owner)
{
    sulfur_x3d_destroy(owner);
}

sulfur_status sulfur_x3d_runtime_complete_inline(sulfur_x3d_runtime *runtime,sulfur_x3d_inline_job *job,double time)
{
    if (runtime == NULL || job == NULL || runtime->stepping || !isfinite(time) ||
        (!sulfur_x3d_inline_job_cancelled(job) && !job->finished)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_x3d_runtime *root = runtime->root;
    runtime = x3d_internal_runtime_in_scope(root,job->scope_base);
    if (runtime == NULL || runtime->scope_base != job->scope_base || job->index >= runtime->model->node_count)
        return SULFUR_STATUS_RESOURCE_BUSY;
    if (job->texture) return x3d_internal_complete_texture_load(runtime, job);
    if (job->script) return x3d_internal_complete_script_load(runtime, job);
    struct x3d_runtime_inline *state = runtime->nodes[job->index].inline_state;
    if (state == NULL || state->job != job) return SULFUR_STATUS_RESOURCE_BUSY;
    if (sulfur_x3d_inline_job_cancelled(job)) {
        state->deadline = INFINITY;
        state->status = SULFUR_STATUS_RESOURCE_BUSY;
        x3d_internal_cancel_inline_job(state);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_x3d_runtime_step(root,time,root->aspect > 0 ? root->aspect : 1);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    runtime = x3d_internal_runtime_in_scope(root,job->scope_base);
    if (runtime == NULL) return SULFUR_STATUS_RESOURCE_BUSY;
    state = runtime->nodes[job->index].inline_state;
    if (state->job != job || sulfur_x3d_inline_job_cancelled(job)) return SULFUR_STATUS_RESOURCE_BUSY;
    const struct x3d_route_node *node = &runtime->model->route_nodes[job->index];
    state->deadline = INFINITY;
    if (job->status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
        const sulfur_scene_node *inline_node = sulfur_scene_get_definition(asset->native_scene,node->definition);
        const uint32_t child_definitions = x3d_internal_inline_definition_slots(job->model->asset);
        bool fits = true;
        for (unsigned i = 0; i < 3; ++i) {
            const size_t available = root->model->inline_retained_limit[i]-root->inline_retained[i];
            const size_t edits = i == 0 ? sulfur_scene_instance_mesh_edit_bytes(runtime->instance) : 0;
            fits &= edits <= available && job->model->retained_bytes[i] <= available - edits;
        }
        if (inline_node == NULL || sulfur_scene_next_occurrence(asset,node->definition,UINT32_MAX) == UINT32_MAX) {
            status = SULFUR_STATUS_RESOURCE_BUSY;
        } else if (!fits || job->model->route_scope_count > UINT32_MAX - root->next_scope ||
            job->model->route_scope_count > root->model->composition_limits.max_documents - root->inline_scopes_retained ||
            job->model->inline_depth > root->model->composition_limits.max_inline_depth-job->depth ||
            job->model->composed_nodes > root->model->composition_limits.max_nodes-root->inline_nodes_retained ||
            child_definitions >= root->model->composition_limits.max_definitions ||
            sulfur_scene_definition_slots(asset) >
                root->model->composition_limits.max_definitions-child_definitions-1) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            const double authored_scale = inline_node->local.m[0];
            const double ratio = job->model->asset->unit_meters/node->inline_unit_meters/authored_scale;
            sulfur_scene_subscene_mapping mapping = {.definition = sulfur_scene_definition_slots(asset)+1,
                .mesh = asset->mesh_count,.camera = asset->camera_count,.light = asset->light_count};
            sulfur_x3d_runtime *mounted = NULL;
            status = x3d_internal_create_runtime(job->model,runtime->instance,root,mapping,&mounted);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scene_instance_replace_subscene(runtime->instance,node->definition,job->model->asset,ratio,
                    x3d_internal_release_inline_subscene,job->model,&mapping);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                retire_inline_runtime(state,time);
                state->mounted = mounted;
                if (mounted != NULL) {
                    mounted->inline_depth = job->depth;
                    mounted->inline_ancestors = job->ancestors;
                    mounted->inline_ancestor_bytes = job->ancestor_bytes;
                    job->ancestors = NULL;
                    job->ancestor_bytes = 0;
                }
                root->next_scope += job->model->route_scope_count;
                root->inline_scopes_retained += job->model->route_scope_count;
                root->inline_nodes_retained += job->model->composed_nodes;
                for (unsigned i = 0; i < 3; ++i) root->inline_retained[i] += job->model->retained_bytes[i];
                mounted->account_inline = true;
                for (size_t i = 0; i < job->model->info.diagnostic_count; ++i)
                    x3d_internal_record_runtime_diagnostic(root,&job->model->info.diagnostics[i]);
                root->runtime_diagnostic_omitted += job->model->info.dropped_diagnostic_count;
                if (job->model->info.dropped_diagnostic_count != 0) ++root->diagnostic_revision;
                job->model = NULL;
                state->loaded = true;
                state->preferred = job->preferred;
                state->deadline = state->interval > 0 ? time+state->interval : INFINITY;
            } else sulfur_x3d_runtime_destroy(mounted);
        }
    } else status = job->status;
    if (status != SULFUR_STATUS_RESOURCE_BUSY) {
        x3d_internal_report_job_diagnostics(runtime, job, status == SULFUR_STATUS_SUCCESS);
        if (status != SULFUR_STATUS_SUCCESS &&
            (status != job->status || (job->alternative_count == 0 && job->alternative_omitted == 0)))
            x3d_internal_runtime_diagnostic(runtime, job->index, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                SULFUR_X3D_DIAGNOSTIC_CONVERSION, "url", job->diagnostic.effective_url, sulfur_status_string(status));
    }
    state->status = status;
    state->job = NULL;
    sulfur_x3d_inline_job_destroy(job);
    return status == SULFUR_STATUS_SUCCESS ? x3d_internal_interactive_finish(root,time,status) : status;
}
