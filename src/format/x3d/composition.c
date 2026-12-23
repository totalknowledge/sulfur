#define _GNU_SOURCE
#include "x3d_internal.h"

#include "src/scene/scene_internal.h"

sulfur_status x3d_internal_composition_status(const struct composition *composition)
{
    switch (asset_deadline_check(&composition->deadline)) {
    case SULFUR_ASSET_CANCELLED: return SULFUR_STATUS_RESOURCE_BUSY;
    case SULFUR_ASSET_TIMEOUT: return SULFUR_STATUS_INVALID_RANGE;
    default: return SULFUR_STATUS_SUCCESS;
    }
}

sulfur_status x3d_internal_composition_resource(struct conversion *conversion, const sulfur_x3d_node *node,
    size_t index, size_t limit, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    *resource = (sulfur_asset_resource){0};
    *location = (sulfur_asset_location){0};
    struct composition *composition = conversion->composition;
    sulfur_status status = x3d_internal_composition_status(composition);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_asset_transfer_scope_begin(&composition->transfer,limit,&limit);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_x3d_resolve_resource_at(conversion->document,node->id,index,limit,resource,location);
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)sulfur_asset_transfer_scope_charge(&composition->transfer,resource->size);
        status = x3d_internal_composition_status(composition);
    }
    return status;
}

static sulfur_status publish_documents(struct composition *composition, sulfur_scene *scene)
{
    for (sulfur_x3d *model = composition->root; model != NULL; model = model->next_document) {
        sulfur_status status = x3d_internal_composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (model->external_model != NULL) continue;
        const sulfur_scene_asset *asset = model->asset;
        sulfur_scene_resource_offsets offsets;
        status = sulfur_scene_append_resources(scene,asset,composition->images,composition->image_count,&offsets);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        model->mesh_offset = offsets.mesh;
        model->material_offset = offsets.material;
        model->camera_offset = offsets.camera;
        model->light_offset = offsets.light;
        for (struct x3d_mesh *mesh = model->meshes; mesh != NULL; mesh = mesh->next) {
            for (uint32_t i = 0; i < mesh->asset.material_count; ++i) mesh->shared_materials[i] += offsets.material;
        }
        for (uint32_t i = 0; i < asset->camera_count; ++i) {
            const sulfur_scene_camera *camera = &asset->cameras[i];
            if (camera->has_navigation) composition->root->default_headlight |= camera->navigation.headlight;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status publish_hierarchy(struct composition *composition, sulfur_scene *scene,
    struct inline_instance *instance, uint32_t parent)
{
    const sulfur_x3d *model = instance->model;
    const uint32_t count = x3d_internal_inline_definition_slots(model->asset);
    if (model->external_model != NULL) {
        sulfur_x3d *root = composition->root;
        const uint32_t previous = root->definition_ref_count;
        const uint32_t refs = previous + count + 1;
        struct x3d_definition_ref *references = realloc(root->definition_refs, (size_t)refs * sizeof(*references));
        if (references == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        root->definition_refs = references;
        root->definition_ref_count = refs;
        for (uint32_t i = previous; i < refs; ++i) {
            references[i] = (struct x3d_definition_ref){.node = {UINT32_MAX, UINT32_MAX}};
        }
        if (instance->depth > root->inline_depth) {
            root->inline_depth = instance->depth;
        }
        const double scale = model->asset->unit_meters / instance->parent->model->asset->unit_meters;
        if (model->asset->native_scene != NULL) {
            return sulfur_scene_add_subscene(scene, parent, model->asset, scale, model->document_index, NULL, NULL);
        }
        sulfur_x3d *owner = instance->model;
        atomic_fetch_add_explicit(&owner->references, 1, memory_order_relaxed);
        const sulfur_status status = sulfur_scene_add_subscene(scene, parent, model->asset, scale, model->document_index,
            x3d_internal_release_inline_subscene, owner);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_x3d_destroy(owner);
        }
        return status;
    }
    if (count != 0) {
        instance->definitions = calloc(count, sizeof(*instance->definitions));
        if (instance->definitions == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_status status;
    for (uint32_t i = 0; i < count; ++i) {
        status = x3d_internal_composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_scene_node definition = *sulfur_scene_get_definition(model->scene, i);
        if (definition.mesh != UINT32_MAX) {
            definition.mesh += model->mesh_offset;
        }
        if (definition.camera != UINT32_MAX) {
            definition.camera += model->camera_offset;
        }
        if (definition.light != UINT32_MAX) {
            definition.light += model->light_offset;
        }
        if (definition.has_navigation) {
            composition->root->default_headlight |= definition.navigation.headlight;
        }
        if (model->document_index != 0) {
            definition.id |= (uint64_t)model->document_index << 32;
        }
        status = sulfur_scene_add_definition(scene, &definition, &instance->definitions[i]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t children;
        const uint32_t *ids = sulfur_scene_get_definition_children(model->scene, i, &children);
        for (uint32_t j = 0; j < children; ++j) {
            uint32_t edge;
            status = sulfur_scene_add_definition_child(scene, instance->definitions[i], instance->definitions[ids[j]], &edge);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    sulfur_x3d *root_model = composition->root;
    const uint32_t dependency_depth = instance->depth+model->external_depth;
    if (dependency_depth > root_model->inline_depth) root_model->inline_depth = dependency_depth;
    uint32_t *scope_inlines = x3d_internal_grow_routes(root_model->scope_inlines,root_model->route_scope_count,
        &root_model->scope_capacity,sizeof(*scope_inlines));
    if (scope_inlines == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    root_model->scope_inlines = scope_inlines;
    instance->scope = root_model->route_scope_count++;
    scope_inlines[instance->scope] = parent;
    const uint32_t refs = root_model->definition_ref_count + count;
    if (count != 0) {
        struct x3d_definition_ref *grown = realloc(root_model->definition_refs,(size_t)refs*sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (uint32_t i = root_model->definition_ref_count; i < refs; ++i) {
            grown[i] = (struct x3d_definition_ref){.node = {instance->scope,UINT32_MAX}};
        }
        root_model->definition_refs = grown;
        root_model->definition_ref_count = refs;
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            const uint32_t def = model->bindings[i].published.definition;
            if (def != UINT32_MAX && grown[instance->definitions[def]].node.source_node == UINT32_MAX) {
                const sulfur_x3d_node *source = sulfur_x3d_get_node(instance->document,i);
                struct x3d_definition_ref *ref = &grown[instance->definitions[def]];
                ref->node.source_node = i;
                ref->transform_target = x3d_internal_grouping_node(source->type) || x3d_internal_token_in("Shape HAnimHumanoid",source->type);
                ref->hanim_segment = strcmp(source->type,"HAnimSegment") == 0;
            }
        }
    }
    instance->first_route_node = composition->root->node_count;
    status = x3d_internal_prepare_routes(composition,instance);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const bool prior_inline_geometry = model->inline_geometry_bound;
    instance->model->inline_geometry_bound = true;
    for (uint32_t i = instance->first_route_node; instance->scope != 0 && i < composition->root->node_count; ++i) {
        const struct x3d_route_node *route = &composition->root->route_nodes[i];
        if (route->kind == ROUTE_EXTRUSION && !prior_inline_geometry) continue;
        for (uint32_t j = 0; route->target_meshes != NULL && j < route->target_count; ++j) {
            const struct x3d_mesh *mesh = route->target_meshes[j];
            if (mesh == NULL || (mesh->explicit_mesh == NULL && !mesh->script_geometry && !mesh->routed_text &&
                mesh->extrusion == NULL)) continue;
            if (instance->mesh_copies == NULL) {
                instance->mesh_copies = calloc(model->asset->mesh_count,sizeof(*instance->mesh_copies));
                if (instance->mesh_copies == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            uint32_t *copy = &instance->mesh_copies[mesh->index];
            if (*copy == 0) {
                sulfur_scene_mesh duplicate = model->asset->meshes[mesh->index];
                duplicate.geometry.images = composition->images;
                duplicate.geometry.image_count = composition->image_count;
                status = sulfur_scene_add_mesh(scene,&duplicate,copy);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                ++*copy;
            }
            sulfur_scene_node updated = *sulfur_scene_get_definition(scene,route->targets[j]);
            updated.mesh = *copy-1;
            status = sulfur_scene_set_definition(scene,route->targets[j],&updated);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    if (instance->mesh_copies != NULL) {
        for (uint32_t i = instance->first_route_node; i < composition->root->node_count; ++i) {
            struct x3d_route_node *route = &composition->root->route_nodes[i];
            if ((route->kind == ROUTE_INDEX || route->kind == ROUTE_TEXT || route->kind == ROUTE_EXTRUSION) &&
                route->generated_mesh != NULL &&
                route->generated_mesh->index != UINT32_MAX) {
                const uint32_t copy = instance->mesh_copies[route->generated_mesh->index];
                if (copy != 0) route->generated_mesh_index = copy-1;
            }
        }
    }
    if (instance->children != NULL) {
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            struct inline_instance *child = instance->children[i];
            if (child == NULL) {
                continue;
            }
            const uint32_t id = instance->definitions[model->bindings[i].published.definition];
            const double ratio = child->model->asset->unit_meters / model->asset->unit_meters;
            if (!(ratio >= FLT_MIN && ratio <= FLT_MAX)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            if (ratio != 1.0 && child->model->external_model == NULL) {
                sulfur_scene_node definition = *sulfur_scene_get_definition(scene, id);
                const float scale = (float)ratio;
                definition.rest.scale = (sulfur_vec3f){scale, scale, scale};
                definition.local.m[0] = scale;
                definition.local.m[5] = scale;
                definition.local.m[10] = scale;
                status = sulfur_scene_set_definition(scene, id, &definition);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
            status = publish_hierarchy(composition, scene, child, id);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    if (parent != UINT32_MAX) {
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            const uint32_t root = model->bindings[i].root_definition;
            if (root != UINT32_MAX) {
                uint32_t edge;
                status = sulfur_scene_add_definition_child(scene, parent, instance->definitions[root], &edge);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void publish_bindings(const struct inline_instance *instance)
{
    sulfur_x3d *model = instance->model;
    if (!model->bindings_published) {
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            sulfur_x3d_binding *binding = &model->bindings[i].published;
            if (binding->definition != UINT32_MAX) {
                binding->definition = instance->definitions[binding->definition];
            }
            if (binding->mesh != UINT32_MAX) {
                binding->mesh += model->mesh_offset;
            }
            if (binding->material != UINT32_MAX) {
                binding->material += model->material_offset;
            }
            if (binding->back_material != UINT32_MAX) {
                binding->back_material += model->material_offset;
            }
            if (binding->light != UINT32_MAX) {
                binding->light += model->light_offset;
            }
        }
        model->bindings_published = true;
    }
    if (instance->children != NULL) {
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            if (instance->children[i] != NULL) {
                publish_bindings(instance->children[i]);
            }
        }
    }
}

static sulfur_status collect_viewpoints(struct composition *composition, sulfur_scene *scene,
    uint32_t definition, bool visible, bool parent_camera, bool *seen, uint32_t *occurrence, uint32_t *capacity)
{
    sulfur_x3d *model = composition->root;
    const sulfur_scene_node *node = sulfur_scene_get_definition(scene, definition);
    const uint32_t current = (*occurrence)++;
    if ((current & 1023U) == 0) {
        const sulfur_status status = x3d_internal_composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    visible = visible && node->visible && !node->collision_proxy;
    if ((node->id >> 32) == 0 && visible) {
        if (node->background != NULL && model->initial_background == UINT32_MAX) {
            model->initial_background = current;
            const sulfur_environment_backdrop *backdrop = node->background->source->backdrop;
            if (backdrop->sky_count != 0) model->info.background = backdrop->sky[0].color;
        }
        if (node->has_fog && !node->local_fog && model->initial_fog == UINT32_MAX) model->initial_fog = current;
    }
    if (node->has_navigation && !parent_camera && (node->id >> 32) == 0 && model->initial_navigation == UINT32_MAX) {
        model->initial_navigation = current;
    }
    const bool root_view = node->id == UINT64_MAX || (node->id >> 32) == 0;
    if ((visible || root_view) && (root_view || !seen[definition]) && node->camera != UINT32_MAX) {
        seen[definition] = true;
        const uint32_t count = model->info.viewpoint_count;
        uint32_t *viewpoints = x3d_internal_grow(model->viewpoint_occurrences, count, capacity, sizeof(*viewpoints));
        if (viewpoints == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        model->viewpoint_occurrences = viewpoints;
        viewpoints[count] = current;
        ++model->info.viewpoint_count;
        if (node->id != UINT64_MAX) {
            ++model->info.authored_viewpoint_count;
        }
        if (root_view && model->info.initial_viewpoint == UINT32_MAX) {
            model->info.initial_viewpoint = count;
        }
    }
    uint32_t count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene, definition, &count);
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_status status = collect_viewpoints(composition,scene,children[i],visible,node->camera != UINT32_MAX,seen,occurrence,capacity);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status instantiate_document(struct composition *composition, sulfur_scene *scene,
    const struct inline_instance *root)
{
    sulfur_x3d *model = root->model;
    model->info.initial_viewpoint = UINT32_MAX;
    uint32_t capacity = 0;
    bool *seen = calloc(composition->definitions, sizeof(*seen));
    if (seen == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < model->binding_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t definition = model->bindings[i].root_definition;
        if (definition == UINT32_MAX) {
            continue;
        }
        uint32_t occurrence;
        status = sulfur_scene_instantiate(scene, root->definitions[definition], UINT32_MAX, &occurrence);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = collect_viewpoints(composition, scene, root->definitions[definition],true,false,seen, &occurrence, &capacity);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->default_view != UINT32_MAX) {
        uint32_t occurrence;
        status = sulfur_scene_instantiate(scene, root->definitions[model->default_view], UINT32_MAX, &occurrence);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = collect_viewpoints(composition, scene, root->definitions[model->default_view],true,false,seen, &occurrence, &capacity);
        }
    }
    free(seen);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (model->info.initial_viewpoint == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    status = sulfur_scene_set_initial_binding(scene,SULFUR_SCENE_BIND_VIEWPOINT,
        model->viewpoint_occurrences[model->info.initial_viewpoint]);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_initial_binding(scene,SULFUR_SCENE_BIND_BACKGROUND,model->initial_background);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_set_initial_binding(scene,SULFUR_SCENE_BIND_FOG,model->initial_fog);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_initial_binding(scene,SULFUR_SCENE_BIND_NAVIGATION,model->initial_navigation);
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (model->default_headlight && !composition->config->suppress_headlight) {
        sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_DIRECTIONAL);
        light.name = "X3D headlight";
        light.direction = (sulfur_vec3f){0, 0, -1};
        light.profile.color_encoding = SULFUR_COLOR_LINEAR;
        light.profile.ambient_mode = SULFUR_LIGHT_AMBIENT_INDEPENDENT;
        light.profile.ambient = 0;
        sulfur_scene_node occurrence = sulfur_scene_node_default();
        occurrence.id = UINT64_MAX - 1;
        occurrence.name = light.name;
        occurrence.parent = model->viewpoint_occurrences[model->info.initial_viewpoint];
        light.ignore_ancestor_light_boundaries = true;
        status = sulfur_scene_add_light(scene, &light, &occurrence.light);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_add_node(scene, &occurrence, &model->headlight);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_convert_document(const sulfur_x3d_document *document,uint32_t inherited_depth,
    sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_x3d_document_diagnostic){0};
    }
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    const sulfur_x3d_configuration *config = sulfur_x3d_get_configuration(document);
    if (config == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_x3d_composition_limits *limits = &config->composition;
    const sulfur_x3d_information *info = sulfur_x3d_get_information(document);
    const uint32_t nodes = info->node_count;
    struct composition composition = {.config = config, .nodes = nodes, .documents = 1,
        .parsed_bytes = info->retained_bytes,.inherited_depth = inherited_depth,
        .transfer.limit = {limits->max_requests,limits->max_transfer_bytes}};
    composition.deadline = asset_deadline_start(composition.config->composition.max_duration_ms,
        composition.config->cancelled, composition.config->cancel_user);
    if (nodes > limits->max_nodes) {
        x3d_internal_conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL, NULL, "Composed node limit exceeded");
        x3d_internal_diagnostic_source(diagnostic, document);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    composition.images = calloc(X3D_IMAGE_COUNT, sizeof(*composition.images));
    if (composition.images == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_x3d *model = NULL;
    sulfur_status status = x3d_internal_prepare_document(document,&composition,true,0,diagnostic,&model);
    struct inline_instance root = {.document = model != NULL && model->expanded_document != NULL ? model->expanded_document : document,
        .model = model};
    sulfur_scene *scene = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        composition.root = composition.last = model;
        model->canonical_source = model->source != NULL;
        composition.geometry_bytes = model->geometry_bytes;
        composition.interpolator_bytes = model->interpolator_bytes;
        composition.interpolator_count = model->interpolator_count;
        composition.definitions = sulfur_scene_definition_slots(model->asset) + model->default_headlight;
        model->info.document_count = 1;
        status = composition.definitions > limits->max_definitions ? SULFUR_STATUS_INVALID_RANGE :
            x3d_internal_discover_inline(&composition, &root);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_create(NULL, &scene);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_limits native_limits = {.max_depth = X3D_SCENE_DEPTH, .max_occurrences = limits->max_occurrences};
        status = sulfur_scene_set_limits(scene, &native_limits);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_axes(scene, model->asset->axes, model->asset->unit_meters);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = x3d_internal_publish_interpolators(&composition);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_documents(&composition, scene);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_hierarchy(&composition, scene, &root, UINT32_MAX);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = instantiate_document(&composition, scene, &root);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        publish_bindings(&root);
    }
    x3d_internal_release_inline_instance(&root);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = x3d_internal_composition_status(&composition);
    }
    if (model != NULL && model->diagnostic_allocation_failed) status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (status == SULFUR_STATUS_SUCCESS) {
        for (sulfur_x3d *source = model; source != NULL; source = source->next_document) {
            sulfur_scene_destroy(source->scene);
            source->scene = NULL;
            source->asset = NULL;
        }
        model->scene = scene;
        model->asset = sulfur_scene_get_asset(scene);
        model->images = composition.images;
        model->image_count = composition.image_count;
        model->composition_limits = *limits;
        model->requests = (uint32_t)composition.transfer.used.requests;
        model->transferred = composition.transfer.used.bytes;
        model->composed_nodes = composition.nodes;
        const size_t retained[] = {composition.geometry_bytes,composition.image_bytes,composition.parsed_bytes};
        const size_t retained_limit[] = {limits->max_geometry_bytes,limits->max_image_bytes,config->limits.max_retained_bytes};
        memcpy(model->retained_bytes,retained,sizeof(retained));
        memcpy(model->inline_retained_limit,retained_limit,sizeof(retained_limit));
        model->font_cache = composition.font_cache;
        model->imported_document = x3d_document_retain(document);
        *out = model;
    } else {
        sulfur_scene_destroy(scene);
        sulfur_x3d_destroy(model);
        x3d_internal_discard_images(&composition, 0, 0);
        free(composition.images);
        sulfur_font_cache_destroy(composition.font_cache);
        if (diagnostic != NULL && diagnostic->kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            x3d_internal_conversion_diagnostic(diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                SULFUR_X3D_DIAGNOSTIC_CONVERSION, NULL, NULL, "Could not compose the X3D scene");
        }
        x3d_internal_diagnostic_source(diagnostic, document);
    }
    return status;
}

sulfur_status sulfur_x3d_document_convert(const sulfur_x3d_document *document,
    sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out)
{
    const sulfur_x3d_configuration *config = sulfur_x3d_get_configuration(document);
    const sulfur_x3d_information *info = sulfur_x3d_get_information(document);
    const char *source = info != NULL ? info->source : NULL;
    const asset_deadline deadline = asset_deadline_start(config != NULL ? config->composition.max_duration_ms : 0,
        config != NULL ? config->cancelled : NULL, config != NULL ? config->cancel_user : NULL);
    char *root = source != NULL && *source == '/' && config->resolve_relative == asset_resolve_location ?
        asset_parent_directory(source) : NULL;
    asset_load_scope scope = {.root = root, .deadline = &deadline};
    const bool owner = asset_scope_begin(&scope);
    const sulfur_status status = x3d_internal_convert_document(document, 0, diagnostic, out);
    asset_scope_end(&scope, owner);
    free(root);
    return status;
}
